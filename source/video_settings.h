#ifndef PES_VIDEO_SETTINGS_H
#define PES_VIDEO_SETTINGS_H

#include <stdint.h>

typedef enum {
  VIDEO_GRAPHICS, VIDEO_FPS, VIDEO_PLAYLIST, VIDEO_RESOLUTION, VIDEO_COMMENTARY,
  VIDEO_SHARPNESS,
  VIDEO_AA, VIDEO_FILTER, VIDEO_MATERIAL, VIDEO_SHADOWS, VIDEO_BLOOM,
  VIDEO_DOF, VIDEO_PLAYER, VIDEO_STADIUM, VIDEO_ROW_COUNT
} VideoRow;

#define VIDEO_VISIBLE_ROWS 6u

void video_set_arabic_available(int available);
const char *video_label(unsigned row);
const char *video_value_label(unsigned row, unsigned value);
unsigned video_choice_count(unsigned row);
unsigned video_override(unsigned row);
int video_save_override(unsigned row, unsigned value);
int video_player_detail(void);
int video_stadium_detail(void);
int video_sharpness(void);
int video_bloom(void);
int video_anti_aliasing(void);
unsigned video_settings_revision(void);
unsigned video_texture_filter_at_boot(void);
const char *video_restart_hint(unsigned row, unsigned value);

/* The controller, touchscreen and renderer show the same six-row window. */
static inline unsigned video_first_row(unsigned focus) {
  return focus < VIDEO_VISIBLE_ROWS ? 0 : focus + 1 - VIDEO_VISIBLE_ROWS;
}

static inline float video_rows_top(unsigned rows) {
  return .20f + (.664f - (.032f + rows * .09f)) * .5f + .021f;
}

#endif
