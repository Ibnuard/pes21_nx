#ifndef PESNX_MINI_SOCCER_PLAYER_PREVIEW_H
#define PESNX_MINI_SOCCER_PLAYER_PREVIEW_H

#include "mini_soccer_story.h"
#include <stddef.h>
#include <stdint.h>
#include "runtime_assets.h"

enum {
  MINI_PREVIEW_SIZE = 320,
  MINI_PREVIEW_TEXTURE_SIZE = 192,
  MINI_PREVIEW_PART_LIMIT = 2 * MINI_STORY_APPEARANCE_LIMIT + 1
};

#define MINI_PREVIEW_MESH_PATH "StoryPreview/player.mesh"
#define MINI_PREVIEW_MESH_LIMIT (96u * 1024u * 1024u)
typedef enum { MINI_PREVIEW_FULL_BODY, MINI_PREVIEW_UPPER_BODY } MiniPreviewFraming;

typedef struct {
  float x, y, z, u, v, shade;
  uint32_t tint;
} MiniPreviewVertex;

typedef struct {
  uint32_t vertices, texture, count, skin;
} MiniPreviewAsset;

typedef struct {
  MiniPreviewVertex *vertices;
  uint8_t *texture;
  uint32_t asset;
} MiniPreviewPart;

typedef struct {
  NxAssetFile bank;
  uint32_t faces, hairstyles;
  MiniPreviewAsset assets[MINI_PREVIEW_PART_LIMIT];
  MiniPreviewPart parts[4];
} MiniPlayerPreview;

int mini_player_preview_load(MiniPlayerPreview *model, const char *path);
int mini_player_preview_load_head(MiniPlayerPreview *model, const char *path,
                                 unsigned face, unsigned hair);
int mini_player_preview_select_face(MiniPlayerPreview *model, unsigned face);
void mini_player_preview_free(MiniPlayerPreview *model);
void mini_player_preview_render(MiniPlayerPreview *model, const MiniStoryPlayer *profile,
    MiniPreviewFraming framing, uint8_t *rgba, float *depth);

#endif
