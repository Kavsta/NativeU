"""Resolve first-visit records against a local EU source dump. No Metal binaries."""
import struct,collections,sys,os
from pathlib import Path
from mac_to_dksh import need
native=Path(os.environ["NATIVEU_ROOT"])
sys.path.insert(0,str(native/'tools'))
from shader_list_confirm import read_list,stc
base=native/'configs/color-splash/color-splash'
def dual(b):
    a=stc.fnv64(b);v=0x84222325CBF29CE4
    for x in b:
        v=((v^x)*0x9E3779B185EBCA87)&((1<<64)-1)
        v^=v>>29
    return a,v
def field(b):return struct.pack('<Q',len(b))+b
def ints(*a):return struct.pack('<%dI'%len(a),*a)
def stage(vs,code,regs=(),inputs=()):
    data=ints(1)+field(b'id\0')+b''.join(map(field,[b'spi-map\0',b'mul-nonieee\0',ints(7),b'shader-mask\0',b'cube\0',b'fetch4\0',b'trig-turns\0']))+field(b'VS' if vs else b'PS')+field(code)
    if vs:
        n=min(regs[16],32);data+=ints(n,*[x&255 for x in regs[17:17+n]])+ints(len(inputs))
        loc=[(regs[4+j//4]>>(8*(j%4)))&255 for j in range(min(30,regs[3]*4))]
        base=0 if any(i<30 for i in loc) else 128
        out=[x-base if base<=x<base+30 and x not in loc[:i] else 0xffffffff for i,x in enumerate(loc)]
        data=data[:-4]+ints(*(out+[0xffffffff]*(30-len(out))))+ints(len(inputs))
        for a in inputs:
            comps=next(i for i,g in enumerate(((),(1,5,6,13,14),(2,7,15,16,29,30),(22,47,48),(25,26,27,31,32,34,35))) if a[3] in g)
            data+=ints(a[0],comps,*a[6:10])
    return dual(data)
def sigs(path):
    b=path.read_bytes()
    m,v,fmt,count,n,ck=struct.unpack_from('<4sIIQQQ',b)
    need((m,v,fmt)==(b'NWSG',1,1) and len(b)==n+36 and stc.fnv64(b[36:])==ck,'signature checksum')
    result=collections.defaultdict(list);p=36
    for _ in range(count):
        lo,hi,n=struct.unpack_from('<QQI',b,p);p+=20
        need(n<=64 and len(b)>=p+n*41,'signature length')
        result[lo,hi].append(list(struct.iter_unpack('<5IB5I',b[p:p+n*41])));p+=n*41
    need(len(b)==p,'signature trailer')
    return result
def fetch(inputs):
    attribs=[]
    for loc,buf,off,df,num,sgn,d0,d1,d2,d3,endian in inputs:
        need(num<=2 and sgn<=1 and endian<3 and buf<16,'unexpected fetch format')
        fmt=[0,0x100,0x800][num]+sgn*0x200
        attribs.append(dict(location=loc,buffer=buf,offset=off,data_format=df,format=fmt,type=0,divisor=0,
                            mask=(d0<<24)|(d1<<16)|(d2<<8)|d3,endian=endian))
    return stc.fetch_program(attribs)
def resolve(path):
    v=collections.defaultdict(set);p=collections.defaultdict(set)
    hdr,records=read_list(base.with_suffix('.nwpl'))
    need(hdr==(1,2,1,3),'unsupported first-visit list')
    sig=sigs(base.with_suffix('.nwsg'))
    sv={r['vs_id'] for _,r in records};sp={r['ps_id'] for _,r in records}
    b=path.read_bytes();i=0;seen=set()
    while i<len(b):
        n,z=struct.unpack_from('<II',b,i);i+=8
        need(n in (41,52) and 0<z<=65536 and i+4*n+z<=len(b),'invalid stage record')
        w=struct.unpack_from('<%dI'%n,b,i);i+=4*n
        code=b[i:i+z];i+=z
        if (w,code) in seen:continue
        seen.add((w,code))
        if n==52:
            k=stc.fnv64(code),stc.fnv64(code,0x84222325CBF29CE4)
            for inp in sig.get(k,()):
                key=stage(True,code,w,inp)
                if key in sv:v[key].add((w,code,fetch(inp)))
        else:
            key=stage(False,code)
            if key in sp:p[key].add((w,code))
    print('stage IDs resolved',len(v),'/',len(sv),'vertex',len(p),'/',len(sp),'pixel','record shape',collections.Counter(map(len,v.values())),collections.Counter(map(len,p.values())))
    ok=[r for _,r in records if r['vs_id'] in v and r['ps_id'] in p]
    print('both stages resolved',len(ok),'/',len(records))
    return v,p,ok
if __name__=='__main__':resolve(Path(sys.argv[1]))
