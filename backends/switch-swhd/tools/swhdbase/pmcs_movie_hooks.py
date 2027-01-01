"""Optional AS_Build observation points in the unmodified EU unit."""
import hashlib
from pathlib import Path
import sys

UNIT = "511122c28af08fbc014b342fdc146232f6237978915f49aa68660b440c776569"

# The fused generator changes other functions in this unit only.
FUSED_UNIT = "18fccdab0c0718e2a1774ee2a0727e77e138ac67e8f71d15aab5ac09af78a23c"

def patch(src):
    if hashlib.sha256(src).hexdigest() not in (UNIT, FUSED_UNIT):
        raise ValueError("Unknown code_009.c. Check the EU asset manager layout.")
    text = src.decode()
    def before(marker, call):
        nonlocal text
        if text.count(marker)!=1:
            raise ValueError("Missing or ambiguous asset marker")
        text = text.replace(marker, "    "+call+"\n"+marker)
    text=text.replace('#include "funcs.h"', '#include "funcs.h"\nextern void pmcs_asset_step(Cpu*, unsigned, uint32_t);', 1)
    before("    r0 = ld8(r31 + 0x00000132u); /* 02119EFC:", "pmcs_asset_step(c, 0, r31);")
    before("    r3 = 0u + 0x00000000u; /* 0211A020:", "pmcs_asset_step(c, 1, r31);")
    before("    st32(r7 + 0x00003368u, r6); /* 0211A628:", "pmcs_asset_step(c, 2, r31);")
    before("    r10 = ld8(r30 + 0x00000132u); /* 0211BA18:", "pmcs_asset_step(c, r29 ? 4 : 3, r30);")
    before("    PPC_ENTER_FN(0x0211AA64u, f_0211AA64);", "pmcs_asset_step(c, 5, c->r[3]);")
    before("    PPC_ENTER_FN(0x0211AAA0u, f_0211AAA0);", "pmcs_asset_step(c, 5, c->r[3]);")
    before("    PPC_SET_LR(c, 0x02119FCCu);", "pmcs_asset_step(c, 6, r31);")
    before("    PPC_SET_LR(c, 0x0211BB0Cu);", "pmcs_asset_step(c, 7, r30);")
    before("    PPC_SET_LR(c, 0x0211BA74u);", "pmcs_asset_step(c, 8, r30);")
    return text.encode()

if __name__ == '__main__':
    p=Path(sys.argv[1])
    p.write_bytes(patch(p.read_bytes()))
