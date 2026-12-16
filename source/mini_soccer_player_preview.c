#include "mini_soccer_player_preview.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
  char magic[8];
  uint32_t faces, hairstyles;
} MiniPreviewHeader;

enum { PREVIEW_TEXTURE_BYTES = MINI_PREVIEW_TEXTURE_SIZE * MINI_PREVIEW_TEXTURE_SIZE * 4 };
_Static_assert(sizeof(MiniPreviewHeader) == 16, "preview file header size");
_Static_assert(sizeof(MiniPreviewAsset) == 16, "preview file index row size");
_Static_assert(sizeof(MiniPreviewVertex) == 28, "preview vertex size");

void mini_player_preview_free(MiniPlayerPreview *model) {
  if (model->bank.file) fclose(model->bank.file);
  for (unsigned i = 0u; i < 4u; ++i) {
    free(model->parts[i].vertices);
    free(model->parts[i].texture);
  }
  memset(model, 0, sizeof(*model));
}

static int preview_vertex_valid(const MiniPreviewVertex *v) {
  return fabsf(v->x) <= 2.f && fabsf(v->y) <= 2.5f && fabsf(v->z) <= 2.f &&
         v->u >= 0.f && v->u <= 1.f && v->v >= 0.f && v->v <= 1.f &&
         v->shade >= 0.f && v->shade <= 1.f && v->tint <= 4u;
}

static int preview_load_part(MiniPlayerPreview *model, unsigned slot, unsigned asset) {
  MiniPreviewPart *part = &model->parts[slot];
  if (part->vertices && part->asset == asset) return 1;
  const MiniPreviewAsset *entry = &model->assets[asset];
  const int share_texture = part->texture && model->assets[part->asset].texture == entry->texture;
  MiniPreviewVertex *vertices = malloc(entry->count * sizeof(*vertices));
  uint8_t *texture = share_texture ? part->texture : malloc(PREVIEW_TEXTURE_BYTES);
  int valid = vertices && texture &&
      nx_asset_read_range(&model->bank, entry->vertices, vertices, entry->count*sizeof(*vertices)) &&
      (share_texture || nx_asset_read_range(&model->bank, entry->texture, texture,
                                           PREVIEW_TEXTURE_BYTES));
  for (uint32_t i = 0u; valid && i < entry->count; ++i) valid = preview_vertex_valid(&vertices[i]);
  if (!valid) {
    free(vertices);
    if (!share_texture) free(texture);
    return 0;
  }
  free(part->vertices);
  if (!share_texture) free(part->texture);
  *part = (MiniPreviewPart){vertices, texture, asset};
  return 1;
}

static int preview_open(MiniPlayerPreview *model, const char *path) {
  MiniPreviewHeader header;
  model->bank = nx_asset_open_production(path, MINI_PREVIEW_MESH_LIMIT);
  if (!model->bank.file) return 0;
  if (!nx_asset_read_range(&model->bank, 0, &header, sizeof(header)) ||
      memcmp(header.magic, "FNXSP151", sizeof(header.magic)) != 0 ||
      header.faces < MINI_STORY_FACE_COUNT || header.faces > MINI_STORY_APPEARANCE_LIMIT ||
      header.hairstyles < MINI_STORY_HAIR_COUNT || header.hairstyles > MINI_STORY_APPEARANCE_LIMIT)
    goto invalid;
  const unsigned parts = 1u + header.faces + header.hairstyles;
  if (!nx_asset_read_range(&model->bank, sizeof(header), model->assets,
                           parts*sizeof(model->assets[0])))
    goto invalid;
  const size_t length = model->bank.size;
  const size_t first = sizeof(header) + parts * sizeof(model->assets[0]);
  for (unsigned i = 0u; i < parts; ++i) {
    const MiniPreviewAsset *entry = &model->assets[i];
    if (!entry->count || entry->count % 3u || entry->count > 48000u ||
        entry->vertices < first || entry->texture < first ||
        (uint64_t)entry->vertices + entry->count * sizeof(MiniPreviewVertex) > (uint64_t)length ||
        (uint64_t)entry->texture + PREVIEW_TEXTURE_BYTES > (uint64_t)length) goto invalid;
  }
  model->faces = header.faces;
  model->hairstyles = header.hairstyles;
  return 1;
invalid:
  mini_player_preview_free(model);
  return 0;
}

int mini_player_preview_load(MiniPlayerPreview *model, const char *path) {
  if (!preview_open(model, path)) return 0;
  if (preview_load_part(model, 0u, 0u) && preview_load_part(model, 1u, 1u) &&
      preview_load_part(model, 2u, 2u)) return 1;
  mini_player_preview_free(model);
  return 0;
}

int mini_player_preview_load_head(MiniPlayerPreview *model, const char *path,
                                 unsigned face, unsigned hair) {
  if (!preview_open(model, path)) return 0;
  if (face >= model->faces) face = 0;
  if (hair >= model->hairstyles) hair = 0;
  if (preview_load_part(model, 2u, 2u + face) &&
      (!hair || preview_load_part(model, 3u, 1u + model->faces + hair))) return 1;
  mini_player_preview_free(model);
  return 0;
}

typedef struct { float x, y, z; } PreviewPoint;

int mini_player_preview_select_face(MiniPlayerPreview *model, unsigned face) {
  return face < model->faces && preview_load_part(model, 2u, 2u+face);
}

