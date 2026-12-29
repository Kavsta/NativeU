"""Reconstitute the two-cascade filter, preserve sample offsets and exact per-tap tests.
Refuse other control flow, incompatible sources or changing the output schema.
"""
import hashlib
import re

from port_lighting import SOURCE_SHA256, cube, equivalence, restore

MATERIAL=list(SOURCE_SHA256)+['4DDB8B8CA21A3105']
CHAR='ADEEC26D0EBECDA7'
PLANE='4121531E0512FDB3'
VOL='899AF88062AFF496'
SHAPE='00f45b55ebf164b184bf176101d57bc9c0f3a4a3cb4267bb4782adb9088721b4'
CAMERA_SHA256 = {
    **SOURCE_SHA256,
    "4DDB8B8CA21A3105": "314225a0309a785e65f642ea0334c86b87fd6912e7fb156a05a71ada6c4a4900",
    "ADEEC26D0EBECDA7": "678620302c2fff7c6ee9f34f98f3d1cb2928ad94ed312c8b897a31ca1d9bf982",
    "4121531E0512FDB3": "39717f8dd4e0fc6329a0e690df24e3235dc8d4019f3813f7c879c8f30a79d60e",
    "899AF88062AFF496": "44ba13b90a85b2aed6bb94de8eed218606ed316612ac33511242268cc6a38916",
}


def shadow_parts(t):
    start=t.index('if (predResult)')
    end=t.index('\n}',t.index('clampFI32(',t.index('textureGather(')))+4
    chunk=t[start:end];tail=t[end:]
    out='R12i.x' if 'R12i.x = clampFI32(' in chunk else 'R10i.x'
    assert hashlib.sha256(chunk.replace(out,'R10i.x').encode()).hexdigest()==SHAPE
    assert (out+' = floatBitsToInt(1.0);') in t[:start]
    # Require all other temporary lanes to be dead on exit.
    names=set(re.findall(r'^([A-Za-z]\w*(?:\.\w+)?) =',chunk,re.M))
    for name in names:
        if name==out:continue
        if name.startswith('R') and '.' in name:
            r,fields=name.split('.')
            for f in fields:
                for l in tail.splitlines():
                    match=re.search(r'\b'+r+r'\b(?:\.(\w+))?',l)
                    if match and (not match[1] or f in match[1]):
                        assert l.startswith(match[0]+' = ') and not re.search(r'\b'+r+r'\.'+r'\w*'+f,l.split(' = ')[1]),(name,l)
                        break
        else:
            first=next((l for l in tail.splitlines() if re.search(r'\b'+name+r'\b',l)),None)
            assert not first or first.startswith(name+' = '),(name,first)
    return t[:start],chunk,tail,out


