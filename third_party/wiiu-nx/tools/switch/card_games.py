"""The games a console's card has, whoever put them there, and what can be added to each one: cheats, mods, texture packs, screen
layouts and 16:9. Two kinds, and a game can be there as both:

  pc       made here: /WiiU-nx/games/<name>/, with its own NRO. Its code went through the build, so a mod that changes it needs one
  direct   played straight from its .WiiU or .cia by Toronja Loader, the program that takes any game: the files in its folders, and
           /WiiU-nx/games/<title id>/ once it has been opened. The console translates the code there, so every mod works without this PC

    python tools/switch/card_games.py <card> [list]
    python tools/switch/card_games.py <card> add <title id> <file or folder> ...    cheats (.txt), layouts.txt, mods, texture packs
    python tools/switch/card_games.py <card> layouts <title id, or all>             your own layouts (layouts.py)
    python tools/switch/card_games.py <card> wide <title id> [off]                  the included 16:9 patch, with its two layouts
    python tools/switch/card_games.py <card> mod <title id> <a mod's name> on|off   (a Toronja Loader game's)
    python tools/switch/card_games.py <card> shaders <title id> [switch|switch2]    every shader the game's files show, compiled here
                                                                                    into its pack on the card (a Toronja Loader game's).
                                                                                    Without a console: the kinds the card has been in
                                                                                    (--else=switch2: when it has been in none);
                                                                                    --keys=<folder>: your WiiU's, for an encrypted game
<card>: a drive or folder, ftp://host:port or ttx://host:port. Close the game first."""
import base64
import ftplib
import io
import os
import re
import struct
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(HERE)), 'builder'))
import card_mods  # noqa: E402
import console_link  # noqa: E402
import dumps  # noqa: E402
import layouts  # noqa: E402
import mods  # noqa: E402
import texmods  # noqa: E402
import wide  # noqa: E402
from texmods import listing, tr  # noqa: E402

GAMES = '/WiiU-nx/games'
ROMS = ('/WiiU-nx/roms', '/roms/WiiU', '/roms/nWiiU', '/WiiU', '/cias')  # where Toronja Loader looks, besides folders.txt's
ROM_EXTS = ('.WiiU', '.cci', '.cxi', '.cia')
WIDE_MOD = 'WiiU-nx 16-9'  # our 16:9 patch among a Toronja Loader game's mods, as this tool left it before the loader had the patches itself
WIDE_LINE = re.compile(r'^\s*wide\s*=\s*1', re.M)
ERRORS = ftplib.all_errors + (dumps.DumpError, mods.ModError, struct.error, ValueError, KeyError, IndexError, TypeError)


# ---------------------------------------------------------------- the card's files
class Remote:
    """a file on the card read in pieces, as dumps.Dump does: a few big ones, kept"""
    PIECE = 1 << 17

    def __init__(self, link, path):
        self.link, self.path, self.at, self.kept = link, path, 0, {}

    def seek(self, at):
        self.at = at

    def read(self, n):
        out = bytearray()
        while len(out) < n:
            k, o = divmod(self.at + len(out), self.PIECE)
            if k not in self.kept:
                self.kept[k] = self.link.read_at(self.path, k * self.PIECE, self.PIECE)
            b = self.kept[k][o:o + n - len(out)]
            if not b:
                break
            out += b
        self.at += len(out)
        return bytes(out)

    def close(self):
        self.kept = {}


def get_bytes(link, path):
    """a file's contents, or None"""
    fd, tmp = tempfile.mkstemp(prefix='WiiU-nx-')
    os.close(fd)
    try:
        link.get(path, tmp)
        with open(tmp, 'rb') as f:
            return f.read()
    except ftplib.all_errors:
        return None
    finally:
        os.remove(tmp)


def put_bytes(link, path, data):
    send_file(link, io.BytesIO(data), path)


def send_file(link, source, path, progress=None):
    """an open file's contents to the card"""
    fd, tmp = tempfile.mkstemp(prefix='WiiU-nx-')
    try:
        with os.fdopen(fd, 'wb') as o:
            while True:
                b = source.read(4 << 20)
                if not b:
                    break
                o.write(b)
        link.put(tmp, path, progress)
    finally:
        os.remove(tmp)


def text_of(link, path):
    b = get_bytes(link, path)
    return None if b is None else b.decode('utf-8', 'replace')


def pairs(text):
    return [tuple(x.split('=', 1)) for x in (text or '').replace('\r', '').split('\n') if '=' in x]


# ---------------------------------------------------------------- finding the games
def rom_folders(link):
    """the folders Toronja Loader looks for games in"""
    out = list(ROMS)
    names = [n for n, _d in listing(link, '/WiiU-nx')]
    for line in (text_of(link, '/WiiU-nx/folders.txt') or '').split('\n') if 'folders.txt' in names else []:
        line = line.strip()
        if line.startswith('folder') and '=' in line:
            line = line.split('=', 1)[1].strip()
        line = line.removeprefix('sdmc:').rstrip('/')
        if not line or line.startswith(('#', 'usb:')):
            continue
        line = line if line.startswith('/') else '/' + line
        if line.lower() not in [x.lower() for x in out]:
            out.append(line)
    return out


