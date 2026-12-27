"""16:9 for the top screen: a patch that makes the game's own camera wider, put into its code before a build.

The WiiU's top screen is 5:3, so on a 16:9 picture it leaves a band or is stretched. A game's camera keeps its proportions in a few
numbers or instructions; with those changed it shows more of the scene at the sides. Four choices, kept in <game folder>/wide.json:

    off         the game as it is
    included    the patch WiiU-nx has for this game (wide_patches.json), if it has one that fits this version of it
    <a file>    your own: a code .ips or .bps, or a mod's folder or zip with one
    layouts     no patch: the game, or a mod of it, already draws 16:9 by itself; only its layouts are told

An included patch is on only in the layouts with a 16:9 top screen: "16:9 top only" and "16:9 with touch screen", which the game then
has, and any of your own drawn so. Every other layout keeps the game's own picture, since a wider one can show glitches. For that the
patch stays out of code.bin: the fast build method translates its places both ways (translator.py), and the console writes the patch's
words or the game's own into the game's memory as the layout changes (frontend_switch.cpp's wide_follow_layout). wide.json keeps the
words ("live") and layouts.txt says "wide = 2". A game with such a patch has it on from its first build, until "off" is chosen for it.

Where that can't be done (the other build methods, a patch with an instruction the translator can't make both ways, your own patch,
"layouts"), the change is made in code.bin itself and can be taken back: what was there is kept in wide.json. The game's layouts.txt
then says "wide = 1" (layouts.py), and the console gives its top screen 16:9 in every layout (port/switch/layouts_switch.h).

    python tools/switch/wide.py <game folder>                         what it has, and whether there is an included patch
    python tools/switch/wide.py <game folder> off|included|layouts|<patch>

wide_patches.json names no game: each entry has a hash of the title id it is for, and the places it changes with what each held
before and a checksum of the code around them, so it goes only into the code it was made for (with or without a mod).
"""
import hashlib
import json
import os
import struct
import sys
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(HERE)), 'builder'))
import mods  # noqa: E402
from texmods import tr  # noqa: E402

PATCHES = os.path.join(HERE, 'wide_patches.json')
BASE = 0x100000   # where a game's code.bin is loaded: the patches have addresses
AROUND = 32       # bytes each side of a change that the checksum covers
CHOICES = ('off', 'included', 'layouts')


def game_key(tid):
    return hashlib.sha256(f'WiiU-nx {int(tid, 16):016x}'.encode()).hexdigest()[:16]


def title_id(game_dir):
    try:
        with open(os.path.join(game_dir, 'exheader.bin'), 'rb') as f:
            f.seek(0x200)
            return f'{struct.unpack("<Q", f.read(8))[0]:016X}'
    except (OSError, struct.error):
        return None


def around(code, words):
    """a checksum of the code beside every change, the changed words themselves left out"""
    skip = {a - BASE + k for a, _o, _n in words for k in range(4)}
    crc = 0
    for a, _o, _n in words:
        at = a - BASE
        crc = zlib.crc32(bytes(code[i] for i in range(max(0, at - AROUND), min(len(code), at + 4 + AROUND)) if i not in skip), crc)
    return crc


def entries(tid):
    """the included patches for this title id: one for each version of its code they were made for"""
    try:
        with open(PATCHES, encoding='utf-8') as f:
            known = json.load(f)
    except (OSError, ValueError):
        return []
    key = game_key(tid) if tid else None
    return [dict(e, words=[tuple(int(x, 16) for x in w) for w in e['words']]) for e in known if e['game'] == key]


def included(code, tid):
    """the included patch that fits this code (as it was before any 16:9 patch), or None"""
    for e in entries(tid):
        if all(BASE <= a <= BASE + len(code) - 4 and struct.unpack_from('<I', code, a - BASE)[0] == o for a, o, _n in e['words']) \
                and around(code, e['words']) == int(e['around'], 16):
            return e
    return None


def switchable(w):
    """a word that, as an instruction, the translator can make both ways (port/translator/translate.h's switchable): always run, a
    plain operation between registers or with a number, no flags set, pc nowhere in it"""
    op = w >> 21 & 15
    return (w >> 28 == 14 and not w & 0x0C000000 and not w & 0x00100000 and not 8 <= op <= 11 and (w >> 12 & 15) != 15
            and (w >> 16 & 15) != 15 and bool(w & 0x02000000 or ((w & 15) != 15 and (w & 0x90) != 0x90)))


