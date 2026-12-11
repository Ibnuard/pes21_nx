/* imports.c -- .so import resolution
 *
 * Copyright (C) 2021 fgsfds, Andy Nguyen
 *
 * This software may be modified and distributed under the terms
 * of the MIT license.  See the LICENSE file for details.
 *
 * Serves both libGame.so and the C++ runtime donor (the APK's libopenal.so).
 * C++ runtime symbols (std::*, __cxa_*) resolve module-to-module from the donor,
 * not here. The table takes priority during resolution (see so_resolve_symbol).
 */

#define _GNU_SOURCE // vasprintf and friends

#include <stdlib.h>
#include <stdio.h>
#include <stdint.h>
#include <stdarg.h>
#include <string.h>
#include <unistd.h>
#include <assert.h>
#include <errno.h>
#include <wchar.h>
#include <wctype.h>
#include <ctype.h>
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <semaphore.h>
#include <setjmp.h>
#include <signal.h>
#include <time.h>
#include <dirent.h>
#include <locale.h>
#include <sys/time.h>
#include <sys/stat.h>
#include <sys/reent.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <sys/resource.h>
#include <netdb.h>
#include <net/if.h>
#include <arpa/inet.h>
#include <EGL/egl.h>
#include <GLES2/gl2.h>
#include <AL/al.h>
#include <AL/alc.h>
#include <mpg123.h>
#include <zlib.h>
#include <switch.h>

#include "aaudio_shim.h"
#include "android_shim.h"
#include "config.h"
#include "so_util.h"
#include "util.h"
#include "libc_shim.h"
#include "overlay.h"
#include "perf_trace.h"
#include "perf_match.h"
#include "stadium_catalog.h"
#include "stadium_lighting_policy.h"
#include "stadium_environment.h"
#include "stadium_roof_profiles.h"
#include "stadium_shell_clip.h"
#include "stadium_atmosphere.h"
#include "ue4_hooks.h"
#include "scene_runtime_log.h"
#include "gl_upload_budget.h"
#include "near_camera_trace.h"
static __thread NxUploadBudget gl_upload_budget;
#ifdef NEAR_CAMERA_TRACE
static uint64_t nx_near_now(void) { return armTicksToNs(armGetSystemTick()); }
#define NX_NEAR_BEGIN() const uint64_t nx_near_start=nx_near_now()
#define NX_NEAR_DRAW(count) nx_near_draw(nx_near_start,nx_near_now(),(count))
#define NX_NEAR_UPLOAD(bytes,mapped) nx_near_upload(nx_near_now()-nx_near_start,(bytes),(mapped))
#define NX_NEAR_BLEND(skipped) nx_near_blend(skipped)
#else
#define NX_NEAR_BEGIN() ((void)0)
#define NX_NEAR_DRAW(count) ((void)0)
#define NX_NEAR_UPLOAD(bytes,mapped) ((void)0)
#define NX_NEAR_BLEND(skipped) ((void)0)
#endif
#ifdef DEBUG_LOG
#include "stadium_diagnostic_policy.h"
static void stadium_diag_forget(GLuint program);
#endif

extern uintptr_t __stack_chk_fail;
extern so_module avs_mod;
extern so_module afp_mod;
extern so_module ue4_mod;

static char *__ctype_ = (char *)&_ctype_;

static uint64_t __stack_chk_guard_fake = 0x4242424242424242;
static volatile int late_sync_trace;
static inline void *mc_thread_key(void);

#define SYNC_TRACE_SLOTS 128
typedef struct {
  void *tls;
  void *object;
  void *caller;
} SyncTraceEntry;

static int sync_trace_once(SyncTraceEntry *entries, void *object,
                           void *caller) {
  void *tls = mc_thread_key();
  for (int i = 0; i < SYNC_TRACE_SLOTS; i++) {
    void *current = __atomic_load_n(&entries[i].object, __ATOMIC_ACQUIRE);
    if (current == object && entries[i].tls == tls &&
        entries[i].caller == caller)
      return 0;
  }
  for (int i = 0; i < SYNC_TRACE_SLOTS; i++) {
    void *expected = NULL;
    if (__atomic_compare_exchange_n(&entries[i].object, &expected, object, 0,
                                    __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
      entries[i].tls = tls;
      entries[i].caller = caller;
      return 1;
    }
  }
  return 0;
}

static int __cxa_atexit_fake(void (*destructor)(void *), void *object,
                             void *dso_handle) {
  (void)destructor;
  (void)object;
  (void)dso_handle;
  return 0;
}

static int clock_gettime_android(int clock_id, struct timespec *ts) {
  if (!ts) {
    errno = EFAULT;
    return -1;
  }

  // Bionic numbers REALTIME as 0 and MONOTONIC as 1, unlike newlib. Build
  // monotonic clocks from the hardware counter so RAW/BOOTTIME variants are
  // also available to CRI without depending on newlib's clock-id support.
  if (clock_id == 0 || clock_id == 5 || clock_id == 8) {
    struct timeval tv;
    if (gettimeofday(&tv, NULL) < 0)
      return -1;
    ts->tv_sec = tv.tv_sec;
    ts->tv_nsec = tv.tv_usec * 1000L;
  } else if ((clock_id >= 1 && clock_id <= 4) || clock_id == 6 ||
             clock_id == 7 || clock_id == 9) {
    const uint64_t ticks = armGetSystemTick();
    const uint64_t frequency = armGetSystemTickFreq();
    ts->tv_sec = ticks / frequency;
    ts->tv_nsec = (long)(((ticks % frequency) * 1000000000ULL) / frequency);
  } else {
    errno = EINVAL;
    return -1;
  }

#ifdef DEBUG_LOG
  static volatile unsigned int trace_count;
  if (__sync_fetch_and_add(&trace_count, 1) < 12)
    debugPrintf("clock_gettime_android(%d) -> %lld.%09ld\n", clock_id,
                (long long)ts->tv_sec, ts->tv_nsec);
#endif
  return 0;
}

static void game_termination_trace(const char *kind, int status) {
  char note[96];
  snprintf(note,sizeof(note),"%s(%d)",kind,status);
  scene_runtime_note("native termination",note);
  debugPrintf("game %s(%d): tls=%p\n", kind, status, mc_thread_key());
  const uintptr_t stack_start = (uintptr_t)__builtin_frame_address(0);
  uintptr_t frame = stack_start;
  for (int depth = 0; depth < 12; depth++) {
    if ((frame & 0xf) || frame < stack_start ||
        frame - stack_start > 0x200000)
      break;
    const uintptr_t previous = *(const uintptr_t *)frame;
    const uintptr_t address = *(const uintptr_t *)(frame + 8);
    const uintptr_t avs_base = (uintptr_t)avs_mod.load_virtbase;
    const uintptr_t afp_base = (uintptr_t)afp_mod.load_virtbase;
    const uintptr_t ue4_base = (uintptr_t)ue4_mod.load_virtbase;
    if (address >= avs_base && address < avs_base + avs_mod.load_size)
      debugPrintf("game %s frame[%d]=%p AVS+0x%lx\n", kind, depth,
                  (void *)address, address - avs_base);
    else if (address >= afp_base && address < afp_base + afp_mod.load_size)
      debugPrintf("game %s frame[%d]=%p AFP+0x%lx\n", kind, depth,
                  (void *)address, address - afp_base);
    else if (address >= ue4_base && address < ue4_base + ue4_mod.load_size)
      debugPrintf("game %s frame[%d]=%p UE4+0x%lx\n", kind, depth,
                  (void *)address, address - ue4_base);
    else
      debugPrintf("game %s frame[%d]=%p native\n", kind, depth,
                  (void *)address);
    if (previous <= frame || previous - frame > 0x100000)
      break;
    frame = previous;
  }
}

static void game_exit_fake(int status) {
  game_termination_trace("exit", status);
  pthread_exit(NULL);
  __builtin_unreachable();
}

static void game_abort_fake(void) {
  game_termination_trace("abort", 0);
  pthread_exit(NULL);
  __builtin_unreachable();
}

// Per-thread cache of the last successful eglMakeCurrent: the engine re-binds
// the same context+surface many times per frame and mesa revalidates each time,
// so skip the redundant bind (a no-op per the EGL spec). Keyed by TPIDR_EL0.
#define MC_SLOTS 32
static struct {
  void *key;
  EGLDisplay dpy; EGLSurface draw, read; EGLContext ctx;
  unsigned context_retired, draw_retired, read_retired;
  GLuint framebuffer;
  GLint viewport[4];
  GLuint program;
  unsigned int active_texture;
  GLuint texture2d[8];
  GLuint sampler[8];
  unsigned int trace_default_draws;
  GLuint scene_framebuffer;
  GLuint scene_texture;
  unsigned int scene_compose_pending;
  unsigned int scene_compose_count;
  struct { GLuint texture, framebuffer; GLint width, height; } completed_scene[8];
  unsigned int completed_scene_next;
} g_mc[MC_SLOTS];
static __thread int g_mc_tls_slot = -1;
static __thread void *g_mc_tls_key;
/* Serialize registry publication only on real EGL lifetime changes. The
 * driver call is outside this lock; normal GL tracking and dedup stay lock-free. */
static pthread_mutex_t g_mc_registry_mutex = PTHREAD_MUTEX_INITIALIZER;

static inline void *mc_thread_key(void) {
  void *p;
  __asm__ volatile("mrs %0, tpidr_el0" : "=r"(p));
  return p;
}

static int mc_current_slot(void) {
  void *key = mc_thread_key();
  if (!key) return -1;
  const int cached = g_mc_tls_slot;
  if (g_mc_tls_key == key && cached >= 0 && cached < MC_SLOTS &&
      __atomic_load_n(&g_mc[cached].key, __ATOMIC_ACQUIRE) == key)
    return cached;
  for (int i = 0; i < MC_SLOTS; i++)
    if (__atomic_load_n(&g_mc[i].key, __ATOMIC_ACQUIRE) == key) {
      g_mc_tls_key = key;
      g_mc_tls_slot = i;
      return i;
    }
  g_mc_tls_key = key;
  g_mc_tls_slot = -1;
  return -1;
}

// ---------------------------------------------------------------------------
#ifdef STARTUP_RENDER_AUDIT
#include "gl_startup_audit.inc"
#endif
#ifdef NEAR_CAMERA_TRACE
#include "gpu_timestamp_probe.inc"
#endif

// GL redundant-state cache. RenderWare / GTA SA re-set the same GL state (blend,
// depth, cull, texture bindings, active unit, program, ...) many times per frame.
// On the Switch mesa/nouveau driver every GL call is expensive and the game is
// CPU-bound on call count (GPU mostly idle), so drop calls that don't change
// state. Correct because the engine renders through one GL context at a time (EGL
// make-current transfers ownership): glc_reset() runs on every REAL eglMakeCurrent
// so the cache is never trusted across a context switch, and glDelete{Textures,
// Program} invalidate the bind caches so a reused id is never wrongly skipped.
// Set glc_enabled = 0 for a pure pass-through if a rendering glitch is suspected.
// ---------------------------------------------------------------------------
// UE4 drives shared EGL contexts from several threads. Keep the cache in native
// TLS, reset it on every real eglMakeCurrent and every swap, and validate the
// thread's mc slot above. This avoids cross-context suppression while still
// dropping repeated state calls within one frame.
#ifdef NEAR_CAMERA_TRACE
#include "gl_render_probe_policy.h"
static int glc_enabled = 1;
static int gl_probe_native_player_class;
static void gl_render_probe_configure(void) {
  static unsigned configured;
  if (configured) return;
  configured=1; /* update_imports runs before the engine starts its threads. */
  FILE *file=fopen("render-control.txt","rb");
  if (!file) return;
  char line[64]; const size_t size=fread(line,1,sizeof(line),file);
  const int complete=!ferror(file) && size<sizeof(line);
  fclose(file);
  glc_enabled=!(complete && nx_gl_cache_bypass_line(line,size));
  gl_probe_native_player_class=complete && nx_gl_native_player_class_line(line,size);
}
int pes_gl_probe_cache_enabled(void) { return glc_enabled; }
int pes_gl_probe_native_player_class(void) { return gl_probe_native_player_class; }
#else
static const int glc_enabled = 1;
#endif

#define GLC_MAXCAPS 24
static __thread struct { GLenum cap; GLboolean on; } glc_caps[GLC_MAXCAPS];
static __thread int glc_ncaps;

static __thread struct {
  int have_blend;  GLenum bsf, bdf;
  int have_blend_separate; GLenum bsc, bdc, bsa, bda;
  int have_dfunc;  GLenum dfunc;
  int have_dmask;  GLboolean dmask;
  int have_cull;   GLenum cull;
  int have_front;  GLenum front;
  int have_cmask;  GLboolean cr, cg, cb, ca;
  int have_active; GLenum active;
  int have_prog;   GLuint prog;
  GLuint tex2d[8]; int have_tex2d[8];
} glc;

// Invalidate the cache. Called on every real eglMakeCurrent (context ownership
// transfer) and once per frame from eglSwapBuffers_cache (so the wrapper's own
// direct GL -- movie player, FPS overlay -- can't leave the cache stale).
static void gl_state_cache_reset(void) {
  glc_ncaps = 0;
  memset(&glc, 0, sizeof(glc));
}

static void glEnable_c(GLenum cap) {
  if (glc_enabled) {
    for (int i = 0; i < glc_ncaps; i++)
      if (glc_caps[i].cap == cap) {
        if (glc_caps[i].on) return;
        glc_caps[i].on = GL_TRUE; glEnable(cap); return;
      }
    if (glc_ncaps < GLC_MAXCAPS) {
      glc_caps[glc_ncaps].cap = cap; glc_caps[glc_ncaps].on = GL_TRUE; glc_ncaps++;
    }
  }
  glEnable(cap);
}
static void glDisable_c(GLenum cap) {
  if (glc_enabled) {
    for (int i = 0; i < glc_ncaps; i++)
      if (glc_caps[i].cap == cap) {
        if (!glc_caps[i].on) return;
        glc_caps[i].on = GL_FALSE; glDisable(cap); return;
      }
    if (glc_ncaps < GLC_MAXCAPS) {
      glc_caps[glc_ncaps].cap = cap; glc_caps[glc_ncaps].on = GL_FALSE; glc_ncaps++;
    }
  }
  glDisable(cap);
}
static void glBlendFunc_c(GLenum s, GLenum d) {
  if (glc_enabled && glc.have_blend && glc.bsf == s && glc.bdf == d) return;
  glc.have_blend_separate = 0;
  glc.have_blend = 1; glc.bsf = s; glc.bdf = d;
  glBlendFunc(s, d);
}
static int gl_blend_factor_cacheable(GLenum factor) {
  /* Common GLES factors only. Unknown/extension factors and constants keep
   * native validation, including illegal constant-colour/alpha combinations.
   * SRC_ALPHA_SATURATE is handled separately for source RGB only. */
  return factor == GL_ZERO || factor == GL_ONE ||
         (factor >= GL_SRC_COLOR && factor <= GL_ONE_MINUS_DST_COLOR);
}
static void glBlendFuncSeparate_c(GLenum sc, GLenum dc, GLenum sa, GLenum da) {
  if (glc_enabled && glc.have_blend_separate &&
      glc.bsc == sc && glc.bdc == dc && glc.bsa == sa && glc.bda == da) {
    NX_NEAR_BLEND(1);
    return;
  }
  NX_NEAR_BLEND(0);
  glc.have_blend = 0; // don't reconcile with the glBlendFunc cache
  glc.have_blend_separate =
      (gl_blend_factor_cacheable(sc) || sc == GL_SRC_ALPHA_SATURATE) &&
      gl_blend_factor_cacheable(dc) && gl_blend_factor_cacheable(sa) &&
      gl_blend_factor_cacheable(da);
  glc.bsc = sc; glc.bdc = dc; glc.bsa = sa; glc.bda = da;
  // Blend factors belong to this context. Texture/program binds still acquire
  // shared uploads; neither is suppressed by this context-local state cache.
  glBlendFuncSeparate(sc, dc, sa, da);
}
static void glDepthFunc_c(GLenum f) {
  if (glc_enabled && glc.have_dfunc && glc.dfunc == f) return;
  glc.have_dfunc = 1; glc.dfunc = f;
  glDepthFunc(f);
}
static void glDepthMask_c(GLboolean m) {
  if (glc_enabled && glc.have_dmask && glc.dmask == m) return;
  glc.have_dmask = 1; glc.dmask = m;
  glDepthMask(m);
}
static void glCullFace_c(GLenum m) {
  if (glc_enabled && glc.have_cull && glc.cull == m) return;
  glc.have_cull = 1; glc.cull = m;
  glCullFace(m);
}
static void glFrontFace_c(GLenum m) {
  if (glc_enabled && glc.have_front && glc.front == m) return;
  glc.have_front = 1; glc.front = m;
  glFrontFace(m);
}
static void glColorMask_c(GLboolean r, GLboolean g, GLboolean b, GLboolean a) {
  if (glc_enabled && glc.have_cmask && glc.cr == r && glc.cg == g &&
      glc.cb == b && glc.ca == a)
    return;
  glc.have_cmask = 1; glc.cr = r; glc.cg = g; glc.cb = b; glc.ca = a;
  glColorMask(r, g, b, a);
}
static void glActiveTexture_c(GLenum unit) {
  const int slot = mc_current_slot();
  // Remember units outside our eight-slot compose tracker as well. Otherwise
  // binding on unit 8+ overwrites the record for the previous (often scene)
  // unit, and the compositor can sample an unrelated texture.
  if (slot >= 0 && unit >= GL_TEXTURE0)
    g_mc[slot].active_texture = (unsigned int)(unit - GL_TEXTURE0);
  if (glc_enabled && glc.have_active && glc.active == unit) return;
  glc.have_active = 1; glc.active = unit;
  glActiveTexture(unit);
}
static void glBindTexture_c(GLenum target, GLuint tex) {
  const int slot = mc_current_slot();
  if (slot >= 0 && target == GL_TEXTURE_2D &&
      g_mc[slot].active_texture < 8)
    g_mc[slot].texture2d[g_mc[slot].active_texture] = tex;
  // A repeated bind acquires changes from UE's shared upload context. A name
  // can also be deleted/reused there while this context holds the old object.
  // Numeric equality is therefore insufficient to suppress this GL call.
  glBindTexture(target, tex);
}
static __thread struct {
  GLuint program;
  GLint location, night_location, day_location, climate_location, profile_location;
  GLint light_location, shell_roof_location, cloud_location;
  uint32_t cloud_key;
  int light_day_value;
  int profile_value, roof_season_value;
  int valid, roof_value, night_value, day_value;
  uint32_t climate_key;
  uint64_t last_used;
} roof_uniforms[128 * 4];
static volatile uint64_t gl_program_generation;
static __thread uint64_t roof_uniform_generation;
static __thread uint64_t roof_uniform_clock;
static unsigned cloud_receiver_reports;
/* Four entries per hash bucket prevent alternating native programs from
 * re-querying every location and resubmitting unchanged climate uniforms.
 * Cache only locations/values: every native glUseProgram still runs. */
static unsigned roof_uniform_slot(GLuint program) {
  const unsigned first = (program % 128u) * 4u;
  unsigned oldest = first;
  for (unsigned i = first; i < first + 4u; ++i) {
    if (roof_uniforms[i].valid && roof_uniforms[i].program == program) {
      roof_uniforms[i].last_used = ++roof_uniform_clock;
      return i;
    }
    if (!roof_uniforms[i].valid || roof_uniforms[i].last_used < roof_uniforms[oldest].last_used)
      oldest = i;
  }
  roof_uniforms[oldest].last_used = ++roof_uniform_clock;
  return oldest;
}
static void glUseProgram_c(GLuint p) {
  const uint64_t generation=__atomic_load_n(&gl_program_generation,__ATOMIC_ACQUIRE);
  if (generation!=roof_uniform_generation) {
    memset(roof_uniforms,0,sizeof(roof_uniforms));
    roof_uniform_generation=generation;
  }
  const int slot = mc_current_slot();
  if (slot >= 0)
    g_mc[slot].program = p;
  glc.have_prog = 1; glc.prog = p;
  glUseProgram(p); // Also acquire shared program updates/relinks.
  if (p) {
    const unsigned index = roof_uniform_slot(p);
    if (!roof_uniforms[index].valid || roof_uniforms[index].program != p) {
      roof_uniforms[index].program = p;
      roof_uniforms[index].location = glGetUniformLocation(p, "nxRoofDisabled");
      roof_uniforms[index].night_location = glGetUniformLocation(p, "nxNightIndirect");
      roof_uniforms[index].day_location = glGetUniformLocation(p, "nxDayStadium");
      roof_uniforms[index].climate_location = glGetUniformLocation(p, "nxStadiumClimate");
      roof_uniforms[index].profile_location = glGetUniformLocation(p, "nxStadiumProfile");
      roof_uniforms[index].light_location = glGetUniformLocation(p, "nxStadiumLight[0]");
      roof_uniforms[index].shell_roof_location = glGetUniformLocation(p, "nxShellRoof[0]");
      roof_uniforms[index].cloud_location = glGetUniformLocation(p, "nxCloudMotion");
      roof_uniforms[index].cloud_key = UINT32_MAX;
      roof_uniforms[index].light_day_value = -1;
      roof_uniforms[index].profile_value = -1;
      roof_uniforms[index].roof_season_value = -1;
      roof_uniforms[index].climate_key = UINT32_MAX;
      roof_uniforms[index].night_value = -1;
      roof_uniforms[index].roof_value = -1;
      roof_uniforms[index].day_value = -1;
      roof_uniforms[index].valid = 1;
    }
    if (roof_uniforms[index].cloud_location >= 0) {
      const int enabled = pes_controller_stadium_weather()==NX_WEATHER_CLOUDY && pes_controller_stadium_is_day();
      const uint32_t step = enabled ? pes_controller_cloud_shadow_step() : 0u;
      const uint32_t key = step + (enabled ? 1024u : 0u);
      if (roof_uniforms[index].cloud_key != key) {
        /* At most four updates/sec per active pitch program; no per-draw time upload. */
        /* One spatial period per 120s: 40/30 cm per second along/across pitch. */
        glUniform2f(roof_uniforms[index].cloud_location,(GLfloat)step/480.0f,(GLfloat)enabled);
        roof_uniforms[index].cloud_key=key;
        /* Two positive receiver notes per boot, at cached uniform updates.
         * A ticking world alone does not prove a live shader has this uniform. */
        unsigned reported=__atomic_load_n(&cloud_receiver_reports,__ATOMIC_RELAXED);
        if (enabled && reported<2 && step>=(reported ? 32u : 1u) &&
            __atomic_compare_exchange_n(&cloud_receiver_reports,&reported,reported+1u,
                0,__ATOMIC_RELAXED,__ATOMIC_RELAXED)) {
          char message[128];
          snprintf(message,sizeof(message),"v79 final pitch receiver program=%u location=%d phase=%.4f",
              p,roof_uniforms[index].cloud_location,(double)step/480.0);
          scene_runtime_note("cloud receiver",message);
        }
      }
    }
    if (roof_uniforms[index].location >= 0) {
      const int disabled = pes_controller_stadium_is_day() && !pes_controller_roof_shadow_enabled();
      if (disabled != roof_uniforms[index].roof_value) {
        glUniform1f(roof_uniforms[index].location, (GLfloat)disabled);
        roof_uniforms[index].roof_value = disabled;
      }
    }
    if (roof_uniforms[index].night_location >= 0) {
      const int enabled = pes_controller_night_lighting_balance_enabled();
      if (enabled != roof_uniforms[index].night_value) {
        glUniform1f(roof_uniforms[index].night_location, (GLfloat)enabled);
        roof_uniforms[index].night_value = enabled;
      }
    }
    if (roof_uniforms[index].day_location >= 0) {
      const int enabled = pes_controller_day_stadium_lite_enabled();
      if (enabled != roof_uniforms[index].day_value) {
        glUniform1f(roof_uniforms[index].day_location, (GLfloat)enabled);
        roof_uniforms[index].day_value = enabled;
      }
    }
    const int profile = (int)pes_controller_stadium_canary_active();
    if (roof_uniforms[index].profile_location >= 0 || roof_uniforms[index].shell_roof_location >= 0) {
      const int roof_season = profile==13 && pes_controller_stadium_season()==1u;
      if (profile != roof_uniforms[index].profile_value || roof_season != roof_uniforms[index].roof_season_value) {
        if (roof_uniforms[index].profile_location >= 0)
          glUniform1f(roof_uniforms[index].profile_location, (GLfloat)profile);
        if (roof_uniforms[index].shell_roof_location >= 0) {
          float roof[16]; stadium_roof_uniform_season((unsigned)profile,(unsigned)roof_season,roof);
          glUniform4fv(roof_uniforms[index].shell_roof_location,4,roof);
        }
        roof_uniforms[index].profile_value = profile;
        roof_uniforms[index].roof_season_value = roof_season;
      }
    }
    if (roof_uniforms[index].climate_location >= 0 || roof_uniforms[index].light_location >= 0) {
      const uint32_t key = stadium_environment_key(
          profile == NX_STADIUM_PES ? NX_WEATHER_FINE : pes_controller_stadium_weather(),
          pes_controller_stadium_season(),
          pes_controller_stadium_turf_length(), pes_controller_stadium_pitch_condition());
      const int light_day = pes_controller_day_stadium_lite_enabled();
      if (key != roof_uniforms[index].climate_key || light_day != roof_uniforms[index].light_day_value) {
        float value[4];
        stadium_environment_uniform(key, value);
        if (roof_uniforms[index].climate_location >= 0 && key != roof_uniforms[index].climate_key)
          glUniform4fv(roof_uniforms[index].climate_location, 1, value);
        if (roof_uniforms[index].light_location >= 0) {
          float light[12];
          stadium_environment_light_uniform(value, light_day, light);
          glUniform4fv(roof_uniforms[index].light_location, 3, light);
        }
        roof_uniforms[index].climate_key = key;
        roof_uniforms[index].light_day_value = light_day;
      }
    }
  }
}
static void glDeleteTextures_c(GLsizei n, const GLuint *t) {
  memset(glc.have_tex2d, 0, sizeof(glc.have_tex2d)); // a deleted bound tex must
  glDeleteTextures(n, t);                            // not be skipped when reused
}
static void glDeleteProgram_c(GLuint p) {
#ifdef DEBUG_LOG
  stadium_diag_forget(p);
#endif
  if (glc.have_prog && glc.prog == p) glc.have_prog = 0;
  glDeleteProgram(p);
  __atomic_add_fetch(&gl_program_generation,1,__ATOMIC_RELEASE);
}

typedef void (*GLProgramBinaryProc)(GLuint, GLenum, const void *, GLsizei);
static GLProgramBinaryProc gl_program_binary_real;
static GLProgramBinaryProc gl_program_binary_oes_real;

/* Loading a binary is an implicit link: it can replace uniform locations and
 * resets the values even when the same binary is loaded again. Publish the
 * invalidation after the native call, as glLinkProgram_diag does, so another
 * shared context cannot keep our old nx* locations/values. Failed loads also
 * invalidate conservatively; native validation/errors remain untouched. */
static void glProgramBinary_c(GLuint program, GLenum format, const void *binary,
                              GLsizei length) {
  const GLProgramBinaryProc driver =
      __atomic_load_n(&gl_program_binary_real, __ATOMIC_ACQUIRE);
  driver(program, format, binary, length);
#ifdef STARTUP_RENDER_AUDIT
  nx_start_count(NX_START_BINARY);
#endif
  __atomic_add_fetch(&gl_program_generation,1,__ATOMIC_RELEASE);
#ifdef DEBUG_LOG
  stadium_diag_forget(program);
#endif
}

static void glProgramBinaryOES_c(GLuint program, GLenum format, const void *binary,
                                 GLsizei length) {
  const GLProgramBinaryProc driver =
      __atomic_load_n(&gl_program_binary_oes_real, __ATOMIC_ACQUIRE);
  driver(program, format, binary, length);
#ifdef STARTUP_RENDER_AUDIT
  nx_start_count(NX_START_BINARY_OES);
#endif
  __atomic_add_fetch(&gl_program_generation,1,__ATOMIC_RELEASE);
#ifdef DEBUG_LOG
  stadium_diag_forget(program);
#endif
}

static __eglMustCastToProperFunctionPointerType gl_program_binary_proc(
    const char *name, __eglMustCastToProperFunctionPointerType proc) {
  if (!name || !proc) return NULL;
  if (!strcmp(name, "glProgramBinary")) {
    __atomic_store_n(&gl_program_binary_real, (GLProgramBinaryProc)proc,
                     __ATOMIC_RELEASE);
    return (__eglMustCastToProperFunctionPointerType)&glProgramBinary_c;
  }
  if (!strcmp(name, "glProgramBinaryOES")) {
    __atomic_store_n(&gl_program_binary_oes_real, (GLProgramBinaryProc)proc,
                     __ATOMIC_RELEASE);
    return (__eglMustCastToProperFunctionPointerType)&glProgramBinaryOES_c;
  }
  return NULL;
}

static volatile uint64_t gl_diag_draw_arrays;
static volatile uint64_t gl_diag_draw_elements;
static volatile uint64_t gl_diag_vertices;
static volatile uint64_t gl_diag_indices;
static volatile uint64_t gl_diag_draw_default;
static volatile uint64_t gl_diag_draw_offscreen;
static volatile uint64_t gl_diag_indices_default;
static volatile uint64_t gl_diag_indices_offscreen;
static volatile uint64_t gl_diag_bind_default;
static volatile uint64_t gl_diag_bind_offscreen;
static volatile uint64_t gl_diag_clear_default;
static volatile uint64_t gl_diag_clear_offscreen;
static volatile uint64_t gl_diag_blits;
static volatile uint32_t gl_diag_compile_ok;
static volatile uint32_t gl_diag_compile_fail;
static volatile uint32_t gl_diag_link_ok;
static volatile uint32_t gl_diag_link_fail;

#ifndef GL_TEXTURE_BASE_LEVEL
#define GL_TEXTURE_BASE_LEVEL 0x813C
#endif
#ifndef GL_TEXTURE_MAX_LEVEL
#define GL_TEXTURE_MAX_LEVEL 0x813D
#endif
#ifndef GL_TEXTURE_IMMUTABLE_LEVELS
#define GL_TEXTURE_IMMUTABLE_LEVELS 0x82DF
#endif
#ifndef GL_TEXTURE_IMMUTABLE_FORMAT
#define GL_TEXTURE_IMMUTABLE_FORMAT 0x912F
#endif
#ifndef GL_TEXTURE_SWIZZLE_R
#define GL_TEXTURE_SWIZZLE_R 0x8E42
#endif
#ifndef GL_TEXTURE_SWIZZLE_G
#define GL_TEXTURE_SWIZZLE_G 0x8E43
#endif
#ifndef GL_TEXTURE_SWIZZLE_B
#define GL_TEXTURE_SWIZZLE_B 0x8E44
#endif
#ifndef GL_TEXTURE_SWIZZLE_A
#define GL_TEXTURE_SWIZZLE_A 0x8E45
#endif
#ifndef GL_RASTERIZER_DISCARD
#define GL_RASTERIZER_DISCARD 0x8C89
#endif
#ifndef GL_DRAW_BUFFER0
#define GL_DRAW_BUFFER0 0x8825
#endif
#ifndef GL_READ_FRAMEBUFFER
#define GL_READ_FRAMEBUFFER 0x8CA8
#endif
#ifndef GL_DRAW_FRAMEBUFFER
#define GL_DRAW_FRAMEBUFFER 0x8CA9
#endif
#ifndef GL_READ_FRAMEBUFFER_BINDING
#define GL_READ_FRAMEBUFFER_BINDING 0x8CAA
#endif
#ifndef GL_DRAW_FRAMEBUFFER_BINDING
#define GL_DRAW_FRAMEBUFFER_BINDING 0x8CA6
#endif
#ifndef GL_UNIFORM_BUFFER
#define GL_UNIFORM_BUFFER 0x8A11
#endif
#ifndef GL_UNIFORM_BUFFER_BINDING
#define GL_UNIFORM_BUFFER_BINDING 0x8A28
#endif
#ifndef GL_UNIFORM_BUFFER_START
#define GL_UNIFORM_BUFFER_START 0x8A29
#endif
#ifndef GL_UNIFORM_BUFFER_SIZE
#define GL_UNIFORM_BUFFER_SIZE 0x8A2A
#endif
#ifndef GL_UNIFORM_BLOCK_BINDING
#define GL_UNIFORM_BLOCK_BINDING 0x8A3F
#endif
#ifndef GL_UNIFORM_BLOCK_DATA_SIZE
#define GL_UNIFORM_BLOCK_DATA_SIZE 0x8A40
#endif
#ifndef GL_UNIFORM_BLOCK_REFERENCED_BY_VERTEX_SHADER
#define GL_UNIFORM_BLOCK_REFERENCED_BY_VERTEX_SHADER 0x8A44
#endif
#ifndef GL_VERTEX_ARRAY_BINDING
#define GL_VERTEX_ARRAY_BINDING 0x85B5
#endif
#ifndef GL_BUFFER_MAPPED
#define GL_BUFFER_MAPPED 0x88BC
#endif
#ifndef GL_MAP_READ_BIT
#define GL_MAP_READ_BIT 0x0001
#endif
#ifndef GL_VERTEX_ATTRIB_ARRAY_INTEGER
#define GL_VERTEX_ATTRIB_ARRAY_INTEGER 0x88FD
#endif
#ifndef GL_VERTEX_ATTRIB_ARRAY_DIVISOR
#define GL_VERTEX_ATTRIB_ARRAY_DIVISOR 0x88FE
#endif

typedef void (*GLSamplerParameteriProc)(GLuint, GLenum, GLint);
typedef void (*GLGetSamplerParameterivProc)(GLuint, GLenum, GLint *);
typedef void (*GLBlitFramebufferProc)(GLint, GLint, GLint, GLint, GLint, GLint,
                                      GLint, GLint, GLbitfield, GLenum);
typedef GLuint (*GLGetUniformBlockIndexProc)(GLuint, const GLchar *);
typedef void (*GLGetActiveUniformBlockivProc)(GLuint, GLuint, GLenum, GLint *);
typedef void (*GLGetIntegeriVProc)(GLenum, GLuint, GLint *);
typedef void (*GLGetInteger64iVProc)(GLenum, GLuint, int64_t *);
typedef void *(*GLMapBufferRangeProc)(GLenum, GLintptr, GLsizeiptr,
                                      GLbitfield);
typedef GLboolean (*GLUnmapBufferProc)(GLenum);
static GLSamplerParameteriProc gl_sampler_parameteri_real;
static GLGetSamplerParameterivProc gl_get_sampler_parameteriv_real;
static GLBlitFramebufferProc gl_blit_framebuffer_real;
static GLGetUniformBlockIndexProc gl_get_uniform_block_index_real;
static GLGetActiveUniformBlockivProc gl_get_active_uniform_block_iv_real;
static GLGetIntegeriVProc gl_get_integeri_v_real;
static GLGetInteger64iVProc gl_get_integer64i_v_real;
static GLMapBufferRangeProc gl_map_buffer_range_real;
static GLUnmapBufferProc gl_unmap_buffer_real;
#ifdef NEAR_CAMERA_TRACE
static GLMapBufferRangeProc near_map_buffer_range_real;
static GLMapBufferRangeProc near_map_buffer_range_ext_real;
typedef void *(*GLMapBufferProc)(GLenum,GLenum);
static GLMapBufferProc near_map_buffer_oes_real;
static GLUnmapBufferProc near_unmap_buffer_real;
static GLUnmapBufferProc near_unmap_buffer_oes_real;
static void glBufferData_near(GLenum,GLsizeiptr,const void *,GLenum);
static void glBufferSubData_near(GLenum,GLintptr,GLsizeiptr,const void *);
static void *glMapBufferRange_near(GLenum,GLintptr,GLsizeiptr,GLbitfield);
static void *glMapBufferRangeEXT_near(GLenum,GLintptr,GLsizeiptr,GLbitfield);
static void *glMapBufferOES_near(GLenum,GLenum);
static GLboolean glUnmapBuffer_near(GLenum);
static GLboolean glUnmapBufferOES_near(GLenum);
static GLenum glGetError_near(void);
#endif

static void gl_diag_sample_rgb(const GLint viewport[4], GLint read_format,
                               GLint read_type, unsigned int *nonzero,
                               unsigned int *max_value,
                               unsigned long long *sum,
                               unsigned int *alpha_nonzero,
                               unsigned int *alpha_max,
                               unsigned long long *alpha_sum);
static int gl_diag_draw_fallback(GLenum mode, unsigned int curve);

typedef struct {
  int matched;
  int log_result;
  unsigned int sequence;
  unsigned int mode;
  GLuint texture;
  GLuint sampler;
  GLuint source_framebuffer;
  GLint saved_active_texture;
  GLint viewport[4];
  GLenum pre_draw_error;
} GLComposeExperiment;

static const char *gl_diag_compose_mode_name(unsigned int mode) {
  (void)mode;
  return "fallback-srgb";
}

static int gl_diag_uniform_is_float(GLenum type) {
  switch (type) {
    case GL_FLOAT:
    case GL_FLOAT_VEC2:
    case GL_FLOAT_VEC3:
    case GL_FLOAT_VEC4:
    case GL_FLOAT_MAT2:
    case GL_FLOAT_MAT3:
    case GL_FLOAT_MAT4:
    case 0x8B65: // GL_FLOAT_MAT2x3
    case 0x8B66: // GL_FLOAT_MAT2x4
    case 0x8B67: // GL_FLOAT_MAT3x2
    case 0x8B68: // GL_FLOAT_MAT3x4
    case 0x8B69: // GL_FLOAT_MAT4x2
    case 0x8B6A: // GL_FLOAT_MAT4x3
      return 1;
    default:
      return 0;
  }
}

static void gl_diag_dump_program_once(GLuint program) {
  static GLuint dumped_program;
  if (!program || dumped_program == program)
    return;
  dumped_program = program;

  GLint uniform_count = 0;
  GLint uniform_name_max = 0;
  glGetProgramiv(program, GL_ACTIVE_UNIFORMS, &uniform_count);
  glGetProgramiv(program, GL_ACTIVE_UNIFORM_MAX_LENGTH, &uniform_name_max);
  if (uniform_name_max < 1)
    uniform_name_max = 1;
  char *uniform_name = calloc((size_t)uniform_name_max + 1, 1);
  debugPrintf("GL compose program dump program=%u uniforms=%d name_max=%d\n",
              program, uniform_count, uniform_name_max);
  if (uniform_name) {
    char *element_name = calloc((size_t)uniform_name_max + 32, 1);
    for (GLint index = 0; index < uniform_count; index++) {
      GLsizei name_length = 0;
      GLint array_size = 0;
      GLenum type = 0;
      memset(uniform_name, 0, (size_t)uniform_name_max + 1);
      glGetActiveUniform(program, (GLuint)index, uniform_name_max,
                         &name_length, &array_size, &type, uniform_name);
      GLint element_count = array_size > 1 ? array_size : 1;
      const char *array_suffix = strstr(uniform_name, "[0]");
      if (!array_suffix || array_suffix[3] != '\0')
        element_count = 1;
      for (GLint element = 0; element < element_count; element++) {
        const char *query_name = uniform_name;
        if (element_name && element_count > 1) {
          const int prefix_length = (int)(array_suffix - uniform_name);
          snprintf(element_name, (size_t)uniform_name_max + 32, "%.*s[%d]",
                   prefix_length, uniform_name, element);
          query_name = element_name;
        }
        const GLint location = glGetUniformLocation(program, query_name);
        if (location < 0) {
          debugPrintf("GL compose uniform[%d.%d] name=%s type=0x%x size=%d "
                      "location=%d\n",
                      index, element, query_name, type, array_size, location);
        } else if (gl_diag_uniform_is_float(type)) {
          GLfloat values[16] = {0};
          glGetUniformfv(program, location, values);
          debugPrintf("GL compose uniform[%d.%d] name=%s type=0x%x size=%d "
                      "location=%d float=%g,%g,%g,%g\n",
                      index, element, query_name, type, array_size, location,
                      values[0], values[1], values[2], values[3]);
        } else {
          GLint values[16] = {0};
          glGetUniformiv(program, location, values);
          debugPrintf("GL compose uniform[%d.%d] name=%s type=0x%x size=%d "
                      "location=%d int=%d,%d,%d,%d\n",
                      index, element, query_name, type, array_size, location,
                      values[0], values[1], values[2], values[3]);
        }
      }
    }
    free(element_name);
    free(uniform_name);
  }

  GLint attached_count = 0;
  glGetProgramiv(program, GL_ATTACHED_SHADERS, &attached_count);
  if (attached_count > 8)
    attached_count = 8;
  GLuint shaders[8] = {0};
  GLsizei returned = 0;
  glGetAttachedShaders(program, attached_count, &returned, shaders);
  for (GLsizei index = 0; index < returned; index++) {
    GLint shader_type = 0;
    GLint source_length = 0;
    glGetShaderiv(shaders[index], GL_SHADER_TYPE, &shader_type);
    glGetShaderiv(shaders[index], GL_SHADER_SOURCE_LENGTH, &source_length);
    if (source_length < 1)
      continue;
    char *source = calloc((size_t)source_length + 1, 1);
    if (!source)
      continue;
    GLsizei actual_length = 0;
    glGetShaderSource(shaders[index], source_length, &actual_length, source);
    debugPrintf("GL compose shader begin program=%u shader=%u type=0x%x "
                "length=%d\n%s\nGL compose shader end program=%u shader=%u\n",
                program, shaders[index], shader_type, actual_length, source,
                program, shaders[index]);
    free(source);
  }
  debugPrintf("GL compose program dump end program=%u error=0x%x\n", program,
              glGetError());
}

// Identify the window draw that samples a completed scene color target.
static GLComposeExperiment gl_diag_prepare_compose_experiment(GLsizei count) {
  GLComposeExperiment experiment = {0};
  const int slot = mc_current_slot();
  if (slot < 0 || g_mc[slot].framebuffer != 0)
    return experiment;

  // High binds the full-size scene on unit 1 and bloom on unit 0. A camera
  // cut can also insert a color-only pass between the unit 0 scene and the
  // window. Prefer High's known source, then the direct path, then an earlier
  // full-size scene actually sampled by the fullscreen triangle.
  unsigned int source_unit = 0;
  const int direct = g_mc[slot].scene_compose_pending &&
      g_mc[slot].scene_texture &&
      g_mc[slot].texture2d[0] == g_mc[slot].scene_texture;
  if (count == 3) {
    for (unsigned int n = 0; n < 8; ++n) {
      const unsigned int i = (g_mc[slot].completed_scene_next + 7u - n) % 8u;
      if (!g_mc[slot].completed_scene[i].texture ||
          g_mc[slot].completed_scene[i].width != g_mc[slot].viewport[2] ||
          g_mc[slot].completed_scene[i].height != g_mc[slot].viewport[3]) continue;
      const GLuint texture = g_mc[slot].completed_scene[i].texture;
      if (texture == g_mc[slot].texture2d[1]) {
        source_unit = 1;
      } else if (direct || texture != g_mc[slot].texture2d[0]) {
        continue;
      } else if (experiment.matched) {
        continue;
      }
      experiment.matched = 1;
      experiment.texture = texture;
      experiment.source_framebuffer = g_mc[slot].completed_scene[i].framebuffer;
      if (source_unit == 1) break;
    }
  }
  if (!experiment.matched) {
    if (!direct) return experiment;
    experiment.matched = 1;
    experiment.texture = g_mc[slot].scene_texture;
    experiment.source_framebuffer = g_mc[slot].scene_framebuffer;
  }

  g_mc[slot].scene_compose_pending = 0;
  memset(g_mc[slot].completed_scene, 0, sizeof(g_mc[slot].completed_scene));
  g_mc[slot].completed_scene_next = 0;
  experiment.sequence = ++g_mc[slot].scene_compose_count;
  experiment.mode = 3;
#ifdef DEBUG_LOG
  experiment.log_result = experiment.sequence <= 4 ||
                          ((experiment.sequence - 1) % 120) < 4;
#endif
  experiment.sampler = g_mc[slot].sampler[source_unit];
  memcpy(experiment.viewport, g_mc[slot].viewport,
         sizeof(experiment.viewport));

#ifndef DEBUG_LOG
  // The release path only needs the cached compose identity. All state below
  // was diagnostic scaffolding and issues synchronous driver queries every
  // gameplay frame.
  return experiment;
#else
  gl_diag_dump_program_once(g_mc[slot].program);

  GLint raw_base = 0;
  GLint raw_max = 0;
  GLint immutable_format = GL_FALSE;
  GLint immutable_levels = 0;
  GLint texture_min = 0;
  GLint texture_mag = 0;
  GLint texture_swizzle[4] = {0};
  GLint sampler_min = -1;
  GLint sampler_mag = -1;
  GLint scissor[4] = {0};
  GLint cull_mode = 0;
  GLint front_face = 0;
  GLint depth_func = 0;
  GLint stencil_func = 0;
  GLint blend_src_rgb = 0;
  GLint blend_dst_rgb = 0;
  GLint blend_src_alpha = 0;
  GLint blend_dst_alpha = 0;
  GLint blend_equation_rgb = 0;
  GLint blend_equation_alpha = 0;
  GLint draw_buffer = 0;
  GLboolean color_mask[4] = {0};
  const GLenum inherited_error =
      experiment.log_result ? glGetError() : GL_NO_ERROR;

  glGetIntegerv(GL_ACTIVE_TEXTURE, &experiment.saved_active_texture);
  if (experiment.saved_active_texture != GL_TEXTURE0)
    glActiveTexture(GL_TEXTURE0);
  glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, &raw_base);
  glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, &raw_max);
  glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_IMMUTABLE_FORMAT,
                      &immutable_format);
  glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_IMMUTABLE_LEVELS,
                      &immutable_levels);
  glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, &texture_min);
  glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, &texture_mag);
  glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_R,
                      &texture_swizzle[0]);
  glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_G,
                      &texture_swizzle[1]);
  glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_B,
                      &texture_swizzle[2]);
  glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_A,
                      &texture_swizzle[3]);

  if (!gl_get_sampler_parameteriv_real)
    gl_get_sampler_parameteriv_real = (GLGetSamplerParameterivProc)
        eglGetProcAddress("glGetSamplerParameteriv");
  if (experiment.sampler && gl_get_sampler_parameteriv_real) {
    gl_get_sampler_parameteriv_real(experiment.sampler, GL_TEXTURE_MIN_FILTER,
                                    &sampler_min);
    gl_get_sampler_parameteriv_real(experiment.sampler, GL_TEXTURE_MAG_FILTER,
                                    &sampler_mag);
  }

  GLenum query_error = GL_NO_ERROR;
  if (experiment.log_result) {
    glGetIntegerv(GL_VIEWPORT, experiment.viewport);
    glGetIntegerv(GL_SCISSOR_BOX, scissor);
    glGetIntegerv(GL_CULL_FACE_MODE, &cull_mode);
    glGetIntegerv(GL_FRONT_FACE, &front_face);
    glGetIntegerv(GL_DEPTH_FUNC, &depth_func);
    glGetIntegerv(GL_STENCIL_FUNC, &stencil_func);
    glGetIntegerv(GL_BLEND_SRC_RGB, &blend_src_rgb);
    glGetIntegerv(GL_BLEND_DST_RGB, &blend_dst_rgb);
    glGetIntegerv(GL_BLEND_SRC_ALPHA, &blend_src_alpha);
    glGetIntegerv(GL_BLEND_DST_ALPHA, &blend_dst_alpha);
    glGetIntegerv(GL_BLEND_EQUATION_RGB, &blend_equation_rgb);
    glGetIntegerv(GL_BLEND_EQUATION_ALPHA, &blend_equation_alpha);
    glGetIntegerv(GL_DRAW_BUFFER0, &draw_buffer);
    glGetBooleanv(GL_COLOR_WRITEMASK, color_mask);
    query_error = glGetError();
  }

  GLint effective_base = raw_base;
  GLint effective_max = raw_max;
  if (immutable_format && immutable_levels > 0) {
    if (effective_base >= immutable_levels)
      effective_base = immutable_levels - 1;
    if (effective_max < effective_base)
      effective_max = effective_base;
    if (effective_max >= immutable_levels)
      effective_max = immutable_levels - 1;
  }

  if (experiment.saved_active_texture != GL_TEXTURE0)
    glActiveTexture((GLenum)experiment.saved_active_texture);

  if (experiment.log_result) {
    debugPrintf("GL compose state seq=%u mode=%s program=%u tex=%u "
                "sampler=%u levels=raw:%d..%d immutable:%d/%d "
                "effective:%d..%d texfilter=0x%x/0x%x "
                "swizzle=0x%x,0x%x,0x%x,0x%x "
                "samplerfilter=0x%x/0x%x vp=%d,%d,%d,%d "
                "scissor=%d/%d,%d,%d,%d "
                "blend=%d/src:0x%x,0x%x,0x%x,0x%x/eq:0x%x,0x%x "
                "depth=%d/0x%x stencil=%d/0x%x drawbuf=0x%x "
                "cull=%d/0x%x/0x%x raster=%d mask=%d%d%d%d "
                "error=inherited:0x%x/query:0x%x\n",
                experiment.sequence,
                gl_diag_compose_mode_name(experiment.mode),
                g_mc[slot].program, experiment.texture, experiment.sampler,
                raw_base, raw_max, immutable_format, immutable_levels,
                effective_base, effective_max, texture_min, texture_mag,
                texture_swizzle[0], texture_swizzle[1], texture_swizzle[2],
                texture_swizzle[3],
                sampler_min, sampler_mag, experiment.viewport[0],
                experiment.viewport[1], experiment.viewport[2],
                experiment.viewport[3], glIsEnabled(GL_SCISSOR_TEST),
                scissor[0], scissor[1], scissor[2], scissor[3],
                glIsEnabled(GL_BLEND), blend_src_rgb, blend_dst_rgb,
                blend_src_alpha, blend_dst_alpha, blend_equation_rgb,
                blend_equation_alpha, glIsEnabled(GL_DEPTH_TEST), depth_func,
                glIsEnabled(GL_STENCIL_TEST), stencil_func, draw_buffer,
                glIsEnabled(GL_CULL_FACE), cull_mode, front_face,
                glIsEnabled(GL_RASTERIZER_DISCARD), color_mask[0],
                color_mask[1], color_mask[2], color_mask[3], inherited_error,
                query_error);
    experiment.pre_draw_error = glGetError();
  }