def roms(link, folder, depth=3):
    found = []
    for n, is_dir in listing(link, folder):
        if n.startswith('.'):
            continue
        if is_dir:
            found += roms(link, f'{folder}/{n}', depth - 1) if depth else []
        elif n.lower().endswith(ROM_EXTS):
            found.append(f'{folder}/{n}')
    return found


def picture(rows):
    import gui_core
    return base64.b64encode(gui_core.png_bytes(rows)).decode()


def count_layouts(body):
    return len(re.findall(r'^\s*layout\s*=', body, re.M))


def new_game(tid):
    return {'tid': tid, 'name': '', 'icon': None, 'pc': [], 'direct': False, 'opened': False, 'files': [], 'update': False, 'dlc': False,
            'cheats': 0, 'mods': [], 'always': False, 'textures': None, 'packs': [], 'layouts': 0, 'wide': False, 'more': [], 'titled': False}


def game_folder(link, n, games):
    """one of /WiiU-nx/games into games; returns the .WiiU and .cia files in it, and the ones its title.txt says it is made from"""
    import gui_core
    there = listing(link, f'{GAMES}/{n}')
    names = {f.lower() for f, _d in there}
    inside, made_from = [f'{GAMES}/{n}/{f}' for f, d in there if not d and f.lower().endswith(ROM_EXTS)], []
    by_id = bool(texmods.TID.match(n))
    direct = by_id and 'romfs.bin' not in names  # (one made here has its RomFS beside it; Toronja Loader reads it in the game's file)
    if 'exheader.bin' in names:
        tid = n.upper()
        if not direct:
            ex = get_bytes(link, f'{GAMES}/{n}/exheader.bin') or b''
            if len(ex) < 0x208:
                return inside, made_from
            tid = f'{struct.unpack_from("<Q", ex, 0x200)[0]:016X}'
        g = games.setdefault(tid, new_game(tid))
        if direct:
            g['direct'] = g['opened'] = True
        else:
            g['pc'].append(n)
        if not g['icon'] and 'exefs' in names:
            smdh = get_bytes(link, f'{GAMES}/{n}/exefs/icon.bin') or b''
            if smdh[:4] == b'SMDH':
                g['name'], g['icon'] = gui_core.smdh_names(smdh)[0] or g['name'], picture(dumps.smdh_icon(smdh))
        g['name'] = g['name'] or ('' if direct else n)
        if 'title.txt' in names:
            for k, v in pairs(text_of(link, f'{GAMES}/{n}/title.txt')):
                if k == 'file':
                    made_from.append(v.split('|')[0].removeprefix('sdmc:'))
                elif k == 'wide' and direct:  # (the loader put its 16:9 patch in the code it prepared)
                    g['wide'] = g['wide'] or v.strip() == '1'
            g['files'] += made_from[:1]  # (the game's own comes first)
            g['more'] += [p for p in made_from[1:] if p.lower().endswith(ROM_EXTS)]  # (not a mod's files, which it lists too)
            g['titled'] = g['titled'] or direct
        if 'layouts.txt' in names:
            body = text_of(link, f'{GAMES}/{n}/layouts.txt') or ''
            g['layouts'] = max(g['layouts'], count_layouts(body))
            g['wide'] = g['wide'] or (not direct and bool(WIDE_LINE.search(body)))  # (a loader game's 16:9 is its title.txt's to say)
    return inside, made_from


def find(link, log=lambda line: None, progress=None):
    """every game on the card, by name: [new_game's dict]. pc: its folders made here; direct: Toronja Loader plays it; opened: it has
    prepared it; files: its .WiiU or .cia there; more: its update's and add-on content's files; mods: [(name, whether it is on)] a loader
    game chooses from; packs: its texture packs that wait; textures: the one that is on ('' without a name), or None; layouts: how many
    of its own; wide: 16:9 is on (a loader game's: its patch is in, or goes in when the loader prepares it)"""
    games, paths, known = {}, [], set()
    for n, is_dir in listing(link, GAMES):
        if is_dir:
            inside, made_from = game_folder(link, n, games)
            paths += inside
            known.update(p.lower() for p in made_from)
    for folder in rom_folders(link):
        paths += [p for p in roms(link, folder) if p not in paths]
    for k, p in enumerate(paths):
        if progress:
            progress(k + 1, len(paths))
        if p.lower() in known:
            continue
        try:
            d = dumps.Dump(p, Remote(link, p))
        except ERRORS as e:
            log(f'{p}: {e}')
            continue
        tid = f'{0x0004000000000000 | d.unique:016X}'
        g = games.setdefault(tid, new_game(tid))
        g['direct'] = True
        if d.kind in ('update', 'dlc'):
            g[d.kind] = True
            g['more'].append(p)
            continue
        g['files'].append(p)
        if not g['icon']:
            try:
                d.read_names()
                g['name'], g['icon'] = d.name or g['name'], d.icon and picture(d.icon)
            except ERRORS:
                pass  # (encrypted: its file's name)
        g['name'] = g['name'] or os.path.splitext(p.rsplit('/', 1)[-1])[0]
    games = {tid: g for tid, g in games.items() if g['pc'] or g['files'] or g['opened']}
    extras(link, games)
    for tid, g in games.items():  # (not prepared, or to be prepared again: the loader puts the patch in unless its choice says no)
        if g['direct'] and not g['titled'] and not g['wide'] and wide.entries(tid):
            g['wide'] = dict(choice(link, tid)[1]).get('wide', '1').strip() != '0'
    return sorted(games.values(), key=lambda g: (g['name'].lower(), g['tid']))


