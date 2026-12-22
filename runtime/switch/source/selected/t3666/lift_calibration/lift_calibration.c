/* SPDX-License-Identifier: MIT */
#include "lift_calibration.h"
#include <string.h>
#include <math.h>
#include <stdio.h>
void lift_cal_start(LiftCalCapture *s,int enabled){memset(s,0,sizeof *s);atomic_flag_clear(&s->busy);atomic_store(&s->key,UINT64_MAX);atomic_store(&s->tail,UINT32_MAX);atomic_store(&s->enabled,!!enabled);}
void lift_cal_note(LiftCalCapture *s,const LiftCalEvent *e){
 if(!atomic_load_explicit(&s->enabled,memory_order_relaxed))return;
 uint64_t key=e->buttons;for(unsigned i=0;i<4;i++)key|=(uint64_t)e->axes[i]<<(32+8*i);
 unsigned tail=e->axes[4]|((unsigned)e->axes[5]<<8)|((unsigned)e->connected<<16);
 if(atomic_load_explicit(&s->key,memory_order_relaxed)==key && atomic_load_explicit(&s->tail,memory_order_relaxed)==tail)return;
 if(atomic_flag_test_and_set_explicit(&s->busy,memory_order_acquire)){atomic_fetch_add(&s->dropped,1);return;}
 unsigned n=atomic_load_explicit(&s->count,memory_order_relaxed);
 if(n && e->us<s->events[n-1].us){atomic_fetch_add(&s->dropped,1);}
 else if(n==LIFT_CAL_EVENTS){atomic_fetch_add(&s->dropped,1);atomic_store(&s->enabled,0);}
 else {s->events[n]=*e;atomic_store_explicit(&s->count,n+1,memory_order_relaxed);atomic_store(&s->key,key);atomic_store(&s->tail,tail);}
 atomic_flag_clear_explicit(&s->busy,memory_order_release);
}
int lift_cal_copy(LiftCalCapture *s,LiftCalEvent *events,unsigned *count,unsigned *dropped){
 if(atomic_flag_test_and_set_explicit(&s->busy,memory_order_acquire))return 0;
 *count=atomic_load(&s->count);*dropped=atomic_load(&s->dropped);memcpy(events,s->events,*count*sizeof *events);
 atomic_flag_clear_explicit(&s->busy,memory_order_release);return 1;
}
/* All reads, including reflected name/class validation, use one bounded reader.
 * UObject/FName header shape is a candidate until Class metaclass self-reference
 * and the object's complete Outer/name path are consistent in THIS snapshot. */
typedef struct { uint64_t cls;char type[96]; } TypeMemo;
/* Snapshot-local cache only; revalidate every entry before accepting the point.
 * Each object's class pointer is still read, and the global budget is unchanged. */
