/* All file IO and inflate work run on the asset worker. The overlay renders
 * into two private depth targets and only presents a texture for the live key. */
#include <zlib.h>

enum { HUB_VIEW_W = 472, HUB_VIEW_H = 720, HUB_PARTS = 4,
  HUB_BODY_W = 256, HUB_BODY_H = 512, HUB_KIT_H = 384 };
typedef struct {
  float position[3], normal[3], uv[2];
  uint8_t joints[4], weights[4];
} HubVertex;
typedef struct {
  uint32_t count, joints, width, height;
  const HubVertex *vertices;
  const float *track;
  const uint8_t *pixels;
} HubPart;
typedef struct {
  HubPart part[HUB_PARTS];
  uint8_t *blocks[3];
  uint8_t kit[HUB_BODY_W * HUB_BODY_H * 4u];
  uint64_t key;
  float height, width;
} HubModel;

_Static_assert(sizeof(HubVertex)==40u, "Exhibition mesh vertex stride");

static struct {
  Thread thread;
  UEvent wake;
  Mutex lock;
  int started;
  uint64_t request[2];
  uint32_t epoch;
  HubModel *ready[2];
} hub_worker;

static void hub_model_free(HubModel *model) {
  if (!model) return;
  free(model->blocks[0]);
  free(model->blocks[1]);
  free(model->blocks[2]);
  free(model);
}

/* Private to the single loader thread. No FILE cursor or shared model pointer
 * escapes into the renderer. Release the banks on hub exit or context change. */
typedef struct { uint32_t key, offset, size; } HubKitEntry;
enum { HUB_SKIN_BYTES = HUB_BODY_W * (HUB_BODY_H - HUB_KIT_H) * 4u };
static struct {
  NxAssetFile models, kits;
  HubKitEntry *directory;
  uint32_t count;
  uint8_t *body;
  size_t body_bytes;
  /* The last two distinct skin maps cover a HOME and AWAY pair. */
  uint8_t *skin[2];
  uint32_t skin_key[2], replace;
} hub_banks;

static void hub_banks_close(void) {
  if (hub_banks.models.file) fclose(hub_banks.models.file);
  if (hub_banks.kits.file) fclose(hub_banks.kits.file);
  free(hub_banks.directory);
  free(hub_banks.body);
  free(hub_banks.skin[0]);
  free(hub_banks.skin[1]);
  memset(&hub_banks, 0, sizeof(hub_banks));
}

static int hub_kit_open(void) {
  if (hub_banks.directory) return 1;
  const NxAssetFile file = nx_asset_open_production(EXHIBITION_PREVIEW_KITS, 64u*1024u*1024u);
  if (!file.file) return 0;
  struct { char magic[8]; uint32_t count; } header;
  HubKitEntry *rows = NULL;
  if (!nx_asset_read_range(&file, 0, &header, sizeof(header)) ||
      memcmp(header.magic, "FNXKIT02", 8) || !header.count || header.count > 8192u) goto failed;
  const size_t bytes = header.count * sizeof(*rows);
  rows = malloc(bytes);
  if (!rows || !nx_asset_read_range(&file, sizeof(header), rows, bytes)) goto failed;
  for (unsigned i = 0; i < header.count; ++i) {
    if ((i && rows[i-1].key >= rows[i].key) || !rows[i].size ||
        rows[i].offset < sizeof(header) + bytes || rows[i].offset > file.size ||
        rows[i].size > file.size - rows[i].offset) goto failed;
  }
  hub_banks.kits = file;
  hub_banks.directory = rows;
  hub_banks.count = header.count;
  return 1;
failed:
  free(rows);
  fclose(file.file);
  return 0;
}