#endif
  return experiment;
}

static void gl_diag_finish_compose_experiment(
    const GLComposeExperiment *experiment) {
  if (!experiment->matched)
    return;

  // Program 6's static fullscreen VBO/EBO is corrupt on this driver. Draw the
  // scene with a gl_VertexID triangle instead; this keeps texture sampling and
  // sRGB conversion while avoiding all vertex/index-buffer dependencies.
  const int slot = mc_current_slot();
  typedef void (*BindSampler)(GLuint, GLuint);
  static BindSampler bind_sampler;
  if (!bind_sampler) bind_sampler = (BindSampler)eglGetProcAddress("glBindSampler");
  const int rebind = slot >= 0 && experiment->texture != g_mc[slot].texture2d[0];
  if (rebind) {
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, experiment->texture);
    if (bind_sampler) bind_sampler(0, experiment->sampler);
  }
  const int fallback_drawn = gl_diag_draw_fallback(GL_TRIANGLES, 2);
  if (rebind) {
    glBindTexture(GL_TEXTURE_2D, g_mc[slot].texture2d[0]);
    if (bind_sampler) bind_sampler(0, g_mc[slot].sampler[0]);
    glActiveTexture(GL_TEXTURE0 + g_mc[slot].active_texture);
  }

#ifdef DEBUG_LOG
  if (experiment->log_result) {
    const GLenum draw_error = glGetError();
    GLint read_format = 0;
    GLint read_type = 0;
    unsigned int nonzero = 0;
    unsigned int max_value = 0;
    unsigned long long sum = 0;
    unsigned int alpha_nonzero = 0;
    unsigned int alpha_max = 0;
    unsigned long long alpha_sum = 0;
    glGetIntegerv(GL_IMPLEMENTATION_COLOR_READ_FORMAT, &read_format);
    glGetIntegerv(GL_IMPLEMENTATION_COLOR_READ_TYPE, &read_type);
    gl_diag_sample_rgb(experiment->viewport, read_format, read_type, &nonzero,
                       &max_value, &sum, &alpha_nonzero, &alpha_max,
                       &alpha_sum);
    const GLenum read_error = glGetError();
    debugPrintf("GL compose result seq=%u mode=%s tex=%u "
                "back=0x%x/0x%x/%u/%u/%llu alpha=%u/%u/%llu "
                "error=pre:0x%x/draw:0x%x/read:0x%x\n",
                experiment->sequence,
                gl_diag_compose_mode_name(experiment->mode),
                experiment->texture, read_format, read_type, nonzero,
                max_value, sum, alpha_nonzero, alpha_max, alpha_sum,
                experiment->pre_draw_error, draw_error, read_error);
  }
#endif

  // Diagnostic fallback: copy the known-good scene-color FBO directly to the
  // window surface after the game's compose shader. This bypasses program 6
  // while leaving subsequent HUD/UI draws untouched.
  if (!fallback_drawn && experiment->source_framebuffer &&
      gl_blit_framebuffer_real &&
      experiment->viewport[2] > 0 && experiment->viewport[3] > 0) {
    GLint saved_read_framebuffer = 0;
    GLint saved_draw_framebuffer = 0;
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &saved_read_framebuffer);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &saved_draw_framebuffer);
#ifdef DEBUG_LOG
    GLenum pre_blit_error = GL_NO_ERROR;
    if (experiment->log_result)
      pre_blit_error = glGetError();
#endif
    glBindFramebuffer(GL_READ_FRAMEBUFFER, experiment->source_framebuffer);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    // Program 6 normally flips texture V before presenting the offscreen
    // scene. The direct fallback bypasses that shader, so reverse the source
    // Y rectangle here to preserve the intended screen orientation.
    gl_blit_framebuffer_real(0, experiment->viewport[3],
                             experiment->viewport[2], 0, 0, 0,
                             experiment->viewport[2], experiment->viewport[3],
                             GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);

#ifdef DEBUG_LOG
    if (experiment->log_result) {
      const GLenum blit_error = glGetError();
      GLint read_format = 0;
      GLint read_type = 0;
      unsigned int nonzero = 0;
      unsigned int max_value = 0;
      unsigned long long sum = 0;
      unsigned int alpha_nonzero = 0;
      unsigned int alpha_max = 0;
      unsigned long long alpha_sum = 0;
      glGetIntegerv(GL_IMPLEMENTATION_COLOR_READ_FORMAT, &read_format);
      glGetIntegerv(GL_IMPLEMENTATION_COLOR_READ_TYPE, &read_type);
      gl_diag_sample_rgb(experiment->viewport, read_format, read_type,
                         &nonzero, &max_value, &sum, &alpha_nonzero,
                         &alpha_max, &alpha_sum);
      const GLenum read_error = glGetError();
      debugPrintf("GL direct blit result seq=%u source_fbo=%u "
                  "back=0x%x/0x%x/%u/%u/%llu alpha=%u/%u/%llu "
                  "error=pre:0x%x/blit:0x%x/read:0x%x\n",
                  experiment->sequence, experiment->source_framebuffer,
                  read_format, read_type, nonzero, max_value, sum,
                  alpha_nonzero, alpha_max, alpha_sum, pre_blit_error,
                  blit_error, read_error);
    }
#endif

    glBindFramebuffer(GL_READ_FRAMEBUFFER,
                      (GLuint)saved_read_framebuffer);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER,
                      (GLuint)saved_draw_framebuffer);
  }

}

static int gl_diag_gl_type_bytes(GLenum type) {
  switch (type) {
    case GL_BYTE:
    case GL_UNSIGNED_BYTE:
      return 1;
    case GL_SHORT:
    case GL_UNSIGNED_SHORT:
    case 0x140B: // GL_HALF_FLOAT
      return 2;
    case GL_INT:
    case GL_UNSIGNED_INT:
    case GL_FLOAT:
      return 4;
    default:
      return 0;
  }
}

