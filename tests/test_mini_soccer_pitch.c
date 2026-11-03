#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define PES_MINI_SOCCER_EXPERIMENT 1
#define PESNX_MINI_SOCCER_PITCH_HOST_TEST 1
#include "../source/mini_soccer.h"
typedef struct { void *data; int32_t num, max; } Ue4Array;
static int active;
int mini_soccer_active(void) { return active; }
static void scene_runtime_note(const char *a, const char *b) { (void)a; (void)b; }
#include "../source/mini_soccer_pitch.inc"

static const float native_field[18] = {
  52.56f,34.06f,3.66f,2.44f,47.06f,9.16f,36.14f,20.12f,41.56f,
  2.5f,1.109375f,2.33984375f,51.171875f,54.3203125f,54.43359375f,.12f,.12f,9.15f
};
static float field[18], seen_matrix[16];
static unsigned general_calls, lock_calls, unlock_calls, goal_calls, registrations;
static void *expected_base, *seen_collision;
static void general(void *p) { assert(p); ++general_calls; }
static void field_ctor(void *p) { memcpy(p, native_field, sizeof(native_field)); }
static void lock_field(void *base, void **out) { assert(base == expected_base); *out=field; ++lock_calls; }
static void unlock_field(void *base) { assert(base == expected_base); ++unlock_calls; }
static void setup_goal(void *p,void *path,uint32_t a,uint32_t b,int32_t c,uint64_t d,uint32_t side) {
  assert(p && path==(void *)1 && a==2 && b==3 && c==4 && d==5 && side<2); ++goal_calls;
}
static void collision(void *p,const float *m) { seen_collision=p; memcpy(seen_matrix,m,sizeof(seen_matrix)); }
static float emitted[5];
static void vertex(void *p,float x,float y,float z,float u,float v) {
  assert(p==(void *)9); emitted[0]=x;emitted[1]=y;emitted[2]=z;emitted[3]=u;emitted[4]=v;
}
static MiniSoccerVector contact;
static void impulse(void *p,uint32_t state,const MiniSoccerVector *v,float r,int human) {
  assert(p==(void *)9 && state==1 && r==.11f && human==1); contact=*v;
}
static float camera_value(void) { return 52.6f; }
static uint32_t camera_area(const MiniSoccerVector *v) { contact=*v; return 2; }
static int near(float a,float b) { return fabsf(a-b)<.0002f; }

enum { ACTOR_COUNT=4 };
static uint8_t actor_data[ACTOR_COUNT][0x200], components[ACTOR_COUNT][0x600], meshes[ACTOR_COUNT][0x80];
static void *world=(void *)1, *actors[ACTOR_COUNT];
static unsigned actor_count=ACTOR_COUNT;
static int refuse_transform;
static const char *names[ACTOR_COUNT]={"st029_pitch_2","mobile_goal_L","mobile_goal_R","flag"};
static void *actor_class(void) { return (void *)0x101; }
static void *component_class(void) { return (void *)0x102; }
static void get_actors(const void *w,void *cls,Ue4Array *out) {
  assert(w==world && cls==actor_class());
  out->data=malloc(sizeof(actors)); memcpy(out->data,actors,sizeof(actors)); out->num=out->max=actor_count;
}
static void name_string(const void *name,Ue4Array *out) {
  const char *text=*(const char *const *)name;
  size_t length=strlen(text)+1;uint16_t *buffer=malloc(length*2);
  for(size_t i=0;i<length;++i)buffer[i]=(uint8_t)text[i];
  out->data=buffer;out->num=out->max=(int32_t)length;
}
static void weak_assign(void *weak,const void *object) {
  *(uint64_t *)weak=0;
  for(unsigned i=0;i<ACTOR_COUNT;++i)if(actors[i]==object)*(uint64_t *)weak=i+1;
}
static void *weak_get(const void *weak) {
  uint64_t id=*(const uint64_t *)weak;return id && id<=ACTOR_COUNT ? actors[id-1] : NULL;
}
static MiniSoccerVector location(const void *p) { MiniSoccerVector v;memcpy(&v,(const uint8_t *)p+0x1a0,sizeof(v));return v; }
static MiniSoccerVector scale(const void *p) { MiniSoccerVector v;memcpy(&v,(const uint8_t *)p+0x1ac,sizeof(v));return v; }
static int set_location(void *p,const MiniSoccerVector *v,int sweep,void *hit,int teleport) {
  assert(!sweep && !hit && teleport==1);if(refuse_transform)return 0;
  void *c=*(void **)((uint8_t *)p+0x158);memcpy((uint8_t *)c+0x1a0,v,sizeof(*v));return 1;
}
static void set_scale(void *p,MiniSoccerVector v) {
  if(refuse_transform)return;
  void *c=*(void **)((uint8_t *)p+0x158);memcpy((uint8_t *)c+0x1ac,&v,sizeof(v));
}
static void mobility(void *p,uint32_t value) { ((uint8_t *)p)[0x1cf]=(uint8_t)value; }
static void begin_registration(void *ctx,void *p) { assert(p);*(uint64_t *)ctx=0x1234;++registrations; }
static void end_registration(void *ctx) { assert(*(uint64_t *)ctx==0x1234); }

