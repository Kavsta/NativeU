#!/usr/bin/env python3
"""Read the archive layer identity from a decrypted Wii U title folder."""

from pathlib import Path
import re
import sys
import xml.etree.ElementTree as ET


_TITLE_ID = re.compile(r"[0-9a-fA-F]{16}\Z")
_BASE_PREFIX = "00050000"
_UPDATE_PREFIX = "0005000e"


def _xml_fields(path: Path, *, strict: bool) -> dict[str, str]:
    try:
        root = ET.parse(path).getroot()
    except (ET.ParseError, OSError) as exc:
        if not strict and isinstance(exc, ET.ParseError):
            return {}
        raise ValueError(f"cannot read {path}: {exc}") from exc
    values = {}
    for field in ("title_id", "title_version", "product_code", "region"):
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


def read_fields(folder: Path, *, require_layer=False, strict=True):
    """Read a single physical layer. Keep the app update ID for archive naming.

    An archive or update needs a complete menu and (if present) app identity.
    Loose RPX inputs may have only app.xml or only part of the metadata.
    In both modes, never silently choose between conflicting values.
    """
    title = version = product = mask = None
    for rel in ("meta/meta.xml", "code/app.xml"):
        path = Path(folder) / rel
        app = rel == "code/app.xml"
        if path.is_symlink() or path.parent.is_symlink():
            raise ValueError(f"linked title metadata: {path}")
        if not path.exists() and (app or not require_layer):
            continue
        fields = _xml_fields(path, strict=strict or require_layer)
        if require_layer:
            for key in ("title_id", "title_version"):
                if key not in fields:
                    raise ValueError(f"missing {key} in {path}")
        if "title_id" in fields:
            value = _valid_id(fields["title_id"], path)
            if (title is not None and title != value and not (
                    title.startswith(_BASE_PREFIX) and value.startswith(_UPDATE_PREFIX)
                    and title[8:] == value[8:])):
                raise ValueError(f"title_id mismatch in {folder}: Wii U title IDs disagree")
            title = value
        if "title_version" in fields:
            parse = _hex_version if app else _decimal_version
            value = parse(fields["title_version"], path)
            if version is not None and version != value:
                raise ValueError(f"title_version mismatch in {folder}: meta {version}, app {value}")
            version = value
        if fields.get("product_code"):
            value = fields["product_code"].upper()
            if not re.fullmatch(r"[A-Z0-9-]{1,32}", value):
                raise ValueError(f"invalid product_code in {path}")
            if product and value != product:
                raise ValueError(f"product_code mismatch in {folder}")
            product = value
        if "region" in fields:
            if not re.fullmatch(r"[0-9a-fA-F]{1,8}", fields["region"]):
                raise ValueError(f"invalid region mask in {path}")
            value = int(fields["region"], 16)
            if mask is not None and value != mask:
                raise ValueError(f"region mask mismatch in {folder}")
            mask = value
    return title, version, product, mask


def read_layer(folder: Path) -> tuple[str, int]:
    """Return the physical title ID and decimal version for an archive layer."""
    title, version, _, _ = read_fields(folder, require_layer=True)
    return title, version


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
