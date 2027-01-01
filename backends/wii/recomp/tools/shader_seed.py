#!/usr/bin/env python3
"""A pre-warm list (WII_RECOMP_SHADER_SEED) from every record of what a title drew with.

  shader_seed.py OUT.bin IN... : IN is a shaders.bin (runtime/gx_recipes.c) or a shader capture
  (.yshcap, .yshcap.zst; platform/switch nx_wcap, whose kind 9 blobs are a shaders.bin header
  and one recipe).

A recipe is a draw's keys (what its shaders are written from) and the state around them. Every
computer reads the keys alike, but a backend without pipelines (the Switch's) records them with
an all-zero state. So each key is listed with every pipeline state (blending and channel writes,
what Metal builds a pipeline by) that any record has: a key then finds its pipeline ready
whichever of them it's drawn with. The list is game data: keep it out of the repository.
"""
import struct
import subprocess
import sys

HEADER, STATE = 32, 13  # sizeof(RecipeHeader), sizeof(GxRenderState)
DEPTH_WRITE, BOUNDING_BOX = 9, 0x80  # GX_RECIPE_BOUNDING_BOX: part of which program it is, not of its state.
CAPTURE_MAGIC, CHUNK_TAG, BLOB_ITEM, RECIPE_BLOB = b"YSHCAP01", 0x4B4E4843, 1, 9


def capture_blobs(data):
    """The kind 9 blobs of a capture; a torn last chunk ends it."""
    at = 16
    while at + 24 <= len(data):
        tag, method, _, stored, _ = struct.unpack_from("<IIIIQ", data, at)
        at += 24
        if tag != CHUNK_TAG or method or at + stored > len(data):
            return
        end = at + stored
        while at + 8 <= end:
            kind, length = struct.unpack_from("<II", data, at)
            at += 8
            if kind == BLOB_ITEM and length >= 16 and struct.unpack_from("<I", data, at + 8)[0] == RECIPE_BLOB:
                yield data[at + 16:at + length]
            at += (length + 3) & ~3
        at = end


def records(data):
    """(header, recipes) of a shaders.bin."""
    if len(data) < HEADER or data[:4] != b"WRSR":
        raise ValueError("not a shaders.bin")
    size = struct.unpack_from("<I", data, 8)[0]
    if size <= STATE:
        raise ValueError("bad record size")
    return data[:HEADER], [data[at:at + size] for at in range(HEADER, len(data) - size + 1, size)]


def read(path):
    if path.endswith(".zst"):
        data = subprocess.run(["zstd", "-dc", "--long=27", path], check=True, capture_output=True).stdout
    else:
        with open(path, "rb") as file:
            data = file.read()
    if data[:8] != CAPTURE_MAGIC:
        yield records(data)
        return
    for blob in capture_blobs(data):
        yield records(blob)


def pipeline_state(state):
    """What tells two pipelines of one program apart (gx_metal.m's pipeline_key)."""
    blend = state[:7] if state[0] else bytes(7)
    return blend, state[10], state[11]


def expand(recipes):
    """Every key with every pipeline state seen. An all-zero state counts as no record of one."""
    keys, states = {}, {}
    for recipe in recipes:
        key, state = recipe[:-STATE], recipe[-STATE:]
        widens = state[DEPTH_WRITE] & BOUNDING_BOX
        state = state[:DEPTH_WRITE] + bytes([state[DEPTH_WRITE] & ~BOUNDING_BOX]) + state[DEPTH_WRITE + 1:]
        keys[key, widens] = None
        if state != bytes(STATE):
            states.setdefault(pipeline_state(state), state)
    ordered = [states[s] for s in sorted(states)] or [bytes(STATE)]
    out = [key + state[:DEPTH_WRITE] + bytes([state[DEPTH_WRITE] | widens]) + state[DEPTH_WRITE + 1:]
           for key, widens in keys for state in ordered]
    return out, len(keys), len(ordered)


def main(arguments):
    if len(arguments) < 2:
        print(__doc__)
        return 2
    header, found = None, []
    for path in arguments[1:]:
        for own, recipes in read(path):
            # Magic, version, record size and title: another game's or layout's list is refused.
            if header is None:
                header = own
            elif own[:20] != header[:20]:
                raise SystemExit("%s: another title or layout" % path)
            found += recipes
    if header is None:
        raise SystemExit("no recipes")
    out, keys, states = expand(found)
    with open(arguments[0], "wb") as file:
        file.write(header + b"".join(out))
    print("%d records in, %d keys x %d pipeline states = %d" % (len(found), keys, states, len(out)))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