static int hub_model_kit(uint32_t key, uint8_t *pixels, size_t bytes) {
  if (!hub_kit_open()) return 0;
  const int palette = key >= 1u && key <= 6u && bytes == HUB_SKIN_BYTES;
  if (palette) {
    for (unsigned i = 0; i < 2; ++i) {
      if (hub_banks.skin_key[i] != key) continue;
      memcpy(pixels, hub_banks.skin[i], bytes);
      return 1;
    }
  }
  unsigned low = 0, high = hub_banks.count;
  while (low < high) {
    const unsigned mid = low + (high - low) / 2u;
    if (hub_banks.directory[mid].key < key) low = mid + 1u;
    else high = mid;
  }
  if (low == hub_banks.count) return 0;
  const HubKitEntry entry = hub_banks.directory[low];
  if (entry.key != key || entry.size > bytes + 1024u) return 0;
  uint8_t *compressed = malloc(entry.size);
  unsigned long length = bytes;
  const int valid = compressed && nx_asset_read_range(&hub_banks.kits, entry.offset, compressed, entry.size) &&
      uncompress(pixels, &length, compressed, entry.size) == Z_OK && length == bytes;
  free(compressed);
  if (valid && palette) {
    const unsigned i = hub_banks.replace;
    if (!hub_banks.skin[i]) hub_banks.skin[i] = malloc(bytes);
    if (hub_banks.skin[i]) {
      memcpy(hub_banks.skin[i], pixels, bytes);
      hub_banks.skin_key[i] = key;
      hub_banks.replace ^= 1u;
    }
  }
  return valid;
}

static int hub_model_block(const NxAssetFile *file, unsigned slot, HubModel *model,
                           uint32_t id, uint32_t *skin) {
  const ExhibitionPreviewEntry *entry=exhibition_preview_entry(id);
  if (!entry) return 0;
  unsigned long size=entry->raw_size;
  uint8_t *data=malloc(size);
  if (!data) return 0;
  model->blocks[slot/2u]=data;
  if (!id && hub_banks.body && size == hub_banks.body_bytes) {
    memcpy(data, hub_banks.body, size);
  } else {
    uint8_t *compressed=malloc(entry->size);
    const int decoded=compressed &&
        nx_asset_read_range(file,entry->offset,compressed,entry->size) &&
        uncompress(data,&size,compressed,entry->size)==Z_OK && size==entry->raw_size;
    free(compressed);
    if (!decoded || size<8u) return 0;
  }
  uint32_t meta[2];
  memcpy(meta,data,sizeof(meta));
  if (id ? (!meta[0] || meta[0]>6u || !meta[1] || meta[1]>2u) : (meta[0] || meta[1]!=2u)) return 0;
  size_t offset=sizeof(meta);
  for (unsigned part=slot;part<slot+meta[1];++part) {
    uint32_t header[4];
    if (size-offset<sizeof(header)) return 0;
    memcpy(header,data+offset,sizeof(header));
    offset+=sizeof(header);
    HubPart *p=&model->part[part];
    p->count=header[0]; p->joints=header[1]; p->width=header[2]; p->height=header[3];
    if (!p->count || p->count%3u || p->count>48000u || !p->joints ||
        p->joints>EXHIBITION_PREVIEW_JOINTS || p->width>512u || p->height>512u ||
        (part ? (!p->width || !p->height) : (p->width || p->height))) return 0;
    const size_t vertices=p->count*sizeof(HubVertex);
    const size_t track=p->joints*12u*exhibition_preview_pose_count()*sizeof(float);
    const size_t texture=p->width*p->height*4u;
    if (vertices+track+texture>size-offset) return 0;
    p->vertices=(const HubVertex *)(data+offset);
    p->track=(const float *)(data+offset+vertices);
    p->pixels=data+offset+vertices+track;
    for (uint32_t i=0;i<p->count;++i)
      for (unsigned j=0;j<4u;++j) if (p->vertices[i].joints[j]>=p->joints) return 0;
    offset+=vertices+track+texture;
  }
  *skin=meta[0];
  if (offset != size) return 0;
  if (!id && !hub_banks.body && size <= 512u*1024u) {
    hub_banks.body = malloc(size);
    if (hub_banks.body) {
      memcpy(hub_banks.body, data, size);
      hub_banks.body_bytes = size;
    }
  }
  return 1;
}