def can_switch(words):
    """the patch can be turned on and off while the game runs (Toronja Loader has the same rule): a word that looks like an
    instruction on either side has to be one the translator makes both ways; a number, such as 1.667 or 400.0, doesn't look like one"""
    return all(not (o >> 28 == 14 or n >> 28 == 14) or (switchable(o) and switchable(n)) for _a, o, n in words)


def live_words(game_dir):
    """[(address, the game's word, the patch's)] of a patch that is turned on and off with the layout; [] when the game has none"""
    state = read_state(game_dir)
    return [tuple(w) for w in state.get('live', [])] if state.get('use') == 'included' else []


def read_state(game_dir):
    try:
        with open(os.path.join(game_dir, 'wide.json'), encoding='utf-8') as f:
            return json.load(f)
    except (OSError, ValueError):
        return {}


def default_on(game_dir):
    """a game nobody has chosen for yet starts with its included patch on, when it has one that follows the layout: only the two 16:9
    layouts it adds are wide then, and every other one is the game as it was made"""
    tid = title_id(game_dir)
    if not entries(tid):
        return False
    try:
        with open(os.path.join(game_dir, 'code.bin'), 'rb') as f:
            e = included(f.read(), tid)
    except OSError:
        return False
    return bool(e) and can_switch(e['words'])


def use(game_dir, live=True):
    """'off', 'included', 'layouts' or 'own'. With no choice made yet: 'included' for a game default_on says so for, when the build
    can turn the patch on and off with the layout (live: the fast method), else 'off'"""
    u = read_state(game_dir).get('use')
    if u is None and live and default_on(game_dir):
        return 'included'
    return u if u in ('included', 'layouts', 'own') else 'off'


def without(code, state):
    """(the code with an earlier 16:9 patch taken back, whether it was in)"""
    undo = [(a, bytes.fromhex(o), bytes.fromhex(n)) for a, o, n in state.get('undo', [])]
    if not undo or any(code[a:a + len(o)] == o for a, o, _n in undo):
        return code, False  # (none, or the game was extracted again since: its code is the one before)
    if any(code[a:a + len(n)] != n for a, _o, n in undo):
        raise mods.ModError(tr('The game\'s code changed since its 16:9 patch went in: extract the game again.',
                               'El código del juego cambió desde que se le puso el parche 16:9: vuelve a extraer el juego.'))
    out = bytearray(code)
    for a, o, _n in undo:
        out[a:a + len(o)] = o
    return bytes(out), True


def read_patch(path, tid, code):
    """(the bytes of a code patch, whether it is a BPS) from an .ips or .bps, or a mod's folder or zip that has one"""
    if os.path.isfile(path) and path.lower().endswith(('.ips', '.bps')):
        with open(path, 'rb') as f:
            return f.read(), path.lower().endswith('.bps')
    m = mods.Mod(path, int(tid, 16) if tid else None)
    try:
        if len(m.variants) > 1:  # (one folder for each version of the game)
            m.pick(code)
        kind = (m.code or '').lower()
        if not kind.endswith(('.ips', '.bps')):
            raise mods.ModError(tr('No code.ips or code.bps in there.', 'Ahí no hay un code.ips ni un code.bps.'))
        return m.read(m.code), kind.endswith('.bps')
    finally:
        m.close()


def changes(old, new):
    """[(offset, what was there, what is there now)], bytes that changed and are near each other together"""
    out = []
    at = [i for i in range(0, len(old), 4096) if old[i:i + 4096] != new[i:i + 4096]]
    last = None
    for page in at:
        for i in range(page, min(page + 4096, len(old))):
            if old[i] != new[i]:
                if last is not None and i - out[-1][1] <= 8:
                    out[-1][1] = i + 1
                else:
                    out.append([i, i + 1])
                last = i
    return [(a, old[a:b], new[a:b]) for a, b in out]


