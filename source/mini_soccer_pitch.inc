/* Native compact-pitch adapter. Include in ue4_hooks.c after Ue4Array and
 * so_util.h. Only the experimental build installs these hooks. */
#include "mini_soccer_geometry.h"
#include <math.h>

static uint32_t mini_pitch_ready_bits, mini_pitch_failed;
int mini_soccer_pitch_runtime_status(void) {
  if (__atomic_load_n(&mini_pitch_failed, __ATOMIC_ACQUIRE)) return -1;
  return __atomic_load_n(&mini_pitch_ready_bits, __ATOMIC_ACQUIRE) == 15u;
}
void mini_soccer_pitch_reset_scene(void) {
  __atomic_store_n(&mini_pitch_ready_bits, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&mini_pitch_failed, 0, __ATOMIC_RELEASE);
}

#if PES_MINI_SOCCER_EXPERIMENT
static int mini_pitch_installed;
static void (*mini_pitch_general_original)(void *);
static void (*mini_pitch_field_ctor)(void *);
static void (*mini_pitch_write_lock)(void *, void **);
static void (*mini_pitch_write_unlock)(void *);
static void (*mini_pitch_goal_original)(void *, void *, uint32_t, uint32_t,
                                       int32_t, uint64_t, uint32_t);
static void (*mini_pitch_collision_matrix)(void *, const float *);
static void (*mini_pitch_net_vertex_original)(void *, float, float, float, float, float);
static void (*mini_pitch_rope_vertex_original)(void *, float, float, float, float, float);
static void (*mini_pitch_impulse_original)(void *, uint32_t,
    const MiniSoccerVector *, float, int);
static float (*mini_pitch_camera_original[8])(void);
static uint32_t (*mini_pitch_camera_area_original)(const MiniSoccerVector *);
static void *(*mini_pitch_actor_class)(void);
static void *(*mini_pitch_component_class)(void);
static void (*mini_pitch_get_actors)(const void *, void *, Ue4Array *);
static void (*mini_pitch_name)(const void *, Ue4Array *);
static void (*mini_pitch_free)(void *);
static void (*mini_pitch_weak_assign)(void *, const void *);
static void *(*mini_pitch_weak_get)(const void *);
static MiniSoccerVector (*mini_pitch_location)(const void *);
static MiniSoccerVector (*mini_pitch_scale)(const void *);
static int (*mini_pitch_set_location)(void *, const MiniSoccerVector *, int, void *, int);
static void (*mini_pitch_set_scale)(void *, MiniSoccerVector);
static void (*mini_pitch_set_mobility)(void *, uint32_t);
static void (*mini_pitch_reregister_begin)(void *, void *);
static void (*mini_pitch_reregister_end)(void *);
static void **mini_pitch_world;

static void mini_pitch_fail(const char *reason) {
  if (!mini_soccer_active()) return;
  __atomic_store_n(&mini_pitch_failed, 1, __ATOMIC_RELEASE);
  scene_runtime_note("mini soccer geometry", reason);
}

static void mini_pitch_general(void *listener) {
  mini_pitch_general_original(listener);
  if (!listener || !((const uint8_t *)listener)[0x1b530]) {
    mini_pitch_fail("FieldInfo registry not registered"); return;
  }
  void *base = (uint8_t *)listener + 0x1b538, *field = NULL;
  mini_pitch_write_lock(base, &field);
  if (!field) { mini_pitch_fail("FieldInfo writer unavailable"); return; }
  /* Reinitialize instead of multiplying a prior match's dimensions. This
   * also restores native dimensions when returning to an ordinary mode. */
  mini_pitch_field_ctor(field);
  if (mini_soccer_active()) mini_soccer_scale_field(field);
  mini_pitch_write_unlock(base);
  if (mini_soccer_active()) {
    __atomic_fetch_or(&mini_pitch_ready_bits, 1u, __ATOMIC_RELEASE);
    scene_runtime_note("mini soccer geometry", "FieldInfo applied: independent length and width");
  }
}