static int hub_model_custom_head(HubModel *model, const CyolPlayer *player) {
  MiniPlayerPreview head = {0};
  if (!mini_player_preview_load_head(&head, MINI_PREVIEW_MESH_PATH, player->face, player->hair))
    return 0;
  const unsigned pose_count = exhibition_preview_pose_count();
  const size_t track_bytes = pose_count * 12u * sizeof(float);
  const size_t texture_bytes = MINI_PREVIEW_TEXTURE_SIZE * MINI_PREVIEW_TEXTURE_SIZE * 4u;
  // Story heads are baked in a standing pose. Two rigid transforms align
  // their neck and eye line to the native Exhibition HOME and AWAY poses.
  static const float align[2][12] = {
    {-.9937f,-.0572f,.0966f,.0683f, -.0796f,.9658f,-.2469f,.0653f, .0792f,.2530f,.9642f,-.4798f},
    {-.9292f,-.1551f,-.3356f,.2683f, -.0586f,.9581f,-.2803f,.0726f, -.3650f,.2408f,.8993f,-.3788f},
  };
  static const float skin_tint[6][3] = {
    {1.f,1.f,1.f}, {.93f,.87f,.82f}, {.81f,.72f,.65f},
    {.66f,.55f,.46f}, {.53f,.42f,.34f}, {.43f,.33f,.27f},
  };
  size_t bytes = 0;
  for (unsigned i = 2; i < HUB_PARTS; ++i)
    if (head.parts[i].vertices)
      bytes += head.assets[head.parts[i].asset].count * sizeof(HubVertex) + track_bytes + texture_bytes;
  model->blocks[2] = malloc(bytes);
  if (!model->blocks[2]) {
    mini_player_preview_free(&head);
    return 0;
  }
  uint8_t *cursor = model->blocks[2];
  for (unsigned i = 2; i < HUB_PARTS; ++i) {
    const MiniPreviewPart *part = &head.parts[i];
    if (!part->vertices) continue;
    const unsigned count = head.assets[part->asset].count;
    HubVertex *vertices = (HubVertex *)cursor;
    float *track = (float *)(vertices + count);
    uint8_t *pixels = (uint8_t *)track + track_bytes;
    for (unsigned v = 0; v < count; v += 3u) {
      const MiniPreviewVertex *a = part->vertices + v, *b = a + 1, *c = a + 2;
      const float ab[3] = {b->x - a->x, b->y - a->y, b->z - a->z};
      const float ac[3] = {c->x - a->x, c->y - a->y, c->z - a->z};
      const float normal[3] = {ab[1]*ac[2] - ab[2]*ac[1],
          ab[2]*ac[0] - ab[0]*ac[2], ab[0]*ac[1] - ab[1]*ac[0]};
      const float length = sqrtf(normal[0]*normal[0] + normal[1]*normal[1] + normal[2]*normal[2]);
      for (unsigned j = 0; j < 3u; ++j) {
        const MiniPreviewVertex *p = a + j;
        HubVertex *out = vertices + v + j;
        *out = (HubVertex){.position = {p->x,p->y,p->z}, .uv = {p->u,p->v},
            .weights = {255,0,0,0}};
        if (length > 1e-6f) {
          for (unsigned axis = 0; axis < 3u; ++axis) out->normal[axis] = normal[axis] / length;
        } else {
          out->normal[2] = 1.f;
        }
      }
    }
    for (unsigned pose = 0; pose < pose_count; ++pose)
      memcpy(track + pose * 12u, align[pose == exhibition_preview_idle_pose(1)], sizeof(align[0]));
    memcpy(pixels, part->texture, texture_bytes);
    const float *tone = skin_tint[player->skin];
    const int generic_face = i == 2u && part->asset == 2u;
    for (size_t byte = 0; byte < texture_bytes; byte += 4u) {
      for (unsigned channel = 0; channel < 3u; ++channel) {
        if (i == 3u) pixels[byte + channel] = (uint8_t)(pixels[byte + channel] * .20f);
        else if (generic_face) pixels[byte + channel] = (uint8_t)(pixels[byte + channel] * tone[channel]);
      }
    }
    model->part[i] = (HubPart){count, 1u, MINI_PREVIEW_TEXTURE_SIZE,
        MINI_PREVIEW_TEXTURE_SIZE, vertices, track, pixels};
    cursor = pixels + texture_bytes;
  }
  mini_player_preview_free(&head);
  return 1;
}

