#include "custom_leagues.h"
#include "runtime_assets.h"

enum {
  HEADER = 24, LOGO_BYTES = CYOL_LOGO_EDGE * CYOL_LOGO_EDGE * 4,
  KIT_BYTES = CYOL_KIT_W * CYOL_KIT_H * 4, MAX_PREVIEW = 128 * 1024,
  AVATAR_BYTES = CYOL_AVATAR_EDGE * CYOL_AVATAR_EDGE * 4,
  MAX_PAYLOAD = HEADER + CYOL_LEAGUES * (40 + LOGO_BYTES) +
      CYOL_TEAMS * (48 + LOGO_BYTES + CYOL_PLAYERS * (44 + 1 + AVATAR_BYTES) +
                    CYOL_KITS * (4 + KIT_BYTES + MAX_PREVIEW)),
};

static struct {
  unsigned league_count, team_count;
  CyolLeague leagues[CYOL_LEAGUES];
  CyolTeam teams[CYOL_TEAMS];
  const uint8_t *avatars[CYOL_TEAMS][CYOL_PLAYERS];
  void *bytes;
} cyol;
static uint32_t match_logical[2], match_native[2];

typedef struct { const uint8_t *next; size_t remaining; } Reader;

static const uint8_t *take(Reader *reader, size_t size) {
  if (size > reader->remaining) return NULL;
  const uint8_t *data = reader->next;
  reader->remaining -= size;
  reader->next += size;
  return data;
}

static int name_valid(const char *text, size_t size) {
  size_t i = 0;
  if (!text[0]) return 0;
  for (; i < size && text[i]; ++i) {
    const unsigned char c = text[i];
    if (c < 32u || c > 126u) return 0;
  }
  return i < size;
}

static int logo_valid(const uint8_t *data) {
  if (!data) return 0;
  unsigned transparent = 0, visible = 0;
  for (unsigned i = 3; i < LOGO_BYTES; i += 4) {
    transparent |= !data[i];
    visible |= data[i] != 0;
    if (transparent && visible) return 1;
  }
  return 0;
}

static int read_players(Reader *reader, CyolTeam *team) {
  unsigned starters = 0, keepers = 0;
  uint8_t numbers[100] = {0};
  for (unsigned index = 0; index < CYOL_PLAYERS; ++index) {
    const uint8_t *row = take(reader, 44);
    if (!row) return 0;
    CyolPlayer *player = &team->players[index];
    player->id = nx_asset_u32(row);
    memcpy(player->name, row + 4, sizeof(player->name));
    player->shirt = row[36]; player->role = row[37]; player->overall = row[38];
    player->height = row[39]; player->weight = row[40]; player->face = row[41];
    player->hair = row[42]; player->skin = row[43];
    if (!player->id || !name_valid(player->name, sizeof(player->name)) ||
        !player->shirt || player->shirt > 99 || numbers[player->shirt]++ ||
        player->role > 12 || player->overall < 40 || player->overall > 99 ||
        player->height < 150 || player->height > 210 || player->weight < 45 ||
        player->weight > 110 || player->skin > 5) return 0;
    for (unsigned previous = 0; previous < index; ++previous)
      if (team->players[previous].id == player->id) return 0;
    if (!player->role) {
      ++keepers;
      starters += index < 11;
    }
  }
  return !team->players[0].role && starters == 1 && keepers >= 2;
}

