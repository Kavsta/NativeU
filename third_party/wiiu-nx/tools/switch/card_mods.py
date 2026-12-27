"""Cheats and mods that need no build, put on the console's card for the window's Textures section:

  /WiiU-nx/cheats/<TITLE ID>.txt      the game's cheat codes (Gateway's, as Citra and Luma's plugins write them): a [name], its codes
  /WiiU-nx/mods/<TITLE ID>/romfs/     files that replace the game's
  /WiiU-nx/mods/<TITLE ID>/romfs_ext/ patches to them: <path>.ips or <path>.bps
  /WiiU-nx/mods/<TITLE ID>/exefs/     a code.ips or code.bps, when it changes only the game's data and the numbers its code loads
  /WiiU-nx/mods/<TITLE ID>/layouts.txt screen layouts the mod brings

The game's instructions were compiled into the port: a code patch that changes them goes in with a build (builder/mods.py). code_fits()
says which kind one is, as the game itself checks at its start (runtime/loader.cpp's apply_code_patch)."""
import os
import re
import shutil
import struct
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(HERE)), 'builder'))
import mods  # noqa: E402
import texmods  # noqa: E402
from texmods import tr  # noqa: E402

CHEATS = '/WiiU-nx/cheats'
MODS = '/WiiU-nx/mods'
IN_NAME = re.compile(r'(?<![0-9a-fA-F])(0004[0-9a-fA-F]{12})(?![0-9a-fA-F])')
CODE_LINE = re.compile(r'^[0-9A-Fa-f]{8}\s+[0-9A-Fa-f]{8}\b')


def cheat_names(text):
    """the cheats of a codes file: the [names] (or lines before codes) that have codes"""
    out, name, n = [], None, 0
    for line in text.replace('\r', '\n').split('\n'):
        line = line.strip()
        if line.startswith('[') and line.endswith(']'):
            if name is not None and n:
                out.append(name)
            name, n = line[1:-1].strip() or '?', 0
        elif CODE_LINE.match(line):
            n += 1
    if name is not None and n:
        out.append(name)
    return out


def read_text(path):
    b = open(path, 'rb').read()
    try:
        return b.decode('utf-8-sig')
    except UnicodeDecodeError:
        return b.decode('latin-1')


def probe(path):
    """{'kind': 'cheats', 'tids', 'names'} for a codes file, {'kind': 'mod', 'tids'} for a mod, or raises mods.ModError"""
    if os.path.isfile(path) and path.lower().endswith('.txt'):
        names = cheat_names(read_text(path))
        if not names:
            raise mods.ModError(tr('No cheat codes in that file: each is a [name] and lines of two 8-digit numbers.',
                                   'Ese archivo no tiene trucos: cada uno es un [nombre] y líneas de dos números de 8 cifras.'))
        tail = '/'.join(os.path.abspath(path).replace('\\', '/').split('/')[-2:])
        return {'kind': 'cheats', 'tids': sorted({x.lower() for x in IN_NAME.findall(tail)}), 'names': names}
    p = mods.probe(path)
    if not p['built']:
        raise mods.ModError(tr('No RomFS files, patches or code patch in there.', 'Ahí no hay archivos de RomFS, parches ni un parche de código.'))
    return {'kind': 'mod', 'tids': p['tids']}


def float_words(code, size):
    """the places of the code's numbers with decimals: what its vldr instructions load, and nothing else does"""
    loads, words = set(), set()
    for pc in range(0, size - 3, 4):
        w = struct.unpack_from('<I', code, pc)[0]
        up = 1 if w >> 23 & 1 else -1
        if w & 0x0F3F0E00 == 0x0D1F0A00:
            at = pc + 8 + up * (w & 0xFF) * 4
            loads.add(at)
            if w & 0x100:
                loads.add(at + 4)
        elif w & 0x0F7F0000 == 0x051F0000 and w >> 28 != 15:
            words.add(pc + 8 + up * (w & 0xFFF))
    return loads - words


def code_fits(code, text_size, patch, bps=False):
    """whether a code patch works from the card: it leaves the instructions (the first text_size bytes) as they are, but for the numbers
    with decimals they load"""
    new = (mods.apply_bps if bps else mods.apply_ips)(code, patch)
    text = min(text_size + 0xFFF & ~0xFFF, len(code))
    if len(new) < text:
        return False
    if new[:text] == code[:text]:
        return True
    changed = [a for a in range(0, text - 3, 4) if new[a:a + 4] != code[a:a + 4]]
    return set(changed) <= float_words(code, min(text_size, len(code)))


