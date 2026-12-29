#!/usr/bin/env python3
"""Build a private Switch WDK1 cache from local NativeU Wii U source records.
Use only trusted, unpacked, same-game WSSC inputs. Requires the target backend's
tools/switch/shader_manifest.py and dksh_cache compiled with matching flags.
Never reads a Metal binary. No network access or in-place cache updates.
"""
from pathlib import Path
import argparse, hashlib, json, os, re, struct, subprocess, sys, tempfile, zlib


def need(ok,msg):
    if not ok: raise ValueError(msg)

def read_src(b,fnv):
    need(60<=len(b)<=8<<20,'bad WSSC size')
    magic,v,lo,hi,n,ck=struct.unpack_from('<4sIQQQQ',b)
    need((magic,v)==(b'WSSC',1) and n==len(b)-40 and fnv(b[40:])==ck,'invalid WSSC header or checksum')
    values=[];p=40
    for stride in (4,4,1,1,1):
        need(p+4<=len(b),'truncated length')
        count,=struct.unpack_from('<I',b,p);p+=4
        end=p+count*stride
        need(end<=len(b) and count<=1048576,'truncated or oversized field')
        values.append(b[p:end] if stride==1 else struct.unpack_from('<%dI'%count,b,p))
        p=end
    need(p==len(b),'unexpected trailing WSSC bytes')
    return (lo,hi),values

def gx2_regs(v,p):
    # Match runtime/src/gx2/gx2_shader_regs.cpp. Texture view state is not
    # recorded in WSSC. Approximate states can only hit by actual GLSL hash.
    need(len(v)==52 and len(p)==41 and v[3]<=10 and v[16]<=32 and p[4]<=32,'unsupported GX2 register layout')
    regs={0xa21a:v[0],0xa2a1:v[1],0xa1b1:v[2],0xa207:v[14],0xa214:p[0],0xa1b3:p[2],0xa1b4:p[3],
          0xa08f:p[37],0xa1e8:p[38],0xa203:p[39],0xa1b6:p[40]}
    if v[16]:regs[0xa238]=(0xffffffff<<v[16])&0xffffffff
    for base,vals in [(0xa185,v[4:4+v[3]]),(0xa0e0,v[17:17+v[16]]),(0xa191,p[5:5+p[4]])]:
        regs.update((base+i,x) for i,x in enumerate(vals))
    return regs

def read_states(file,sm):
    need(file.stat().st_size<=128<<20,'manifest too large')
    data=file.read_bytes();p=8
    need(data[:8]==struct.pack('<4sI',b'WSM1',1),'expected WSM1 version 1')
    while p<len(data):
        need(p+9<=len(data),'truncated WSM1')
        tag,n,size=struct.unpack_from('<BII',data,p);p+=9
        need(tag==1 and 30<=size<=2<<20 and 0<n<=2<<20 and p+n<=len(data),'invalid WSM1 size')
        z=zlib.decompressobj();rec=z.decompress(data[p:p+n],size+1);p+=n
        need(z.eof and not z.unused_data and len(rec)==size,'invalid compressed WSM1')
        vert,h,sz,pfx,compact,flen=struct.unpack_from('<BQIQBI',rec)
        need(vert<=1 and compact<=2 and 30+flen<=size and 0<sz<=1048576,'invalid WSM1 fields')
        count,=struct.unpack_from('<I',rec,26+flen)
        end=30+flen+6*count
        need(size-end in (0,8),'invalid register count or variant trailer')
        regs=dict(struct.iter_unpack('<HI',rec[30+flen:end]))
        need(count==len(regs),'bad WSM1 register payload')
        yield bool(vert),h,sz,pfx,rec[26:26+flen],regs,compact

