#ifndef FNX_MINI_SOCCER_AUDIO_H
#define FNX_MINI_SOCCER_AUDIO_H
#include <stdint.h>

/* Game-thread publication. Loading happens once, before live playback. */
void mini_soccer_audio_tick(int selected, int live, uint64_t now_ms);
/* Observe the native field-SFX preference; never change the native bus. */
void mini_soccer_audio_field_gain(float volume);
/* Existing final 48 kHz stereo AudioOut path only. */
void mini_soccer_audio_mix_pcm(int16_t *output, uint32_t frames, uint64_t now_ms);
#endif
