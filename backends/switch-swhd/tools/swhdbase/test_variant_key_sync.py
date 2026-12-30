#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# (swhd-base yexpshaderall) MPL-2.0. tools/switch/dksh_cache/variant_key.h holds VERBATIM copies of the runtime's
# variant-key functions (runtime/src/gfx/deko/shaders_dk.cpp): records made on a computer are found by the console only
# under the console's key. This test fails when a copied body, translate()'s keyFor expression or the record version
# drifts. Usage: python3 tools/swhdbase/test_variant_key_sync.py [-v]
#   VARIANT_KEY_RUNTIME / VARIANT_KEY_HEADER / VARIANT_KEY_TOOL: other files (mutation checks).
import os
import re
import unittest

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..")
RUNTIME = os.environ.get("VARIANT_KEY_RUNTIME", os.path.join(ROOT, "runtime/src/gfx/deko/shaders_dk.cpp"))
HEADER = os.environ.get("VARIANT_KEY_HEADER", os.path.join(ROOT, "tools/switch/dksh_cache/variant_key.h"))
TOOL = os.environ.get("VARIANT_KEY_TOOL", os.path.join(ROOT, "tools/switch/dksh_cache/translate.cpp"))
FUNCS = ("hash_words4", "gather_state", "texture_unit_state", "texture_state_hash", "variant_core", "declared_block_bytes",
         "hash_bytes")


def read(p):
    with open(p) as f:
        return f.read()


def body(src, name):
    """the function's text from its signature line to the closing brace at column 0, 'inline ' dropped, whitespace
    collapsed; None when absent"""
    m = re.search(r"^(?:inline )?[\w:<>]+ %s\(" % name, src, re.M)
    if not m:
        return None
    end = src.find("\n}", m.start())
    text = src[m.start():end + 2]
    text = re.sub(r"^inline ", "", text)
    return " ".join(text.split())


def key_expr(src, start, stop):
    i = src.find(start)
    if i < 0:
        return None
    j = src.find(stop, i)
    return " ".join(src[i + len(start):j].split())


class Sync(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.rt, cls.hd, cls.tool = read(RUNTIME), read(HEADER), read(TOOL)

    def test_functions_verbatim(self):
        for name in FUNCS:
            with self.subTest(name=name):
                a, b = body(self.rt, name), body(self.hd, name)
                self.assertIsNotNone(a, "runtime lost " + name)
                self.assertEqual(a, b, name + " differs between shaders_dk.cpp and variant_key.h")

    def test_key_formula(self):
        rt = key_expr(self.rt, "auto keyFor = [&](uint32_t units, uint32_t exports) {\n        return", ";\n    };")
        hd = key_expr(self.hd, "uint32_t units, uint32_t exports, uint32_t unfetched, uint64_t strictTerm) {\n    return", ";\n}")
        self.assertIsNotNone(rt)
        self.assertIsNotNone(hd)
        rt = rt.replace("strict_mul_key_term(strict_mul_for(strict_mul_mode(), vertex))", "strictTerm")
        self.assertEqual(rt, hd)

    def test_record_version(self):
        v = lambda s: re.search(r"constexpr uint32_t kTransVersion = (\d+);", s).group(1)
        self.assertEqual(v(self.rt), v(self.tool))

    def test_record_fields_in_order(self):
        """cache_dk_translation's puts and trans_payload's, as a sequence of types"""
        # (best1230) the runtime writes the record head through yexp_gs::put_head (stage u8, key u64, base u64, units
        # u32, exports u32, glslHash u64: test_gs.cpp checks its bytes) = the tool's first six puts; put_tail adds
        # bytes only to an ES record (stage 3), which the offline tool never makes (VS / PS records only)
        head = ["uint8_t", "", "", "", "uint32_t", ""]

        def puts(src, fn):
            i = src.find(fn)
            j = src.find("\n}", i)
            out = []
            for m in re.finditer(r"w\.put(?:<(\w+)>)?\(|yexp_gs::put_head\(", src[i:j]):
                out += head if m.group(0).startswith("yexp_gs") else [m.group(1) or ""]
            return out
        self.assertEqual(puts(self.rt, "void cache_dk_translation("), puts(self.tool, "std::vector<uint8_t> trans_payload("))


if __name__ == "__main__":
    unittest.main()
