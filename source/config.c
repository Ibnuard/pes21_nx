/* Configuration persisted beside the Switch runtime. */
#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "config.h"
#include "display_resolution.h"

typedef struct {
  const char *label;
  const char *key;
  const char *choices[5];
  unsigned count;
} VideoOption;

static const VideoOption video_options[VIDEO_ROW_COUNT] = {
  [VIDEO_GRAPHICS]  = {"GRAPHICS", NULL, {"LOW", "STANDARD", "HIGH"}, 3},
  [VIDEO_FPS]       = {"FRAME RATE", NULL, {"60 FPS", "30 FPS"}, 2},
  [VIDEO_PLAYLIST]  = {"CUSTOM PLAYLIST", NULL, {"OFF", "ON"}, 2},
  [VIDEO_RESOLUTION] = {"RESOLUTION", "video_resolution",
                         {"LOW", "STANDARD", "HIGH"}, DISPLAY_RESOLUTION_COUNT},
  [VIDEO_COMMENTARY] = {"COMMENTARY LANGUAGE", "commentary_language", {"ENGLISH", "ARABIC"}, 2},
  [VIDEO_SHARPNESS] = {"SHARPNESS", "video_sharpness", {"PRESET", "OFF", "LOW", "HIGH"}, 4},
  [VIDEO_AA]        = {"ANTI-ALIASING", "video_aa", {"PRESET", "OFF", "FXAA"}, 3},
  [VIDEO_FILTER]    = {"TEXTURE FILTERING", "video_filter", {"PRESET", "BILINEAR", "TRILINEAR", "ANISO 4X", "ANISO 8X"}, 5},
  [VIDEO_MATERIAL]  = {"MATERIAL QUALITY", "video_material", {"PRESET", "LOW", "HIGH"}, 3},
  [VIDEO_SHADOWS]   = {"SHADOW QUALITY", "video_shadows", {"PRESET", "OFF", "LOW", "HIGH"}, 4},
  [VIDEO_BLOOM]     = {"BLOOM", "video_bloom", {"PRESET", "OFF", "ON"}, 3},
  [VIDEO_DOF]       = {"DEPTH OF FIELD", "video_dof", {"PRESET", "OFF", "ON"}, 3},
  [VIDEO_PLAYER]    = {"PLAYER DETAIL", "video_player", {"PRESET", "LOW", "STANDARD", "HIGH"}, 4},
  [VIDEO_STADIUM]   = {"STADIUM DETAIL", "video_stadium", {"PRESET", "STANDARD", "HIGH"}, 3},
};

#define CONFIG_FLAGS(X) \
  X(trilinear_filter) X(show_fps) X(fuzzy_seek) X(force_gles) X(custom_playlist)

Config config;
int screen_width = PES_DISPLAY_WIDTH;
int screen_height = PES_DISPLAY_HEIGHT;

static unsigned video_revision;
static unsigned video_boot_filter;
static pthread_mutex_t config_write_lock = PTHREAD_MUTEX_INITIALIZER;

const char *video_label(unsigned row) {
  return row < VIDEO_ROW_COUNT ? video_options[row].label : "";
}

const char *video_value_label(unsigned row, unsigned value) {
  return value < video_choice_count(row) ? video_options[row].choices[value] : "";
}

/* Load the saved preference before the native audio preflight. */
static int arabic_available = 1;
static unsigned boot_commentary;

void video_set_arabic_available(int available) {
  arabic_available = !!available;
}

unsigned video_choice_count(unsigned row) {
  if (row == VIDEO_COMMENTARY && !arabic_available) return 1;
  return row < VIDEO_ROW_COUNT ? video_options[row].count : 0;
}

const char *video_restart_hint(unsigned row, unsigned value) {
  if (row == VIDEO_COMMENTARY && !arabic_available) return "ARABIC PACK UNAVAILABLE";
  if (row == VIDEO_COMMENTARY && value == boot_commentary)
    return value ? "ARABIC PACK SELECTED" : "ENGLISH PACK SELECTED";
  if (row == VIDEO_FILTER || row == VIDEO_COMMENTARY) return "APPLIES AFTER RESTART";
  if (row != VIDEO_RESOLUTION) return "";
  switch (value) {
    case DISPLAY_LOW: return "960 X 540 AFTER RESTART";
    case DISPLAY_HIGH: return "1920 X 1080 AFTER RESTART";
    default: return "1280 X 720 AFTER RESTART";
  }
}

static unsigned video_default(unsigned row) {
  return row == VIDEO_RESOLUTION ? DISPLAY_STANDARD : 0;
}

unsigned video_override(unsigned row) {
  if (row < VIDEO_RESOLUTION || row >= VIDEO_ROW_COUNT) return 0;
  const unsigned value = __atomic_load_n(&config.video[row - VIDEO_RESOLUTION],
                                          __ATOMIC_RELAXED);
  return value < video_choice_count(row) ? value : video_default(row);
}

unsigned video_settings_revision(void) {
  return __atomic_load_n(&video_revision, __ATOMIC_ACQUIRE);
}

