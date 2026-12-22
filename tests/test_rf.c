#include "rf_learning.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static rf_frame_t make(unsigned code){
 rf_frame_t f={.count=48};
 for(unsigned i=0;i<24;i++){bool bit=(code>>i)&1;f.pulse[2*i]=bit?1050:350;f.pulse[2*i+1]=bit?-350:-1050;}
 return f;
}
static void pair(rf_engine_t *e,rf_frame_t *f,uint64_t t,rf_result_t want){
 assert(nvt_rf_feed(e,f,t)==RF_NONE);assert(nvt_rf_feed(e,f,t+20)==want);
}
static void count(const rf_frame_t *f,void *ctx){assert(nvt_rf_frame_valid(f));(*(int*)ctx)++;}
int main(void){
 rf_frame_t a=make(0x4ac192),b=make(0x4ac193),jitter=a;
 for(unsigned i=0;i<jitter.count;i++)jitter.pulse[i]=(int16_t)(jitter.pulse[i]*112/100);
 assert(nvt_rf_frame_valid(&a));assert(nvt_rf_match(&a,&jitter));assert(!nvt_rf_match(&a,&b));
 rf_engine_t e;nvt_rf_init(&e,NULL);pair(&e,&a,0,RF_NONE);
 nvt_rf_begin(&e,100);pair(&e,&a,110,RF_NONE);assert(e.learn_presses==1);
 for(unsigned t=150;t<2500;t+=50)assert(nvt_rf_feed(&e,&a,t)==RF_NONE);
 assert(e.learn_presses==1);
 pair(&e,&b,3500,RF_NONE);assert(e.learn_presses==1);
 pair(&e,&jitter,3700,RF_NONE);assert(e.learn_presses==2);
 pair(&e,&a,5100,RF_LEARNED);assert(!e.learning&&nvt_rf_match(&e.saved,&a));
 assert(nvt_rf_feed(&e,&a,5200)==RF_NONE);
 pair(&e,&b,6300,RF_NONE);pair(&e,&a,6500,RF_RING);
 for(unsigned t=6550;t<8500;t+=50)assert(nvt_rf_feed(&e,&a,t)==RF_NONE);
 pair(&e,&a,9500,RF_RING);
 nvt_rf_begin(&e,10000);nvt_rf_tick(&e,70000);assert(!e.learning&&nvt_rf_match(&e.saved,&a));
 int32_t pulses[100];size_t n=0;
 for(unsigned k=0;k<2;k++){for(unsigned i=0;i<a.count;i++)pulses[n++]=a.pulse[i];pulses[n++]=-9500;}
 int found=0;assert(nvt_rf_split(pulses,n,false,count,&found)==2&&found==2);
 found=0;assert(nvt_rf_split(pulses,24,false,count,&found)==0);
 rf_frame_t invalid={.count=48};for(unsigned i=0;i<48;i++)invalid.pulse[i]=i&1?-350:350;
 assert(!nvt_rf_frame_valid(&invalid));
 rf_frame_t odd=a;odd.pulse[odd.count++]=350;assert(nvt_rf_frame_valid(&odd));
 int32_t sync[50];for(unsigned i=0;i<odd.count;i++)sync[i]=odd.pulse[i];sync[49]=-10000;
 found=0;assert(nvt_rf_split(sync,50,false,count,&found)==1&&found==1);
 puts("RF learning, 3 separated presses, noise rejection, dedup, timeout and splitting: PASS");
}
