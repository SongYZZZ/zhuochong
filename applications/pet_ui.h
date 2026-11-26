#ifndef SPARKLIFE_UI_H
#define SPARKLIFE_UI_H
#include "pet_core.h"

#define PET_LCD_SIDE 240
#define PET_LCD_PORTRAIT 320

static inline int pet_menu_row_height(unsigned height)
{
    return height == PET_LCD_PORTRAIT ? 57 : 42;
}

static inline int pet_menu_row_top(unsigned height, unsigned row)
{
    return (height == PET_LCD_PORTRAIT ? 45 : 39) + (int)row * pet_menu_row_height(height);
}

typedef struct {
    PetModel pet;
    uint32_t now;
    uint32_t lux10;
    int16_t temp10, hum10;
    uint16_t proximity;
    uint8_t health, store, hour, minute;
    uint16_t height;
    uint8_t volume;
    bool standby, simulated;
    uint16_t mic_peak;
    int16_t ax, ay, az;
    uint32_t frames, longest_frame, dropped_events;
    uint32_t volume_changed_at;
    uint8_t previous_volume;
    bool volume_overlay;
    uint8_t voice;
} PetDisplay;

typedef void (*PetDrawRows)(int first_y, int rows, const uint16_t *pixels, void *ctx);
void pet_draw(const PetDisplay *display, int y0, int y1, PetDrawRows put, void *ctx);

#endif
