#ifndef PESNX_MAIN_MENU_LAYOUT_H
#define PESNX_MAIN_MENU_LAYOUT_H
#include <stdint.h>
enum {
  NX_MAIN_MENU_MINI_NATIVE=4,
#if PES_MINI_SOCCER_EXPERIMENT
  NX_MAIN_MENU_COUNT=5,
#else
  NX_MAIN_MENU_COUNT=4,
#endif
  NX_MAIN_MENU_PORTRAIT_COUNT=5,
};
#define NX_MENU_LEFT .039f
#define NX_MENU_TOP .273f
#define NX_MENU_ROW_HEIGHT .075f
#define NX_MENU_ROW_PITCH .091f
#define NX_MENU_WIDTH .192f
/* Native four tile IDs remain stable; virtual tile 4 never indexes native arrays. */
static inline uint32_t nx_menu_visual(uint32_t native) {
#if PES_MINI_SOCCER_EXPERIMENT
  static const uint8_t rows[5]={0,4,1,3,2};
#else
  static const uint8_t rows[4]={0,3,1,2};
#endif
  return native<NX_MAIN_MENU_COUNT ? rows[native] : 0u;
}
static inline uint32_t nx_menu_native(uint32_t visual) {
#if PES_MINI_SOCCER_EXPERIMENT
  static const uint8_t rows[5]={0,2,4,3,1};
#else
  static const uint8_t rows[4]={0,2,3,1};
#endif
  return visual<NX_MAIN_MENU_COUNT ? rows[visual] : 0u;
}
static inline uint32_t nx_menu_portrait(uint32_t visual) {
  static const uint8_t images[5]={0,3,1,2,4};
  return images[nx_menu_native(visual)];
}
static inline uint32_t nx_menu_hit_row(float x,float y) {
  if(x<NX_MENU_LEFT || x>NX_MENU_LEFT+NX_MENU_WIDTH)return UINT32_MAX;
  for(uint32_t i=0;i<NX_MAIN_MENU_COUNT;i++) {
    const float top=NX_MENU_TOP+i*NX_MENU_ROW_PITCH;
    if(y>=top && y<top+NX_MENU_ROW_HEIGHT)return i;
  }
  return UINT32_MAX;
}
#endif