static int read_team(Reader *reader, unsigned index, unsigned leagues) {
  static const uint8_t png_magic[] = {137, 80, 78, 71, 13, 10, 26, 10};
  const uint8_t *row = take(reader, 48);
  if (!row) return 0;
  CyolTeam *team = &cyol.teams[index];
  const uint32_t id = nx_asset_u32(row);
  if (!id || id >= CYOL_TEAM_BASE) return 0;
  team->id = CYOL_TEAM_BASE | id;
  team->league = nx_asset_u32(row + 4);
  memcpy(team->name, row + 8, sizeof(team->name) - 4);
  memcpy(team->code, row + 44, sizeof(team->code));
  if (team->league >= leagues || !name_valid(team->name, 36) || team->code[3])
    return 0;
  for (unsigned n = 0; n < 3; ++n)
    if (team->code[n] < 'A' || team->code[n] > 'Z') return 0;
  for (unsigned i = 0; i < index; ++i)
    if (cyol.teams[i].id == team->id) return 0;
  team->logo = take(reader, LOGO_BYTES);
  if (!logo_valid(team->logo) || !read_players(reader, team)) return 0;
  for (unsigned i = 0; i < CYOL_KITS; ++i) {
    const uint8_t *length = take(reader, 4);
    if (!length) return 0;
    CyolKit *kit = &team->kits[i];
    kit->preview_size = nx_asset_u32(length);
    if (kit->preview_size < 33u || kit->preview_size > MAX_PREVIEW) return 0;
    kit->pixels = take(reader, KIT_BYTES);
    kit->preview = take(reader, kit->preview_size);
    if (!kit->pixels || !kit->preview ||
        memcmp(kit->preview, png_magic, sizeof(png_magic))) return 0;
  }
  CyolLeague *league = &cyol.leagues[team->league];
  league->teams[league->count++] = team->id;
  return 1;
}

static int read_avatars(Reader *reader, unsigned teams) {
  for (unsigned team = 0; team < teams; ++team) {
    for (unsigned member = 0; member < CYOL_PLAYERS; ++member) {
      const uint8_t *present = take(reader, 1u);
      if (!present || *present > 1u) return 0;
      if (!*present) continue;
      const uint8_t *pixels = take(reader, AVATAR_BYTES);
      if (!pixels) return 0;
      cyol.avatars[team][member] = pixels;
    }
  }
  return 1;
}

int cyol_load(const char *path) {
  if (cyol.bytes) return 1;
  FILE *file = fopen(path, "rb");
  if (!file) return 0;
  const long length = fseek(file, 0, SEEK_END) ? -1 : ftell(file);
  uint8_t *data = length > HEADER && length <= MAX_PAYLOAD ? malloc((size_t)length) : NULL;
  const int read = data && !fseek(file, 0, SEEK_SET) &&
      fread(data, 1, (size_t)length, file) == (size_t)length;
  fclose(file);
  if (!read || memcmp(data, "FNXCYL0", 7) || (data[7] != '1' && data[7] != '2')) goto invalid;
  const unsigned leagues = nx_asset_u32(data + 8);
  const unsigned teams = nx_asset_u32(data + 12);
  if (!leagues || leagues > CYOL_LEAGUES || !teams || teams > CYOL_TEAMS ||
      nx_asset_u64(data + 16) != nx_asset_hash(data + HEADER, (size_t)length - HEADER))
    goto invalid;
  Reader reader = {data + HEADER, (size_t)length - HEADER};
  for (unsigned i = 0; i < leagues; ++i) {
    const uint8_t *name = take(&reader, 40);
    if (!name || !name_valid((const char *)name, 40)) goto invalid;
    memcpy(cyol.leagues[i].name, name, 40);
    cyol.leagues[i].logo = take(&reader, LOGO_BYTES);
    if (!logo_valid(cyol.leagues[i].logo)) goto invalid;
  }
  for (unsigned i = 0; i < teams; ++i)
    if (!read_team(&reader, i, leagues)) goto invalid;
  for (unsigned i = 0; i < leagues; ++i)
    if (!cyol.leagues[i].count) goto invalid;
  if (data[7] == '2' && !read_avatars(&reader, teams)) goto invalid;
  if (reader.remaining) goto invalid;
  cyol.bytes = data;
  cyol.league_count = leagues;
  cyol.team_count = teams;
  return 1;
invalid:
  free(data);
  memset(&cyol, 0, sizeof(cyol));
  return -1;
}

unsigned cyol_league_count(void) { return cyol.league_count; }
unsigned cyol_team_count(void) { return cyol.team_count; }

const CyolLeague *cyol_league(unsigned index) {
  return index < cyol.league_count ? &cyol.leagues[index] : NULL;
}

