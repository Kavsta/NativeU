"""Inspect and pin the Wii U archive layers without unpacking game content."""
from dataclasses import replace
import os
from pathlib import Path
import re
import subprocess
import tempfile

if __package__:
    from . import wiiu_region as regions
else:
    import wiiu_region as regions


def layers(tool, source):
    values = subprocess.check_output([tool, "layers", source], text=True).splitlines()
    if len(values) not in (1, 2) or not all(
            re.fullmatch(r"[0-9a-fA-F]{16}_[vV][0-9]+", layer) for layer in values):
        raise ValueError("Invalid WUA layer selection")
    return tuple(values)


def settings(selected, digest):
    return {"NWIIU_WUA_TITLE": selected[0],
            "NWIIU_WUA_UPDATE": selected[1] if len(selected) == 2 else "none",
            "NWIIU_WUA_RPX": os.getenv("NWIIU_WUA_RPX", ""),
            "NWIIU_WUA_RPX_SHA256": digest}


def read_layer(tool, source, layer):
    # Never overlay the XML files before validation. An update may omit one.
    with tempfile.TemporaryDirectory() as tmp:
        folder = Path(tmp)
        for name in ("meta/meta.xml", "code/app.xml"):
            out = folder / name
            out.parent.mkdir()
            with out.open("wb") as f:
                proc = subprocess.run([tool, "layer-cat", source, layer, name], stdout=f)
            if proc.returncode == 3:
                out.unlink()
            else:
                proc.check_returncode()
        fields = regions.read_fields(folder, strict=True)
        if layer.lower().startswith("00050000") and (fields[0] or "").startswith("0005000e"):
            raise ValueError(f"WUA base {layer} contains update metadata")
        meta = regions.Metadata(*fields)
    title = "00050000" + layer[8:16].lower()
    version = int(layer[18:])
    if ((meta.title_id and meta.title_id != title)
            or (meta.version is not None and meta.version != version)):
        raise ValueError(f"WUA metadata disagrees with {layer}")
    return replace(meta, title_id=title, version=version, base_version=version)


def environment(selected, digest=""):
    env = os.environ.copy()
    for key, value in settings(selected, digest).items():
        if value:
            env[key] = value
        else:
            env.pop(key, None)
    return env


def inspect(tool, source):
    selected = layers(tool, source)
    meta = read_layer(tool, source, selected[0])
    if len(selected) == 2:
        meta = regions.merge_metadata(meta, read_layer(tool, source, selected[1]))
    digest = subprocess.check_output([tool, "rpx-sha256", source], text=True,
                                     env=environment(selected)).strip()
    if not re.fullmatch(r"[a-f0-9]{64}", digest):
        raise ValueError("Invalid WUA executable digest")
    return selected, meta, digest
