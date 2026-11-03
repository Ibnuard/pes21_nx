/* Include after the compact-pitch ABI guards. Native player/net collisions run
 * first; the ball's own setter invalidates its predicted path before the next
 * UpdateFuturePositionAll / UpdateSnapShot. No rule or last-touch data changes. */
#include "mini_soccer_fence.h"
static void (*mini_fence_original)(void *);
static void *(*mini_fence_registry)(void);
static void (*mini_fence_set_ball)(void *, const MiniSoccerVector *,
    const MiniSoccerVector *, const MiniSoccerVector *);

static void mini_fence_after_collision(void *ball) {
  mini_fence_original(ball);
  if (!mini_soccer_active() || !ball || !mini_fence_registry ||
      !mini_fence_set_ball || mini_soccer_pitch_runtime_status() != 1) return;
  const uint8_t *registry = mini_fence_registry();
  const uint8_t *match = NULL;
  if (registry) memcpy(&match, registry + 0x4f0u, sizeof(match));
  /* BallControl::Main updates simulation in these three states. Recorded
   * replay, demos and attached/held balls retain their native path. */
  if (!match || match[0x1194u] < 20u || match[0x1194u] > 22u ||
      ((const uint8_t *)ball)[0x293u]) return;
  MiniSoccerVector previous, position, velocity, spin;
  memcpy(&previous, (uint8_t *)ball + 4u, sizeof(previous));
  memcpy(&position, (uint8_t *)ball + 0x64u, sizeof(position));
  memcpy(&velocity, (uint8_t *)ball + 0x70u, sizeof(velocity));
  memcpy(&spin, (uint8_t *)ball + 0x7cu, sizeof(spin));
  if (mini_fence_finite(spin) && mini_soccer_fence_bounce(previous, &position, &velocity))
    mini_fence_set_ball(ball, &position, &velocity, &spin);
}

#ifndef PESNX_MINI_FENCE_HOST_TEST
static void mini_soccer_fence_install(so_module *module) {
  mini_soccer_set_capability(MINI_SOCCER_CAP_FENCE, 0);
  if (!module || !module->load_base || !module->load_virtbase) return;
  static const struct { const char *name; uint32_t size, hash; } guards[] = {
    {"_ZN5match4Ball18ExecAfterCollisionEv", 7472u, 0x735e0f37u},
    {"_ZN5match4Ball15SetPosWithSpeedERKN4math7Vector3ES4_S4_", 164u, 0xe7610f3bu},
    {"_ZN5match8registry14GlobalRegistry19GetInstanceForRetryEv", 16u, 0xe64bd888u},
    {"_ZN5match4Ball7PreExecEv", 32u, 0x4e8c2779u},
    {"_ZN5match11BallControl18ExecAfterCollisionEv", 16u, 0x5fef955eu},
    {"_ZN5match11BallControl4MainEPKN5cobra4game7ContextE", 472u, 0xad4c153cu},
    {"_ZN5match11BallControl10UpdateBallEv", 760u, 0x6bb99cbcu},
  };
  uintptr_t entries[sizeof(guards) / sizeof(guards[0])];
  for (unsigned i = 0; i < sizeof(guards) / sizeof(guards[0]); ++i) {
    entries[i] = mini_pitch_guard_symbol(module, guards[i].name, guards[i].size, guards[i].hash);
    if (!entries[i]) goto unavailable;
  }
  if (!mini_pitch_guard_bytes(module, 0x386ebc0u, 16u, 0xcc3db52du)) goto unavailable;
  mini_fence_original = (void *)entries[0];
  mini_fence_set_ball = (void *)entries[1];
  mini_fence_registry = (void *)entries[2];
  hook_arm64((uintptr_t)module->load_base + 0x386ebc0u,
             (uintptr_t)mini_fence_after_collision);
  mini_soccer_set_capability(MINI_SOCCER_CAP_FENCE, 1);
  scene_runtime_note("mini soccer fence", "Physical rebound outside pitch; native out and corner rules retained");
  return;
unavailable:
  scene_runtime_note("mini soccer fence", "Native ball contract mismatch; experiment disabled");
}
#endif
