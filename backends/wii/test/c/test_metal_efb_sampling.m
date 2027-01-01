// EFB peeks must select the same physical texel regardless of the read rectangle.
#include "../../recomp/runtime/gx_metal.m"
#include <assert.h>
GxStats gx_stats; int gx_scale_numerator=2,gx_scale_denominator=1;
unsigned gx_frame_number(void){return 0;}
void gx_pace_note(char k,double t){}
void stage_shown(void){}
int gx_shot_wanted(void){return 0;}
void gx_shot_write(const uint8_t *p,int w,int h){}
void window_refresh_size(void){}
void window_size(int *w,int *h){*w=*h=0;}
int main(int argc,char **argv) { @autoreleasepool {
  if(!MTLCreateSystemDefaultDevice()){puts("skip: no Metal device");return 77;}
  if(argc>1)gx_scale_numerator=atoi(argv[1]);
  if(argc>2)gx_scale_denominator=atoi(argv[2]);
  unsetenv("WII_RECOMP_SHADER_CACHE");start(0,0,4);
  int w=EFB_PIXEL_WIDTH,h=EFB_PIXEL_HEIGHT;
  id<MTLBuffer> data=[device newBufferWithLength:(NSUInteger)w*h*4 options:MTLResourceStorageModeShared];
  uint32_t *u=data.contents;float *f=data.contents;
  unsigned mismatches[2]={0},expected_misses[2]={0};
  for(int depth=0;depth<2;depth++) {
    for(int y=0;y<h;y++)for(int x=0;x<w;x++){
      if(depth)f[y*w+x]=.1f+.8f*(x+y*w)/(float)(w*h);
      else u[y*w+x]=(x%251)|((y%251)<<8)|(((x+y)%251)<<16)|0xff000000u;
    }
    id<MTLBlitCommandEncoder>b=[commands blitCommandEncoder];
    [b copyFromBuffer:data sourceOffset:0 sourceBytesPerRow:w*4 sourceBytesPerImage:(NSUInteger)w*h*4 sourceSize:MTLSizeMake(w,h,1) toTexture:depth?efb_depth:efb_color destinationSlice:0 destinationLevel:0 destinationOrigin:MTLOriginMake(0,0,0)];[b endEncoding];efb_blank=0;
    GxRectangle all={0,0,EFB_WIDTH,EFB_HEIGHT};int rw,rh;
    const void *bytes=read_finish(read_picture(depth,&all),&rw,&rh);
    uint32_t *whole=malloc((size_t)rw*rh*4);memcpy(whole,bytes,(size_t)rw*rh*4);
    for(int yy=0;yy<EFB_HEIGHT;yy++)for(int xx=0;xx<EFB_WIDTH;xx++) {
      unsigned sx=((unsigned)(xx*2+1)*gx_scale_numerator)/(2*gx_scale_denominator);
      unsigned sy=((unsigned)(yy*2+1)*gx_scale_numerator)/(2*gx_scale_denominator);
      expected_misses[depth] += whole[yy*EFB_WIDTH+xx]!=u[sy*w+sx];
    }
    GxRectangle regions[]={{0,0,32,32},{608,0,32,32},{0,480,64,48},{128,96,320,256},{0,0,640,512}};
    for(int j=0;j<5;j++){
      unsigned initial=mismatches[depth]; GxRectangle a=regions[j];const uint32_t *part=read_finish(read_picture(depth,&a),&rw,&rh);
      for(int y=0;y<rh;y++)for(int x=0;x<rw;x++){
        mismatches[depth]+=part[y*rw+x]!=whole[(a.y+y)*EFB_WIDTH+a.x+x];
      }
      printf("plane %d region %d: %u differences\n",depth,j,mismatches[depth]-initial);
    }
    free(whole);
  }
  printf("sampling %d/%d: color %u depth %u mismatches, reference %u %u\n",gx_scale_numerator,gx_scale_denominator,mismatches[0],mismatches[1],expected_misses[0],expected_misses[1]);
  assert(!mismatches[0] && !mismatches[1] && !expected_misses[0] && !expected_misses[1]);
  puts("ok");
}return 0;}
