# SPDX-License-Identifier: MPL-2.0
# Builds the host programs around a given nx_pads.c: a temporary tree with the sources' own layout (so its relative
# includes resolve), the fake libnx, and the real pad_map.c, swing.c (the throw meter), nx_portable.c and nx_remote_logic.c.
import shutil
import subprocess
from pathlib import Path

HERE = Path(__file__).resolve().parent
WII = HERE.parents[2]
SRC = WII / "platform/switch/src"
RUNTIME = WII / "recomp/runtime"
REAL = [RUNTIME / "pad_map.c", RUNTIME / "swing.c", RUNTIME / "gyro_prefs.c", RUNTIME / "settings_menu.c", SRC / "nx_portable.c", SRC / "nx_remote_logic.c"]
# -DNX_WII_DEV=1 (best-0101): a dev build, as the golden runs before nx_dev.h read the shot chord with getenv.
FLAGS = ["clang", "-std=gnu11", "-O0", "-DNX_WII_DEV=1", "-w", "-Werror=implicit-function-declaration", "-Werror=incompatible-pointer-types"]


def objects(folder):
    out = []
    for source in REAL:
        obj = Path(folder) / (source.stem + ".o")
        subprocess.run([*FLAGS, f"-I{RUNTIME}", "-c", str(source), "-o", str(obj)], check=True, capture_output=True, text=True)
        out.append(str(obj))
    return out


def program(folder, name, harness, nx_pads_text, objs):
    tree = Path(folder) / name
    src, runtime = tree / "platform/switch/src", tree / "recomp/runtime"
    src.mkdir(parents=True)
    runtime.mkdir(parents=True)
    for header in ("nx_remote.h", "nx_wii.h", "nxplayers.h", "nxpointer.h", "nxmeter.h", "nx_dev.h"):
        shutil.copy(SRC / header, src / header)
    for header in RUNTIME.glob("*.h"):
        shutil.copy(header, runtime / header.name)
    (src / "nx_pads.c").write_text(nx_pads_text)
    out = tree / name
    subprocess.run([*FLAGS, f"-I{HERE / 'fake'}", f"-I{src}", f'-DNXPADS_C="{src / "nx_pads.c"}"', str(HERE / harness), *objs,
                    "-o", str(out), "-lm"], check=True, capture_output=True, text=True)
    return out


def scenarios(binary):
    return subprocess.run([str(binary), "list"], check=True, capture_output=True, text=True, timeout=20).stdout.split()


def golden_log(binary, scenario, players=None):
    env = {"PATH": "/usr/bin:/bin"}
    if players is not None:
        env["NX_PLAYERS"] = players
    return subprocess.run([str(binary), scenario], check=True, capture_output=True, timeout=30, env=env).stdout