static HubModel *hub_model_load(uint64_t key, const char **stage) {
  *stage = "allocation";
  HubModel *model = calloc(1, sizeof(*model));
  if (!model) return NULL;
  const uint32_t selected = (uint32_t)(key >> 32);
  const CyolTeam *custom = cyol_team((uint32_t)key);
  const unsigned member = selected & 255u, kind = selected >> 8;
  const CyolPlayer *profile = custom && member && member <= CYOL_PLAYERS && kind < CYOL_KITS
      ? &custom->players[member - 1u] : NULL;
  if (!hub_banks.models.file)
    hub_banks.models = nx_asset_open_production(EXHIBITION_PREVIEW_MODELS, 96u*1024u*1024u);
  const NxAssetFile file = hub_banks.models;
  uint32_t skin=0;
  if (!file.file) {
    *stage = "model bank open";
  } else {
    const int loaded = hub_model_block(&file, 0u, model, 0u, &skin) &&
        (profile ? hub_model_custom_head(model, profile) :
                   hub_model_block(&file, 2u, model, selected, &skin));
    *stage = loaded ? NULL : "model data";
  }
  const size_t kit_bytes=HUB_BODY_W*HUB_KIT_H*4u;
  // Uniform16 fills the first 384 rows of the native 512-row body atlas.
  // The corresponding skin map is the remaining 128 rows, at the original UVs.
  model->height = model->width = 1.f;
  if (!*stage && profile) {
    memcpy(model->kit, custom->kits[kind].pixels, kit_bytes);
    skin = (uint32_t)profile->skin + 1u;
    model->height = profile->height / 180.f;
    model->width = .85f + .15f * profile->weight / 75.f;
  } else if (!*stage && !hub_model_kit((uint32_t)key & 0xffffc1ffu, model->kit, kit_bytes))
    *stage = "uniform data";
  if (!*stage && !hub_model_kit(skin, model->kit + kit_bytes, sizeof(model->kit) - kit_bytes))
    *stage = "skin data";
  if (*stage) {
    hub_model_free(model);
    return NULL;
  }
  model->part[0].width=HUB_BODY_W;
  model->part[0].height=HUB_BODY_H;
  model->part[0].pixels=model->kit;
  model->key = key;
  return model;
}

static void hub_model_worker(void *unused) {
  (void)unused;
  uint64_t last[2] = {0};
  uint32_t last_epoch = 0;
  for (;;) {
    waitSingle(waiterForUEvent(&hub_worker.wake), UINT64_MAX);
    uint64_t work[2];
    mutexLock(&hub_worker.lock);
    memcpy(work, hub_worker.request, sizeof(work));
    const uint32_t epoch = hub_worker.epoch;
    mutexUnlock(&hub_worker.lock);
    if (epoch != last_epoch || !(work[0] | work[1])) hub_banks_close();
    for (unsigned side = 0; side < 2; ++side) {
      if (work[side] == last[side] && epoch == last_epoch) continue;
      mutexLock(&hub_worker.lock);
      const int wanted = hub_worker.request[side] == work[side] && hub_worker.epoch == epoch;
      mutexUnlock(&hub_worker.lock);
      if (!wanted) {
        last[side] = 0;
        continue;
      }
      const char *failure = NULL;
      HubModel *model = work[side] ? hub_model_load(work[side], &failure) : NULL;
      last[side] = work[side];
      mutexLock(&hub_worker.lock);
      HubModel *old = hub_worker.ready[side];
      const int current = hub_worker.request[side] == work[side] && hub_worker.epoch == epoch;
      hub_worker.ready[side] = current ? model : NULL;
      mutexUnlock(&hub_worker.lock);
      hub_model_free(old);
      if (!current) { hub_model_free(model); last[side] = 0; }
      else if (work[side] && failure) {
        char note[128];
        snprintf(note, sizeof(note), "%s player=%u uniform=%u side=%u", failure,
                 (uint32_t)(work[side] >> 32), (uint32_t)work[side], side);
        scene_runtime_note("exhibition preview",note);
      }
    }
    last_epoch = epoch;
  }
}

