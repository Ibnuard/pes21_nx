/* Sparse, one-shot court calls. No allocation, IO, decoder or native writes. */
#ifndef FNX_MINI_SOCCER_AUDIO_MIXER_H
#define FNX_MINI_SOCCER_AUDIO_MIXER_H
#include <stdint.h>
#include <string.h>

enum { MSA_MAX_CLIPS = 16, MSA_ATTACK = 240, MSA_RELEASE = 1440,
       MSA_RATE = 48000, MSA_MAX_BYTES = 2097152 };
typedef struct { uint32_t offset, frames; } MsaClip;
typedef struct {
  const uint8_t *bank;
  MsaClip clips[MSA_MAX_CLIPS];
  uint32_t count, random, live, playing, last, clip, position, release;
  uint32_t gain_left, gain_right;
  uint64_t next_ms, mixed_frames, started;
} MsaMixer;

static inline uint32_t msa_le32(const uint8_t *p) {
  return (uint32_t)p[0] | (uint32_t)p[1]<<8 | (uint32_t)p[2]<<16 | (uint32_t)p[3]<<24;
}
static inline int msa_bind(MsaMixer *m, const uint8_t *bank, uint32_t bytes) {
  if (!m || m->bank || !bank || bytes < 32u || bytes > MSA_MAX_BYTES ||
      memcmp(bank,"FNXCALL1",8) || msa_le32(bank+8) != MSA_RATE) return 0;
  const uint32_t count = msa_le32(bank+12);
  if (count < 2u || count > MSA_MAX_CLIPS || bytes < 16u+8u*count) return 0;
  uint32_t cursor = 16u+8u*count;
  for (uint32_t i=0; i<count; ++i) {
    const uint32_t offset=msa_le32(bank+16u+i*8u), frames=msa_le32(bank+20u+i*8u);
    if (offset != cursor || frames < 2400u || frames > 144000u ||
        (uint64_t)offset+(uint64_t)frames*2u > bytes) return 0;
    cursor += frames*2u;
  }
  if (cursor != bytes) return 0;
  for (uint32_t i=0; i<count; ++i)
    m->clips[i]=(MsaClip){msa_le32(bank+16u+i*8u),msa_le32(bank+20u+i*8u)};
  m->bank=bank; m->count=count; m->last=count; m->random=134u;
  return 1;
}
static inline uint32_t msa_random(MsaMixer *m) {
  uint32_t x=m->random ? m->random : 134u;
  x^=x<<13; x^=x>>17; x^=x<<5;
  return m->random=x;
}
static inline int16_t msa_clamp(int32_t x) {
  return (int16_t)(x>32767 ? 32767 : x < -32768 ? -32768 : x);
}
static inline void msa_mix(MsaMixer *m, int16_t *out, uint32_t frames,
                           uint32_t live, uint32_t field_gain, uint64_t now) {
  if (!m || !m->bank || !out || !frames) return;
  if (field_gain > 32768u) field_gain=32768u;
  live=!!live && !!field_gain;
  if (live && !m->live) {
    m->random^=(uint32_t)now;
    m->next_ms=now+3500u+msa_random(m)%3001u;
  } else if (!live && m->live && m->playing) {
    m->release=MSA_RELEASE;
  }
  m->live=live;
  if (live && !m->playing && now >= m->next_ms) {
    uint32_t clip=msa_random(m)%(m->last < m->count ? m->count-1u : m->count);
    if (m->last < m->count && clip >= m->last) ++clip;
    m->clip=clip; m->last=clip; m->playing=1u; m->position=0u; m->release=0u;
    const uint32_t gain=9000u+msa_random(m)%3501u;
    const uint32_t pan=22000u+msa_random(m)%10769u;
    m->gain_left=gain; m->gain_right=gain*pan/32768u;
    if (msa_random(m)&1u) { m->gain_left=m->gain_right; m->gain_right=gain; }
    ++m->started;
  }
  if (!m->playing) return; /* Exact native identity between calls. */
  const MsaClip c=m->clips[m->clip];
  for (uint32_t i=0; i<frames && m->playing; ++i) {
    const uint8_t *sample=m->bank+c.offset+m->position*2u;
    const int32_t value=(int16_t)((uint32_t)sample[0] | (uint32_t)sample[1]<<8);
    uint32_t envelope=m->position < MSA_ATTACK ? m->position*32768u/MSA_ATTACK : 32768u;
    const uint32_t remaining=c.frames-m->position;
    if (remaining < MSA_RELEASE && remaining*32768u/MSA_RELEASE < envelope)
      envelope=remaining*32768u/MSA_RELEASE;
    if (m->release && m->release*32768u/MSA_RELEASE < envelope)
      envelope=m->release*32768u/MSA_RELEASE;
    const int32_t shaped=(int32_t)((int64_t)value*envelope*field_gain/(INT64_C(32768)*32768));
    out[i*2u]=msa_clamp((int32_t)out[i*2u]+shaped*(int32_t)m->gain_left/32768);
    out[i*2u+1u]=msa_clamp((int32_t)out[i*2u+1u]+shaped*(int32_t)m->gain_right/32768);
    ++m->position; ++m->mixed_frames;
    if (m->position >= c.frames || (m->release && !--m->release)) {
      m->playing=0u;
      m->next_ms=now+7000u+msa_random(m)%7001u;
    }
  }
}
#endif
