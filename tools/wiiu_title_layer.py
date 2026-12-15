#!/usr/bin/env python3
"""Read the archive layer identity from a decrypted Wii U title folder."""

from pathlib import Path
import re
import sys
import xml.etree.ElementTree as ET


_TITLE_ID = re.compile(r"[0-9a-fA-F]{16}\Z")
_BASE_PREFIX = "00050000"
_UPDATE_PREFIX = "0005000e"


def _xml_fields(path: Path, fields: tuple[str, ...]) -> dict[str, str]:
    try:
        root = ET.parse(path).getroot()
    except (ET.ParseError, OSError) as exc:
        raise ValueError(f"cannot read {path}: {exc}") from exc
    values = {}
    for field in fields:
        elements = root.findall(f"./{field}")
        if len(elements) > 1:
            raise ValueError(f"expected at most one {field} in {path}")
        if elements:
            values[field] = (elements[0].text or "").strip()
    return values


def _valid_id(value: str, path: Path) -> str:
    if not _TITLE_ID.fullmatch(value):
        raise ValueError(f"invalid title_id in {path}")
    return value.lower()


def _decimal_version(value: str, path: Path) -> int:
    if not value or not value.isascii() or not value.isdecimal():
        raise ValueError(f"invalid decimal title_version in {path}")
    version = int(value, 10)
    if version > 0xFFFFFFFF:
        raise ValueError(f"title_version out of range in {path}")
    return version


def _hex_version(value: str, path: Path) -> int:
    if not value or not re.fullmatch(r"[0-9a-fA-F]+", value):
        raise ValueError(f"invalid hexadecimal title_version in {path}")
    version = int(value, 16)
    if version > 0xFFFFFFFF:
        raise ValueError(f"title_version out of range in {path}")
    return version


def read_layer(folder: Path) -> tuple[str, int]:
    """Return ``(lowercase title ID, decimal version)`` for ``folder``.

    meta/meta.xml is required. code/app.xml is optional for compatibility with
    existing WUA inputs, but when present its title ID must agree with meta.xml.
    The expected update exception is app.xml's ``0005000E`` ID paired with the
    corresponding base ``00050000`` ID in meta.xml. app.xml title_version is
    required and hexadecimal when app.xml is present; meta.xml title_version
    is decimal.
    """
    folder = Path(folder)
    meta_path = folder / "meta" / "meta.xml"
    if meta_path.is_symlink() or meta_path.parent.is_symlink():
        raise ValueError(f"linked title metadata: {meta_path}")
    meta = _xml_fields(meta_path, ("title_id", "title_version"))
    if "title_id" not in meta or "title_version" not in meta:
        raise ValueError(f"missing title_id or title_version in {meta_path}")
    meta_id = _valid_id(meta["title_id"], meta_path)
    version = _decimal_version(meta["title_version"], meta_path)

    app_path = folder / "code" / "app.xml"
    if app_path.is_symlink() or app_path.parent.is_symlink():
        raise ValueError(f"linked title metadata: {app_path}")
    if not app_path.exists():
        return meta_id, version

    app = _xml_fields(app_path, ("title_id", "title_version"))
    if "title_id" not in app:
        raise ValueError(f"missing title_id in {app_path}")
    if "title_version" not in app:
        raise ValueError(f"missing title_version in {app_path}")
    app_id = _valid_id(app["title_id"], app_path)
    app_version = _hex_version(app["title_version"], app_path)
    if app_version != version:
        raise ValueError(
            f"title_version mismatch between {app_path} (hex {app_version}) "
            f"and {meta_path} (decimal {version})"
        )

    if app_id == meta_id:
        return app_id, version
    if (app_id.startswith(_UPDATE_PREFIX)
            and meta_id.startswith(_BASE_PREFIX)
            and app_id[8:] == meta_id[8:]):
        return app_id, version
    raise ValueError(f"title_id mismatch between {app_path} and {meta_path}")


def main() -> int:
    if len(sys.argv) != 2:
        print("usage: wiiu_title_layer.py FOLDER", file=sys.stderr)
        return 2
    try:
        title_id, version = read_layer(Path(sys.argv[1]))
    except ValueError as exc:
        print(f"wiiu_title_layer: {exc}", file=sys.stderr)
        return 2
    print(f"{title_id}\t{version}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
