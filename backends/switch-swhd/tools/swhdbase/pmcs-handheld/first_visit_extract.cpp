// Private offline companion to mac_to_dksh. Reuse the NativeU EU archive readers.
#include "runtime/pm4_shader.h"
#include "runtime/nw4f_bfsha.h"
#include "runtime/gfd.h"
#include "runtime/lz.h"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
using namespace nwii::runtime;
namespace fs=std::filesystem;
using Bytes=std::vector<uint8_t>;
Bytes read(const fs::path& p) {
    if (!fs::is_regular_file(p)||fs::is_symlink(p)||fs::file_size(p)>256*1024*1024) throw std::runtime_error("bad input");
    Bytes b(fs::file_size(p));
    std::ifstream f(p,std::ios::binary);
    if(!f.read((char*)b.data(),b.size())) throw std::runtime_error("file read failed");
    return b;
}
void emit(bool vs,std::span<const uint32_t> regs,std::span<const uint8_t> code) {
    uint32_t header[2]={uint32_t(regs.size()),uint32_t(code.size())};
    if(regs.size()!=(vs?52:41)||code.empty()||code.size()>0x10000)throw std::runtime_error("unsupported shader");
    std::cout.write((char*)header,8).write((const char*)regs.data(),regs.size_bytes()).write((const char*)code.data(),code.size());
}
int main(int argc,char**argv) {
    if(argc!=2)return 2;
    fs::path root=argv[1];
    std::set<fs::path> paths;
    for(auto dir:{"shaders","Effect"})for(auto& e:fs::recursive_directory_iterator(root/"content"/dir)){
        auto f=e.path().filename().string();
        if(f.ends_with(".bfsha.lz")||f.ends_with(".bfsha")||f.ends_with(".ptcl")||f.ends_with(".ptcl.lz"))paths.insert(e.path());
    }
    size_t archives=0,files=0;
    auto gfd=[](auto& shaders){for(auto& s:shaders)emit(!s.pixel,{s.words.data(),s.size_word},s.program);};
    for(auto& f:paths) {
        auto data=read(f);
        if(f.extension()==".lz") data=lz::decompress_wrapped(data).value();
        if(f.string().find(".ptcl")!=std::string::npos){
            auto shaders=gfd::find_shaders(data);gfd(shaders);++files;continue;
        }
        auto parsed=nw4f::parse_bfsha(data);
        if(!parsed.archive)throw std::runtime_error(parsed.error);
        ++archives;
        if(parsed.archive->vertex_only())continue;
        for(auto& s:parsed.archive->stages) {
            bool vs=s.kind==nw4f::StageKind::vertex;
            if(!vs && s.kind!=nw4f::StageKind::pixel) continue;
            auto dl=pm4::decode_list(s.dl_words);
            auto o=(vs?pm4::synth_vertex(dl):pm4::synth_pixel(dl)).value();
            auto regs=vs?pm4::vs_regs(o):pm4::ps_regs(o);
            std::set<size_t> sizes={s.program.size(),o.program_size()};
            s.program.insert(s.program.end(),s.tail.begin(),s.tail.end());
            for(auto n:sizes)if(n>0 && n<=s.program.size())emit(vs,regs,{s.program.data(),n});
        }
    }
    auto statics=gfd::find_struct_shaders(gfd::rpx_data_regions(read(root/"code/main.rpx")));gfd(statics);
    std::cerr<<archives<<" BFShA, "<<files<<" GFD files, "<<statics.size()<<" RPX static stages\n";
    return !std::cout.good();
}
