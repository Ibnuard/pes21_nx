#include <stdint.h>
#include <string.h>

void pes_mini_story_used_shirts(uint32_t team, uint8_t used[100]) {
  (void)team;
  memset(used, 0, 100u);
  used[27] = 1u;
}