static void hub_model_request(const uint64_t keys[2], uint32_t epoch, HubModel *ready[2]) {
  static uint64_t published[2];
  static uint32_t published_epoch;
  if (!hub_worker.started && (keys[0] || keys[1])) {
    ueventCreate(&hub_worker.wake, true);
    Result rc = threadCreate(&hub_worker.thread, hub_model_worker, NULL, NULL, 0x18000, 0x32, -2);
    if (R_SUCCEEDED(rc)) {
      rc = threadStart(&hub_worker.thread);
      if (R_FAILED(rc)) threadClose(&hub_worker.thread);
    }
    hub_worker.started = R_SUCCEEDED(rc) ? 1 : -1;
    if (R_FAILED(rc)) {
      char note[64];
      snprintf(note, sizeof(note), "model worker failed result=0x%08x", (unsigned)rc);
      scene_runtime_note("exhibition preview", note);
    }
  }
  if (hub_worker.started != 1) return;
  const int changed = published_epoch != epoch || memcmp(keys, published, sizeof(published));
  mutexLock(&hub_worker.lock);
  if (changed) {
    memcpy(hub_worker.request, keys, sizeof(published));
    memcpy(published, keys, sizeof(published));
    hub_worker.epoch = published_epoch = epoch;
  }
  for (unsigned side = 0; side < 2; ++side) {
    if (!hub_worker.ready[side]) continue;
    ready[side] = hub_worker.ready[side];
    hub_worker.ready[side] = NULL;
    if (keys[0] || keys[1]) break;  /* Cap upload to one new model per swap. */
  }
  mutexUnlock(&hub_worker.lock);
  if (changed) ueventSignal(&hub_worker.wake);
}

typedef struct {
  GLuint image, buffer[HUB_PARTS], texture[HUB_PARTS];
  HubModel *asset;
  uint64_t key, drawn, pose_start;
} HubModelGl;

static struct {
  EGLContext context;
  uint32_t epoch;
  GLuint program, vao, framebuffer, depth;
  GLint position, normal, uv, joints, weights, palette, framing, breathing, physique;
  HubModelGl side[2];
  int attempted;
} hub_gl;

static const char hub_vs[] =
    "attribute vec3 p,n;attribute vec2 uv;attribute vec4 j,w;"
    "uniform vec4 bones[96];uniform vec3 framing;uniform vec2 breathing,physique;"
    "varying mediump vec2 v;varying mediump vec3 surface;"
    "vec3 apply(int b,vec4 q){int i=b*3;return vec3(dot(bones[i],q),dot(bones[i+1],q),dot(bones[i+2],q));}"
    "vec3 skin(vec4 q){return (apply(int(j.x),q)*w.x+apply(int(j.y),q)*w.y+"
    "apply(int(j.z),q)*w.z+apply(int(j.w),q)*w.w)/max(dot(w,vec4(1.)),.001);}"
    "vec3 turn(vec3 p){return vec3(framing.y*p.x+framing.z*p.z,p.y,framing.y*p.z-framing.z*p.x);}"
    "void main(){vec3 q=skin(vec4(p,1.));vec3 normal=normalize(skin(vec4(n,0.)));"
    "float upper=smoothstep(.90,1.24,q.y);"
    "q.yz+=breathing*upper;"
    "q.xy*=physique;q=turn(q);q.x+=framing.x;"
    "gl_Position=vec4(q.x*1.63,(.952-q.y)*1.004,-q.z*.50,1.-q.z*.070);"
    "v=uv;surface=turn(normal);}";