typedef struct { LiftCalRead read;void *arg;const LiftCalLayout *l;LiftCalWitness *w;LiftCalPawnDiagnostic *diag;unsigned types;TypeMemo memo[64]; } Reader;
static int get(Reader *r,uint64_t a,void *dst,size_t n){
 if(!a || a>=r->l->arena_size || n>r->l->arena_size-a || r->w->reads==LIFT_CAL_READS || n>LIFT_CAL_BYTES-r->w->bytes)return 0;
 r->w->reads++;r->w->bytes+=(unsigned)n;return r->read(r->arg,a,dst,n);
}
static int q(Reader *r,uint64_t a,uint64_t *v){return get(r,a,v,8);}
static int name(Reader *r,uint64_t obj,char *out,size_t cap){
 uint32_t id=0,number=0;uint64_t chunk=0;unsigned char flags=0;
 if(obj>r->l->arena_size-0x60 || !get(r,obj+0x50,&id,4)||!get(r,obj+0x54,&number,4)||number)return 0;
 if(!q(r,r->l->names+8ull*(id>>29),&chunk) || !chunk || chunk>=r->l->arena_size || (id&0x1fffffffu)>r->l->arena_size-chunk)return 0;
 uint64_t entry=chunk+(id&0x1fffffffu);
 if(entry>r->l->arena_size-12 || !get(r,entry+3,&flags,1))return 0;unsigned width=(flags&0x40)?2:1;
 for(unsigned i=0;i+1<cap;i++) {uint16_t c=0;if(!get(r,entry+12+(uint64_t)i*width,&c,width) || c>127)return 0;if(c && (c<32 || c==34 || c==92))return 0;out[i]=(char)c;if(!c)return i>0;}
 return 0;
}
static int class_type(Reader *r,uint64_t cls,char *type){
 uint64_t meta=0,self=0;char metaname[32];
 if(!cls || cls>r->l->arena_size-0x60 || !q(r,cls+0x58,&meta) || !meta || meta>r->l->arena_size-0x60 || !q(r,meta+0x58,&self) || self!=meta)return 0;
 if(!name(r,meta,metaname,sizeof metaname)||strcmp(metaname,"Class"))return 0;
 return name(r,cls,type,96);
}
static int typed(Reader *r,uint64_t obj,char *type){
 uint64_t cls=0;
 if(!obj || obj>r->l->arena_size-0x60 || !q(r,obj+0x58,&cls))return 0;
 for(unsigned i=0;i<r->types;i++)if(r->memo[i].cls==cls){strcpy(type,r->memo[i].type);return 1;}
 if(!class_type(r,cls,type))return 0;
 if(r->types<64){r->memo[r->types].cls=cls;strcpy(r->memo[r->types++].type,type);}
 return 1;
}
static int types_stable(Reader *r){
 for(unsigned i=0;i<r->types;i++){
  char type[96];if(!class_type(r,r->memo[i].cls,type)||strcmp(type,r->memo[i].type))return 0;
 }
 return 1;
}
LiftCalWitness lift_cal_witness(LiftCalRead fn,void *arg,const LiftCalLayout *l){
 LiftCalWitness w={0};Reader r={.read=fn,.arg=arg,.l=l,.w=&w};strcpy(w.reason,"layout_or_read_invalid");
 if(!fn || !l || l->arena_size<0x100 || l->arena_size>UINT32_MAX || l->image_size<64 || l->image_size>=l->arena_size || !l->names || l->names>l->image_size-64 || l->world_slot>l->image_size-8 || l->engine_slot>l->image_size-8)return w;
 if(!q(&r,l->world_slot,&w.world)||!q(&r,l->engine_slot,&w.engine)||!w.world||!w.engine)return w;
 if(!typed(&r,w.world,w.world_type)||!typed(&r,w.engine,w.engine_type)||!name(&r,w.world,w.world_name,sizeof w.world_name))return w;
 /* Typed identity, deliberately NOT scene/save readiness. Full restoration needs
  * reflected save/map/controller/pawn/transform validation after calibration. */
 uint64_t again_world=0,again_engine=0;
 if(!q(&r,l->world_slot,&again_world)||!q(&r,l->engine_slot,&again_engine)||again_world!=w.world||again_engine!=w.engine){strcpy(w.reason,"changed_during_snapshot");return w;}
 if(!types_stable(&r)){strcpy(w.reason,"changed_during_snapshot");return w;}
 w.valid=1;strcpy(w.reason,"typed_identity_only_not_scene_ready");return w;
}
/* Metadata header candidates corroborated by current guest accessors in
 * scripts/t2734/layout.py, then validated against live Class/property metadata.
 * No gameplay property offsets or historical saved-transform offset are used. */
