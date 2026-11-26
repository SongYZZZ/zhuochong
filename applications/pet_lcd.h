#ifndef SPARKLIFE_PET_LCD_H
#define SPARKLIFE_PET_LCD_H

#include <stdbool.h>
#include <stdint.h>

enum {
    PET_LCD_WIDTH = 240,
    PET_LCD_EXTERNAL_HEIGHT = 320,
    PET_LCD_ONBOARD_HEIGHT = 240
};

/* Call once before starting the display thread. Returns the selected panel ID. */
uint16_t pet_lcd_init(void);
unsigned pet_lcd_height(void);
void pet_lcd_set_backlight(bool on);
enum { PET_LCD_READY, PET_LCD_RECOVERED, PET_LCD_RETRY };
unsigned pet_lcd_service(bool restart, bool report);
void pet_lcd_test_bars(void);

/* Rows are contiguous, RGB565, and PET_LCD_WIDTH pixels wide. */
void pet_lcd_blit_rows(unsigned first, unsigned rows, const uint16_t *pixels);

#endif