static void gl_diag_dump_compose_vertex_state(
    const GLComposeExperiment *experiment, GLenum draw_mode, GLint first,
    GLsizei count, GLenum index_type, const void *indices) {
  if (!experiment->matched || !experiment->log_result ||
      experiment->sequence > 4)
    return;

  if (!gl_get_uniform_block_index_real)
    gl_get_uniform_block_index_real = (GLGetUniformBlockIndexProc)
        eglGetProcAddress("glGetUniformBlockIndex");
  if (!gl_get_active_uniform_block_iv_real)
    gl_get_active_uniform_block_iv_real = (GLGetActiveUniformBlockivProc)
        eglGetProcAddress("glGetActiveUniformBlockiv");
  if (!gl_get_integeri_v_real)
    gl_get_integeri_v_real =
        (GLGetIntegeriVProc)eglGetProcAddress("glGetIntegeri_v");
  if (!gl_get_integer64i_v_real)
    gl_get_integer64i_v_real =
        (GLGetInteger64iVProc)eglGetProcAddress("glGetInteger64i_v");
  if (!gl_map_buffer_range_real)
    gl_map_buffer_range_real =
        (GLMapBufferRangeProc)eglGetProcAddress("glMapBufferRange");
  if (!gl_unmap_buffer_real)
    gl_unmap_buffer_real =
        (GLUnmapBufferProc)eglGetProcAddress("glUnmapBuffer");

  GLint vao = 0;
  GLint array_buffer = 0;
  GLint element_buffer = 0;
  glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vao);
  glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &array_buffer);
  glGetIntegerv(GL_ELEMENT_ARRAY_BUFFER_BINDING, &element_buffer);

  GLuint block_index = 0xffffffffu;
  GLint block_binding = -1;
  GLint block_size = 0;
  GLint block_vertex = 0;
  GLint uniform_buffer = 0;
  int64_t uniform_start = 0;
  int64_t uniform_size = 0;
  GLfloat uniform_values[12] = {0};
  GLint uniform_value_count = 0;
  GLint uniform_buffer_bytes = 0;
  GLint uniform_buffer_mapped = 0;
  GLboolean uniform_unmapped = GL_FALSE;

  if (gl_get_uniform_block_index_real &&
      gl_get_active_uniform_block_iv_real) {
    block_index = gl_get_uniform_block_index_real(
        g_mc[mc_current_slot()].program, "vb0");
    if (block_index != 0xffffffffu) {
      gl_get_active_uniform_block_iv_real(g_mc[mc_current_slot()].program,
                                          block_index,
                                          GL_UNIFORM_BLOCK_BINDING,
                                          &block_binding);
      gl_get_active_uniform_block_iv_real(g_mc[mc_current_slot()].program,
                                          block_index,
                                          GL_UNIFORM_BLOCK_DATA_SIZE,
                                          &block_size);
      gl_get_active_uniform_block_iv_real(
          g_mc[mc_current_slot()].program, block_index,
          GL_UNIFORM_BLOCK_REFERENCED_BY_VERTEX_SHADER, &block_vertex);
    }
  }
  if (block_binding >= 0 && gl_get_integeri_v_real) {
    gl_get_integeri_v_real(GL_UNIFORM_BUFFER_BINDING, (GLuint)block_binding,
                           &uniform_buffer);
    if (gl_get_integer64i_v_real) {
      gl_get_integer64i_v_real(GL_UNIFORM_BUFFER_START,
                               (GLuint)block_binding, &uniform_start);
      gl_get_integer64i_v_real(GL_UNIFORM_BUFFER_SIZE,
                               (GLuint)block_binding, &uniform_size);
    } else {
      GLint start32 = 0;
      GLint size32 = 0;
      gl_get_integeri_v_real(GL_UNIFORM_BUFFER_START, (GLuint)block_binding,
                             &start32);
      gl_get_integeri_v_real(GL_UNIFORM_BUFFER_SIZE, (GLuint)block_binding,
                             &size32);
      uniform_start = start32;
      uniform_size = size32;
    }
  }

  GLint saved_uniform_buffer = 0;
  glGetIntegerv(GL_UNIFORM_BUFFER_BINDING, &saved_uniform_buffer);
  if (uniform_buffer && uniform_start >= 0 && uniform_size > 0 &&
      gl_map_buffer_range_real && gl_unmap_buffer_real) {
    glBindBuffer(GL_UNIFORM_BUFFER, (GLuint)uniform_buffer);
    glGetBufferParameteriv(GL_UNIFORM_BUFFER, GL_BUFFER_SIZE,
                           &uniform_buffer_bytes);
    glGetBufferParameteriv(GL_UNIFORM_BUFFER, GL_BUFFER_MAPPED,
                           &uniform_buffer_mapped);
    const int64_t available = uniform_buffer_bytes - uniform_start;
    int64_t read_bytes = uniform_size;
    if (read_bytes > (int64_t)sizeof(uniform_values))
      read_bytes = sizeof(uniform_values);
    if (!uniform_buffer_mapped && available > 0 && read_bytes > available)
      read_bytes = available;
    if (!uniform_buffer_mapped && available >= read_bytes &&
        read_bytes >= (int64_t)sizeof(GLfloat)) {
      void *mapped = gl_map_buffer_range_real(
          GL_UNIFORM_BUFFER, (GLintptr)uniform_start,
          (GLsizeiptr)read_bytes, GL_MAP_READ_BIT);
      if (mapped) {
        memcpy(uniform_values, mapped, (size_t)read_bytes);
        uniform_value_count = (GLint)(read_bytes / sizeof(GLfloat));
        uniform_unmapped = gl_unmap_buffer_real(GL_UNIFORM_BUFFER);
      }
    }
  }
  glBindBuffer(GL_UNIFORM_BUFFER, (GLuint)saved_uniform_buffer);

  GLint attrib[2][8] = {{0}};
  void *attrib_pointer[2] = {0};
  GLfloat attrib_current[2][4] = {{0}};
  for (GLuint index = 0; index < 2; index++) {
    glGetVertexAttribiv(index, GL_VERTEX_ATTRIB_ARRAY_ENABLED,
                        &attrib[index][0]);
    glGetVertexAttribiv(index, GL_VERTEX_ATTRIB_ARRAY_SIZE,
                        &attrib[index][1]);
    glGetVertexAttribiv(index, GL_VERTEX_ATTRIB_ARRAY_TYPE,
                        &attrib[index][2]);
    glGetVertexAttribiv(index, GL_VERTEX_ATTRIB_ARRAY_STRIDE,
                        &attrib[index][3]);
    glGetVertexAttribiv(index, GL_VERTEX_ATTRIB_ARRAY_NORMALIZED,
                        &attrib[index][4]);
    glGetVertexAttribiv(index, GL_VERTEX_ATTRIB_ARRAY_INTEGER,
                        &attrib[index][5]);
    glGetVertexAttribiv(index, GL_VERTEX_ATTRIB_ARRAY_DIVISOR,
                        &attrib[index][6]);
    glGetVertexAttribiv(index, GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING,
                        &attrib[index][7]);
    glGetVertexAttribPointerv(index, GL_VERTEX_ATTRIB_ARRAY_POINTER,
                              &attrib_pointer[index]);
    glGetVertexAttribfv(index, GL_CURRENT_VERTEX_ATTRIB,
                        attrib_current[index]);
  }

  GLuint vertex_indices[3] = {0};
  GLint vertex_index_count = count < 3 ? count : 3;
  GLint element_buffer_bytes = 0;
  GLint element_buffer_mapped = 0;
  GLboolean element_unmapped = GL_FALSE;
  GLushort element_head[16] = {0};
  GLboolean element_head_unmapped = GL_FALSE;
  if (vertex_index_count < 0)
    vertex_index_count = 0;
  if (!index_type) {
    for (GLint i = 0; i < vertex_index_count; i++)
      vertex_indices[i] = (GLuint)(first + i);
  } else {
    const int index_bytes = gl_diag_gl_type_bytes(index_type);
    vertex_index_count = 0;
    if (element_buffer && index_bytes > 0 && count > 0 &&
        gl_map_buffer_range_real && gl_unmap_buffer_real) {
      glGetBufferParameteriv(GL_ELEMENT_ARRAY_BUFFER, GL_BUFFER_SIZE,
                             &element_buffer_bytes);
      glGetBufferParameteriv(GL_ELEMENT_ARRAY_BUFFER, GL_BUFFER_MAPPED,
                             &element_buffer_mapped);
      const uintptr_t index_offset = (uintptr_t)indices;
      const GLint wanted = count < 3 ? count : 3;
      const uint64_t read_bytes = (uint64_t)wanted * (uint64_t)index_bytes;
      if (!element_buffer_mapped &&
          index_offset + read_bytes <= (uint64_t)element_buffer_bytes) {
        void *mapped = gl_map_buffer_range_real(
            GL_ELEMENT_ARRAY_BUFFER, (GLintptr)index_offset,
            (GLsizeiptr)read_bytes, GL_MAP_READ_BIT);
        if (mapped) {
          for (GLint i = 0; i < wanted; i++) {
            if (index_type == GL_UNSIGNED_BYTE)
              vertex_indices[i] = ((const GLubyte *)mapped)[i];
            else if (index_type == GL_UNSIGNED_SHORT)
              vertex_indices[i] = ((const GLushort *)mapped)[i];
            else if (index_type == GL_UNSIGNED_INT)
              vertex_indices[i] = ((const GLuint *)mapped)[i];
          }
          vertex_index_count = wanted;
          element_unmapped =
              gl_unmap_buffer_real(GL_ELEMENT_ARRAY_BUFFER);
        }
      }
    }
  }
  if (element_buffer && !element_buffer_mapped &&
      element_buffer_bytes >= (GLint)sizeof(element_head) &&
      gl_map_buffer_range_real && gl_unmap_buffer_real) {
    void *mapped = gl_map_buffer_range_real(
        GL_ELEMENT_ARRAY_BUFFER, 0, sizeof(element_head), GL_MAP_READ_BIT);
    if (mapped) {
      memcpy(element_head, mapped, sizeof(element_head));
      element_head_unmapped =
          gl_unmap_buffer_real(GL_ELEMENT_ARRAY_BUFFER);
    }
  }

  GLfloat attribute_values[2][3][4] = {{{0}}};
  GLfloat attribute_base_values[2][3][4] = {{{0}}};
  uint32_t attribute_raw[2][3][4] = {{{0}}};
  GLboolean attribute_unmapped[2] = {GL_FALSE, GL_FALSE};
  GLboolean attribute_base_unmapped[2] = {GL_FALSE, GL_FALSE};
  GLint attribute_buffer_bytes[2] = {0, 0};
  for (GLuint attribute = 0; attribute < 2; attribute++) {
    const GLint enabled = attrib[attribute][0];
    const GLint components = attrib[attribute][1];
    const GLenum type = (GLenum)attrib[attribute][2];
    GLint stride = attrib[attribute][3];
    const GLuint buffer = (GLuint)attrib[attribute][7];
    const int type_bytes = gl_diag_gl_type_bytes(type);
    const int element_bytes = components * type_bytes;
    if (!enabled || !buffer || type_bytes <= 0 || components < 1 ||
        components > 4 || vertex_index_count < 1 ||
        !gl_map_buffer_range_real || !gl_unmap_buffer_real)
      continue;
    if (!stride)
      stride = element_bytes;
    GLuint min_index = vertex_indices[0];
    GLuint max_index = vertex_indices[0];
    for (GLint i = 1; i < vertex_index_count; i++) {
      if (vertex_indices[i] < min_index)
        min_index = vertex_indices[i];
      if (vertex_indices[i] > max_index)
        max_index = vertex_indices[i];
    }
    const uint64_t pointer_offset = (uintptr_t)attrib_pointer[attribute];
    const uint64_t map_start = pointer_offset + (uint64_t)min_index * stride;
    const uint64_t map_end = pointer_offset + (uint64_t)max_index * stride +
                             (uint64_t)element_bytes;
    glBindBuffer(GL_ARRAY_BUFFER, buffer);
    GLint buffer_bytes = 0;
    GLint buffer_mapped = 0;
    glGetBufferParameteriv(GL_ARRAY_BUFFER, GL_BUFFER_SIZE, &buffer_bytes);
    attribute_buffer_bytes[attribute] = buffer_bytes;
    glGetBufferParameteriv(GL_ARRAY_BUFFER, GL_BUFFER_MAPPED, &buffer_mapped);
    if (!buffer_mapped && map_end > map_start &&
        map_end <= (uint64_t)buffer_bytes) {
      const uint64_t map_bytes = map_end - map_start;
      const unsigned char *mapped = (const unsigned char *)
          gl_map_buffer_range_real(GL_ARRAY_BUFFER, (GLintptr)map_start,
                                   (GLsizeiptr)map_bytes, GL_MAP_READ_BIT);
      if (mapped) {
        for (GLint vertex = 0; vertex < vertex_index_count; vertex++) {
          const uint64_t relative =
              (uint64_t)(vertex_indices[vertex] - min_index) * stride;
          const unsigned char *source = mapped + relative;
          const int copy_bytes = element_bytes < 16 ? element_bytes : 16;
          memcpy(attribute_raw[attribute][vertex], source,
                 (size_t)copy_bytes);
          if (type == GL_FLOAT)
            memcpy(attribute_values[attribute][vertex], source,
                   (size_t)element_bytes);
        }
        attribute_unmapped[attribute] =
            gl_unmap_buffer_real(GL_ARRAY_BUFFER);
      }
    }
    const uint64_t base_start = pointer_offset;
    const uint64_t base_end = pointer_offset + (uint64_t)2 * stride +
                              (uint64_t)element_bytes;
    if (!buffer_mapped && base_end > base_start &&
        base_end <= (uint64_t)buffer_bytes) {
      const uint64_t base_bytes = base_end - base_start;
      const unsigned char *mapped = (const unsigned char *)
          gl_map_buffer_range_real(GL_ARRAY_BUFFER, (GLintptr)base_start,
                                   (GLsizeiptr)base_bytes, GL_MAP_READ_BIT);
      if (mapped) {
        if (type == GL_FLOAT) {
          for (GLint vertex = 0; vertex < 3; vertex++)
            memcpy(attribute_base_values[attribute][vertex],
                   mapped + (uint64_t)vertex * stride,
                   (size_t)element_bytes);
        }
        attribute_base_unmapped[attribute] =
            gl_unmap_buffer_real(GL_ARRAY_BUFFER);
      }
    }
  }
  glBindBuffer(GL_ARRAY_BUFFER, (GLuint)array_buffer);

  const GLenum diag_error = glGetError();
  debugPrintf("GL compose vertex seq=%u draw=0x%x first=%d count=%d "
              "index=0x%x/%p vao=%d array=%d element=%d/%d/%d/%d "
              "indices=%u,%u,%u error=0x%x\n",
              experiment->sequence, draw_mode, first, count, index_type,
              indices, vao, array_buffer, element_buffer,
              element_buffer_bytes, element_buffer_mapped,
              element_unmapped, vertex_indices[0], vertex_indices[1],
              vertex_indices[2], diag_error);
  debugPrintf("GL compose element head seq=%u unmapped=%d "
              "%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u\n",
              experiment->sequence, element_head_unmapped,
              element_head[0], element_head[1], element_head[2],
              element_head[3], element_head[4], element_head[5],
              element_head[6], element_head[7], element_head[8],
              element_head[9], element_head[10], element_head[11],
              element_head[12], element_head[13], element_head[14],
              element_head[15]);
  debugPrintf("GL compose vb0 seq=%u block=%u binding=%d bytes=%d "
              "vertex=%d buffer=%d range=%lld+%lld storage=%d mapped=%d "
              "unmapped=%d values=%d "
              "%g,%g,%g,%g / %g,%g,%g,%g / %g,%g,%g,%g\n",
              experiment->sequence, block_index, block_binding, block_size,
              block_vertex, uniform_buffer, (long long)uniform_start,
              (long long)uniform_size, uniform_buffer_bytes,
              uniform_buffer_mapped, uniform_unmapped, uniform_value_count,
              uniform_values[0], uniform_values[1], uniform_values[2],
              uniform_values[3], uniform_values[4], uniform_values[5],
              uniform_values[6], uniform_values[7], uniform_values[8],
              uniform_values[9], uniform_values[10], uniform_values[11]);
  for (GLuint attribute = 0; attribute < 2; attribute++) {
    debugPrintf("GL compose attrib%u seq=%u enabled=%d size=%d type=0x%x "
                "stride=%d normalized=%d integer=%d divisor=%d buffer=%d "
                "pointer=%p storage=%d current=%g,%g,%g,%g unmapped=%d "
                "v0=%g,%g,%g,%g v1=%g,%g,%g,%g v2=%g,%g,%g,%g "
                "base=%d/%g,%g,%g,%g / %g,%g,%g,%g / %g,%g,%g,%g "
                "raw0=%08x,%08x,%08x,%08x\n",
                attribute, experiment->sequence, attrib[attribute][0],
                attrib[attribute][1], attrib[attribute][2],
                attrib[attribute][3], attrib[attribute][4],
                attrib[attribute][5], attrib[attribute][6],
                attrib[attribute][7], attrib_pointer[attribute],
                attribute_buffer_bytes[attribute],
                attrib_current[attribute][0], attrib_current[attribute][1],
                attrib_current[attribute][2], attrib_current[attribute][3],
                attribute_unmapped[attribute],
                attribute_values[attribute][0][0],
                attribute_values[attribute][0][1],
                attribute_values[attribute][0][2],
                attribute_values[attribute][0][3],
                attribute_values[attribute][1][0],
                attribute_values[attribute][1][1],
                attribute_values[attribute][1][2],
                attribute_values[attribute][1][3],
                attribute_values[attribute][2][0],
                attribute_values[attribute][2][1],
                attribute_values[attribute][2][2],
                attribute_values[attribute][2][3],
                attribute_base_unmapped[attribute],
                attribute_base_values[attribute][0][0],
                attribute_base_values[attribute][0][1],
                attribute_base_values[attribute][0][2],
                attribute_base_values[attribute][0][3],
                attribute_base_values[attribute][1][0],
                attribute_base_values[attribute][1][1],
                attribute_base_values[attribute][1][2],
                attribute_base_values[attribute][1][3],
                attribute_base_values[attribute][2][0],
                attribute_base_values[attribute][2][1],
                attribute_base_values[attribute][2][2],
                attribute_base_values[attribute][2][3],
                attribute_raw[attribute][0][0],
                attribute_raw[attribute][0][1],
                attribute_raw[attribute][0][2],
                attribute_raw[attribute][0][3]);
  }
}

#define GL_FALLBACK_PROGRAM_SLOTS 4
typedef struct {
  EGLContext context;
  GLuint program;
  GLint scene_location;
  GLint curve_location;
  GLint filter_location;
  GLint bloom_location;
  GLint configured_curve;
  int configured_filter;
  int configured_bloom;
  int uniforms_initialized;
  int attempted;
  uint32_t logged_match;
} GLFallbackProgram;

static GLFallbackProgram gl_fallback_programs[GL_FALLBACK_PROGRAM_SLOTS];
static pthread_mutex_t gl_fallback_registry_mutex = PTHREAD_MUTEX_INITIALIZER;

static GLuint gl_diag_compile_fallback_shader(GLenum type,
                                               const char *source) {
  const GLuint shader = glCreateShader(type);
  if (!shader)
    return 0;
  glShaderSource(shader, 1, &source, NULL);
  glCompileShader(shader);
  GLint compiled = GL_FALSE;
  glGetShaderiv(shader, GL_COMPILE_STATUS, &compiled);
  if (compiled == GL_TRUE)
    return shader;
  char log[2048] = {0};
  GLsizei length = 0;
  glGetShaderInfoLog(shader, sizeof(log) - 1, &length, log);
  debugPrintf("GL fallback shader compile failed type=0x%x len=%d: %s\n",
              type, length, log[0] ? log : "(empty)");
  glDeleteShader(shader);
  return 0;
}

static GLFallbackProgram *gl_diag_get_fallback_program(void) {
  const EGLContext context = eglGetCurrentContext();
  if (context == EGL_NO_CONTEXT) return NULL;
  for (int i = 0; i < GL_FALLBACK_PROGRAM_SLOTS; i++)
    if (__atomic_load_n(&gl_fallback_programs[i].context, __ATOMIC_ACQUIRE) == context &&
        __atomic_load_n(&gl_fallback_programs[i].attempted, __ATOMIC_ACQUIRE))
      return &gl_fallback_programs[i];
  pthread_mutex_lock(&gl_fallback_registry_mutex);
  GLFallbackProgram *entry = NULL;
  for (int i = 0; i < GL_FALLBACK_PROGRAM_SLOTS; i++) {
    if (gl_fallback_programs[i].context == context && gl_fallback_programs[i].attempted) {
      pthread_mutex_unlock(&gl_fallback_registry_mutex);
      return &gl_fallback_programs[i];
    }
    if (!entry && gl_fallback_programs[i].context == EGL_NO_CONTEXT)
      entry = &gl_fallback_programs[i];
  }
  if (!entry) {
    pthread_mutex_unlock(&gl_fallback_registry_mutex);
    return NULL;
  }
  __atomic_store_n(&entry->context, context, __ATOMIC_RELEASE);

  static const char vertex_source[] =
      "#version 300 es\n"
      "precision highp float;\n"
      "out highp vec2 fallback_uv;\n"
      "void main() {\n"
      "  vec2 p;\n"
      "  if (gl_VertexID == 0) p = vec2(-1.0, -1.0);\n"
      "  else if (gl_VertexID == 1) p = vec2(3.0, -1.0);\n"
      "  else p = vec2(-1.0, 3.0);\n"
      "  gl_Position = vec4(p, 0.0, 1.0);\n"
      "  fallback_uv = vec2(p.x * 0.5 + 0.5, "
      "1.0 - (p.y * 0.5 + 0.5));\n"
      "}\n";
  static const char fragment_source[] =
      "#version 300 es\n"
      "precision highp float;\n"
      "uniform sampler2D fallback_scene;\n"
      "uniform int fallback_curve;\n"
      "uniform int fallback_filter;\n"
      "uniform int fallback_bloom;\n"
      "in highp vec2 fallback_uv;\n"
      "layout(location = 0) out vec4 fallback_color;\n"
      "vec3 sample_scene(vec2 uv) {\n"
      "  vec3 c = texture(fallback_scene, uv).rgb;\n"
      "  if (fallback_curve == 1) return sqrt(max(c, vec3(0.0)));\n"
      "  if (fallback_curve == 2) return pow(max(c, vec3(0.0)), vec3(1.0 / 2.2));\n"
      "  return c;\n"
      "}\n"
      "float luma(vec3 c) { return dot(c, vec3(0.299, 0.587, 0.114)); }\n"
      "void main() {\n"
      "  vec3 c = sample_scene(fallback_uv);\n"
      "  vec2 px = 1.0 / vec2(textureSize(fallback_scene, 0));\n"
      "  int sharpness = fallback_filter & 3;\n"
      "  if (sharpness > 0 || (fallback_filter & 4) != 0) {\n"
      "    vec3 nw = sample_scene(fallback_uv + px * vec2(-1.0, -1.0));\n"
      "    vec3 ne = sample_scene(fallback_uv + px * vec2( 1.0, -1.0));\n"
      "    vec3 sw = sample_scene(fallback_uv + px * vec2(-1.0,  1.0));\n"
      "    vec3 se = sample_scene(fallback_uv + px * vec2( 1.0,  1.0));\n"
      "    if ((fallback_filter & 4) != 0) {\n"
      "      float a = luma(nw), b = luma(ne), d = luma(sw), e = luma(se), m = luma(c);\n"
      "      float low = min(m, min(min(a,b), min(d,e)));\n"
      "      float high = max(m, max(max(a,b), max(d,e)));\n"
      "      if (high - low > max(0.035, high * 0.095)) {\n"
      "        vec2 dir = vec2((d+e)-(a+b), (a+d)-(b+e));\n"
      "        float reduce = max((a+b+d+e) * 0.03125, 0.0078);\n"
      "        dir = clamp(dir / (min(abs(dir.x), abs(dir.y)) + reduce), -6.0, 6.0) * px;\n"
      "        vec3 inner = 0.5 * (sample_scene(fallback_uv - dir / 6.0) + sample_scene(fallback_uv + dir / 6.0));\n"
      "        vec3 outer = 0.5 * inner + 0.25 * (sample_scene(fallback_uv - dir * 0.5) + sample_scene(fallback_uv + dir * 0.5));\n"
      "        c = luma(outer) < low || luma(outer) > high ? inner : outer;\n"
      "      }\n"
      "    }\n"
      "    if (sharpness > 0) {\n"
      "      float amount = sharpness == 1 ? 0.17 : 0.30;\n"
      "      if ((fallback_filter & 4) != 0) amount *= 0.55;\n"
      "      c += amount * clamp(c - (nw + ne + sw + se) * 0.25, vec3(-0.2), vec3(0.2));\n"
      "    }\n"
      "  }\n"
      "  if (fallback_bloom != 0) {\n"
      "    vec2 spread = px * 3.0;\n"
      "    vec3 glow = vec3(0.0);\n"
      "    for (int i = 0; i < 4; ++i) {\n"
      "      vec2 offset = vec2((i & 1) != 0 ? spread.x : -spread.x,\n"
      "                         (i & 2) != 0 ? spread.y : -spread.y);\n"
      "      vec3 tap = sample_scene(fallback_uv + offset);\n"
      "      glow += tap * smoothstep(0.73, 0.98, luma(tap));\n"
      "    }\n"
      "    c += glow * 0.12 * max(vec3(1.0) - c, vec3(0.0));\n"
      "  }\n"
      "  fallback_color = vec4(c, 1.0);\n"
      "}\n";

  const GLuint vertex =
      gl_diag_compile_fallback_shader(GL_VERTEX_SHADER, vertex_source);
  const GLuint fragment =
      gl_diag_compile_fallback_shader(GL_FRAGMENT_SHADER, fragment_source);
  if (!vertex || !fragment) {
    if (vertex)
      glDeleteShader(vertex);
    if (fragment)
      glDeleteShader(fragment);
    __atomic_store_n(&entry->attempted, 1, __ATOMIC_RELEASE);
    pthread_mutex_unlock(&gl_fallback_registry_mutex);
    return entry;
  }
  const GLuint program = glCreateProgram();
  if (program) {
    glAttachShader(program, vertex);
    glAttachShader(program, fragment);
    glLinkProgram(program);
    GLint linked = GL_FALSE;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (linked == GL_TRUE) {
      entry->program = program;
      entry->scene_location =
          glGetUniformLocation(program, "fallback_scene");
      entry->curve_location =
          glGetUniformLocation(program, "fallback_curve");
      entry->filter_location = glGetUniformLocation(program, "fallback_filter");
      entry->bloom_location = glGetUniformLocation(program, "fallback_bloom");
      debugPrintf("GL fallback program ready context=%p program=%u "
                  "scene=%d curve=%d\n",
                  context, program, entry->scene_location,
                  entry->curve_location);
    } else {
      char log[2048] = {0};
      GLsizei length = 0;
      glGetProgramInfoLog(program, sizeof(log) - 1, &length, log);
      debugPrintf("GL fallback program link failed len=%d: %s\n", length,
                  log[0] ? log : "(empty)");
      glDeleteProgram(program);
    }
  }
  glDeleteShader(vertex);
  glDeleteShader(fragment);
  __atomic_store_n(&entry->attempted, 1, __ATOMIC_RELEASE);
  pthread_mutex_unlock(&gl_fallback_registry_mutex);
  return entry;
}

static int gl_diag_draw_fallback(GLenum mode, unsigned int curve) {
  GLFallbackProgram *entry = gl_diag_get_fallback_program();
  if (!entry || !entry->program)
    return 0;
  const int slot = mc_current_slot();
  GLint saved_program = slot >= 0 ? (GLint)g_mc[slot].program : 0;
  if (slot < 0 || !saved_program)
    glGetIntegerv(GL_CURRENT_PROGRAM, &saved_program);
  if (slot >= 0 && pes_controller_match_hud_inplay()) {
    const uint32_t match = pes_controller_match_hud_session();
    if (match && entry->logged_match != match) {
      typedef void (*GetTextureLevel)(GLenum, GLint, GLenum, GLint *);
      GetTextureLevel get_level = (GetTextureLevel)eglGetProcAddress("glGetTexLevelParameteriv");
      GLint width = 0, height = 0;
      if (get_level) {
        const unsigned active = g_mc[slot].active_texture;
        glActiveTexture(GL_TEXTURE0);
        get_level(GL_TEXTURE_2D, 0, 0x1000 /* GL_TEXTURE_WIDTH */, &width);
        get_level(GL_TEXTURE_2D, 0, 0x1001 /* GL_TEXTURE_HEIGHT */, &height);
        glActiveTexture(GL_TEXTURE0 + active);
      }
      char message[144];
      snprintf(message, sizeof(message), "v172 match=%u scene=%dx%d viewport=%dx%d",
               match, width, height, g_mc[slot].viewport[2], g_mc[slot].viewport[3]);
      scene_runtime_note("match render 3D", message);
      entry->logged_match = match;
    }
  }
  glUseProgram(entry->program);
  const int sharpness = video_sharpness();
  const int filter = (sharpness > 1 ? sharpness - 1 : 0) |
      (video_anti_aliasing() == 2 ? 4 : 0);
  const int bloom = video_bloom() == 2;
  if (!entry->uniforms_initialized || entry->configured_filter != filter ||
      entry->configured_bloom != bloom) {
    if (entry->filter_location >= 0) glUniform1i(entry->filter_location, filter);
    if (entry->bloom_location >= 0) glUniform1i(entry->bloom_location, bloom);
    entry->configured_filter = filter;
    entry->configured_bloom = bloom;
  }
  if (!entry->uniforms_initialized ||
      entry->configured_curve != (GLint)curve) {
    if (entry->scene_location >= 0)
      glUniform1i(entry->scene_location, 0);
    if (entry->curve_location >= 0)
      glUniform1i(entry->curve_location, (GLint)curve);
    entry->configured_curve = (GLint)curve;
    entry->uniforms_initialized = 1;
  }
  glDrawArrays(mode, 0, 3);
  glUseProgram((GLuint)saved_program);
  return 1;
}

static void gl_diag_trace_default_draw(const char *kind, GLsizei count,
                                       GLsizei instances) {
  const int slot = mc_current_slot();
  if (slot < 0 || g_mc[slot].framebuffer != 0 ||
      g_mc[slot].trace_default_draws == 0)
    return;
  const unsigned int order = 13 - g_mc[slot].trace_default_draws;
  debugPrintf("GL compose draw=%u kind=%s count=%d instances=%d program=%u "
              "tex=%u,%u,%u,%u sampler=%u,%u,%u,%u active=%u\n",
              order, kind, count, instances, g_mc[slot].program,
              g_mc[slot].texture2d[0], g_mc[slot].texture2d[1],
              g_mc[slot].texture2d[2], g_mc[slot].texture2d[3],
              g_mc[slot].sampler[0], g_mc[slot].sampler[1],
              g_mc[slot].sampler[2], g_mc[slot].sampler[3],
              g_mc[slot].active_texture);
  g_mc[slot].trace_default_draws--;
}

#ifdef DEBUG_LOG
typedef struct {
  GLuint program;
  EGLContext context;
  unsigned features;
  int seen;
  StadiumDiagnosticGate gate;
} StadiumProgramProbe;
static __thread StadiumProgramProbe stadium_program_probes[128];

static void stadium_diag_forget(GLuint program) {
  memset(&stadium_program_probes[program % 128u], 0,
         sizeof(StadiumProgramProbe));
}

static unsigned stadium_diag_program(GLuint program) {
  GLuint shaders[8] = {0};
  GLsizei count = 0;
  unsigned features = 0;
  glGetAttachedShaders(program, 8, &count, shaders);
  // Bound source dumping per render thread, deduplicated by body fingerprint.
  // The log is local diagnostic output, never a public source asset.
  static __thread uint32_t dumped[24];
  static __thread unsigned dumped_count;
  static __thread size_t dumped_bytes;
  for (GLsizei i = 0; i < count; ++i) {
    GLint type = 0, length = 0;
    glGetShaderiv(shaders[i], GL_SHADER_TYPE, &type);
    if (type != GL_FRAGMENT_SHADER) continue;
    glGetShaderiv(shaders[i], GL_SHADER_SOURCE_LENGTH, &length);
    if (length <= 1 || length > 512 * 1024) continue;
    char *source = calloc((size_t)length + 1u, 1u);
    if (!source) continue;
    glGetShaderSource(shaders[i], length, NULL, source);
    unsigned flags = stadium_diagnostic_features(source);
    features |= flags;
    if (flags) {
      const char *body = strstr(source, "void main()");
      uint32_t hash = stadium_diagnostic_hash(body ? body : source);
      debugPrintf("roof-diag: program=%u shader=%u body=%08x features=%u bytes=%d\n",
                  program, shaders[i], hash, flags, length);
      unsigned j = 0;
      while (j < dumped_count && dumped[j] != hash) ++j;
      if (j == dumped_count && dumped_count < 24u &&
          dumped_bytes + (size_t)length <= 1024u * 1024u) {
        dumped[dumped_count++] = hash;
        dumped_bytes += (size_t)length;
        debugPrintf("roof-diag: source-begin program=%u shader=%u body=%08x\n%s\n"
                    "roof-diag: source-end program=%u shader=%u\n",
                    program, shaders[i], hash, source, program, shaders[i]);
      }
    }
    free(source);
  }
  return features;
}

static void stadium_diag_draw(const char *kind, GLsizei count) {
  const int slot = mc_current_slot();
  if (slot < 0 || !g_mc[slot].program) return;
  const GLuint program = g_mc[slot].program;
  StadiumProgramProbe *probe = &stadium_program_probes[program % 128u];
  if (!probe->seen || probe->program != program || probe->context != g_mc[slot].ctx) {
    memset(probe, 0, sizeof(*probe));
    probe->seen = 1;
    probe->program = program;
    probe->context = g_mc[slot].ctx;
    probe->features = stadium_diag_program(program);
  }
  if (!probe->features) return;
  const unsigned day = pes_controller_stadium_is_day();
  const unsigned enabled = pes_controller_roof_shadow_enabled();
  const uint64_t now = armTicksToNs(armGetSystemTick());
  if (!stadium_diagnostic_due(&probe->gate, now, program,
                              day * 2u + enabled, 2000000000ULL)) return;

  GLint actual_program = 0, fbo = 0, active = 0;
  glGetIntegerv(GL_CURRENT_PROGRAM, &actual_program);
  glGetIntegerv(GL_FRAMEBUFFER_BINDING, &fbo);
  glGetIntegerv(GL_ACTIVE_TEXTURE, &active);
  const GLint location = glGetUniformLocation(program, "nxRoofDisabled");
  GLfloat value = -1.0f;
  if (location >= 0) glGetUniformfv(program, location, &value);
  debugPrintf("roof-diag: draw ms=%llu kind=%s count=%d ctx=%p program=%u/%d "
              "fbo=%d features=%u day=%u enabled=%u desired=%u loc=%d actual=%g "
              "blend=%u depth=%u\n",
              (unsigned long long)(now / 1000000u), kind, count,
              (void *)g_mc[slot].ctx, program, actual_program, fbo,
              probe->features, day, enabled, day && !enabled, location, value,
              glIsEnabled(GL_BLEND), glIsEnabled(GL_DEPTH_TEST));
  // Query sampler units rather than assuming ps1 is bound on unit 1. Restore
  // active texture exactly; no texture, sampler, uniform or framebuffer writes.
  for (unsigned i = 0; i < 8u; ++i) {
    char name[16];
    snprintf(name, sizeof(name), "ps%u", i);
    GLint loc = glGetUniformLocation(program, name), unit = -1, texture = -1;
    if (loc < 0) continue;
    glGetUniformiv(program, loc, &unit);
    if (unit >= 0 && unit < 8) {
      glActiveTexture(GL_TEXTURE0 + unit);
      glGetIntegerv(GL_TEXTURE_BINDING_2D, &texture);
    }
    debugPrintf("roof-diag: sampler program=%u name=%s unit=%d texture2d=%d\n",
                program, name, unit, texture);
  }
  glActiveTexture((GLenum)active);
}
#endif

static void glDrawArrays_diag(GLenum mode, GLint first, GLsizei count) {
#ifdef DEBUG_LOG
  stadium_diag_draw("arrays", count);
  __atomic_fetch_add(&gl_diag_draw_arrays, 1, __ATOMIC_RELAXED);
  const int slot = mc_current_slot();
  const int offscreen = slot >= 0 && g_mc[slot].framebuffer != 0;
  __atomic_fetch_add(offscreen ? &gl_diag_draw_offscreen
                               : &gl_diag_draw_default,
                     1, __ATOMIC_RELAXED);
  if (count > 0)
    __atomic_fetch_add(&gl_diag_vertices, (uint64_t)count, __ATOMIC_RELAXED);
  gl_diag_trace_default_draw("arrays", count, 1);
#endif
  const GLComposeExperiment experiment =
      gl_diag_prepare_compose_experiment(count);
#ifdef DEBUG_LOG
  gl_diag_dump_compose_vertex_state(&experiment, mode, first, count, 0, NULL);
#endif
#ifdef PERF_TRACE
  const uint64_t draw_begin = perf_trace_now_ns();
#endif
#ifdef NEAR_CAMERA_TRACE
  nx_gpu_draw_begin();
#endif
  NX_NEAR_BEGIN();
  glDrawArrays(mode, first, count);
  NX_NEAR_DRAW(count > 0 ? (uint64_t)count : 0);
#ifdef PERF_TRACE
  perf_match_draw(count > 0 ? (uint64_t)count : 0, perf_trace_now_ns() - draw_begin);
#endif
  gl_diag_finish_compose_experiment(&experiment);
}