def compact(t):
    prefix,_,tail,out=shadow_parts(t)
    body="""if (predResult) {
    vec4 a = intBitsToFloat(R5i);
    vec4 b = intBitsToFloat(R6i);
    // Preserve quad derivatives of both planes before selecting a cascade.
    vec3 ax = dFdx(a.xyz), ay = dFdy(a.xyz);
    vec3 bx = dFdx(b.xyz), by = dFdy(b.xyz);
    float z = intBitsToFloat(R4i.z);
    bool farMap = -intBitsToFloat(uf_remappedPS[9].w) > z;
    float visibility = 1.0;
    if (!farMap || !(-intBitsToFloat(uf_remappedPS[10].x) > z)) {
        vec4 p = farMap ? b : a;
        vec3 dx = farMap ? bx : ax;
        vec3 dy = farMap ? by : ay;
        float inv = 1.0 / (-(dx.y) * dy.x + dx.x * dy.y);
        float sx = (-dx.y * dy.z + dx.z * dy.y) * inv;
        float sy = (-dx.z * dy.x + dx.x * dy.z) * inv;
        float slope = min(max(sx,-sx)*0.001953125 + max(sy,-sy)*0.001953125, intBitsToFloat(0x3c23d70a));
        float iw = 1.0 / p.w;
        float depth = -slope * (farMap ? intBitsToFloat(0x3f19999a) : intBitsToFloat(0x3e4ccccd)) + ((p.z * iw) * 0.5 + 0.5);
        if (!(depth >= 1.0)) {
            vec2 dim = vec2(farMap ? textureSize(textureUnitPS11,0) : textureSize(textureUnitPS10,0));
            vec2 uv = (vec2(p.x,-p.y)*iw + 1.0)*0.5;
            vec4 off = intBitsToFloat(0x3a19999a)*vec4(-1.0,-1.0,1.0,1.0);
            vec4 tex = (uv.xyxy + off)*dim.xyxy + 0.5;
            vec4 coord = floor(tex)*(1.0/dim.xyxy) + vec4(0.0001);
            vec4 w = fract(tex);
            vec4 g0,g1,g2,g3;
            if (farMap) {
                g0 = textureGather(textureUnitPS11, coord.xy);
                g1 = textureGather(textureUnitPS11, coord.zy);
                g2 = textureGather(textureUnitPS11, coord.xw);
                g3 = textureGather(textureUnitPS11, coord.zw);
            } else {
                g0 = textureGather(textureUnitPS10, coord.xy);
                g1 = textureGather(textureUnitPS10, coord.zy);
                g2 = textureGather(textureUnitPS10, coord.xw);
                g3 = textureGather(textureUnitPS10, coord.zw);
            }
            vec4 l0 = vec4(greaterThanEqual(g0,vec4(depth)));
            vec4 l1 = vec4(greaterThanEqual(g1,vec4(depth)));
            vec4 l2 = vec4(greaterThanEqual(g2,vec4(depth)));
            vec4 l3 = vec4(greaterThanEqual(g3,vec4(depth)));
            vec4 lo = vec4(l0.w,l1.w,l2.w,l3.w);
            vec4 hi = vec4(l0.z,l1.z,l2.z,l3.z);
            lo += (vec4(l0.x,l1.x,l2.x,l3.x)-lo)*w.yyww;
            hi += (vec4(l0.y,l1.y,l2.y,l3.y)-hi)*w.yyww;
            vec4 bilinear = lo + (hi-lo)*w.xzxz;
            visibility = (((bilinear.x + bilinear.y) + bilinear.z) + bilinear.w)*0.25;
        }
    }
    OUT = clampFI32(floatBitsToInt((visibility-1.0)*intBitsToFloat(R9i.w)+1.0));
}"""
    return prefix+body.replace('OUT',out)+tail
def structured(s):
    # The decompiler also emits a direct ELSE with no POP. Normalise it
    # to the equivalent stack update already recognised by restore().
    x=s.replace('\r','').splitlines()
    out=[];depth=1
    for l in x:
        m=re.fullmatch(r'activeMaskStack\[(\d+)\] = activeMaskStack\[\1\] == false;',l)
        if m and out[-1]=='}':
            i=int(m[1]);assert i==depth-1
            out.append(f'activeMaskStackC[{i+1}] = activeMaskStack[{i}] == true && activeMaskStackC[{i}] == true;')
        out.append(l)
        if l.startswith('if( activeMaskStackC['):depth=int(l.split('[')[1].split(']')[0])
    return restore('\n'.join(out)+'\n')