def extras(link, games):
    """what the card has for these games: cheats, mods, textures, a mod's layouts"""
    for n, is_dir in listing(link, card_mods.CHEATS):
        tid = n.upper().removesuffix('.TXT')
        if tid in games:
            body = text_of(link, f'{card_mods.CHEATS}/{n}' + ('/cheats.txt' if is_dir else ''))
            games[tid]['cheats'] = max(games[tid]['cheats'], len(card_mods.cheat_names(body or '')))
    for n, is_dir in listing(link, card_mods.MODS):
        g = games.get(n.upper()) if is_dir else None
        if g:
            there = [f.lower() for f, _d in listing(link, f'{card_mods.MODS}/{n}')]
            g['always'] = any(f in ('romfs', 'romfs_ext', 'exefs', 'luma') + mods.CODE for f in there)
            if 'layouts.txt' in there:
                body = text_of(link, f'{card_mods.MODS}/{n}/layouts.txt') or ''
                g['layouts'], g['wide'] = g['layouts'] + count_layouts(body), g['wide'] or bool(WIDE_LINE.search(body))
    for n, is_dir in listing(link, texmods.TEX):
        g = games.get(n.upper()) if is_dir else None
        names = [f for f, _d in listing(link, f'{texmods.TEX}/{n}')] if g else []
        if names:
            g['textures'] = (texmods.read_text(link, f'{texmods.TEX}/{n}/{texmods.MARK}') if texmods.MARK in names else '') or ''
    for n, is_dir in listing(link, texmods.MODS):
        g = games.get(n.upper()) if is_dir else None
        if not g:
            continue
        on = choice(link, n)[0] if g['direct'] else []
        for f, d in listing(link, f'{texmods.MODS}/{n}'):
            if d and not texmods.is_mod(link, f'{texmods.MODS}/{n}/{f}'):
                g['packs'].append(f)
            elif g['direct'] and (d or f.lower().endswith('.zip')):
                g['mods'].append((f, f in on))


# ---------------------------------------------------------------- what a Toronja Loader game plays with (its choice.txt)
def folder_of(link, tid):
    """a Toronja Loader game's folder, as it is written on the card"""
    return next((f'{GAMES}/{n}' for n, d in listing(link, GAMES) if d and n.lower() == tid.lower()), f'{GAMES}/{tid.lower()}')


def choice(link, tid):
    """(the names of the mods that are on, its other lines)"""
    there = folder_of(link, tid)
    if not any(n == 'choice.txt' for n, _d in listing(link, there)):
        return [], []
    p = pairs(text_of(link, there + '/choice.txt'))
    return [v for k, v in p if k == 'mod'], [(k, v) for k, v in p if k != 'mod']


def look_again(link, tid):
    """Toronja Loader goes over the game's files and mods at its next start"""
    there = folder_of(link, tid)
    if any(n == 'title.txt' for n, _d in listing(link, there)):
        texmods.delete(link, there + '/title.txt')


def write_choice(link, tid, on, rest):
    """a Toronja Loader game's choice.txt as the loader writes it (title.cpp's Choice::save): its update, add-on content and 16:9 patch
    (each on unless it said no), the mods that are on, then a mod's chosen version. The loader looks at everything again"""
    had = dict(rest)
    lines = [(k, '0' if had.get(k, '1').strip() == '0' else '1') for k in ('update', 'dlc', 'wide')] + [('mod', m) for m in on]
    lines += [(k, v) for k, v in rest if k not in ('update', 'dlc', 'wide')]
    put_bytes(link, folder_of(link, tid) + '/choice.txt', ''.join(f'{k}={v}\n' for k, v in lines).encode())
    look_again(link, tid)


def set_mod(link, tid, name, on, log=print):
    """a mod of a Toronja Loader game, on or off"""
    was, rest = choice(link, tid)
    write_choice(link, tid, [m for m in was if m != name] + ([name] if on else []), rest)
    log(tr(f'{name}: {"on" if on else "off"}', f'{name}: {"activado" if on else "desactivado"}'))


# ---------------------------------------------------------------- adding
def probe(path):
    """what a file or folder is, before it is sent: {'kind': 'layouts'|'cheats'|'mod', 'tids', 'names', 'textures', 'built'}, or raises
    mods.ModError"""
    if os.path.isfile(path) and os.path.basename(path).lower() == 'layouts.txt':
        if not count_layouts(card_mods.read_text(path)):
            raise mods.ModError(tr('That layouts.txt has no layouts.', 'Ese layouts.txt no tiene layouts.'))
        return {'kind': 'layouts', 'tids': [], 'names': [], 'textures': 0, 'built': False}
    if os.path.isfile(path) and path.lower().endswith('.txt'):
        return dict(card_mods.probe(path), textures=0, built=False)
    p = mods.probe(path)
    if not p['textures'] and not p['built']:
        raise mods.ModError(tr('No textures, files or patches for a game in there.', 'Ahí no hay texturas, archivos ni parches para un juego.'))
    return dict(p, kind='mod', names=[])