static void glDrawElements_diag(GLenum mode, GLsizei count, GLenum type,
                                const void *indices) {
#ifdef DEBUG_LOG
  stadium_diag_draw("elements", count);
  __atomic_fetch_add(&gl_diag_draw_elements, 1, __ATOMIC_RELAXED);
  const int slot = mc_current_slot();
  const int offscreen = slot >= 0 && g_mc[slot].framebuffer != 0;
  __atomic_fetch_add(offscreen ? &gl_diag_draw_offscreen
                               : &gl_diag_draw_default,
                     1, __ATOMIC_RELAXED);
  if (count > 0) {
    __atomic_fetch_add(&gl_diag_indices, (uint64_t)count, __ATOMIC_RELAXED);
    __atomic_fetch_add(offscreen ? &gl_diag_indices_offscreen
                                 : &gl_diag_indices_default,
                       (uint64_t)count, __ATOMIC_RELAXED);
  }
  gl_diag_trace_default_draw("elements", count, 1);
#endif
  const GLComposeExperiment experiment =
      gl_diag_prepare_compose_experiment(count);
#ifdef DEBUG_LOG
  gl_diag_dump_compose_vertex_state(&experiment, mode, 0, count, type,
                                    indices);
#endif
#ifdef PERF_TRACE
  const uint64_t draw_begin = perf_trace_now_ns();
#endif
#ifdef NEAR_CAMERA_TRACE
  nx_gpu_draw_begin();
#endif
  NX_NEAR_BEGIN();
  glDrawElements(mode, count, type, indices);
  NX_NEAR_DRAW(count > 0 ? (uint64_t)count : 0);
#ifdef PERF_TRACE
  perf_match_draw(count > 0 ? (uint64_t)count : 0, perf_trace_now_ns() - draw_begin);
#endif
  gl_diag_finish_compose_experiment(&experiment);
}

#ifndef GL_DRAW_FRAMEBUFFER
#define GL_DRAW_FRAMEBUFFER 0x8CA9
#endif

static void gl_diag_sample_rgb(const GLint viewport[4], GLint read_format,
                               GLint read_type, unsigned int *nonzero,
                               unsigned int *max_value,
                               unsigned long long *sum,
                               unsigned int *alpha_nonzero,
                               unsigned int *alpha_max,
                               unsigned long long *alpha_sum) {
  *nonzero = 0;
  *max_value = 0;
  *sum = 0;
  *alpha_nonzero = 0;
  *alpha_max = 0;
  *alpha_sum = 0;
  if (viewport[2] < 16 || viewport[3] < 16 ||
      (read_format != GL_RGBA && read_format != 0x80E1))
    return;

  const GLint x = viewport[0] + viewport[2] / 2 - 8;
  const GLint y = viewport[1] + viewport[3] / 2 - 8;
  if (read_type == GL_UNSIGNED_BYTE) {
    unsigned char pixels[16 * 16 * 4] = {0};
    glReadPixels(x, y, 16, 16, (GLenum)read_format, (GLenum)read_type, pixels);
    for (unsigned int pixel = 0; pixel < 16 * 16; pixel++) {
      for (unsigned int channel = 0; channel < 3; channel++) {
        const unsigned int value = pixels[pixel * 4 + channel];
        *sum += value;
        if (value)
          (*nonzero)++;
        if (value > *max_value)
          *max_value = value;
      }
      const unsigned int alpha = pixels[pixel * 4 + 3];
      *alpha_sum += alpha;
      if (alpha)
        (*alpha_nonzero)++;
      if (alpha > *alpha_max)
        *alpha_max = alpha;
    }
  } else if (read_type == 0x140B) { // GL_HALF_FLOAT
    uint16_t pixels[16 * 16 * 4] = {0};
    glReadPixels(x, y, 16, 16, (GLenum)read_format, (GLenum)read_type, pixels);
    for (unsigned int pixel = 0; pixel < 16 * 16; pixel++) {
      for (unsigned int channel = 0; channel < 3; channel++) {
        const unsigned int value = pixels[pixel * 4 + channel];
        *sum += value;
        if (value)
          (*nonzero)++;
        if (value > *max_value)
          *max_value = value;
      }
      const unsigned int alpha = pixels[pixel * 4 + 3];
      *alpha_sum += alpha;
      if (alpha)
        (*alpha_nonzero)++;
      if (alpha > *alpha_max)
        *alpha_max = alpha;
    }
  }
}

static unsigned int gl_diag_sample_offscreen(GLuint framebuffer,
                                             GLuint *color_texture) {
  if (color_texture)
    *color_texture = 0;
  static volatile uint32_t transition_count;
  const uint32_t transition =
      __atomic_add_fetch(&transition_count, 1, __ATOMIC_RELAXED);
  // Sample each target independently. A global modulo can alias the frame's
  // pass count and repeatedly inspect only the final quarter-size bloom FBO.
  static __thread uint32_t target_visits[256];
  const uint32_t visit = ++target_visits[framebuffer % 256];
  if (visit > 3 && (visit % 120) != 0)
    return 0;
  const int trace_slot = mc_current_slot();
  if (trace_slot >= 0) g_mc[trace_slot].trace_default_draws = 12;

  GLint viewport[4] = {0};
  GLint color_type = GL_NONE;
  GLint color_name = 0;
  GLint depth_type = GL_NONE;
  GLint depth_name = 0;
  GLint read_format = 0;
  GLint read_type = 0;
  glGetIntegerv(GL_VIEWPORT, viewport);
  glGetIntegerv(GL_IMPLEMENTATION_COLOR_READ_FORMAT, &read_format);
  glGetIntegerv(GL_IMPLEMENTATION_COLOR_READ_TYPE, &read_type);
  glGetFramebufferAttachmentParameteriv(
      GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
      GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE, &color_type);
  glGetFramebufferAttachmentParameteriv(
      GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
      GL_FRAMEBUFFER_ATTACHMENT_OBJECT_NAME, &color_name);
  if (color_texture && color_type == GL_TEXTURE && color_name > 0)
    *color_texture = (GLuint)color_name;
  glGetFramebufferAttachmentParameteriv(
      GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT,
      GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE, &depth_type);
  glGetFramebufferAttachmentParameteriv(
      GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT,
      GL_FRAMEBUFFER_ATTACHMENT_OBJECT_NAME, &depth_name);
  const GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);

  unsigned int nonzero = 0;
  unsigned int max_value = 0;
  unsigned long long sum = 0;
  unsigned int alpha_nonzero = 0;
  unsigned int alpha_max = 0;
  unsigned long long alpha_sum = 0;
  if (status == GL_FRAMEBUFFER_COMPLETE && color_type != GL_NONE)
    gl_diag_sample_rgb(viewport, read_format, read_type, &nonzero, &max_value,
                       &sum, &alpha_nonzero, &alpha_max, &alpha_sum);

  debugPrintf("GL offscreen transition=%u fbo=%u status=0x%x "
              "vp=%d,%d,%d,%d color=0x%x/%d depth=0x%x/%d "
              "read=0x%x/0x%x sample=%u/%u/%llu alpha=%u/%u/%llu\n",
              transition, framebuffer, status, viewport[0], viewport[1],
              viewport[2], viewport[3], color_type, color_name, depth_type,
              depth_name, read_format, read_type, nonzero, max_value, sum,
              alpha_nonzero, alpha_max, alpha_sum);
  return nonzero;
}

static void glBindFramebuffer_diag(GLenum target, GLuint framebuffer) {
  const int slot = mc_current_slot();
  if ((target == GL_FRAMEBUFFER || target == GL_DRAW_FRAMEBUFFER) &&
      slot >= 0 && g_mc[slot].framebuffer &&
      g_mc[slot].framebuffer != framebuffer) {
    const GLuint previous_framebuffer = g_mc[slot].framebuffer;
    GLint color_type = 0, color = 0, depth = 0;
    glGetFramebufferAttachmentParameteriv(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
        GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE, &color_type);
    glGetFramebufferAttachmentParameteriv(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
        GL_FRAMEBUFFER_ATTACHMENT_OBJECT_NAME, &color);
    glGetFramebufferAttachmentParameteriv(GL_DRAW_FRAMEBUFFER, GL_DEPTH_ATTACHMENT,
        GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE, &depth);
#ifdef PERF_TRACE
    perf_match_target(color_type == GL_NONE && depth != GL_NONE,
                      (unsigned)g_mc[slot].viewport[2], (unsigned)g_mc[slot].viewport[3]);
#endif
    for (unsigned int i = 0; i < 8; ++i) {
      if (g_mc[slot].completed_scene[i].framebuffer == previous_framebuffer)
        g_mc[slot].completed_scene[i].texture = 0;
    }
    if (color_type == GL_TEXTURE && color > 0 && depth != GL_NONE) {
      const unsigned int i = g_mc[slot].completed_scene_next++ % 8;
      g_mc[slot].completed_scene[i].texture = (GLuint)color;
      g_mc[slot].completed_scene[i].framebuffer = g_mc[slot].framebuffer;
      g_mc[slot].completed_scene[i].width = g_mc[slot].viewport[2];
      g_mc[slot].completed_scene[i].height = g_mc[slot].viewport[3];
    }
    if (!framebuffer) {
      /* A camera cut can reattach a scene texture to the same FBO name. Read
       * this departure's attachment, including an explicit empty attachment,
       * instead of carrying the live camera's previous color target. */
      const GLuint texture = color_type == GL_TEXTURE && color > 0 ? (GLuint)color : 0;
      if (g_mc[slot].scene_framebuffer != previous_framebuffer ||
          g_mc[slot].scene_texture != texture)
        g_mc[slot].scene_compose_count = 0;
      g_mc[slot].scene_framebuffer = previous_framebuffer;
      g_mc[slot].scene_texture = texture;
      g_mc[slot].scene_compose_pending = texture &&
          g_mc[slot].viewport[2] > 0 && g_mc[slot].viewport[3] > 0;
    }
  }
#ifdef DEBUG_LOG
  // High adds intermediate targets; inspecting only the final FBO->window
  // transition misses the source scene entirely. Read before leaving each
  // non-default draw target, with per-target bounded sampling above.
  if ((target == GL_FRAMEBUFFER || target == GL_DRAW_FRAMEBUFFER) &&
      slot >= 0 && g_mc[slot].framebuffer && framebuffer &&
      g_mc[slot].framebuffer != framebuffer)
    gl_diag_sample_offscreen(g_mc[slot].framebuffer, NULL);
#endif
#ifdef PERF_TRACE
  if ((target == GL_FRAMEBUFFER || target == GL_DRAW_FRAMEBUFFER) && slot >= 0 &&
      !g_mc[slot].framebuffer && framebuffer)
    perf_match_target(0,0,0);
#endif
  glBindFramebuffer(target, framebuffer);
  if (target == GL_FRAMEBUFFER || target == GL_DRAW_FRAMEBUFFER) {
    if (slot >= 0)
      g_mc[slot].framebuffer = framebuffer;
#ifdef DEBUG_LOG
    __atomic_fetch_add(framebuffer ? &gl_diag_bind_offscreen
                                   : &gl_diag_bind_default,
                       1, __ATOMIC_RELAXED);
#endif
  }
}

static void glViewport_diag(GLint x, GLint y, GLsizei width, GLsizei height) {
  const int slot = mc_current_slot();
  if (slot >= 0) {
    g_mc[slot].viewport[0] = x;
    g_mc[slot].viewport[1] = y;
    g_mc[slot].viewport[2] = width;
    g_mc[slot].viewport[3] = height;
  }
  glViewport(x, y, width, height);
}

static void glClear_diag(GLbitfield mask) {
#ifdef DEBUG_LOG
  const int slot = mc_current_slot();
  const int offscreen = slot >= 0 && g_mc[slot].framebuffer != 0;
  __atomic_fetch_add(offscreen ? &gl_diag_clear_offscreen
                               : &gl_diag_clear_default,
                     1, __ATOMIC_RELAXED);
#endif
  glClear(mask);
}

static GLenum glCheckFramebufferStatus_diag(GLenum target) {
  const GLenum status = glCheckFramebufferStatus(target);
  if (status != GL_FRAMEBUFFER_COMPLETE) {
    static volatile uint32_t failure_count;
    const uint32_t failure =
        __atomic_add_fetch(&failure_count, 1, __ATOMIC_RELAXED);
    if (failure <= 20)
      debugPrintf("GL framebuffer INCOMPLETE target=0x%x status=0x%x tls=%p\n",
                  target, status, mc_thread_key());
  }
  return status;
}

typedef void (*GLDrawElementsInstancedProc)(GLenum, GLsizei, GLenum,
                                            const void *, GLsizei);
typedef void (*GLDrawArraysInstancedProc)(GLenum, GLint, GLsizei, GLsizei);
typedef void (*GLClearBufferfvProc)(GLenum, GLint, const GLfloat *);
typedef void (*GLClearBufferivProc)(GLenum, GLint, const GLint *);
typedef void (*GLClearBufferuivProc)(GLenum, GLint, const GLuint *);
typedef void (*GLClearBufferfiProc)(GLenum, GLint, GLfloat, GLint);
typedef void (*GLDiscardFramebufferEXTProc)(GLenum, GLsizei, const GLenum *);
typedef void (*GLTexStorage2DProc)(GLenum, GLsizei, GLenum, GLsizei, GLsizei);
typedef void (*GLBindSamplerProc)(GLuint, GLuint);
static GLDrawElementsInstancedProc gl_draw_elements_instanced_real;
static GLDrawArraysInstancedProc gl_draw_arrays_instanced_real;
static GLClearBufferfvProc gl_clear_buffer_fv_real;
static GLClearBufferivProc gl_clear_buffer_iv_real;
static GLClearBufferuivProc gl_clear_buffer_uiv_real;
static GLClearBufferfiProc gl_clear_buffer_fi_real;
static GLDiscardFramebufferEXTProc gl_discard_framebuffer_real;
static GLTexStorage2DProc gl_tex_storage_2d_real;
static GLBindSamplerProc gl_bind_sampler_real;

static void glBlitFramebuffer_diag(GLint src_x0, GLint src_y0, GLint src_x1,
                                   GLint src_y1, GLint dst_x0, GLint dst_y0,
                                   GLint dst_x1, GLint dst_y1,
                                   GLbitfield mask, GLenum filter) {
#ifdef DEBUG_LOG
  __atomic_fetch_add(&gl_diag_blits, 1, __ATOMIC_RELAXED);
#endif
  gl_blit_framebuffer_real(src_x0, src_y0, src_x1, src_y1, dst_x0, dst_y0,
                           dst_x1, dst_y1, mask, filter);
}

static void glDrawElementsInstanced_diag(GLenum mode, GLsizei count,
                                         GLenum type, const void *indices,
                                         GLsizei instances) {
#ifdef DEBUG_LOG
  stadium_diag_draw("elements-instanced", count);
  const uint64_t total =
      count > 0 && instances > 0 ? (uint64_t)count * instances : 0;
  __atomic_fetch_add(&gl_diag_draw_elements, 1, __ATOMIC_RELAXED);
  __atomic_fetch_add(&gl_diag_indices, total, __ATOMIC_RELAXED);
  const int slot = mc_current_slot();
  const int offscreen = slot >= 0 && g_mc[slot].framebuffer != 0;
  __atomic_fetch_add(offscreen ? &gl_diag_draw_offscreen
                               : &gl_diag_draw_default,
                     1, __ATOMIC_RELAXED);
  __atomic_fetch_add(offscreen ? &gl_diag_indices_offscreen
                               : &gl_diag_indices_default,
                     total, __ATOMIC_RELAXED);
  gl_diag_trace_default_draw("elements-instanced", count, instances);
#endif
  const GLComposeExperiment experiment =
      gl_diag_prepare_compose_experiment(count);
#ifdef DEBUG_LOG
  gl_diag_dump_compose_vertex_state(&experiment, mode, 0, count, type,
                                    indices);
#endif
#ifdef PERF_TRACE
  const uint64_t draw_begin = perf_trace_now_ns();
#endif
#ifdef NEAR_CAMERA_TRACE
  nx_gpu_draw_begin();
#endif
  NX_NEAR_BEGIN();
  gl_draw_elements_instanced_real(mode, count, type, indices, instances);
  NX_NEAR_DRAW(count > 0 && instances > 0 ? (uint64_t)count * instances : 0);
#ifdef PERF_TRACE
  perf_match_draw(count > 0 && instances > 0 ? (uint64_t)count * instances : 0,
                  perf_trace_now_ns() - draw_begin);
#endif
  gl_diag_finish_compose_experiment(&experiment);
}

static void glDrawArraysInstanced_diag(GLenum mode, GLint first, GLsizei count,
                                       GLsizei instances) {
#ifdef DEBUG_LOG
  stadium_diag_draw("arrays-instanced", count);
  const uint64_t total =
      count > 0 && instances > 0 ? (uint64_t)count * instances : 0;
  __atomic_fetch_add(&gl_diag_draw_arrays, 1, __ATOMIC_RELAXED);
  __atomic_fetch_add(&gl_diag_vertices, total, __ATOMIC_RELAXED);
  const int slot = mc_current_slot();
  const int offscreen = slot >= 0 && g_mc[slot].framebuffer != 0;
  __atomic_fetch_add(offscreen ? &gl_diag_draw_offscreen
                               : &gl_diag_draw_default,
                     1, __ATOMIC_RELAXED);
  gl_diag_trace_default_draw("arrays-instanced", count, instances);
#endif
  const GLComposeExperiment experiment =
      gl_diag_prepare_compose_experiment(count);
#ifdef DEBUG_LOG
  gl_diag_dump_compose_vertex_state(&experiment, mode, first, count, 0, NULL);
#endif
#ifdef PERF_TRACE
  const uint64_t draw_begin = perf_trace_now_ns();
#endif
#ifdef NEAR_CAMERA_TRACE
  nx_gpu_draw_begin();
#endif
  NX_NEAR_BEGIN();
  gl_draw_arrays_instanced_real(mode, first, count, instances);
  NX_NEAR_DRAW(count > 0 && instances > 0 ? (uint64_t)count * instances : 0);
#ifdef PERF_TRACE
  perf_match_draw(count > 0 && instances > 0 ? (uint64_t)count * instances : 0,
                  perf_trace_now_ns() - draw_begin);
#endif
  gl_diag_finish_compose_experiment(&experiment);
}

static void gl_diag_dynamic_clear(void) {
#ifdef DEBUG_LOG
  const int slot = mc_current_slot();
  const int offscreen = slot >= 0 && g_mc[slot].framebuffer != 0;
  __atomic_fetch_add(offscreen ? &gl_diag_clear_offscreen
                               : &gl_diag_clear_default,
                     1, __ATOMIC_RELAXED);
#endif
}

static void glClearBufferfv_diag(GLenum buffer, GLint drawbuffer,
                                 const GLfloat *value) {
  gl_diag_dynamic_clear();
  gl_clear_buffer_fv_real(buffer, drawbuffer, value);
}

static void glClearBufferiv_diag(GLenum buffer, GLint drawbuffer,
                                 const GLint *value) {
  gl_diag_dynamic_clear();
  gl_clear_buffer_iv_real(buffer, drawbuffer, value);
}

static void glClearBufferuiv_diag(GLenum buffer, GLint drawbuffer,
                                  const GLuint *value) {
  gl_diag_dynamic_clear();
  gl_clear_buffer_uiv_real(buffer, drawbuffer, value);
}

static void glClearBufferfi_diag(GLenum buffer, GLint drawbuffer, GLfloat depth,
                                 GLint stencil) {
  gl_diag_dynamic_clear();
  gl_clear_buffer_fi_real(buffer, drawbuffer, depth, stencil);
}

static void glDiscardFramebufferEXT_diag(GLenum target, GLsizei count,
                                         const GLenum *attachments) {
#ifdef DEBUG_LOG
  static volatile uint32_t discard_count;
  const uint32_t discard =
      __atomic_add_fetch(&discard_count, 1, __ATOMIC_RELAXED);
  if (discard <= 12 || (discard % 120) == 0) {
    const int slot = mc_current_slot();
    const GLuint framebuffer = slot >= 0 ? g_mc[slot].framebuffer : 0;
    const GLenum a0 = count > 0 && attachments ? attachments[0] : 0;
    const GLenum a1 = count > 1 && attachments ? attachments[1] : 0;
    const GLenum a2 = count > 2 && attachments ? attachments[2] : 0;
    const GLenum a3 = count > 3 && attachments ? attachments[3] : 0;
    debugPrintf("GL discard=%u fbo=%u target=0x%x count=%d "
                "attachments=0x%x,0x%x,0x%x,0x%x\n",
                discard, framebuffer, target, count, a0, a1, a2, a3);
  }
#endif
  gl_discard_framebuffer_real(target, count, attachments);
}

static void glTexStorage2D_compat(GLenum target, GLsizei levels,
                                  GLenum internal_format, GLsizei width,
                                  GLsizei height) {
  GLenum actual_format = internal_format;
  // nouveau/Tegra Mesa 20.1 GLES can render to RGBA16F (EXT_color_buffer_half_
  // float) but cannot LINEAR-sample it (no OES_texture_half_float_linear), so
  // UE4's mobile tonemap pass that samples the scene-color HDR target returns
  // black. Downgrade 4-channel float color targets to RGBA8: still renderable,
  // and filterable, so the resolve produces a visible image. HDR highlights
  // clip, which is an acceptable trade to get the 3D scene on screen.
  if (internal_format == 0x881A ||   // GL_RGBA16F
      internal_format == 0x8814) {   // GL_RGBA32F
    actual_format = 0x8058;          // GL_RGBA8
#ifdef DEBUG_LOG
    static volatile uint32_t conversion_count;
    const uint32_t conversion =
        __atomic_add_fetch(&conversion_count, 1, __ATOMIC_RELAXED);
    if (conversion <= 64) {
      GLint texture = 0;
      if (target == GL_TEXTURE_2D)
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &texture);
      debugPrintf("GL TexStorage2D RGBA16F[%u] tex=%d target=0x%x "
                  "levels=%d size=%dx%d format=0x%x->0x%x\n",
                  conversion, texture, target, levels, width, height,
                  internal_format, actual_format);
    }
#endif
  }
  debugPrintf("graphics-diag: TexStorage begin target=%x levels=%d format=%x actual=%x size=%dx%d\n",
              target, levels, internal_format, actual_format, width, height);
  gl_tex_storage_2d_real(target, levels, actual_format, width, height);
  debugPrintf("graphics-diag: TexStorage end\n");
}

static void glBindSampler_diag(GLuint unit, GLuint sampler) {
  const int slot = mc_current_slot();
  if (slot >= 0 && unit < 8)
    g_mc[slot].sampler[unit] = sampler;
  gl_bind_sampler_real(unit, sampler);
}

static void glSamplerParameteri_diag(GLuint sampler, GLenum pname, GLint param) {
#ifdef DEBUG_LOG
  static volatile uint32_t parameter_count;
  const uint32_t setting =
      __atomic_add_fetch(&parameter_count, 1, __ATOMIC_RELAXED);
  if (setting <= 80)
    debugPrintf("GL sampler parameter[%u] sampler=%u pname=0x%x value=0x%x\n",
                setting, sampler, pname, param);
#endif
  gl_sampler_parameteri_real(sampler, pname, param);
}

static void glShaderSource_pitch(GLuint shader, GLsizei count,
                                  const GLchar *const *strings,
                                  const GLint *lengths) {
  // Audited Day roof/grain and Night lighting rewrites; unknown materials
  // remain scoped; Night pitch weather returns its accepted colour in Fine.
  char *patched = NULL;
  if (count == 1 && strings && strings[0]) {
    const size_t n = lengths && lengths[0] >= 0 ? (size_t)lengths[0] : strlen(strings[0]);
    if (n && n < 2u*1024u*1024u) {
      char *copy = (char *)malloc(n+1);
      if (copy) {
        memcpy(copy, strings[0], n); copy[n] = 0;
        if (strlen(copy) == n) {
          const int atmosphere=stadium_atmosphere_scope(copy);
          patched = stadium_lighting_source(copy);
          if (!patched) patched = night_lighting_source(copy);
          if (!patched) patched = stadium_shell_review_source(copy);
          char *air=stadium_atmosphere_source(patched ? patched : copy,atmosphere);
          if(air){free(patched);patched=air;}
        }
        free(copy);
      }
    }
  }
  if (patched) {
    const GLchar *source = patched;
    glShaderSource(shader, 1, &source, NULL);
    debugPrintf("stadium-lite-v5: scoped lighting shader=%u installed\n", shader);
    free(patched);
  } else glShaderSource(shader, count, strings, lengths);
}

static void glLinkProgram_diag(GLuint program);
static void glCompileShader_diag(GLuint shader);
static __eglMustCastToProperFunctionPointerType gl_cached_state_proc(const char *name) {
  // UE materials and the Fox character renderer can obtain core entry points
  // by different routes. Bypassing one setter leaves the redundant-state
  // cache stale: a later restore may then be suppressed (including kit draws).
  // Scene draws and target/viewport tracking also share this route so replay
  // post-processing can use the same compositor as the ordinary match camera.
  if (!name) return NULL;
#define CACHED_GL(api, wrapper) if (!strcmp(name, #api)) \
    return (__eglMustCastToProperFunctionPointerType)&wrapper
  CACHED_GL(glEnable, glEnable_c);
  CACHED_GL(glDisable, glDisable_c);
  CACHED_GL(glBlendFunc, glBlendFunc_c);
  CACHED_GL(glBlendFuncSeparate, glBlendFuncSeparate_c);
  CACHED_GL(glDepthFunc, glDepthFunc_c);
  CACHED_GL(glDepthMask, glDepthMask_c);
  CACHED_GL(glCullFace, glCullFace_c);
  CACHED_GL(glFrontFace, glFrontFace_c);
  CACHED_GL(glColorMask, glColorMask_c);
  CACHED_GL(glActiveTexture, glActiveTexture_c);
  CACHED_GL(glBindTexture, glBindTexture_c);
  CACHED_GL(glDeleteTextures, glDeleteTextures_c);
  CACHED_GL(glBindFramebuffer, glBindFramebuffer_diag);
  CACHED_GL(glViewport, glViewport_diag);
  CACHED_GL(glDrawArrays, glDrawArrays_diag);
  CACHED_GL(glDrawElements, glDrawElements_diag);
#undef CACHED_GL
  return NULL;
}
static __eglMustCastToProperFunctionPointerType
eglGetProcAddress_diag(const char *name) {
  __eglMustCastToProperFunctionPointerType proc = eglGetProcAddress(name);
  const __eglMustCastToProperFunctionPointerType binary = gl_program_binary_proc(name, proc);
  if (binary) return binary;
#ifdef STARTUP_RENDER_AUDIT
  const __eglMustCastToProperFunctionPointerType startup=nx_start_proc(name,proc);
  if (startup) return startup;
#endif
  const __eglMustCastToProperFunctionPointerType cached = gl_cached_state_proc(name);
  if (proc && cached) return cached;
#ifdef DEBUG_LOG
  static volatile uint32_t getproc_count;
  const uint32_t request =
      __atomic_add_fetch(&getproc_count, 1, __ATOMIC_RELAXED);
  if (request <= 160)
    debugPrintf("eglGetProcAddress[%u](%s) -> %p\n", request,
                name ? name : "(null)", (void *)proc);
#endif
#ifdef NEAR_CAMERA_TRACE
  if (name && proc) {
    if (!strcmp(name,"glBufferData")) return (__eglMustCastToProperFunctionPointerType)&glBufferData_near;
    if (!strcmp(name,"glBufferSubData")) return (__eglMustCastToProperFunctionPointerType)&glBufferSubData_near;
    if (!strcmp(name,"glMapBufferRange")) {
      near_map_buffer_range_real=(GLMapBufferRangeProc)proc;
      return (__eglMustCastToProperFunctionPointerType)&glMapBufferRange_near;
    }
    if (!strcmp(name,"glMapBufferRangeEXT")) {
      near_map_buffer_range_ext_real=(GLMapBufferRangeProc)proc;
      return (__eglMustCastToProperFunctionPointerType)&glMapBufferRangeEXT_near;
    }
    if (!strcmp(name,"glMapBufferOES")) {
      near_map_buffer_oes_real=(GLMapBufferProc)proc;
      return (__eglMustCastToProperFunctionPointerType)&glMapBufferOES_near;
    }
    if (!strcmp(name,"glUnmapBuffer")) {
      near_unmap_buffer_real=(GLUnmapBufferProc)proc;
      return (__eglMustCastToProperFunctionPointerType)&glUnmapBuffer_near;
    }
    if (!strcmp(name,"glUnmapBufferOES")) {
      near_unmap_buffer_oes_real=(GLUnmapBufferProc)proc;
      return (__eglMustCastToProperFunctionPointerType)&glUnmapBufferOES_near;
    }
    if (!strcmp(name,"glGetError")) return (__eglMustCastToProperFunctionPointerType)&glGetError_near;
  }
#endif
  if (name && !strcmp(name, "glShaderSource") && proc)
    return (__eglMustCastToProperFunctionPointerType)&glShaderSource_pitch;
  if (name && !strcmp(name, "glCompileShader") && proc)
    return (__eglMustCastToProperFunctionPointerType)&glCompileShader_diag;
  if (name && !strcmp(name, "glUseProgram") && proc)
    return (__eglMustCastToProperFunctionPointerType)&glUseProgram_c;
  if (name && !strcmp(name, "glLinkProgram") && proc)
    return (__eglMustCastToProperFunctionPointerType)&glLinkProgram_diag;
  if (name && !strcmp(name, "glDeleteProgram") && proc)
    return (__eglMustCastToProperFunctionPointerType)&glDeleteProgram_c;
  if (name && !strcmp(name, "glBlitFramebuffer") && proc) {
    gl_blit_framebuffer_real = (GLBlitFramebufferProc)proc;
    return (__eglMustCastToProperFunctionPointerType)&glBlitFramebuffer_diag;
  }
  if (name && !strcmp(name, "glDrawElementsInstanced") && proc) {
    gl_draw_elements_instanced_real = (GLDrawElementsInstancedProc)proc;
    return (__eglMustCastToProperFunctionPointerType)
        &glDrawElementsInstanced_diag;
  }
  if (name && !strcmp(name, "glDrawArraysInstanced") && proc) {
    gl_draw_arrays_instanced_real = (GLDrawArraysInstancedProc)proc;
    return (__eglMustCastToProperFunctionPointerType)&glDrawArraysInstanced_diag;
  }
  if (name && !strcmp(name, "glClearBufferfv") && proc) {
    gl_clear_buffer_fv_real = (GLClearBufferfvProc)proc;
    return (__eglMustCastToProperFunctionPointerType)&glClearBufferfv_diag;
  }
  if (name && !strcmp(name, "glClearBufferiv") && proc) {
    gl_clear_buffer_iv_real = (GLClearBufferivProc)proc;
    return (__eglMustCastToProperFunctionPointerType)&glClearBufferiv_diag;
  }
  if (name && !strcmp(name, "glClearBufferuiv") && proc) {
    gl_clear_buffer_uiv_real = (GLClearBufferuivProc)proc;
    return (__eglMustCastToProperFunctionPointerType)&glClearBufferuiv_diag;
  }
  if (name && !strcmp(name, "glClearBufferfi") && proc) {
    gl_clear_buffer_fi_real = (GLClearBufferfiProc)proc;
    return (__eglMustCastToProperFunctionPointerType)&glClearBufferfi_diag;
  }
  if (name && !strcmp(name, "glDiscardFramebufferEXT") && proc) {
    gl_discard_framebuffer_real = (GLDiscardFramebufferEXTProc)proc;
    return (__eglMustCastToProperFunctionPointerType)
        &glDiscardFramebufferEXT_diag;
  }
  if (name && !strcmp(name, "glTexStorage2D") && proc) {
    gl_tex_storage_2d_real = (GLTexStorage2DProc)proc;
    return (__eglMustCastToProperFunctionPointerType)&glTexStorage2D_compat;
  }
  if (name && !strcmp(name, "glBindSampler") && proc) {
    gl_bind_sampler_real = (GLBindSamplerProc)proc;
    return (__eglMustCastToProperFunctionPointerType)&glBindSampler_diag;
  }
  if (name && !strcmp(name, "glSamplerParameteri") && proc) {
    gl_sampler_parameteri_real = (GLSamplerParameteriProc)proc;
    return (__eglMustCastToProperFunctionPointerType)&glSamplerParameteri_diag;
  }
  return proc;
}

