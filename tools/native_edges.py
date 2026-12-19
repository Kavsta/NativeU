#!/usr/bin/env python3
"""Inspect one local native-edge capture. Print --hot-successors input.

The sidecar identifies a static RPX training build. The native builder must
recompute that identity from current inputs before reuse. The explicit path
for dynamic RPLs remains separate (rpl_profile.py). This is guest control-flow
data, independent of LLVM's compiler-specific profile format.
"""
import argparse
from collections import Counter
import hashlib
import json
import os
from pathlib import Path
import platform
import re
import struct
import sys


def _digest(path):
    with path.open("rb") as fp:
        return hashlib.file_digest(fp, "sha256").hexdigest()


def _module(source):
    """Mirror Section::analyzable_code and use the lowest code VA as origin."""
    image = source.read_bytes()
    if (source.suffix.lower() != ".rpx" or len(image) < 52
            or image[:6] != b"\x7fELF\x01\x02" or image[7:9] != b"\xca\xfe"
            or image[16:20] != b"\xfe\x01\x00\x14" or image[46:48] != b"\x00("):
        raise ValueError("Edge training requires a static Wii U RPX")
    start, = struct.unpack_from(">I", image, 32)
    count, = struct.unpack_from(">H", image, 48)
    if start + 40 * count > len(image):
        raise ValueError("Truncated RPX sections")
    ranges = []
    for i in range(count):
        kind, flags, addr, offset, size = struct.unpack_from(">5I", image, start + i * 40 + 4)
        if kind != 1 or not flags & 4 or not size:
            continue
        if offset + size > len(image):
            raise ValueError("Truncated code section")
        if flags & 0x08000000:  # SHF_RPL_ZLIB
            if size < 4:
                raise ValueError("Missing uncompressed code size")
            size, = struct.unpack_from(">I", image, offset)
        if addr % 4 or addr + size > 2**32:
            raise ValueError("Invalid code range")
        ranges.append([addr, addr + size])
    if not ranges:
        raise ValueError("No executable RPX code")
    return {"type": "static-rpx", "base": min(ranges)[0], "code": sorted(ranges),
            "sha256": hashlib.sha256(image).hexdigest()}


def _contains(module, pc):
    return pc % 4 == 0 and any(lo <= pc <= hi - 4 for lo, hi in module["code"])


def identity(source, config, functions, generator, edge_sources, *, fast=True, title_id=None):
    """Identify emitter inputs, including the instrumentation scope.

    generator can be a stable source/version stamp file instead of a tool
    binary. Do not use path, timestamp, Clang PGO or ThinLTO as guest keys.
    """
    module = _module(source)
    data = edge_sources.read_bytes()
    offsets = set()
    for row in data.decode("ascii").splitlines():
        if not re.fullmatch(r"[0-9a-fA-F]{8}", row.strip()):
            raise ValueError("Expected one eight-digit hex edge source PC per line")
        pc = int(row, 16)
        offset = pc - module["base"]
        if not _contains(module, pc) or offset in offsets:
            raise ValueError(f"Duplicate or non-code edge source {pc:08X}")
        offsets.add(offset)
    if not offsets:
        raise ValueError("Empty edge source selection")
    update = {}
    if source.parent.name.lower() == "code":
        for path in (source.parent / "app.xml", source.parent.parent / "meta" / "meta.xml"):
            if path.is_file():
                update[path.name] = _digest(path)
    options = {key: os.getenv("NWIIU_" + key) == "1" for key in
               ("CHAIN_LEAVES", "COPY_LOOPS", "NATIVE_REGIONS", "INTEGER_REGIONS")}
    if os.getenv("NWIIU_PAIR_SPANS") == "1":
        options["PAIR_SPANS"] = True
    options["NATIVE_REGIONS"] |= fast
    return {"schema": "nwiiu-native-edges-v1", "abi": "shared-ppc32-be-chain-v1",
            "architecture": platform.machine(), "system": platform.system(),
            "executable_sha256": module["sha256"], "module": module,
            "title_id": title_id, "update": update, "generator_sha256": _digest(generator),
            "config_sha256": _digest(config), "functions_sha256": _digest(functions) if functions else None,
            "fast": fast, "options": options, "scope_sha256": hashlib.sha256(data).hexdigest(),
            "source_offsets": sorted(offsets)}


def token(identity):
    data = json.dumps(identity, sort_keys=True, separators=(",", ":")).encode()
    return hashlib.sha256(data).hexdigest()


def write_sidecar(path, identity):
    if path.exists():
        verify_sidecar(path, identity)
        return
    with path.open("x") as fp:
        json.dump(identity, fp, indent=2, sort_keys=True)
        fp.write("\n")


def verify_sidecar(path, identity):
    if token(json.loads(path.read_text())) != token(identity):
        raise ValueError("Stale edge profile metadata for this module or build")


# One terminal outcome and an optional exit reason; see runtime/native_edges.h.
_OUTCOMES = ("none", "direct", "taken", "fallthrough", "indirect")
_EXITS = ("chain", "guard", "budget", "import", "interpreter", "dispatch", "fault")


