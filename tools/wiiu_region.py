"""Resolve a Wii U release separately from the console locale it will use."""
from dataclasses import dataclass
from pathlib import Path
import re
import tomllib

if __package__:
    from .wiiu_title_layer import read_fields
else:
    from wiiu_title_layer import read_fields


CONFIGS = Path(__file__).resolve().parents[1] / "configs"
GENERIC = CONFIGS / "generic.toml"
DR_LUIGI_US = "04389300db14206433572e0e06384f0b03d57706679fda49a5192449ed2d3990"


@dataclass(frozen=True)
class Metadata:
    """A logical title. Update IDs use their base's save namespace."""
    title_id: str | None = None
    version: int | None = None
    product_code: str | None = None
    region_mask: int | None = None
    base_version: int | None = None

    def __post_init__(self):
        if self.title_id is not None:
            if not re.fullmatch(r"[0-9a-fA-F]{16}", self.title_id):
                raise ValueError("Invalid Wii U title ID")
            title = self.title_id.lower()
            if title.startswith("0005000e"):
                title = "00050000" + title[8:]
            object.__setattr__(self, "title_id", title)
        for value in (self.version, self.base_version, self.region_mask):
            if value is not None and not 0 <= value <= 0xFFFFFFFF:
                raise ValueError("Invalid Wii U title version or region mask")


def read_metadata(folder, *, strict=False):
    fields = read_fields(folder, strict=strict)
    title, version, _, _ = fields
    return Metadata(*fields, base_version=version if title and title.startswith("00050000") else None)


def merge_metadata(base, update):
    """Overlay a verified update without discarding base-only locale fields."""
    if base.title_id and update.title_id and base.title_id != update.title_id:
        raise ValueError("Update does not match base title ID")
    if base.product_code and update.product_code and base.product_code != update.product_code:
        # Update metadata can use WUP-U for the same WUP-P release.
        # Require independent title identity and the complete regional SKU.
        if not (base.title_id and base.title_id == update.title_id
                and base.title_id.startswith("00050000")
                and re.fullmatch(r"WUP-P-[A-Z0-9]{4}", base.product_code)
                and update.product_code == "WUP-U-" + base.product_code[6:]):
            raise ValueError("Update product code does not match base game")
    if base.version is not None and update.version is not None and update.version < base.version:
        raise ValueError("Older update version than base game")
    mask = base.region_mask or update.region_mask
    if base.region_mask and update.region_mask:
        mask = base.region_mask & update.region_mask
        if not mask:
            raise ValueError("Update region mask does not overlap base game")
    return Metadata(base.title_id or update.title_id,
                    update.version if update.version is not None else base.version,
                    base.product_code or update.product_code, mask, base.version)


@dataclass(frozen=True)
class Selection:
    profile: Path
    region: int
    language: int
    country: int
    reason: str
    title_id: str | None


@dataclass(frozen=True)
class Variant:
    name: str
    title_id: str
    product_code: str
    region: int
    version: int | None
    require_hook: bool = False
    preset: str | None = None
    fast_preset: str | None = None
    shaders_on_demand: bool = False


# Exact executable hashes live in the bundled configs. Verify their declared
# identities as well, including the two regional releases sharing one binary.
VARIANTS = {
    "tphd-us-v81.toml": Variant("Twilight Princess HD v81", "000500001019e500", "WUP-P-AZAE", 2, 81, preset="tphd"),
    "tphd-eu-v81.toml": Variant("Twilight Princess HD v81", "000500001019e600", "WUP-P-AZAP", 4, 81, preset="tphd"),
    "color-splash-us-v16.toml": Variant("Color Splash USA", "000500001f600a00", "WUP-P-CNFE", 2, 16,
                                        require_hook=True, preset="color-splash-fast", shaders_on_demand=True),
    "color-splash.toml": Variant("Color Splash EU", "000500001f600b00", "WUP-P-CNFP", 4, 0, require_hook=True,
                                preset="color-splash-fast"),
    "mario-party-10-us.toml": Variant("Mario Party 10 USA", "0005000010162d00", "WUP-P-ABAE", 2, None),
    "yoshi-eu-v16.toml": Variant("Yoshi's Woolly World EU", "0005000010184e00", "WUP-P-AYCP", 4, 16,
                                 preset="yoshi", fast_preset="yoshi-fast"),
    "wwhd-eu-v0.toml": Variant("Wind Waker HD EU", "0005000010143600", "WUP-P-BCZP", 4, 0, require_hook=True,
                               preset="wwhd", fast_preset="wwhd-fast"),
    "pushmo-us-v0.toml": Variant("Pushmo World USA", "0005000010171f00", "WUP-P-WKEE", 2, 0, preset="pushmo"),
}
_LUIGI = Variant("Dr. Luigi USA", "0005000010152a00", "WUP-P-WAQE", 2, 0)