static void glCompileShader_diag(GLuint shader) {
  glCompileShader(shader);
  GLint status = GL_FALSE;
  glGetShaderiv(shader, GL_COMPILE_STATUS, &status);
#ifdef STARTUP_RENDER_AUDIT
  nx_start_count(status==GL_TRUE?NX_START_COMPILE_OK:NX_START_COMPILE_FAIL);
#endif
  if (status == GL_TRUE) {
#ifdef DEBUG_LOG
    __atomic_fetch_add(&gl_diag_compile_ok, 1, __ATOMIC_RELAXED);
#endif
    return;
  }
  char reason[1024] = {0};
  glGetShaderInfoLog(shader, sizeof(reason), NULL, reason);
  scene_runtime_note("GL compile failed",reason);
#ifdef DEBUG_LOG
  __atomic_fetch_add(&gl_diag_compile_fail, 1, __ATOMIC_RELAXED);
  GLint type = 0;
  GLsizei length = 0;
  char log[8192] = {0};
  glGetShaderiv(shader, GL_SHADER_TYPE, &type);
  glGetShaderInfoLog(shader, sizeof(log) - 1, &length, log);
  debugPrintf("GL shader compile FAILED id=%u type=0x%x len=%d: %s\n",
              shader, type, length, log[0] ? log : "(empty log)");
#endif
}

// GLES requires a fragment stage even for a depth-only program. Retry only
// the driver's explicit missing-fragment failure with one compiled vertex
// stage; never replace an existing (possibly alpha-tested) fragment shader.
static int gl_complete_vertex_only_program(GLuint program, const char *log) {
  if (!strstr(log, "lacks a fragment shader")) return 0;
  GLint count = 0;
  glGetProgramiv(program, GL_ATTACHED_SHADERS, &count);
  if (count != 1) return 0;
  GLuint vertex = 0;
  GLsizei fetched = 0;
  glGetAttachedShaders(program, 1, &fetched, &vertex);
  GLint type = 0, compiled = 0;
  glGetShaderiv(vertex, GL_SHADER_TYPE, &type);
  glGetShaderiv(vertex, GL_COMPILE_STATUS, &compiled);
  if (fetched != 1 || type != GL_VERTEX_SHADER || compiled != GL_TRUE)
    return 0;
  char prefix[512] = {0};
  glGetShaderSource(vertex, sizeof(prefix), NULL, prefix);
  const char *source = "#version 100\nprecision mediump float;\nvoid main() {}\n";
  if (strstr(prefix, "#version 320 es"))
    source = "#version 320 es\nprecision mediump float;\nvoid main() {}\n";
  else if (strstr(prefix, "#version 310 es"))
    source = "#version 310 es\nprecision mediump float;\nvoid main() {}\n";
  else if (strstr(prefix, "#version 300 es"))
    source = "#version 300 es\nprecision mediump float;\nvoid main() {}\n";
  else if (!strstr(prefix, "#version 100"))
    return 0; // Unknown language/version: preserve the original failure.
  GLuint fragment = glCreateShader(GL_FRAGMENT_SHADER);
  if (!fragment) return 0;
  glShaderSource(fragment, 1, &source, NULL);
  glCompileShader(fragment);
  glGetShaderiv(fragment, GL_COMPILE_STATUS, &compiled);
  if (compiled != GL_TRUE) {
    glDeleteShader(fragment);
    return 0;
  }
  glAttachShader(program, fragment);
  glLinkProgram(program);
  GLint linked = GL_FALSE;
  glGetProgramiv(program, GL_LINK_STATUS, &linked);
  glDetachShader(program, fragment);
  glDeleteShader(fragment);
  debugPrintf("graphics-diag: vertex-only completion program=%u vertex=%u linked=%d\n",
              program, vertex, linked);
  if (linked != GL_TRUE) glLinkProgram(program); // restore native failure
  return linked == GL_TRUE;
}

static void glLinkProgram_diag(GLuint program) {
#ifdef DEBUG_LOG
  stadium_diag_forget(program);
#endif
  roof_uniforms[program % 128u].valid = 0;
  glLinkProgram(program);
  GLint status = GL_FALSE;
  glGetProgramiv(program, GL_LINK_STATUS, &status);
  if (status != GL_TRUE) {
    char reason[1024] = {0};
    glGetProgramInfoLog(program, sizeof(reason), NULL, reason);
    if (gl_complete_vertex_only_program(program, reason)) status = GL_TRUE;
    else scene_runtime_note("GL link failed",reason);
  }
  // The upload context can relink a name already cached by the draw thread.
#ifdef STARTUP_RENDER_AUDIT
  nx_start_count(status==GL_TRUE?NX_START_LINK_OK:NX_START_LINK_FAIL);
#endif
  __atomic_add_fetch(&gl_program_generation,1,__ATOMIC_RELEASE);
#ifdef DEBUG_LOG
  if (status == GL_TRUE) {
    __atomic_fetch_add(&gl_diag_link_ok, 1, __ATOMIC_RELAXED);
    // Capture while shaders are still attached. The engine may detach them
    // before the first draw; keep the classification for that linked program.
    const int slot = mc_current_slot();
    const unsigned features = stadium_diag_program(program);
    if (slot >= 0) {
      StadiumProgramProbe *probe = &stadium_program_probes[program % 128u];
      probe->program = program;
      probe->context = g_mc[slot].ctx;
      probe->features = features;
      probe->seen = 1;
    }
    return;
  }

  __atomic_fetch_add(&gl_diag_link_fail, 1, __ATOMIC_RELAXED);
  GLsizei length = 0;
  char log[8192] = {0};
  glGetProgramInfoLog(program, sizeof(log) - 1, &length, log);
  debugPrintf("GL program link FAILED id=%u len=%d: %s\n", program, length,
              log[0] ? log : "(empty log)");
#endif
}

static EGLSurface main_window_surface = EGL_NO_SURFACE;
static NWindow *main_present_window;

// Frame boundary: invalidate the state cache once per frame, then run the real
// swap hook. The wrapper's own direct GL there (movie player / FPS overlay) goes
// around the cache, so this keeps the game's next frame from trusting a stale
// entry.
static unsigned int eglSwapBuffers_cache(void *display, void *surface) {
#ifdef STARTUP_RENDER_AUDIT
  nx_start_present(pes_controller_match_hud_inplay(),pes_controller_match_hud_session());
#endif
  const int completed_slot = mc_current_slot();
  if (completed_slot >= 0) {
    g_mc[completed_slot].scene_compose_pending = 0;
    memset(g_mc[completed_slot].completed_scene, 0,
           sizeof(g_mc[completed_slot].completed_scene));
    g_mc[completed_slot].completed_scene_next = 0;
  }
#ifdef PERF_TRACE
  static volatile uint64_t previous_swap_ns;
  const uint64_t swap_begin_ns = perf_trace_now_ns();
  const uint64_t match_perf_key = pes_controller_stadium_perf_key();
  const uint64_t previous =
      __atomic_exchange_n(&previous_swap_ns, swap_begin_ns, __ATOMIC_RELAXED);
  void *const caller = __builtin_return_address(0);
  if (previous)
    perf_trace_record(PERF_TRACE_FRAME, caller, 0,
                      swap_begin_ns - previous, 0);
#endif
#ifdef DEBUG_LOG
  static volatile unsigned int swap_count;
  const unsigned int frame = __sync_add_and_fetch(&swap_count, 1);
  const uint64_t arrays =
      __atomic_exchange_n(&gl_diag_draw_arrays, 0, __ATOMIC_RELAXED);
  const uint64_t elements =
      __atomic_exchange_n(&gl_diag_draw_elements, 0, __ATOMIC_RELAXED);
  const uint64_t vertices =
      __atomic_exchange_n(&gl_diag_vertices, 0, __ATOMIC_RELAXED);
  const uint64_t indices =
      __atomic_exchange_n(&gl_diag_indices, 0, __ATOMIC_RELAXED);
  const uint64_t draw_default =
      __atomic_exchange_n(&gl_diag_draw_default, 0, __ATOMIC_RELAXED);
  const uint64_t draw_offscreen =
      __atomic_exchange_n(&gl_diag_draw_offscreen, 0, __ATOMIC_RELAXED);
  const uint64_t indices_default =
      __atomic_exchange_n(&gl_diag_indices_default, 0, __ATOMIC_RELAXED);
  const uint64_t indices_offscreen =
      __atomic_exchange_n(&gl_diag_indices_offscreen, 0, __ATOMIC_RELAXED);
  const uint64_t bind_default =
      __atomic_exchange_n(&gl_diag_bind_default, 0, __ATOMIC_RELAXED);
  const uint64_t bind_offscreen =
      __atomic_exchange_n(&gl_diag_bind_offscreen, 0, __ATOMIC_RELAXED);
  const uint64_t clear_default =
      __atomic_exchange_n(&gl_diag_clear_default, 0, __ATOMIC_RELAXED);
  const uint64_t clear_offscreen =
      __atomic_exchange_n(&gl_diag_clear_offscreen, 0, __ATOMIC_RELAXED);
  const uint64_t blits =
      __atomic_exchange_n(&gl_diag_blits, 0, __ATOMIC_RELAXED);
  if (frame <= 10 || (frame % 120) == 0) {
    GLint framebuffer = 0;
    GLint viewport[4] = {0};
    GLint program = 0;
    GLboolean color_mask[4] = {0};
    GLboolean depth_mask = GL_FALSE;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &framebuffer);
    glGetIntegerv(GL_VIEWPORT, viewport);
    glGetIntegerv(GL_CURRENT_PROGRAM, &program);
    glGetBooleanv(GL_COLOR_WRITEMASK, color_mask);
    glGetBooleanv(GL_DEPTH_WRITEMASK, &depth_mask);
    const GLenum framebuffer_status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    GLint read_format = 0;
    GLint read_type = 0;
    unsigned int back_nonzero = 0;
    unsigned int back_max = 0;
    unsigned long long back_sum = 0;
    unsigned int back_alpha_nonzero = 0;
    unsigned int back_alpha_max = 0;
    unsigned long long back_alpha_sum = 0;
    glGetIntegerv(GL_IMPLEMENTATION_COLOR_READ_FORMAT, &read_format);
    glGetIntegerv(GL_IMPLEMENTATION_COLOR_READ_TYPE, &read_type);
    gl_diag_sample_rgb(viewport, read_format, read_type, &back_nonzero,
                       &back_max, &back_sum, &back_alpha_nonzero,
                       &back_alpha_max, &back_alpha_sum);
    debugPrintf("GL frame=%u draw_arrays=%llu/%llu draw_elements=%llu/%llu "
                "target=%llu/%llu idx=%llu/%llu bind=%llu/%llu "
                "clear=%llu/%llu blit=%llu fbo=%d/0x%x vp=%d,%d,%d,%d "
                "program=%d mask=%d%d%d%d depth=%d back=0x%x/0x%x/%u/%u/%llu "
                "alpha=%u/%u/%llu "
                "shader=%u/%u link=%u/%u tls=%p surface=%p\n",
                frame, (unsigned long long)arrays,
                (unsigned long long)vertices, (unsigned long long)elements,
                (unsigned long long)indices, (unsigned long long)draw_default,
                (unsigned long long)draw_offscreen,
                (unsigned long long)indices_default,
                (unsigned long long)indices_offscreen,
                (unsigned long long)bind_default,
                (unsigned long long)bind_offscreen,
                (unsigned long long)clear_default,
                (unsigned long long)clear_offscreen,
                (unsigned long long)blits, framebuffer, framebuffer_status,
                viewport[0], viewport[1], viewport[2], viewport[3], program,
                color_mask[0], color_mask[1], color_mask[2], color_mask[3],
                depth_mask, read_format, read_type, back_nonzero, back_max,
                back_sum, back_alpha_nonzero, back_alpha_max, back_alpha_sum,
                __atomic_load_n(&gl_diag_compile_ok, __ATOMIC_RELAXED),
                __atomic_load_n(&gl_diag_compile_fail, __ATOMIC_RELAXED),
                __atomic_load_n(&gl_diag_link_ok, __ATOMIC_RELAXED),
                __atomic_load_n(&gl_diag_link_fail, __ATOMIC_RELAXED),
                mc_thread_key(), surface);
  }
#endif
#ifdef NEAR_CAMERA_TRACE
  const uint64_t near_swap_begin=nx_near_now();
  nx_gpu_before_swap(completed_slot);
  const uint64_t near_view_sample=nx_near_view_sample();
  NxNearContext near_context={0};
  pes_controller_near_context(&near_context);
  if (!near_context.live) pes_controller_face_probe_report();
  const unsigned near_width=completed_slot>=0?g_mc[completed_slot].viewport[2]:0;
  const unsigned near_height=completed_slot>=0?g_mc[completed_slot].viewport[3]:0;
#endif
  const uintptr_t submitted_context=completed_slot>=0?(uintptr_t)g_mc[completed_slot].ctx:0;
  const int presented_current=completed_slot>=0 &&
      g_mc[completed_slot].dpy==(EGLDisplay)display &&
      g_mc[completed_slot].draw==(EGLSurface)surface && submitted_context!=0;
  gl_state_cache_reset();
  NWindow *window = surface == main_window_surface ? main_present_window : NULL;
  const unsigned int result = eglSwapBuffersHook(display, surface, window);
  gl_state_cache_reset(); // Direct overlay calls/callbacks cannot seed next-frame state.
  nx_upload_presented(&gl_upload_budget,submitted_context,result && presented_current);
#ifdef NEAR_CAMERA_TRACE
  nx_near_swap(near_swap_begin,nx_near_now(),near_width,near_height,
              result && presented_current,near_view_sample,&near_context);
  if (result && presented_current) nx_gpu_after_swap(completed_slot,&near_context);
#endif
#ifdef PERF_TRACE
  const uint64_t swap_end_ns = perf_trace_now_ns();
  perf_match_frame(swap_begin_ns, swap_end_ns, match_perf_key);
  perf_trace_record(PERF_TRACE_SWAP, caller, 0,
                    swap_end_ns - swap_begin_ns, result ? 0 : 1);
  perf_trace_report();
#endif
  return result;
}

#ifdef PERF_TRACE
static uint64_t perf_timespec_ns(const struct timespec *request) {
  if (!request || request->tv_sec < 0 || request->tv_nsec < 0)
    return 0;
  return (uint64_t)request->tv_sec * 1000000000ULL +
         (uint64_t)request->tv_nsec;
}

static int nanosleep_perf(const struct timespec *request,
                          struct timespec *remain) {
  const uint64_t begin = perf_trace_now_ns();
  const int result = nanosleep(request, remain);
  perf_trace_record(PERF_TRACE_NANOSLEEP, __builtin_return_address(0),
                    perf_timespec_ns(request), perf_trace_now_ns() - begin,
                    result ? errno : 0);
  return result;
}

static int usleep_perf(useconds_t usec) {
  const uint64_t begin = perf_trace_now_ns();
  const int result = usleep(usec);
  perf_trace_record(PERF_TRACE_USLEEP, __builtin_return_address(0),
                    (uint64_t)usec * 1000ULL,
                    perf_trace_now_ns() - begin, result ? errno : 0);
  return result;
}

static unsigned int sleep_perf(unsigned int seconds) {
  const uint64_t begin = perf_trace_now_ns();
  const unsigned int result = sleep(seconds);
  perf_trace_record(PERF_TRACE_SLEEP, __builtin_return_address(0),
                    (uint64_t)seconds * 1000000000ULL,
                    perf_trace_now_ns() - begin, result ? EINTR : 0);
  return result;
}
#endif

#ifndef EGL_OPENGL_ES3_BIT
#define EGL_OPENGL_ES3_BIT 0x00000040
#endif

#define FAKE_PBUFFER_MAGIC 0x50425546u

typedef struct {
  uint32_t magic;
  EGLint width;
  EGLint height;
} FakePbuffer;

#define GL_DIAG_CONTEXTS 16
static EGLContext gl_diag_contexts[GL_DIAG_CONTEXTS];

static void gl_log_context_once(EGLContext context) {
  for (int i = 0; i < GL_DIAG_CONTEXTS; i++) {
    if (gl_diag_contexts[i] == context)
      return;
    if (gl_diag_contexts[i] == EGL_NO_CONTEXT) {
      gl_diag_contexts[i] = context;
      debugPrintf("GL context=%p version=%s glsl=%s vendor=%s renderer=%s\n",
                  context, glGetString(GL_VERSION),
                  glGetString(GL_SHADING_LANGUAGE_VERSION),
                  glGetString(GL_VENDOR), glGetString(GL_RENDERER));
      return;
    }
  }
}

static EGLint egl_attrib_value(const EGLint *attribs, EGLint key,
                               EGLint fallback) {
  if (!attribs)
    return fallback;
  for (int i = 0; i < 62 && attribs[i] != EGL_NONE; i += 2)
    if (attribs[i] == key)
      return attribs[i + 1];
  return fallback;
}

static FakePbuffer *fake_pbuffer(EGLSurface surface) {
  if (surface == EGL_NO_SURFACE)
    return NULL;
  FakePbuffer *pbuffer = (FakePbuffer *)surface;
  return pbuffer->magic == FAKE_PBUFFER_MAGIC ? pbuffer : NULL;
}

static EGLBoolean eglChooseConfig_compat(EGLDisplay dpy,
                                         const EGLint *attrib_list,
                                         EGLConfig *configs,
                                         EGLint config_size,
                                         EGLint *num_config) {
  EGLint attribs[64];
  int n = 0;
  int saw_renderable = 0;
  if (attrib_list) {
    while (n < 60 && attrib_list[n] != EGL_NONE) {
      attribs[n] = attrib_list[n];
      attribs[n + 1] = attrib_list[n + 1];
      if (attribs[n] == EGL_SURFACE_TYPE)
        attribs[n + 1] &= ~EGL_PBUFFER_BIT;
      if (attribs[n] == EGL_RENDERABLE_TYPE) {
        attribs[n + 1] |= EGL_OPENGL_ES3_BIT;
        saw_renderable = 1;
      }
      n += 2;
    }
  }
  if (!saw_renderable && n < 60) {
    attribs[n++] = EGL_RENDERABLE_TYPE;
    attribs[n++] = EGL_OPENGL_ES3_BIT;
  }
  attribs[n] = EGL_NONE;

  EGLBoolean result =
      eglChooseConfig(dpy, attribs, configs, config_size, num_config);
  if (result == EGL_TRUE && num_config && *num_config > 0) {
    debugPrintf("eglChooseConfig compat -> %d configs\n", *num_config);
    return result;
  }

  static const EGLint relaxed[] = {
      EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8,
      EGL_ALPHA_SIZE, 8, EGL_DEPTH_SIZE, 24, EGL_STENCIL_SIZE, 8,
      EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
      EGL_SURFACE_TYPE, EGL_WINDOW_BIT, EGL_NONE};
  static const EGLint minimal[] = {
      EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_NONE};
  const EGLint *fallbacks[] = {relaxed, minimal};
  for (unsigned int i = 0; i < 2; i++) {
    result = eglChooseConfig(dpy, fallbacks[i], configs, config_size,
                             num_config);
    if (result == EGL_TRUE && num_config && *num_config > 0) {
      debugPrintf("eglChooseConfig fallback[%u] -> %d configs\n", i,
                  *num_config);
      return result;
    }
  }
  debugPrintf("eglChooseConfig failed err=%x\n", eglGetError());
  return result;
}

static void gl_forget_context(EGLContext ctx);

static EGLContext eglCreateContext_compat(EGLDisplay dpy, EGLConfig config,
                                          EGLContext share,
                                          const EGLint *attribs) {
  EGLContext context = eglCreateContext(dpy, config, share, attribs);
  /* Creation proves this is a new object even if EGL recycled its handle.
   * Also cover a retired context that was outside the bounded thread table. */
  if (context != EGL_NO_CONTEXT) gl_forget_context(context);
  debugPrintf("eglCreateContext(dpy=%p config=%p share=%p version=%d) -> %p "
              "err=%x\n",
              dpy, config, share,
              egl_attrib_value(attribs, EGL_CONTEXT_CLIENT_VERSION, 0), context,
              context != EGL_NO_CONTEXT ? EGL_SUCCESS : eglGetError());
  return context;
}

static EGLSurface eglCreateWindowSurface_cache(EGLDisplay dpy,
                                                EGLConfig config,
                                                EGLNativeWindowType window,
                                                const EGLint *attribs) {
  NWindow *native_window = (NWindow *)window;
  const int is_default_window = native_window == nwindowGetDefault();
  if (is_default_window)
    nwindowSetDimensions(native_window, screen_width, screen_height);
  EGLSurface surface = eglCreateWindowSurface(dpy, config, window, attribs);
  if (surface != EGL_NO_SURFACE) {
    main_window_surface = surface;
    main_present_window = is_default_window ? native_window : NULL;
  }
  debugPrintf("eglCreateWindowSurface(dpy=%p config=%p window=%p) -> %p "
              "err=%x\n",
              dpy, config, window, surface,
              surface != EGL_NO_SURFACE ? EGL_SUCCESS : eglGetError());
  return surface;
}

static EGLSurface eglCreatePbufferSurface_compat(EGLDisplay dpy,
                                                 EGLConfig config,
                                                 const EGLint *attribs) {
  EGLSurface surface = eglCreatePbufferSurface(dpy, config, attribs);
  if (surface != EGL_NO_SURFACE)
    return surface;
  (void)eglGetError();

  FakePbuffer *pbuffer = calloc(1, sizeof(*pbuffer));
  if (!pbuffer)
    return EGL_NO_SURFACE;
  pbuffer->magic = FAKE_PBUFFER_MAGIC;
  pbuffer->width = egl_attrib_value(attribs, EGL_WIDTH, 1);
  pbuffer->height = egl_attrib_value(attribs, EGL_HEIGHT, 1);
  if (pbuffer->width <= 0)
    pbuffer->width = 1;
  if (pbuffer->height <= 0)
    pbuffer->height = 1;
  debugPrintf("eglCreatePbufferSurface -> fake %p (%dx%d)\n", pbuffer,
              pbuffer->width, pbuffer->height);
  return (EGLSurface)pbuffer;
}

static void gl_forget_context(EGLContext ctx) {
  if (ctx == EGL_NO_CONTEXT) return;
  /* No registered owner is current here. EGL, not this wrapper, destroys
   * objects; dropping keys also allows a recycled handle to compile anew. */
  pthread_mutex_lock(&gl_fallback_registry_mutex);
  for (unsigned i = 0; i < GL_FALLBACK_PROGRAM_SLOTS; ++i) {
    GLFallbackProgram *entry = &gl_fallback_programs[i];
    if (entry->context != ctx) continue;
    __atomic_store_n(&entry->context, EGL_NO_CONTEXT, __ATOMIC_RELEASE);
    memset((unsigned char *)entry + sizeof(entry->context), 0,
           sizeof(*entry) - sizeof(entry->context));
  }
  pthread_mutex_unlock(&gl_fallback_registry_mutex);
  nx_upload_forget(&gl_upload_budget,(uintptr_t)ctx);
  overlay_context_destroyed(ctx);
}

static EGLBoolean eglMakeCurrent_dedup(EGLDisplay dpy, EGLSurface draw,
                                       EGLSurface read, EGLContext ctx) {
  EGLSurface real_draw = draw;
  EGLSurface real_read = read;
  const int mapped_pbuffer = fake_pbuffer(draw) || fake_pbuffer(read);
  if (mapped_pbuffer)
    real_draw = real_read = EGL_NO_SURFACE;
  void *key = mc_thread_key();
  int slot = -1;
  for (int i = 0; i < MC_SLOTS; i++) {
    if (__atomic_load_n(&g_mc[i].key, __ATOMIC_ACQUIRE) == key) { slot = i; break; }
  }
  if (slot >= 0 && g_mc[slot].dpy == dpy && g_mc[slot].draw == real_draw &&
      g_mc[slot].read == real_read && g_mc[slot].ctx == ctx &&
      !__atomic_load_n(&g_mc[slot].context_retired, __ATOMIC_ACQUIRE) &&
      !__atomic_load_n(&g_mc[slot].draw_retired, __ATOMIC_ACQUIRE) &&
      !__atomic_load_n(&g_mc[slot].read_retired, __ATOMIC_ACQUIRE) &&
      eglGetCurrentContext() == ctx)
    return EGL_TRUE;

  EGLBoolean r = eglMakeCurrent(dpy, real_draw, real_read, ctx);
  EGLint error = r ? EGL_SUCCESS : eglGetError();
  // Mesa normally supports surfaceless contexts. Keep the window fallback for
  // hardware/driver combinations that reject EGL_NO_SURFACE.
  if (!r && mapped_pbuffer && main_window_surface != EGL_NO_SURFACE) {
    real_draw = real_read = main_window_surface;
    r = eglMakeCurrent(dpy, real_draw, real_read, ctx);
    error = r ? EGL_SUCCESS : eglGetError();
  }
  debugPrintf("eglMakeCurrent(dpy=%p draw=%p read=%p ctx=%p%s) -> %d err=%x\n",
              dpy, real_draw, real_read, ctx,
              mapped_pbuffer ? " fake-pbuffer" : "", r, error);
#ifdef STARTUP_RENDER_AUDIT
  nx_start_count(r?NX_START_MAKE_OK:NX_START_MAKE_FAIL);
  if (!r) nx_start_failure(NX_START_MAKE_FAIL,error,0);
#endif
  if (r) {
    if (ctx != EGL_NO_CONTEXT)
      gl_log_context_once(ctx);
    gl_state_cache_reset(); // context/surface changed -> GL state cache is stale
    memset(roof_uniforms, 0, sizeof(roof_uniforms));
    /* Another first-bind thread can finish the driver call in parallel.
     * Re-scan and claim while locked, rather than both publishing the same
     * formerly free slot. A full table loses tracking, never another owner. */
    pthread_mutex_lock(&g_mc_registry_mutex);
    EGLContext retired = EGL_NO_CONTEXT;
    slot = -1;
    int empty = -1;
    for (int i = 0; i < MC_SLOTS; i++) {
      const void *owner = __atomic_load_n(&g_mc[i].key, __ATOMIC_ACQUIRE);
      if (owner == key) { slot = i; break; }
      if (!owner && empty < 0) empty = i;
    }
    if (slot < 0 && ctx != EGL_NO_CONTEXT) slot = empty;
    if (slot >= 0) {
      if (g_mc[slot].context_retired && g_mc[slot].ctx != ctx)
        retired = g_mc[slot].ctx;
      if (g_mc[slot].ctx != ctx || !g_mc[slot].key || ctx == EGL_NO_CONTEXT) {
        __atomic_store_n(&g_mc[slot].key, NULL, __ATOMIC_RELEASE);
        memset((unsigned char *)&g_mc[slot] + sizeof(g_mc[slot].key), 0,
               sizeof(g_mc[slot]) - sizeof(g_mc[slot].key));
      }
      if (ctx != EGL_NO_CONTEXT) {
        if (g_mc[slot].draw != real_draw) g_mc[slot].draw_retired = 0;
        if (g_mc[slot].read != real_read) g_mc[slot].read_retired = 0;
        g_mc[slot].dpy = dpy;
        g_mc[slot].draw = real_draw; g_mc[slot].read = real_read;
        g_mc[slot].ctx = ctx;
        __atomic_store_n(&g_mc[slot].key, key, __ATOMIC_RELEASE);
      } else slot = -1;
    }
    if (retired != EGL_NO_CONTEXT) {
      for (int i = 0; i < MC_SLOTS; i++)
        if (g_mc[i].key && g_mc[i].ctx == retired) { retired = EGL_NO_CONTEXT; break; }
    }
    pthread_mutex_unlock(&g_mc_registry_mutex);
    g_mc_tls_key = key;
    g_mc_tls_slot = slot;
    if (retired != EGL_NO_CONTEXT) gl_forget_context(retired);
  }
  return r;
}

static EGLBoolean eglDestroyContext_cache(EGLDisplay dpy, EGLContext ctx) {
  const EGLBoolean result = eglDestroyContext(dpy, ctx);
  if (result) {
    memset(roof_uniforms, 0, sizeof(roof_uniforms));
    /* Successful destruction is deferred by EGL while a context is current.
     * Keep its compositor metadata/resources usable until its owner releases
     * it; also stop suppressing subsequent driver calls on retired handles. */
    int current = eglGetCurrentContext() == ctx;
    pthread_mutex_lock(&g_mc_registry_mutex);
    for (int i = 0; i < MC_SLOTS; i++) {
      if (!g_mc[i].key || g_mc[i].ctx != ctx) continue;
      current = 1;
      __atomic_store_n(&g_mc[i].context_retired, 1u, __ATOMIC_RELEASE);
    }
    pthread_mutex_unlock(&g_mc_registry_mutex);
    if (!current) gl_forget_context(ctx);
  }
  debugPrintf("eglDestroyContext(dpy=%p ctx=%p) -> %d\n", dpy, ctx, result);
  return result;
}

static EGLBoolean eglDestroySurface_cache(EGLDisplay dpy, EGLSurface surface) {
  FakePbuffer *pbuffer = fake_pbuffer(surface);
  if (pbuffer) {
    free(pbuffer);
    return EGL_TRUE;
  }
  const EGLBoolean result = eglDestroySurface(dpy, surface);
  if (result) {
    pthread_mutex_lock(&g_mc_registry_mutex);
    for (int i = 0; i < MC_SLOTS; i++) {
      if (!g_mc[i].key) continue;
      if (g_mc[i].draw == surface)
        __atomic_store_n(&g_mc[i].draw_retired, 1u, __ATOMIC_RELEASE);
      if (g_mc[i].read == surface)
        __atomic_store_n(&g_mc[i].read_retired, 1u, __ATOMIC_RELEASE);
    }
    pthread_mutex_unlock(&g_mc_registry_mutex);
    if (surface == main_window_surface) {
      main_window_surface = EGL_NO_SURFACE;
      main_present_window = NULL;
    }
  }
  debugPrintf("eglDestroySurface(dpy=%p surface=%p) -> %d\n",
              dpy, surface, result);
  return result;
}