def _read(raw_path, identity):
    if (identity.get("schema") != "nwiiu-native-edges-v1"
            or identity["module"]["type"] != "static-rpx"):
        raise ValueError("Incompatible edge profile format or module type")
    module = identity["module"]
    base = module["base"]
    scope = set(identity["source_offsets"])
    seen = set()
    edges = Counter()
    with raw_path.open(encoding="ascii") as fp:
        if fp.readline() != f"NWIIU-EDGES 1 {token(identity)}\n":
            raise ValueError("Stale or unbound edge capture")
        for line in fp:
            if line.startswith("END "):
                break
            if not re.fullmatch(r"\d{1,2} [\da-fA-F]{8} [\da-fA-F]{8} [\da-fA-F]{2} [1-9]\d{0,19}\n", line):
                raise ValueError("Malformed edge record")
            tid, src, dst, kind, count = line.split()
            src, dst, kind = (int(v, 16) for v in (src, dst, kind))
            key = (int(tid), src, dst, kind)
            valid_kind = kind == 0x60 or (kind >> 4 < 6 and 1 <= (kind & 15) <= 4)
            if (int(tid) >= 16 or key in seen or len(seen) >= 16 * 16384
                    or int(count) >= 2**64 or src - base not in scope or not _contains(module, src)
                    or not valid_kind):
                raise ValueError("Invalid or out-of-scope edge")
            seen.add(key)
            # Never reinterpret an unbound address as a target in this module.
            target = dst - base if _contains(module, dst) else None
            edges[src - base, target, kind] += int(count)
        else:
            raise ValueError("Truncated edge capture")
        fields = line.split()
        if (len(fields) != 4 or not line.endswith("\n") or fp.read(1) or not seen
                or fields[1:3] != [str(len(seen)), str(sum(edges.values()))]):
            raise ValueError("Incomplete or inconsistent edge capture")
        if fields[3] != "0":
            raise ValueError(f"Edge capture lost events ({fields[3]}), narrow the selection")
    return edges


def analyze(raw_path, identity, *, minimum=100, limit=512, percent=90):
    """Rank observed, successful direct transitions. Include exits and
    unsupported edges in each source's denominator to avoid overstating bias.
    """
    if minimum < 1 or not 1 <= limit <= 4096 or not 1 <= percent <= 100:
        raise ValueError("Invalid edge thresholds")
    edges = _read(raw_path, identity)
    sources, candidates, exits = Counter(), Counter(), Counter()
    for (src, dst, kind), n in edges.items():
        sources[src] += n
        exits[_EXITS[kind >> 4]] += n
        if kind in (1, 2, 3) and dst is not None:
            candidates[src, dst] += n
    chosen = {}
    selected_hits = 0
    for (src, dst), count in sorted(candidates.items(), key=lambda item: (-item[1], item[0])):
        if count < minimum or len(chosen) == limit:
            break
        if src not in chosen and count * 100 >= sources[src] * percent:
            chosen[src] = dst
            selected_hits += count
    base = identity["module"]["base"]
    lines = "".join(f"{base + src:08X} {base + dst:08X}\n" for src, dst in sorted(chosen.items()))
    if lines:
        lines = f"# RPX-SHA256 {identity['executable_sha256']}\n" + lines
    report = {"identity": identity, "hits": sum(sources.values()), "exits": exits,
              "observed_sources": len(sources), "selected_sources": len(chosen),
              "selected_hits": selected_hits, "minimum": minimum, "limit": limit, "percent": percent,
              "edges": [{"from_offset": src, "to_offset": dst, "outcome": _OUTCOMES[kind & 15],
                         "exit": _EXITS[kind >> 4], "hits": n}
                        for (src, dst, kind), n in edges.items()]}
    return lines, report


def plan(raw_path, identity, *, minimum=100, limit=512, percent=90):
    lines, _ = analyze(raw_path, identity, minimum=minimum, limit=limit, percent=percent)
    if not lines:
        raise ValueError("No observed direct edges passed the selection thresholds")
    return lines


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("sidecar", type=Path)
    p.add_argument("raw", type=Path)
    p.add_argument("--minimum", type=int, default=100)
    p.add_argument("--limit", type=int, default=512)
    p.add_argument("--percent", type=int, default=90)
    p.add_argument("--report", type=Path, help="new JSON file with module-relative offsets")
    args = p.parse_args()
    try:
        lines, report = analyze(args.raw, json.loads(args.sidecar.read_text()),
                                minimum=args.minimum, limit=args.limit, percent=args.percent)
        if args.report:
            with args.report.open("x") as fp:
                json.dump(report, fp, indent=2, sort_keys=True)
                fp.write("\n")
        print(f"Selected {report['selected_sources']} of {report['observed_sources']} sources, "
              f"{report['selected_hits']} of {report['hits']} transitions", file=sys.stderr)
        print(lines, end="")
    except (ValueError, OSError, KeyError, TypeError, AttributeError) as exc:
        p.exit(1, f"Edge selection stopped: {exc}\n")


if __name__ == "__main__":
    main()
