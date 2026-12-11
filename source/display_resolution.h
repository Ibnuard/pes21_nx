#ifndef PES_DISPLAY_RESOLUTION_H
#define PES_DISPLAY_RESOLUTION_H

#define PES_DISPLAY_WIDTH 1280
#define PES_DISPLAY_HEIGHT 720

typedef enum {
  DISPLAY_LOW,
  DISPLAY_STANDARD,
  DISPLAY_HIGH,
  DISPLAY_RESOLUTION_COUNT
} DisplayResolution;

static inline int display_resolution_height(unsigned choice) {
  switch (choice) {
    case DISPLAY_LOW: return 540;
    case DISPLAY_HIGH: return 1080;
    default: return PES_DISPLAY_HEIGHT;
  }
}

static inline int display_resolution_width(unsigned choice) {
  return display_resolution_height(choice) * 16 / 9;
}

#endif
