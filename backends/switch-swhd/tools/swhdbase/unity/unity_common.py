"""Shared helpers of the unity tools: git access, strand list, trees, feature extraction. Host only, standard library."""
import os
import re
import subprocess

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(os.path.join(HERE, "../../.."))


def git(repo, *args, check=True):
    p = subprocess.run(["git", "-C", repo, *args], capture_output=True)
    if check and p.returncode:
        raise RuntimeError("git %s: %s" % (" ".join(args), p.stderr.decode("utf-8", "replace").strip()))
    return p.stdout.decode("utf-8", "replace")


def is_ancestor(repo, a, b):
    return subprocess.run(["git", "-C", repo, "merge-base", "--is-ancestor", a, b], capture_output=True).returncode == 0


def patch_ids(repo, *log_args):
    """{patch-id: commit} of the non-merge commits `git log` lists (paths relative to --relative=, when given)"""
    log = subprocess.run(["git", "-C", repo, "log", "--no-merges", "-p", "--full-index", "--no-color", *log_args],
                         capture_output=True, check=True).stdout
    out = subprocess.run(["git", "-C", repo, "patch-id", "--stable"], input=log, capture_output=True, check=True).stdout
    return dict(line.split() for line in out.decode().splitlines())


def shared_start(path):
    """the first commit of the shared line (strands.tsv), or None"""
    with open(path) as f:
        return next((line.split("\t")[1].strip() for line in f if line.startswith("# shared-line\t")), None)


def load_strands(path):
    out = []
    with open(path) as f:
        lines = f.readlines()
    for line in lines:
        if line.strip() and not line.startswith("#"):
            name, ref, base, kind = line.rstrip("\n").split("\t")
            out.append(dict(name=name, ref=ref, base=base, kind=kind))
    return out


KINDS = ("commit", "word", "default", "reader", "func", "file", "test", "asserts")


def load_waivers(path):
    out = {}
    if os.path.exists(path):
        with open(path) as fh:
            lines = fh.readlines()
        for line in lines:
            if line.strip() and not line.startswith("#"):
                f = line.rstrip("\n").split("\t")
                if len(f) < 3 or not all(x.strip() for x in f[:3]) or f[0].split(":")[0] not in KINDS:
                    raise SystemExit("bad waiver (needs kind:name<TAB>reason<TAB>who): %r" % line)
                out[f[0]] = (f[1], f[2])
    return out


def waived(waivers, kind, name):
    if kind == "commit":
        return any(k.startswith("commit:") and len(k) >= 14 and name.startswith(k[7:]) for k in waivers)
    return "%s:%s" % (kind, name) in waivers


TEST_RE = re.compile(r"(^|/)(test_[^/]*|mutate_[^/]*|mut_[^/]*|check_[^/]*\.cpp)$|_test\.(cpp|py|sh)$|_mutants\.sh$")
SKIP_DIRS = ("runtime/third_party/", "android/")


def is_test(path):
    return bool(TEST_RE.search(path)) and not path.startswith(SKIP_DIRS)


def is_source(path):
    """files the words, defaults and functions are read from"""
    if path.startswith(SKIP_DIRS) or is_test(path) or path.startswith("runtime/tools/"):
        return False
    if path.startswith("runtime/"):
        return path.endswith((".cpp", ".h", ".c", ".mm", ".hpp"))
    return path == "CMakeLists.txt" or (path.startswith("cmake/") and path.endswith(".cmake"))


class Tree:
    """Files of a commit, a tree object or a folder: {path: (repo, blob)} or {path: (None, file)}; text read lazily.
    prefix: only the files under it, with the prefix cut off (a backend folder inside another repo)."""
    _blobs = {}

    def __init__(self, repo=None, ref=None, prefix=""):
        self.files = {}
        if ref is None:
            return
        prefix = prefix.rstrip("/") + "/" if prefix else ""
        if os.path.isdir(ref):
            top = git(ref, "rev-parse", "--show-toplevel", check=False).strip()
            if top and os.path.realpath(top) == os.path.realpath(ref):
                names = git(ref, "ls-files", "-co", "--exclude-standard", "-z").split("\0")
            else:  # an assembled source folder that is not a repository
                names = [os.path.relpath(os.path.join(d, f), ref) for d, _, fs in os.walk(ref) for f in fs]
            for p in names:
                full = os.path.join(ref, p)
                if p.startswith(prefix) and p and os.path.isfile(full):
                    self.files[p[len(prefix):]] = (None, full)
        else:
            for rec in git(repo, "ls-tree", "-r", "-z", "--full-tree", ref).split("\0"):
                if rec:
                    meta, p = rec.split("\t", 1)
                    mode, typ, sha = meta.split()
                    if typ == "blob" and p.startswith(prefix):
                        self.files[p[len(prefix):]] = (repo, sha)

    def overlay(self, other):
        t = Tree()
        t.files = dict(self.files)
        t.files.update(other.files)
        return t

    def has(self, path):
        return path in self.files

    def prefetch(self, paths):
        by_repo = {}
        for p in paths:
            repo, sha = self.files.get(p, (None, None))
            if repo and sha not in Tree._blobs:
                by_repo.setdefault(repo, set()).add(sha)
        for repo, want in by_repo.items():
            want = sorted(want)
            out = subprocess.run(["git", "-C", repo, "cat-file", "--batch"], input=("\n".join(want) + "\n").encode(),
                                 capture_output=True, check=True).stdout
            i = 0
            for sha in want:
                nl = out.index(b"\n", i)
                size = int(out[i:nl].split()[2])
                Tree._blobs[sha] = out[nl + 1:nl + 1 + size].decode("utf-8", "replace")
                i = nl + 1 + size + 1

    def text(self, path):
        if path not in self.files:
            return ""
        repo, x = self.files[path]
        if repo is None:
            with open(x, errors="replace") as f:
                return f.read()
        self.prefetch([path])
        return Tree._blobs[x]


