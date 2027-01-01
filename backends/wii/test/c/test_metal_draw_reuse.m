// Exercise the real unchanged-state path and each barrier on a headless Metal device.
#include "../../recomp/runtime/gx_metal.m"
#include <assert.h>
GxStats gx_stats;int gx_scale_numerator=1,gx_scale_denominator=1,gx_draw_unchanged;
unsigned gx_frame_number(void){return 0;}
void gx_pace_note(char k,double t){(void)k;(void)t;}
void stage_shown(void){}
int gx_shot_wanted(void){return 0;}
void gx_shot_write(const uint8_t*p,int w,int h){(void)p;(void)w;(void)h;}
void window_refresh_size(void){}
void window_size(int*w,int*h){*w=*h=0;}
void gx_recipe_note(GxShader s,const GxRenderState*r){(void)s;(void)r;}
typedef struct{float position[3],color[4];} TestVertex;
static void rectangle(float left,float right,int r,int g,int b,int same){
  TestVertex v[4]={{{left,-1,.5f},{r,g,b,1}},{{left,1,.5f},{r,g,b,1}},{{right,-1,.5f},{r,g,b,1}},{{right,1,.5f},{r,g,b,1}}};
  vertices_send(v,4);gx_draw_unchanged=same;draw(PRIM_STRIP,4);
}
static uint32_t pixel(int x,int y){
  GxRectangle a={x,y,1,1};int w,h;const void*p=read_finish(read_picture(0,&a),&w,&h);assert(p && w==1 && h==1);uint32_t v;memcpy(&v,p,4);return v;
}
static void black(void){const float c[4]={0,0,0,1};clear_area((MTLScissorRect){0,0,EFB_PIXEL_WIDTH,EFB_PIXEL_HEIGHT},c,1,1,1,1);}
int main(int argc,char**argv){@autoreleasepool{
 if(!MTLCreateSystemDefaultDevice()){puts("skip: no Metal device");return 77;}
 unsetenv("WII_RECOMP_NO_METAL_DRAW_REUSE");
 if(argc>1 && !strcmp(argv[1],"off"))unsetenv("WII_RECOMP_METAL_DRAW_REUSE");else setenv("WII_RECOMP_METAL_DRAW_REUSE","1",1);
 unsetenv("WII_RECOMP_SHADER_CACHE");
 GxAttribute a[]={{0,3,GX_ATTRIBUTE_FLOAT,offsetof(TestVertex,position)},{2,4,GX_ATTRIBUTE_FLOAT,offsetof(TestVertex,color)}};
 start(a,2,sizeof(TestVertex));
 NSString*source=@"#include <metal_stdlib>\nusing namespace metal; struct In { float3 p [[attribute(0)]]; float4 c [[attribute(2)]]; }; struct Out { float4 p [[position]]; float4 c; }; vertex Out v(In x [[stage_in]]) { return {float4(x.p,1),x.c}; } fragment float4 f(Out x [[stage_in]]) { return x.c; } fragment float4 blue(Out x [[stage_in]]) { return float4(0,0,1,1); }";
 NSError*error=nil;id<MTLLibrary>lib=[device newLibraryWithSource:source options:nil error:&error];assert(lib);
 stage_functions[1]=[lib newFunctionWithName:@"v"];stage_functions[2]=[lib newFunctionWithName:@"f"];stage_functions[3]=[lib newFunctionWithName:@"blue"];
 shaders[1].vertex=1;shaders[1].fragment=2;shaders[2].vertex=1;shaders[2].fragment=3;
 GxRenderState state={.color_write=1,.alpha_write=1,.depth_test_on=1,.depth_test=GX_TEST_ALWAYS,.depth_write=1,.cull=GX_CULL_NONE};render_state(&state);shader_use(1);
 black();rectangle(-1,0,1,0,0,0);assert(draw_ready);rectangle(0,1,0,1,0,1);
 assert(pixel(100,200)==0xff0000ffu);assert(!draw_ready);assert(pixel(500,200)==0xff00ff00u);
 // A vertex-ring replacement must bind the new buffer even on the fast path.
 black();rectangle(-1,0,1,0,0,0);vertex_rings[frame_index]=make_ring(256);rectangle(0,1,0,1,0,1);
 assert(pixel(100,200)==0xff0000ffu);assert(pixel(500,200)==0xff00ff00u);
 // A clear, shader change, constants or state update must invalidate fast state.
 rectangle(-1,1,1,0,0,0);black();assert(!draw_ready);rectangle(0,1,0,1,0,1);
 assert(pixel(100,200)==0xff000000u);assert(pixel(500,200)==0xff00ff00u);
 shader_use(1);rectangle(-1,1,1,0,0,0);shader_use(2);assert(!draw_ready);rectangle(0,1,0,1,0,1);
 assert(pixel(100,200)==0xff0000ffu);assert(pixel(500,200)==0xffff0000u);
 shader_use(1);rectangle(-1,1,1,0,0,0);uint32_t uniform=7;constants_send(0,&uniform,sizeof uniform);assert(!draw_ready);rectangle(0,1,0,1,0,1);
 assert(pixel(100,200)==0xff0000ffu);assert(pixel(500,200)==0xff00ff00u);
 rectangle(-1,1,1,0,0,0);GxRenderState none=state;none.cull=GX_CULL_ALL;render_state(&none);assert(!draw_ready);rectangle(-1,1,0,1,0,1);assert(!draw_ready);assert(pixel(500,200)==0xff0000ffu);
 render_state(&state);rectangle(-1,1,1,0,0,0);GxRectangle left={0,0,EFB_WIDTH/2,EFB_HEIGHT};scissor(&left);assert(!draw_ready);rectangle(-1,1,0,1,0,1);
 assert(pixel(100,200)==0xff00ff00u);assert(pixel(500,200)==0xff0000ffu);
 GxRectangle all={0,0,EFB_WIDTH,EFB_HEIGHT};scissor(&all);rectangle(-1,1,1,0,0,0);GxViewport vp={0,0,EFB_WIDTH/2,EFB_HEIGHT,0,1};viewport(&vp);assert(!draw_ready);rectangle(-1,1,0,1,0,1);
 assert(pixel(100,200)==0xff00ff00u);assert(pixel(500,200)==0xff0000ffu);
 // The next frame starts with an empty encoder-state cache.
 end_frame();assert(!draw_ready);
 puts("ok");
}return 0;}
