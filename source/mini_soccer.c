#include "mini_soccer.h"

static uint32_t mini_soccer_capabilities;
static uint32_t mini_soccer_selected;

int mini_soccer_active(void) {
  return PES_MINI_SOCCER_EXPERIMENT &&
      __atomic_load_n(&mini_soccer_selected, __ATOMIC_ACQUIRE) != 0u;
}

int mini_soccer_available(void) {
  return PES_MINI_SOCCER_EXPERIMENT &&
      (__atomic_load_n(&mini_soccer_capabilities, __ATOMIC_ACQUIRE) &
       MINI_SOCCER_REQUIRED_CAPS) == MINI_SOCCER_REQUIRED_CAPS;
}

int mini_soccer_begin(void) {
  const int ready = mini_soccer_available();
  __atomic_store_n(&mini_soccer_selected, ready ? 1u : 0u, __ATOMIC_RELEASE);
  return ready;
}

void mini_soccer_end(void) {
  __atomic_store_n(&mini_soccer_selected, 0u, __ATOMIC_RELEASE);
}

void mini_soccer_set_capability(uint32_t capability, int available) {
  capability &= MINI_SOCCER_REQUIRED_CAPS;
  if (available)
    __atomic_fetch_or(&mini_soccer_capabilities, capability, __ATOMIC_RELEASE);
  else {
    __atomic_fetch_and(&mini_soccer_capabilities, ~capability, __ATOMIC_RELEASE);
    mini_soccer_end();
  }
}
