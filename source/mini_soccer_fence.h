#ifndef FNX_MINI_SOCCER_FENCE_H
#define FNX_MINI_SOCCER_FENCE_H
#include "mini_soccer_geometry.h"
#include <math.h>

/* Native Ball radius, in FOX metres. The arena's fences are outside the
 * playing surface: a rebound never moves the rule boundary to the fence. */
#define MINI_SOCCER_BALL_RADIUS_M 0.1086859330534935f
static inline int mini_fence_finite(MiniSoccerVector v) {
  return isfinite(v.x) && isfinite(v.y) && isfinite(v.z);
}
typedef struct { float time, normal; } MiniFenceContact;

static inline MiniFenceContact mini_fence_contact(float start, float end,
    float velocity, float lateral_start, float lateral_end,
    float height_start, float height_end, float plane, float span, int gate) {
  MiniFenceContact miss = {2.0f, 0.0f};
  const float normal = start >= plane ? 1.0f : -1.0f;
  const float step = end - start;
  if (!(step * normal < -0.000001f && velocity * normal < 0.0f)) return miss;
  const float target = plane + normal * MINI_SOCCER_BALL_RADIUS_M;
  float time = (target - start) / step;
  if (time < 0.0f && fabsf(start - plane) <= MINI_SOCCER_BALL_RADIUS_M)
    time = 0.0f; /* Resolve a shallow contact, never an arbitrary teleport. */
  if (!(time >= 0.0f && time <= 1.0f)) return miss;
  const float lateral = lateral_start + (lateral_end - lateral_start) * time;
  const float height = height_start + (height_end - height_start) * time;
  if (!(fabsf(lateral) <= span + MINI_SOCCER_BALL_RADIUS_M &&
        height >= -MINI_SOCCER_BALL_RADIUS_M &&
        height <= MINI_SOCCER_FENCE_HEIGHT_M + MINI_SOCCER_BALL_RADIUS_M)) return miss;
  if (gate && fabsf(lateral) < MINI_SOCCER_FENCE_GATE_HALF_WIDTH_M - MINI_SOCCER_BALL_RADIUS_M)
    return miss;
  return (MiniFenceContact){time, normal};
}

/* Swept sphere against finite, two-sided fence panels. Stop at first contact
 * rather than spending the remaining frame moving back toward the pitch:
 * native out detection must still observe the crossing on a very fast shot.
 * No state persists between balls, matches, replays or restarts. */
static inline unsigned mini_soccer_fence_bounce(MiniSoccerVector previous,
    MiniSoccerVector *position, MiniSoccerVector *velocity) {
  if (!position || !velocity || !mini_fence_finite(previous) ||
      !mini_fence_finite(*position) || !mini_fence_finite(*velocity)) return 0;
  const float length = MINI_SOCCER_HALF_LENGTH_M + MINI_SOCCER_FENCE_APRON_M;
  const float width = MINI_SOCCER_HALF_WIDTH_M + MINI_SOCCER_FENCE_APRON_M;
  MiniFenceContact contacts[4];
  for (unsigned i = 0; i < 2; ++i) {
    const float sign = i ? 1.0f : -1.0f;
    contacts[i] = mini_fence_contact(previous.x, position->x, velocity->x,
        previous.z, position->z, previous.y, position->y, sign * length, width, 0);
    /* Source FBX -Y maps to UE +Y / FOX +Z: this is the access gate. */
    contacts[i + 2] = mini_fence_contact(previous.z, position->z, velocity->z,
        previous.x, position->x, previous.y, position->y, sign * width, length, i == 1u);
  }
  float time = 2.0f;
  for (unsigned i = 0; i < 4; ++i)
    if (contacts[i].time < time) time = contacts[i].time;
  if (time > 1.0f) return 0;
  float nx = 0.0f, nz = 0.0f;
  for (unsigned i = 0; i < 4; ++i) {
    if (fabsf(contacts[i].time - time) > 0.0001f) continue;
    if (i < 2) nx = contacts[i].normal;
    else nz = contacts[i].normal;
  }
  position->x = previous.x + (position->x - previous.x) * time + nx * 0.002f;
  position->y = previous.y + (position->y - previous.y) * time;
  position->z = previous.z + (position->z - previous.z) * time + nz * 0.002f;
  velocity->x *= nx ? -0.68f : 0.96f;
  velocity->z *= nz ? -0.68f : 0.96f;
  velocity->y *= 0.96f;
  return (nx ? 1u : 0u) | (nz ? 2u : 0u);
}
#endif
