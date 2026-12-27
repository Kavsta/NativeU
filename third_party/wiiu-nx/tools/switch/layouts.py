"""Your own screen layouts: where the WiiU's two screens go in the console's 1280x720 picture (the same on a Switch and a Switch 2).

The window's Layouts section edits them; they are kept in ~/.WiiU-nx/layouts.json. The ones marked to go with the games are written
to each game's layouts.txt, which the build lays out on the card (WiiU-nx/games/<name>/layouts.txt) and the game reads at start
(port/switch/layouts_switch.h), after the eight layouts every game has. Nothing is compiled: a layouts.txt put on the card later
gives a game already there the new layouts.

    python tools/switch/layouts.py list                         your layouts
    python tools/switch/layouts.py text                         the layouts.txt the marked ones make
    python tools/switch/layouts.py send <card or ftp://host:port or ttx://host:port> [game ...]
                                                                that file into the games on a console (every game there, or the named)
"""
import json
import os
import re
import sys

W, H = 1280, 720
SCREEN = {'top': (400, 240), 'bottom': (320, 240)}  # the WiiU's own sizes: 5:3 and 4:3
MAX_SENT = 12      # layouts_switch.h: MAX_LAYOUTS less the eight built in, the one a 16:9 game has and a few for a mod's
MAX_SCREENS = 8    # layouts_switch.h: MAX_ITEMS
MIN_W = 64
MIN_OPACITY = 10   # per cent: a screen less opaque than this can't be found again in the editor or the game
BUILT_IN = ('Side by side', 'Large top', 'Large bottom', 'Top only', 'Bottom only', 'Stacked', 'Upright (right up)', 'Upright (left up)')

HOME = os.path.join(os.path.expanduser('~'), '.WiiU-nx')
PATH = os.path.join(HOME, 'layouts.json')


def clean_name(name):
    """as the console's menu can show it: ASCII, 24 characters at most"""
    out = ''.join(c if 32 <= ord(c) < 127 else '?' for c in (name or '').replace('=', '-').replace('#', ' ')).strip()
    return out[:24].strip() or 'Layout'


def opacity_of(item):
    """a screen's opacity in per cent, 10 to 100 (100 when it has none: every layout made before screens had one)"""
    try:
        return max(MIN_OPACITY, min(100, int(round(float(item.get('opacity', 100))))))
    except (TypeError, ValueError):
        return 100


def turn_of(item):
    """a screen's turn clockwise in degrees: 0, 90, 180 or 270 (0 when it has none)"""
    try:
        return (int(round(float(item.get('turn', 0)) / 90)) % 4) * 90
    except (TypeError, ValueError, AttributeError):
        return 0


def is_wide(item):
    """a top screen asked for at 16:9 (for the games whose camera is: wide.py)"""
    return item['screen'] == 'top' and bool(item.get('wide'))


def set_wide(item, on):
    """a top screen at 16:9, or its own 5:3 again: as wide as it was, about its middle"""
    middle = item['y'] + item['h'] / 2
    across = item['x'] + item['w'] / 2
    item['wide'] = bool(on)
    if turn_of(item) in (90, 270):
        item['w'] = width_for(item, item['h'])
    else:
        item['h'] = height_for(item, item['w'])
    fit(item)
    item['x'], item['y'] = across - item['w'] / 2, middle - item['h'] / 2
    return fit(item, keep=False)


def size_of(screen):
    """the screen's proportions as shown: a screen name, or a screen of a layout (turned a quarter: the other way round)"""
    if isinstance(screen, dict):
        sw, sh = (16, 9) if is_wide(screen) else SCREEN[screen['screen']]
        return (sh, sw) if turn_of(screen) in (90, 270) else (sw, sh)
    return SCREEN[screen]


def height_for(screen, w):
    sw, sh = size_of(screen)
    return int(round(w * sh / sw))


def width_for(screen, h):
    sw, sh = size_of(screen)
    return int(round(h * sw / sh))