def keys(path,uid):
    d=path.read_bytes()
    need(d[:16]==struct.pack('<4sIQ',b'WDK1',1,uid),'wrong compiler or WDK1 format')
    hdr=145 # shader_files.h, kMaxVkBinding = 64
    p=16;records={}
    while p<len(d):
        if len(d)-p==128 and d[p:p+4]==b'YXPS':break
        need(p+hdr<=len(d),'short WDK1')
        h,=struct.unpack_from('<Q',d,p+1)
        n,=struct.unpack_from('<I',d,p+hdr-4)
        need(n>0 and p+hdr+n<=len(d) and d[p+hdr:p+hdr+4]==b'DKSH','failed/truncated DKSH')
        blob=d[p:p+hdr+n]
        need(records.setdefault(h,blob)==blob,'conflicting DKSH')
        p+=hdr+n
    need(records,'empty WDK1')
    return records

def contexts(files,sm):
    # Viewport transform, alpha test and texture dimensions are draw state.
    # The two neutral defaults describe a transformed viewport and 2D textures.
    result={True:{(0x43f,0,(1,)*18)},False:{(0x43f,0,(1,)*18)}}
    for f in files:
        for vs,_,_,_,_,regs,_ in read_states(f,sm):
            base=0xe460 if vs else 0xe000
            dims=tuple((regs.get(base+7*i,0)&7) or 1 for i in range(18))
            alpha=regs.get(0xa104,0)&15 if not vs else 0
            result[vs].add((regs.get(0xa206,0),alpha if alpha&8 else 0,dims))
            need(len(result[vs])<=32,'too many inferred profiles, use recorded-only')
    return result

def collect(src,sm,manifest,mac,profiles=(),extra=()):
    choices=contexts(profiles,sm)
    codes={};states=[];tags=set();stages=set();seen={};missing=set()
    def add(vertex,code,regs_in,fetch):
        if not code:return
        h,n=sm.hash_bytes(code),len(code)
        need(codes.setdefault((h,n),code)==code,'program hash collision')
        sig=(vertex,h,n,sm.fnv(code[:64]));stages.add(sig)
        if mac and (not vertex or fetch):
          for viewport,alpha,dims in sorted(choices[vertex]):
            regs=regs_in.copy()
            regs[0xa206]=viewport
            regs[0xa104]=alpha
            for i,dim in enumerate(dims):
                regs[(0xe460 if vertex else 0xe000)+7*i]=dim
            state=(*sig,fetch if vertex else b'',regs,int(vertex and fetch.startswith(b'WWFS')))
            key=(*state[:5],tuple(sorted(regs.items())),state[-1])
            if key not in tags:states.append(state);tags.add(key)
    for f in sorted(src.glob('*.nwsrc')):
        need(f.is_file() and not f.is_symlink() and f.stat().st_size<=8<<20,'bad source file')
        b=f.read_bytes();k,(v,p,vs,ps,fetch)=read_src(b,sm.fnv)
        need(seen.setdefault(k,hashlib.sha256(b).digest())==hashlib.sha256(b).digest(),'conflicting source keys')
        regs=gx2_regs(v,p) if mac else {}
        add(True,vs,regs,fetch)
        add(False,ps,regs,b'')
    need(seen and stages, 'no usable WSSC source programs')
    direct=len(stages)
    for vs,code,regs,fetch in extra:add(vs,code,regs,fetch)
    need(stages,'no usable WSSC source programs')
    mac_count=len(states)
    for path in manifest:
        for row in read_states(path,sm):
            if row[:4] in stages:states.append(row)
            else:missing.add(row[:4])
    need(states,'no matching shader states')
    return states,{r[1:3]:codes[r[1:3]] for r in states},dict(source_keys=len(seen),direct_programs=direct,source_programs=len(stages),derived_states=mac_count,matched_states=len(states)-mac_count,unmatched_programs=len(missing))