unsigned video_texture_filter_at_boot(void) { return video_boot_filter; }

int video_player_detail(void) { return video_override(VIDEO_PLAYER); }
int video_stadium_detail(void) { return video_override(VIDEO_STADIUM); }
int video_sharpness(void) { return video_override(VIDEO_SHARPNESS); }
int video_bloom(void) { return video_override(VIDEO_BLOOM); }
int video_anti_aliasing(void) { return video_override(VIDEO_AA); }

static int write_config_values(const char *file, unsigned row, unsigned value);

int video_save_override(unsigned row, unsigned value) {
  if (row < VIDEO_RESOLUTION || value >= video_choice_count(row)) return -1;
  pthread_mutex_lock(&config_write_lock);
  const int result = write_config_values(CONFIG_NAME, row, value);
  if (!result) {
    __atomic_store_n(&config.video[row - VIDEO_RESOLUTION], value, __ATOMIC_RELAXED);
    if (row != VIDEO_RESOLUTION && row != VIDEO_COMMENTARY)
      __atomic_add_fetch(&video_revision, 1, __ATOMIC_RELEASE);
  }
  pthread_mutex_unlock(&config_write_lock);
  return result;
}

int read_config(const char *file) {
  memset(&config, 0, sizeof(config));
  config.video[0] = DISPLAY_STANDARD;
  screen_width = PES_DISPLAY_WIDTH;
  screen_height = PES_DISPLAY_HEIGHT;
  config.trilinear_filter = 1;
  config.force_gles = 1;
  video_boot_filter = 0;
  boot_commentary = 0;

  FILE *stream = fopen(file, "r");
  if (!stream) {
    char backup[1024];
    const int length = snprintf(backup, sizeof(backup), "%s.bak", file);
    if (length < 0 || (size_t)length >= sizeof(backup)) return -1;
    stream = fopen(backup, "r");
    if (!stream) return -1;
  }

  char line[1024], key[64], number[64];
  while (fgets(line, sizeof(line), stream)) {
    if (sscanf(line, "%63s %63s", key, number) != 2 || key[0] == '#') continue;
    char *end;
    errno = 0;
    const long value = strtol(number, &end, 10);
    if (*end || errno || value < INT_MIN || value > INT_MAX) continue;
#define READ_FLAG(field) if (!strcmp(key, #field)) config.field = (int)value;
    CONFIG_FLAGS(READ_FLAG)
#undef READ_FLAG
    for (unsigned row = VIDEO_RESOLUTION; row < VIDEO_ROW_COUNT; ++row) {
      if (!strcmp(key, video_options[row].key)) {
        config.video[row - VIDEO_RESOLUTION] =
            value >= 0 && (unsigned long)value < video_choice_count(row)
                ? (int)value : (int)video_default(row);
        break;
      }
    }
  }
  const unsigned resolution = video_override(VIDEO_RESOLUTION);
  screen_width = display_resolution_width(resolution);
  screen_height = display_resolution_height(resolution);
  video_boot_filter = video_override(VIDEO_FILTER);
  boot_commentary = video_override(VIDEO_COMMENTARY);
  return fclose(stream);
}

static int write_config_values(const char *file, unsigned row, unsigned value) {
  char temporary[1024], backup[1024];
  const int temp_len = snprintf(temporary, sizeof(temporary), "%s.tmp", file);
  const int backup_len = snprintf(backup, sizeof(backup), "%s.bak", file);
  if (temp_len < 0 || (size_t)temp_len >= sizeof(temporary) ||
      backup_len < 0 || (size_t)backup_len >= sizeof(backup)) return -1;
  FILE *stream = fopen(temporary, "w");
  if (!stream) return -1;
  const unsigned resolution = row == VIDEO_RESOLUTION ? value : video_override(VIDEO_RESOLUTION);
  fprintf(stream, "screen_width %d\nscreen_height %d\n",
          display_resolution_width(resolution), display_resolution_height(resolution));
#define WRITE_FLAG(field) fprintf(stream, "%s %d\n", #field, config.field);
  CONFIG_FLAGS(WRITE_FLAG)
#undef WRITE_FLAG
  for (unsigned option = VIDEO_RESOLUTION; option < VIDEO_ROW_COUNT; ++option)
    fprintf(stream, "%s %u\n", video_options[option].key,
            option == row ? value : video_override(option));

  const int failed = ferror(stream);
  if (fclose(stream) || failed) {
    remove(temporary);
    return -1;
  }
  if (rename(temporary, file) == 0) {
    remove(backup);
    return 0;
  }

  /* FAT-backed filesystems can reject renaming over an existing file. */
  remove(backup);
  if (rename(file, backup) == 0) {
    if (rename(temporary, file) == 0) {
      remove(backup);
      return 0;
    }
    rename(backup, file);
  }
  remove(temporary);
  return -1;
}

int write_config(const char *file) {
  pthread_mutex_lock(&config_write_lock);
  const int result = write_config_values(file, VIDEO_ROW_COUNT, 0);
  pthread_mutex_unlock(&config_write_lock);
  return result;
}