static PreviewPoint preview_project(const MiniPreviewVertex *v, float width, float height,
    MiniPreviewFraming framing) {
  const float x = v->x * width, z = v->z;
  if (framing == MINI_PREVIEW_UPPER_BODY) {
    const float zoom = 440.f;
    return (PreviewPoint){MINI_PREVIEW_SIZE*.5f + x*zoom,
        MINI_PREVIEW_SIZE*.54f - (v->y-1.56f)*zoom, z};
  }
  const float rx = .96126f*x - .27564f*z;
  const float rz = .27564f*x + .96126f*z;
  const float zoom = (138.f - 45.f*fmaxf(0.f, height-1.f)) * 4.f / (4.f - rz);
  return (PreviewPoint){MINI_PREVIEW_SIZE*.5f + rx*zoom,
      MINI_PREVIEW_SIZE*.95f - v->y*height*zoom, rz};
}

static float preview_edge(PreviewPoint a, PreviewPoint b, float x, float y) {
  return (b.x-a.x)*(y-a.y) - (b.y-a.y)*(x-a.x);
}

static void preview_triangle(const uint8_t *texture, const MiniPreviewVertex *triangle,
    float width, float height, MiniPreviewFraming framing, const float *skin,
    uint8_t *rgba, float *depth) {
  const PreviewPoint a = preview_project(triangle, width, height, framing);
  const PreviewPoint b = preview_project(triangle+1, width, height, framing);
  const PreviewPoint c = preview_project(triangle+2, width, height, framing);
  const float area = preview_edge(a, b, c.x, c.y);
  if (fabsf(area) < .001f) return;
  const int left = (int)fmaxf(0.f, floorf(fminf(a.x, fminf(b.x, c.x))));
  const int right = (int)fminf(MINI_PREVIEW_SIZE-1, ceilf(fmaxf(a.x, fmaxf(b.x, c.x))));
  const int top = (int)fmaxf(0.f, floorf(fminf(a.y, fminf(b.y, c.y))));
  const int bottom = (int)fminf(MINI_PREVIEW_SIZE-1, ceilf(fmaxf(a.y, fmaxf(b.y, c.y))));
  // Match the black atlas applied to the native Story material, including its mask.
  const int hair = triangle->tint == 4u;
  static const float tints[][3] = {{1.f,1.f,1.f}, {1.f,1.f,1.f},
      {.25f,.45f,.94f}, {.11f,.19f,.35f}, {.16f,.16f,.16f}};
  const float *tint = triangle->tint == 1u ? skin : tints[triangle->tint];
  const float inverse = 1.f/area;
  for (int y = top; y <= bottom; ++y) {
    for (int x = left; x <= right; ++x) {
      const float a_weight = preview_edge(b, c, x+.5f, y+.5f)*inverse;
      const float b_weight = preview_edge(c, a, x+.5f, y+.5f)*inverse;
      const float c_weight = 1.f-a_weight-b_weight;
      if (a_weight < 0.f || b_weight < 0.f || c_weight < 0.f) continue;
      const size_t pixel = (size_t)y*MINI_PREVIEW_SIZE+x;
      const float z = a_weight*a.z+b_weight*b.z+c_weight*c.z;
      if (z <= depth[pixel]) continue;
      const float u = a_weight*triangle[0].u+b_weight*triangle[1].u+c_weight*triangle[2].u;
      const float v = a_weight*triangle[0].v+b_weight*triangle[1].v+c_weight*triangle[2].v;
      const unsigned tx = (unsigned)fminf(MINI_PREVIEW_TEXTURE_SIZE-1u, fmaxf(0.f, u*MINI_PREVIEW_TEXTURE_SIZE));
      const unsigned ty = (unsigned)fminf(MINI_PREVIEW_TEXTURE_SIZE-1u, fmaxf(0.f, v*MINI_PREVIEW_TEXTURE_SIZE));
      const uint8_t *texel = texture+4u*((size_t)ty*MINI_PREVIEW_TEXTURE_SIZE+tx);
      if (texel[3] < (hair ? 85u : 96u)) continue;
      const float light = a_weight*triangle[0].shade+b_weight*triangle[1].shade+
          c_weight*triangle[2].shade;
      for (unsigned i = 0u; i < 3u; ++i)
        rgba[pixel*4u+i] = (uint8_t)fminf(255.f, texel[i]*light*tint[i]);
      rgba[pixel*4u+3u] = 255u;
      depth[pixel] = z;
    }
  }
}

void mini_player_preview_render(MiniPlayerPreview *model, const MiniStoryPlayer *profile,
    MiniPreviewFraming framing, uint8_t *rgba, float *depth) {
  const float height = profile->height/175.f;
  const float width = 1.f+((float)profile->weight-70.f)*.004f;
  memset(rgba, 0, MINI_PREVIEW_SIZE*MINI_PREVIEW_SIZE*4u);
  for (size_t i = 0u; i < MINI_PREVIEW_SIZE*MINI_PREVIEW_SIZE; ++i) depth[i] = -100.f;
  const unsigned face = profile->face < model->faces ? profile->face : 0u;
  if (!mini_player_preview_select_face(model, face)) mini_player_preview_select_face(model, 0u);
  const unsigned hair = profile->hair;
  const int has_hair = hair && hair < model->hairstyles &&
      preview_load_part(model, 3u, 1u+model->faces+hair);
  const uint32_t tint = model->assets[model->parts[2].asset].skin;
  const float skin[3] = {(tint & 255u)/128.f, ((tint >> 8)&255u)/128.f, ((tint >> 16)&255u)/128.f};
  for (unsigned slot = 0u; slot < (has_hair ? 4u : 3u); ++slot) {
    const MiniPreviewPart *part = &model->parts[slot];
    const float part_width = slot < 2u ? width : 1.f;
    const unsigned count = model->assets[part->asset].count;
    for (uint32_t at = 0u; at < count; at += 3u)
      preview_triangle(part->texture, part->vertices+at, part_width, height, framing, skin, rgba, depth);
  }
}