static void mini_pitch_goal(void *manager, void *path, uint32_t a, uint32_t b,
                            int32_t c, uint64_t d, uint32_t side) {
  mini_pitch_goal_original(manager, path, a, b, c, d, side);
  if (!mini_soccer_active()) return;
  if (!manager || side > 1u) { mini_pitch_fail("Goal side invalid"); return; }
  void **references = *(void ***)((uint8_t *)manager + 0x78);
  if (!references || !references[side]) {
    mini_pitch_fail("Goal collision reference unavailable"); return;
  }
  _Alignas(16) float matrix[16];
  memcpy(matrix, (uint8_t *)manager + 0x110, sizeof(matrix));
  mini_soccer_scale_collision(matrix);
  /* Native QueueRequestMatrix copies all 64 bytes under its mutex. It never
   * retains this stack buffer or changes the manager's shared world matrix. */
  mini_pitch_collision_matrix(references[side], matrix);
  __atomic_fetch_or(&mini_pitch_ready_bits, 2u << side, __ATOMIC_RELEASE);
}

static void mini_pitch_net_vertex(void *net, float x, float y, float z, float u, float v) {
  if (mini_soccer_active()) { x *= MINI_SOCCER_LENGTH_SCALE; y *= MINI_SOCCER_WIDTH_SCALE; }
  mini_pitch_net_vertex_original(net, x, y, z, u, v);
}
static void mini_pitch_rope_vertex(void *net, float x, float y, float z, float u, float v) {
  if (mini_soccer_active()) { x *= MINI_SOCCER_LENGTH_SCALE; y *= MINI_SOCCER_WIDTH_SCALE; }
  mini_pitch_rope_vertex_original(net, x, y, z, u, v);
}
static void mini_pitch_impulse(void *net, uint32_t state,
                               const MiniSoccerVector *position, float radius, int human) {
  if (!mini_soccer_active() || !position) {
    mini_pitch_impulse_original(net, state, position, radius, human); return;
  }
  const MiniSoccerVector mapped = mini_soccer_net_contact(*position);
  mini_pitch_impulse_original(net, state, &mapped, radius, human);
}
#define MINI_CAMERA_WRAPPER(index) \
  static float mini_pitch_camera_##index(void) { \
    float value = mini_pitch_camera_original[index](); \
    return mini_soccer_active() ? value * mini_soccer_camera_scale(index) : value; \
  }
MINI_CAMERA_WRAPPER(0) MINI_CAMERA_WRAPPER(1) MINI_CAMERA_WRAPPER(2)
MINI_CAMERA_WRAPPER(3) MINI_CAMERA_WRAPPER(4) MINI_CAMERA_WRAPPER(5)
MINI_CAMERA_WRAPPER(6) MINI_CAMERA_WRAPPER(7)
#undef MINI_CAMERA_WRAPPER
static uint32_t mini_pitch_camera_area(const MiniSoccerVector *position) {
  if (!mini_soccer_active() || !position) return mini_pitch_camera_area_original(position);
  const MiniSoccerVector mapped = mini_soccer_net_contact(*position);
  return mini_pitch_camera_area_original(&mapped);
}

/* Baselines survive repeated callbacks through checked UE weak references.
 * UObject addresses are never retained. New scenes can reclaim dead slots. */
typedef struct {
  uint64_t weak;
  MiniSoccerVector location, scale;
} MiniPitchActorBaseline;
static MiniPitchActorBaseline mini_pitch_baselines[64];

