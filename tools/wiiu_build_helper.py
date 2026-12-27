#!/usr/bin/env python3
"""wiiu_build_helper.py - manifest / overlay / identity helper behind tools/wiiu_build.sh.

Generic tooling, no game content. Standard library only. Subcommands:

  manifest  --dir D | --tar FILE|-          sha256 manifest (TSV "sha256<TAB>path") of a tree / git-archive tar
  overlay   --old OLD.tsv --tar NEW.tar --out OV.tar [--tree-id ID]
                                            tar with ONLY the added/modified files of NEW vs OLD, plus .wb/NEW.manifest,
                                            .wb/TREE, .wb/STALE (paths in OLD but not in NEW; never deleted by apply)
  apply     --src D --overlay OV.tar|- [--prune]
                                            verify every member against NEW.manifest, write it (mtime = now), verify the whole
                                            tree against NEW.manifest, record .wb/{manifest.tsv,TREE}
  adopt     --src D                          record the current tree of an existing directory as its manifest (no changes)
  genid     --src D [--overlay OV.tar] [--export E]
                                            shard identity (genid) = runtime header closure that generated shards include + export
                                            content fingerprint; gen_hash = generator + analyzer sources
  exportcheck --old HASH --new HASH [--export-current]
                                            refuse a native build after generator changes until export refresh is affirmed
  prefix    --config FILE                   the target_prefix of a title profile (configs/<title>.toml); validates it
  title     NAME                             validate a title name (exit 2 if bad)
  testargs  NAME                             ctest selection (full | pm | quick | none | re:<regex>) -> ctest arguments
  spawn     --log FILE -- CMD...             start CMD detached (own session, output appended to FILE), print its pid
  lockrun   --lock FILE [--wait S] --info TXT -- CMD...
                                            run CMD while holding an flock (auto-released if the holder dies, no stale locks)

Exit codes: 0 ok, 2 usage/verify failure, 4 lock busy, 14 generated export needs refresh.
"""
import argparse
import fcntl
import hashlib
import io
import json
import os
import re
import subprocess
import sys
import tarfile
import time

# top-level entries that are never part of a source manifest (build products, exports, tool state, VCS)
IGNORE_TOP = {"build", "build-wwhd-port", "export", ".wb", ".git", "SRC-COMMIT", "Testing", ".DS_Store"}
GEN_ROOTS = ("nWiiURecomp/src", "nWiiURecomp/include", "nWiiUAnalyzer/src", "nWiiUAnalyzer/include")
INCLUDE_ROOTS = ("nWiiURuntime/include", "nWiiUAnalyzer/include", "nWiiURecomp/include")
SHARD_SEED_SRC = "nWiiURecomp/src"
# only includes the generator EMITS into shard code (an escaped quote inside a C++ string literal), not its own includes
SHARD_INCLUDE_RE = re.compile(r'#include\s+\\"(runtime/[A-Za-z0-9_./+-]+\.h)\\"')
LOCAL_INCLUDE_RE = re.compile(r'^\s*#\s*include\s+"([^"]+)"', re.M)

TEST_SETS = {
    "full": [],
    "none": None,
    "quick": ["-R", r"^(env_profile_test|env_parse_test|shader_list_test|pipeline_list_test|pm_shadergate_test|run_health_test|launcher_env_test|"
                    r"run_log_tools_test|nwiiu_pgo_flags_test)$"],
    "pm": ["-R", r"^(pm_|env_profile_test|env_parse_test|shader_list_test|shader_cache_test|pipeline_list_test|latte_shader_test|"
                 r"gx2_|gpu_stream_test|launcher_env_test|machine_test|msl_convert_test|cafe_|dsu_controller_test|sdl_|mac_menu_controls_test|"
                 r"load_overlay_test|pad_script_test)"],
}


def sha256_bytes(b):
    return hashlib.sha256(b).hexdigest()


def ignored(path):
    top = path.split("/", 1)[0]
    return top in IGNORE_TOP or path.endswith(".DS_Store")


def tree_of_dir(d):
    """{path: sha256} of regular files under d, minus ignored top-level entries."""
    out = {}
    for root, dirs, files in os.walk(d):
        rel = os.path.relpath(root, d)
        if rel == ".":
            dirs[:] = [x for x in dirs if x not in IGNORE_TOP]
            files = [x for x in files if x not in IGNORE_TOP]
        for f in files:
            p = os.path.join(root, f)
            if os.path.islink(p):
                continue
            r = os.path.relpath(p, d).replace(os.sep, "/")
            with open(p, "rb") as fh:
                out[r] = sha256_bytes(fh.read())
    return out


