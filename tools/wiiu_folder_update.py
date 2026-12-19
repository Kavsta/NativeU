"""Build an immutable, private view of an extracted Wii U title plus one update."""
from dataclasses import dataclass
import ctypes
import hashlib
import os
from pathlib import Path
import shutil
import sys
import tempfile
import unicodedata

if __package__:
    from .wiiu_title_layer import read_fields
    from .wiiu_region import Metadata, merge_metadata
else:
    from wiiu_title_layer import read_fields
    from wiiu_region import Metadata, merge_metadata


def _contents(root):
    """Preserve empty directories. Refuse links and special files before copying."""
    def walk(path):
        if path.is_symlink():
            raise ValueError(f"Symlink in Wii U layer: {path}")
        rel = path.relative_to(root)
        if path.is_dir():
            yield rel, None
            for child in sorted(path.iterdir()):
                yield from walk(child)
        elif path.is_file():
            yield rel, path
        else:
            raise ValueError(f"Expected regular file or directory: {path}")

    for name in ("code", "content", "meta"):
        folder = root / name
        if not folder.is_dir():
            raise ValueError(f"Missing Wii U directory: {folder}")
        yield from walk(folder)


def _fingerprint(entries):
    digest = hashlib.sha256()
    for rel, path in sorted(entries.items()):
        digest.update(os.fsencode(rel) + b"\0")
        if path is None:
            digest.update(b"D")
        else:
            with path.open("rb") as f:
                digest.update(b"F" + hashlib.file_digest(f, "sha256").digest())
    return digest.hexdigest()


def _source_fingerprint(layers):
    digest = hashlib.sha256()
    for entries in layers:
        for rel, path in sorted(entries.items()):
            digest.update(os.fsencode(rel) + b"\0")
            if path is None:
                digest.update(b"D")
            else:
                stat = path.stat(follow_symlinks=False)
                digest.update(b"F")
                digest.update(f"{stat.st_mode & 0o7777}:{stat.st_size}:"
                              f"{stat.st_mtime_ns}:{stat.st_ctime_ns}".encode("ascii"))
    return digest.hexdigest()


def _clonefile(source, destination):
    """Clone one file on APFS; return false when clonefile is unavailable."""
    if sys.platform != "darwin":
        return False
    try:
        clonefile = ctypes.CDLL(None, use_errno=True).clonefile
    except (AttributeError, OSError):
        return False
    clonefile.argtypes = (ctypes.c_char_p, ctypes.c_char_p, ctypes.c_int)
    clonefile.restype = ctypes.c_int
    return clonefile(os.fsencode(source), os.fsencode(destination), 0) == 0


def _copy_file(source, destination):
    if not _clonefile(source, destination):
        shutil.copy2(source, destination)


@dataclass
class UpdateView:
    title: str
    version: int
    rpx: Path
    entries: dict[Path, Path | None]
    sources: tuple[Path, Path]
    source_fingerprint: str
    metadata: Metadata

    @property
    def executable(self):
        return self.entries[self.rpx]

    def stage(self, cache):
        """Old apps keep the tree they were built against, even after a new patch."""
        cache = cache.resolve()
        current_sources = tuple(dict(_contents(root)) for root in self.sources)
        if _source_fingerprint(current_sources) != self.source_fingerprint:
            raise ValueError("Wii U input changed after update selection")
        stamp = _fingerprint(self.entries)
        root = cache / f"{self.title}_v{self.version}" / stamp
        if root.is_symlink():
            raise ValueError(f"Unexpected overlay link: {root}")
        if not root.exists():
            root.parent.mkdir(parents=True, exist_ok=True)
            with tempfile.TemporaryDirectory(dir=root.parent) as tmp:
                view = Path(tmp) / "game"
                view.mkdir()
                for rel, source in self.entries.items():
                    dest = view / rel
                    if source is None:
                        dest.mkdir()
                    else:
                        _copy_file(source, dest)
                if (_fingerprint(dict(_contents(view))) != stamp
                        or _source_fingerprint(
                            tuple(dict(_contents(source)) for source in self.sources)
                        ) != self.source_fingerprint):
                    raise ValueError("Wii U input changed during staging")
                view.rename(root)
        elif _fingerprint(dict(_contents(root))) != stamp:
            raise ValueError(f"Modified Wii U overlay, choose a clean build directory: {root}")
        return root / self.rpx


def select_update(base_rpx, updates):
    base_rpx = Path(base_rpx).expanduser()
    if base_rpx.is_symlink() or not base_rpx.is_file():
        raise ValueError("--update needs an existing regular RPX file")
    base_rpx = base_rpx.absolute()
    if base_rpx.parent.name != "code" or base_rpx.suffix.lower() != ".rpx":
        raise ValueError("--update needs an extracted Wii U folder or code/*.rpx")
    if not updates:
        raise ValueError("--update needs at least one update folder")
    base = base_rpx.parent.parent
    def layer(root):
        for part in ("code/app.xml", "meta/meta.xml"):
            path = root / part
            if not path.is_file() or path.is_symlink() or path.parent.is_symlink():
                raise ValueError(f"Missing or linked Wii U metadata: {path}")
        fields = read_fields(root, require_layer=True)
        return fields[0], Metadata(*fields)

    title, base_metadata = layer(base)
    if not title.startswith("00050000"):
        raise ValueError("Expected a base game before --update")
    choices = {}
    for folder in updates:
        folder = Path(folder).expanduser()
        if folder.is_symlink():
            raise ValueError(f"Update folder is a symlink: {folder}")
        folder = folder.resolve(strict=True)
        if not folder.is_dir():
            raise ValueError(f"Update folder is not a directory: {folder}")
        update_id, update_metadata = layer(folder)
        version = update_metadata.version
        if update_id != "0005000e" + title[8:]:
            raise ValueError(f"Update {update_id} does not match base {title}")
        if version in choices:
            raise ValueError(f"Ambiguous update version {version} for {title}")
        choices[version] = folder, merge_metadata(base_metadata, update_metadata)
    version = max(choices)
    update, metadata = choices[version]
    base_files, update_files = dict(_contents(base)), dict(_contents(update))
    if not any(p.parts[0] == "content" and source is not None
               for p, source in base_files.items()):
        raise ValueError("Base game has no content files")
    programs = [p for p in update_files
                if p.parent == Path("code") and p.suffix.lower() == ".rpx"]
    if programs and base_rpx.relative_to(base) not in programs:
        raise ValueError("Update contains a different RPX name")
    if not any(source is not None and
               (p.parts[0] == "content" or p.suffix.lower() in (".rpx", ".rpl"))
               for p, source in update_files.items()):
        raise ValueError("Update contains no code or content")

    entries, names = {}, {}
    for files in (base_files, update_files):
        for rel, source in files.items():
            folded = unicodedata.normalize("NFC", str(rel)).casefold()
            if names.setdefault(folded, rel) != rel:
                raise ValueError(f"Case or Unicode collision: {rel}")
            if rel in entries and (entries[rel] is None) != (source is None):
                raise ValueError(f"File/directory collision: {rel}")
            entries[rel] = source

    sources = (base, update)
    source_fingerprint = _source_fingerprint((base_files, update_files))
    return UpdateView(title, version, base_rpx.relative_to(base), entries,
                      sources, source_fingerprint, metadata)