static int mini_pitch_mesh_name(void *mesh, char out[96]) {
  Ue4Array value = {0};
  mini_pitch_name((uint8_t *)mesh + 0x18, &value);
  int valid = value.data && value.num > 0 && value.num <= 96 && value.max >= value.num;
  if (valid) {
    const uint16_t *wide = value.data;
    for (int32_t i = 0; i < value.num; ++i) {
      if (wide[i] > 127) { valid = 0; break; }
      out[i] = (char)wide[i];
    }
    out[value.num - 1] = 0;
  }
  if (value.data) mini_pitch_free(value.data);
  return valid;
}
static void *mini_pitch_mesh_component(void *actor) {
  if (!actor) return NULL;
  void *component = *(void **)((uint8_t *)actor + 0x158);
  return component && *(void **)((uint8_t *)component + 0x10) == mini_pitch_component_class()
      ? component : NULL;
}
static unsigned mini_pitch_actor_kind(void *actor) {
  void *component = mini_pitch_mesh_component(actor);
  if (!component) return 0;
  void *mesh = *(void **)((uint8_t *)component + 0x5b0);
  char name[96];
  return mesh && mini_pitch_mesh_name(mesh, name) ? mini_soccer_mesh_kind(name) : 0;
}
static int mini_pitch_vector_matches(MiniSoccerVector a, MiniSoccerVector b, float tolerance) {
  return isfinite(a.x) && isfinite(a.y) && isfinite(a.z) &&
      fabsf(a.x - b.x) <= tolerance && fabsf(a.y - b.y) <= tolerance &&
      fabsf(a.z - b.z) <= tolerance;
}
static int mini_pitch_actor_axes(const void *component) {
  const float *q = (const float *)((const uint8_t *)component + 0x190);
  if (!isfinite(q[0]) || !isfinite(q[1]) || !isfinite(q[2]) || !isfinite(q[3]) ||
      fabsf(q[0]) > 0.001f || fabsf(q[1]) > 0.001f) return -1;
  const float cosine = q[3] * q[3] - q[2] * q[2];
  const float sine = 2.0f * q[2] * q[3];
  if (fabsf(sine) < 0.001f && fabsf(fabsf(cosine) - 1.0f) < 0.001f) return 0;
  if (fabsf(cosine) < 0.001f && fabsf(fabsf(sine) - 1.0f) < 0.001f) return 1;
  return -1;
}

/* Call immediately after native AStadiumLoader::LoadedCall, even if no optional
 * stadium package is installed. Return zero means abort experimental kickoff. */