static int field(Reader *r,uint64_t obj,const char *wanted,const char *kind,unsigned size,uint32_t *offset){
 LiftCalPawnDiagnostic *d=r->diag;
#define BAD(why) do{if(d&&!d->reason[0])strcpy(d->reason,why);return 0;}while(0)
 uint64_t cls=0,classes[16];uint32_t total=0;
 if(!q(r,obj+0x58,&cls))BAD("object_class_read");if(d)d->object_class=cls;
 if(!get(r,cls+0x80,&total,4)||!total||total>1048576)BAD("class_extent");if(d)d->total=total;
 for(unsigned depth=0;cls&&depth<16;depth++){
  if(d){d->declaring_class=cls;d->depth=depth;}
  char type[96];for(unsigned i=0;i<depth;i++)if(classes[i]==cls)BAD("class_cycle");classes[depth]=cls;
  if(!typed(r,cls,type)||strcmp(type,"Class"))BAD("class_type");
  uint64_t p=0,seen[256];if(!q(r,cls+0x78,&p))BAD("metadata_read_or_walk_limit");
  for(unsigned i=0;p&&i<256;i++){
   uint64_t owner=0;char nm[96];for(unsigned j=0;j<i;j++)if(seen[j]==p)BAD("property_cycle");seen[i]=p;
   if(d){d->property=p;d->property_name[0]=d->property_type[0]=0;d->owner=0;}
   if(!name(r,p,nm,sizeof nm))BAD("property_name_read");if(d)strcpy(d->property_name,nm);
   if(!typed(r,p,type))BAD("property_type_read");if(d)strcpy(d->property_type,type);
   if(!q(r,p+0x48,&owner))BAD("property_owner_read");if(d)d->owner=owner;
   if(owner!=cls)BAD("property_owner");
   if(!strcmp(nm,wanted)){
    uint32_t off=0,bytes=0,dim=0;
    if(kind&&strcmp(type,kind))BAD("property_type");
    if(!get(r,p+0x8c,&off,4)||!get(r,p+0x7c,&bytes,4)||!get(r,p+0x78,&dim,4))BAD("property_layout_read");
    if(d){d->offset=off;d->bytes=bytes;d->dimension=dim;}
    if(dim!=1||(size&&bytes!=size))BAD("property_shape");
    if(!off||off>total||(size?size:bytes)>total-off)BAD("property_offset");
    *offset=off;return 1;
   }
   if(!q(r,p+0x70,&p))BAD("metadata_read_or_walk_limit");
  }
  if(p)BAD("metadata_read_or_walk_limit");
  if(!q(r,cls+0x68,&cls))BAD("metadata_read_or_walk_limit");
 }
 BAD("metadata_read_or_walk_limit");
#undef BAD
}
static int pawn_field(Reader *r,uint64_t obj,uint32_t *offset,LiftCalPawnDiagnostic *diag){r->diag=diag;int ok=field(r,obj,"Pawn","ObjectProperty",8,offset);r->diag=0;return ok;}
int lift_cal_pawn_diagnostic_json(char *out,size_t cap,const LiftCalPawnDiagnostic *d){
 return snprintf(out,cap,"{\"reason\":\"%s\",\"object_class\":%llu,\"declaring_class\":%llu,\"depth\":%u,\"property\":%llu,\"owner\":%llu,\"property_name\":\"%s\",\"property_type\":\"%s\",\"total\":%u,\"offset\":%u,\"bytes\":%u,\"dimension\":%u}",d->reason,(unsigned long long)d->object_class,(unsigned long long)d->declaring_class,d->depth,(unsigned long long)d->property,(unsigned long long)d->owner,d->property_name,d->property_type,d->total,d->offset,d->bytes,d->dimension);
}
static int point_package(Reader *r,uint64_t world,char *out){
 uint64_t seen[16],p=world;
 for(unsigned i=0;i<16;i++){
  uint64_t outer=0;char type[96];for(unsigned j=0;j<i;j++)if(seen[j]==p)return 0;seen[i]=p;
  if(!typed(r,p,type)||!q(r,p+0x48,&outer))return 0;
  if(!outer)return !strcmp(type,"Package")&&name(r,p,out,96);
  p=outer;
 }
 return 0;
}
static int map_name(Reader *r,uint64_t save,char *out){
 uint32_t off=0,n=0,cap=0;uint64_t text=0;
 if(!field(r,save,"m_sMapName","StrProperty",16,&off)||!q(r,save+off,&text)||!get(r,save+off+8,&n,4)||!get(r,save+off+12,&cap,4)||n<2||n>96||cap<n||cap>4096)return 0;
 for(unsigned i=0;i<n;i++){
  uint16_t c=0;if(!get(r,text+2ull*i,&c,2))return 0;
  if(i==n-1){if(c)return 0;out[i]=0;return 1;}
  if(c<32||c>126||c==34||c==92)return 0;out[i]=(char)c;
 }
 return 0;
}
LiftCalPoint lift_cal_point(LiftCalRead fn,void *arg,const LiftCalLayout *l){
 LiftCalPoint p={0};p.identity=lift_cal_witness(fn,arg,l);
 const char *errors[]={"world_type_or_identity_invalid","outer_package_invalid","save_or_reflected_map_missing","level_actor_list_or_unique_controller_invalid","pawn_type_or_reciprocal_link_invalid","reflected_transform_invalid","source_transform_layout_unaccredited"};
 for(unsigned i=0;i<7;i++)strcpy(p.errors[i],errors[i]);
 if(!p.identity.valid||strcmp(p.identity.world_type,"World")||strcmp(p.identity.engine_type,"SFXEngine")){strcpy(p.pawn_diagnostic.reason,"world_identity_invalid");return p;}
 Reader r={.read=fn,.arg=arg,.l=l,.w=&p.identity};p.found=CAL_WORLD;p.errors[0][0]=0;
 if(point_package(&r,p.identity.world,p.package)){p.found|=CAL_PACKAGE;p.errors[1][0]=0;}
 /* Find save object by live type in a bounded engine header range; never use
  * the historical engine+0x1f0 or saved-transform+0x500 offsets. */
 unsigned saves=0;uint64_t save_slot=0;char type[96];
 for(unsigned off=0x60;off<0x400;off+=8){
  uint64_t v=0;if(!q(&r,p.identity.engine+off,&v))break;
  if(v&&typed(&r,v,type)&&!strcmp(type,"SFXSaveGame")){p.save=v;save_slot=p.identity.engine+off;saves++;}
 }
 if(saves==1&&map_name(&r,p.save,p.map)){p.found|=CAL_MAP;p.errors[2][0]=0;}
 uint32_t cap=0;unsigned controllers=0,enumerated=0;
 /* Current guest anchor: world -> +0x90 -> level -> +0x68 -> actor pointer.
  * Count/capacity TArray header additionally requires live Level + typed actors. */
 if(q(&r,p.identity.world+0x90,&p.level)&&typed(&r,p.level,type)&&!strcmp(type,"Level")&&q(&r,p.level+0x68,&p.actors)&&get(&r,p.level+0x70,&p.actor_count,4)&&get(&r,p.level+0x74,&cap,4)&&p.actor_count&&p.actor_count<=4096&&cap>=p.actor_count&&cap<=4096){
  for(unsigned i=0;i<p.actor_count;i++){
   uint64_t a=0;if(!q(&r,p.actors+8ull*i,&a))break;
   if(a){if(!typed(&r,a,type))break;if(!strcmp(type,"BioPlayerController")){p.controller=a;controllers++;strcpy(p.controller_type,type);}}
   enumerated++;
  }
  if(enumerated==p.actor_count&&controllers==1&&p.identity.reads<LIFT_CAL_READS){p.found|=CAL_CONTROLLER;p.errors[3][0]=0;}
 }
 uint64_t reciprocal=0;
 if((p.found&CAL_CONTROLLER)&&pawn_field(&r,p.controller,&p.pawn_offset,&p.pawn_diagnostic)&&q(&r,p.controller+p.pawn_offset,&p.pawn)&&typed(&r,p.pawn,p.pawn_type)&&!strcmp(p.pawn_type,"SFXPawn_Player")&&field(&r,p.pawn,"Controller","ObjectProperty",8,&p.controller_offset)&&q(&r,p.pawn+p.controller_offset,&reciprocal)&&reciprocal==p.controller){
  p.found|=CAL_PAWN;p.errors[4][0]=0;
  if(field(&r,p.pawn,"Location","StructProperty",12,&p.location_offset)&&field(&r,p.pawn,"Rotation","StructProperty",12,&p.rotation_offset)&&get(&r,p.pawn+p.location_offset,p.transform,12)&&get(&r,p.pawn+p.rotation_offset,p.transform+12,12)){
   float xyz[3];memcpy(xyz,p.transform,12);
   if(isfinite(xyz[0])&&isfinite(xyz[1])&&isfinite(xyz[2])){p.found|=CAL_TRANSFORM;p.errors[5][0]=0;}
  }
 }
 if(!(p.found&CAL_PAWN)&&!p.pawn_diagnostic.reason[0])strcpy(p.pawn_diagnostic.reason,(p.found&CAL_CONTROLLER)?"pawn_value_type_or_reciprocal":"controller_unavailable");
 /* Recheck roots, array header and all extracted relationships/transform at
  * end. Equality across this bounded read is not an atomic or continuous view. */
 uint64_t world=0,engine=0,level=0,actors=0,pawn=0,controller=0,save=0;uint32_t count=0;unsigned char transform[24];
 int stable=q(&r,l->world_slot,&world)&&q(&r,l->engine_slot,&engine)&&world==p.identity.world&&engine==p.identity.engine;
 if(p.found&CAL_MAP){char map[96];stable=stable&&q(&r,save_slot,&save)&&save==p.save&&map_name(&r,save,map)&&!strcmp(map,p.map);}
 if(p.found&CAL_CONTROLLER)stable=stable&&q(&r,world+0x90,&level)&&level==p.level&&q(&r,level+0x68,&actors)&&actors==p.actors&&get(&r,level+0x70,&count,4)&&count==p.actor_count;
 if(p.found&CAL_PAWN)stable=stable&&q(&r,p.controller+p.pawn_offset,&pawn)&&pawn==p.pawn&&q(&r,p.pawn+p.controller_offset,&controller)&&controller==p.controller;
 if(p.found&CAL_TRANSFORM)stable=stable&&get(&r,p.pawn+p.location_offset,transform,12)&&get(&r,p.pawn+p.rotation_offset,transform+12,12)&&!memcmp(transform,p.transform,24);
 stable=stable&&types_stable(&r);
 int budget=p.identity.reads>=LIFT_CAL_READS||p.identity.bytes>=LIFT_CAL_BYTES;
 if(!stable||budget){p.found=0;for(unsigned i=0;i<7;i++)strcpy(p.errors[i],budget?"read_budget_exhausted":"changed_during_snapshot");}
 return p;
}

