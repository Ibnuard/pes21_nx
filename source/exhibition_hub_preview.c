#include "exhibition_hub_preview.h"

#include <string.h>

static ExhibitionPreviewEntry entries[4096];
static unsigned count;
static unsigned palette_count, idle_pose[2];
static struct {
  char magic[8];
  uint32_t joints, frames;
  float palette[2 * EXHIBITION_PREVIEW_INTRO_FRAMES * EXHIBITION_PREVIEW_JOINTS * 12];
} intro;

int exhibition_preview_init(void) {
  count = 0;
  intro.joints = 0;
  palette_count = idle_pose[0] = idle_pose[1] = 0;
  struct { char magic[8]; uint32_t count, frames; } header;
  const NxAssetFile member = nx_asset_open_production(EXHIBITION_PREVIEW_MODELS, 96u*1024u*1024u);
  if (!member.file) return 0;
  const int read = nx_asset_read_range(&member, 0, &header, sizeof(header));
  const int folded = read && (!memcmp(header.magic, "FNXMD167", 8) ||
                              !memcmp(header.magic, "FNXMD166", 8) ||
                              !memcmp(header.magic, "FNXMD165", 8));
  const int paired = read && !memcmp(header.magic, "FNXMD169", 8) && header.frames == 2u;
  const int legacy = read && (folded || !memcmp(header.magic, "FNXMD163", 8)) && header.frames == 32u;
  int ok = (paired || legacy) &&
      header.count>1 && header.count<=sizeof(entries)/sizeof(entries[0]) &&
      nx_asset_read_range(&member, sizeof(header), entries, header.count*sizeof(entries[0]));
  fclose(member.file);
  if (!ok || entries[0].id) return -1;
  const uint32_t start = sizeof(header)+header.count*sizeof(entries[0]);
  for (unsigned i=0;i<header.count;++i) {
    const ExhibitionPreviewEntry *entry=&entries[i];
    if ((i && entries[i-1].id>=entry->id) || entry->offset<start || !entry->size ||
        entry->size>4u*1024u*1024u || !entry->raw_size || entry->raw_size>8u*1024u*1024u ||
        (uint64_t)entry->offset+entry->size>member.size) return -1;
  }
  count=header.count;
  palette_count = paired ? 2u : 64u;
  idle_pose[0] = paired ? 0u : folded ? 63u : 31u;
  idle_pose[1] = paired ? 1u : idle_pose[0];
  if (paired) {
    size_t size = 0;
    void *data = nx_asset_read_production(EXHIBITION_PREVIEW_MOTION, sizeof(intro), &size);
    if (data && size >= 16u) {
      memcpy(&intro, data, size);
      if (memcmp(intro.magic, "FNXMO173", 8) ||
          !intro.joints || intro.joints > EXHIBITION_PREVIEW_JOINTS ||
          intro.frames != EXHIBITION_PREVIEW_INTRO_FRAMES ||
          size != 16u + 2u*intro.frames*intro.joints*12u*sizeof(float))
        intro.joints = 0;
    }
    free(data);
  }
  return (int)count - 1;
}

unsigned exhibition_preview_pose_count(void) { return palette_count; }
unsigned exhibition_preview_idle_pose(unsigned side) { return idle_pose[side == 1u]; }

const float *exhibition_preview_intro(unsigned side, unsigned joints,
                                      const float *idle, uint64_t age) {
  // Frames are baked at 20 Hz. Keep each side's verified idle as the endpoint.
  const uint64_t frame = age / 50000000u;
  if (!intro.joints || joints != intro.joints || frame >= intro.frames - 1u)
    return NULL;
  const size_t stride = joints * 12u;
  const float *track = intro.palette + (side == 1u ? intro.frames * stride : 0u);
  if (memcmp(track + (intro.frames-1u)*stride, idle, stride*sizeof(float)))
    return NULL;
  return track + frame * stride;
}

const ExhibitionPreviewEntry *exhibition_preview_entry(uint32_t id) {
  unsigned low=0,high=count;
  while (low<high) {
    const unsigned mid=low+(high-low)/2u;
    if (entries[mid].id==id) return &entries[mid];
    if (entries[mid].id<id) low=mid+1u;
    else high=mid;
  }
  return NULL;
}