def add(link, g, path, log=print, progress=None):
    """A file or folder into a game of find(): cheats, a layouts.txt, or a mod and its textures. Returns what still has to be built in, in
    words, or ''."""
    tid, info = g['tid'], probe(path)
    if info['tids'] and tid.lower() not in info['tids']:
        others = ', '.join(x.upper() for x in info['tids'][:4])
        raise mods.ModError(tr(f'That is for {others}, not for this game ({tid}).', f'Eso es para {others}, no para este juego ({tid}).'))
    if info['kind'] == 'cheats':
        card_mods.send_cheats(link, path, tid, log)
        return ''
    if info['kind'] == 'layouts':
        own_layouts(link, g, card_mods.read_text(path).replace('\r\n', '\n'), log)
        return ''
    name, left = texmods.default_name(path), ''
    if info['textures']:
        texmods.send(link, path, tid, name + '-tex' if info['built'] else name, log, progress)
        texmods.activate(link, tid, name + '-tex' if info['built'] else name, log, progress)
    if info['built'] and g['pc']:
        try:
            left = card_mods.send_mod(link, path, tid, None, log, progress, card_code(link, f'{GAMES}/{g["pc"][0]}'))[1]
        except mods.ModError:
            if not g['direct']:
                raise
            left = tr('it', 'el mod')
        if g['direct']:
            look_again(link, tid)  # (the mod that is always on is the same one for both)
    if info['built'] and g['direct'] and (not g['pc'] or left):
        send_choice(link, g, path, name, log, progress)
    return left


def card_code(link, folder):
    """(a game's code on the card, its instructions' size), or None"""
    if not {'code.bin', 'exheader.bin'} <= {n for n, _d in listing(link, folder)}:
        return None
    code, ex = get_bytes(link, folder + '/code.bin'), get_bytes(link, folder + '/exheader.bin')
    return (code, struct.unpack_from('<I', ex, 0x18)[0]) if code and ex and len(ex) >= 0x208 else None


def send_choice(link, g, path, name, log=print, progress=None):
    """a mod among the ones a Toronja Loader game chooses from, and on. One with several versions of its patch that can't be told apart
    here is left off: the console asks for the version when it is turned on there"""
    tid = g['tid']
    m = mods.Mod(path, int(tid, 16))
    try:
        several = len(m.variants) > 1
        known = card_code(link, folder_of(link, tid)) if several and g['opened'] else None
        if known:
            try:
                m.pick(known[0])
                several = False
            except mods.ModError:
                pass
        files = []
        for root in m.variants if several else [m.root]:
            if several:
                m.use(root)
            files += [((root + '/' if several else '') + rel, member) for rel, member in m.files.items()
                      if rel.lower().startswith(('romfs/', 'romfs_ext/')) or rel.lower() == 'layouts.txt'
                      or rel.lower().removeprefix('exefs/') in mods.CODE + ('exheader.bin',)]
        there = texmods.card_tid(link, texmods.MODS, tid)
        name = next((n for n, d in listing(link, there) if d and n.lower() == name.lower()), name)
        dst = f'{there}/{name}'
        if texmods.is_dir(link, dst):
            log(tr(f'"{name}" was there already: replacing it.', f'Ya había un «{name}»: se reemplaza.'))
            texmods.delete_tree(link, dst)
        total, done = sum(m.size(x) for _, x in files) or 1, 0
        for rel, member in sorted(files):
            with m.open(member) as f:
                send_file(link, f, f'{dst}/{rel}', (lambda d, _t, base=done: progress(base + d, total)) if progress else None)
            done += m.size(member)
        log(tr(f'{len(files)} files in {dst}', f'{len(files)} archivos en {dst}'))
        if several:
            look_again(link, tid)
            log(tr('It has several versions: turn it on at the console (X on the game), which asks for yours.',
                   'Trae varias versiones: actívalo en la consola (X sobre el juego), que pregunta cuál es la tuya.'))
            return
        set_mod(link, tid, name, True, log)
        body = next((m.read(x).decode('utf-8', 'replace') for rel, x in files if rel.lower() == 'layouts.txt'), None)
        if body:  # (the console reads a mod's layouts only when it is the one always on)
            own_layouts(link, g, body.replace('\r\n', '\n'), log, beside=True)
    finally:
        m.close()


# ---------------------------------------------------------------- layouts and 16:9
def layout_folders(link, g):
    """where a game's layouts.txt goes: [(its folder, whether it is one made here)], one of each kind (a Toronja Loader game's is made
    if it was never opened). Only one made here has the 16:9 layouts in that file: the loader adds them itself to a game it patched"""
    return [(f'{GAMES}/{n}', True) for n in g['pc']] + ([(folder_of(link, g['tid']), False)] if g['direct'] else [])


