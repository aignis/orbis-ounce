/* T3192: process-lifetime registry, independent of capture activation. */
#ifdef __SWITCH__
static Mutex frame_aux_lock;
static struct {uint32_t handle;uint64_t generation;int diagnostic;} frame_aux[64];
static uint64_t frame_aux_generation;
static int frame_aux_overflow;
static _Thread_local int frame_aux_slot=-1;
void lift_frame_aux_start(int diagnostic){
 if(frame_aux_slot>=0)return;Thread* self=threadGetSelf();if(!self||!self->handle)return;
 mutexLock(&frame_aux_lock);int i;for(i=0;i<64;i++)if(!frame_aux[i].handle)break;
 if(i==64){frame_aux_overflow=1;mutexUnlock(&frame_aux_lock);return;}
 frame_aux[i].handle=self->handle;frame_aux[i].generation=++frame_aux_generation;frame_aux[i].diagnostic=diagnostic;frame_aux_slot=i;
 uint64_t gen=frame_aux[i].generation;mutexUnlock(&frame_aux_lock);
 lift_frame_lifetime_role(0,-3,-10,gen,self->handle);
}
void lift_frame_aux_diagnostic(void){if(frame_aux_slot<0){lift_frame_aux_start(1);return;}mutexLock(&frame_aux_lock);frame_aux[frame_aux_slot].diagnostic=1;mutexUnlock(&frame_aux_lock);}
void lift_frame_aux_end(void){if(frame_aux_slot<0)return;mutexLock(&frame_aux_lock);int i=frame_aux_slot;uint32_t h=frame_aux[i].handle;uint64_t g=frame_aux[i].generation;int role=-10;mutexUnlock(&frame_aux_lock);lift_frame_lifetime_role(1,-3,role,g,h);frame_aux_slot=-1;}
void lift_frame_aux_join(uint32_t h,int rc){
 mutexLock(&frame_aux_lock);int i;for(i=0;i<64;i++)if(frame_aux[i].handle==h)break;
 uint64_t gen=i<64?frame_aux[i].generation:0;int role=-10;mutexUnlock(&frame_aux_lock);
 if(rc){if(gen)lift_frame_lifetime_result(4,-3,role,gen,h,rc);return;}
 if(gen){lift_frame_lifetime_role(2,-3,role,gen,h);mutexLock(&frame_aux_lock);if(frame_aux[i].generation==gen)frame_aux[i].handle=0;mutexUnlock(&frame_aux_lock);}
}
int lift_frame_aux_class(uint32_t h){int result=0;mutexLock(&frame_aux_lock);for(int i=0;i<64;i++)if(frame_aux[i].handle==h){result=frame_aux[i].diagnostic;break;}mutexUnlock(&frame_aux_lock);return result;}
int lift_frame_aux_snapshot(LiftFrameThread* out,size_t cap){
 uint32_t handles[64];uint64_t gen[64];size_t n=0;mutexLock(&frame_aux_lock);
 if(frame_aux_overflow){mutexUnlock(&frame_aux_lock);return -7;}
 for(int i=0;i<64;i++)if(frame_aux[i].handle){handles[n]=frame_aux[i].handle;gen[n++]=frame_aux[i].generation;}
 mutexUnlock(&frame_aux_lock);if(n>cap)return -3;
 for(size_t i=0;i<n;i++)lift_threads_frame_one(handles[i],-3,-10,gen[i],&out[i]);return (int)n;
}
#else
int lift_frame_aux_class(uint32_t h){(void)h;return 0;}
void lift_frame_aux_start(int d){(void)d;}void lift_frame_aux_diagnostic(void){}void lift_frame_aux_end(void){}void lift_frame_aux_join(uint32_t h,int rc){(void)h;(void)rc;}
int lift_frame_aux_snapshot(LiftFrameThread* p,size_t c){(void)p;(void)c;return 0;}
#endif