static EGLBoolean eglQuerySurface_compat(EGLDisplay dpy, EGLSurface surface,
                                         EGLint attribute, EGLint *value) {
  FakePbuffer *pbuffer = fake_pbuffer(surface);
  if (pbuffer) {
    if (value) {
      if (attribute == EGL_WIDTH)
        *value = pbuffer->width;
      else if (attribute == EGL_HEIGHT)
        *value = pbuffer->height;
      else
        *value = 0;
    }
    return EGL_TRUE;
  }
  EGLBoolean result = eglQuerySurface(dpy, surface, attribute, value);
  // Android continues to render at its configured size. The overlay uses the
  // physical surface size through the unwrapped EGL API.
  if (result == EGL_TRUE && value &&
      ((surface == main_window_surface && main_present_window) || *value == 0)) {
    if (attribute == EGL_WIDTH)
      *value = screen_width;
    else if (attribute == EGL_HEIGHT)
      *value = screen_height;
  }
  return result;
}

// mesa nouveau_mm slab-allocator replacement (-Wl,--wrap): mesa's small-buffer
// sub-allocator corrupts its slab pool under the world load, so replace it with
// a pool of large BOs sub-allocated into reusable ranges.  A bump-only pool
// leaks every transient buffer after free and can exhaust GPU memory in a
// long match on hardware.
// nouveau_mman layout { dev@0; bucket[15]; uint32_t domain@848; config@852 };
// handle is malloc(24) { next@0; priv@8; uint32_t offset@16 }.
extern int nouveau_bo_new(void *dev, uint32_t flags, uint32_t align,
                          uint64_t size, const void *config, void **bo);
extern int nouveau_bo_ref(void *bo, void **pref);

#define NMM_DEV(c)    (*(void **)((char *)(c) + 0))
#define NMM_DOMAIN(c) (*(uint32_t *)((char *)(c) + 848))
#define NMM_CONFIG(c) ((const void *)((char *)(c) + 852))

#define NMM_ALIGN      256u
#define NMM_SLAB_BYTES (2u * 1024 * 1024)   // 2 MB per slab
#define NMM_BIG_THRESH (512u * 1024)        // > this -> its own dedicated bo
#define NMM_MAX_SLABS  1024

struct nmm_alloc;
struct nmm_slab {
  void *cache;
  void *bo;
  uint64_t size;
  uint64_t cur;
  uint32_t live;
  struct nmm_alloc *free_list;
};

// Keep the first 24 bytes identical to nouveau_mm_allocation:
// next@0, priv@8, offset@16.  The final uint32 stores the range capacity so a
// freed handle can be returned to the slab and reused without side metadata.
struct nmm_alloc {
  struct nmm_alloc *next;
  struct nmm_slab *slab;
  uint32_t offset;
  uint32_t size;
};
_Static_assert(sizeof(struct nmm_alloc) == 24,
               "nouveau allocation handle layout must remain 24 bytes");

static struct nmm_slab g_nmm_slabs[NMM_MAX_SLABS];
static int g_nmm_nslabs = 0;
static pthread_mutex_t g_nmm_mtx = PTHREAD_MUTEX_INITIALIZER;

static void nmm_free_insert_locked(struct nmm_slab *slab,
                                   struct nmm_alloc *allocation) {
  struct nmm_alloc **link = &slab->free_list;
  struct nmm_alloc *previous = NULL;
  while (*link && (*link)->offset < allocation->offset) {
    previous = *link;
    link = &previous->next;
  }
  allocation->next = *link;
  *link = allocation;

  // Coalesce adjacent ranges to avoid fragmentation under varying buffer sizes.
  struct nmm_alloc *current = allocation;
  if (previous) {
    if ((uint64_t)previous->offset + previous->size == current->offset) {
      previous->size += current->size;
      previous->next = current->next;
      free(current);
      current = previous;
    }
  }
  struct nmm_alloc *next = current->next;
  if (next && (uint64_t)current->offset + current->size == next->offset) {
    current->size += next->size;
    current->next = next->next;
    free(next);
  }
}

// dedicated, right-sized bo (mirrors mesa's >2MB path: NULL handle, *bo set)
static void *nmm_dedicated(void *cache, uint32_t sz, void **bo, uint32_t *offset) {
  void *nb = NULL;
  if (nouveau_bo_new(NMM_DEV(cache), NMM_DOMAIN(cache), 0, sz, NMM_CONFIG(cache), &nb) || !nb)
    nb = NULL;
  if (bo) *bo = nb;
  if (offset) *offset = 0;
  return NULL;
}

void *__wrap_nouveau_mm_allocate(void *cache, uint32_t size, void **bo, uint32_t *offset) {
  if (bo) *bo = NULL;
  if (offset) *offset = 0;
  /* Do not wrap a very large request into a tiny, writable GPU range. */
  if (size > UINT32_MAX - (NMM_ALIGN - 1u)) return NULL;
  uint32_t asz = (size + (NMM_ALIGN - 1)) & ~(NMM_ALIGN - 1);
  if (asz == 0) asz = NMM_ALIGN;
  if (asz > NMM_BIG_THRESH)
    return nmm_dedicated(cache, asz, bo, offset);

  // Do not advance allocator state until a handle is available.  Returning
  // NULL is safer than leaking a range when CPU-side allocation fails.
  struct nmm_alloc *allocation = malloc(sizeof(*allocation));
  if (!allocation)
    return NULL;

  pthread_mutex_lock(&g_nmm_mtx);
  struct nmm_slab *s = NULL;
  struct nmm_alloc **reusable = NULL;
  // Search reusable ranges across every slab first.  Looking only at the
  // newest slab would leave freed ranges in older slabs stranded forever.
  for (int i = g_nmm_nslabs - 1; i >= 0 && !s; i--) {
    if (!g_nmm_slabs[i].bo || g_nmm_slabs[i].cache != cache)
      continue;
    for (struct nmm_alloc **link = &g_nmm_slabs[i].free_list;
         *link; link = &(*link)->next) {
      if ((*link)->size >= asz) {
        s = &g_nmm_slabs[i];
        reusable = link; // The mutex keeps this exact first-fit link stable.
        break;
      }
    }
  }
  // No reusable range: retain newest-first bump locality for a fresh range.
  for (int i = g_nmm_nslabs - 1; i >= 0 && !s; i--) {
    if (g_nmm_slabs[i].bo && g_nmm_slabs[i].cache == cache &&
        (g_nmm_slabs[i].size - g_nmm_slabs[i].cur) >= asz)
      s = &g_nmm_slabs[i];
  }

  // Reuse a released range before extending the slab high-water mark.
  if (reusable) {
    struct nmm_alloc *reused = *reusable;
    if (reused->size == asz) {
      *reusable = reused->next;
      free(allocation);
      allocation = reused;
    } else {
      /* A coalesced 2 MiB hole must not become a 2 MiB allocation for
       * a 256-byte menu buffer. Keep the remainder available in place. */
      allocation->offset = reused->offset;
      allocation->size = asz;
      reused->offset += asz;
      reused->size -= asz;
    }
    allocation->next = NULL;
    allocation->slab = s;
    ++s->live;
    if (offset)
      *offset = allocation->offset;
    if (bo)
      nouveau_bo_ref(s->bo, bo);
    pthread_mutex_unlock(&g_nmm_mtx);
    return allocation;
  }
  if (!s) {
    /* Empty slabs can be retired. Reuse their descriptor without moving
     * any live slab: outstanding allocation handles point into this array. */
    int vacant = -1;
    for (int i = 0; i < g_nmm_nslabs; ++i)
      if (!g_nmm_slabs[i].bo) { vacant = i; break; }
    if (vacant < 0 && g_nmm_nslabs >= NMM_MAX_SLABS) {
      pthread_mutex_unlock(&g_nmm_mtx);
      free(allocation);
      return nmm_dedicated(cache, asz, bo, offset);
    }
    void *nb = NULL;
    if (nouveau_bo_new(NMM_DEV(cache), NMM_DOMAIN(cache), 0, NMM_SLAB_BYTES,
                       NMM_CONFIG(cache), &nb) || !nb) {
      pthread_mutex_unlock(&g_nmm_mtx);
      free(allocation);
      return nmm_dedicated(cache, asz, bo, offset);  // slab alloc failed -> dedicated
    }
    s = &g_nmm_slabs[vacant >= 0 ? vacant : g_nmm_nslabs++];
    s->cache = cache;
    s->bo = nb;
    s->size = NMM_SLAB_BYTES;
    s->cur = 0;
    s->live = 0;
    s->free_list = NULL;
  }
  uint64_t off = s->cur;
  s->cur += asz;
  ++s->live;
  if (bo) nouveau_bo_ref(s->bo, bo);     // caller holds its own BO reference
  if (offset) *offset = (uint32_t)off;

  allocation->next = NULL;
  allocation->slab = s;
  allocation->offset = (uint32_t)off;
  allocation->size = asz;
  pthread_mutex_unlock(&g_nmm_mtx);
  return allocation;
}

void __wrap_nouveau_mm_free(void *handle) {
  if (!handle)
    return;
  struct nmm_alloc *allocation = handle;
  struct nmm_slab *slab = allocation->slab;
  if (!slab) {
    free(allocation);
    return;
  }
  pthread_mutex_lock(&g_nmm_mtx);
  nmm_free_insert_locked(slab, allocation);
  --slab->live;
  void *retired_bo = NULL;
  if (!slab->live) {
    /* Keep one warm empty slab per native cache, not the entire match's
     * high-water mark. Native free_work is already fence-deferred; only our
     * pool reference is dropped, so other BO references stay valid. */
    int have_warm = 0;
    for (int i = 0; i < g_nmm_nslabs; ++i) {
      const struct nmm_slab *other = &g_nmm_slabs[i];
      if (other != slab && other->bo && other->cache == slab->cache && !other->live) {
        have_warm = 1;
        break;
      }
    }
    if (have_warm) {
      while (slab->free_list) {
        struct nmm_alloc *next = slab->free_list->next;
        free(slab->free_list);
        slab->free_list = next;
      }
      retired_bo = slab->bo;
      memset(slab, 0, sizeof(*slab));
    }
  }
  pthread_mutex_unlock(&g_nmm_mtx);
  if (retired_bo) nouveau_bo_ref(NULL, &retired_bo);
}

// nouveau_mm_free_work is an intra-object alias that bypasses --wrap, so wrap it
// too to keep deferred frees of our handles away from mesa's stock free.
void __wrap_nouveau_mm_free_work(void *handle) {
  __wrap_nouveau_mm_free(handle);
}

// The world load creates thousands of buffers/textures without presenting, so
// mesa never flushes; force a periodic submit to bound the nouveau bo-list.
static void gl_load_drain(void) {
  const int slot=mc_current_slot();
  const uintptr_t context=slot>=0?(uintptr_t)g_mc[slot].ctx:0;
  if (nx_upload_due(&gl_upload_budget,context)) {
    glFlush();
#ifdef STARTUP_RENDER_AUDIT
    nx_start_count(NX_START_FLUSH);
#endif
#ifdef NEAR_CAMERA_TRACE
    nx_near_flush();
#endif
  }
}

static void glTexImage2D_w(GLenum t, GLint l, GLint i, GLsizei w, GLsizei h,
                           GLint b, GLenum f, GLenum y, const void *p) {
  gl_load_drain();
  if (!p)
    debugPrintf("graphics-diag: TexImage allocation begin target=%x level=%d format=%x type=%x size=%dx%d\n",
                t, l, i, y, w, h);
  // Same half-float-linear limitation as glTexStorage2D_compat: an RGBA
  // color render target allocated as half-float can't be LINEAR-sampled, so
  // the mobile tonemap resolves to black. Downgrade to 8-bit unorm, but ONLY
  // for storage allocations (p == NULL) so real half-float pixel uploads are
  // never reinterpreted. RGB path handled too since UE4 may omit alpha.
  if (p == NULL && (y == 0x140B || y == 0x8D61)) { // GL_HALF_FLOAT / _OES
    if (i == 0x881A || i == 0x8814 || i == (GLint)0x1908) { // RGBA16F/32F/RGBA
      i = 0x8058;       // GL_RGBA8
      f = 0x1908;       // GL_RGBA
      y = 0x1401;       // GL_UNSIGNED_BYTE
    } else if (i == 0x881B || i == 0x8815 || i == (GLint)0x1907) { // RGB16F/32F/RGB
      i = 0x8051;       // GL_RGB8
      f = 0x1907;       // GL_RGB
      y = 0x1401;       // GL_UNSIGNED_BYTE
    }
  }
  glTexImage2D(t, l, i, w, h, b, f, y, p);
#ifdef STARTUP_RENDER_AUDIT
  nx_start_count(NX_START_TEXTURE);
#endif
  if (!p) debugPrintf("graphics-diag: TexImage allocation end\n");
}
static void glRenderbufferStorage_diag(GLenum target, GLenum format,
                                       GLsizei width, GLsizei height) {
  debugPrintf("graphics-diag: Renderbuffer begin target=%x format=%x size=%dx%d\n",
              target, format, width, height);
  glRenderbufferStorage(target, format, width, height);
  debugPrintf("graphics-diag: Renderbuffer end\n");
}
static void glCompressedTexImage2D_w(GLenum t, GLint l, GLenum i, GLsizei w,
                                     GLsizei h, GLint b, GLsizei s, const void *d) {
  gl_load_drain();
  glCompressedTexImage2D(t, l, i, w, h, b, s, d);
#ifdef STARTUP_RENDER_AUDIT
  nx_start_count(NX_START_TEXTURE);
#endif
}
static void glBufferData_w(GLenum target, GLsizeiptr size, const void *data,
                           GLenum usage) {
  NX_NEAR_BEGIN();
  gl_load_drain();
  glBufferData(target, size, data, usage);
#ifdef STARTUP_RENDER_AUDIT
  nx_start_count(NX_START_BUFFER);
#endif
  NX_NEAR_UPLOAD(size>0?(uint64_t)size:0,0);
}
#ifdef NEAR_CAMERA_TRACE
static void glBufferData_near(GLenum target,GLsizeiptr size,const void *data,GLenum usage) {
  NX_NEAR_BEGIN();
  glBufferData(target,size,data,usage);
  NX_NEAR_UPLOAD(size>0?(uint64_t)size:0,0);
}
static void glBufferSubData_near(GLenum target,GLintptr offset,GLsizeiptr size,const void *data) {
  NX_NEAR_BEGIN();
  glBufferSubData(target,offset,size,data);
  NX_NEAR_UPLOAD(size>0?(uint64_t)size:0,0);
}
static void *glMapBufferRange_near(GLenum target,GLintptr offset,GLsizeiptr size,GLbitfield access) {
  NX_NEAR_BEGIN();
  void *result=near_map_buffer_range_real(target,offset,size,access);
  NX_NEAR_UPLOAD(result && size>0?(uint64_t)size:0,1);
  nx_near_map_result(result!=NULL);
  return result;
}
static void *glMapBufferRangeEXT_near(GLenum target,GLintptr offset,GLsizeiptr size,GLbitfield access) {
  NX_NEAR_BEGIN();
  void *result=near_map_buffer_range_ext_real(target,offset,size,access);
  NX_NEAR_UPLOAD(result && size>0?(uint64_t)size:0,1);
  nx_near_map_result(result!=NULL);
  return result;
}
static void *glMapBufferOES_near(GLenum target,GLenum access) {
  NX_NEAR_BEGIN();
  void *result=near_map_buffer_oes_real(target,access);
  NX_NEAR_UPLOAD(0,1); /* Whole-buffer size is unknown; do not query/stall. */
  nx_near_map_result(result!=NULL);
  return result;
}
static GLboolean glUnmapBuffer_near(GLenum target) {
  NX_NEAR_BEGIN();
  const GLboolean result=near_unmap_buffer_real(target);
  NX_NEAR_UPLOAD(0,1);
  nx_near_unmap_result(result!=0);
  return result;
}
static GLboolean glUnmapBufferOES_near(GLenum target) {
  NX_NEAR_BEGIN();
  const GLboolean result=near_unmap_buffer_oes_real(target);
  NX_NEAR_UPLOAD(0,1);
  nx_near_unmap_result(result!=0);
  return result;
}
static GLenum glGetError_near(void) {
  const GLenum result=glGetError(); /* Observe only queries the engine makes. */
  nx_near_error_result(result);
  return result;
}
#endif

FILE *stderr_fake = (FILE *)&fake_sF[2];

// OpenAL hooks living in hooks/openal.c (frequency override + device capture)
extern ALCcontext *alcCreateContextHook(ALCdevice *dev, const ALCint *unused);
extern ALCdevice *alcOpenDeviceHook(const char *name);

static void native_error_note(int priority,const char *tag,const char *message) {
  if (priority<6) return; // Android ERROR/FATAL only; no per-frame info logging.
  static uint32_t counts[2];
  const unsigned fatal=priority>=7;
  if (__atomic_fetch_add(&counts[fatal],1,__ATOMIC_RELAXED)>=8) return;
  char note[1152];
  snprintf(note,sizeof(note),"%.64s: %.1024s",tag?tag:"",message?message:"");
  scene_runtime_note(fatal?"native fatal":"native error",note);
}

void __assert2(const char *file, int line, const char *func, const char *expr) {
  char note[1024];
  snprintf(note,sizeof(note),"%s:%d (%s): %s",file,line,func,expr);
  native_error_note(7,"assert",note);
  debugPrintf("assertion failed:\n%s:%d (%s): %s\n", file, line, func, expr);
  assert(0);
}

// bionic's fatal logger: __android_log_assert(cond, tag, fmt, ...) -> log+abort
void __android_log_assert(const char *cond, const char *tag, const char *fmt, ...) {
  char string[0x400];
  if (fmt) {
    va_list va;
    va_start(va, fmt);
    vsnprintf(string, sizeof(string), fmt, va);
    va_end(va);
  } else {
    snprintf(string, sizeof(string), "assertion \"%s\" failed", cond ? cond : "");
  }
  native_error_note(7,tag,string);
  debugPrintf("FATAL %s: %s\n", tag ? tag : "", string);
  abort();
}

static void android_log_message(int prio,const char *tag,const char *fmt,va_list list) {
#ifndef DEBUG_LOG
  if (prio<6) return;
#endif
  char string[0x400]; // Per-call storage: UE loading and render threads both log.
  vsnprintf(string,sizeof(string),fmt?fmt:"",list);
  native_error_note(prio,tag,string);
  debugPrintf("%s: %s\n",tag?tag:"",string);
}

int __android_log_print(int prio, const char *tag, const char *fmt, ...) {
  va_list list;
  va_start(list, fmt);
  android_log_message(prio,tag,fmt,list);
  va_end(list);
  return 0;
}

int __android_log_write(int prio, const char *tag, const char *text) {
  native_error_note(prio,tag,text);
  debugPrintf("%s: %s\n", tag, text);
  return 0;
}

int __android_log_vprint(int prio, const char *tag, const char *fmt, va_list va) {
  android_log_message(prio,tag,fmt,va);
  return 0;
}

// pthread stuff
// have to wrap it since struct sizes are different

int pthread_mutex_init_fake(pthread_mutex_t **uid, const int *mutexattr) {
  pthread_mutex_t *m = calloc(1, sizeof(pthread_mutex_t));
  if (!m) return -1;

  // Force RECURSIVE on every engine mutex: mutexattr_settype is stubbed out, and
  // the engine relies on recursive re-locking (else the world load self-deadlocks).
  (void)mutexattr;
  *m = PTHREAD_RECURSIVE_MUTEX_INITIALIZER;
  *uid = m;
  return 0;
}

int pthread_mutex_destroy_fake(pthread_mutex_t **uid) {
  if (uid && *uid && (uintptr_t)*uid > 0x8000) {
    pthread_mutex_destroy(*uid);
    free(*uid);
    *uid = NULL;
  }
  return 0;
}

int pthread_mutex_lock_fake(pthread_mutex_t **uid) {
  static SyncTraceEntry traces[SYNC_TRACE_SLOTS];
  int ret = 0;
  if (!*uid) {
    ret = pthread_mutex_init_fake(uid, NULL);
  } else if ((uintptr_t)*uid == 0x4000) {
    int attr = 1; // recursive
    ret = pthread_mutex_init_fake(uid, &attr);
  }
  if (ret < 0) return ret;
  if (!late_sync_trace)
    return pthread_mutex_lock(*uid);

  ret = pthread_mutex_trylock(*uid);
  if (ret == 0)
    return 0;
  void *caller = __builtin_return_address(0);
  const int trace = sync_trace_once(traces, uid, caller);
  if (trace)
    debugPrintf("late mutex WAIT tls=%p uid=%p native=%p ra=%p try=%d\n",
                mc_thread_key(), uid, *uid, caller, ret);
  ret = pthread_mutex_lock(*uid);
  if (trace)
    debugPrintf("late mutex ACQUIRED tls=%p uid=%p ra=%p -> %d\n",
                mc_thread_key(), uid, caller, ret);
  return ret;
}

int pthread_mutex_trylock_fake(pthread_mutex_t **uid) {
  int ret = 0;
  if (!*uid) {
    ret = pthread_mutex_init_fake(uid, NULL);
  } else if ((uintptr_t)*uid == 0x4000) {
    int attr = 1; // recursive
    ret = pthread_mutex_init_fake(uid, &attr);
  }
  if (ret < 0) return ret;
  return pthread_mutex_trylock(*uid);
}

int pthread_mutex_unlock_fake(pthread_mutex_t **uid) {
  int ret = 0;
  if (!*uid) {
    ret = pthread_mutex_init_fake(uid, NULL);
  } else if ((uintptr_t)*uid == 0x4000) {
    int attr = 1; // recursive
    ret = pthread_mutex_init_fake(uid, &attr);
  }
  if (ret < 0) return ret;
  return pthread_mutex_unlock(*uid);
}

int pthread_cond_init_fake(pthread_cond_t **cnd, const int *condattr) {
  pthread_cond_t *c = calloc(1, sizeof(pthread_cond_t));
  if (!c) return -1;

  *c = PTHREAD_COND_INITIALIZER;

  int ret = pthread_cond_init(c, NULL);
  if (ret < 0) {
    free(c);
    return -1;
  }

  *cnd = c;

  return 0;
}

int pthread_cond_broadcast_fake(pthread_cond_t **cnd) {
  if (!*cnd) {
    if (pthread_cond_init_fake(cnd, NULL) < 0)
      return -1;
  }
  return pthread_cond_broadcast(*cnd);
}

int pthread_cond_signal_fake(pthread_cond_t **cnd) {
  if (!*cnd) {
    if (pthread_cond_init_fake(cnd, NULL) < 0)
      return -1;
  };
  return pthread_cond_signal(*cnd);
}

int pthread_cond_destroy_fake(pthread_cond_t **cnd) {
  if (cnd && *cnd) {
    pthread_cond_destroy(*cnd);
    free(*cnd);
    *cnd = NULL;
  }
  return 0;
}

int pthread_cond_wait_fake(pthread_cond_t **cnd, pthread_mutex_t **mtx) {
  static SyncTraceEntry traces[SYNC_TRACE_SLOTS];
  if (!*cnd) {
    if (pthread_cond_init_fake(cnd, NULL) < 0)
      return -1;
  }
  void *caller = __builtin_return_address(0);
  const int trace = late_sync_trace && sync_trace_once(traces, cnd, caller);
  if (trace)
    debugPrintf("late cond WAIT tls=%p cnd=%p/%p mtx=%p/%p ra=%p\n",
                mc_thread_key(), cnd, *cnd, mtx, *mtx, caller);
  const uint64_t perf_begin = perf_trace_now_ns();
  const int result = pthread_cond_wait(*cnd, *mtx);
  perf_trace_record(PERF_TRACE_COND_WAIT, caller, 0,
                    perf_trace_now_ns() - perf_begin, result);
  if (trace)
    debugPrintf("late cond WAKE tls=%p cnd=%p ra=%p -> %d\n",
                mc_thread_key(), cnd, caller, result);
  return result;
}

int pthread_cond_timedwait_fake(pthread_cond_t **cnd, pthread_mutex_t **mtx, const struct timespec *t) {
  static SyncTraceEntry traces[SYNC_TRACE_SLOTS];
  if (!*cnd) {
    if (pthread_cond_init_fake(cnd, NULL) < 0)
      return -1;
  }
  void *caller = __builtin_return_address(0);
  const int trace = late_sync_trace && sync_trace_once(traces, cnd, caller);
  if (trace)
    debugPrintf("late timedcond WAIT tls=%p cnd=%p/%p mtx=%p/%p ra=%p\n",
                mc_thread_key(), cnd, *cnd, mtx, *mtx, caller);
  uint64_t requested_ns = 0;
#ifdef PERF_TRACE
  struct timeval perf_now;
  if (t && gettimeofday(&perf_now, NULL) == 0) {
    const int64_t deadline_ns = (int64_t)t->tv_sec * 1000000000LL + t->tv_nsec;
    const int64_t now_ns = (int64_t)perf_now.tv_sec * 1000000000LL +
                           (int64_t)perf_now.tv_usec * 1000LL;
    if (deadline_ns > now_ns)
      requested_ns = (uint64_t)(deadline_ns - now_ns);
  }
#endif
  const uint64_t perf_begin = perf_trace_now_ns();
  const int result = pthread_cond_timedwait(*cnd, *mtx, t);
  perf_trace_record(PERF_TRACE_COND_TIMEDWAIT, caller, requested_ns,
                    perf_trace_now_ns() - perf_begin, result);
  if (trace)
    debugPrintf("late timedcond WAKE tls=%p cnd=%p ra=%p -> %d\n",
                mc_thread_key(), cnd, caller, result);
  return result;
}

int pthread_once_fake(volatile int *once_control, void (*init_routine) (void)) {
  if (!once_control || !init_routine)
    return EINVAL;

  // Bionic uses 0/1/2 for uninitialized/running/complete. A competing thread
  // must wait for the initializer instead of observing partially-built state.
  int state = __atomic_load_n(once_control, __ATOMIC_ACQUIRE);
  if (state == 2)
    return 0;
  if (state == 0 && __sync_bool_compare_and_swap(once_control, 0, 1)) {
    (*init_routine)();
    __atomic_store_n(once_control, 2, __ATOMIC_RELEASE);
    return 0;
  }

  while (__atomic_load_n(once_control, __ATOMIC_ACQUIRE) != 2)
    svcSleepThread(100000);
  return 0;
}

// newlib only exposes a very small pthread-key pool on Horizon (11 usable keys
// in practice), while UE4 creates hundreds of FThreadSingleton keys. Keep the
// Android-side keys and per-thread values separate from newlib's TSD storage.
#define FAKE_TLS_MAX_KEYS 4096
#define FAKE_TLS_MAX_THREADS 64
_Static_assert((FAKE_TLS_MAX_THREADS & (FAKE_TLS_MAX_THREADS - 1)) == 0,
               "fake TLS thread table must be a power of two");

static volatile unsigned int fake_tls_next_key = 1;
#ifdef DEBUG_LOG
static volatile unsigned int pthread_tls_get_trace_count;
static volatile unsigned int pthread_tls_set_trace_count;
#endif
static unsigned char fake_tls_key_active[FAKE_TLS_MAX_KEYS];
static void (*fake_tls_destructors[FAKE_TLS_MAX_KEYS])(void *);
static void *fake_tls_thread_ids[FAKE_TLS_MAX_THREADS];
static void *fake_tls_values[FAKE_TLS_MAX_THREADS][FAKE_TLS_MAX_KEYS];

static int fake_tls_thread_slot(int create) {
  void *thread_id = mc_thread_key();
  if (!thread_id)
    thread_id = (void *)(uintptr_t)pthread_self();

  // UE4 calls pthread_getspecific heavily from its render/task threads. Start
  // probing from a pointer hash instead of scanning the table from slot zero on
  // every lookup; the table is power-of-two sized and remains lock-free.
  const uintptr_t identity = (uintptr_t)thread_id;
  const unsigned int start =
      (unsigned int)((identity >> 4) ^ (identity >> 12) ^ (identity >> 20)) &
      (FAKE_TLS_MAX_THREADS - 1);
  for (unsigned int probe = 0; probe < FAKE_TLS_MAX_THREADS; probe++) {
    const unsigned int i =
        (start + probe) & (FAKE_TLS_MAX_THREADS - 1);
    void *current = __atomic_load_n(&fake_tls_thread_ids[i], __ATOMIC_ACQUIRE);
    if (current == thread_id)
      return (int)i;
  }
  if (!create)
    return -1;

  for (unsigned int probe = 0; probe < FAKE_TLS_MAX_THREADS; probe++) {
    const unsigned int i =
        (start + probe) & (FAKE_TLS_MAX_THREADS - 1);
    void *expected = NULL;
    if (__atomic_compare_exchange_n(&fake_tls_thread_ids[i], &expected,
                                    thread_id, 0, __ATOMIC_ACQ_REL,
                                    __ATOMIC_ACQUIRE))
      return (int)i;
    if (expected == thread_id)
      return (int)i;
  }
  return -1;
}

static int pthread_key_create_fake(pthread_key_t *key,
                                   void (*destructor)(void *)) {
  if (!key)
    return EINVAL;

  const unsigned int new_key = __sync_fetch_and_add(&fake_tls_next_key, 1);
  if (new_key >= FAKE_TLS_MAX_KEYS) {
    debugPrintf("pthread_key_create_fake: exhausted at %u keys\n", new_key);
    return EAGAIN;
  }

  fake_tls_destructors[new_key] = destructor;
  __atomic_store_n(&fake_tls_key_active[new_key], 1, __ATOMIC_RELEASE);
  *key = (pthread_key_t)new_key;
  if (new_key <= 32 || (new_key % 128) == 0)
    debugPrintf("pthread_key_create_fake(storage=%p) -> key=%u\n", key,
                new_key);
  return 0;
}

static int pthread_key_delete_fake(pthread_key_t key) {
  const unsigned int key_index = (unsigned int)key;
  if (key_index == 0 || key_index >= FAKE_TLS_MAX_KEYS ||
      !__atomic_load_n(&fake_tls_key_active[key_index], __ATOMIC_ACQUIRE))
    return EINVAL;

  __atomic_store_n(&fake_tls_key_active[key_index], 0, __ATOMIC_RELEASE);
  fake_tls_destructors[key_index] = NULL;
  for (int i = 0; i < FAKE_TLS_MAX_THREADS; i++)
    fake_tls_values[i][key_index] = NULL;
  return 0;
}

static void *pthread_getspecific_fake(pthread_key_t key) {
  const unsigned int key_index = (unsigned int)key;
  if (key_index == 0 || key_index >= FAKE_TLS_MAX_KEYS ||
      !__atomic_load_n(&fake_tls_key_active[key_index], __ATOMIC_ACQUIRE))
    return NULL;

  const int slot = fake_tls_thread_slot(0);
  if (slot < 0)
    return NULL;
  void *value = fake_tls_values[slot][key_index];
#ifdef DEBUG_LOG
  if (value && __sync_fetch_and_add(&pthread_tls_get_trace_count, 1) < 64)
    debugPrintf("pthread_getspecific_fake(tls=%p slot=%d key=%u) -> %p\n",
                mc_thread_key(), slot, key_index, value);
#endif
  return value;
}

static int pthread_setspecific_fake(pthread_key_t key, const void *value) {
  const unsigned int key_index = (unsigned int)key;
  if (key_index == 0 || key_index >= FAKE_TLS_MAX_KEYS ||
      !__atomic_load_n(&fake_tls_key_active[key_index], __ATOMIC_ACQUIRE))
    return EINVAL;

  const int slot = fake_tls_thread_slot(1);
  if (slot < 0)
    return EAGAIN;
  fake_tls_values[slot][key_index] = (void *)value;
#ifdef DEBUG_LOG
  if (__sync_fetch_and_add(&pthread_tls_set_trace_count, 1) < 128)
    debugPrintf("pthread_setspecific_fake(tls=%p slot=%d key=%u value=%p)\n",
                mc_thread_key(), slot, key_index, value);
#endif
  return 0;
}

