#include "mini_soccer_audio.h"
#include "mini_soccer.h"

#if PES_MINI_SOCCER_EXPERIMENT
#include <stdlib.h>
#ifndef PESNX_MINI_AUDIO_HOST_TEST
#include <switch.h>
#include "runtime_assets.h"
#include "scene_runtime_log.h"
#endif
#include "mini_soccer_audio_mixer.h"
#include "mini_soccer_audio_catalog.h"

static MsaMixer mini_audio;
static uint32_t mini_audio_lock, mini_audio_ready, mini_audio_attempted;
static uint32_t mini_audio_live, mini_audio_field_q15 = 32768u;
static uint32_t mini_audio_output_noted;
static uint64_t mini_audio_published_ms;

static uint64_t mini_audio_hash(const uint8_t *data, size_t bytes) {
  uint64_t hash=UINT64_C(0xcbf29ce484222325);
  for (size_t i=0; i<bytes; ++i) hash=(hash^data[i])*UINT64_C(0x100000001b3);
  return hash;
}

void mini_soccer_audio_tick(int selected, int live, uint64_t now_ms) {
  if (selected && !mini_audio_attempted) {
    mini_audio_attempted=1u;
    size_t bytes=0;
    uint8_t *bank=nx_asset_read_production(MSA_BANK_PATH, MSA_MAX_BYTES, &bytes);
    MsaMixer verified={0};
    if (!bank || bytes != MSA_BANK_BYTES || mini_audio_hash(bank,bytes) != MSA_BANK_FNV ||
        !msa_bind(&verified,bank,(uint32_t)bytes)) {
      free(bank);
      scene_runtime_note("mini court audio", "Call bank absent or damaged; field SFX retained; no repeated load");
    } else if (__atomic_exchange_n(&mini_audio_lock,1u,__ATOMIC_ACQUIRE)) {
      free(bank);
      mini_audio_attempted=0u; /* Publication contention only, not a damaged-bank retry. */
    } else {
      mini_audio=verified; /* Immutable, validated, process-lifetime PCM source. */
      __atomic_store_n(&mini_audio_ready,1u,__ATOMIC_RELEASE);
      __atomic_store_n(&mini_audio_lock,0u,__ATOMIC_RELEASE);
      scene_runtime_note("mini court audio", "v134 sparse generated calls ready; one PCM voice; native field SFX unchanged");
    }
  }
  if (__atomic_exchange_n(&mini_audio_lock,1u,__ATOMIC_ACQUIRE)) return;
  mini_audio_live=selected && live;
  mini_audio_published_ms=now_ms;
  const int note_output=mini_audio.mixed_frames && !mini_audio_output_noted;
  if (note_output) mini_audio_output_noted=1u;
  __atomic_store_n(&mini_audio_lock,0u,__ATOMIC_RELEASE);
  if (note_output)
    scene_runtime_note("mini court audio", "Generated PCM consumed by existing AudioOut blend; device listening still required");
}

void mini_soccer_audio_field_gain(float volume) {
  if (!(volume >= 0.0f)) volume=0.0f; /* Also reject NaN before float -> integer. */
  if (volume > 1.0f) volume=1.0f;
  __atomic_store_n(&mini_audio_field_q15,(uint32_t)(volume*32768.0f),__ATOMIC_RELEASE);
}

void mini_soccer_audio_mix_pcm(int16_t *output, uint32_t frames, uint64_t now_ms) {
  if (!__atomic_load_n(&mini_audio_ready,__ATOMIC_ACQUIRE) ||
      __atomic_exchange_n(&mini_audio_lock,1u,__ATOMIC_ACQUIRE)) return;
  const uint32_t live=mini_audio_live && now_ms >= mini_audio_published_ms &&
      now_ms-mini_audio_published_ms <= 500u;
  msa_mix(&mini_audio,output,frames,live,
      __atomic_load_n(&mini_audio_field_q15,__ATOMIC_ACQUIRE),now_ms);
  __atomic_store_n(&mini_audio_lock,0u,__ATOMIC_RELEASE);
}
#else
void mini_soccer_audio_tick(int selected, int live, uint64_t now_ms) {
  (void)selected; (void)live; (void)now_ms;
}
void mini_soccer_audio_field_gain(float volume) { (void)volume; }
void mini_soccer_audio_mix_pcm(int16_t *output, uint32_t frames, uint64_t now_ms) {
  (void)output; (void)frames; (void)now_ms;
}
#endif