def game_code(games, tid):
    """(code.bin, its instructions' size) of the game with this title id among the games' folders, or None"""
    for n in sorted(os.listdir(games)) if games and os.path.isdir(games) else []:
        try:
            ex = open(os.path.join(games, n, 'exheader.bin'), 'rb').read(0x400)
            if struct.unpack_from('<Q', ex, 0x200)[0] == int(tid, 16):
                return open(os.path.join(games, n, 'code.bin'), 'rb').read(), struct.unpack_from('<I', ex, 0x18)[0]
        except (OSError, struct.error):
            pass
    return None


def keep_cheats(link, dst, body, log=print):
    """before other codes go over a game's, where the player may have added some: the ones there, if they differ, to .old.txt"""
    if not link.exists(dst):
        return
    fd, old = tempfile.mkstemp(prefix='WiiU-nx-')
    os.close(fd)
    try:
        link.get(dst, old)
        if open(old, 'rb').read() != body:
            kept = dst[:-4] + '.old.txt'
            link.put(old, kept)
            log(tr(f'The cheats that were there are kept in {kept}', f'Los trucos que había quedan en {kept}'))
    finally:
        os.remove(old)


def send_cheats(link, path, tid, log=print):
    """a codes file to the card. The one that was there is kept beside it as <TITLE ID>.old.txt"""
    tid = tid.upper()
    dst = f'{CHEATS}/{tid}.txt'
    tmp = tempfile.mkdtemp(prefix='WiiU-nx-cheats-')
    try:
        body = read_text(path).replace('\r\n', '\n').encode('utf-8')
        keep_cheats(link, dst, body, log)
        new = os.path.join(tmp, 'new.txt')
        with open(new, 'wb') as f:
            f.write(body)
        link.put(new, dst)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    n = len(cheat_names(read_text(path)))
    log(tr(f'{n} cheats in {dst}', f'{n} trucos en {dst}'))
    return n


def send_mod(link, path, tid, games=None, log=print, progress=None, known=None):
    """the parts of a mod that work from the card, to /WiiU-nx/mods/<TITLE ID>/ (files there of the same names are replaced, the rest
    stay). known: the game's (code, its instructions' size), else looked for in games. Returns (files sent, what has to be built in
    instead, in words, or '')"""
    m = mods.Mod(path, int(tid, 16))
    tmp = tempfile.mkdtemp(prefix='WiiU-nx-mod-')
    try:
        left, files = [], []
        known = known or game_code(games, tid)
        if len(m.variants) > 1:
            if not known:
                raise mods.ModError(tr('That mod has several versions, and this game isn\'t among your games to tell which is its own.',
                                       'Ese mod trae varias versiones y este juego no está entre los tuyos para saber cuál le toca.'))
            m.pick(known[0])
        for rel, member in m.files.items():
            low = rel.lower()
            own = low.removeprefix('exefs/')
            if low.startswith('romfs/') or low == 'layouts.txt' or (low.startswith('romfs_ext/') and low.endswith(mods.PATCHES)):
                files.append((rel, member))
            elif own in ('code.ips', 'code.bps'):
                if known and not code_fits(known[0], known[1], m.read(member), own.endswith('.bps')):
                    left.append(own)
                else:
                    files.append(('exefs/' + own, member))
            elif own in ('code.bin', 'exheader.bin'):
                left.append(own)
        if not files:
            raise mods.ModError(tr('All of that mod changes the game\'s code: add it to the build.', 'Todo ese mod cambia el código del juego: agrégalo a la compilación.'))
        dst = texmods.card_tid(link, MODS, tid.upper())
        total, done = sum(m.size(x) for _, x in files) or 1, 0
        for rel, member in sorted(files):
            local = os.path.join(tmp, 'f')
            with m.open(member) as i, open(local, 'wb') as o:
                shutil.copyfileobj(i, o, 4 << 20)
            link.put(local, f'{dst}/{rel}', (lambda d, _t, base=done: progress(base + d, total)) if progress else None)
            done += os.path.getsize(local)
        log(tr(f'{len(files)} files in {dst}', f'{len(files)} archivos en {dst}'))
        if left:
            log(tr(f'Not sent, it has to be built in: {", ".join(left)}', f'No se envió, tiene que ir en la compilación: {", ".join(left)}'))
        return len(files), ', '.join(left)
    finally:
        m.close()
        shutil.rmtree(tmp, ignore_errors=True)