def turn(item, quarter=1):
    """the screen turned a quarter clockwise (quarter=-1: back), the same size across its longer side, in the picture"""
    item['turn'] = (turn_of(item) + 90 * quarter) % 360
    if quarter % 2:
        cx, cy = item['x'] + item['w'] / 2, item['y'] + item['h'] / 2
        item['w'], item['h'] = item['h'], item['w']
        item['x'], item['y'] = cx - item['w'] / 2, cy - item['h'] / 2
    return fit(item, keep=False)


def fit(item, keep=True):
    """the screen inside the picture, whole numbers, not smaller than can be read; keep: at its own proportion"""
    w = max(MIN_W * 3 // 5, min(W, int(round(item['w']))))
    h = max(MIN_W * 3 // 5, min(H, int(round(item['h']))))
    if keep:
        h = height_for(item, w)
        if h > H:
            h, w = H, width_for(item, H)
    item['w'], item['h'] = w, h
    item['x'] = max(0, min(W - w, int(round(item['x']))))
    item['y'] = max(0, min(H - h, int(round(item['y']))))
    return item


def new_screen(screen, items=()):
    """a screen to add: a third of the picture wide, a step away from the last one so it isn't hidden behind it"""
    w = 480 if screen == 'top' else 400
    n = len(items)
    return fit({'screen': screen, 'x': 40 + 36 * (n % 8), 'y': 40 + 36 * (n % 8), 'w': w, 'h': height_for(screen, w), 'opacity': 100})


def center(item, across=True, down=True):
    if across:
        item['x'] = (W - item['w']) // 2
    if down:
        item['y'] = (H - item['h']) // 2
    return item


def arrange(items, how):
    """every screen at its own proportion, as large as they all fit: 'row' side by side, 'column' one over the other,
    'grid' in rows of two. In the order they are in, centred in the picture."""
    items = [i for i in items]
    if not items:
        return items
    if how == 'grid' and len(items) > 2:
        rows = [items[k:k + 2] for k in range(0, len(items), 2)]
        each = H // len(rows)
        for r, row in enumerate(rows):
            ratio = sum(size_of(i)[0] / size_of(i)[1] for i in row)
            h = min(each, int(W / ratio))
            x = (W - sum(width_for(i, h) for i in row)) // 2
            for i in row:
                i['w'], i['h'] = width_for(i, h), h
                i['x'], i['y'] = x, r * each + (each - h) // 2
                x += i['w']
        return items
    if how == 'column':
        # the same width for all would leave the bottom screen taller: the same share of the height each, by its own proportion
        total = sum(size_of(i)[1] / size_of(i)[0] for i in items)  # heights at width 1
        w = min(W, int(H / total))
        hs = [height_for(i, w) for i in items]
        y = (H - sum(hs)) // 2
        for i, h in zip(items, hs):
            i['w'], i['h'] = w, h
            i['x'], i['y'] = (W - w) // 2, y
            y += h
        return items
    ratio = sum(size_of(i)[0] / size_of(i)[1] for i in items)  # widths at height 1
    h = min(H, int(W / ratio))
    x = (W - sum(width_for(i, h) for i in items)) // 2
    for i in items:
        i['w'], i['h'] = width_for(i, h), h
        i['x'], i['y'] = x, (H - h) // 2
        x += i['w']
    return items


def snap(item, others, moving=True, near=10):
    """the screen's edges onto the picture's edges and middle and the other screens' edges, when within a few pixels"""
    xs = [0, W, W // 2] + [v for o in others for v in (o['x'], o['x'] + o['w'])]
    ys = [0, H, H // 2] + [v for o in others for v in (o['y'], o['y'] + o['h'])]
    if moving:
        for mine, lines, key, size in ((('x', 'w'), xs, 'x', 'w'), (('y', 'h'), ys, 'y', 'h')):
            best = None
            for line in lines:
                for off in (0, item[size], item[size] / 2):
                    d = line - (item[key] + off)
                    if abs(d) <= near and (best is None or abs(d) < abs(best)):
                        best = d
            if best is not None:
                item[key] += best
    else:  # resizing from the lower right corner: the right edge onto a line
        best = None
        for line in xs:
            d = line - (item['x'] + item['w'])
            if abs(d) <= near and (best is None or abs(d) < abs(best)):
                best = d
        if best is not None:
            item['w'] += best
    return item


def load():
    """[{'name', 'send', 'screens': [{'screen', 'x', 'y', 'w', 'h', 'opacity', 'turn'}]}]"""
    try:
        with open(PATH, encoding='utf-8') as f:
            data = json.load(f)
    except (OSError, ValueError):
        return []
    out = []
    for lay in data if isinstance(data, list) else []:
        try:
            screens = [fit({'screen': s['screen'], 'x': s['x'], 'y': s['y'], 'w': s['w'], 'h': s['h'], 'opacity': opacity_of(s), 'turn': turn_of(s), 'wide': is_wide(s)}, keep=False)
                       for s in lay['screens'] if s.get('screen') in SCREEN][:MAX_SCREENS]
            out.append({'name': clean_name(lay['name']), 'send': bool(lay.get('send', True)), 'screens': screens})
        except (KeyError, TypeError, ValueError):
            continue
    return out


def save(lays):
    os.makedirs(HOME, exist_ok=True)
    tmp = PATH + '.tmp'
    with open(tmp, 'w', encoding='utf-8') as f:
        json.dump(lays, f, indent=1)
    os.replace(tmp, PATH)


def wide(lay):
    """a top screen at 16:9, wider than its 5:3 (layouts_switch.h's wide: the console's menus warn about the same ones)"""
    return any(s['screen'] == 'top' and (is_wide(s) or s['h'] * 100 > s['w'] * 172 if turn_of(s) % 180 else s['w'] * 100 > s['h'] * 172) for s in lay['screens'])


def sent(lays):
    """the layouts that go with the games: marked, with a screen at least, twelve at most"""
    return [l for l in lays if l.get('send', True) and l['screens']][:MAX_SENT]


def text(lays):
    """the layouts.txt the console reads (layouts_switch.h)"""
    lines = ['# your own screen layouts, after the eight every game has: made in the WiiU-nx window (Layouts)',
             '# layout = name; then top = x y width height / bottom = x y width height, in 1280x720 pixels',
             '# a fifth number is the screen\'s opacity in per cent (10 to 99): what is behind it, drawn before it, shows through',
             '# a sixth, the screen turned clockwise: 90, 180 or 270 degrees (for the console held upright)']
    for l in sent(lays):
        lines.append(f'layout = {clean_name(l["name"])}')
        for s in l['screens'][:MAX_SCREENS]:
            s = fit(dict(s), keep=False)
            op = opacity_of(s)
            tn = turn_of(s)
            lines.append(f'{s["screen"]} = {s["x"]} {s["y"]} {s["w"]} {s["h"]}' + (f' {op} {tn}' + (' wide' if is_wide(s) else '') if tn or is_wide(s) else f' {op}' if op < 100 else ''))
    return '\n'.join(lines) + '\n'


# what a game patched for 16:9 has after the layouts (wide.py): two over the whole picture, with the bottom screen in a corner and the top
# screen alone (last: the options keep a layout by its number). Both are written out, as an NRO from before "wide" knows only what is
# written. "wide = 1": the patch is in the game's code, and the console gives the top screen 16:9 in every layout. "wide = 2"
# (WIDE_LIVE): the patch is on only while a layout with a 16:9 top screen is the chosen one, and every other layout stays as it is
WIDE = '''# 16:9: this game draws its top screen wider
wide = 1
layout = 16:9 with touch screen
top = 0 0 1280 720 100 0 wide
bottom = 960 472 288 216 75
layout = 16:9 top only
top = 0 0 1280 720 100 0 wide
# 16:9 end
'''
WIDE_LIVE = WIDE.replace('# 16:9: this game draws its top screen wider\nwide = 1\n',
                         '# 16:9: this game draws its top screen wider in the layouts that have it at 16:9\nwide = 2\n')
WIDE_PART = re.compile(r'^# 16:9:.*?^# 16:9 end\r?\n', re.S | re.M)


def wide_kind(body):
    """a layouts.txt's 16:9 part: 0 none, 1 every layout's top screen, 2 only the layouts that have it at 16:9"""
    m = WIDE_PART.search(body or '')
    return 0 if not m else 2 if re.search(r'^\s*wide\s*=\s*2', m.group(0), re.M) else 1


def for_game(body, is_game_wide):
    """a layouts.txt with the 16:9 part (True or 1: WIDE; 2: WIDE_LIVE), or without it"""
    body = WIDE_PART.sub('', body)
    if not is_game_wide:
        return body
    return body + ('' if not body or body.endswith('\n') else '\n') + (WIDE_LIVE if int(is_game_wide) == 2 else WIDE)


def sync_game(game_dir, live=True):
    """the game's layouts.txt as your layouts are now, and the 16:9 part as the game's patch is (wide.json). Your layouts only once you
    have made some in the window: those written by hand in a game's folder are left alone until then. Returns how many layouts of yours
    are in it, or None when there are none to speak of."""
    import wide as wide_patch  # (not at the top: it reads builder/, which the window's layouts don't need)
    path = os.path.join(game_dir, 'layouts.txt')
    try:
        with open(path, encoding='utf-8', newline='') as f:
            old = f.read()
    except OSError:
        old = None
    mine = os.path.isfile(PATH)
    lays = load() if mine else []
    # (a game not built yet with its included patch on by default: the kind that follows the layout)
    kind = (0 if wide_patch.use(game_dir, live) == 'off' else  # (live: wide.py's, the build's method turns a patch on and off)
            2 if wide_patch.live_words(game_dir) or 'use' not in wide_patch.read_state(game_dir) else 1)
    body = for_game(text(lays) if mine else old or '', kind)
    if body != (old or ''):
        with open(path, 'w', encoding='utf-8', newline='\n') as f:
            f.write(body)
    return len(sent(lays)) if mine else None


def games_on(link, names=None):
    """the game folders the console has (of these names, or any): the ones sent from here, and the ones the program that plays games
    straight from their files made"""
    import texmods
    there = [n for n, is_dir in texmods.listing(link, '/WiiU-nx/games') if is_dir]
    if names is not None:
        there = [n for n in there if n in names]
    return [n for n in there if any(f == 'exheader.bin' for f, _d in texmods.listing(link, f'/WiiU-nx/games/{n}'))]


def send(link, names, lays=None, log=print):
    """layouts.txt into each of these games on the console, with no build: they have the layouts at their next start"""
    import tempfile
    lays = load() if lays is None else lays
    tmp = os.path.join(tempfile.gettempdir(), 'WiiU-nx-tools', 'layouts.txt')
    os.makedirs(os.path.dirname(tmp), exist_ok=True)
    done = 0
    for n in names:
        there = f'/WiiU-nx/games/{n}/layouts.txt'
        is_game_wide = False  # (as the build on the console is, which its own file says)
        if link.exists(there):
            link.get(there, tmp)
            with open(tmp, encoding='utf-8', errors='replace', newline='') as f:
                is_game_wide = wide_kind(f.read())
        with open(tmp, 'w', encoding='utf-8', newline='\n') as f:
            f.write(for_game(text(lays), is_game_wide))
        link.put(tmp, there)
        log(f'{n}: {len(sent(lays))} layouts')
        done += 1
    return done


def main():
    if len(sys.argv) < 2 or sys.argv[1] not in ('list', 'text', 'send'):
        sys.exit(__doc__)
    lays = load()
    if sys.argv[1] == 'list':
        for l in lays:
            print(f'{"x" if l["send"] else " "} {l["name"]}: ' + ', '.join(f'{s["screen"]} {s["w"]}x{s["h"]} at {s["x"]},{s["y"]}' + (f' {opacity_of(s)}%' if opacity_of(s) < 100 else '') + (f' turned {turn_of(s)}' if turn_of(s) else '')
                                                                     for s in l['screens']))
    elif sys.argv[1] == 'text':
        sys.stdout.write(text(lays))
    else:
        if len(sys.argv) < 3:
            sys.exit(__doc__)
        sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
        import console_link
        link = console_link.open_link(sys.argv[2])
        try:
            send(link, sys.argv[3:] or games_on(link), lays)
        finally:
            link.close()


if __name__ == '__main__':
    main()