static void setup(void) {
  mini_pitch_general_original=general;mini_pitch_field_ctor=field_ctor;
  mini_pitch_write_lock=lock_field;mini_pitch_write_unlock=unlock_field;
  mini_pitch_goal_original=setup_goal;mini_pitch_collision_matrix=collision;
  mini_pitch_net_vertex_original=vertex;mini_pitch_rope_vertex_original=vertex;
  mini_pitch_impulse_original=impulse;
  for(unsigned i=0;i<8;++i)mini_pitch_camera_original[i]=camera_value;
  mini_pitch_camera_area_original=camera_area;
  mini_pitch_actor_class=actor_class;mini_pitch_component_class=component_class;
  mini_pitch_get_actors=get_actors;mini_pitch_name=name_string;mini_pitch_free=free;
  mini_pitch_weak_assign=weak_assign;mini_pitch_weak_get=weak_get;
  mini_pitch_location=location;mini_pitch_scale=scale;mini_pitch_set_location=set_location;
  mini_pitch_set_scale=set_scale;mini_pitch_set_mobility=mobility;
  mini_pitch_reregister_begin=begin_registration;mini_pitch_reregister_end=end_registration;
  mini_pitch_world=&world;mini_pitch_installed=1;
  for(unsigned i=0;i<ACTOR_COUNT;++i) {
    actors[i]=actor_data[i];*(void **)(actor_data[i]+0x158)=components[i];
    *(void **)(components[i]+0x10)=component_class();*(void **)(components[i]+0x5b0)=meshes[i];
    *(const char **)(meshes[i]+0x18)=names[i];
    MiniSoccerVector v={5256.f,3406.f,244.f},s={1,1,1};
    memcpy(components[i]+0x1a0,&v,sizeof(v));memcpy(components[i]+0x1ac,&s,sizeof(s));
    ((float *)(components[i]+0x190))[2]=sinf((float)i*0.7853981633974483f);
    ((float *)(components[i]+0x190))[3]=cosf((float)i*0.7853981633974483f);
    components[i][0x1cf]=(uint8_t)(i%3);
  }
}

void policy_field(float *p) { mini_soccer_scale_field(p); }
void policy_matrix(float *p) { mini_soccer_scale_collision(p); }

