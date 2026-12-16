#ifndef FNX_CUSTOM_LEAGUES_H
#define FNX_CUSTOM_LEAGUES_H

#include <stddef.h>
#include <stdint.h>

enum {
  CYOL_LEAGUES = 4, CYOL_TEAMS = 12, CYOL_PLAYERS = 18, CYOL_KITS = 3,
  CYOL_LOGO_EDGE = 128, CYOL_KIT_W = 256, CYOL_KIT_H = 384,
  CYOL_AVATAR_EDGE = 64,
  CYOL_TEAM_BASE = 0x40000000u,
};

typedef struct {
  uint32_t id;
  char name[32];
  uint8_t shirt, role, overall, height, weight, face, hair, skin;
} CyolPlayer;

typedef struct {
  const uint8_t *pixels, *preview;
  uint32_t preview_size;
} CyolKit;

typedef struct {
  uint32_t id, league;
  char name[40], code[4];
  const uint8_t *logo;
  CyolPlayer players[CYOL_PLAYERS];
  CyolKit kits[CYOL_KITS];
} CyolTeam;

/* Reserve portrait keys just below the dynamic Story portrait key. */
#define CYOL_PORTRAIT_DEFAULT (UINT32_MAX - 1u)
#define CYOL_PORTRAIT_MIN (CYOL_PORTRAIT_DEFAULT - CYOL_TEAMS * CYOL_PLAYERS)

static inline int cyol_is_portrait(uint32_t id) {
  return id >= CYOL_PORTRAIT_MIN && id <= CYOL_PORTRAIT_DEFAULT;
}

typedef struct {
  char name[40];
  const uint8_t *logo;
  uint32_t count, teams[CYOL_TEAMS];
} CyolLeague;

/* Load once at startup; published pointers are immutable for both UI threads. */
int cyol_load(const char *path);
unsigned cyol_league_count(void);
unsigned cyol_team_count(void);
const CyolLeague *cyol_league(unsigned index);
const CyolTeam *cyol_team(uint32_t id);
const uint8_t *cyol_logo(unsigned index);
unsigned cyol_team_logo(uint32_t id);
uint32_t cyol_portrait_id(const CyolTeam *team, const CyolPlayer *player);
const uint8_t *cyol_avatar(uint32_t portrait_id);
int cyol_admit_match(const uint32_t selected[2], const uint32_t physical[2],
                     const uint32_t *available, size_t count);
void cyol_clear_match(void);
uint32_t cyol_native_team(uint32_t logical);
const CyolTeam *cyol_match_team(unsigned side);
const CyolTeam *cyol_match_team_by_native(uint32_t native);
const CyolKit *cyol_match_kit(unsigned side, unsigned kind);
/* Reserve native storage per fixture. Zeroes mean the relevant side is stock. */
int cyol_plan_carriers(const uint32_t selected[2], const uint32_t physical[2],
                       const uint32_t *available, size_t count, uint32_t carriers[2]);

#endif
