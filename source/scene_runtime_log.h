#ifndef PESNX_SCENE_RUNTIME_LOG_H
#define PESNX_SCENE_RUNTIME_LOG_H
#include <stdio.h>
#include <stdint.h>
#include "experimental_features.h"
#ifdef NEAR_CAMERA_TRACE
extern int pes_gl_probe_cache_enabled(void);
#endif

static inline uint64_t scene_runtime_ms(void) {
#if !defined(PESNX_STADIUM_CANARY_HOST_TEST) && !defined(PESNX_REFEREE_PROBE_HOST_TEST)
  return armTicksToNs(armGetSystemTick())/1000000u;
#else
  return 0;
#endif
}

/* Small release-build journal for device-only load failures. Never per draw,
 * no raw pointers/payloads, at most 128 events per translation unit / 64 KiB. */
static inline void scene_runtime_note(const char *area, const char *message) {
#if !defined(PESNX_STADIUM_CANARY_HOST_TEST) && !defined(PESNX_REFEREE_PROBE_HOST_TEST)
  static uint32_t events;
  if (__atomic_fetch_add(&events,1,__ATOMIC_RELAXED)>=128) return;
  FILE *file=fopen("scene-runtime.log","ab");
  if (!file) return;
  if (fseek(file,0,SEEK_END)==0 && ftell(file)<65536)
    fprintf(file,"%s: %s\n",area,message);
  fclose(file);
#else
  (void)area;(void)message;
#endif
}
static inline void scene_runtime_begin(void) {
#if !defined(PESNX_STADIUM_CANARY_HOST_TEST) && !defined(PESNX_REFEREE_PROBE_HOST_TEST)
  // Keep exactly one bounded prior session: a second launch must not erase
  // the cold-start evidence needed to compare missing/blinking geometry.
  FILE *prior=fopen("scene-runtime.log","rb");
  if (prior) {
    const int seek_ok=fseek(prior,0,SEEK_END)==0;
    const long bytes=seek_ok ? ftell(prior) : -1;
    fclose(prior);
    if (bytes>0 && bytes<=65536) {
      remove("scene-runtime.previous.log");
      (void)rename("scene-runtime.log","scene-runtime.previous.log");
    }
  }
  FILE *file=fopen("scene-runtime.log","wb");
  if (file) {
#if PES_MINI_SOCCER_EXPERIMENT
    fputs("FootballNX scene v178 Mini Soccer session\n",file);
    fputs("performance v177: portrait inbox, hub asset reuse and Story skin matching\n",file);
    fputs("custom leagues v176: player avatars in CYOL packs; supports older packs\n",file);
    fputs("exhibition v173: short pre-pose gestures; models, kits and motion in FootballNX.assets\n",file);
    fputs("exhibition v169: HOME folded arms and AWAY hands on hips; fitted heels; flat menu icons\n",file);
    fputs("exhibition v168: whole native hub composed at 1280x720\n",file);
    fputs("exhibition v167: fitted ankles and staggered 720-line model targets\n",file);
    fputs("exhibition v166: rigid pose blending, higher resolution and studio lighting\n",file);
    fputs("exhibition v165: full player framing, compact lineups and settled pose\n",file);
    fputs("exhibition v164: native player data ID and preview load journal\n",file);
    fputs("exhibition v163: native kit atlas, exact face bank and skeletal animation\n",file);
    fputs("exhibition v162: dual animated pre-match models, selected kits and live lineups\n",file);
    fputs("mini v161: native completed-pass quest tracking and black Story hair\n",file);
    fputs("stadium v160: PES STADIUM with stock pitch and optimized Konami roof shadows\n",file);
    fputs("mini v159: native cup shootouts, shared hair color and redesigned Story screens\n",file);
    fputs("mini v158: Weekly Tournament, NX Cash upgrades and shared character catalogue\n",file);
    fputs("mini v157: protected Story P1 seat; match-local PLAYER camera selection\n",file);
    fputs("mini v156: native live PLAYER camera handoff; bottom nameplates during COM vs COM\n",file);
    fputs("mini v155: Story hands off the native P1 seat through the CursorInfo writer\n",file);
    fputs("mini v154: Story substitutions are published by the native TeamAI writer and confirmed by match Flow\n",file);
    fputs("mini v153: on-field portrait; native Story pause return; spectator and player clock rates\n",file);
    fputs("mini v152: Story portrait; five-minute fixtures; spectator substitutions and controls; starter camera handoff\n",file);
    fputs("mini v151: streamed PES appearance catalog; level quest EXP; locked official Game Plan\n",file);
    fputs("mini v150: PES face presets and responsive framing; Story match difficulty and 25 quest levels\n",file);
    fputs("mini v149: stock PES player mesh in the character editor\n",file);
    fputs("mini v148: three Story save slots; native PES character preview\n",file);
    fputs("mini v147: created player 3D preview, match-local profile and career kickoff\n",file);
    fputs("mini v145: A opens Create Player or saved Player Hub\n",file);
    fputs("mini v144: opt-in native Story model preview with temporary body dimensions\n",file);
    fputs("mini v143: Story profile EXP bar; receipt animates from previous total\n",file);
    fputs("mini v142: Story UI preview; native bench test; Competition autosave\n",file);
    fputs("mini v136: Exhibition; nine-opponent Competition; native fixed-player Become Footballer\n",file);
    fputs("mini v135: compose weather/fixture hooks; COM and native two-controller admission\n",file);
    fputs("mini v134: sparse generated court calls; one PCM voice; live-only; field SFX volume retained\n",file);
    fputs("mini v133: single Match entry; Number of Player popup; 1-2 local players before team selection\n",file);
    fputs("mini v131: continuous textured outer ground; urban horizon; forward goal-kick ball with full native run-up\n",file);
#else
    fputs("FootballNX scene v178 session\n",file);
#endif
    fputs("video v171: boot resolution presets and individual graphics overrides\n",file);
    fputs("review v173: same-frame scene source across celebration camera cuts; native pause volume controls\n",file);
    fputs("menu v146: animated panel, mode cutouts and scene crossfades; Mini Soccer on main menu\n",file);
    fputs("review v145: longer high-level pressure and one native supporting presser\n",file);
    fputs("review v141: off-ball marking independent of the presser; progressive difficulty and goal-side cover\n",file);
    fputs("review v139: all-position COM pressure nomination; unmarked carrier admission; native selector gates and marking restored\n",file);
    fputs("review v131: held-LS directional skills; defensive COM admission and adapted FL26 distance policy\n",file);
    fputs("review v130: native directional skills; complete COM ownership; verified local input routing\n",file);
    fputs("review v126: full-roster preset restore; native settings return ABI; office admission; live drag frame input; mirrored pitch snow\n",file);
    fputs("review v125: reserve-to-bench ordering; bounded first-load Kick Off wait; isolated graphics context lifecycle\n",file);
    fputs("review v124: bench scrolling and carry; atomic preset restore; native set-piece identity mapping\n",file);
    fputs("review v100: random climate; analog scroll; loading popup; consolidated production assets; trophy gain\n",file);
    fputs("review v96: local Login Register Logout; corrected Competition routes; centered pack selection and position badges; ten-minute fixtures with preserved legacy replays and weekly archive; scheduled LIVE badges; measured Old Trafford paint alignment; owned PCM WAVE mixer candidate\n",file);
    fputs("review v95: one-action welcome; centered single-club Manager plan; two-column Match Centre; saved league news; centered footer; possession and restart dot tape\n",file);
    fputs("review v95: sealed pack opening and separate full-aspect player reveal; shared grass wear; uniform Old Trafford/Signal strips; three-tone Etihad; optional BUS8 Manager audio candidate with separate status journal\n",file);
    fputs("review v94: native Master League pages and Game Plan; catalog-bound real squads and portraits; account onboarding; manual club packs; continuous action tape; owned Live audio\n",file);
    fputs("review v94: standalone Cup/League Home Away finals retain leg 2; automatic career return schedules checked; Stamford narrow vertical mowing and worn grass\n",file);
    fputs("review v94 match fixes: valid white rounded banner packets; Home Away Cup final return leg and aggregate trophy winner; quiet custom HCA trophy music on existing native pool\n",file);
    fputs("review v93: Pre-League days 1-3; Match Day days 4-6; Result day 7; phase-aware hub and transfer window; accelerated offline days\n",file);
    fputs("review v92: Online League offline dummy; Master League hub; broadcast scoreboard, tactical pitch, event panels and past-only timeline\n",file);
    fputs("review v91: fifth Online League menu; isolated offline Manager League dummy; scheduled dot broadcasts and full recent replays\n",file);
    fputs("review v90: rounded match banner; smaller competition title; leg-two native aggregate; quieter lossless trophy cue\n",file);
    fputs("review v89: FootballNX27 white-red-blue match banners; current competition label; production Skip helper; custom ceremony music and optional podium sparks\n",file);
    fputs("review v88: reflection-independent Cup metal; controller Skip footer; optional FL26 Cup music on native mixer\n",file);
    fputs("review v87: exact native prop paths; contiguous Cup/podium file list; native result footer held with ceremony\n",file);
    fputs("review v86: custom overview and menu input wait for Cup ceremony; cut/prop loading stages journaled\n",file);
    fputs("review v85: trophy Skip waits for native Start, button release and fresh face/Plus press\n",file);
    fputs("review v84: bounded native trophy loading and terminal diagnostics; v83 added-time plate retained\n",file);
    fputs("review v83: native HOME/AWAY trophy result identities; larger centered FootballNX27 added-time plate\n",file);
    fputs("review v82: FootballNX27 white-blue-red League/Cup scoreboard; adaptive charcoal/white branding\n",file);
    fputs("review v81: both corner helper entries share native-sized bold white HUD rows and sprite spacing\n",file);
    fputs("review v80: deeper Cloudy shade; source-backed Old Trafford; held horizontal Joy-Con corner tactics; v78 skin retained\n",file);
    fputs("review v77: calibrated Serie A cells; independent visible Cloudy drift; Camp Nou upper-stand repair pairing\n",file);
    fputs("weather v75: fixed world-space full-pitch rain/snow; no camera-follow transform updates\n",file);
    fputs("weather v74: small slow Winter snow; thin cold distance haze; slow Cloudy pitch shadows\n",file);
    fputs("review v73: stadium-wide distance mist; bounded thin 3D rain; bottom-corner per-pad tactics panels\n",file);
    fputs("review v72: corner-only restart and native-list guards; owned goal-kick helper; stronger Rainy Day High material mist\n",file);
    fputs("review v71: one right corner column; conditional league added time; Rainy material mist; low shell apron preserved; scoped body palette package\n",file);
    fputs("startup v70: corner opcode guards use bounded RW backing before native RX mapping\n",file);
    fputs("corner v69: native corner presets; per-pad LEFT selector and RIGHT taker; restart-owned command lifetime\n",file);
    fputs("match v67: checked selected-Match rebuild before bench confirmation; career office and live reservations separate\n",file);
    fputs("match v66: fresh prematch edit lifecycle; replay visibility bridge; compact league scoreboards\n",file);
    fputs("match v65: native match-local HOME/AWAY team keys; checked squad publication with refusal stages\n",file);
    fputs("match v62: native host admission and checked squad load; result exit confirmation; kickoff snapshot hold; stadium mowing\n",file);
    fputs("compat hotpaths v44: release clock/TLS trace atomics removed\n",file);
    fputs("compat hotpaths v45: cached native thread IDs; single-pass buffer free lists; native prematch reveal\n",file);
    fputs("compat hotpaths v46: context-local separate blend suppression; diagnostic savings counts\n",file);
    fputs("render stability v47: private overlay vertex state; High uses Standard players\n",file);
    fputs("render audit v48: no compositor pixel probes/error drains in ordinary or pacing builds; native stadium inventory\n",file);
    fputs("render cache v51: core/OES program-binary loads invalidate wrapper uniform locations and values\n",file);
#if PESNX_STADIUM_V2_ENABLED
    fputs("camera policy: STADIUM-V2 screen margin hold v1; smooth native zoom; no ball-centre lock\n",file);
#else
    fputs("camera policy: STADIUM-V2 suspended; native STADIUM retained\n",file);
#endif
#if !PESNX_ENTRANCE_CANARY_ENABLED
#if PES_MINI_SOCCER_EXPERIMENT
    fputs("entrance trace: disabled; Mini Soccer uses separate stock scene, ordinary modes retain installed intro\n",file);
#else
    fputs("entrance trace: disabled; native lifecycle retained; installed CPK selects the intro\n",file);
#endif
#endif
#ifdef NEAR_CAMERA_TRACE
    fputs("near-camera trace v43: CPU/GPU spans; corrected mesh snapshots; core/EXT/OES buffer outcomes; deferred until non-play\n",file);
    fprintf(file,"render control: state_cache=%s (diagnostic boot setting; face PAK unchanged)\n",
            pes_gl_probe_cache_enabled()?"enabled":"bypassed");
#endif
    fclose(file);
  }
#endif
}
#endif
