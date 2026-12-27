"""Window and bundle titles: "NativeU - <Game>". Pure helpers, no I/O beyond small reads."""
import re
import shlex
import tomllib
import xml.etree.ElementTree as ET

PREFIX = "NativeU"
GENERIC_NAMES = {"Generic Wii U Title"}
REGION_SUFFIX = re.compile(r"\s*\((?:USA?|EUR?|PAL|JPN?|Japan|Europe)[^)]*\)\s*$")


def format_title(game=None):
    """'NativeU - Game'; an already prefixed or empty name is handled."""
    name = " ".join(str(game or "").split())
    if not name or name == PREFIX:
        return PREFIX
    if name.startswith(PREFIX + " - "):
        return name
    return f"{PREFIX} - {name}"


def profile_name(config_text):
    """display_name, else project_name minus a trailing region tag, from a profile TOML."""
    cfg = tomllib.loads(config_text)
    for key in ("display_name", "project_name"):
        value = str(cfg.get(key, "")).strip()
        if key == "project_name":
            value = REGION_SUFFIX.sub("", value)
        if value and value not in GENERIC_NAMES:
            return value
    return None


def meta_longname(xml_bytes):
    """First non-empty longname_en (then any longname_*) from a Wii U meta.xml."""
    try:
        root = ET.fromstring(xml_bytes)
    except ET.ParseError:
        return None
    for tag in ["longname_en"] + sorted({e.tag for e in root if e.tag.startswith("longname_")}):
        value = (root.findtext(tag) or "").replace("\n", " ").strip()
        if value:
            return value
    return None


def wii_disc_name(header):
    """Game name from a 0x40+ byte disc header (name field at 0x20); None if blank."""
    raw = bytes(header[0x20:0x60]).split(b"\0", 1)[0]
    text = raw.decode("ascii", "ignore").strip()
    return text or None


def resolve(*candidates, fallback=None):
    """First non-empty candidate, else the fallback (title id / disc id), as a window title."""
    for c in candidates:
        if c and str(c).strip():
            return format_title(c)
    return format_title(fallback)


def shell_default_export(var, title):
    """Launcher line that sets VAR to the title unless the caller already set it."""
    if not re.fullmatch(r"[A-Z0-9_]+", var):
        raise ValueError("Invalid variable name")
    return f'if [[ -z "${{{var}+x}}" ]]; then export {var}={shlex.quote(title)}; fi'
