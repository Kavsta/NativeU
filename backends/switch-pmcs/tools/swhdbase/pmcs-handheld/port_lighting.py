"""Reproduce the handheld lighting or camera experiment with matching local inputs only.

Default to three pixel programs. The experimental camera profile uses seven. Require byte-identical baseline records,
unchanged reflection and no extra scratch. Never write to the original cache.
"""
import argparse
import hashlib
import itertools
import os
from pathlib import Path
import re
import struct
import subprocess
import tempfile
import zlib

from mac_to_dksh import keys, need


SOURCE_SHA256 = {
    "06CD7627B54FC106": "f0ced068cca8aac47eb6fa1096d8a4bd7c440b907435b93d097de9efe5630f1c",
    "012C259B396E0CBE": "c745a12a4b6d7cbd2e7afc58d7cd64c140277b8b1865d697caca85b1cacb26c0",
    "ED212ACF164DDDC6": "3fe0f6ae6dcada9060f5cd922d3232644aa0a1b405adb58cdc42ccf2941250ac",
}


def restore(s):
 lines=s.splitlines(keepends=True)
 i=next(k for k,l in enumerate(lines) if l.startswith('if( activeMaskStackC[1]'))
 out=lines[:i]; depth=1
 def pop(n):
    nonlocal depth
    assert n<=depth
    out.extend(['}\n']*(depth-n))
    depth=n
 while i<len(lines):
    l=lines[i].strip()
    m=re.fullmatch(r'if\( activeMaskStackC\[(\d+)\] == true \) \{',l)
    if m:
        n=int(m[1])
        assert n==depth
        j=i+1; d=1
        while d:
            d+=lines[j].count('{')-lines[j].count('}')
            j+=1
        assert lines[j-1].strip()=='}'
        body=lines[i+1:j-1]
        define=lines[j].strip()=='else {'
        if define:
            assert [l.strip() for l in lines[j:j+4]]==['else {',f'activeMaskStack[{n}] = false;',f'activeMaskStackC[{n+1}] = false;','}']
            assert body[-2].strip()==f'activeMaskStack[{n}] = predResult;' and body[-1].strip()==f'activeMaskStackC[{n+1}] = predResult == true && activeMaskStackC[{n}] == true;'
            assert body[0].strip()==f'activeMaskStack[{n}] = activeMaskStack[{n-1}];' and body[1].strip()==f'activeMaskStackC[{n+1}] = activeMaskStackC[{n}];'
            assert body[-3].strip().startswith('predResult = ')
            body=body[2:-2];j+=4
        assert all('activeMaskStack' not in l for l in body)
        out+=['{\n']+body+['}\n']
        if define:
            out+=['if (predResult) {\n'];depth+=1
        i=j;continue
    m=re.match(r'activeMaskStackC\[(\d+)\] = ',l)
    if m:
        n=int(m[1])
        assert l==f'activeMaskStackC[{n}] = activeMaskStack[{n-1}] == true && activeMaskStackC[{n-1}] == true;'
        pop(n);i+=1
        if lines[i].strip()==f'activeMaskStack[{n-1}] = activeMaskStack[{n-1}] == false;':
            assert n>1 and lines[i+1].strip()==l
            out+=['} else {\n'];i+=2
        continue
    assert 'activeMaskStack' not in l and depth==1
    out.append(lines[i]);i+=1
 assert depth==1
 return ''.join(out)


def cube(s):
    x=s.splitlines()
    start=next(i for i,l in enumerate(x) if l.startswith("void redcCUBE("))
    end=next(i for i,l in enumerate(x) if l.startswith("vec3 redcCUBEReverse("))
    assert start < end
    a=next(i for i,l in enumerate(x) if l.startswith('redcCUBE('))
    assert x[a].endswith('cubeMapSTM,cubeMapFaceId);')
    assert x[a].startswith('redcCUBE(vec4(intBitsToFloat(R123i.z),')
    assert 'vec4(intBitsToFloat(R123i.y),intBitsToFloat(R123i.x),' in x[a]
    x.insert(x.index('vec3 cubeMapSTM;'),'vec3 dir;')
    x.insert(a+1,'dir=intBitsToFloat(R123i.xyz);')
    t='\n'.join(x)
    return t.replace('redcCUBEReverse(intBitsToFloat(R0i.xy),int(intBitsToFloat(R0i.z)))','dir')


