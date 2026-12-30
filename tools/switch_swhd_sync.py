#!/usr/bin/env python3
"""Keep backends/switch-swhd in step with the Switch base repository it comes from.

backends/switch-swhd stores, as complete files, every path where the Switch source tree differs from the
pinned scbl-nx base (source-paths.txt lists them with their modes). The source tree lives in its own Git
repository (an export branch with the public, workspace-neutral form of the Switch line). This tool:

  replay  copy each source commit of a range into backends/switch-swhd as one NativeU commit with the
          source commit's author, date and message, plus a "Switch-Source-Commit:" trailer; updates
          source-paths.txt and SOURCE.txt (base and last synced source commit) in the same commit.
          Preview the range with --dry-run. Actual replay needs a clean index and Switch overlay.
  check   compare backends/switch-swhd with one source commit: every path that differs from the base is
          present with the same bytes and mode, nothing else is listed. Exit 1 on any drift.
  pins    print the base / assembled tree ids that prepare.py checks (shared tree = base + overlay, both titles).

Merge commits in the range are replayed as their first-parent diff. A source commit that deletes or
un-modifies a path removes it from the overlay. A source commit that deletes a path of the base itself
cannot be expressed by an overlay and is refused.
"""
import argparse
import os
from pathlib import Path
import subprocess
import sys

OVERLAY = Path("backends/switch-swhd")
LIST = "source-paths.txt"
SOURCE = "SOURCE.txt"
TRAILER = "Switch-Source-Commit"


def git(repo, *args, env=None, data=None):
    r = subprocess.run(["git", "-C", str(repo), *args], capture_output=True, env=env,
                       input=data, check=False)
    if r.returncode:
        raise RuntimeError(f"git {' '.join(args)}: {r.stderr.decode(errors='replace').strip()}")
    return r.stdout


def text(repo, *args):
    return git(repo, *args).decode().strip()


def entry(repo, commit, path):
    """(mode, blob) of a path at a commit, or None."""
    out = text(repo, "ls-tree", "-z", commit, "--", path) if path else ""
    out = out.rstrip("\0")
    if not out:
        return None
    meta, _ = out.split("\t", 1)
    mode, kind, blob = meta.split()
    if kind != "blob":
        raise ValueError(f"{path}: not a file at {commit[:12]} ({kind})")
    return mode, blob


def read_list(dest):
    p = dest / OVERLAY / LIST
    rows = {}
    for line in p.read_text().splitlines():
        if line.strip():
            mode, rel = line.split(" ", 1)
            rows[rel] = mode
    return rows


def write_list(dest, rows):
    lines = [f"{rows[k]} {k}\n" for k in sorted(rows, key=lambda s: s.encode())]
    (dest / OVERLAY / LIST).write_text("".join(lines))


def safe_rel(rel):
    p = Path(rel)
    if p.is_absolute() or ".." in p.parts or any(name.casefold() == ".git" for name in p.parts):
        raise ValueError(f"unsafe path {rel}")
    return p


def overlay_path(dest, rel):
    path = dest
    for part in (OVERLAY / safe_rel(rel)).parts:
        path /= part
        if path.is_symlink():
            raise ValueError(f"{rel}: symlink in the overlay")
    return path


def apply_path(src, commit, base, dest, rows, rel, dry=False):
    """Bring one path of the overlay to its state at `commit`. Returns a description or None."""
    target = overlay_path(dest, rel)
    now, orig = entry(src, commit, rel), entry(src, base, rel)
    if now is None and orig is not None:
        raise ValueError(f"{rel}: deleted from the base tree; an overlay cannot express that")
    if now is None or now == orig:
        if rel in rows:
            del rows[rel]
            if dry:
                return f"drop {rel}"
            if target.exists():
                target.unlink()
            top = dest / OVERLAY
            for d in target.parents:  # no empty folders left behind by a dropped subtree
                if d == top or not d.is_relative_to(top) or any(d.iterdir()):
                    break
                d.rmdir()
            return f"drop {rel}"
        return None
    mode, blob = now
    if mode not in ("100644", "100755"):
        raise ValueError(f"{rel}: mode {mode} not supported in the overlay")
    if not dry:
        data = git(src, "cat-file", "blob", blob)
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(data)
        target.chmod(0o755 if mode == "100755" else 0o644)
    verb = "set" if rel in rows else "add"
    rows[rel] = mode
    return f"{verb} {rel}"


def origin_of(src, commit):
    """The original source commit (a cherry-picked replay names it in its message)."""
    msg = text(src, "log", "-1", "--format=%B", commit)
    for line in msg.splitlines():
        if line.startswith("(cherry picked from commit ") and line.endswith(")"):
            return line[len("(cherry picked from commit "):-1]
    return text(src, "rev-parse", commit)


def write_source(dest, base, commit, origin):
    (dest / OVERLAY / SOURCE).write_text(
        "# The Switch source this folder is synced from (tools/switch_swhd_sync.py).\n"
        f"scbl-nx-base {base}\nsource-commit {commit}\norigin-commit {origin}\n")


