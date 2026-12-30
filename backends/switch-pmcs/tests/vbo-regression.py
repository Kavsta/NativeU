from pathlib import Path
import tempfile,subprocess,sys
# Compile the vendor writer and both entrypoints directly. The host buffer
# exposes contiguous command pages plus a canary, without any GPU or title.
a=Path(__file__).resolve().parent
code=r"""
#include <cassert>
#include <cstdint>
#include <cstddef>
#include <cstring>
#include <cstdio>
#include <array>
#include "maxwell/helpers.h"
#include "engine_3d.h"
using DkGpuAddr=uint64_t;
struct DkBufExtents { DkGpuAddr addr; uint32_t size; };
enum DkIdxFormat{U16=1};
using maxwell::CmdWord;
constexpr unsigned DK_MAX_VERTEX_BUFFERS=16;
#define DK_ENTRYPOINT(x) ((void)0)
#define DK_DEBUG_BAD_INPUT(x) assert(!(x))
#define DK_DEBUG_NON_NULL_ARRAY(a,n) assert(a||!(n))
namespace dk::detail {
struct CtrlCmdGpfifoEntry {enum {AutoKick=0};};
struct CmdBuf {
    CmdWord *m_cmdPos,*m_cmdEnd;
    int over=0;
    CmdWord* requestCmdMem(uint32_t required){
        if(m_cmdPos>m_cmdEnd)over+=int(m_cmdPos-m_cmdEnd);
        m_cmdPos=m_cmdEnd;m_cmdEnd+=128;
        assert(required<=128);return m_cmdPos;
    }
    void signOffGpfifoEntry(uint32_t){}
    void* appendCtrlCmd(size_t){return nullptr;}
    void appendRawGpfifoEntry(uint64_t,uint32_t,uint32_t){}
};
}
using DkCmdBuf=dk::detail::CmdBuf*;
"""
test=r"""
int main(int argc,char**){
    constexpr bool sm=true;
    unsigned bad=0,exact=0,tests=0;
    static_assert(maxwell::Engine3D::VertexArrayLimit{}+2*5==0x1f28/4);
    static_assert(maxwell::Engine3D::__classid==0xb197);
    static_assert(maxwell::MakeCmdHeader(maxwell::Increasing,2,0,maxwell::Engine3D::IndexArrayStartIova{})==0x200205f2);
    DkBufExtents buf[16];
    for(unsigned mode=0;mode<3;mode++){
        for(unsigned k=0;k<16;k++)buf[k]={0x1000100000ull+k*0x1000,(mode==1|| (mode==2 && k%2))?0u:0x400u};
        for(unsigned n=0;n<=16;n++)for(unsigned first=0;first+n<=16;first++)for(unsigned rem=0;rem<=104;++rem){
            CmdWord mem[512];
            dk::detail::CmdBuf c{mem,mem+rem};
            dkCmdBufBindVtxBuffers(&c,first,buf,n);
            auto* end=c.m_cmdPos;
            auto* start=end-6*n;
            assert(start==mem||start==mem+rem);
            for(unsigned i=0;i<n;++i){
                auto p=start+6*i;
                assert((p[3].i & 0x1fff)==0x7c0+2*(first+i));
                auto limit=buf[i].size?buf[i].addr+buf[i].size-1:0xfff;
                assert(p[4].i==uint32_t(limit>>32)&&p[5].i==uint32_t(limit));
            }
            dkCmdBufBindIdxBuffer(&c,U16,0x1200000120ull);
            if(c.over){
                ++bad;
                if(n && first+n>=6 && first<=5 && start[6*(5-first)+4].i==0x200205f2){
                    if(++exact==1)printf("b197 method=1f28 data=200205f2 first=%u count=%u tail=%u overrun=%u words\n",first,n,rem,c.over);
                }
            }
            ++tests;
        }
    }
    printf("%u boundary cases, %u overruns, %u hardware signature matches\n", tests,bad,exact);
    return argc==2 ? !(bad && exact) : bad!=0;
}
"""
for i,src in enumerate(sys.argv[1:]):
    d=Path(src)/'runtime/third_party/deko3d'
    r=d/'source'
    print(d,flush=True)
    with tempfile.TemporaryDirectory() as tmp:
        p=Path(tmp)/'test.cpp'
        s=code+(r/'cmdbuf_writer.h').read_text().split('#include "maxwell/helpers.h"')[1]
        s+='\nusing namespace maxwell;using namespace dk::detail;\n'
        s+='void dkCmdBufBindVtxBuffers'+(r/'maxwell/gpu_3d_vbo.cpp').read_text().split('void dkCmdBufBindVtxBuffers')[1]
        s+='\nvoid dkCmdBufBindIdxBuffer'+(r/'maxwell/gpu_3d_ibo.cpp').read_text().split('void dkCmdBufBindIdxBuffer')[1]
        p.write_text(s+test)
        exe=p.with_suffix('')
        subprocess.run(['clang++','-std=c++20','-O1','-g','-fsanitize=address,undefined','-fno-sanitize-recover=all','-I'+str(r),'-I'+str(d/'generated'),str(p),'-o',str(exe)],check=True)
        subprocess.run([str(exe)]+([] if i else ['baseline']),check=True)
