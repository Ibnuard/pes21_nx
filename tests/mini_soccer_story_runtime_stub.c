#include <stdint.h>
#include <string.h>

unsigned pes_mini_story_team_rating(uint32_t team) { return 60u + team % 26u; }

void pes_mini_story_used_shirts(uint32_t team, uint8_t used[100]) {
  (void)team;
  memset(used, 0, 100u);
  used[27] = 1u;
}
