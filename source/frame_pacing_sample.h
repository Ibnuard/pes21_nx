#ifndef PESNX_FRAME_PACING_SAMPLE_H
#define PESNX_FRAME_PACING_SAMPLE_H
#include <stdint.h>
#include "near_camera_policy.h"
typedef struct {
  uint64_t previous, total, worst;
  uint64_t intervals[NX_NEAR_BINS];
  uint32_t frames, over20, over30, session, weather, season;
  uint32_t day, stadium, day_lite;
  int32_t cascades;
} NxFramePacingSample;
/* Presentation intervals, NOT GPU time or simulation FPS. No I/O in play. */
static inline void nx_frame_pacing_add(NxFramePacingSample *s,uint64_t now) {
  if(s->previous && now>s->previous) {
    uint64_t dt=now-s->previous;
    s->total+=dt;++s->frames;
    ++s->intervals[nx_interval_bin(dt)];
    if(dt>s->worst)s->worst=dt;
    s->over20+=dt>20000000u;s->over30+=dt>30000000u;
  }
  s->previous=now;
}
static inline uint64_t nx_frame_pacing_upper(const NxFramePacingSample *s, unsigned percent) {
  return nx_interval_quantile_upper(s->intervals, s->frames, s->worst, percent);
}
#endif
