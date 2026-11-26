#ifndef SPARKLIFE_NAILONG_H
#define SPARKLIFE_NAILONG_H

#include <stdbool.h>
#include <stdint.h>

enum { PET_ORIGINAL, PET_NAILONG, PET_CHARACTER_COUNT };
enum { NAILONG_IDLE, NAILONG_LAUGH, NAILONG_WAVE, NAILONG_WALK, NAILONG_PROUD,
       NAILONG_SIT, NAILONG_SURPRISE, NAILONG_DIZZY, NAILONG_ACTION_COUNT };
enum { NAILONG_RANDOM = NAILONG_DIZZY, NAILONG_MENU_COUNT };
enum { NAILONG_STAND_SPRITE, NAILONG_LAUGH_SPRITE, NAILONG_WAVE_SPRITE,
       NAILONG_WALK_SPRITE, NAILONG_PROUD_SPRITE, NAILONG_SIT_SPRITE,
       NAILONG_SURPRISE_SPRITE, NAILONG_BLINK_SPRITE, NAILONG_WALK_OTHER_SPRITE,
       NAILONG_WALK_PASS_SPRITE, NAILONG_WAVE_BLINK_SPRITE, NAILONG_CROUCH_SPRITE,
       NAILONG_SPRITE_COUNT };

typedef struct {
    uint32_t started, next_idle, rng;
    uint8_t action, serial;
} Nailong;

typedef struct {
    uint8_t sprite;
    int8_t x, y, angle, stretch, limb;
    bool mirrored;
} NailongFrame;

void nailong_init(Nailong *pet, uint32_t now);
void nailong_play(Nailong *pet, unsigned action, uint32_t now);
void nailong_random(Nailong *pet, uint32_t now);
bool nailong_tick(Nailong *pet, uint32_t now, bool ambient);
NailongFrame nailong_frame(const Nailong *pet, uint32_t now);

#endif