def extra(h,s):
    t=structured(s)
    if h==VOL:
        # Uniform branch, no implicit derivatives moved into varying flow.
        line=next(l for l in t.splitlines() if '= floatBitsToInt(texture(textureUnitPS1,' in l)
        assert t.count('if (predResult)')==1 and t.count('texture(')==2 and 'predResult = (1.0 > intBitsToFloat(uf_remappedPS[0].z))' in t
        return t.replace(line,'').replace('if (predResult) {','if (predResult) {\n'+line)
    if h==CHAR:
        assert t.count('redcCUBEReverse(intBitsToFloat(R1i.xy),int(intBitsToFloat(R1i.z)))')==1
        t=t.replace('redcCUBEReverse(intBitsToFloat(R1i.xy),int(intBitsToFloat(R1i.z)))','dir')
    t=cube(t)
    assert 'textureLod(textureUnitPS15, vec4(dir,' in t
    if h==CHAR:
        # Alpha originates in the first texture pair. Cull uncovered pixels
        # before material shading, without a clip threshold substitution.
        marker='R9i.w = floatBitsToInt(texture(textureUnitPS7,'
        assert t.count(marker)==1
        suffix=t[t.index(marker):]
        assert not re.search(r'^R11i(?:\.\w*w\w*)? =',suffix,re.M)
        assert 'R9i.w = floatBitsToInt(intBitsToFloat(R11i.w) * intBitsToFloat(uf_remappedPS[34].x));' in suffix
        assert 'R0i.w = R9i.w;' in suffix
        assert t.count('discard;')==1 and '.a >= uf_alphaTestRef) == false) discard;' in t
        t=t.replace(marker,'if (!(intBitsToFloat(R11i.w)*intBitsToFloat(uf_remappedPS[34].x) >= uf_alphaTestRef)) discard;\n'+marker)
    return t
def convert(h,s):
    if h in MATERIAL:
        equivalence(s)
        return compact(cube(restore(s)))
    return extra(h,s)


def instructions(s):
    # Symbolic execution. Each predicate gets one independent truth table bit.
    n=s.count('predResult = (')
    assert 0<n<=15
    allbits=(1<<(1<<n))-1
    bits=[(allbits//((1<<(2<<i))-1))*((1<<(1<<i))-1) for i in range(n)]
    masks={0:allbits};c={0:allbits,1:allbits}
    enabled=[allbits]; ops=[];pred=0
    lines=s.splitlines()
    i=next(i for i,l in enumerate(lines) if l.startswith('R0i = floatBitsToInt(passParameterSem'))
    j=0
    for raw in lines[i:]:
        l=raw.strip()
        if not l or l.startswith('//'):continue
        match=re.fullmatch(r'if\( activeMaskStackC\[(\d+)\] == true \) \{',l)
        if match:
            enabled.append(c[int(match[1])]);continue
        if l=='if (predResult) {':enabled.append(pred);continue
        if l=='{':enabled.append(allbits);continue
        if l=='}':last=enabled.pop();continue
        if l=='else {':enabled.append(allbits^last);continue
        if l=='} else {':enabled[-1]^=allbits;continue
        live=allbits
        for g in enabled:live&=g
        if l.startswith('predResult = '):
            pred=bits[j];j+=1
        if l.startswith('activeMaskStack'):
            dst,expr=l[:-1].split(' = ')
            def read(t):
                if t=='predResult':return pred
                if t in ('true','false'):return allbits if t=='true' else 0
                idx=int(re.search(r'\[(\d+)\]',t)[1])
                return (c if t.startswith('activeMaskStackC') else masks)[idx]
            def term(v):
                a,eq,b=v.partition(' == ')
                return (allbits^read(a)^read(b)) if eq else read(a)
            res=allbits
            for t in expr.split(' && '):res&=term(t)
            target=c if dst.startswith('activeMaskStackC') else masks
            slot=int(re.search(r'\[(\d+)\]',dst)[1])
            target[slot]=(target.get(slot,0)&~live)|(res&live)
            continue
        ops.append((l,live))
    assert j==n and not enabled
    return ops


def camera_sources(sources):
    if not __debug__ or sources.keys() != CAMERA_SHA256.keys():
        raise ValueError("Expected all seven verified inputs with assertions enabled")
    for key, text in sources.items():
        if hashlib.sha256(text.encode()).hexdigest() != CAMERA_SHA256[key]:
            raise ValueError("Unexpected shader source " + key)
        if instructions(text) != instructions(structured(text)):
            raise ValueError("Control flow mismatch " + key)
    return {key: convert(key, text) for key, text in sources.items()}
