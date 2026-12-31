"""A game's code through the translator in C++ (port/translator), for build_switch.py --fast: seconds a game, with no C and no assembler.

The translator is compiled for this PC once, with the same compiler as the shader tool (devkitPro's g++ on Windows), and kept until a source
of its own changes. It writes one object file, which the linker joins to the runtime."""
import glob
import hashlib
import json
import os
import shutil
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))).replace('\\', '/')
SOURCES = ROOT + '/port/translator'
FLAGS = ['-std=gnu++20', '-O2', '-g0', '-w', '-DTRANSLATOR_PC']


def build():
    """the translator for this PC: its path"""
    import build_lock
    import dk_shaders as d
    files = sorted(f.replace('\\', '/') for f in glob.glob(SOURCES + '/*.cpp') + glob.glob(SOURCES + '/*.h')) + [ROOT + '/port/switch/game_module.h']
    h = hashlib.sha1('\0'.join(FLAGS + d.STATIC).encode())
    for f in files:
        h.update(os.path.basename(f).encode())
        h.update(open(f, 'rb').read().replace(b'\r\n', b'\n'))
    os.makedirs(d.TOOLS_CACHE, exist_ok=True)
    exe = os.path.join(d.TOOLS_CACHE, f'translate_{h.hexdigest()[:16]}{d.EXE}').replace('\\', '/')
    with build_lock.held(os.path.join(d.TOOLS_CACHE, 'translate.lock')):
        if os.path.exists(exe):
            return exe
        print('  building the translator for this PC (port/translator, once)', flush=True)
        cc = d.host_compiler()
        work = tempfile.mkdtemp(prefix='translate_').replace('\\', '/')
        try:
            from concurrent.futures import ThreadPoolExecutor

            def one(s):
                o = os.path.basename(s) + '.o'
                return o, cc(FLAGS + ['-c', s, '-o', o], work)
            with ThreadPoolExecutor(4) as ex:
                res = list(ex.map(one, [f for f in files if f.endswith('.cpp')]))
            for o, r in res:
                if r.returncode or not os.path.exists(f'{work}/{o}'):
                    sys.exit('the translator did not build for this PC:\n' + r.stdout[-3000:])
            r = cc([o for o, _ in res] + d.STATIC + (['-pthread'] if os.name != 'nt' else []) + ['-o', 'translate' + d.EXE], work)
            if r.returncode or not os.path.exists(f'{work}/translate{d.EXE}'):
                sys.exit('the translator did not link for this PC:\n' + r.stdout[-3000:])
            for old in glob.glob(os.path.join(d.TOOLS_CACHE, 'translate_*')):
                try:
                    os.remove(old)
                except OSError:
                    pass
            shutil.copy2(f'{work}/translate{d.EXE}', exe)
        finally:
            shutil.rmtree(work, ignore_errors=True)
    return exe


def command(exe, game_dir, out, jobs, safe=(), known=(), switching=()):
    i = json.load(open(f'{game_dir}/info.json', encoding='utf-8'))
    t, r, d = i['text'], i['rodata'], i['data']
    cmd = [exe, f'{game_dir}/code.bin'] + [str(v) for v in (t['addr'], t['size'], t['pages'], r['addr'], r['size'], d['addr'], d['size'])]
    added = sorted((e['addr'], e['addr'] + e['size']) for e in i.get('extra_texts', ()))  # (code a mod put where the data was)
    cmd += [out, '0', str(max(jobs, 1)), 'object'] + [f'+{lo:x}-{hi:x}' for lo, hi in added] + [f'{lo:x}-{hi:x}' for lo, hi in safe if (lo, hi) not in added]
    for what, name in (('romfs', 'romfs.bin'), ('update', 'update_romfs.bin')):
        if os.path.isfile(f'{game_dir}/{name}'):
            cmd.append(f'{what}={game_dir}/{name}')
    # (words of a 16:9 patch that is turned on and off with the layout: wide.py's live_words)
    return cmd + [f'known={k}' for k in known] + [f'~{a:x}:{n:x}' for a, _o, n in switching]


def translate(game_dir, out, jobs, safe=(), known=(), switching=()):
    """`out`, the game's code as an object file. What it was made from is written beside it (<out>.from): the same again makes nothing.
    Returns whether it was made"""
    exe = build()
    cmd = command(exe, game_dir, out, jobs, safe, known, switching)
    inputs = [a.split('=', 1)[-1] for a in cmd[1:] if os.path.isfile(a.split('=', 1)[-1])]
    key = '\n'.join(cmd[:10] + cmd[12:] + [f'{f} {os.path.getsize(f)} {os.stat(f).st_mtime_ns}' for f in inputs if f != out])
    mark = out + '.from'
    if os.path.isfile(out) and os.path.isfile(mark) and open(mark, encoding='utf-8').read() == key:
        return False
    if os.path.isfile(mark):
        os.remove(mark)
    r = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors='replace')
    if r.returncode or not os.path.isfile(out):
        sys.exit('the translator failed: ' + (r.stdout.strip()[-2000:] or f'code {r.returncode}'))
    print('  ' + r.stdout.strip(), flush=True)
    with open(mark, 'w', encoding='utf-8', newline='') as f:
        f.write(key)
    return True