def _bundled(path):
    variant = VARIANTS[path.name]
    target = tomllib.loads(path.read_text()).get("target", {})
    if (not isinstance(target, dict)
            or str(target.get("title_id", "")).lower() != variant.title_id
            or target.get("product_code", variant.product_code) != variant.product_code
            or not isinstance(target.get("sha256"), str)
            or not re.fullmatch(r"[0-9A-Fa-f]{64}", target["sha256"])):
        raise ValueError(f"Invalid pinned {variant.name} target in {path}")
    return variant, target["sha256"].lower()


def _selection(path, meta, variant, reason):
    mask = meta.region_mask
    title = meta.title_id
    if variant is not None:
        if title and title != variant.title_id:
            raise ValueError(f"{variant.name} does not match title ID {title}")
        if meta.product_code and meta.product_code != variant.product_code:
            raise ValueError(f"{variant.name} does not match product code {meta.product_code}")
        if mask and not (mask & variant.region):
            raise ValueError(f"{variant.name} does not match region mask {mask:#x}")
        if (meta.version is not None and variant.version is not None
                and meta.version != variant.version):
            raise ValueError(f"{variant.name} requires pinned version {variant.version}, got {meta.version}")
        title = variant.title_id
        region = variant.region
        reason += f", verified {variant.name}"
    elif mask:
        # Prefer the existing EU console default where a game permits it.
        region = next((r for r in (4, 2, 1) if mask & r), None)
        if region is None:
            raise ValueError(f"Unsupported Wii U region mask {mask:#x}. Supported bits are 1, 2 and 4")
        reason += f", region mask {mask:#x}"
    else:
        # A missing mask must never make a product-code guess select hooks.
        product = meta.product_code or ""
        hint = re.fullmatch(r"WUP-P-[A-Z0-9]{3}([JEP])", product)
        known = {v.region for v in (*VARIANTS.values(), _LUIGI) if v.title_id == title}
        if len(known) == 1:
            region = known.pop()
            reason += ", title ID region"
        elif hint:
            region = {"J": 1, "E": 2, "P": 4}[hint[1]]
            reason += ", product code hint"
        else:
            region = 4
            reason += ", default EU region"
    # Country is an independent console setting. Retain the existing default.
    return Selection(path, region, 0 if region == 1 else 1, 49, reason, title)


def resolve(digest, metadata, config=None, *, profiles=None):
    """Select an exact known variant or a generic, hook-free fallback.

    A caller-supplied custom config remains an intentional override. Selecting
    a bundled config explicitly cannot bypass its release checks.
    """
    paths = tuple(profiles) if profiles is not None else tuple(CONFIGS / name for name in VARIANTS)
    # Title configs come with their game data: a known variant whose config is not in this checkout is no candidate.
    paths = tuple(p for p in paths if p.is_file())
    if config is not None:
        chosen = next((p for p in paths if p.resolve() == config.resolve()), None)
        if chosen is None:
            return _selection(config, metadata, None, "custom config")
        variant, expected = _bundled(chosen)
        if expected != digest:
            raise ValueError(f"{variant.name} requires its pinned RPX revision")
        return _selection(chosen, metadata, variant, "explicit profile + RPX")

    candidates = [(path, *_bundled(path)) for path in paths]
    candidates.append((GENERIC, _LUIGI, DR_LUIGI_US))
    matches = [(path, v) for path, v, expected in candidates if digest == expected]
    if not matches:
        # Check all revisions before declaring a missing hook. A known title
        # alone may identify a console region, never a native code profile.
        for _, v, _ in candidates:
            if v.title_id == metadata.title_id and v.require_hook:
                raise ValueError(f"{v.name} requires its pinned RPX revision for its address hooks. "
                                 "Use a custom --config for other revisions.")
        return _selection(GENERIC, metadata, None, "unknown RPX")
    if len(matches) > 1:
        if not metadata.title_id:
            raise ValueError("Shared RPX, supply metadata or an explicit regional --config")
        matches = [(p, v) for p, v in matches if v.title_id == metadata.title_id]
        if len(matches) > 1 and metadata.version is not None:
            matches = [(p, v) for p, v in matches if v.version == metadata.version]
        if len(matches) != 1:
            raise ValueError(f"No unique profile for title ID {metadata.title_id}. "
                             "Provide matching title metadata or use a custom --config")
    profile, variant = matches[0]
    return _selection(profile, metadata, variant, "RPX + title ID" if metadata.title_id else "unique RPX")