def choose(game_dir, choice=None, log=print, live=False):
    """Puts the choice into the game's code.bin and wide.json (None: what wide.json already says, put in again if the game was
    extracted since). live: the build can turn a patch on and off with the layout (the fast method), so an included patch that allows
    it stays out of code.bin. Returns whether code.bin changed."""
    state = read_state(game_dir)
    tid = title_id(game_dir)
    path = None
    asked = choice is not None
    if choice is None:
        choice = use(game_dir, live)
    elif choice not in CHOICES and choice != 'own':
        path, choice = choice, 'own'
    code_path = os.path.join(game_dir, 'code.bin')
    with open(code_path, 'rb') as f:
        now = f.read()
    plain, _was = without(now, state)
    new, kept, name, switched = plain, None, '', []
    if choice == 'included':
        e = included(plain, tid)
        if not e:
            raise mods.ModError(tr('The included 16:9 patch is for another version of this game.', 'El parche 16:9 incluido es para otra versión de este juego.')
                                if entries(tid) else tr('There is no included 16:9 patch for this game.', 'No hay un parche 16:9 incluido para este juego.'))
        if live and can_switch(e['words']):
            switched = [list(w) for w in e['words']]
        else:
            out = bytearray(plain)
            for a, _o, n in e['words']:
                struct.pack_into('<I', out, a - BASE, n)
            new = bytes(out)
    elif choice == 'own':
        own = path or next((p for p in (os.path.join(game_dir, 'wide_patch' + x) for x in ('.ips', '.bps')) if os.path.isfile(p)), None)
        if not own:
            raise mods.ModError(tr('No 16:9 patch of yours was chosen for this game.', 'No has elegido un parche 16:9 tuyo para este juego.'))
        kept, bps = read_patch(own, tid, plain)
        name = os.path.basename(os.path.normpath(path)) if path else state.get('name', '')
        new = (mods.apply_bps if bps else mods.apply_ips)(plain, kept)
        if len(new) != len(plain):
            raise mods.ModError(tr('That patch adds code to the game: add it as a mod, and choose "the game already does it" here.',
                                   'Ese parche le agrega código al juego: agrégalo como mod y elige aquí «el juego ya lo hace».'))
        if new == plain:
            raise mods.ModError(tr('That patch changes nothing in this game\'s code.', 'Ese parche no cambia nada en el código de este juego.'))
        for x in ('.ips', '.bps'):
            if os.path.isfile(os.path.join(game_dir, 'wide_patch' + x)) and x != ('.bps' if bps else '.ips'):
                os.remove(os.path.join(game_dir, 'wide_patch' + x))
        with open(os.path.join(game_dir, 'wide_patch' + ('.bps' if bps else '.ips')), 'wb') as f:
            f.write(kept)
    record = {'use': choice, 'name': name, 'undo': [[a, o.hex(), n.hex()] for a, o, n in changes(plain, new)]}
    if switched:
        record['live'] = switched
    mark = os.path.join(game_dir, 'wide.json')
    if new != now:  # (wide.json first: with the code written and no record of it, the patch couldn't be taken back)
        write(mark, json.dumps(record).encode())
        write(code_path, new)
    elif choice == 'off' and not state and not (asked and default_on(game_dir)):
        return False  # (nothing to keep; but "off" asked for where the patch would be on by itself is kept)
    elif record != state:
        write(mark, json.dumps(record).encode())
    said = {'off': tr('off', 'apagado'), 'included': tr('the included patch', 'el parche incluido'), 'own': name or tr('your own patch', 'tu parche'),
            'layouts': tr('only the layouts', 'solo los layouts')}[choice]
    log(tr(f'16:9: {said}', f'16:9: {said}') + (f' ({len(record["undo"])} ' + tr('places of the code', 'lugares del código') + ')' if record['undo'] else '')
        + (tr(', on only in the 16:9 layouts', ', activo solo en los layouts 16:9') if switched else ''))
    return new != now


def extracted(game_dir):
    """the game was extracted again: its code is a new one with no patch in it. The choice stays, and the next build puts it in"""
    state = read_state(game_dir)
    if state.get('undo'):
        write(os.path.join(game_dir, 'wide.json'), json.dumps(dict(state, undo=[])).encode())


def write(path, data):
    with open(path + '.tmp', 'wb') as f:
        f.write(data)
    os.replace(path + '.tmp', path)


def about(game_dir, tid=None):
    """(what the folder uses, whether there is an included patch: 'yes', 'other' (for another version) or 'no')"""
    tid = tid or title_id(game_dir)
    if not entries(tid):
        return use(game_dir), 'no'
    try:
        with open(os.path.join(game_dir, 'code.bin'), 'rb') as f:
            code, _ = without(f.read(), read_state(game_dir))
    except OSError:
        return 'off', 'yes'  # (not extracted yet: known when it is)
    except mods.ModError:
        return use(game_dir), 'other'
    return use(game_dir), 'yes' if included(code, tid) else 'other'


def main():
    if len(sys.argv) not in (2, 3) or not os.path.isfile(os.path.join(sys.argv[1], 'code.bin')):
        sys.exit(__doc__)
    try:
        if len(sys.argv) == 3:
            choose(sys.argv[1], sys.argv[2])
        u, has = about(sys.argv[1])
        print(f'{u}; included patch: {has}')
    except mods.ModError as e:
        sys.exit(str(e))


if __name__ == '__main__':
    main()