def replay(src, rng, base, dest, dry=False):
    if not dry:
        if git(dest, "diff", "--cached", "--name-only"):
            raise ValueError("Replay refused because the index contains staged changes")
        if git(dest, "status", "--porcelain", "--untracked-files=all", "--", str(OVERLAY)):
            raise ValueError("Replay requires a clean Switch overlay")
    for name in (LIST, SOURCE):
        overlay_path(dest, name)
    rows = read_list(dest)
    commits = text(src, "rev-list", "--reverse", "--first-parent", rng).split()
    done = []
    for c in commits:
        parent = text(src, "rev-parse", f"{c}^1")
        paths = git(src, "diff-tree", "-r", "-z", "--no-renames", "--name-only", parent, c).decode().split("\0")
        changes = [d for d in (apply_path(src, c, base, dest, rows, rel, dry) for rel in paths if rel) if d]
        if dry:
            done.append((c, changes))
            continue
        write_list(dest, rows)
        origin = origin_of(src, c)
        write_source(dest, base, c, origin)
        git(dest, "add", "-A", "--", str(OVERLAY))
        fmt = text(src, "log", "-1", "--format=%an%x00%ae%x00%aI", c).split("\0")
        msg = git(src, "log", "-1", "--format=%B", c).decode().rstrip("\n")
        msg += f"\n\n{TRAILER}: {origin}\n" if origin == c else f"\n\n{TRAILER}: {origin} (export {c})\n"
        env = dict(os.environ, GIT_AUTHOR_NAME=fmt[0], GIT_AUTHOR_EMAIL=fmt[1], GIT_AUTHOR_DATE=fmt[2])
        r = subprocess.run(["git", "-C", str(dest), "diff", "--cached", "--quiet"])
        if r.returncode == 0:
            done.append((c, ["(no overlay change)"]))
            continue
        git(dest, "commit", "-q", "--only", "-F", "-", "--", str(OVERLAY), env=env, data=msg.encode())
        done.append((c, changes))
    return done


def check(src, commit, base, dest):
    """List of drift findings between the overlay and diff(base, commit)."""
    rows = read_list(dest)
    want = {}
    out = git(src, "diff-tree", "-r", "-z", "--no-renames", base, commit).decode().split("\0")
    # -z raw format: ":m1 m2 b1 b2 S\0path\0"
    it = iter(out)
    for meta in it:
        if not meta:
            continue
        rel = next(it)
        _, m2, _, b2, status = meta[1:].split()
        if status == "D":
            want[rel] = None
        else:
            want[rel] = (m2, b2)
    issues = []
    for rel, w in sorted(want.items()):
        if w is None:
            issues.append(f"base path deleted in source: {rel}")
            continue
        if rel not in rows:
            issues.append(f"missing in overlay: {rel}")
            continue
        if rows[rel] != w[0]:
            issues.append(f"mode {rows[rel]} != {w[0]}: {rel}")
        f = dest / OVERLAY / safe_rel(rel)
        if not f.is_file():
            issues.append(f"listed but absent: {rel}")
            continue
        data = f.read_bytes()
        have = subprocess.run(["git", "hash-object", "--no-filters", "--stdin"], input=data,
                              capture_output=True, check=True).stdout.decode().strip()
        if have != w[1]:
            issues.append(f"content differs: {rel}")
    for rel in sorted(set(rows) - set(want)):
        issues.append(f"listed but equal to the base (or absent) in source: {rel}")
    return issues


def pins(src, commit, base):
    def tree(c):
        return text(src, "rev-parse", f"{c}^{{tree}}")
    return {"BASE_TREE": tree(base), "SHARED_TREE": tree(commit)}


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--source", type=Path, required=True, help="Git repository of the Switch source line")
    ap.add_argument("--base", required=True, help="pinned scbl-nx base commit")
    ap.add_argument("--dest", type=Path, default=Path.cwd(), help="NativeU checkout (default: here)")
    sub = ap.add_subparsers(dest="cmd", required=True)
    r = sub.add_parser("replay")
    r.add_argument("range", help="source commits, e.g. OLD..NEW")
    r.add_argument("--dry-run", action="store_true", help="preview the range without writing or committing")
    c = sub.add_parser("check")
    c.add_argument("commit")
    p = sub.add_parser("pins")
    p.add_argument("commit")
    a = ap.parse_args(argv)
    if a.cmd == "replay":
        for c, changes in replay(a.source, a.range, a.base, a.dest.resolve(), a.dry_run):
            print(f"{c[:12]}: {len(changes)} path(s)")
        return 0
    if a.cmd == "check":
        issues = check(a.source, a.commit, a.base, a.dest.resolve())
        for i in issues:
            print(i)
        print(f"{'DRIFT' if issues else 'in sync'}: overlay vs {a.commit} ({len(issues)} finding(s))")
        return 1 if issues else 0
    for k, v in pins(a.source, a.commit, a.base).items():
        print(f"{k} = \"{v}\"")
    return 0


if __name__ == "__main__":
    sys.exit(main())