static const char hub_fs[] =
    "precision mediump float;uniform sampler2D tex;varying mediump vec2 v;varying mediump vec3 surface;"
    "void main(){vec4 c=texture2D(tex,v);if(c.a<.34)discard;vec3 n=normalize(surface);"
    "float key=max(dot(n,vec3(-.38,.61,.695)),0.);float fill=max(dot(n,vec3(.73,.36,.58)),0.);"
    "float rim=max(dot(n,vec3(.45,.64,-.62)),0.);"
    "float gleam=max(dot(n,vec3(-.21,.33,.921)),0.);gleam*=gleam;gleam*=gleam;gleam*=gleam;"
    "vec3 light=vec3(.64,.65,.68)+key*vec3(.34,.32,.30)+fill*.12+rim*vec3(.05,.07,.09);"
    "gl_FragColor=vec4(c.rgb*light+gleam*.040,1.);}";

static void hub_gl_texture(GLuint name, GLsizei width, GLsizei height, const void *rgba) {
  glBindTexture(GL_TEXTURE_2D, name);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, rgba ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
  if (rgba) glGenerateMipmap(GL_TEXTURE_2D);
}

static int hub_gl_init(void) {
  if (hub_gl.attempted) return hub_gl.program != 0;
  hub_gl.attempted = 1;
  GLuint vertex = compile_shader(GL_VERTEX_SHADER, hub_vs);
  GLuint fragment = compile_shader(GL_FRAGMENT_SHADER, hub_fs);
  if (!vertex || !fragment) {
    if (vertex) glDeleteShader(vertex);
    if (fragment) glDeleteShader(fragment);
    scene_runtime_note("exhibition preview", "shader compile failed");
    return 0;
  }
  GLuint program = glCreateProgram();
  glAttachShader(program, vertex);
  glAttachShader(program, fragment);
  glLinkProgram(program);
  glDeleteShader(vertex);
  glDeleteShader(fragment);
  GLint ok = 0;
  glGetProgramiv(program, GL_LINK_STATUS, &ok);
  if (!ok) {
    glDeleteProgram(program);
    scene_runtime_note("exhibition preview", "shader link failed");
    return 0;
  }
  hub_gl.position = glGetAttribLocation(program, "p");
  hub_gl.normal = glGetAttribLocation(program, "n");
  hub_gl.uv = glGetAttribLocation(program, "uv");
  hub_gl.joints = glGetAttribLocation(program, "j");
  hub_gl.weights = glGetAttribLocation(program, "w");
  hub_gl.palette = glGetUniformLocation(program, "bones[0]");
  hub_gl.framing = glGetUniformLocation(program, "framing");
  hub_gl.breathing = glGetUniformLocation(program, "breathing");
  hub_gl.physique = glGetUniformLocation(program, "physique");
  overlay_gen_vertex_arrays(1, &hub_gl.vao);
  glGenFramebuffers(1, &hub_gl.framebuffer);
  glGenRenderbuffers(1, &hub_gl.depth);
  glBindFramebuffer(GL_DRAW_FRAMEBUFFER, hub_gl.framebuffer);
  glBindRenderbuffer(GL_RENDERBUFFER, hub_gl.depth);
  glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT16, HUB_VIEW_W, HUB_VIEW_H);
  glFramebufferRenderbuffer(GL_DRAW_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, hub_gl.depth);
  for (unsigned side = 0; side < 2; ++side) {
    HubModelGl *gpu = &hub_gl.side[side];
    glGenTextures(1, &gpu->image);
    hub_gl_texture(gpu->image, HUB_VIEW_W, HUB_VIEW_H, NULL);
    glGenTextures(HUB_PARTS, gpu->texture);
    glGenBuffers(HUB_PARTS, gpu->buffer);
  }
  glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, hub_gl.side[0].image, 0);
  if (!hub_gl.vao || glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
    glDeleteProgram(program);
    scene_runtime_note("exhibition preview", "render target setup failed");
    return 0;
  }
  hub_gl.program = program;
  scene_runtime_note("exhibition preview", "472x720 render targets ready");
  return 1;
}

