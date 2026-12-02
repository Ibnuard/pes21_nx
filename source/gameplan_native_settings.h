#ifndef PES21_GAMEPLAN_NATIVE_SETTINGS_H
#define PES21_GAMEPLAN_NATIVE_SETTINGS_H

#include <math.h>
#include <stdint.h>

/* PES21's native FreeKickKind/SetPieceTaker enum includes a second FK taker
 * at index 2. The editor's five labels are not native enum ordinals. */
static inline uint32_t fnx_gameplan_taker_kind(uint32_t row) {
  static const uint8_t kinds[5] = {4u, 3u, 0u, 1u, 5u};
  return row >= 1u && row <= 5u ? kinds[row - 1u] : 0xffu;
}

static inline uint32_t fnx_gameplan_role_member(const uint8_t settings[52],
                                                uint32_t row) {
  if (!settings || row > 8u) return 0xffu;
  const uint32_t offset = row == 0u ? 49u : row <= 5u
      ? 40u + fnx_gameplan_taker_kind(row) : 40u + row;
  return settings[offset];
}

/* Match's normal set-play selection uses these native restart kinds and
 * free-kick distance thresholds. Farther restarts use position-based selection. */
static inline uint32_t fnx_gameplan_restart_taker_kind(uint32_t restart,
    uint32_t phase, int direction, float x, float z, float half_length) {
  if (restart == 6u) return phase == 9u ? 0xffu : 5u;
  if ((direction != -1 && direction != 1) || !isfinite(z)) return 0xffu;
  if (restart == 4u) return z * (float)direction > 0.0f ? 4u : 3u;
  if (restart != 5u || !(half_length > 0.0f) || !isfinite(half_length))
    return 0xffu;
  const float dx = x - half_length * (float)direction;
  const float distance = sqrtf(dx * dx + z * z);
  return distance < 32.0f ? 1u : distance < 60.0f ? 0u : 0xffu;
}

/* Only the registered orders [0..registered-1] address the eighteen squad
 * member keys. The remainder of the forty-entry native appointment table
 * may contain full-roster indices 18..39. They are not registered MemberIds.
 * Duties [40..49] are MemberIds; flags [50..51] remain untouched. */
static inline int fnx_gameplan_rekey_member_settings(uint8_t settings[52],
    const uint8_t remap[18], uint32_t registered) {
  if (!settings || !remap || registered < 11u || registered > 18u) return 0;
  for (uint32_t i = 0u; i < 50u; i++) {
    if (i >= registered && i < 40u) continue;
    const uint32_t member = settings[i];
    if (member != 0xffu &&
        (member >= registered || remap[member] >= registered)) return 0;
  }
  for (uint32_t i = 0u; i < 50u; i++) {
    if (i >= registered && i < 40u) continue;
    if (settings[i] != 0xffu) settings[i] = remap[settings[i]];
  }
  return 1;
}

#endif