def layouts_in(link, folder):
    """a folder's layouts.txt, '' without one"""
    return (text_of(link, folder + '/layouts.txt') or '') if any(n == 'layouts.txt' for n, _d in listing(link, folder)) else ''


def own_layouts(link, g, body=None, log=print, beside=False):
    """your layouts (or a layouts.txt's text) into a game, its 16:9 part as it was. beside: after the ones it has, not instead of them.
    Returns how many"""
    lays = layouts.text(layouts.load()) if body is None else layouts.WIDE_PART.sub('', body)
    is_wide = bool(WIDE_LINE.search(body or ''))
    lays = WIDE_LINE.sub('# wide: below', lays)
    for there, is_pc in layout_folders(link, g):
        old = layouts_in(link, there)
        has = layouts.WIDE_PART.sub('', old) if beside else ''
        body = has if lays in has else has + ('' if not has or has.endswith('\n') else '\n') + lays
        kind = 0 if not is_pc else layouts.wide_kind(old) or int(is_wide or bool(WIDE_LINE.search(old)))
        put_bytes(link, there + '/layouts.txt', layouts.for_game(body, kind).encode())
    log(f'{g["name"] or g["tid"]}: {count_layouts(lays)} layouts')
    return count_layouts(lays)


def wide_layouts(link, g, on):
    """the 16:9 part of a game's layouts.txt, as it is now, or none. One that a patch brought by hand has in the mods folder too"""
    for there, is_pc in layout_folders(link, g):
        old = layouts_in(link, there)
        # (a port whose patch follows the layout, "wide = 2", keeps that kind)
        body = layouts.for_game(WIDE_LINE.sub('# wide: below', layouts.WIDE_PART.sub('', old)), (layouts.wide_kind(old) or 1) if on and is_pc else 0)
        if body != old:
            put_bytes(link, there + '/layouts.txt', body.encode())
    there = texmods.card_tid(link, card_mods.MODS, g['tid'])
    old = layouts_in(link, there)
    if layouts.WIDE_PART.search(old):
        put_bytes(link, there + '/layouts.txt', layouts.for_game(old, layouts.wide_kind(old) if on else 0).encode())


def ips_records(patch):
    """[(offset, bytes)] of an IPS or IPS32 patch, its runs written out"""
    big = patch[:5] == b'IPS32'
    if not big and patch[:5] != b'PATCH':
        raise mods.ModError('code.ips isn\'t an IPS patch.')
    out, at, w, end = [], 5, 4 if big else 3, b'EEOF' if big else b'EOF'
    while patch[at:at + len(end)] != end:
        off, size = int.from_bytes(patch[at:at + w], 'big'), int.from_bytes(patch[at + w:at + w + 2], 'big')
        at += w + 2
        if at >= len(patch):
            raise mods.ModError('code.ips ends early.')
        if size:
            out.append((off, patch[at:at + size]))
            at += size
        else:
            out.append((off, patch[at + 2:at + 3] * int.from_bytes(patch[at:at + 2], 'big')))
            at += 3
    return out


def ips_write(records):
    """an IPS, or an IPS32 where a place needs it ("EOF" is a place an IPS can't say)"""
    pieces = [(off + k, b[k:k + 0xFFFF]) for off, b in records for k in range(0, len(b), 0xFFFF)]
    big = any(off >= 1 << 24 or off == 0x454F46 for off, _b in pieces)
    return (b'IPS32' if big else b'PATCH') + b''.join(off.to_bytes(4 if big else 3, 'big') + len(b).to_bytes(2, 'big') + b for off, b in pieces) \
        + (b'EEOF' if big else b'EOF')


def changes_of(entry):
    """an included patch's changes as a code.ips has them"""
    return [(a - wide.BASE, struct.pack('<I', n)) for a, _o, n in entry['words']]


def has_wide(code, entries):
    return any(all(code[a:a + 4] == b for a, b in changes_of(e)) for e in entries)


def loader_wide(link, g, on):
    """16:9 for a game Toronja Loader plays: the loader has the same patches and puts the game's in when it prepares it, with its two
    layouts, unless its choice.txt says wide=0. The patch this tool left among the game's mods before that goes away"""
    tid = g['tid']
    was, rest = choice(link, tid)
    there = texmods.card_tid(link, texmods.MODS, tid)
    if any(d and n == WIDE_MOD for n, d in listing(link, there)):
        texmods.delete_tree(link, f'{there}/{WIDE_MOD}')
    write_choice(link, tid, [m for m in was if m != WIDE_MOD], [(k, v) for k, v in rest if k != 'wide'] + [('wide', '1' if on else '0')])