static void hub_gl_upload(HubModelGl *gpu, HubModel *asset) {
  for (unsigned i = 0; i < HUB_PARTS; ++i) {
    const HubPart *part = &asset->part[i];
    if (!part->count) continue;
    glBindBuffer(GL_ARRAY_BUFFER, gpu->buffer[i]);
    glBufferData(GL_ARRAY_BUFFER, part->count*sizeof(HubVertex), part->vertices, GL_STATIC_DRAW);
    hub_gl_texture(gpu->texture[i],part->width,part->height,part->pixels);
  }
  hub_model_free(gpu->asset);
  gpu->asset=asset;
  if ((gpu->key >> 32) != (asset->key >> 32)) gpu->pose_start = 0;
  gpu->key = asset->key;
  gpu->drawn = 0;
}

static const uint64_t hub_draw_interval_ns = 80000000ULL;

static const float *hub_intro_palette(const HubModelGl *gpu, unsigned side, uint64_t age) {
  if (cyol_team((uint32_t)gpu->key)) return NULL;
  const HubPart *part = &gpu->asset->part[0];
  const float *idle = part->track + exhibition_preview_idle_pose(side) * part->joints * 12u;
  return exhibition_preview_intro(side, part->joints, idle, age);
}

static uint64_t hub_draw_interval(const HubModelGl *gpu, unsigned side, uint64_t now) {
  return gpu->pose_start && hub_intro_palette(gpu, side, now - gpu->pose_start)
      ? 50000000ULL : hub_draw_interval_ns;
}

static void hub_gl_draw(HubModelGl *gpu, unsigned side, uint64_t now) {
  const unsigned pose = exhibition_preview_idle_pose(side);
  if (!gpu->pose_start) gpu->pose_start = now;
  const float *intro = hub_intro_palette(gpu, side, now - gpu->pose_start);
  const uint64_t period = side ? 4400000000ULL : 4100000000ULL;
  const float phase = 6.2831853f * ((float)(now % period) / (float)period) + side * .9f;
  const float breath = sinf(phase);
  glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, gpu->image, 0);
  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
  glUniform3f(hub_gl.framing,0.f,.99156f,side ? -.12963f : .12963f);
  glUniform2f(hub_gl.breathing,.002f*breath,.003f*breath);
  glUniform2f(hub_gl.physique, gpu->asset->width, gpu->asset->height);
  for (unsigned i = 0; i < HUB_PARTS; ++i) {
    const HubPart *part=&gpu->asset->part[i];
    if (!part->count) continue;
    const unsigned length=part->joints*12u;
    const float *idle = part->track + pose * length;
    glUniform4fv(hub_gl.palette, part->joints*3u, i == 0 && intro ? intro : idle);
    glBindTexture(GL_TEXTURE_2D, gpu->texture[i]);
    glBindBuffer(GL_ARRAY_BUFFER, gpu->buffer[i]);
    const GLsizei stride = sizeof(HubVertex);
    glVertexAttribPointer(hub_gl.position, 3, GL_FLOAT, GL_FALSE, stride, (const void *)0);
    glVertexAttribPointer(hub_gl.normal, 3, GL_FLOAT, GL_FALSE, stride, (const void *)offsetof(HubVertex,normal));
    glVertexAttribPointer(hub_gl.uv, 2, GL_FLOAT, GL_FALSE, stride, (const void *)offsetof(HubVertex,uv));
    glVertexAttribPointer(hub_gl.joints, 4, GL_UNSIGNED_BYTE, GL_FALSE, stride, (const void *)offsetof(HubVertex,joints));
    glVertexAttribPointer(hub_gl.weights, 4, GL_UNSIGNED_BYTE, GL_TRUE, stride, (const void *)offsetof(HubVertex,weights));
    glDrawArrays(GL_TRIANGLES, 0, part->count);
  }
  gpu->drawn = now;
}

/* Called inside the overlay's saved GL state. Model targets never sample or
 * read back the game framebuffer. Restore the state used by the UI pass. */