// Each pthread_create'd thread needs a fake stack-guard TLS block in TPIDR_EL0
// (see hooks/game.c): libnx leaves TPIDR_EL0 zero on new threads, so a guarded
// function would fault reading its cookie at [TPIDR_EL0, #0x28].
typedef struct {
  void *(*func)(void *);
  void *arg;
  uint8_t tls[0x100];
} PthreadStart;

static void *pthread_trampoline(void *p) {
  PthreadStart *s = p;
  void *(*func)(void *) = s->func;
  void *arg = s->arg;
  // Let Horizon schedule UE4's render, RHI, task-graph, audio, and streaming
  // workers across every core granted to the application.
  thread_registry_add();            // track for freeze-on-exit
  memset(s->tls, 0, sizeof(s->tls));
  armSetTlsRw(s->tls);
  // tls stays in TPIDR_EL0 for the thread's lifetime, so PthreadStart is leaked
  return func(arg);
}

int pthread_create_fake(pthread_t *thread, const void *unused, void *entry, void *arg) {
  (void)unused;
  PthreadStart *s = calloc(1, sizeof(*s));
  if (!s)
    return -1;
  s->func = (void *(*)(void *))entry;
  s->arg = arg;
  pthread_attr_t native_attr;
  int rc = pthread_attr_init(&native_attr);
  const int attr_initialized = rc == 0;
  if (rc == 0)
    rc = pthread_attr_setstacksize(&native_attr, 2 * 1024 * 1024);
  if (rc == 0)
    rc = pthread_create(thread, &native_attr, pthread_trampoline, s);
  if (rc != 0)
    free(s);
  if (attr_initialized)
    pthread_attr_destroy(&native_attr);
  debugPrintf("pthread_create_fake: entry=%p arg=%p stack=2MiB -> rc=%d\n",
              entry, arg, rc);
  return rc;
}

static int pthread_setname_np_fake(pthread_t thread, const char *name) {
  (void)thread;
  thread_registry_set_name(name);
  debugPrintf("pthread_setname_np_fake(tls=%p, name=%s)\n", mc_thread_key(),
              name ? name : "(null)");
  return 0;
}

// GL stuff

void glGetShaderInfoLogHook(GLuint shader, GLsizei maxLength, GLsizei *length, GLchar *infoLog) {
  glGetShaderInfoLog(shader, maxLength, length, infoLog);
  debugPrintf("shader info log:\n%s\n", infoLog);
}

void glTexParameteriHook(GLenum target, GLenum param, GLint val) {
  const unsigned filter = video_texture_filter_at_boot();
  if (param == GL_TEXTURE_MIN_FILTER) {
    if (val == GL_LINEAR_MIPMAP_NEAREST && (filter >= 2 || (!filter && config.trilinear_filter)))
      val = GL_LINEAR_MIPMAP_LINEAR;
    else if (val == GL_LINEAR_MIPMAP_LINEAR && filter == 1)
      val = GL_LINEAR_MIPMAP_NEAREST;
  }
  glTexParameteri(target, param, val);
}

// CTW extras

// fortify wrappers bionic emits for read()/write()
ssize_t __read_chk(int fd, void *buf, size_t count, size_t buf_size) {
  (void)buf_size;
  return read_dispatch_fake(fd, buf, count);
}

ssize_t __write_chk(int fd, const void *buf, size_t count, size_t buf_size) {
  (void)buf_size;
  return write_dispatch_fake(fd, buf, count);
}

static int getpid_fake(void) {
  return 1;
}

static int sched_yield_fake(void) {
  svcSleepThread(0);
  return 0;
}

static void sincos_fake(double x, double *s, double *c) {
  *s = sin(x);
  *c = cos(x);
}

// the donor's OpenSLES backend is dead here, but its imports must still resolve
static void *SL_IID_fake = NULL;

static unsigned int slCreateEngine_fake(void) {
  return 0x0000000C; // SL_RESULT_FEATURE_UNSUPPORTED
}

// FuzzySeek (port of TheOfficialFloW's GTA_FuzzySeek / fastman92 JPatch): add
// MPG123_FUZZY|SEEKBUFFER|GAPLESS when the game configures its mp3 decoder flags,
// so mpg123 skips loading useless data on seeks -> less SD I/O and snappier radio
// station switching. The game imports mpg123_param, so we just wrap it here (no
// hook needed). Gated on the flags keys so non-flag param calls pass through
// untouched.
static int mpg123_param_fuzzy(mpg123_handle *mh, enum mpg123_parms type,
                              long value, double fvalue) {
  if (config.fuzzy_seek && (type == MPG123_FLAGS || type == MPG123_ADD_FLAGS))
    value |= MPG123_FUZZY | MPG123_SEEKBUFFER | MPG123_GAPLESS;
  return mpg123_param(mh, type, value, fvalue);
}

// import table