def set_wide(link, g, on=True, log=print):
    """The included 16:9 patch and its two layouts, for a game on the card. A Toronja Loader game takes any: the loader puts it in; one
    made here only a patch that changes nothing but numbers its code loads (else it is built in: wide.py)."""
    tid, entries = g['tid'], wide.entries(g['tid'])
    at = texmods.card_tid(link, card_mods.MODS, tid) + '/exefs'  # (the mod that is always on)
    there = [n for n, _d in listing(link, at)]
    old = ips_records(get_bytes(link, at + '/code.ips') or b'') if 'code.ips' in there else []
    if not on:
        if g['direct']:
            loader_wide(link, g, False)
        ours = [r for e in entries for r in changes_of(e)]
        left = [r for r in old if r not in ours]
        if old and not left:
            texmods.delete(link, at + '/code.ips')
            if not [n for n in there if n != 'code.ips']:
                texmods.delete(link, at, folder=True)
        elif len(left) < len(old):
            put_bytes(link, at + '/code.ips', ips_write(left))
        if len(left) < len(old) and g['direct']:
            look_again(link, tid)
        codes = [card_code(link, f'{GAMES}/{n}') for n in g['pc']] if entries else []
        if any(k and has_wide(k[0], entries) for k in codes):
            raise mods.ModError(tr('This game was built with 16:9: turn it off in "Build a game" and build it again.',
                                   'Este juego se compiló con 16:9: apágalo en «Compilar un juego» y compílalo de nuevo.'))
        wide_layouts(link, g, False)
        log(tr('16:9: off', '16:9: apagado'))
        return
    if not entries:
        raise mods.ModError(tr('There is no included 16:9 patch for this game. One of your own can be added as a mod.',
                               'No hay un parche 16:9 incluido para este juego. Uno tuyo se puede agregar como mod.'))
    if g['direct']:
        # (the code the loader prepared says which version it is, when no mod of the game's has changed it)
        known = card_code(link, folder_of(link, tid)) if g['opened'] and not choice(link, tid)[0] and not g['always'] else None
        if known and not has_wide(known[0], entries) and not wide.included(known[0], tid):
            raise mods.ModError(tr('The included 16:9 patch is for another version of this game.', 'El parche 16:9 incluido es para otra versión de este juego.'))
        loader_wide(link, g, True)
    for folder in [f'{GAMES}/{n}' for n in g['pc']]:
        known = card_code(link, folder)
        if not known:
            raise mods.ModError(tr('This game\'s folder on the card has no code: send the game again.',
                                   'La carpeta de este juego en la tarjeta no tiene su código: envía el juego de nuevo.'))
        code, text = known
        if has_wide(code, entries):
            continue  # (built with it, or a mod that has it)
        e = wide.included(code, tid)
        if not e:
            raise mods.ModError(tr('The included 16:9 patch is for another version of this game.', 'El parche 16:9 incluido es para otra versión de este juego.'))
        ours = changes_of(e)
        if all(r in old for r in ours):
            continue
        if not card_mods.code_fits(code, text, ips_write(ours)):
            raise mods.ModError(tr('This game\'s 16:9 patch changes its instructions: turn it on in "Build a game" and build it again.',
                                   'El parche 16:9 de este juego cambia sus instrucciones: actívalo en «Compilar un juego» y compílalo de nuevo.'))
        if 'code.bps' in there:
            raise mods.ModError(tr('The card has a code.bps for this game: build the 16:9 patch in.', 'La tarjeta ya tiene un code.bps de este juego: pon el parche 16:9 al compilarlo.'))
        old = [r for r in old if r not in ours] + ours
        put_bytes(link, at + '/code.ips', ips_write(old))
    wide_layouts(link, g, True)
    log(tr('16:9: on, with its two layouts', '16:9: activado, con sus dos layouts'))


# ---------------------------------------------------------------- a Toronja Loader game's shaders
SHADER_WORK = os.path.join(os.path.dirname(os.path.dirname(HERE)), 'build_switch', 'card_shaders')


def card_targets(link):
    """the kinds of console a card has been in, by the folder each one's renderer keeps its own compiles in"""
    names = {n.lower() for n, d in listing(link, '/WiiU-nx') if d}
    return [t for t, folder in (('switch', 'dksh'), ('switch2', 'dksh2')) if folder in names]


def local_copy(link, path, work, log, progress=None):
    """a file of the card as one of this PC's: where it is, in a card that is in this PC; else a copy in work"""
    if isinstance(link, console_link.CardLink):
        return link._p(path)
    out = os.path.join(work, os.path.basename(path))
    log(tr(f'Copying {path} from the console', f'Copiando {path} desde la consola'))
    link.get(path, out)
    return out