static void hub_preview_gl(const uint64_t keys[2], HubModel *ready[2], uint64_t now, uint32_t epoch) {
  EGLContext current = eglGetCurrentContext();
  if (current == EGL_NO_CONTEXT) return;
  if (current != hub_gl.context || epoch != hub_gl.epoch) {
    hub_model_free(hub_gl.side[0].asset);
    hub_model_free(hub_gl.side[1].asset);
    memset(&hub_gl, 0, sizeof(hub_gl));
    hub_gl.context = current;
    hub_gl.epoch = epoch;
  }
  int due = 0;
  for (unsigned side = 0; side < 2; ++side) {
    HubModelGl *gpu = &hub_gl.side[side];
    if (!keys[side]) continue;
    if (ready[side] && ready[side]->key == keys[side]) due = 1;
    if (gpu->key != keys[side]) continue;
    if (!gpu->drawn || now - gpu->drawn >= hub_draw_interval(gpu, side, now)) due = 1;
  }
  if (!due) return;

  enum { HUB_PIXEL_UNPACK_BUFFER = 0x88ec, HUB_PIXEL_UNPACK_BINDING = 0x88ef };
  GLint renderbuffer, depth_func, vao, viewport[4], unpack;
  GLboolean depth_mask;
  GLfloat clear[4], clear_depth, depth_range[2];
  glGetIntegerv(GL_RENDERBUFFER_BINDING, &renderbuffer);
  glGetIntegerv(GL_DEPTH_FUNC, &depth_func);
  glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vao);
  glGetIntegerv(GL_VIEWPORT, viewport);
  glGetBooleanv(GL_DEPTH_WRITEMASK, &depth_mask);
  glGetFloatv(GL_COLOR_CLEAR_VALUE, clear);
  glGetFloatv(GL_DEPTH_CLEAR_VALUE, &clear_depth);
  glGetFloatv(GL_DEPTH_RANGE, depth_range);
  glGetIntegerv(HUB_PIXEL_UNPACK_BINDING, &unpack);
  glBindBuffer(HUB_PIXEL_UNPACK_BUFFER, 0);
  if (hub_gl_init()) {
    glUseProgram(hub_gl.program);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, hub_gl.framebuffer);
    glViewport(0, 0, HUB_VIEW_W, HUB_VIEW_H);
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glDepthFunc(GL_LESS);
    glClearDepthf(1.f);
    glDepthRangef(0.f,1.f);
    glDisable(GL_BLEND);
    glClearColor(0.f, 0.f, 0.f, 0.f);
    overlay_bind_vertex_array(hub_gl.vao);
    glEnableVertexAttribArray(hub_gl.position);
    glEnableVertexAttribArray(hub_gl.normal);
    glEnableVertexAttribArray(hub_gl.uv);
    glEnableVertexAttribArray(hub_gl.joints);
    glEnableVertexAttribArray(hub_gl.weights);
    unsigned oldest = 2u;
    for (unsigned side = 0; side < 2; ++side) {
      HubModelGl *gpu = &hub_gl.side[side];
      if (!keys[side]) continue;
      if (ready[side] && ready[side]->key == keys[side] && gpu->key != keys[side]) {
        hub_gl_upload(gpu,ready[side]);
        ready[side]=NULL;
      }
      if (gpu->key != keys[side]) continue;
      const int redraw = !gpu->drawn || now - gpu->drawn >= hub_draw_interval(gpu, side, now);
      if (redraw && (oldest == 2u || gpu->drawn < hub_gl.side[oldest].drawn)) oldest = side;
    }
    // Alternate eligible models so two 720-line passes cannot land on one menu swap.
    if (oldest < 2u) hub_gl_draw(&hub_gl.side[oldest], oldest, now);
  }
  overlay_bind_vertex_array((GLuint)vao);
  glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
  glBindRenderbuffer(GL_RENDERBUFFER, (GLuint)renderbuffer);
  glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
  glClearColor(clear[0], clear[1], clear[2], clear[3]);
  glDepthMask(depth_mask);
  glDepthFunc((GLenum)depth_func);
  glClearDepthf(clear_depth);
  glDepthRangef(depth_range[0],depth_range[1]);
  glBindBuffer(HUB_PIXEL_UNPACK_BUFFER, (GLuint)unpack);
  glDisable(GL_DEPTH_TEST);
  glEnable(GL_BLEND);
  glUseProgram(gl.prog);
}
