#ifndef SPARKLIFE_NAILONG_ASSETS_H
#define SPARKLIFE_NAILONG_ASSETS_H

#include "nailong.h"

enum { NAILONG_WIDTH = 112, NAILONG_HEIGHT = 156 };

typedef struct {
    const uint8_t *indices;
    const uint16_t *rows;
    const uint8_t *left;
    const uint16_t *colors;
    const uint8_t *alpha;
} NailongSprite;

extern const NailongSprite nailong_sprites[NAILONG_SPRITE_COUNT];

#endif
