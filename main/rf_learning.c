#include "rf_learning.h"
#include <string.h>
static unsigned magnitude(int32_t n){return (unsigned)(n<0?-(int64_t)n:n);}
bool nvt_rf_frame_valid(const rf_frame_t *f){
 if(!f||f->count<RF_MIN_PULSES||f->count>RF_MAX_PULSES)return false;
 unsigned lo=5000,hi=0;
 for(unsigned i=0;i<f->count;i++){
  unsigned d=magnitude(f->pulse[i]);if(d<100||d>=RF_GAP_US)return false;
  if(i&&((f->pulse[i]>0)==(f->pulse[i-1]>0)))return false;
  if(d<lo)lo=d;
  if(d>hi)hi=d;
 }
 /* Reject unmodulated noise/clock trains; require at least two pulse widths. */
 return hi>=lo+lo/3;
}
bool nvt_rf_match(const rf_frame_t *a,const rf_frame_t *b){
 if(!nvt_rf_frame_valid(a)||!nvt_rf_frame_valid(b)||a->count!=b->count)return false;
 for(unsigned i=0;i<a->count;i++){
  if((a->pulse[i]>0)!=(b->pulse[i]>0))return false;
  unsigned x=magnitude(a->pulse[i]),y=magnitude(b->pulse[i]),d=x>y?x-y:y-x;
  unsigned tol=x/4;if(tol<85)tol=85;
  if(d>tol)return false;
 }
 return true;
}
static void clear_burst(rf_engine_t *e){e->have_seen=false;e->burst_done=false;e->pair_valid=false;e->pending_at=0;e->last_seen=0;}
void nvt_rf_init(rf_engine_t *e,const rf_frame_t *saved){
 memset(e,0,sizeof(*e));if(nvt_rf_frame_valid(saved))e->saved=*saved;
}
void nvt_rf_begin(rf_engine_t *e,uint64_t now){
 e->learning=true;e->candidate_valid=false;e->learn_presses=0;e->deadline=now+RF_LEARN_MS;clear_burst(e);
}
void nvt_rf_cancel(rf_engine_t *e){e->learning=false;e->candidate_valid=false;e->learn_presses=0;clear_burst(e);}
void nvt_rf_tick(rf_engine_t *e,uint64_t now){if(e->learning&&now>=e->deadline)nvt_rf_cancel(e);}
rf_result_t nvt_rf_feed(rf_engine_t *e,const rf_frame_t *f,uint64_t now){
 nvt_rf_tick(e,now);
 if(!nvt_rf_frame_valid(f)){e->rejected_frames++;return RF_NONE;}
 e->valid_frames++;
 if(e->learning&&!e->candidate_valid){
  if(e->pair_valid&&now-e->pending_at<=RF_PAIR_MS&&nvt_rf_match(&e->pending,f)){
   e->candidate=e->pending;e->candidate_valid=true;e->learn_presses=1;
   e->have_seen=true;e->last_seen=now;e->burst_done=true;e->pair_valid=false;
  }else{e->pending=*f;e->pending_at=now;e->pair_valid=true;}
  return RF_NONE;
 }
 const rf_frame_t *reference=e->learning?&e->candidate:&e->saved;
 if(!nvt_rf_match(reference,f))return RF_NONE;
 e->matched_frames++;
 bool quiet=!e->have_seen||now-e->last_seen>=RF_QUIET_MS;
 bool close=e->have_seen&&now-e->last_seen<=RF_PAIR_MS;
 e->last_seen=now;e->have_seen=true;
 if(quiet){e->burst_done=false;e->pair_valid=true;return RF_NONE;}
 if(e->burst_done)return RF_NONE;
 if(!close){e->pair_valid=true;return RF_NONE;}
 if(!e->pair_valid){e->pair_valid=true;return RF_NONE;}
 e->burst_done=true;e->pair_valid=false;
 if(!e->learning)return RF_RING;
 if(++e->learn_presses>=3){
  e->saved=e->candidate;e->learning=false;e->candidate_valid=false;
  /* Keep the current burst suppressed until the button is quiet. */
  return RF_LEARNED;
 }
 return RF_NONE;
}
/* The gap acts as a delimiter. A leading partial capture can only become
 * a candidate if an identical complete-length frame is seen again. */
size_t nvt_rf_split(const int32_t *p,size_t n,bool complete,rf_frame_cb cb,void *ctx){
 rf_frame_t f={0};bool overflow=false;size_t found=0;
 for(size_t i=0;i<=n;i++){
  int32_t x=i<n?p[i]:0;
  if(i==n&&!complete)break;
  if(!x||magnitude(x)>=RF_GAP_US){
   if(!overflow&&nvt_rf_frame_valid(&f)){if(cb)cb(&f,ctx);found++;}
   f.count=0;overflow=false;continue;
  }
  if(magnitude(x)<100){overflow=true;continue;}
  if(overflow)continue;
  if(f.count>=RF_MAX_PULSES){overflow=true;continue;}
  if(f.count&&((f.pulse[f.count-1]>0)==(x>0))){overflow=true;continue;}
  f.pulse[f.count++]=(int16_t)x;
 }
 return found;
}