def read_tar(fileobj, keep=False):
    """Read a tar (file or '-' stdin binary). Returns (manifest, members) where members = {path: (mode, data)} if keep."""
    man, mem = {}, {}
    with tarfile.open(fileobj=fileobj, mode="r|*") as tf:
        for ti in tf:
            if not ti.isreg():
                continue
            name = norm(ti.name)
            data = tf.extractfile(ti).read()
            if ignored(name) and not name.startswith(".wb/"):
                continue
            man[name] = sha256_bytes(data)
            if keep:
                mem[name] = (ti.mode & 0o777, data)
    return man, mem


def norm(name):
    return re.sub(r"^(\./)+", "", name)


def open_in(path):
    return sys.stdin.buffer if path == "-" else open(path, "rb")


TITLE_RE = re.compile(r"^[a-z0-9][a-z0-9-]{0,47}$")
PREFIX_RE = re.compile(r"^[a-z0-9]+(?:-[a-z0-9]+)*$")


def target_prefix(config_path):
    """target_prefix of a title profile (the CMake target is <prefix>-native). Raises ValueError if missing/invalid."""
    with open(config_path, "rb") as fh:
        data = fh.read()
    try:
        import tomllib
        val = tomllib.loads(data.decode()).get("target_prefix")
    except ImportError:   # pragma: no cover (python < 3.11)
        m = re.search(r'^target_prefix\s*=\s*"([^"]*)"', data.decode(), re.M)
        val = m.group(1) if m else None
    if not isinstance(val, str) or not PREFIX_RE.match(val):
        raise ValueError("%s: set an explicit lower-case, hyphenated target_prefix" % config_path)
    return val


def manifest_text(man):
    return "".join("%s\t%s\n" % (man[p], p) for p in sorted(man))


def parse_manifest(text):
    man = {}
    for line in text.splitlines():
        if line.strip():
            h, p = line.split("\t", 1)
            man[p] = h
    return man


def manifest_id(man):
    return sha256_bytes(manifest_text(man).encode())


def diff(old, new):
    added = sorted(p for p in new if p not in old)
    modified = sorted(p for p in new if p in old and old[p] != new[p])
    stale = sorted(p for p in old if p not in new)
    return added, modified, stale


def add_bytes(tf, name, data, mode=0o644):
    ti = tarfile.TarInfo(name)
    ti.size = len(data)
    ti.mode = mode
    ti.mtime = 0
    tf.addfile(ti, io.BytesIO(data))


def make_overlay(old, new_fileobj, out_path, tree_id=""):
    new, mem = read_tar(new_fileobj, keep=True)
    added, modified, stale = diff(old, new)
    with tarfile.open(out_path, "w") as tf:
        add_bytes(tf, ".wb/NEW.manifest", manifest_text(new).encode())  # first: apply verifies members against it
        add_bytes(tf, ".wb/TREE", (tree_id or manifest_id(new)).encode())
        add_bytes(tf, ".wb/STALE", ("\n".join(stale) + ("\n" if stale else "")).encode())
        for p in added + modified:
            add_bytes(tf, p, mem[p][1], mem[p][0] or 0o644)
    return {"files": len(new), "added": len(added), "modified": len(modified), "stale": len(stale),
            "bytes": sum(len(mem[p][1]) for p in added + modified), "manifest_id": manifest_id(new)}


def apply_overlay(src, ov_fileobj, prune=False):
    os.makedirs(os.path.join(src, ".wb"), exist_ok=True)
    new = None
    tree = ""
    stale = []
    changed = []
    nbytes = 0
    # A failed apply must leave SRC as it was: the files it wrote are restored
    # (a half-applied SRC no longer matches its manifest, so every later build
    # computed a wrong shard identity and was refused; b1 2026-12-22).
    undo = {}  # path -> (bytes, mode, (atime, mtime)) of the original, or None when the file was new

    def rollback():
        for p, orig in undo.items():
            fp = os.path.join(src, p)
            try:
                if orig is None:
                    os.unlink(fp)
                else:
                    with open(fp, "wb") as fh:
                        fh.write(orig[0])
                    os.chmod(fp, orig[1])
                    os.utime(fp, orig[2])  # same mtime: ninja must not rebuild for a rolled-back apply
            except OSError:
                pass

    try:
        return _apply_overlay(src, ov_fileobj, prune, undo)
    except BaseException:
        rollback()
        raise


def _snapshot(fp):
    st = os.stat(fp)
    with open(fp, "rb") as fh:
        return (fh.read(), st.st_mode & 0o777, (st.st_atime, st.st_mtime))


