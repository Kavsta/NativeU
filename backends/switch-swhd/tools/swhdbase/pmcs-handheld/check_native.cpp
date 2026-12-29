#include "native_snapshot.h"
#include <cstdio>
#include <cassert>
using namespace gfxdk::snapshot;
struct S {
 bool gpuWritten=true;
 struct {bool valid=true;unsigned pw=1280,ph=720;} img;
 struct {bool depth=false; unsigned image=79;}fmt;
 unsigned format=0x816,width=1280,height=720,dim=1,slices=1,mips=1;
 float scale=1;
};
int main() {
 for(uint32_t z=0;z<=0xffffff;++z){
   uint32_t v=z|((z%256)<<24);
   uint32_t v1=pack_z24(v);
   assert(v1>>8==z && (v1&255)==z%256);
 }
 S a,b;
 assert(compatible(&a,&b));
 assert(!compatible(&a,&a));
 #define BAD(f,x) {S c; c.f=x; assert(!compatible(&a,&c));assert(!compatible(&c,&a));}
 BAD(img.valid,false); BAD(gpuWritten,false); BAD(fmt.depth,true); BAD(fmt.image,7); BAD(width,960); BAD(height,540);
 BAD(img.ph,540); BAD(img.pw,960); BAD(mips,2); BAD(slices,3); BAD(format,7); BAD(dim,2); BAD(scale,0.75f)
 Version v{1,2,3,4};assert(v.matches(v));
 assert(!v.matches({2,2,3,4})&&!v.matches({1,3,3,4})&&!v.matches({1,2,4,4})&&!v.matches({1,2,3,5}));
 puts("All 16,777,216 D24 values with cycling stencil and snapshot invalidation checks passed");
}