WORD_RE = re.compile(r'"((?:YEXP|WWHD|PMCS|SCBL)_[A-Z0-9_]*[A-Z0-9])(?=["=])')
TABLE_RE = re.compile(r'\{\s*"((?:YEXP|WWHD|PMCS|SCBL)_[A-Z0-9_]+)"\s*,\s*([^{}]*?)\s*\}')
TABLE_FILES = ("yexp_word_defaults.h", "yexp_main.cpp")
FUNC_RE = re.compile(r'^(?!(?:return|if|for|while|switch|else|namespace)\b)[A-Za-z_][\w:<>,\*& "]*[ \*&]'
                     r'([A-Za-z_]\w{4,})\s*\([^;]*(\{.*)?$')
ASSERT_RE = re.compile(r"\bCHECK\w*\s*\(|\bassert\w*\s*\(|self\.assert\w+\(|\bdef test_|\bexpect\w*\s*\(|\bFAIL\b|^\s*assert\b")


_C_TOKENS = re.compile(r'''("(?:\\.|[^"\\\n])*")|('(?:\\[^'\n]{1,8}|[^'\\\n])')|//[^\n]*|/\*.*?\*/''', re.S)


def strip_c(text):
    """the text without comments and `#if 0` regions; line numbers kept, string literals untouched"""
    text = _C_TOKENS.sub(lambda m: m.group(1) or m.group(2) or " " + "\n" * m.group(0).count("\n"), text)
    out, dead = [], []  # dead: one flag per open #if inside an `#if 0`
    for line in text.split("\n"):
        s = line.replace(" ", "")
        if dead:
            if s.startswith("#if"):
                dead.append(True)
            elif s.startswith("#endif"):
                dead.pop()
            elif len(dead) == 1 and s.startswith(("#else", "#elif")):
                dead = []
            out.append("")
        elif s == "#if0":
            dead = [True]
            out.append("")
        else:
            out.append(line)
    return "\n".join(out)


def test_lines(path, text):
    """-> {'code#k'}: what a test file checks. Its assertion lines, or every code line when it has none (a shell
    driver, a mutant list); comments do not count; k numbers repeats"""
    if path.endswith((".py", ".sh")):
        lines = [re.sub(r"\s+", " ", re.sub(r"(^|\s)#(?![!{]).*$", "", line)).strip() for line in text.split("\n")]
    else:
        lines = [re.sub(r"\s+", " ", line).strip() for line in strip_c(text).split("\n")]
    lines = [line for line in lines if line]
    checks = [line for line in lines if ASSERT_RE.search(line)] or lines
    seen, out = {}, set()
    for line in checks:
        seen[line] = seen.get(line, 0) + 1
        out.add("%s#%d" % (line, seen[line]))
    return out


TABLE_NAME_RE = re.compile(r"\b(k[A-Z]\w*)\s*\[[^\]]*\](?:\s*\[\d*\])?\s*=")


def code_of(line):
    """a source line without its comment and with single spaces (a // inside a string literal is kept)"""
    m = re.match(r'((?:[^"\'/]|"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|/(?!/))*)', line)
    return re.sub(r"\s+", " ", m.group(1)).strip()


_cache = {}
_PARENS = re.compile(r"[A-Za-z_]\w{4,}\s*\(")


def _file_features(text, table_file, src):
    words, defaults, readers, funcs = set(), set(), set(), set()
    lines = strip_c(text).split("\n")
    table_name = "?"
    for i, line in enumerate(lines):
        if table_file:
            m = TABLE_NAME_RE.search(line)
            table_name = m.group(1) if m else table_name
        if '"' in line and ('"YEXP_' in line or '"WWHD_' in line or '"PMCS_' in line or '"SCBL_' in line):
            code = code_of(line)
            table_keys = set()
            if table_file:
                for k, v in TABLE_RE.findall(code):
                    defaults.add("%s/%s=%s" % (table_name, k, v.strip('"')))
                    table_keys.add(k)
            for k in WORD_RE.findall(code):
                words.add(k)
                if k not in table_keys:
                    nxt = code_of(lines[i + 1]) if i + 1 < len(lines) and not code.endswith(";") else ""
                    readers.add("%s\t%s" % (k, (code + " " + nxt).strip()))
        # a definition starts in column 0; the pre-tests keep the pattern off long data lines
        if src and line[:1].isalpha() and len(line) < 250 and "(" in line and _PARENS.search(line):
            m = FUNC_RE.match(line)
            if m:
                funcs.add(m.group(1))
    return words, defaults, readers, funcs


def features(tree):
    """-> dict of sets: word; default ('K=V' rows of the built-in tables); reader ('K<TAB>code of the reading line and,
    when that line does not end the statement, the next one'); func (functions defined at column 0 in runtime/src)"""
    paths = [p for p in tree.files if is_source(p)]
    tree.prefetch(paths)
    out = (set(), set(), set(), set())
    for p in paths:
        repo, x = tree.files[p]
        flags = (p.endswith(TABLE_FILES), p.startswith("runtime/src/"))
        key = (x,) + flags
        if repo is None or key not in _cache:
            _cache[key] = _file_features(tree.text(p), *flags)
        for o, part in zip(out, _cache[key]):
            o |= part
    return dict(zip(("word", "default", "reader", "func"), out))


def names(text, word):
    return bool(re.search(r"(?<![A-Za-z0-9_])%s(?![A-Za-z0-9_])" % re.escape(word), text))
