#ifndef SPARKLIFE_LIGHTS_H
#define SPARKLIFE_LIGHTS_H
#include "pet_core.h"

enum { PET_OUTER = 12, PET_INNER = 6, PET_PIXEL_CENTER = 18, PET_NUM_LEDS = 19 };
typedef struct { uint8_t r, g, b; } PetRgb;
void pet_lights(const PetModel *pet, uint32_t now, PetRgb pixels[PET_NUM_LEDS]);

#endif
