#include "mini_soccer_story.h"

#include <errno.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#endif

typedef struct {
  const char *name;
  uint32_t magic;
  size_t size;
  int (*valid)(const void *);
  size_t legacy_size;
} MiniSave;

typedef struct {
  uint32_t magic, version, size, sequence, checksum;
} MiniSaveHeader;

static int mini_save_story_valid(const void *payload) {
  const MiniStory *story = payload;
  return !story->season.match_active && !story->season.result_received && mini_story_valid(story);
}

static int mini_save_competition_valid(const void *payload) {
  const MiniSoccerCompetition *competition = payload;
  return !competition->match_active && !competition->result_received &&
      mini_competition_valid(competition);
}

static const MiniSave story_slots[MINI_STORY_SLOT_COUNT] = {
    {"story", 0x53534d46u, sizeof(MiniStory), mini_save_story_valid, offsetof(MiniStory, career)},
    {"story_2", 0x53534d46u, sizeof(MiniStory), mini_save_story_valid, offsetof(MiniStory, career)},
    {"story_3", 0x53534d46u, sizeof(MiniStory), mini_save_story_valid, offsetof(MiniStory, career)},
};
static const MiniSave competition_slot = {"competition", 0x43534d46u,
    sizeof(MiniSoccerCompetition), mini_save_competition_valid, 0u};

static void mini_save_path(const MiniSave *slot, unsigned copy, char path[64]) {
  snprintf(path, 64, "SaveData/footballnx_mini_%s_%c.bin", slot->name, copy ? 'b' : 'a');
}

static uint32_t mini_save_checksum(const void *payload, size_t size) {
  const uint8_t *bytes = payload;
  uint32_t hash = 2166136261u;
  for (size_t i = 0; i < size; ++i) hash = (hash ^ bytes[i]) * 16777619u;
  return hash;
}

static int mini_save_exists(const MiniSave *slot) {
  for (unsigned copy = 0; copy < 2u; ++copy) {
    char path[64];
    struct stat info;
    mini_save_path(slot, copy, path);
    if (!stat(path, &info) || errno != ENOENT) return 1;
  }
  return 0;
}

static uint32_t mini_save_read_copy(const MiniSave *slot, unsigned copy, void *payload) {
  char path[64];
  mini_save_path(slot, copy, path);
  FILE *stream = fopen(path, "rb");
  if (!stream) return 0u;
  MiniSaveHeader header = {0};
  memset(payload, 0, slot->size);
  const int read = fread(&header, sizeof(header), 1u, stream) == 1u &&
      header.magic == slot->magic &&
      ((header.version == (slot->legacy_size ? 2u : 1u) && header.size == slot->size) ||
       (slot->legacy_size && header.version == 1u && header.size == slot->legacy_size)) &&
      fread(payload, header.size, 1u, stream) == 1u && fgetc(stream) == EOF && !ferror(stream);
  const int closed = fclose(stream) == 0;
  if (!read || !closed || header.checksum != mini_save_checksum(payload, header.size) ||
      !slot->valid(payload)) return 0u;
  return header.sequence;
}

static int mini_save_load(const MiniSave *slot, void *payload) {
  void *scratch = malloc(slot->size);
  if (!scratch) return 0;
  uint32_t latest = 0u;
  for (unsigned copy = 0; copy < 2u; ++copy) {
    const uint32_t sequence = mini_save_read_copy(slot, copy, scratch);
    if (sequence > latest) {
      memcpy(payload, scratch, slot->size);
      latest = sequence;
    }
  }
  free(scratch);
  return latest != 0u;
}

static int mini_save_write(const MiniSave *slot, const void *payload) {
  if (!slot->valid(payload)) return 0;
#ifdef _WIN32
  if (_mkdir("SaveData") && errno != EEXIST) return 0;
#else
  if (mkdir("SaveData", 0777) && errno != EEXIST) return 0;
#endif
  void *scratch = malloc(slot->size);
  if (!scratch) return 0;
  const uint32_t first = mini_save_read_copy(slot, 0u, scratch);
  const uint32_t second = mini_save_read_copy(slot, 1u, scratch);
  const unsigned copy = first > second;
  const uint32_t sequence = (copy ? first : second) + 1u;
  char path[64];
  mini_save_path(slot, copy, path);
  FILE *stream = sequence ? fopen(path, "wb") : NULL;
  int saved = 0;
  if (stream) {
    const MiniSaveHeader header = {slot->magic, slot->legacy_size ? 2u : 1u, slot->size, sequence,
        mini_save_checksum(payload, slot->size)};
    const int written = fwrite(&header, sizeof(header), 1u, stream) == 1u &&
        fwrite(payload, slot->size, 1u, stream) == 1u && fflush(stream) == 0;
    const int closed = fclose(stream) == 0;
    saved = written && closed && mini_save_read_copy(slot, copy, scratch) == sequence;
  }
  free(scratch);
  return saved;
}

int mini_story_load_slot(unsigned slot, MiniStory *story) {
  return slot < MINI_STORY_SLOT_COUNT && story && mini_save_load(&story_slots[slot], story);
}
int mini_story_save_slot(unsigned slot, const MiniStory *story) {
  return slot < MINI_STORY_SLOT_COUNT && story && mini_save_write(&story_slots[slot], story);
}
int mini_story_slot_exists(unsigned slot) {
  return slot < MINI_STORY_SLOT_COUNT && mini_save_exists(&story_slots[slot]);
}
int mini_story_load(MiniStory *story) { return mini_story_load_slot(0u, story); }
int mini_story_save(const MiniStory *story) { return mini_story_save_slot(0u, story); }
int mini_story_save_exists(void) { return mini_story_slot_exists(0u); }
int mini_competition_load(MiniSoccerCompetition *competition) {
  return competition && mini_save_load(&competition_slot, competition);
}
int mini_competition_save(const MiniSoccerCompetition *competition) {
  if (!competition) return 0;
  MiniSoccerCompetition *saved = malloc(sizeof(*saved));
  if (!saved) return 0;
  *saved = *competition;
  saved->pending_fixture = UINT32_MAX;
  saved->match_active = saved->result_received = 0u;
  const int written = mini_save_write(&competition_slot, saved);
  free(saved);
  return written;
}
int mini_competition_save_exists(void) { return mini_save_exists(&competition_slot); }