def convert(src,sm,compiler,dest,manifest=(),mac=True,reference=None,profiles=(),nro=None,extra=(),variant=None):
    need(not dest.exists(),'destination already exists')
    states,programs,result=collect(src,sm,manifest,mac,profiles,extra)
    env=dict(os.environ,YEXP_STRICT_MUL='off')
    def execute(*args):
        return subprocess.check_output([compiler,*args],text=True,env=env,stderr=subprocess.STDOUT,timeout=240)
    uid=int(re.search(r'uamId ([\da-f]+)',execute('id'))[1],16)
    result.update(uam_id=f'{uid:016x}',strict_mul='off',used_programs=len(programs))
    with tempfile.TemporaryDirectory(dir=dest.parent) as tmp:
        root=Path(tmp);wsm=root/'states.bin';wsp=root/'programs.bin';gl=root/'sources.bin';mapping=root/'map'
        cache=root/'shadercache_dksh.bin'
        sm.write_manifest(wsm,states);sm.write_programs(wsp,programs)
        log=execute('translate',wsm,wsp,gl,'--map',mapping)
        info=mapping.read_text().splitlines()
        need(len(states)==len(info) and '0 failed' in log,'translation incomplete')
        mapped={int(x.split()[2],16) for x in info}
        need(0 not in mapped,'untranslated variant')
        log+=execute('build',gl,cache)
        records=keys(cache,uid)
        need(set(records)==mapped,'compiled record mismatch')
        if nro:
            # Keep the backend package stamp, compiler ID and multiply mode consistent.
            import yexp_pack as pack
            stamp=pack.nro_stamp(str(nro))
            need(stamp,'missing NRO build stamp')
            with cache.open('ab') as f:f.write(pack.stamp_trailer(len(records),uid,stamp,pack.STAMP_HAS_STRICT))
            need(pack.pack_summary(cache)[2][:2]==(len(records),uid),'invalid pack trailer')
            result.update(nro_sha256=hashlib.sha256(nro.read_bytes()).hexdigest(),stamp=stamp)
        result.update(compiled=len(records),sha256=hashlib.sha256(cache.read_bytes()).hexdigest())
        if reference:
            actual=keys(reference,uid)
            overlap=records.keys() & actual.keys()
            result.update(reference_total=len(actual),hits=len(overlap),identical_binary=sum(records[h]==actual[h] for h in overlap))
            need(result['identical_binary']==len(overlap), 'reference binary mismatch')
        # Optional private companion. Keep the baseline and never persist translated source.
        if variant is not None:
            name, payload = variant(compiler, gl, cache)
            need(name in ('lighting.bin', 'camera.bin'), 'unexpected variant filename')
            result.update(variant=name, variant_sha256=hashlib.sha256(payload).hexdigest())
        # No source bundles, gameplay files, or intermediate shader programs in the output.
        dest.mkdir(mode=0o700)
        (dest/'stats.json').write_text(json.dumps(result,indent=2)+'\n')
        cache.rename(dest/cache.name)
        if variant is not None:
            with (dest/name).open('xb') as f:
                f.write(payload)
        return result

if __name__=='__main__':
    ap=argparse.ArgumentParser(description=__doc__)
    for name in ('tools','compiler','src','out'):ap.add_argument('--'+name,type=Path,required=True)
    ap.add_argument('--manifest',action='append',type=Path,default=[])
    ap.add_argument('--recorded-only',action='store_true')
    ap.add_argument('--profiles-from',action='append',type=Path,default=[])
    ap.add_argument('--nro',type=Path)
    ap.add_argument('--reference',type=Path)
    a=ap.parse_args()
    sys.path.insert(0,str(a.tools.resolve()))
    sys.path.insert(0,str(a.tools.resolve().parent/'swhdbase'))
    import shader_manifest as sm
    try:print(json.dumps(convert(a.src,sm,a.compiler.resolve(),a.out,a.manifest,not a.recorded_only,a.reference,a.profiles_from,a.nro),indent=2))
    except subprocess.CalledProcessError as e:sys.exit(e.output[-1200:])
