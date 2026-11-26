#include "pet_motion.h"
#include <stdbool.h>

static int32_t magnitude(int32_t value) { return value < 0 ? -value : value; }

static int16_t plane(int32_t value)
{
    if (value > -3 && value < 3) return 0;
    if (value > 80) return 80;
    if (value < -80) return -80;
    return (int16_t)value;
}

static int shake_sample(PetMotion *m, const int32_t drive[3], uint32_t now)
{
    enum {
        SWING_MIN_MS = 100, SWING_MAX_MS = 335, MIN_SHAKE_MS = 560,
        SWING_COUNT = 6, SHAKE_COOLDOWN_MS = 900, SWING_FLOOR = 2850, SWING_PEAK = 5100
    };
    if (m->peaks && now - m->last_peak > SWING_MAX_MS)
    {
        m->peaks = 0;
        m->stable_sign = 0;
    }
    if (m->last_shake && now - m->last_shake < SHAKE_COOLDOWN_MS) return 0;

    /* Ignore Z impulses from lifting or setting down. Lock one lateral axis. */
    unsigned axis = m->peaks ? m->axis : magnitude(drive[1]) > magnitude(drive[0]);
    int32_t value = drive[axis];
    unsigned strength = magnitude(value);
    int sign = strength < SWING_FLOOR ? 0 : value > 0 ? 1 : -1;
    if (!sign || (m->peaks && sign == m->sign))
    {
        m->stable_sign = 0;
        return 0;
    }
    if (!m->stable_sign || m->candidate != sign || m->axis != axis)
    {
        m->stable_sign = 1;
        m->strong = strength;
        m->axis = axis;
        m->candidate = sign;
        return 0;
    }

    if (strength > m->strong) m->strong = strength;
    if (m->strong < SWING_PEAK) return 0;
    uint32_t step = now - m->last_peak;
    if (m->peaks && (step < SWING_MIN_MS ||
        (m->peaks > 1 && magnitude((int32_t)step - (int32_t)m->period) > 100)))
        m->peaks = 0;

    if (!m->peaks) m->first_peak = now;
    else m->period = step;
    m->sign = sign;
    m->last_peak = now;
    m->stable_sign = 0;
    if (++m->peaks < SWING_COUNT || now - m->first_peak < MIN_SHAKE_MS) return 0;
    m->last_duration = now - m->first_peak;
    m->last_shake = now;
    m->peaks = 0;
    return 1;
}

int pet_motion_sample(PetMotion *m, int16_t x, int16_t y, int16_t z,
                      int16_t gx, int16_t gy, int16_t gz, uint32_t now,
                      int16_t *lean_x, int16_t *lean_y)
{
    int32_t gyro = magnitude(gx) + magnitude(gy) + magnitude(gz);
    if (!m->seen)
    {
        m->fx = x;
        m->fy = y;
        m->fz = z;
        m->seen = 1;
    }
    const int32_t drive[3] = {x - m->fx, y - m->fy, z - m->fz};
    /*
     * Until a flat, still interval is available, preserve the natural zero.
     * Require consecutive samples so picking up the board during boot cannot
     * make a tilted hold the neutral position.
     */
    if (m->base_count < 24)
    {
        bool flat = magnitude(x) < 1650 && magnitude(y) < 1650 &&
                    magnitude(magnitude(z) - 16384) < 4300;
        bool still = gyro < 1650 && magnitude(drive[0]) < 720 &&
                    magnitude(drive[1]) < 720 && magnitude(drive[2]) < 720;
        if (flat && still)
        {
            m->xs += x;
            m->ys += y;
            if (++m->base_count == 24)
            {
                m->x0 = m->xs / 24;
                m->y0 = m->ys / 24;
            }
        }
        else
        {
            m->base_count = 0;
            m->xs = m->ys = 0;
        }
    }
    m->fx += drive[0] / 4;
    m->fy += drive[1] / 4;
    m->fz += drive[2] / 5;
    /* Tilt follows gravity continuously. The shake detector uses alternating dynamic acceleration. */
    *lean_x = plane(-(m->fy - m->y0) / 160);
    *lean_y = plane(-(m->fx - m->x0) / 160);
    return shake_sample(m, drive, now);
}