/* T3170: use only current validated reflection; a save map is not a loaded map. */
static int derived(Reader* r,uint64_t obj,const char* expected){
 uint64_t cls=0,seen[16];if(!q(r,obj+0x58,&cls))return -1;
 for(unsigned i=0;cls&&i<16;i++){char type[96];for(unsigned j=0;j<i;j++)if(seen[j]==cls)return -1;seen[i]=cls;if(!class_type(r,cls,type))return -1;if(!strcmp(type,expected))return 1;if(!q(r,cls+0x68,&cls))return -1;}return cls?-1:0;
}
LiftSceneWitness lift_cal_scene(LiftCalRead fn,void* arg,const LiftCalLayout* l){
 LiftSceneWitness s={0};s.point=lift_cal_point(fn,arg,l);Reader r={.read=fn,.arg=arg,.l=l,.w=&s.point.identity};strcpy(s.world_info_reason,"world_or_level_unavailable");
 const char* names[]={"bBegunPlay","bWorldStartup","TimeSeconds","bIgnoreMoveInput","bIgnoreLookInput","PlayerInput"};
 for(unsigned i=0;i<LIFT_SCENE_PROPERTIES;i++){strcpy(s.properties[i].requested_name,names[i]);strcpy(s.properties[i].reason,"object_unavailable");}
 if(!(s.point.found&CAL_WORLD))return s;
 uint64_t obj=s.point.identity.world,seen[16];
 for(unsigned i=0;obj&&i<16;i++){char type[96];uint64_t outer=0;int cycle=0;for(unsigned j=0;j<i;j++)if(seen[j]==obj)cycle=1;if(cycle||!typed(&r,obj,type)||!q(&r,obj+0x48,&outer))break;seen[i]=obj;if(!outer){if(!strcmp(type,"Package"))s.package_object=obj;break;}obj=outer;}
 unsigned found=0,enumerated=0;
 uint32_t actor_capacity=0;char level_type[96];
 if(s.point.level&&typed(&r,s.point.level,level_type)&&!strcmp(level_type,"Level")&&s.point.actors&&get(&r,s.point.level+0x74,&actor_capacity,4)&&s.point.actor_count<=4096&&actor_capacity>=s.point.actor_count&&actor_capacity<=4096){
  strcpy(s.world_info_reason,"unique_typed_WorldInfo_not_found");
  for(unsigned i=0;i<s.point.actor_count;i++){uint64_t actor=0;if(!q(&r,s.point.actors+8ull*i,&actor))break;if(actor){int is=derived(&r,actor,"WorldInfo");if(is<0)break;if(is==1){++found;s.world_info=actor;if(!typed(&r,actor,s.world_info_type))break;}}enumerated++;}
  if(found==1&&enumerated==s.point.actor_count)s.world_info_reason[0]=0;else s.world_info=0;
 }
 for(unsigned i=0;i<LIFT_SCENE_PROPERTIES;i++){
  LiftSceneProperty* p=&s.properties[i];p->object=i<3?s.world_info:((s.point.found&CAL_CONTROLLER)?s.point.controller:0);if(!p->object)continue;
  uint32_t off=0;r.diag=&p->metadata;
  if(!field(&r,p->object,names[i],0,0,&off)){strcpy(p->reason,p->metadata.reason[0]?p->metadata.reason:"metadata_rejected");r.diag=0;continue;}r.diag=0;
  const char* t=p->metadata.property_type;unsigned n=p->metadata.bytes;
  if(!((!strcmp(t,"IntProperty")&&n==4)||(!strcmp(t,"FloatProperty")&&n==4)||(!strcmp(t,"ByteProperty")&&n==1)||(!strcmp(t,"ObjectProperty")&&n==8))){strcpy(p->reason,!strcmp(t,"BoolProperty")?"bool_mask_representation_unaccredited":"value_representation_unaccredited");continue;}
  if(!get(&r,p->object+off,p->raw,n)){strcpy(p->reason,"value_read_failed");continue;}
  unsigned char again[16];if(!get(&r,p->object+off,again,n)||memcmp(again,p->raw,n)){strcpy(p->reason,"value_changed_during_snapshot");continue;}
  p->valid=1;strcpy(p->reason,"typed_raw_LE_value_only_no_ready_semantics");
 }
 uint64_t world=0,engine=0,level=0,actors=0,pawn=0,controller=0;uint32_t count=0;
 char package_again[96];
 int stable=(!(s.point.found&CAL_PACKAGE)||(point_package(&r,s.point.identity.world,package_again)&&!strcmp(package_again,s.point.package)))&&q(&r,l->world_slot,&world)&&world==s.point.identity.world&&q(&r,l->engine_slot,&engine)&&engine==s.point.identity.engine;
 if(s.point.level)stable=stable&&q(&r,world+0x90,&level)&&level==s.point.level&&q(&r,level+0x68,&actors)&&actors==s.point.actors&&get(&r,level+0x70,&count,4)&&count==s.point.actor_count;
 if(s.point.found&CAL_PAWN)stable=stable&&q(&r,s.point.controller+s.point.pawn_offset,&pawn)&&pawn==s.point.pawn&&q(&r,pawn+s.point.controller_offset,&controller)&&controller==s.point.controller;
 stable=stable&&(!s.world_info||derived(&r,s.world_info,"WorldInfo")==1)&&types_stable(&r)&&r.w->reads<LIFT_CAL_READS&&r.w->bytes<LIFT_CAL_BYTES;
 if(!stable){s.point.found=0;s.world_info=0;strcpy(s.world_info_reason,"changed_or_budget_exhausted");for(unsigned i=0;i<LIFT_SCENE_PROPERTIES;i++){s.properties[i].valid=0;strcpy(s.properties[i].reason,"changed_or_budget_exhausted");}}
 const unsigned required=CAL_WORLD|CAL_PACKAGE|CAL_CONTROLLER|CAL_PAWN;
 s.valid=stable&&(s.point.found&required)==required&&s.package_object&&s.world_info;return s;
}
int lift_scene_json(char* out,size_t cap,const LiftSceneWitness* s){
 const LiftCalPoint* p=&s->point;size_t used=0;int n=snprintf(out,cap,"{\"valid\":%u,\"world\":%llu,\"world_type\":\"%s\",\"world_name\":\"%s\",\"package_object\":%llu,\"loaded_world_package\":\"%s\",\"save_map_observation\":\"%s\",\"save_map_is_loaded_map_proof\":false,\"level\":%llu,\"world_info\":%llu,\"world_info_type\":\"%s\",\"world_info_reason\":\"%s\",\"controller\":%llu,\"pawn\":%llu,\"controller_pawn_offset\":%u,\"pawn_controller_offset\":%u,\"reciprocal\":%s,\"reads\":%u,\"bytes\":%u,\"point_found\":%u,\"identity_reason\":\"%s\",\"rejections\":[",s->valid,(unsigned long long)p->identity.world,p->identity.world_type,p->identity.world_name,(unsigned long long)s->package_object,p->package,p->map,(unsigned long long)p->level,(unsigned long long)s->world_info,s->world_info_type,s->world_info_reason,(unsigned long long)p->controller,(unsigned long long)p->pawn,p->pawn_offset,p->controller_offset,(p->found&CAL_PAWN)?"true":"false",p->identity.reads,p->identity.bytes,p->found,p->identity.reason);
 if(n<0||(size_t)n>=cap)return -1;used=(size_t)n;
 for(unsigned i=0;i<7;i++){n=snprintf(out+used,cap-used,"%s\"%s\"",i?",":"",p->errors[i]);if(n<0||(size_t)n>=cap-used)return -1;used+=(size_t)n;}
 n=snprintf(out+used,cap-used,"],\"properties\":[");if(n<0||(size_t)n>=cap-used)return -1;used+=(size_t)n;
 for(unsigned i=0;i<LIFT_SCENE_PROPERTIES;i++){const LiftSceneProperty* v=&s->properties[i];char metadata[1024],raw[33]={0};lift_cal_pawn_diagnostic_json(metadata,sizeof metadata,&v->metadata);if(v->valid)for(unsigned j=0;j<v->metadata.bytes&&j<16;j++)snprintf(raw+2*j,3,"%02x",v->raw[j]);n=snprintf(out+used,cap-used,"%s{\"requested_name\":\"%s\",\"object\":%llu,\"valid\":%u,\"reason\":\"%s\",\"raw_LE_hex\":\"%s\",\"metadata\":%s}",i?",":"",v->requested_name,(unsigned long long)v->object,v->valid,v->reason,raw,metadata);if(n<0||(size_t)n>=cap-used)return -1;used+=(size_t)n;}
 n=snprintf(out+used,cap-used,"],\"scene_ready\":null}");return n<0||(size_t)n>=cap-used?-1:(int)(used+(size_t)n);
}
int lift_cal_world_package(LiftCalRead fn,void* arg,const LiftCalLayout* l,char* out,size_t cap){
 if(!out||!cap)return 0;
 out[0]=0;
 LiftCalWitness w=lift_cal_witness(fn,arg,l);
 if(!w.valid||strcmp(w.world_type,"World")||strcmp(w.engine_type,"SFXEngine"))return 0;
 Reader r={.read=fn,.arg=arg,.l=l,.w=&w};
 char pkg[96]={0};
 if(!point_package(&r,w.world,pkg))return 0;
 uint64_t world=0,engine=0;
 if(!q(&r,l->world_slot,&world)||!q(&r,l->engine_slot,&engine)||world!=w.world||engine!=w.engine||!types_stable(&r))return 0;
 snprintf(out,cap,"%s",pkg);
 return 1;
}