def extract_from_card(link, g, game_dir, keys, log, progress=None):
    """A Toronja Loader game's files as a game folder of this PC (what Build a game extracts): its program and RomFS and its update's,
    from the .WiiU or .cia on the card. Nothing is done when the folder was made from the same files. An encrypted one needs your WiiU's
    keys on this PC, as building it would"""
    import decrypt
    import hashlib
    import json
    import shutil
    tid = g['tid']
    if not g['files']:
        raise mods.ModError(tr('The card has no .WiiU or .cia of this game.', 'La tarjeta no tiene un .WiiU o .cia de este juego.'))
    update_on = dict(choice(link, tid)[1]).get('update', '1').strip() != '0'
    sources = [g['files'][0]] + ([p for p in g['more']] if update_on else [])
    stamp = hashlib.sha1()
    for p in sources:
        stamp.update(p.encode() + b'\0' + link.read_at(p, 0, 0x4000))
    stamp, note = stamp.hexdigest(), os.path.join(game_dir, 'from_card.txt')
    try:
        if open(note).read().strip() == stamp and os.path.exists(os.path.join(game_dir, 'info.json')):
            return
    except OSError:
        pass
    decrypt.use_keys(keys)
    work = game_dir.rstrip('/\\') + '_files'
    shutil.rmtree(work, ignore_errors=True)
    shutil.rmtree(game_dir, ignore_errors=True)
    os.makedirs(work)
    os.makedirs(game_dir)
    opened = []
    try:
        def plain_of(path, kind):
            try:
                d = dumps.Dump(local_copy(link, path, work, log))
            except dumps.DumpError as e:
                raise mods.ModError(f'{path}: {e}')
            opened.append(d)
            if d.kind != kind:
                return None, None
            if not d.encrypted():
                return d, d
            if not decrypt.have_keys(keys):
                raise mods.ModError(tr(f'{os.path.basename(path)} is encrypted: put boot9.bin and seeddb.bin from your WiiU in '
                                       f'{keys or decrypt.KEYS_DEFAULT} to compile its shaders here.',
                                       f'{os.path.basename(path)} está cifrado: pon boot9.bin y seeddb.bin de tu WiiU en '
                                       f'{keys or decrypt.KEYS_DEFAULT} para compilar aquí sus shaders.'))
            try:
                p = dumps.Dump(decrypt.to_plain(d.path, os.path.join(work, kind), kind))
            except decrypt.DecryptError as e:
                raise mods.ModError(str(e))
            opened.append(p)
            return d, p
        game = next((x for x in (plain_of(sources[0], k) for k in ('game', 'demo')) if x[0]), None)
        if not game:
            raise mods.ModError(tr(f'{sources[0]} is not a game.', f'{sources[0]} no es un juego.'))
        log(tr(f'{tid}: reading the game\'s files', f'{tid}: leyendo los archivos del juego'))
        dumps.extract_program(game[1], game_dir, progress)
        for path in sources[1:]:
            update = plain_of(path, 'update')
            if update[0] and update[0].unique == game[0].unique:
                dumps.add_update(update[0], update[1], game_dir, progress)
                log(tr(f'with its update v{update[0].version}', f'con su actualización v{update[0].version}'))
                break
        info = json.load(open(os.path.join(game_dir, 'info.json')))
        if info['program_id'].lower() != tid.lower():  # (dk_shaders names the game's pack by it)
            info['program_id'] = tid.lower()
            with open(os.path.join(game_dir, 'info.json'), 'w') as o:
                json.dump(info, o, indent=1)
        with open(note, 'w') as o:
            o.write(stamp + '\n')
    finally:
        for d in opened:
            d.f.close()
        shutil.rmtree(work, ignore_errors=True)


def met_on_card(link, tid, root):
    """what the game's runs on the console met (the states it drew with), into a folder laid out as the card is: prepare reads it"""
    there = f'/WiiU-nx/cache/{tid.lower()}'
    names = [n for n, d in listing(link, there) if not d]
    if not names:
        there = next((f'/WiiU-nx/cache/{n}' for n, d in listing(link, '/WiiU-nx/cache') if d and n.lower() == tid.lower()), there)
        names = [n for n, d in listing(link, there) if not d]
    out = os.path.join(root, 'WiiU-nx', 'cache', tid.lower())
    os.makedirs(out, exist_ok=True)
    for n in names:
        if n == 'fs_keys.bin' or (n.startswith('vs_') and n.endswith('.glsl')):
            try:
                link.get(f'{there}/{n}', os.path.join(out, n))
            except ftplib.all_errors:
                pass
    return there