int main(void) {
  setup();uint8_t *listener=calloc(1,0x1b580);listener[0x1b530]=1;expected_base=listener+0x1b538;
  active=0;mini_pitch_general(listener);assert(!memcmp(field,native_field,sizeof(field)));
  active=1;mini_pitch_general(listener);float half[18];memcpy(half,field,sizeof(half));
  assert(near(field[0],MINI_SOCCER_HALF_LENGTH_M));
  assert(near(field[1],MINI_SOCCER_HALF_WIDTH_M));
  assert(fabsf(field[0]*field[1]/(native_field[0]*native_field[1])-.375f)<.000001f);
  assert(near(field[2],native_field[2]*MINI_SOCCER_V127_SCALE));
  assert(field[3]==native_field[3] && field[9]==native_field[9] && field[15]==native_field[15]);
  mini_pitch_general(listener);assert(!memcmp(field,half,sizeof(field)));
  active=0;mini_pitch_general(listener);assert(!memcmp(field,native_field,sizeof(field)));
  assert(general_calls==4 && lock_calls==4 && unlock_calls==4);
  free(listener);
  active=1;mini_soccer_pitch_reset_scene();
  _Alignas(16) uint8_t manager[0x200]={0};void *refs[2]={(void *)7,(void *)8};
  *(void ***)(manager+0x78)=refs;float *m=(float *)(manager+0x110);m[0]=m[5]=m[10]=m[15]=1;
  m[12]=2;m[13]=3;m[14]=4;
  for(unsigned side=0;side<2;++side) {
    mini_pitch_goal(manager,(void *)1,2,3,4,5,side);assert(seen_collision==refs[side]);
    assert(near(seen_matrix[0],MINI_SOCCER_LENGTH_SCALE));assert(seen_matrix[5]==1);
    assert(near(seen_matrix[10],MINI_SOCCER_WIDTH_SCALE));
    assert(near(seen_matrix[12],2*MINI_SOCCER_LENGTH_SCALE));assert(seen_matrix[13]==3);
    assert(near(seen_matrix[14],4*MINI_SOCCER_WIDTH_SCALE));
    assert(m[0]==1 && m[12]==2 && m[14]==4);
  }
  assert(goal_calls==2);
  mini_pitch_net_vertex((void *)9,5256,3406,244,.25f,.75f);
  assert(near(emitted[0],5256*MINI_SOCCER_LENGTH_SCALE) && emitted[2]==244 && emitted[3]==.25f);
  assert(near(emitted[1],3406*MINI_SOCCER_WIDTH_SCALE));
  mini_pitch_rope_vertex((void *)9,5256,3406,244,.25f,.75f);
  assert(near(emitted[0],5256*MINI_SOCCER_LENGTH_SCALE));
  assert(near(emitted[1],3406*MINI_SOCCER_WIDTH_SCALE) && emitted[2]==244);
  MiniSoccerVector v={52.56f*MINI_SOCCER_LENGTH_SCALE,2.44f,3.66f*MINI_SOCCER_WIDTH_SCALE};
  mini_pitch_impulse((void *)9,1,&v,.11f,1);assert(near(contact.x,52.56f)&&contact.y==2.44f&&near(contact.z,3.66f));
  float (*camera_wrappers[8])(void)={mini_pitch_camera_0,mini_pitch_camera_1,
    mini_pitch_camera_2,mini_pitch_camera_3,mini_pitch_camera_4,mini_pitch_camera_5,
    mini_pitch_camera_6,mini_pitch_camera_7};
  for(unsigned i=0;i<8;++i)assert(near(camera_wrappers[i](),52.6f*
    (i==0 || i==3 || i==5 ? MINI_SOCCER_LENGTH_SCALE : MINI_SOCCER_WIDTH_SCALE)));
  assert(mini_pitch_camera_area(&v)==2 && near(contact.x,52.56f));
  assert(mini_soccer_pitch_stadium_loaded());assert(registrations==4);
  for(unsigned i=0;i<ACTOR_COUNT;++i) {
    assert(near(location(components[i]).x,5256*MINI_SOCCER_LENGTH_SCALE));
    assert(near(location(components[i]).y,3406*MINI_SOCCER_WIDTH_SCALE));
    assert(near(scale(components[i]).x,i%2 ? MINI_SOCCER_WIDTH_SCALE : MINI_SOCCER_LENGTH_SCALE));
    assert(near(scale(components[i]).y,i%2 ? MINI_SOCCER_LENGTH_SCALE : MINI_SOCCER_WIDTH_SCALE));
    assert(scale(components[i]).z==1 && components[i][0x1cf]==i%3);
  }
  assert(mini_soccer_pitch_stadium_loaded());assert(registrations==4);
  active=0;assert(mini_soccer_pitch_stadium_loaded());assert(registrations==8);
  assert(location(components[0]).x==5256 && scale(components[0]).x==1);
  active=1;actor_count=2;mini_soccer_pitch_reset_scene();
  assert(!mini_soccer_pitch_stadium_loaded());assert(mini_soccer_pitch_runtime_status()==-1);
  assert(registrations==8); /* Failed preflight did not partially transform actors. */
  actor_count=4;mini_soccer_pitch_reset_scene();
  ((float *)(components[1]+0x190))[0]=.2f;
  assert(!mini_soccer_pitch_stadium_loaded() && registrations==8);
  ((float *)(components[1]+0x190))[0]=0;
  ((float *)(components[1]+0x190))[2]=sinf(0.3926990816987242f);
  ((float *)(components[1]+0x190))[3]=cosf(0.3926990816987242f);
  mini_soccer_pitch_reset_scene();
  assert(!mini_soccer_pitch_stadium_loaded() && registrations==8); /* Shear required. */
  ((float *)(components[1]+0x190))[2]=sinf(0.7853981633974483f);
  ((float *)(components[1]+0x190))[3]=cosf(0.7853981633974483f);
  mini_soccer_pitch_reset_scene();
  ((float *)(components[1]+0x1a0))[0]=NAN;
  assert(!mini_soccer_pitch_stadium_loaded() && registrations==8);
  ((float *)(components[1]+0x1a0))[0]=5256;
  mini_soccer_pitch_reset_scene();refuse_transform=1;
  assert(!mini_soccer_pitch_stadium_loaded() && registrations==9);
  assert(mini_soccer_pitch_runtime_status()==-1 && components[0][0x1cf]==0);
  puts("mini pitch: field reset, collision, net mapping, repeated scenes and rejected-geometry gates passed");
  return 0;
}
