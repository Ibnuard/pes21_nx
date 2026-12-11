/* Included after stadium utilities. Mesh coordinates are authored in UE cm
 * around the same origin as the native pitch. The native shell carrier is
 * checked before replacement; no scene UObject survives the callback. */
#if PES_MINI_SOCCER_EXPERIMENT
#include "mini_soccer_geometry.h"
static const NxStadiumEntry mini_arena_entry = {
  "MINI ARENA", "PesMobile/Content/Paks/PesMobile-MiniSoccer-Android_ETC1_P.pak",
  "MiniSoccerShell", "/Game/FootballNX/Stadiums/MiniSoccer/MiniSoccerShell.MiniSoccerShell"
};
static int mini_arena_mesh(const char *name) { return !strcmp(name, mini_arena_entry.mesh); }
static int mini_arena_carrier_valid(void *component) {
  const MiniSoccerVector location = mini_pitch_location(component);
  const MiniSoccerVector scale = mini_pitch_scale(component);
  const float *q = (const float *)((const uint8_t *)component + 0x190);
  return mini_pitch_vector_matches(location, (MiniSoccerVector){0,0,0}, 0.01f) &&
      mini_pitch_vector_matches(scale, (MiniSoccerVector){1,1,1}, 0.00001f) &&
      isfinite(q[0]) && isfinite(q[1]) && isfinite(q[2]) && isfinite(q[3]) &&
      fabsf(q[0]) < 0.00001f && fabsf(q[1]) < 0.00001f &&
      fabsf(q[2]) < 0.00001f && fabsf(fabsf(q[3])-1) < 0.00001f;
}
static int mini_arena_metadata_valid(const unsigned char data[68]) {
  float dimensions[7];
  memcpy(dimensions, data+8, sizeof(dimensions));
  const float wanted[] = {MINI_SOCCER_HALF_LENGTH_M, MINI_SOCCER_HALF_WIDTH_M,
                         MINI_SOCCER_GOAL_HALF_WIDTH_M, MINI_SOCCER_GOAL_HEIGHT_M,
                         MINI_SOCCER_FENCE_APRON_M, MINI_SOCCER_FENCE_HEIGHT_M,
                         MINI_SOCCER_FENCE_GATE_HALF_WIDTH_M};
  if (memcmp(data, "NXMINI02", 8)) return 0;
  for (unsigned i=0;i<7;++i)
    if (!isfinite(dimensions[i]) || fabsf(dimensions[i]-wanted[i]) > 0.0001f) return 0;
  return 1;
}
#ifndef PESNX_MINI_SOCCER_ARENA_HOST_TEST
static void mini_soccer_arena_install(void) {
  mini_soccer_set_capability(MINI_SOCCER_CAP_ARENA, 0);
  if (!stadium_canary_installed || !mini_pitch_installed) return;
  unsigned char expected_hash[32], hash[32], buffer[16384];
  size_t size;
  unsigned char *data = nx_asset_read_production("MiniSoccer/arena.bin", 68u, &size);
  int valid = size == 68u && mini_arena_metadata_valid(data);
  if (valid) memcpy(expected_hash, data + 36, sizeof(expected_hash));
  free(data);
  if (!valid) return;
  FILE *file = fopen(mini_arena_entry.package, "rb");
  if (!file) return;
  Sha256Context context;
  sha256ContextCreate(&context);
  size_t total = 0;
  for (;;) {
    size_t count = fread(buffer, 1, sizeof(buffer), file);
    if (ferror(file) || count > 32u*1024u*1024u-total) { valid=0; break; }
    if (!count) break;
    total += count;
    sha256ContextUpdate(&context, buffer, count);
  }
  if (fclose(file) != 0 || !total) valid=0;
  sha256ContextGetHash(&context, hash);
  if (valid && !memcmp(hash, expected_hash, sizeof(hash))) {
    mini_soccer_set_capability(MINI_SOCCER_CAP_ARENA, 1);
    scene_runtime_note("mini soccer arena", "Arena package and field dimensions verified");
  } else scene_runtime_note("mini soccer arena", "Arena package does not match this build");
}
#endif
#endif