def shaders(link, g, targets=None, keys=None, log=print, progress=None, jobs=8):
    """Every shader a Toronja Loader game's files show, compiled on this PC and added to the game's pack on the card: what a port made
    here carries from its build, so the console doesn't meet them one by one. targets: 'switch', 'switch2' or both (the kinds of
    console the card has been in, when not said). What the pack already had stays. Returns {target: (shaders in the pack, new ones)}"""
    import shutil
    import dk_shaders
    tid = g['tid']
    if not g['direct']:
        raise mods.ModError(tr('A game built here has its shaders from its build.', 'Un juego compilado aquí ya trae los shaders de su compilación.'))
    targets = targets or card_targets(link)
    if not targets:
        raise mods.ModError(tr('Say which console they are for: switch or switch2 (this card has not been in either with deko3d or drako3d).',
                               'Di para qué consola son: switch o switch2 (esta tarjeta no ha estado en ninguna con deko3d o drako3d).'))
    base = os.path.join(SHADER_WORK, tid.lower())
    game_dir, met = os.path.join(base, 'game').replace('\\', '/'), os.path.join(base, 'card')
    os.makedirs(base, exist_ok=True)
    extract_from_card(link, g, game_dir, keys, log, progress)
    shutil.rmtree(met, ignore_errors=True)
    there = met_on_card(link, tid, met)
    result = {}
    for target in targets:
        dk_shaders.set_target(target)
        out = os.path.join(base, 'dksh2' if target == 'switch2' else 'dksh').replace('\\', '/')
        log(tr(f'{tid}: compiling for the {"Switch 2" if target == "switch2" else "Switch"}',
               f'{tid}: compilando para {"Switch 2" if target == "switch2" else "Switch"}'))
        _n, _done, failed = dk_shaders.prepare(game_dir, out, jobs, 2000, met + os.sep)
        if hasattr(link, '_reconnect'):  # (minutes with nothing asked of it: an FTP server has hung up by now)
            link._reconnect()
        pack = os.path.join(base, 'pack_' + target)
        shutil.rmtree(pack, ignore_errors=True)
        dk_shaders.write_game_pack(out, pack)
        new = dk_shaders.read_pack(f'{pack}/{dk_shaders.PACK}.bin', f'{pack}/{dk_shaders.PACK}.idx')
        old = {}
        if {dk_shaders.PACK + '.bin', dk_shaders.PACK + '.idx'} <= {n for n, _d in listing(link, there)}:
            link.get(f'{there}/{dk_shaders.PACK}.bin', f'{pack}/old.bin')
            link.get(f'{there}/{dk_shaders.PACK}.idx', f'{pack}/old.idx')
            old = dk_shaders.read_pack(f'{pack}/old.bin', f'{pack}/old.idx')
        added = len(set(new) - set(old))
        if added or not old:
            dk_shaders.write_pack_files({**old, **new}, f'{pack}/all.bin', f'{pack}/all.idx')
            link.put(f'{pack}/all.bin', f'{there}/{dk_shaders.PACK}.bin', progress)
            link.put(f'{pack}/all.idx', f'{there}/{dk_shaders.PACK}.idx')
        shutil.rmtree(pack, ignore_errors=True)
        result[target] = (len({**old, **new}), added)
        log(tr(f'{g["name"] or tid}: {added} new shaders in its pack, {result[target][0]} in all' + (f' ({failed} did not compile)' if failed else ''),
               f'{g["name"] or tid}: {added} shaders nuevos en su pack, {result[target][0]} en total' + (f' ({failed} no compilaron)' if failed else '')))
    dk_shaders.set_target('switch')
    return result


# ---------------------------------------------------------------- the command line
def about(g):
    """a game's line for the list"""
    has = [tr('made on the PC', 'hecho en la PC')] if g['pc'] else []
    has += ['Toronja Loader'] if g['direct'] else []
    has += [tr(f'{g["cheats"]} cheats', f'{g["cheats"]} trucos')] if g['cheats'] else []
    has += [tr('a mod always on', 'un mod siempre activo')] if g['always'] else []
    has += [f'{"+" if on else "-"}{n}' for n, on in g['mods']]
    has += [tr('textures', 'texturas') + (f' ({g["textures"]})' if g['textures'] else '')] if g['textures'] is not None else []
    has += [f'{g["layouts"]} layouts'] if g['layouts'] else []
    return ', '.join(has + (['16:9'] if g['wide'] else []))


def main():
    a = sys.argv[1:]
    what = (a[1:2] or ['list'])[0]
    needs = {'list': 1, 'add': 4, 'layouts': 3, 'wide': 3, 'mod': 5, 'shaders': 3}
    if not a or a[0] in ('-h', '--help') or what not in needs or len(a) < needs[what]:
        sys.exit(__doc__)
    link = console_link.open_link(a[0])
    try:
        games = find(link, print)
        if what == 'list':
            for g in games:
                print(f'{g["tid"]}  {g["name"]}: {about(g)}')
            print(tr(f'{len(games)} games', f'{len(games)} juegos'))
            return 0
        mine = games if what == 'layouts' and a[2] == 'all' else [g for g in games if g['tid'] == a[2].upper()]
        if not mine:
            sys.exit(tr('That game isn\'t on the card.', 'Ese juego no está en la tarjeta.'))
        for g in mine:
            if what == 'add':
                for p in a[3:]:
                    left = add(link, g, p)
                    if left:
                        print(tr(f'To have all of it in the one made here, add the mod to its build: {left} changes the game\'s code.',
                                 f'Para tenerlo completo en el hecho aquí, agrega el mod al compilarlo: {left} cambia el código del juego.'))
            elif what == 'layouts':
                own_layouts(link, g)
            elif what == 'wide':
                set_wide(link, g, a[3:4] != ['off'])
            elif what == 'shaders':
                keys = next((x.split('=', 1)[1] for x in a[3:] if x.startswith('--keys=')), None)
                other = [x.split('=', 1)[1] for x in a[3:] if x.startswith('--else=')]
                shaders(link, g, [x for x in a[3:] if x in ('switch', 'switch2')] or card_targets(link) or other or None, keys)
            else:
                set_mod(link, g['tid'], a[3], a[4] == 'on')
    except mods.ModError as e:
        sys.exit(str(e))
    finally:
        link.close()
    return 0


if __name__ == '__main__':
    sys.exit(main())
