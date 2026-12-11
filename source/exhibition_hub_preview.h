#ifndef PESNX_EXHIBITION_HUB_PREVIEW_H
#define PESNX_EXHIBITION_HUB_PREVIEW_H

#include <stdint.h>
#include "runtime_assets.h"

enum { EXHIBITION_PREVIEW_JOINTS = 32, EXHIBITION_PREVIEW_INTRO_FRAMES = 25 };
typedef struct { uint32_t id, offset, size, raw_size; } ExhibitionPreviewEntry;

#define EXHIBITION_PREVIEW_DIRECTORY "ExhibitionPreview/"
#define EXHIBITION_PREVIEW_MODELS EXHIBITION_PREVIEW_DIRECTORY "models.bin"
#define EXHIBITION_PREVIEW_KITS EXHIBITION_PREVIEW_DIRECTORY "kits.bin"
#define EXHIBITION_PREVIEW_MOTION EXHIBITION_PREVIEW_DIRECTORY "motion.bin"

/* Return the number of faces, zero for a missing file, or -1 for a bad index. */
int exhibition_preview_init(void);
unsigned exhibition_preview_pose_count(void);
unsigned exhibition_preview_idle_pose(unsigned side);
const float *exhibition_preview_intro(unsigned side, unsigned joints,
                                      const float *idle, uint64_t age);
const ExhibitionPreviewEntry *exhibition_preview_entry(uint32_t id);

/* The keeper wears its own kit. Choose from the active outfield starters so
 * the preview always uses the side's selected kit. */
static inline unsigned exhibition_preview_pick(const uint32_t *players, unsigned count,
    unsigned native_faces, uint32_t previous, uint32_t ticket) {
  unsigned matches[11], available = 0;
  for (unsigned i = 0; i < count && i < 11u; ++i) {
    if (!players[i] || !(native_faces & (1u << i))) continue;
    if (players[i] == previous) return i;
    matches[available++] = i;
  }
  return available ? matches[((uint64_t)ticket * available) >> 32] : 11u;
}

#endif