def _apply_overlay(src, ov_fileobj, prune, undo):
    # SRC's recorded tree (last verified apply) and when it was recorded: a
    # member that puts a drifted file back to its recorded bytes gets that
    # time, so ninja does not rebuild objects built from exactly those bytes.
    recorded, recorded_t = {}, None
    try:
        mp = os.path.join(src, ".wb", "manifest.tsv")
        with open(mp) as fh:
            recorded = parse_manifest(fh.read())
        recorded_t = os.stat(mp).st_mtime
    except OSError:
        pass
    unchanged = repaired = 0
    new = None
    tree = ""
    stale = []
    changed = []
    nbytes = 0
    with tarfile.open(fileobj=ov_fileobj, mode="r|*") as tf:
        for ti in tf:
            if not ti.isreg():
                continue
            name = norm(ti.name)
            data = tf.extractfile(ti).read()
            if name == ".wb/NEW.manifest":
                new = parse_manifest(data.decode())
                continue
            if name == ".wb/TREE":
                tree = data.decode().strip()
                continue
            if name == ".wb/STALE":
                stale = [x for x in data.decode().splitlines() if x]
                continue
            if new is None:
                raise SystemExit("overlay: NEW.manifest must come first")
            if new.get(name) != sha256_bytes(data):
                raise SystemExit("overlay: member %s does not match NEW.manifest" % name)
            if ".." in name.split("/") or name.startswith("/"):
                raise SystemExit("overlay: unsafe path %s" % name)
            dst = os.path.join(src, name)
            os.makedirs(os.path.dirname(dst), exist_ok=True)
            try:
                cur = _snapshot(dst)
            except OSError:
                cur = None
            if cur is not None and cur[0] == data:
                unchanged += 1  # same bytes: keep the file and its mtime
                continue
            if name not in undo:
                undo[name] = cur
            with open(dst, "wb") as fh:
                fh.write(data)
            os.chmod(dst, ti.mode & 0o777 or 0o644)
            if cur is not None and recorded_t is not None and recorded.get(name) == new.get(name):
                os.utime(dst, (recorded_t, recorded_t))  # drift repair: back to the recorded bytes
                repaired += 1
            changed.append(name)
            nbytes += len(data)
    if new is None:
        raise SystemExit("overlay: no NEW.manifest")
    pruned = 0
    if prune:
        for p in stale:
            fp = os.path.join(src, p)
            if os.path.isfile(fp):
                if p not in undo:
                    undo[p] = _snapshot(fp)
                os.unlink(fp)
                pruned += 1
    # full verification of the resulting tree against the manifest
    bad = []
    for p, h in new.items():
        fp = os.path.join(src, p)
        try:
            with open(fp, "rb") as fh:
                if sha256_bytes(fh.read()) != h:
                    bad.append(p)
        except OSError:
            bad.append(p)
    if bad:
        raise SystemExit("verify FAILED: %d files differ from the manifest: %s" % (len(bad), " ".join(bad[:10])))
    with open(os.path.join(src, ".wb", "manifest.tsv"), "w") as fh:
        fh.write(manifest_text(new))
    with open(os.path.join(src, ".wb", "TREE"), "w") as fh:
        fh.write(tree or manifest_id(new))
    return {"changed": len(changed), "bytes": nbytes, "stale": len([p for p in stale if os.path.exists(os.path.join(src, p))]),
            "pruned": pruned, "verified": len(new), "tree": tree, "manifest_id": manifest_id(new),
            "unchanged": unchanged, "repaired": repaired}


# ---------- shard / generator identity ----------

class View:
    """Source view: overlay members first, then the directory."""

    def __init__(self, src, ov=None):
        self.src, self.ov = src, ov or {}

    def read(self, rel):
        if rel in self.ov:
            return self.ov[rel]
        try:
            with open(os.path.join(self.src, rel), "rb") as fh:
                return fh.read()
        except OSError:
            return None

    def listing(self, prefix, manifest):
        return sorted(p for p in manifest if p.startswith(prefix + "/"))


def resolve_include(view, includer, inc):
    cands = [os.path.normpath(os.path.join(os.path.dirname(includer), inc))] + \
            [os.path.normpath(os.path.join(r, inc)) for r in INCLUDE_ROOTS]
    for c in cands:
        if view.read(c) is not None:
            return c
    return None


