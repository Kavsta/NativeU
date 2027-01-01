// Real EFB cache on synthetic current-frame pixels: coverage may change, values may not.
#include "../../recomp/runtime/gx_efb.c"
#include <assert.h>
#include <stdio.h>
GxState gx;
const GxBackend *gx_backend;
unsigned gx_settings_written;
static unsigned generation=1,reads,failed;
static int plane;
static GxRectangle requested;
static uint32_t data[EFB_WIDTH*EFB_HEIGHT];
void stage_note(int kind){(void)kind;}
void gap_hit(const char *name,uint32_t value){(void)name;(void)value;}
uint32_t hw_peek(uint32_t address,int bytes){(void)address;(void)bytes;return 1;}
int gx_draw_started(void){return 1;}
void gx_run_on_graphics(void(*work)(void*),void*arg){work(arg);}
static unsigned request(int depth,const GxRectangle *area){
  assert(area->x>=0 && area->y>=0 && area->width>0 && area->height>0);
  assert(area->x+area->width<=EFB_WIDTH && area->y+area->height<=EFB_HEIGHT);
  reads++;requested=*area;plane=depth;return reads;
}
static const void *complete(unsigned ticket,int *w,int *h){
  (void)ticket;
  if(failed){failed=0;return 0;}
  *w=requested.width;*h=requested.height;
  for(int y=0;y<*h;y++)for(int x=0;x<*w;x++){
    if(plane){float z=.5f;memcpy(&data[y* *w+x],&z,4);}
    else data[y* *w+x]=(uint32_t)((requested.x+x)&255)|((uint32_t)((requested.y+y)&255)<<8)|((generation&255)<<16)|0xff000000u;
  }
  return data;
}
static uint32_t color(int x,int y){
  uint32_t value;
  assert(gx_efb_read(0x08000000u|((unsigned)y<<12)|((unsigned)x<<2),4,&value));
  uint32_t expected=0xff000000u|((uint32_t)(x&255)<<16)|((uint32_t)(y&255)<<8)|(generation&255);
  assert(value==expected);return value;
}
static void change(void){generation++;gx_efb_changed();}
int main(int argc,char **argv){
  int supported=argc<2 || strcmp(argv[1],"unsupported");
  int enabled=supported && (argc<2 || strcmp(argv[1],"off"));
  if(argc>1 && !strcmp(argv[1],"off"))setenv("WII_RECOMP_NO_PEEK_REGION","1",1);else unsetenv("WII_RECOMP_NO_PEEK_REGION");
  GxBackend backend={.read_picture=request,.read_picture_exact=supported,.read_finish=complete};gx_backend=&backend;
  color(4,4);assert(reads==1 && requested.width==32 && requested.height==32);
  color(90,70);assert(reads==2 && requested.width==EFB_WIDTH);
  change();unsigned before=reads;
  color(4,4);
  assert(requested.width==(enabled?96:32) && requested.height==(enabled?96:32));
  color(90,70);assert(reads-before==(enabled?1:2));
  // An unexpected point must fetch current pixels outside the predicted rectangle.
  color(600,500);assert(requested.width==EFB_WIDTH && requested.height==EFB_HEIGHT);
  change();color(639,527);
  assert(requested.x==608 && requested.y==512 && requested.width==32 && requested.height==16);
  // A single moving target must not keep fetching an old, large region.
  change();color(639,527);assert(requested.width==32 && requested.height==16);
  change();color(3,3);assert(requested.width==32 && requested.height==32);
  // Drawing and showing invalidate pixels even if the next request's position repeats.
  before=reads;change();color(3,3);assert(reads==before+1);
  before=reads;gx_efb_shown();generation++;color(3,3);assert(reads==before+1);
  // A failed read must not expose the previous snapshot as current data.
  change();failed=1;uint32_t value=123;
  assert(gx_efb_read(0x08000000u|(3<<12)|(3<<2),4,&value) && value==0);
  color(3,3);
  // Depth has its own coverage history and does not overwrite the color cache.
  assert(gx_efb_read(0x08400000u|(400<<12)|(500<<2),4,&value));assert(value==0x800000);
  before=reads;color(3,3);assert(reads==before);
  // Deterministic changing groups, near edges and scattered throughout the EFB.
  uint64_t digest=0;unsigned random=0x54182u;
  for(int frame=0;frame<160;frame++){
    change();
    int width=frame%2?640:96,height=frame%3?96:528;
    for(int i=0;i<12;i++){
      random=random*1664525u+1013904223u;int x=(int)(random%width);
      random=random*1664525u+1013904223u;int y=(int)(random%height);
      digest=(digest*1099511628211ull)^color(x,y);
      if(i==6 && frame%7==0)change();
    }
  }
  printf("values %llx reads %u\n",(unsigned long long)digest,reads);
  puts("ok");return 0;
}