def lower_diff(s):
    lines=s.splitlines();keep=0;replaced=0;blocks=0;prev={}
    for i,l in enumerate(lines):
        if 'textureGather(' in l:
            if not keep:blocks+=1
            keep=1;continue
        if not keep:continue
        if l.startswith(('R10i.x = floatBitsToInt(intBitsToFloat(','R12i.x = floatBitsToInt(intBitsToFloat(')) and ' * 0.25);' in l:
            keep=0;prev={};continue
        define=re.fullmatch(r'(\w+(?:\.\w)?) = floatBitsToInt\(-\(intBitsToFloat\((\w+\.\w)\)\) \+ intBitsToFloat\((\w+\.\w)\)\);',l)
        use=re.fullmatch(r'(\w+(?:\.\w)?) = \(\(intBitsToFloat\((\w+(?:\.\w)?)\) >= 0\.0\)\?\(floatBitsToInt\(1\.0\)\):\(0\)\);',l)
        if use and use[2] in prev:
            idx,depth,value=prev[use[2]]
            if depth not in ('R10i.w','R6i.y'):continue
            assert ' = ' in lines[idx]
            assert not any(v.startswith(use[2]+' =')for v in lines[idx+1:i])
            # Preserve the original subtraction for possible unrelated uses. The GLSL compiler
            # eliminates it if this was the only use. Keep the two inputs before register reuse.
            lines[idx]='int pcft%d = (intBitsToFloat(%s) >= intBitsToFloat(%s)) ? floatBitsToInt(1.0) : 0;\n'%(idx,value,depth)+lines[idx]
            lines[i]=use[1]+' = pcft%d;'%idx
            replaced+=1
        if ' = ' in l:prev.pop(l.split(' = ')[0],None)
        if define:prev[define[1]]=(i,define[2],define[3])
    assert not keep and blocks==2
    return '\n'.join(lines),replaced


def equivalence(s):
    # Each mask-guarded block was unmodified except for the push/pop bookkeeping.
    # Simulate the stack and the reconstructed branch scopes under all conditions.
    scopes=re.findall(r'^if\( activeMaskStackC\[(\d+)\] == true \) \{',s,re.M)
    assert list(map(int,scopes[:18]))==[1,1,1,1,2,2,3,4,5,5,5,5,3,4,4,4,4,2] and set(scopes[18:])=={'1'}
    assert s.count('predResult = (')==5
    for a,b,c,d,e in itertools.product([False,True],repeat=5):
        original=[];m=[True,True,False,False,False,False]
        v=iter([a,b,c,d,e])
        for i,idx in enumerate(map(int,scopes)):
            original.append(m[idx])
            if i in (3,5,6,7,12):
                pred=next(v)
                m[idx+1]=pred and m[idx]
            if i==11:m[3]=m[2] and not m[3]
        nested=[True]*4+[a]*2+[a and b,a and b and c]+[a and b and c and d]*4+[a and not b]+[a and not b and e]*4+[a]+[True]*(len(scopes)-18)
        assert nested==original


def parse(path):
 data=path.read_bytes()
 assert data[:4]==b'WDK1'
 result={}
 a=16
 while a+145<=len(data):
    h=struct.unpack_from('<Q',data,a+1)[0]
    size=struct.unpack_from('<I',data,a+141)[0];a+=145
    f=data[a:a+size];a+=size
    if not f:continue
    magic,head,ctrl,code,program,count=struct.unpack_from('<6I',f)
    assert magic==0x48534b44 and count==1
    typ,entry,regs,constpos,constsz,scratch=struct.unpack_from('<6I',f,program)
    result['%016X'%h]=(code,regs,scratch,hashlib.sha256(f).hexdigest()[:12])
 return result


