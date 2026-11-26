#ifndef SPARKLIFE_MOTION_H
#define SPARKLIFE_MOTION_H

#include <stdint.h>

typedef struct {
    int32_t x0, y0, xs, ys, fx, fy, fz;
    uint32_t first_peak, last_peak, last_shake, period, strong, last_duration;
    int8_t sign, candidate;
    uint8_t base_count, seen, axis, peaks, stable_sign;
} PetMotion;

int pet_motion_sample(PetMotion *motion, int16_t x, int16_t y, int16_t z,
                      int16_t gx, int16_t gy, int16_t gz, uint32_t now,
                      int16_t *lean_x, int16_t *lean_y);
#endif
