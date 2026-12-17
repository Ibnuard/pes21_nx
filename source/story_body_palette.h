#ifndef PESNX_STORY_BODY_PALETTE_H
#define PESNX_STORY_BODY_PALETTE_H
#include <stdint.h>

/* The preview stores RGB multipliers in units of 1/128. Project its body
 * texels onto the six native body palettes once, when loading the catalog.
 * Samples are median RGB from the same arm patch on each body texture. */
static inline unsigned story_body_palette(uint32_t tint) {
  static const uint8_t source[3] = {136, 102, 90};
  static const uint8_t targets[6][3] = {
    {137,102,91}, {130,95,75}, {129,89,69}, {107,77,61}, {66,47,41}, {55,42,39}
  };
  unsigned best = 0, minimum = UINT32_MAX;
  int color[3];
  for (int c = 0; c < 3; ++c) {
    unsigned multiplier = (tint >> (8 * c)) & 255u;
    if (!multiplier) return 0;
    color[c] = (source[c] * multiplier + 64u) / 128u;
  }
  for (unsigned i = 0; i < 6; ++i) {
    int r = color[0] - targets[i][0], g = color[1] - targets[i][1], b = color[2] - targets[i][2];
    unsigned distance = 2*r*r + 4*g*g + 3*b*b;
    if (distance < minimum) {
      minimum = distance;
      best = i + 1u;
    }
  }
  return best;
}
#endif
