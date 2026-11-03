#ifndef FNX_MINI_SOCCER_GEOMETRY_H
#define FNX_MINI_SOCCER_GEOMETRY_H

#include <stdint.h>
#include <string.h>

/* v127 used sqrt(1/2) on both ground axes. v128 shortens only that pitch's
 * length by 25%; width, goal opening and height retain the tested v127 size.
 * Future dimensions belong here so gameplay, collision and visuals agree. */
#define MINI_SOCCER_NATIVE_HALF_LENGTH_M 52.56f
#define MINI_SOCCER_NATIVE_HALF_WIDTH_M 34.06f
#define MINI_SOCCER_V127_SCALE 0.7071067811865475244f
#define MINI_SOCCER_HALF_LENGTH_M (MINI_SOCCER_NATIVE_HALF_LENGTH_M * MINI_SOCCER_V127_SCALE * 0.75f)
#define MINI_SOCCER_HALF_WIDTH_M (MINI_SOCCER_NATIVE_HALF_WIDTH_M * MINI_SOCCER_V127_SCALE)
#define MINI_SOCCER_LENGTH_SCALE (MINI_SOCCER_HALF_LENGTH_M / MINI_SOCCER_NATIVE_HALF_LENGTH_M)
#define MINI_SOCCER_WIDTH_SCALE (MINI_SOCCER_HALF_WIDTH_M / MINI_SOCCER_NATIVE_HALF_WIDTH_M)
#define MINI_SOCCER_GOAL_HALF_WIDTH_M (3.66f * MINI_SOCCER_WIDTH_SCALE)
#define MINI_SOCCER_GOAL_HEIGHT_M 2.44f
#define MINI_SOCCER_FENCE_APRON_M 4.5f
#define MINI_SOCCER_FENCE_HEIGHT_M 3.2f
#define MINI_SOCCER_FENCE_GATE_HALF_WIDTH_M 2.0f

typedef struct { float x, y, z; } MiniSoccerVector;

/* FieldInfo is 18 floats in the supported runtime. Apply only to a freshly
 * initialized native object, while its registry writer lock is held. */
static inline void mini_soccer_scale_field(float field[18]) {
  static const uint8_t longitudinal[] = {0, 4, 6, 8, 12, 13, 14};
  static const uint8_t lateral[] = {1, 2, 5, 7, 16, 17};
  for (unsigned i = 0; i < sizeof(longitudinal); ++i)
    field[longitudinal[i]] *= MINI_SOCCER_LENGTH_SCALE;
  for (unsigned i = 0; i < sizeof(lateral); ++i)
    field[lateral[i]] *= MINI_SOCCER_WIDTH_SCALE;
  /* FieldInfo has one circle radius. Keep the v127 kickoff clearance radius;
   * the anisotropically transformed native painted circle is an ellipse. */
}

/* PES/FOX uses X,Z on the ground and Y up. Matrix4 contains four columns.
 * Left multiplication scales world positions, including goal translation. */
static inline void mini_soccer_scale_collision(float matrix[16]) {
  for (unsigned column = 0; column < 4; ++column) {
    matrix[column * 4] *= MINI_SOCCER_LENGTH_SCALE;
    matrix[column * 4 + 2] *= MINI_SOCCER_WIDTH_SCALE;
  }
}

/* The visual net simulation retains its original coordinate domain. Map a
 * real contact into it, then map emitted UE vertices back to the small pitch. */
static inline MiniSoccerVector mini_soccer_net_contact(MiniSoccerVector v) {
  v.x /= MINI_SOCCER_LENGTH_SCALE;
  v.z /= MINI_SOCCER_WIDTH_SCALE;
  return v;
}

/* Native GoalNet::UpdateModel maps FOX (X,Y,Z) to UE (100X,100Z,100Y).
 * Therefore UE X is longitudinal, Y lateral, Z vertical. */
static inline MiniSoccerVector mini_soccer_scale_ue(MiniSoccerVector v) {
  v.x *= MINI_SOCCER_LENGTH_SCALE;
  v.y *= MINI_SOCCER_WIDTH_SCALE;
  return v;
}

/* An actor's scale is expressed in its rotated basis. A 90/270-degree yaw
 * swaps its local ground axes; 0/180 degrees uses the ordinary axis mapping.
 * Arbitrary yaw would require shear and is rejected by the runtime adapter. */
static inline MiniSoccerVector mini_soccer_scale_ue_actor(MiniSoccerVector v, unsigned swap_axes) {
  v.x *= swap_axes ? MINI_SOCCER_WIDTH_SCALE : MINI_SOCCER_LENGTH_SCALE;
  v.y *= swap_axes ? MINI_SOCCER_LENGTH_SCALE : MINI_SOCCER_WIDTH_SCALE;
  return v;
}

/* The native camera exposes separate horizontal dimensions but only one
 * center-circle radius, which follows the gameplay radius above. */
static inline float mini_soccer_camera_scale(unsigned getter) {
  return getter == 0u || getter == 3u || getter == 5u
      ? MINI_SOCCER_LENGTH_SCALE : MINI_SOCCER_WIDTH_SCALE;
}

/* The tested v127 2-2-1 anchors remain proportional to the playing surface. */
static inline float mini_soccer_formation_length(float v127_position) {
  return v127_position * (MINI_SOCCER_LENGTH_SCALE / MINI_SOCCER_V127_SCALE);
}
static inline float mini_soccer_formation_width(float v127_position) {
  return v127_position * (MINI_SOCCER_WIDTH_SCALE / MINI_SOCCER_V127_SCALE);
}

/* These are base-runtime pitch/goal meshes, independent of stadium shells.
 * Flags and pitch-side pieces are transformed together with the field. */
static inline unsigned mini_soccer_mesh_kind(const char *name) {
  if (!name) return 0;
  if (!strcmp(name, "st029_pitch_2") || !strcmp(name, "pitch_exLow")) return 1;
  if (!strcmp(name, "mobile_goal_L")) return 2;
  if (!strcmp(name, "mobile_goal_R")) return 4;
  if (!strcmp(name, "flag") || !strncmp(name, "pitch_side", 10)) return 8;
  return 0;
}

#endif
