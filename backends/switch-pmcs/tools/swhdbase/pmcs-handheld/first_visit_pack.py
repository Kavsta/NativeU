"""Local EU first-visit coverage. Only the 1,337 base recipes are consulted."""
from pathlib import Path
import sys,json

import mac_to_dksh as m
def extra(path):
    from first_visit import resolve
    v,p,ok=resolve(path)
    m.need(len(ok)==1337 and len(v)==337 and len(p)==245,'incomplete base recipe coverage')
    for vs,stages in ((True,v),(False,p)):
        for group in stages.values():
            # Keep both register alternatives for same-code pixel programs.
            for w,code,*attrs in sorted(group):
                regs=m.gx2_regs(w if vs else (0,)*52,(0,)*41 if vs else w)
                yield vs,code,regs,attrs[0] if vs else b''
def main():
    import argparse, os, tempfile, subprocess, xml.etree.ElementTree as ET

    here = Path(__file__).resolve().parent
    ap = argparse.ArgumentParser(description="Offline Color Splash EU first-visit shader pack. Use only local and trusted data.")
    ap.add_argument("--game", type=Path, required=True, help="Extracted root with code, content and meta")
    ap.add_argument("--out", type=Path, required=True, help="New directory, never an active cache")
    ap.add_argument("--nativeu", type=Path, required=True)
    ap.add_argument("--tools", type=Path, default=here.parents[1], help="SWHD tools containing switch and swhdbase")
    ap.add_argument("--compiler", type=Path, required=True)
    ap.add_argument("--nro", type=Path, required=True)
    ap.add_argument("--src", type=Path, default=Path.home() / "Library/Caches/nWiiURecomp/color-splash-master/shaders/src")
    ap.add_argument("--profile", type=Path, action="append", help="Matching WSM1 file, repeatable")
    ap.add_argument("--reference", type=Path, help="Optional same-build WDK1 for binary comparison")
    ap.add_argument("--variant", choices=("lighting", "camera"),
                    help="Also compile a separate, verified private pack from the temporary WGS1")
    a = ap.parse_args()
    variant = None
    if a.variant:
        from port_lighting import build_variant
        m.need(__debug__, "run Python with assertions enabled")
        def variant(compiler, wgs, pack):
            return a.variant + ".bin", build_variant(compiler, wgs, pack, a.variant)
    os.umask(0o077)
    root, dest = a.game.resolve(), a.out.resolve()
    m.need(sys.byteorder == "little", "requires little-endian host")
    m.need(dest.parent.is_dir() and not dest.exists(), "choose a new directory under an existing parent")
    m.need(a.src.is_dir() and not a.src.is_symlink(), "missing Mac source cache")
    m.need(all(not dest.is_relative_to(p.resolve()) for p in [a.src, root, a.nativeu]), "choose an isolated output")
    meta = ET.parse(root / "meta/meta.xml")
    m.need(meta.findtext("product_code") == "WUP-P-CNFP" and
           meta.findtext("title_id","").upper() == "000500001F600B00", "expected the EU game")
    profiles = a.profile or []
    os.environ["NATIVEU_ROOT"] = str(a.nativeu.resolve())
    sys.path[:0] = [str(a.tools.resolve() / "switch"), str(a.tools.resolve() / "swhdbase")]
    import shader_manifest as sm
    runtime = a.nativeu.resolve() / "nWiiURuntime"
    inputs = [runtime / "src" / (s + ".cpp") for s in ("pm4_shader","nw4f_bfsha","gfd","lz")]
    with tempfile.TemporaryDirectory(dir=dest.parent) as scratch:
        extractor = Path(scratch) / "archive-reader"
        index = Path(scratch) / "eu.extract"
        subprocess.run(["clang++", "-std=c++20", "-O1", "-I", runtime / "include",
                        here / "first_visit_extract.cpp", *inputs, "-lz", "-o", extractor],check=True)
        with index.open("xb") as f:
            subprocess.run([extractor, root], stdout=f, check=True)
        result = m.convert(a.src, sm, a.compiler.resolve(), dest, manifest=profiles, profiles=profiles,
                           reference=a.reference, nro=a.nro, extra=extra(index), variant=variant)
        print(json.dumps(result, indent=2))
if __name__ == "__main__":
    main()