static int mini_soccer_pitch_stadium_loaded(void) {
  if (!mini_pitch_installed) return !mini_soccer_active();
  if (!mini_pitch_world || !*mini_pitch_world) {
    mini_pitch_fail("World unavailable after stadium load"); return !mini_soccer_active();
  }
  Ue4Array actors = {0};
  mini_pitch_get_actors(*mini_pitch_world, mini_pitch_actor_class(), &actors);
  if (!actors.data || actors.num <= 0 || actors.num > 4096 || actors.max < actors.num) {
    if (actors.data) mini_pitch_free(actors.data);
    mini_pitch_fail("Stadium actor inventory unavailable"); return !mini_soccer_active();
  }
  unsigned core = 0, targets = 0;
  for (int32_t i = 0; i < actors.num; ++i) {
    void *actor = ((void **)actors.data)[i];
    unsigned kind = mini_pitch_actor_kind(actor);
    core |= kind; targets += kind != 0;
    if (kind && mini_soccer_active()) {
      void *component = mini_pitch_mesh_component(actor);
      MiniSoccerVector location = mini_pitch_location(component);
      MiniSoccerVector scale = mini_pitch_scale(component);
      /* An anisotropic world stretch is representable by a UE transform only
       * for these axis-aligned actor bases. Never silently introduce shear. */
      if (mini_pitch_actor_axes(component) < 0 ||
          !isfinite(location.x) || !isfinite(location.y) || !isfinite(location.z) ||
          !isfinite(scale.x) || !isfinite(scale.y) || !isfinite(scale.z) ||
          scale.x == 0 || scale.y == 0 || scale.z == 0) {
        mini_pitch_free(actors.data);
        mini_pitch_fail("Unsupported pitch actor transform; kickoff blocked"); return 0;
      }
    }
  }
  if (mini_soccer_active() && ((core & 7u) != 7u || targets > 64u)) {
    mini_pitch_free(actors.data);
    mini_pitch_fail("Required native pitch/goals missing; kickoff blocked"); return 0;
  }
  /* Forget baselines from other worlds without dereferencing their objects. */
  for (unsigned j = 0; j < 64; ++j) {
    void *old = mini_pitch_weak_get(&mini_pitch_baselines[j].weak);
    int present = 0;
    for (int32_t i = 0; old && i < actors.num; ++i)
      if (old == ((void **)actors.data)[i]) { present = 1; break; }
    if (!present) mini_pitch_weak_assign(&mini_pitch_baselines[j].weak, NULL);
  }
  for (int32_t i = 0; i < actors.num; ++i) {
    void *actor = ((void **)actors.data)[i];
    if (!mini_pitch_actor_kind(actor)) continue;
    void *component = mini_pitch_mesh_component(actor);
    MiniPitchActorBaseline *saved = NULL, *empty = NULL;
    for (unsigned j = 0; j < 64; ++j) {
      void *old = mini_pitch_weak_get(&mini_pitch_baselines[j].weak);
      if (old == actor) { saved = &mini_pitch_baselines[j]; break; }
      if (!old && !empty) empty = &mini_pitch_baselines[j];
    }
    if (!saved) {
      if (!mini_soccer_active()) continue;
      saved = empty;
      if (!saved) { mini_pitch_fail("Actor baseline capacity exhausted"); break; }
      saved->location = mini_pitch_location(component);
      saved->scale = mini_pitch_scale(component);
      mini_pitch_weak_assign(&saved->weak, actor);
    }
    MiniSoccerVector location = saved->location, scale = saved->scale;
    if (mini_soccer_active()) {
      location = mini_soccer_scale_ue(location);
      scale = mini_soccer_scale_ue_actor(scale, (unsigned)mini_pitch_actor_axes(component));
    }
    MiniSoccerVector current_location = mini_pitch_location(component);
    MiniSoccerVector current_scale = mini_pitch_scale(component);
    if (!memcmp(&location, &current_location, sizeof(location)) &&
        !memcmp(&scale, &current_scale, sizeof(scale))) continue;
    const uint8_t mobility = ((const uint8_t *)component)[0x1cf];
    _Alignas(16) uint64_t registration[2] = {0};
    mini_pitch_reregister_begin(registration, component);
    mini_pitch_set_mobility(component, 2);
    mini_pitch_set_location(actor, &location, 0, NULL, 1);
    mini_pitch_set_scale(actor, scale);
    mini_pitch_set_mobility(component, mobility);
    mini_pitch_reregister_end(registration);
    /* Native setters can decline updates for an unsupported actor/component.
     * Only accept a transformed pitch after reading back its world transform. */
    if (!mini_pitch_vector_matches(mini_pitch_location(component), location, 0.01f) ||
        !mini_pitch_vector_matches(mini_pitch_scale(component), scale, 0.00001f)) {
      mini_pitch_fail("Native pitch transform rejected; kickoff blocked"); break;
    }
  }
  mini_pitch_free(actors.data);
  if (mini_soccer_active() && !__atomic_load_n(&mini_pitch_failed, __ATOMIC_ACQUIRE)) {
    __atomic_fetch_or(&mini_pitch_ready_bits, 8u, __ATOMIC_RELEASE);
    scene_runtime_note("mini soccer geometry", "Pitch, both goals and sideline props transformed");
  }
  return !__atomic_load_n(&mini_pitch_failed, __ATOMIC_ACQUIRE);
}

/* The generated guard list contains hashes and symbol names only, never native
 * instructions. All prerequisites are checked before any entry is changed. */
#ifndef PESNX_MINI_SOCCER_PITCH_HOST_TEST
#include "mini_soccer_pitch_install.inc"
#endif
#else
static int mini_soccer_pitch_stadium_loaded(void) { return 1; }
static void mini_soccer_pitch_install(so_module *module) {
  (void)module;
  mini_soccer_set_capability(MINI_SOCCER_CAP_PITCH, 0);
}
#endif