const CyolTeam *cyol_team(uint32_t id) {
  if (!(id & CYOL_TEAM_BASE)) return NULL;
  for (unsigned i = 0; i < cyol.team_count; ++i)
    if (cyol.teams[i].id == id) return &cyol.teams[i];
  return NULL;
}

const uint8_t *cyol_logo(unsigned index) {
  if (index < cyol.league_count) return cyol.leagues[index].logo;
  index -= cyol.league_count;
  return index < cyol.team_count ? cyol.teams[index].logo : NULL;
}

unsigned cyol_team_logo(uint32_t id) {
  const CyolTeam *team = cyol_team(id);
  return team ? cyol.league_count + (unsigned)(team - cyol.teams) : UINT32_MAX;
}

uint32_t cyol_portrait_id(const CyolTeam *team, const CyolPlayer *player) {
  const unsigned club = (unsigned)(team - cyol.teams);
  const unsigned member = (unsigned)(player - team->players);
  return cyol.avatars[club][member]
      ? CYOL_PORTRAIT_DEFAULT - 1u - (club * CYOL_PLAYERS + member)
      : CYOL_PORTRAIT_DEFAULT;
}

const uint8_t *cyol_avatar(uint32_t portrait_id) {
  if (!cyol_is_portrait(portrait_id) || portrait_id == CYOL_PORTRAIT_DEFAULT) return NULL;
  const unsigned index = CYOL_PORTRAIT_DEFAULT - 1u - portrait_id;
  return cyol.avatars[index / CYOL_PLAYERS][index % CYOL_PLAYERS];
}

int cyol_admit_match(const uint32_t selected[2], const uint32_t physical[2],
                     const uint32_t *available, size_t count) {
  uint32_t carriers[2] = {0, 0};
  if (!cyol_plan_carriers(selected, physical, available, count, carriers)) return 0;
  for (unsigned side = 0; side < 2; ++side) {
    __atomic_store_n(&match_native[side], carriers[side], __ATOMIC_RELAXED);
    __atomic_store_n(&match_logical[side], carriers[side] ? selected[side] : 0, __ATOMIC_RELEASE);
  }
  return 1;
}

void cyol_clear_match(void) {
  for (unsigned side = 0; side < 2; ++side)
    __atomic_store_n(&match_logical[side], 0u, __ATOMIC_RELEASE);
}

uint32_t cyol_native_team(uint32_t logical) {
  if (!(logical & CYOL_TEAM_BASE)) return 0;
  for (unsigned side = 0; side < 2; ++side)
    if (__atomic_load_n(&match_logical[side], __ATOMIC_ACQUIRE) == logical)
      return __atomic_load_n(&match_native[side], __ATOMIC_RELAXED);
  return 0;
}

const CyolTeam *cyol_match_team(unsigned side) {
  return side < 2 ? cyol_team(__atomic_load_n(&match_logical[side], __ATOMIC_ACQUIRE)) : NULL;
}

const CyolTeam *cyol_match_team_by_native(uint32_t native) {
  if (!native) return NULL;
  for (unsigned side = 0; side < 2; ++side) {
    const CyolTeam *team = cyol_match_team(side);
    if (team && __atomic_load_n(&match_native[side], __ATOMIC_RELAXED) == native) return team;
  }
  return NULL;
}

const CyolKit *cyol_match_kit(unsigned side, unsigned kind) {
  const CyolTeam *team = cyol_match_team(side);
  return team && kind < CYOL_KITS ? &team->kits[kind] : NULL;
}

int cyol_plan_carriers(const uint32_t selected[2], const uint32_t physical[2],
                       const uint32_t *available, size_t count, uint32_t carriers[2]) {
  uint32_t chosen[2] = {0, 0};
  if (selected[0] == selected[1]) return 0;
  for (unsigned side = 0; side < 2; ++side) {
    if (!cyol_team(selected[side])) continue;
    for (size_t i = 0; i < count; ++i) {
      const uint32_t id = available[i];
      if (id && id != physical[side ^ 1u] && id != chosen[0]) {
        chosen[side] = id;
        break;
      }
    }
    if (!chosen[side]) return 0;
  }
  memcpy(carriers, chosen, sizeof(chosen));
  return 1;
}