def shard_closure(view, manifest):
    """Headers generated shard code includes (#include "runtime/..." strings in the generator) and their closure."""
    seeds = set()
    for p in view.listing(SHARD_SEED_SRC, manifest):
        data = view.read(p)
        if data:
            for m in SHARD_INCLUDE_RE.finditer(data.decode("utf-8", "replace")):
                inc = resolve_include(view, p, m.group(1))
                if inc:
                    seeds.add(inc)
    seen, todo = set(), sorted(seeds)
    while todo:
        h = todo.pop()
        if h in seen:
            continue
        seen.add(h)
        data = view.read(h)
        for m in LOCAL_INCLUDE_RE.finditer((data or b"").decode("utf-8", "replace")):
            inc = resolve_include(view, h, m.group(1))
            if inc and inc not in seen:
                todo.append(inc)
    return sorted(seen)


def export_fingerprint(export_dir):
    if not export_dir or not os.path.isdir(export_dir):
        return "none"
    h = hashlib.sha256()
    n = 0
    for root, dirs, files in os.walk(export_dir):
        dirs.sort()
        for f in sorted(files):
            p = os.path.join(root, f)
            rel = os.path.relpath(p, export_dir).replace(os.sep, "/")
            with open(p, "rb") as fh:
                data = fh.read()
            h.update(rel.encode("utf-8"))
            h.update(b"\0")
            h.update(len(data).to_bytes(8, "big"))
            h.update(data)
            n += 1
    return "%d-%s" % (n, h.hexdigest()[:16])


def export_is_current(old_generator_hash, new_generator_hash, affirmed=False):
    """Whether a saved export may be used after generator/analyzer sources change."""
    return (old_generator_hash in ("", "none") or
            old_generator_hash == new_generator_hash or affirmed)


def genid(src, ov_members=None, export_dir=None, manifest=None):
    view = View(src, ov_members)
    if manifest is None:
        with open(os.path.join(src, ".wb", "manifest.tsv")) as fh:
            manifest = parse_manifest(fh.read())
    files = []
    for root in GEN_ROOTS:
        files += view.listing(root, manifest)
    closure = shard_closure(view, manifest)

    def digest(paths):
        h = hashlib.sha256()
        for p in sorted(set(paths)):
            data = view.read(p)
            h.update(("%s %s\n" % (p, sha256_bytes(data) if data is not None else "missing")).encode())
        return h.hexdigest()

    # The shard objects depend on the export (what the generator already produced) and on the runtime headers the shard code includes.
    # The generator / analyzer sources only matter when the export is regenerated: reported separately (gen_hash), never a rebuild trigger.
    fp = export_fingerprint(export_dir)
    gid = hashlib.sha256((digest(closure) + fp).encode()).hexdigest()[:12]
    # SRC drift: a closure file read from SRC (not from the overlay) whose bytes
    # differ from SRC's own recorded manifest (e.g. left by a failed apply). The
    # identity is then not that of any real tree; the caller must not report a
    # shard change for it.
    drift = []
    try:
        with open(os.path.join(src, ".wb", "manifest.tsv")) as fh:
            recorded = parse_manifest(fh.read())
    except OSError:
        recorded = {}
    for p in closure:
        if p in (ov_members or {}) or p not in recorded:
            continue
        data = view.read(p)
        if data is not None and sha256_bytes(data) != recorded[p]:
            drift.append(p)
    return {"genid": gid, "gen_hash": digest(files)[:12], "closure": closure, "gen_files": len(files), "export": fp,
            "drift": drift}


# ---------- lock ----------