DynLibFunction dynlib_functions[] = {
  { "__sF", (uintptr_t)&fake_sF },
  { "__cxa_atexit", (uintptr_t)&__cxa_atexit_fake },
  { "__cxa_finalize", (uintptr_t)&ret0 },
  { "__cxa_thread_atexit_impl", (uintptr_t)&__cxa_thread_atexit_impl_fake },

  { "stderr", (uintptr_t)&stderr_fake },

  // AAssets are emulated over regular files relative to the game dir
  { "AAssetManager_open", (uintptr_t)&AAssetManager_open_fake },
  { "AAssetManager_fromJava", (uintptr_t)&AAssetManager_fromJava_fake },
  { "AAsset_close", (uintptr_t)&AAsset_close_fake },
  { "AAsset_getLength", (uintptr_t)&AAsset_getLength_fake },
  { "AAsset_getLength64", (uintptr_t)&AAsset_getLength64_fake },
  { "AAsset_getRemainingLength", (uintptr_t)&AAsset_getRemainingLength_fake },
  { "AAsset_getRemainingLength64", (uintptr_t)&AAsset_getRemainingLength64_fake },
  { "AAsset_read", (uintptr_t)&AAsset_read_fake },
  { "AAsset_seek", (uintptr_t)&AAsset_seek_fake },
  { "AAsset_seek64", (uintptr_t)&AAsset_seek64_fake },

  // ANativeWindow maps onto the default NWindow
  { "ANativeWindow_fromSurface", (uintptr_t)&ANativeWindow_fromSurface_fake },
  { "ANativeWindow_getWidth", (uintptr_t)&ANativeWindow_getWidth_fake },
  { "ANativeWindow_getHeight", (uintptr_t)&ANativeWindow_getHeight_fake },
  { "ANativeWindow_release", (uintptr_t)&ANativeWindow_release_fake },
  { "ANativeWindow_setBuffersGeometry", (uintptr_t)&ANativeWindow_setBuffersGeometry_fake },

  { "pthread_key_create", (uintptr_t)&pthread_key_create_fake },
  { "pthread_key_delete", (uintptr_t)&pthread_key_delete_fake },
  { "pthread_getspecific", (uintptr_t)&pthread_getspecific_fake },
  { "pthread_setspecific", (uintptr_t)&pthread_setspecific_fake },

  { "pthread_cond_broadcast", (uintptr_t)&pthread_cond_broadcast_fake },
  { "pthread_cond_destroy", (uintptr_t)&pthread_cond_destroy_fake },
  { "pthread_cond_init", (uintptr_t)&pthread_cond_init_fake },
  { "pthread_cond_signal", (uintptr_t)&pthread_cond_signal_fake },
  { "pthread_cond_timedwait", (uintptr_t)&pthread_cond_timedwait_fake },
  { "pthread_cond_wait", (uintptr_t)&pthread_cond_wait_fake },

  { "pthread_create", (uintptr_t)&pthread_create_fake },
  { "pthread_join", (uintptr_t)&pthread_join },
  { "pthread_detach", (uintptr_t)&pthread_detach },
  { "pthread_self", (uintptr_t)&pthread_self },

  { "pthread_setschedparam", (uintptr_t)&ret0 },
  { "pthread_setname_np", (uintptr_t)&pthread_setname_np_fake },

  { "pthread_attr_init", (uintptr_t)&ret0 },
  { "pthread_attr_destroy", (uintptr_t)&ret0 },
  { "pthread_attr_setschedparam", (uintptr_t)&ret0 },
  { "pthread_attr_getschedparam", (uintptr_t)&pthread_attr_getschedparam_fake },
  { "pthread_attr_getstacksize", (uintptr_t)&pthread_attr_getstacksize_fake },

  { "pthread_mutexattr_init", (uintptr_t)&ret0 },
  { "pthread_mutexattr_settype", (uintptr_t)&ret0 },
  { "pthread_mutexattr_destroy", (uintptr_t)&ret0 },
  { "pthread_mutex_destroy", (uintptr_t)&pthread_mutex_destroy_fake },
  { "pthread_mutex_init", (uintptr_t)&pthread_mutex_init_fake },
  { "pthread_mutex_lock", (uintptr_t)&pthread_mutex_lock_fake },
  { "pthread_mutex_trylock", (uintptr_t)&pthread_mutex_trylock_fake },
  { "pthread_mutex_unlock", (uintptr_t)&pthread_mutex_unlock_fake },

  { "pthread_once", (uintptr_t)&pthread_once_fake },

  { "pthread_rwlock_rdlock", (uintptr_t)&pthread_rwlock_rdlock_fake },
  { "pthread_rwlock_wrlock", (uintptr_t)&pthread_rwlock_wrlock_fake },
  { "pthread_rwlock_unlock", (uintptr_t)&pthread_rwlock_unlock_fake },

  { "sem_init", (uintptr_t)&sem_init_fake },
  { "sem_destroy", (uintptr_t)&sem_destroy_fake },
  { "sem_post", (uintptr_t)&sem_post_fake },
  { "sem_wait", (uintptr_t)&sem_wait_fake },
  { "sem_trywait", (uintptr_t)&sem_trywait_fake },
  { "sem_getvalue", (uintptr_t)&sem_getvalue_fake },

  { "sched_get_priority_min", (uintptr_t)&retm1 },
  { "sched_get_priority_max", (uintptr_t)&sched_get_priority_max_fake },

  { "__android_log_print", (uintptr_t)__android_log_print },
  { "__android_log_write", (uintptr_t)__android_log_write },
  { "__android_log_vprint", (uintptr_t)__android_log_vprint },
  { "android_set_abort_message", (uintptr_t)&android_set_abort_message_fake },

  { "__errno", (uintptr_t)&__errno },

  { "__stack_chk_fail", (uintptr_t)&__stack_chk_fail },
  // freezes with real __stack_chk_guard
  { "__stack_chk_guard", (uintptr_t)&__stack_chk_guard_fake },

  { "_ctype_", (uintptr_t)&__ctype_ },
  { "__ctype_get_mb_cur_max", (uintptr_t)&__ctype_get_mb_cur_max_fake },

  { "__register_atfork", (uintptr_t)&__register_atfork_fake },
  { "__system_property_get", (uintptr_t)&__system_property_get_fake },
  { "getauxval", (uintptr_t)&getauxval_fake },
  { "gettid", (uintptr_t)&gettid_fake },
  { "syscall", (uintptr_t)&syscall_fake },
  { "dl_iterate_phdr", (uintptr_t)&so_dl_iterate_phdr },

  // fortify wrappers
  { "__memcpy_chk", (uintptr_t)&__memcpy_chk_fake },
  { "__memmove_chk", (uintptr_t)&__memmove_chk_fake },
  { "__strcat_chk", (uintptr_t)&__strcat_chk_fake },
  { "__strchr_chk", (uintptr_t)&__strchr_chk_fake },
  { "__strcpy_chk", (uintptr_t)&__strcpy_chk_fake },
  { "__strlen_chk", (uintptr_t)&__strlen_chk_fake },
  { "__strncat_chk", (uintptr_t)&__strncat_chk_fake },
  { "__strncpy_chk", (uintptr_t)&__strncpy_chk_fake },
  { "__strncpy_chk2", (uintptr_t)&__strncpy_chk2_fake },
  { "__vsnprintf_chk", (uintptr_t)&__vsnprintf_chk_fake },
  { "__vsprintf_chk", (uintptr_t)&__vsprintf_chk_fake },

  { "acos", (uintptr_t)&acos },
  { "acosf", (uintptr_t)&acosf },
  { "asinf", (uintptr_t)&asinf },
  { "atan2f", (uintptr_t)&atan2f },
  { "atanf", (uintptr_t)&atanf },
  { "cos", (uintptr_t)&cos },
  { "cosf", (uintptr_t)&cosf },
  { "exp", (uintptr_t)&exp },
  { "floor", (uintptr_t)&floor },
  { "floorf", (uintptr_t)&floorf },
  { "fmod", (uintptr_t)&fmod },
  { "fmodf", (uintptr_t)&fmodf },
  { "log", (uintptr_t)&log },
  { "log10f", (uintptr_t)&log10f },
  { "pow", (uintptr_t)&pow },
  { "powf", (uintptr_t)&powf },
  { "sin", (uintptr_t)&sin },
  { "sinf", (uintptr_t)&sinf },
  { "sincosf", (uintptr_t)&sincosf_fake },
  { "tan", (uintptr_t)&tan },
  { "tanf", (uintptr_t)&tanf },
  { "sqrt", (uintptr_t)&sqrt },
  { "sqrtf", (uintptr_t)&sqrtf },

  { "atoi", (uintptr_t)&atoi },
  { "atof", (uintptr_t)&atof },
  { "isspace", (uintptr_t)&isspace },
  { "tolower", (uintptr_t)&tolower },
  { "towlower", (uintptr_t)&towlower },
  { "toupper", (uintptr_t)&toupper },
  { "towupper", (uintptr_t)&towupper },

  { "calloc", (uintptr_t)&calloc },
  { "free", (uintptr_t)&free },
  { "malloc", (uintptr_t)&malloc },
  { "realloc", (uintptr_t)&realloc },
  { "posix_memalign", (uintptr_t)&posix_memalign_fake },

  { "clock_gettime", (uintptr_t)&clock_gettime_android },
  { "gettimeofday", (uintptr_t)&gettimeofday },
  { "time", (uintptr_t)&time },
  { "asctime", (uintptr_t)&asctime },
  { "localtime", (uintptr_t)&localtime },
  { "localtime_r", (uintptr_t)&localtime_r },
  { "strftime", (uintptr_t)&strftime },
  { "strftime_l", (uintptr_t)&strftime_l_fake },
#ifdef PERF_TRACE
  { "nanosleep", (uintptr_t)&nanosleep_perf },
  { "usleep", (uintptr_t)&usleep_perf },
#else
  { "nanosleep", (uintptr_t)&nanosleep },
  { "usleep", (uintptr_t)&usleep },
#endif

  // EGL: the game creates and manages its own context now
  { "eglGetProcAddress", (uintptr_t)&eglGetProcAddress_diag },
  { "eglGetDisplay", (uintptr_t)&eglGetDisplay },
  { "eglQueryString", (uintptr_t)&eglQueryString },
  { "eglInitialize", (uintptr_t)&eglInitialize },
  { "eglChooseConfig", (uintptr_t)&eglChooseConfig_compat },
  { "eglGetConfigAttrib", (uintptr_t)&eglGetConfigAttrib },
  { "eglCreateContext", (uintptr_t)&eglCreateContext_compat },
  { "eglCreateWindowSurface", (uintptr_t)&eglCreateWindowSurface_cache },
  { "eglDestroySurface", (uintptr_t)&eglDestroySurface_cache },
  { "eglDestroyContext", (uintptr_t)&eglDestroyContext_cache },
  { "eglMakeCurrent", (uintptr_t)&eglMakeCurrent_dedup },
  // reset the GL cache after the overlay's direct GL, then run the (FPS) swap hook
  { "eglSwapBuffers", (uintptr_t)&eglSwapBuffers_cache },
  { "eglSwapInterval", (uintptr_t)&eglSwapInterval },
  { "eglGetError", (uintptr_t)&eglGetError },
  { "eglTerminate", (uintptr_t)&eglTerminate },
  { "eglBindAPI", (uintptr_t)&eglBindAPI },

  // OpenAL: imported by libGame.so since 2.x; alcOpenDevice/alcCreateContext
  // go through hooks for the 44100hz override
  { "alBufferData", (uintptr_t)&alBufferData },
  { "alDeleteBuffers", (uintptr_t)&alDeleteBuffers },
  { "alDeleteSources", (uintptr_t)&alDeleteSources },
  { "alDistanceModel", (uintptr_t)&alDistanceModel },
  { "alGenBuffers", (uintptr_t)&alGenBuffers },
  { "alGenSources", (uintptr_t)&alGenSources },
  { "alGetEnumValue", (uintptr_t)&alGetEnumValue },
  { "alGetError", (uintptr_t)&alGetError },
  { "alGetSourcef", (uintptr_t)&alGetSourcef },
  { "alGetSourcei", (uintptr_t)&alGetSourcei },
  { "alGetString", (uintptr_t)&alGetString },
  { "alIsExtensionPresent", (uintptr_t)&alIsExtensionPresent },
  { "alListener3f", (uintptr_t)&alListener3f },
  { "alListenerf", (uintptr_t)&alListenerf },
  { "alListenerfv", (uintptr_t)&alListenerfv },
  { "alSource3f", (uintptr_t)&alSource3f },
  { "alSourcePause", (uintptr_t)&alSourcePause },
  { "alSourcePlay", (uintptr_t)&alSourcePlay },
  { "alSourceQueueBuffers", (uintptr_t)&alSourceQueueBuffers },
  { "alSourceStop", (uintptr_t)&alSourceStop },
  { "alSourceUnqueueBuffers", (uintptr_t)&alSourceUnqueueBuffers },
  { "alSourcef", (uintptr_t)&alSourcef },
  { "alSourcei", (uintptr_t)&alSourcei },
  { "alcCloseDevice", (uintptr_t)&alcCloseDevice },
  { "alcCreateContext", (uintptr_t)&alcCreateContextHook },
  { "alcDestroyContext", (uintptr_t)&alcDestroyContext },
  { "alcGetError", (uintptr_t)&alcGetError },
  { "alcGetString", (uintptr_t)&alcGetString },
  { "alcMakeContextCurrent", (uintptr_t)&alcMakeContextCurrent },
  { "alcOpenDevice", (uintptr_t)&alcOpenDeviceHook },

  // mpg123 (music streaming); was libVendor_mpg123.so on Android,
  // provided natively by the switch-mpg123 portlib here
  { "mpg123_delete", (uintptr_t)&mpg123_delete },
  { "mpg123_exit", (uintptr_t)&mpg123_exit },
  { "mpg123_feed", (uintptr_t)&mpg123_feed },
  { "mpg123_feedseek", (uintptr_t)&mpg123_feedseek },
  { "mpg123_format_all", (uintptr_t)&mpg123_format_all },
  { "mpg123_getformat", (uintptr_t)&mpg123_getformat },
  { "mpg123_info", (uintptr_t)&mpg123_info },
  { "mpg123_init", (uintptr_t)&mpg123_init },
  { "mpg123_new", (uintptr_t)&mpg123_new },
  { "mpg123_open_feed", (uintptr_t)&mpg123_open_feed },
  { "mpg123_outblock", (uintptr_t)&mpg123_outblock },
  { "mpg123_read", (uintptr_t)&mpg123_read },

  { "abort", (uintptr_t)&game_abort_fake },
  { "exit", (uintptr_t)&game_exit_fake },

  { "fopen", (uintptr_t)&fopen_fake },
  { "fclose", (uintptr_t)&fclose_fake },
  { "fdopen", (uintptr_t)&fdopen },
  { "fflush", (uintptr_t)&fflush_fake },
  { "fgetc", (uintptr_t)&fgetc },
  { "fgets", (uintptr_t)&fgets },
  { "fputs", (uintptr_t)&fputs_fake },
  { "fputc", (uintptr_t)&fputc_fake },
  { "fprintf", (uintptr_t)&fprintf_fake },
  { "vfprintf", (uintptr_t)&vfprintf_fake },
  { "fread", (uintptr_t)&fread_fake },
  { "fseek", (uintptr_t)&fseek_fake },
  { "fseeko", (uintptr_t)&fseeko },
  { "ftell", (uintptr_t)&ftell },
  { "ftello", (uintptr_t)&ftello },
  { "fwrite", (uintptr_t)&fwrite_fake },
  { "fstat", (uintptr_t)&fstat_fake },
  { "ferror", (uintptr_t)&ferror_fake },
  { "feof", (uintptr_t)&feof },
  { "fileno", (uintptr_t)&fileno_fake },
  { "ftruncate", (uintptr_t)&ftruncate },
  { "setvbuf", (uintptr_t)&setvbuf },
  { "setbuf", (uintptr_t)&setbuf_fake },
  { "getc", (uintptr_t)&getc_fake },
  { "ungetc", (uintptr_t)&ungetc_fake },
  { "getwc", (uintptr_t)&getwc },
  { "ungetwc", (uintptr_t)&ungetwc },
  { "fputwc", (uintptr_t)&fputwc },

  { "getenv", (uintptr_t)&getenv },

  { "glActiveTexture", (uintptr_t)&glActiveTexture_c },
  { "glAttachShader", (uintptr_t)&glAttachShader },
  { "glBindAttribLocation", (uintptr_t)&glBindAttribLocation },
  { "glBindBuffer", (uintptr_t)&glBindBuffer },
  { "glBindFramebuffer", (uintptr_t)&glBindFramebuffer_diag },
  { "glBindRenderbuffer", (uintptr_t)&glBindRenderbuffer },
  { "glBindTexture", (uintptr_t)&glBindTexture_c },
  { "glBlendFunc", (uintptr_t)&glBlendFunc_c },
  { "glBlendFuncSeparate", (uintptr_t)&glBlendFuncSeparate_c },
  { "glBufferData", (uintptr_t)&glBufferData_w },
  { "glCheckFramebufferStatus", (uintptr_t)&glCheckFramebufferStatus_diag },
  { "glClear", (uintptr_t)&glClear_diag },
  { "glClearColor", (uintptr_t)&glClearColor },
  { "glClearDepthf", (uintptr_t)&glClearDepthf },
  { "glClearStencil", (uintptr_t)&glClearStencil },
  { "glColorMask", (uintptr_t)&glColorMask_c },
  { "glCompileShader", (uintptr_t)&glCompileShader_diag },
  { "glCompressedTexImage2D", (uintptr_t)&glCompressedTexImage2D_w },
  { "glCreateProgram", (uintptr_t)&glCreateProgram },
  { "glCreateShader", (uintptr_t)&glCreateShader },
  { "glCullFace", (uintptr_t)&glCullFace_c },
  { "glDeleteBuffers", (uintptr_t)&glDeleteBuffers },
  { "glDeleteFramebuffers", (uintptr_t)&glDeleteFramebuffers },
  { "glDeleteProgram", (uintptr_t)&glDeleteProgram_c },
  { "glDeleteRenderbuffers", (uintptr_t)&glDeleteRenderbuffers },
  { "glDeleteShader", (uintptr_t)&glDeleteShader },
  { "glDeleteTextures", (uintptr_t)&glDeleteTextures_c },
  { "glDepthFunc", (uintptr_t)&glDepthFunc_c },
  { "glDepthMask", (uintptr_t)&glDepthMask_c },
  { "glDepthRangef", (uintptr_t)&glDepthRangef },
  { "glDisable", (uintptr_t)&glDisable_c },
  { "glDisableVertexAttribArray", (uintptr_t)&glDisableVertexAttribArray },
  { "glDrawArrays", (uintptr_t)&glDrawArrays_diag },
  { "glDrawElements", (uintptr_t)&glDrawElements_diag },
  { "glEnable", (uintptr_t)&glEnable_c },
  { "glEnableVertexAttribArray", (uintptr_t)&glEnableVertexAttribArray },
  { "glFinish", (uintptr_t)&glFinish },
  { "glFramebufferRenderbuffer", (uintptr_t)&glFramebufferRenderbuffer },
  { "glFramebufferTexture2D", (uintptr_t)&glFramebufferTexture2D },
  { "glFrontFace", (uintptr_t)&glFrontFace_c },
  { "glGenBuffers", (uintptr_t)&glGenBuffers },
  { "glGenFramebuffers", (uintptr_t)&glGenFramebuffers },
  { "glGenRenderbuffers", (uintptr_t)&glGenRenderbuffers },
  { "glGenTextures", (uintptr_t)&glGenTextures },
  { "glGetAttribLocation", (uintptr_t)&glGetAttribLocation },
#ifdef STARTUP_RENDER_AUDIT
  { "glGetError", (uintptr_t)&glGetError_startup },
#elif defined(NEAR_CAMERA_TRACE)
  { "glGetError", (uintptr_t)&glGetError_near },
#else
  { "glGetError", (uintptr_t)&glGetError },
#endif
  { "glGetBooleanv", (uintptr_t)&glGetBooleanv },
  { "glGetIntegerv", (uintptr_t)&glGetIntegerv },
  { "glGetProgramInfoLog", (uintptr_t)&glGetProgramInfoLog },
#ifdef STARTUP_RENDER_AUDIT
  { "glGetProgramiv", (uintptr_t)&glGetProgramiv_startup },
#else
  { "glGetProgramiv", (uintptr_t)&glGetProgramiv },
#endif
  { "glGetShaderInfoLog", (uintptr_t)&glGetShaderInfoLogHook },
  { "glGetShaderiv", (uintptr_t)&glGetShaderiv },
  { "glGetString", (uintptr_t)&glGetString },
  { "glGetUniformLocation", (uintptr_t)&glGetUniformLocation },
  { "glHint", (uintptr_t)&glHint },
  { "glIsEnabled", (uintptr_t)&glIsEnabled },
  { "glIsTexture", (uintptr_t)&glIsTexture },
  { "glLinkProgram", (uintptr_t)&glLinkProgram_diag },
  { "glPolygonOffset", (uintptr_t)&glPolygonOffset },
  { "glReadPixels", (uintptr_t)&glReadPixels },
  { "glRenderbufferStorage", (uintptr_t)&glRenderbufferStorage_diag },
  { "glScissor", (uintptr_t)&glScissor },
  { "glShaderSource", (uintptr_t)&glShaderSource_pitch },
  { "glTexImage2D", (uintptr_t)&glTexImage2D_w },
  { "glTexParameterf", (uintptr_t)&glTexParameterf },
  { "glTexParameteri", (uintptr_t)&glTexParameteri },
  { "glUniform1f", (uintptr_t)&glUniform1f },
  { "glUniform1fv", (uintptr_t)&glUniform1fv },
  { "glUniform1i", (uintptr_t)&glUniform1i },
  { "glUniform2fv", (uintptr_t)&glUniform2fv },
  { "glUniform3f", (uintptr_t)&glUniform3f },
  { "glUniform3fv", (uintptr_t)&glUniform3fv },
  { "glUniform4fv", (uintptr_t)&glUniform4fv },
  { "glUniformMatrix3fv", (uintptr_t)&glUniformMatrix3fv },
  { "glUniformMatrix4fv", (uintptr_t)&glUniformMatrix4fv },
  { "glUseProgram", (uintptr_t)&glUseProgram_c },
  { "glVertexAttrib4fv", (uintptr_t)&glVertexAttrib4fv },
  { "glVertexAttribPointer", (uintptr_t)&glVertexAttribPointer },
  { "glViewport", (uintptr_t)&glViewport_diag },

  { "setjmp", (uintptr_t)&setjmp },
  { "longjmp", (uintptr_t)&longjmp },

  { "memcmp", (uintptr_t)&memcmp },
  { "wmemcmp", (uintptr_t)&wmemcmp },
  { "wmemchr", (uintptr_t)&wmemchr },
  { "memcpy", (uintptr_t)&memcpy },
  { "memmove", (uintptr_t)&memmove },
  { "memset", (uintptr_t)&memset },
  { "memchr", (uintptr_t)&memchr },

  { "printf", (uintptr_t)&debugPrintf },

  { "bsearch", (uintptr_t)&bsearch },
  { "qsort", (uintptr_t)&qsort },

  { "snprintf", (uintptr_t)&snprintf },
  { "sprintf", (uintptr_t)&sprintf },
  { "vsnprintf", (uintptr_t)&vsnprintf },
  { "vsprintf", (uintptr_t)&vsprintf },
  { "vasprintf", (uintptr_t)&vasprintf },

  { "sscanf", (uintptr_t)&sscanf },
  { "vsscanf", (uintptr_t)&vsscanf },
  { "swprintf", (uintptr_t)&swprintf },

  { "close", (uintptr_t)&close_dispatch_fake },
  { "lseek", (uintptr_t)&lseek },
  { "mkdir", (uintptr_t)&mkdir },
  { "open", (uintptr_t)&open_fake },
  { "openat", (uintptr_t)&openat_fake },
  { "read", (uintptr_t)&read_dispatch_fake },
  { "write", (uintptr_t)&write_dispatch_fake },
  { "stat", (uintptr_t)&stat_fake },
  { "lstat", (uintptr_t)&lstat_fake },
  { "remove", (uintptr_t)&remove },
  { "rename", (uintptr_t)&rename },
  { "unlink", (uintptr_t)&unlink },
  { "unlinkat", (uintptr_t)&unlinkat_fake },
  { "truncate", (uintptr_t)&retm1 },
  { "link", (uintptr_t)&retm1 },
  { "symlink", (uintptr_t)&retm1 },
  { "readlink", (uintptr_t)&retm1 },
  { "chdir", (uintptr_t)&chdir },
  { "getcwd", (uintptr_t)&getcwd },
  { "realpath", (uintptr_t)&realpath_fake },
  { "isatty", (uintptr_t)&isatty },
  { "ioctl", (uintptr_t)&retm1 },
  { "fchmod", (uintptr_t)&ret0 },
  { "fchmodat", (uintptr_t)&ret0 },
  { "utimensat", (uintptr_t)&ret0 },
  { "sendfile", (uintptr_t)&retm1 },
  { "statvfs", (uintptr_t)&statvfs_fake },
  { "pathconf", (uintptr_t)&pathconf_fake },
  { "sysconf", (uintptr_t)&sysconf_fake },

  { "opendir", (uintptr_t)&opendir_fake },
  { "fdopendir", (uintptr_t)&ret0 },
  { "closedir", (uintptr_t)&closedir },
  { "readdir", (uintptr_t)&readdir_fake },
  { "readdir64", (uintptr_t)&readdir_fake },

  { "openlog", (uintptr_t)&ret0 },
  { "closelog", (uintptr_t)&ret0 },
  { "syslog", (uintptr_t)&ret0 },

  { "strcasecmp", (uintptr_t)&strcasecmp },
  { "strcat", (uintptr_t)&strcat },
  { "strchr", (uintptr_t)&strchr },
  { "strcmp", (uintptr_t)&strcmp },
  { "strcoll", (uintptr_t)&strcoll },
  { "strcoll_l", (uintptr_t)&strcoll_l_fake },
  { "strcpy", (uintptr_t)&strcpy },
  { "stpcpy", (uintptr_t)&stpcpy },
  { "strdup", (uintptr_t)&strdup },
  { "strerror", (uintptr_t)&strerror },
  { "strerror_r", (uintptr_t)&strerror_r_fake },
  { "strlen", (uintptr_t)&strlen },
  { "strncasecmp", (uintptr_t)&strncasecmp },
  { "strncat", (uintptr_t)&strncat },
  { "strncmp", (uintptr_t)&strncmp },
  { "strncpy", (uintptr_t)&strncpy },
  { "strpbrk", (uintptr_t)&strpbrk },
  { "strrchr", (uintptr_t)&strrchr },
  { "strstr", (uintptr_t)&strstr },
  { "strtod", (uintptr_t)&strtod },
  { "strtok", (uintptr_t)&strtok },
  { "strtol", (uintptr_t)&strtol },
  { "strtoul", (uintptr_t)&strtoul },
  { "strtof", (uintptr_t)&strtof },
  { "strtold", (uintptr_t)&strtold },
  { "strtold_l", (uintptr_t)&strtold_l_fake },
  { "strtoll", (uintptr_t)&strtoll },
  { "strtoll_l", (uintptr_t)&strtoll_l_fake },
  { "strtoull", (uintptr_t)&strtoull },
  { "strtoull_l", (uintptr_t)&strtoull_l_fake },
  { "strxfrm", (uintptr_t)&strxfrm },
  { "strxfrm_l", (uintptr_t)&strxfrm_l_fake },

  { "srand", (uintptr_t)&srand },
  { "rand", (uintptr_t)&rand },

  // locale: the _l variants ignore the locale and use the C locale
  { "setlocale", (uintptr_t)&setlocale },
  { "localeconv", (uintptr_t)&localeconv },
  { "newlocale", (uintptr_t)&newlocale_fake },
  { "freelocale", (uintptr_t)&freelocale_fake },
  { "uselocale", (uintptr_t)&uselocale_fake },
  { "iswalpha_l", (uintptr_t)&iswalpha_l_fake },
  { "iswblank_l", (uintptr_t)&iswblank_l_fake },
  { "iswcntrl_l", (uintptr_t)&iswcntrl_l_fake },
  { "iswdigit_l", (uintptr_t)&iswdigit_l_fake },
  { "iswlower_l", (uintptr_t)&iswlower_l_fake },
  { "iswprint_l", (uintptr_t)&iswprint_l_fake },
  { "iswpunct_l", (uintptr_t)&iswpunct_l_fake },
  { "iswspace_l", (uintptr_t)&iswspace_l_fake },
  { "iswupper_l", (uintptr_t)&iswupper_l_fake },
  { "iswxdigit_l", (uintptr_t)&iswxdigit_l_fake },
  { "towlower_l", (uintptr_t)&towlower_l_fake },
  { "towupper_l", (uintptr_t)&towupper_l_fake },
  { "wcscoll_l", (uintptr_t)&wcscoll_l_fake },
  { "wcsxfrm_l", (uintptr_t)&wcsxfrm_l_fake },

  { "wctob", (uintptr_t)&wctob },
  { "wctype", (uintptr_t)&wctype },
  { "wcsxfrm", (uintptr_t)&wcsxfrm },
  { "iswctype", (uintptr_t)&iswctype },
  { "wcscoll", (uintptr_t)&wcscoll },
  { "wcsftime", (uintptr_t)&wcsftime },
  { "mbrtowc", (uintptr_t)&mbrtowc },
  { "mbrlen", (uintptr_t)&mbrlen },
  { "mbtowc", (uintptr_t)&mbtowc },
  { "mbsrtowcs", (uintptr_t)&mbsrtowcs },
  { "mbsnrtowcs", (uintptr_t)&mbsnrtowcs_fake },
  { "wcsnrtombs", (uintptr_t)&wcsnrtombs_fake },
  { "wcrtomb", (uintptr_t)&wcrtomb },
  { "wcslen", (uintptr_t)&wcslen },
  { "btowc", (uintptr_t)&btowc },
  { "wcstod", (uintptr_t)&wcstod },
  { "wcstof", (uintptr_t)&wcstof },
  { "wcstol", (uintptr_t)&wcstol },
  { "wcstold", (uintptr_t)&wcstold },
  { "wcstoll", (uintptr_t)&wcstoll },
  { "wcstoul", (uintptr_t)&wcstoul },
  { "wcstoull", (uintptr_t)&wcstoull },

  // --- CTW 4.4.243 additions ---

  // libGame.so extras over the Max Payne 2.1.131 import set
  { "__read_chk", (uintptr_t)&__read_chk },
  { "__write_chk", (uintptr_t)&__write_chk },
  { "atan", (uintptr_t)&atan },
  { "expf", (uintptr_t)&expf },
  { "frexp", (uintptr_t)&frexp },
  { "logf", (uintptr_t)&logf },
  { "modf", (uintptr_t)&modf },
  { "gmtime", (uintptr_t)&gmtime },
  { "getpid", (uintptr_t)&getpid_fake },
  { "putchar", (uintptr_t)&putchar },
  { "puts", (uintptr_t)&puts },
  { "glBlendEquation", (uintptr_t)&glBlendEquation },
  { "glLineWidth", (uintptr_t)&glLineWidth },
  { "glUniform4f", (uintptr_t)&glUniform4f },
  { "glVertexAttrib2f", (uintptr_t)&glVertexAttrib2f },
  { "glVertexAttrib3f", (uintptr_t)&glVertexAttrib3f },
  { "glVertexAttrib4f", (uintptr_t)&glVertexAttrib4f },
  { "alBufferi", (uintptr_t)&alBufferi },
  { "alcGetProcAddress", (uintptr_t)&alcGetProcAddress },
  { "alcProcessContext", (uintptr_t)&alcProcessContext },
  { "alcSuspendContext", (uintptr_t)&alcSuspendContext },
  { "mpg123_param", (uintptr_t)&mpg123_param_fuzzy }, // FuzzySeek (see wrapper)

  // imports of the C++ runtime donor (the APK's libopenal.so)
  { "__assert2", (uintptr_t)&__assert2 },
  { "__readlink_chk", (uintptr_t)&retm1 },
  { "atan2", (uintptr_t)&atan2 },
  { "cbrtf", (uintptr_t)&cbrtf },
  { "exp2f", (uintptr_t)&exp2f },
  { "hypot", (uintptr_t)&hypot },
  { "ldexpf", (uintptr_t)&ldexpf },
  { "log2f", (uintptr_t)&log2f },
  { "sinhf", (uintptr_t)&sinhf },
  { "sincos", (uintptr_t)&sincos_fake },
  { "clearerr", (uintptr_t)&clearerr },
  { "rewind", (uintptr_t)&rewind },
  { "raise", (uintptr_t)&raise },
  { "sched_yield", (uintptr_t)&sched_yield_fake },
  { "AAudio_createStreamBuilder", (uintptr_t)&AAudio_createStreamBuilder },
  { "AAudioStreamBuilder_openStream", (uintptr_t)&AAudioStreamBuilder_openStream },
  { "AAudioStreamBuilder_setChannelCount", (uintptr_t)&AAudioStreamBuilder_setChannelCount },
  { "AAudioStreamBuilder_setSamplesPerFrame", (uintptr_t)&AAudioStreamBuilder_setSamplesPerFrame },
  { "AAudioStreamBuilder_setBufferCapacityInFrames", (uintptr_t)&AAudioStreamBuilder_setBufferCapacityInFrames },
  { "AAudioStreamBuilder_setDeviceId", (uintptr_t)&AAudioStreamBuilder_setDeviceId },
  { "AAudioStreamBuilder_setDirection", (uintptr_t)&AAudioStreamBuilder_setDirection },
  { "AAudioStreamBuilder_setFormat", (uintptr_t)&AAudioStreamBuilder_setFormat },
  { "AAudioStreamBuilder_setFramesPerDataCallback", (uintptr_t)&AAudioStreamBuilder_setFramesPerDataCallback },
  { "AAudioStreamBuilder_setSharingMode", (uintptr_t)&AAudioStreamBuilder_setSharingMode },
  { "AAudioStreamBuilder_setPerformanceMode", (uintptr_t)&AAudioStreamBuilder_setPerformanceMode },
  { "AAudioStreamBuilder_setSampleRate", (uintptr_t)&AAudioStreamBuilder_setSampleRate },
  { "AAudioStreamBuilder_delete", (uintptr_t)&AAudioStreamBuilder_delete },
  { "AAudioStreamBuilder_setDataCallback", (uintptr_t)&AAudioStreamBuilder_setDataCallback },
  { "AAudioStreamBuilder_setErrorCallback", (uintptr_t)&AAudioStreamBuilder_setErrorCallback },
  { "AAudioStream_read", (uintptr_t)&AAudioStream_read },
  { "AAudioStream_write", (uintptr_t)&AAudioStream_write },
  { "AAudioStream_waitForStateChange", (uintptr_t)&AAudioStream_waitForStateChange },
  { "AAudioStream_getTimestamp", (uintptr_t)&AAudioStream_getTimestamp },
  { "AAudioStream_getFormat", (uintptr_t)&AAudioStream_getFormat },
  { "AAudioStream_getChannelCount", (uintptr_t)&AAudioStream_getChannelCount },
  { "AAudioStream_getSamplesPerFrame", (uintptr_t)&AAudioStream_getSamplesPerFrame },
  { "AAudioStream_close", (uintptr_t)&AAudioStream_close },
  { "AAudioStream_getBufferSizeInFrames", (uintptr_t)&AAudioStream_getBufferSizeInFrames },
  { "AAudioStream_getDeviceId", (uintptr_t)&AAudioStream_getDeviceId },
  { "AAudioStream_getDirection", (uintptr_t)&AAudioStream_getDirection },
  { "AAudioStream_getBufferCapacityInFrames", (uintptr_t)&AAudioStream_getBufferCapacityInFrames },
  { "AAudioStream_getFramesPerBurst", (uintptr_t)&AAudioStream_getFramesPerBurst },
  { "AAudioStream_getFramesRead", (uintptr_t)&AAudioStream_getFramesRead },
  { "AAudioStream_getFramesWritten", (uintptr_t)&AAudioStream_getFramesWritten },
  { "AAudioStream_getPerformanceMode", (uintptr_t)&AAudioStream_getPerformanceMode },
  { "AAudioStream_getSampleRate", (uintptr_t)&AAudioStream_getSampleRate },
  { "AAudioStream_getSharingMode", (uintptr_t)&AAudioStream_getSharingMode },
  { "AAudioStream_getState", (uintptr_t)&AAudioStream_getState },
  { "AAudioStream_getXRunCount", (uintptr_t)&AAudioStream_getXRunCount },
  { "AAudioStream_requestStart", (uintptr_t)&AAudioStream_requestStart },
  { "AAudioStream_requestPause", (uintptr_t)&AAudioStream_requestPause },
  { "AAudioStream_requestFlush", (uintptr_t)&AAudioStream_requestFlush },
  { "AAudioStream_requestStop", (uintptr_t)&AAudioStream_requestStop },
  { "AAudioStream_setBufferSizeInFrames", (uintptr_t)&AAudioStream_setBufferSizeInFrames },
  { "AAudio_convertResultToText", (uintptr_t)&AAudio_convertResultToText },
  { "AAudio_convertStreamStateToText", (uintptr_t)&AAudio_convertStreamStateToText },
  { "slCreateEngine", (uintptr_t)&slCreateEngine_fake },
  { "SL_IID_ANDROIDCONFIGURATION", (uintptr_t)&SL_IID_fake },
  { "SL_IID_ANDROIDSIMPLEBUFFERQUEUE", (uintptr_t)&SL_IID_fake },
  { "SL_IID_ENGINE", (uintptr_t)&SL_IID_fake },
  { "SL_IID_PLAY", (uintptr_t)&SL_IID_fake },
  { "SL_IID_RECORD", (uintptr_t)&SL_IID_fake },
  // thread_local init wrapper; safe to no-op (TLS pointer is zero-initialized)
  { "_ZTHN10ALCcontext13sLocalContextE", (uintptr_t)&ret0 },

  // ======================================================================
  // LCS 2.4.379 additions over the CTW import set
  // (the older GTAJNIlib engine + its renderer/netcode pull in more symbols)
  // ======================================================================

  // -- GLESv2 functions the LCS renderer uses (native, -lGLESv2) --
  { "glBlendColor", (uintptr_t)&glBlendColor },
  { "glBlendEquationSeparate", (uintptr_t)&glBlendEquationSeparate },
#ifdef NEAR_CAMERA_TRACE
  { "glBufferSubData", (uintptr_t)&glBufferSubData_near },
#else
  { "glBufferSubData", (uintptr_t)&glBufferSubData },
#endif
  { "glCompressedTexSubImage2D", (uintptr_t)&glCompressedTexSubImage2D },
  { "glCopyTexImage2D", (uintptr_t)&glCopyTexImage2D },
  { "glCopyTexSubImage2D", (uintptr_t)&glCopyTexSubImage2D },
  { "glDetachShader", (uintptr_t)&glDetachShader },
  { "glFlush", (uintptr_t)&glFlush },
  { "glGenerateMipmap", (uintptr_t)&glGenerateMipmap },
  { "glGetActiveAttrib", (uintptr_t)&glGetActiveAttrib },
  { "glGetActiveUniform", (uintptr_t)&glGetActiveUniform },
  { "glGetAttachedShaders", (uintptr_t)&glGetAttachedShaders },
  { "glGetBufferParameteriv", (uintptr_t)&glGetBufferParameteriv },
  { "glGetFloatv", (uintptr_t)&glGetFloatv },
  { "glGetFramebufferAttachmentParameteriv", (uintptr_t)&glGetFramebufferAttachmentParameteriv },
  { "glGetRenderbufferParameteriv", (uintptr_t)&glGetRenderbufferParameteriv },
  { "glGetShaderPrecisionFormat", (uintptr_t)&glGetShaderPrecisionFormat },
  { "glGetShaderSource", (uintptr_t)&glGetShaderSource },
  { "glGetTexParameterfv", (uintptr_t)&glGetTexParameterfv },
  { "glGetTexParameteriv", (uintptr_t)&glGetTexParameteriv },
  { "glGetUniformfv", (uintptr_t)&glGetUniformfv },
  { "glGetUniformiv", (uintptr_t)&glGetUniformiv },
  { "glGetVertexAttribfv", (uintptr_t)&glGetVertexAttribfv },
  { "glGetVertexAttribiv", (uintptr_t)&glGetVertexAttribiv },
  { "glGetVertexAttribPointerv", (uintptr_t)&glGetVertexAttribPointerv },
  { "glIsBuffer", (uintptr_t)&glIsBuffer },
  { "glIsFramebuffer", (uintptr_t)&glIsFramebuffer },
  { "glIsRenderbuffer", (uintptr_t)&glIsRenderbuffer },
  { "glIsShader", (uintptr_t)&glIsShader },
  { "glPixelStorei", (uintptr_t)&glPixelStorei },
  { "glReleaseShaderCompiler", (uintptr_t)&glReleaseShaderCompiler },
  { "glSampleCoverage", (uintptr_t)&glSampleCoverage },
  { "glShaderBinary", (uintptr_t)&glShaderBinary },
  { "glStencilFunc", (uintptr_t)&glStencilFunc },
  { "glStencilFuncSeparate", (uintptr_t)&glStencilFuncSeparate },
  { "glStencilMask", (uintptr_t)&glStencilMask },
  { "glStencilMaskSeparate", (uintptr_t)&glStencilMaskSeparate },
  { "glStencilOp", (uintptr_t)&glStencilOp },
  { "glStencilOpSeparate", (uintptr_t)&glStencilOpSeparate },
  { "glTexParameterfv", (uintptr_t)&glTexParameterfv },
  { "glTexParameteriv", (uintptr_t)&glTexParameteriv },
  { "glTexSubImage2D", (uintptr_t)&glTexSubImage2D },
  { "glUniform1iv", (uintptr_t)&glUniform1iv },
  { "glUniform2f", (uintptr_t)&glUniform2f },
  { "glUniform2i", (uintptr_t)&glUniform2i },
  { "glUniform2iv", (uintptr_t)&glUniform2iv },
  { "glUniform3i", (uintptr_t)&glUniform3i },
  { "glUniform3iv", (uintptr_t)&glUniform3iv },
  { "glUniform4i", (uintptr_t)&glUniform4i },
  { "glUniform4iv", (uintptr_t)&glUniform4iv },
  { "glUniformMatrix2fv", (uintptr_t)&glUniformMatrix2fv },
  { "glValidateProgram", (uintptr_t)&glValidateProgram },
  { "glVertexAttrib1f", (uintptr_t)&glVertexAttrib1f },
  { "glVertexAttrib1fv", (uintptr_t)&glVertexAttrib1fv },
  { "glVertexAttrib2fv", (uintptr_t)&glVertexAttrib2fv },
  { "glVertexAttrib3fv", (uintptr_t)&glVertexAttrib3fv },

  // -- BSD sockets / net (Social Club + cloud). native via libnx -lnx;
  //    socketInitializeDefault() is called once at boot in main.c --
  { "socket", (uintptr_t)&socket },
  { "bind", (uintptr_t)&bind },
  { "connect", (uintptr_t)&connect },
  { "accept", (uintptr_t)&accept },
  { "listen", (uintptr_t)&listen },
  { "recvfrom", (uintptr_t)&recvfrom },
  { "sendto", (uintptr_t)&sendto },
  { "setsockopt", (uintptr_t)&setsockopt_fake },
  { "shutdown", (uintptr_t)&shutdown },
  { "getaddrinfo", (uintptr_t)&getaddrinfo },
  { "inet_pton", (uintptr_t)&inet_pton },
  { "inet_ntop", (uintptr_t)&inet_ntop },
  { "select", (uintptr_t)&select },
  { "fcntl", (uintptr_t)&fcntl_dispatch_fake },

  // -- named POSIX semaphores (mapped to the same FakeSem as the unnamed ones) --
  { "sem_open", (uintptr_t)&sem_open_fake },
  { "sem_close", (uintptr_t)&sem_close_fake },
  { "sem_unlink", (uintptr_t)&sem_unlink_fake },

  // -- extra bionic _FORTIFY_SOURCE wrappers --
  { "__memset_chk", (uintptr_t)&__memset_chk_fake },
  { "__strrchr_chk", (uintptr_t)&__strrchr_chk_fake },
  { "__fread_chk", (uintptr_t)&__fread_chk_fake },
  { "__FD_SET_chk", (uintptr_t)&__FD_SET_chk_fake },
  { "__FD_ISSET_chk", (uintptr_t)&__FD_ISSET_chk_fake },

  // -- misc --
  { "__android_log_assert", (uintptr_t)&__android_log_assert },
  { "stdout", (uintptr_t)&fake_stdout },
  { "mktime", (uintptr_t)&mktime },
  { "pthread_attr_setdetachstate", (uintptr_t)&ret0 },
  { "pthread_attr_setstacksize", (uintptr_t)&ret0 },

  // -- C++ runtime donor imports not provided by libGame.so --
  { "wmemcpy", (uintptr_t)&wmemcpy },
  { "wmemset", (uintptr_t)&wmemset },
  { "wmemmove", (uintptr_t)&wmemmove },
  { "pthread_equal", (uintptr_t)&pthread_equal },
  { "isdigit_l", (uintptr_t)&isdigit_l_fake },
  { "isxdigit_l", (uintptr_t)&isxdigit_l_fake },
  { "islower_l", (uintptr_t)&islower_l_fake },
  { "isupper_l", (uintptr_t)&isupper_l_fake },
  { "toupper_l", (uintptr_t)&toupper_l_fake },
  { "tolower_l", (uintptr_t)&tolower_l_fake },

  // ======================================================================
  // GTA: San Andreas 2.11.311 additions over the CTW/LCS import set.
  // Everything else SA imports is either above or resolves from the C++ runtime
  // donor (libc++_shared.so), so only these four are new here.
  // ======================================================================
  { "ctime", (uintptr_t)&ctime },
  { "modff", (uintptr_t)&modff },
  { "mpg123_length", (uintptr_t)&mpg123_length },
  { "mpg123_set_filesize", (uintptr_t)&mpg123_set_filesize },

  // ======================================================================
  // PES 2021 / UE4 4.22 Android platform imports.
  // ======================================================================

  // NativeActivity, input, looper, configuration and asset-manager APIs.
  { "AAsset_getBuffer", (uintptr_t)&AAsset_getBuffer_fake },
  { "AAsset_openFileDescriptor", (uintptr_t)&AAsset_openFileDescriptor_fake },
  { "AAsset_openFileDescriptor64", (uintptr_t)&AAsset_openFileDescriptor64_fake },
  { "AAssetManager_openDir", (uintptr_t)&AAssetManager_openDir_fake },
  { "AAssetDir_getNextFileName", (uintptr_t)&AAssetDir_getNextFileName_fake },
  { "AAssetDir_close", (uintptr_t)&AAssetDir_close_fake },
  { "AConfiguration_new", (uintptr_t)&AConfiguration_new_fake },
  { "AConfiguration_delete", (uintptr_t)&AConfiguration_delete_fake },
  { "AConfiguration_fromAssetManager", (uintptr_t)&AConfiguration_fromAssetManager_fake },
  { "AConfiguration_getLanguage", (uintptr_t)&AConfiguration_getLanguage_fake },
  { "AConfiguration_getCountry", (uintptr_t)&AConfiguration_getCountry_fake },
  { "ALooper_prepare", (uintptr_t)&ALooper_prepare_fake },
  { "ALooper_addFd", (uintptr_t)&ALooper_addFd_fake },
  { "ALooper_pollAll", (uintptr_t)&ALooper_pollAll_fake },
  { "AInputQueue_attachLooper", (uintptr_t)&AInputQueue_attachLooper_fake },
  { "AInputQueue_detachLooper", (uintptr_t)&AInputQueue_detachLooper_fake },
  { "AInputQueue_getEvent", (uintptr_t)&AInputQueue_getEvent_fake },
  { "AInputQueue_preDispatchEvent", (uintptr_t)&AInputQueue_preDispatchEvent_fake },
  { "AInputQueue_finishEvent", (uintptr_t)&AInputQueue_finishEvent_fake },
  { "AInputEvent_getType", (uintptr_t)&AInputEvent_getType_fake },
  { "AInputEvent_getDeviceId", (uintptr_t)&AInputEvent_getDeviceId_fake },
  { "AInputEvent_getSource", (uintptr_t)&AInputEvent_getSource_fake },
  { "AKeyEvent_getAction", (uintptr_t)&AKeyEvent_getAction_fake },
  { "AKeyEvent_getFlags", (uintptr_t)&AKeyEvent_getFlags_fake },
  { "AKeyEvent_getKeyCode", (uintptr_t)&AKeyEvent_getKeyCode_fake },
  { "AKeyEvent_getMetaState", (uintptr_t)&AKeyEvent_getMetaState_fake },
  { "AMotionEvent_getAction", (uintptr_t)&AMotionEvent_getAction_fake },
  { "AMotionEvent_getButtonState", (uintptr_t)&AMotionEvent_getButtonState_fake },
  { "AMotionEvent_getPointerCount", (uintptr_t)&AMotionEvent_getPointerCount_fake },
  { "AMotionEvent_getPointerId", (uintptr_t)&AMotionEvent_getPointerId_fake },
  { "AMotionEvent_getX", (uintptr_t)&AMotionEvent_getX_fake },
  { "AMotionEvent_getY", (uintptr_t)&AMotionEvent_getY_fake },
  { "ANativeActivity_setWindowFormat", (uintptr_t)&ANativeActivity_setWindowFormat_fake },
  { "ANativeWindow_acquire", (uintptr_t)&ANativeWindow_acquire_fake },

  // bionic memory, descriptor and dynamic-loader compatibility.
  { "mmap", (uintptr_t)&mmap_fake },
  { "munmap", (uintptr_t)&munmap_fake },
  { "mprotect", (uintptr_t)&mprotect_fake },
  { "madvise", (uintptr_t)&madvise_fake },
  { "mlock", (uintptr_t)&mlock_fake },
  { "pipe", (uintptr_t)&pipe_fake },
  { "poll", (uintptr_t)&poll_dispatch_fake },
  { "clock_nanosleep", (uintptr_t)&clock_nanosleep_fake },
  { "fdatasync", (uintptr_t)&fdatasync_fake },
  { "lseek64", (uintptr_t)&lseek64_fake },
  { "pread64", (uintptr_t)&pread64_fake },
  { "pwrite64", (uintptr_t)&pwrite64_fake },
  { "dlopen", (uintptr_t)&dlopen_fake },
  { "dlsym", (uintptr_t)&dlsym_fake },
  { "dlclose", (uintptr_t)&dlclose_fake },
  { "dlerror", (uintptr_t)&dlerror_fake },
  { "dladdr", (uintptr_t)&dladdr_fake },
  { "epoll_create", (uintptr_t)&epoll_create_fake },
  { "epoll_ctl", (uintptr_t)&epoll_ctl_fake },
  { "epoll_wait", (uintptr_t)&epoll_wait_fake },
  { "statfs", (uintptr_t)&statfs_fake },
  { "sysinfo", (uintptr_t)&sysinfo_fake },

  // UE4 uses the full zlib streaming API for pak and network payloads.
  { "compress2", (uintptr_t)&compress2 },
  { "compressBound", (uintptr_t)&compressBound },
  { "crc32", (uintptr_t)&crc32 },
  { "deflate", (uintptr_t)&deflate },
  { "deflateEnd", (uintptr_t)&deflateEnd },
  { "deflateInit2_", (uintptr_t)&deflateInit2_ },
  { "deflateReset", (uintptr_t)&deflateReset },
  { "inflate", (uintptr_t)&inflate },
  { "inflateEnd", (uintptr_t)&inflateEnd },
  { "inflateInit_", (uintptr_t)&inflateInit_ },
  { "inflateInit2_", (uintptr_t)&inflateInit2_ },
  { "inflateReset", (uintptr_t)&inflateReset },
  { "uncompress", (uintptr_t)&uncompress },

  // EGL entry points present in UE4 but absent from the original GTA table.
  { "eglCreatePbufferSurface", (uintptr_t)&eglCreatePbufferSurface_compat },
  { "eglGetCurrentContext", (uintptr_t)&eglGetCurrentContext },
  { "eglQuerySurface", (uintptr_t)&eglQuerySurface_compat },
  { "eglSurfaceAttrib", (uintptr_t)&eglSurfaceAttrib },

  // Remaining libc, networking and threading imports used by UE4 and AVS.
  { "__isfinitef", (uintptr_t)&isfinitef_fake },
  { "abs", (uintptr_t)&abs },
  { "access", (uintptr_t)&access_fake },
  { "atol", (uintptr_t)&atol },
  { "chmod", (uintptr_t)&chmod },
  { "clock", (uintptr_t)&clock },
  { "div", (uintptr_t)&div },
  { "freeaddrinfo", (uintptr_t)&freeaddrinfo },
  { "fscanf", (uintptr_t)&fscanf },
  { "fsync", (uintptr_t)&fsync },
  { "gai_strerror", (uintptr_t)&gai_strerror },
  { "getegid", (uintptr_t)&getgid_fake },
  { "geteuid", (uintptr_t)&geteuid },
  { "getgid", (uintptr_t)&getgid_fake },
  { "gethostbyaddr", (uintptr_t)&gethostbyaddr },
  { "gethostbyname", (uintptr_t)&gethostbyname },
  { "gethostname", (uintptr_t)&gethostname },
  { "getnameinfo", (uintptr_t)&getnameinfo },
  { "getpeername", (uintptr_t)&getpeername },
  { "getpriority", (uintptr_t)&getpriority_fake },
  { "getrlimit", (uintptr_t)&getrlimit_fake },
  { "getsockname", (uintptr_t)&getsockname },
  { "getsockopt", (uintptr_t)&getsockopt },
  { "getuid", (uintptr_t)&getuid_fake },
  { "gmtime_r", (uintptr_t)&gmtime_r },
  { "if_indextoname", (uintptr_t)&if_indextoname_fake },
  { "inet_addr", (uintptr_t)&inet_addr },
  { "isalnum", (uintptr_t)&isalnum },
  { "isalpha", (uintptr_t)&isalpha },
  { "iscntrl", (uintptr_t)&iscntrl },
  { "isdigit", (uintptr_t)&isdigit },
  { "islower", (uintptr_t)&islower },
  { "isnanf", (uintptr_t)&isnanf },
  { "isprint", (uintptr_t)&isprint },
  { "isupper", (uintptr_t)&isupper },
  { "iswalnum", (uintptr_t)&iswalnum },
  { "iswalpha", (uintptr_t)&iswalpha },
  { "iswblank", (uintptr_t)&iswblank },
  { "iswcntrl", (uintptr_t)&iswcntrl },
  { "iswdigit", (uintptr_t)&iswdigit },
  { "iswlower", (uintptr_t)&iswlower },
  { "iswprint", (uintptr_t)&iswprint },
  { "iswpunct", (uintptr_t)&iswpunct },
  { "iswupper", (uintptr_t)&iswupper },
  { "iswxdigit", (uintptr_t)&iswxdigit },
  { "isxdigit", (uintptr_t)&isxdigit },
  { "pause", (uintptr_t)&pause_fake },
  { "pthread_attr_setschedpolicy", (uintptr_t)&ret0 },
  { "pthread_exit", (uintptr_t)&pthread_exit },
  { "pthread_getschedparam", (uintptr_t)&pthread_getschedparam_fake },
  { "pthread_rwlock_init", (uintptr_t)&pthread_rwlock_init_fake },
  { "pthread_rwlock_destroy", (uintptr_t)&pthread_rwlock_destroy_fake },
  { "pthread_rwlock_tryrdlock", (uintptr_t)&pthread_rwlock_tryrdlock_fake },
  { "pthread_rwlock_trywrlock", (uintptr_t)&pthread_rwlock_trywrlock_fake },
  { "pthread_rwlockattr_init", (uintptr_t)&ret0 },
  { "pthread_rwlockattr_destroy", (uintptr_t)&ret0 },
  { "readv", (uintptr_t)&readv_fake },
  { "recv", (uintptr_t)&recv },
  { "recvmsg", (uintptr_t)&recvmsg },
  { "rmdir", (uintptr_t)&rmdir },
  { "send", (uintptr_t)&send },
  { "sendmsg", (uintptr_t)&sendmsg },
  { "setpriority", (uintptr_t)&setpriority_fake },
  { "setrlimit", (uintptr_t)&setrlimit_fake },
  { "sigaction", (uintptr_t)&sigaction_fake },
  { "sigemptyset", (uintptr_t)&sigemptyset_fake },
#ifdef PERF_TRACE
  { "sleep", (uintptr_t)&sleep_perf },
#else
  { "sleep", (uintptr_t)&sleep },
#endif
  { "strcasestr", (uintptr_t)&strcasestr },
  { "strcspn", (uintptr_t)&strcspn },
  { "strnlen", (uintptr_t)&strnlen },
  { "strspn", (uintptr_t)&strspn },
  { "strtok_r", (uintptr_t)&strtok_r },
  { "timezone", (uintptr_t)&timezone_fake },
  { "tzname", (uintptr_t)&tzname_fake },
  { "tzset", (uintptr_t)&tzset },
  { "wcschr", (uintptr_t)&wcschr },
  { "writev", (uintptr_t)&writev_fake },

  { "SL_IID_BUFFERQUEUE", (uintptr_t)&SL_IID_fake },
  { "SL_IID_VOLUME", (uintptr_t)&SL_IID_fake },
};

size_t dynlib_numfunctions = sizeof(dynlib_functions) / sizeof(*dynlib_functions);

void update_imports(void) {
#ifdef NEAR_CAMERA_TRACE
  gl_render_probe_configure();
#endif
  so_find_import(dynlib_functions, dynlib_numfunctions, "glTexParameteri")->func =
      (uintptr_t)glTexParameteriHook;
}
