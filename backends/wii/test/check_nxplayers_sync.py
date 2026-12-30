#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# nxplayers (the Switch player assignment) is ONE module kept byte-identical in swhd-base and NativeU: the header, its
# tests, the fake libnx, the mutation check and this script. This check fails on drift:
#  1. every shared file of this repo matches the pinned sha256 manifest (nxplayers.sha256, itself identical in both);
#  2. with the other repo (argument or NXPLAYERS_PEER), every shared file is byte-identical to its copy there.
# Kept identical in swhd-base (tools/swhdbase/check_nxplayers_sync.py) and NativeU (backends/wii/test/check_nxplayers_sync.py).
# Usage: check_nxplayers_sync.py [PEER_REPO_ROOT]   |   check_nxplayers_sync.py --update   (re-pin after a change made in both)
import hashlib, os, sys

# logical name -> (path in swhd-base, path in NativeU)
FILES = {
    "nxplayers.h": ("runtime/src/platform/nxplayers.h", "backends/wii/platform/switch/src/nxplayers.h"),
    "test_nxplayers.c": ("tools/swhdbase/test_nxplayers.c", "backends/wii/test/c/test_nxplayers.c"),
    "test_nxplayers_glue.c": ("tools/swhdbase/test_nxplayers_glue.c", "backends/wii/test/c/test_nxplayers_glue.c"),
    "nxfake/switch.h": ("tools/swhdbase/nxfake/switch.h", "backends/wii/test/c/nxfake/switch.h"),
    "mutate_nxplayers.py": ("tools/swhdbase/mutate_nxplayers.py", "backends/wii/test/mutate_nxplayers.py"),
    "check_nxplayers_sync.py": ("tools/swhdbase/check_nxplayers_sync.py", "backends/wii/test/check_nxplayers_sync.py"),
}
MANIFEST = ("tools/swhdbase/nxplayers.sha256", "backends/wii/test/nxplayers.sha256")


def layout(root):
    """0 = swhd-base, 1 = NativeU, None = neither"""
    for i in (0, 1):
        if os.path.exists(os.path.join(root, FILES["nxplayers.h"][i])):
            return i
    return None


def sha(path):
    with open(path, "rb") as f:
        return hashlib.sha256(f.read()).hexdigest()


def manifest_text(root, kind):
    return "".join(f"{sha(os.path.join(root, FILES[name][kind]))}  {name}\n" for name in sorted(FILES))


def main(argv):
    here = os.path.dirname(os.path.abspath(__file__))
    root = next((r for r in (os.path.join(here, "../.."), os.path.join(here, "../../..")) if layout(r) is not None), None)
    if root is None:
        sys.exit("check_nxplayers_sync: this repo's nxplayers.h not found")
    root = os.path.abspath(root)
    kind = layout(root)
    manifest = os.path.join(root, MANIFEST[kind])
    if argv[1:] == ["--update"]:
        with open(manifest, "w") as f:
            f.write(manifest_text(root, kind))
        print(f"pinned {len(FILES)} files in {manifest}")
        return 0
    problems = []
    for name in sorted(FILES):
        if not os.path.exists(os.path.join(root, FILES[name][kind])):
            problems.append(f"missing here: {FILES[name][kind]}")
    if not problems:
        want = open(manifest).read() if os.path.exists(manifest) else ""
        have = manifest_text(root, kind)
        if want != have:
            pinned = dict(line.split()[::-1] for line in want.splitlines() if line.strip())
            for line in have.splitlines():
                digest, name = line.split()
                if pinned.get(name) != digest:
                    problems.append(f"{FILES[name][kind]} differs from the pinned manifest (changed here only? "
                                    f"copy it to the other repo, then --update in both)")
    peer = argv[1] if len(argv) > 1 else os.environ.get("NXPLAYERS_PEER", "")
    if peer:
        pkind = layout(peer)
        if pkind is None:
            problems.append(f"peer {peer}: no nxplayers.h there")
        else:
            for name in sorted(FILES) + ["(manifest)"]:
                a = os.path.join(root, FILES[name][kind] if name in FILES else MANIFEST[kind])
                b = os.path.join(peer, FILES[name][pkind] if name in FILES else MANIFEST[pkind])
                if not os.path.exists(b):
                    problems.append(f"peer missing: {b}")
                elif not os.path.exists(a) or open(a, "rb").read() != open(b, "rb").read():
                    problems.append(f"{name}: differs between {a} and {b}")
    for p in problems:
        print("DRIFT:", p)
    print(f"nxplayers sync: {len(FILES)} shared files, {'peer ' + peer if peer else 'no peer'}: "
          f"{'OK' if not problems else str(len(problems)) + ' problem(s)'}")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