def lockrun(lockfile, info, cmd, wait=0):
    fd = os.open(lockfile, os.O_RDWR | os.O_CREAT, 0o644)
    deadline = time.time() + wait
    while True:
        try:
            fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
            break
        except OSError:
            if time.time() >= deadline:
                with open(lockfile) as fh:
                    sys.stderr.write("wiiu_build: LOCK BUSY, holder: %s\n" % fh.read().strip().replace("\n", " | "))
                return 4
            time.sleep(2)
    os.ftruncate(fd, 0)
    os.write(fd, ("%s pid=%d since=%s\n" % (info, os.getpid(), time.strftime("%FT%T"))).encode())
    rc = subprocess.call(cmd)
    return rc


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sp = ap.add_subparsers(dest="sub", required=True)
    m = sp.add_parser("manifest")
    m.add_argument("--dir")
    m.add_argument("--tar")
    o = sp.add_parser("overlay")
    o.add_argument("--old", required=True)
    o.add_argument("--tar", required=True)
    o.add_argument("--out", required=True)
    o.add_argument("--tree-id", default="")
    a = sp.add_parser("apply")
    a.add_argument("--src", required=True)
    a.add_argument("--overlay", required=True)
    a.add_argument("--prune", action="store_true")
    d = sp.add_parser("adopt")
    d.add_argument("--src", required=True)
    g = sp.add_parser("genid")
    g.add_argument("--src", required=True)
    g.add_argument("--overlay")
    g.add_argument("--export")
    px = sp.add_parser("prefix")
    px.add_argument("--config", required=True)
    tv = sp.add_parser("title")
    tv.add_argument("name")
    t = sp.add_parser("testargs")
    t.add_argument("name")
    ec = sp.add_parser("exportcheck")
    ec.add_argument("--old", required=True)
    ec.add_argument("--new", required=True)
    ec.add_argument("--export-current", action="store_true")
    sw = sp.add_parser("spawn")
    sw.add_argument("--log", required=True)
    sw.add_argument("rest", nargs=argparse.REMAINDER)
    l = sp.add_parser("lockrun")
    l.add_argument("--lock", required=True)
    l.add_argument("--wait", type=int, default=0)
    l.add_argument("--info", default="")
    l.add_argument("rest", nargs=argparse.REMAINDER)
    ns = ap.parse_args(argv)

    if ns.sub == "manifest":
        man = tree_of_dir(ns.dir) if ns.dir else read_tar(open_in(ns.tar))[0]
        sys.stdout.write(manifest_text(man))
        sys.stderr.write("files=%d manifest_id=%s\n" % (len(man), manifest_id(man)))
    elif ns.sub == "overlay":
        with open(ns.old) as fh:
            old = parse_manifest(fh.read()) if os.path.getsize(ns.old) else {}
        print(json.dumps(make_overlay(old, open_in(ns.tar), ns.out, ns.tree_id)))
    elif ns.sub == "apply":
        print(json.dumps(apply_overlay(ns.src, open_in(ns.overlay), ns.prune)))
    elif ns.sub == "adopt":
        man = tree_of_dir(ns.src)
        os.makedirs(os.path.join(ns.src, ".wb"), exist_ok=True)
        with open(os.path.join(ns.src, ".wb", "manifest.tsv"), "w") as fh:
            fh.write(manifest_text(man))
        tid = open(os.path.join(ns.src, "SRC-COMMIT")).read().strip() if os.path.exists(os.path.join(ns.src, "SRC-COMMIT")) else manifest_id(man)
        with open(os.path.join(ns.src, ".wb", "TREE"), "w") as fh:
            fh.write("adopted-" + tid)
        print(json.dumps({"files": len(man), "manifest_id": manifest_id(man)}))
    elif ns.sub == "genid":
        ovm = None
        manifest = None
        if ns.overlay:
            ovm = {}
            with tarfile.open(ns.overlay) as tf:
                for ti in tf:
                    if ti.isreg():
                        data = tf.extractfile(ti).read()
                        if ti.name == ".wb/NEW.manifest":
                            manifest = parse_manifest(data.decode())
                        elif not ti.name.startswith(".wb/"):
                            ovm[ti.name] = data
        r = genid(ns.src, ovm, ns.export, manifest)
        print(json.dumps(r))
    elif ns.sub == "prefix":
        try:
            print(target_prefix(ns.config))
        except (OSError, ValueError) as exc:
            sys.stderr.write("prefix: %s\n" % exc)
            return 2
    elif ns.sub == "title":
        if not TITLE_RE.match(ns.name):
            sys.stderr.write("bad title name %r (lower-case letters, digits, '-'; e.g. wwhd, tphd-us, yoshi-eu-v16)\n" % ns.name)
            return 2
    elif ns.sub == "testargs":
        name = ns.name
        if name.startswith("re:"):
            print(" ".join(["-R", name[3:]]))
        elif name in TEST_SETS:
            v = TEST_SETS[name]
            print("NONE" if v is None else " ".join(v))
        else:
            sys.stderr.write("unknown test set %s (full|pm|quick|none|re:REGEX)\n" % name)
            return 2
    elif ns.sub == "exportcheck":
        if not export_is_current(ns.old, ns.new, ns.export_current):
            sys.stderr.write("generator/analyzer sources changed; regenerate the generated export, then retry with --export-current\n")
            return 14
    elif ns.sub == "spawn":
        rest = [x for x in ns.rest if x != "--"]
        with open(ns.log, "ab") as lf:
            p = subprocess.Popen(rest, stdin=subprocess.DEVNULL, stdout=lf, stderr=subprocess.STDOUT, start_new_session=True)
        print(p.pid)
    elif ns.sub == "lockrun":
        rest = [x for x in ns.rest if x != "--"]
        if not rest:
            sys.stderr.write("lockrun: no command\n")
            return 2
        return lockrun(ns.lock, ns.info, rest, ns.wait)
    return 0


if __name__ == "__main__":
    sys.exit(main())