def inputs(path, expected=SOURCE_SHA256):
    data = path.read_bytes()
    need(data[:4] == b'WGS1', 'expected translated WGS1')
    offset, found = 4, {}
    while offset < len(data):
        tag, stage, key, length, size = struct.unpack_from('<BBQII', data, offset)
        offset += 18
        h = '%016X' % key
        need(offset + length <= len(data), 'truncated WGS1')
        if h in expected:
            need(h not in found, 'duplicate shader source')
            raw = zlib.decompress(data[offset:offset+length])
            need((tag, stage) == (1, 0) and size == len(raw), 'unexpected pixel program')
            need(hashlib.sha256(raw).hexdigest() == expected[h], 'source mismatch')
            found[h] = raw.decode()
        offset += length
    need(found.keys() == expected.keys(), 'missing lighting inputs')
    return {h: found[h] for h in expected}


def lower(src):
    need(__debug__, 'run Python with assertions enabled')
    equivalence(src)
    assert 'uniform samplerCubeArray textureUnitPS15;' in src
    text = cube(restore(src))
    assert text.count('textureLod(textureUnitPS15, vec4(dir,cubeMapArrayIndex15),') == 1
    text, count = lower_diff(text)
    assert count == 32
    return text


def bundle(sources):
    data = bytearray(b'WGS1')
    for h, text in sources.items():
        raw = text.encode()
        z = zlib.compress(raw, 6)
        data += struct.pack('<BBQII', 1, 0, int(h, 16), len(z), len(raw)) + z
    return data


def combine(pack, baseline, candidate, expected=SOURCE_SHA256):
    data = pack.read_bytes()
    need(data[-128:-124] == b'YXPS', 'require a stamped reference pack')
    uid = struct.unpack_from('<Q', data, 8)[0]
    original, ref, opt = (keys(p, uid) for p in (pack, baseline, candidate))
    need(ref.keys() == opt.keys() == {int(h, 16) for h in expected}, 'unexpected keys')
    need(len(original) == 1836 and b''.join(original.values()) == data[16:-128],
         'expected the unique 1836-record reference layout')
    before, after = parse(baseline), parse(candidate)
    for key in ref:
        h = '%016X' % key
        need(ref[key] == original[key] and ref[key][:141] == opt[key][:141],
             'baseline or shader bindings changed')
        smaller = after[h][0] < before[h][0]
        # The camera volume program keeps the same code size with fewer registers.
        need((smaller or (h == '899AF88062AFF496' and after[h][0] == before[h][0]))
             and after[h][1] < before[h][1] and after[h][2] == 0,
             'expected no code growth, lower register use and no scratch')
    return data[:16] + b''.join(opt.get(k, v) for k, v in original.items()) + data[-128:]


def build_variant(compiler, wgs, pack, profile):
    need(__debug__, 'run Python with assertions enabled')
    need(profile in ('camera', 'lighting'), 'unknown profile')
    if profile == 'camera':
        from port_camera import CAMERA_SHA256, camera_sources
        expected = CAMERA_SHA256
        sources = inputs(wgs, expected)
        modified = camera_sources(sources)
    else:
        expected = SOURCE_SHA256
        sources = inputs(wgs)
        modified = {h: lower(src) for h, src in sources.items()}
    with tempfile.TemporaryDirectory() as tmp:
        paths = []
        for label, items in [('base', sources), ('lowered', modified)]:
            src = Path(tmp) / (label + '.wgs')
            dst = src.with_suffix('.wdk')
            src.write_bytes(bundle(items))
            subprocess.run([compiler.resolve(), 'build', src, dst], check=True,
                           env=dict(os.environ, YEXP_STRICT_MUL='off'), timeout=240)
            paths.append(dst)
        trial = combine(pack, *paths, expected=expected)
        if profile == 'camera':
            need(hashlib.sha256(trial).hexdigest() ==
                 '83886b73e5d3453807220af6ba427138501dbb6906f54f1bc650f502458467f9',
                 'camera profile differs from the tested EU pack')
    return trial


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    for name in ('compiler', 'wgs', 'pack', 'out'):
        ap.add_argument('--' + name, required=True, type=Path)
    ap.add_argument('--profile', choices=('lighting', 'camera'), default='lighting')
    args = ap.parse_args()
    need(__debug__, 'run Python with assertions enabled')
    os.umask(0o077)
    need(not args.out.exists() and not args.out.is_symlink(), 'choose a new output file')
    trial = build_variant(args.compiler, args.wgs, args.pack, args.profile)
    with args.out.open('xb') as f:
        f.write(trial)
    print(hashlib.sha256(trial).hexdigest())


if __name__ == '__main__':
    main()
