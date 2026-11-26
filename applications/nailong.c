#include "nailong.h"
#include "frog_laugh_asset.h"

enum { FRAME_MS = 110 };

#define KEY(sprite, x, y, angle, stretch, limb) {NAILONG_##sprite##_SPRITE, x, y, angle, stretch, limb, false}

static const NailongFrame laugh[] = {
    KEY(LAUGH, 0, 0, -4, -3, 0), KEY(LAUGH, 1, 1, -7, -6, 0),
    KEY(LAUGH, 2, -4, -11, 5, 0), KEY(LAUGH, 3, 2, -9, -5, 0),
    KEY(LAUGH, 3, -6, -12, 8, 0), KEY(LAUGH, 2, 1, -10, -5, 0),
    KEY(LAUGH, 3, -5, -12, 8, 0), KEY(LAUGH, 2, 1, -9, -4, 0),
    KEY(LAUGH, 0, -4, -9, 4, 0), KEY(LAUGH, 1, 1, -7, -4, 0),
    KEY(LAUGH, 0, -2, -6, 3, 0), KEY(STAND, 0, 0, -3, 1, 0),
};
static const NailongFrame wave[] = {
    KEY(STAND, 0, 0, 0, 0, 0), KEY(WAVE, 0, 0, 2, 1, -4),
    KEY(WAVE, 0, -2, 0, 1, 7), KEY(WAVE_BLINK, 1, -1, -2, 0, -5),
    KEY(WAVE, 0, -2, 0, 1, 9), KEY(WAVE, 0, 0, 2, -1, -4),
};
static const NailongFrame walk[] = {
    KEY(WALK, 0, 0, 3, 1, 0), KEY(WALK, 0, -2, 1, 1, 0),
    KEY(WALK_PASS, 0, 0, 0, -2, 0), KEY(WALK_OTHER, 0, 0, -2, 1, 0),
    KEY(WALK_OTHER, 0, -2, -1, 1, 0), KEY(WALK_PASS, 0, 0, 0, -2, 0),
};
static const NailongFrame proud[] = {
    KEY(STAND, 0, 0, 0, -2, 0), KEY(PROUD, 0, -1, -3, 3, 0),
    KEY(PROUD, 0, -2, -5, 6, 0),
};
static const NailongFrame sit[] = {
    KEY(STAND, 0, 0, 0, 0, 0), KEY(CROUCH, 0, 0, 1, -3, 0),
    KEY(SIT, 0, 0, 2, 7, 0), KEY(SIT, 0, 0, 1, -2, 0),
    KEY(SIT, 0, 0, 0, 0, 0),
};
static const NailongFrame surprise[] = {
    KEY(STAND, 0, 0, 0, 0, 0), KEY(SURPRISE, 6, -4, -10, 6, 0),
    KEY(SURPRISE, 5, 0, -7, -4, 0), KEY(SURPRISE, 2, 0, -4, 0, 0),
};
static const NailongFrame dizzy[] = {
    KEY(SURPRISE, -5, -4, 10, 0, 0), KEY(SURPRISE, 4, 1, -9, 0, 0),
    KEY(BLINK, -2, 3, 5, -6, 0), KEY(SIT, 2, 0, -3, 0, 0),
};

typedef struct {
    const NailongFrame *frames;
    unsigned count, duration;
} Clip;

#define CLIP(frames, duration) {frames, sizeof(frames) / sizeof(frames[0]), duration}

static const Clip clips[NAILONG_ACTION_COUNT] = {
    {0, 0, 0}, CLIP(laugh, FROG_LAUGH_MS), CLIP(wave, 1320), CLIP(walk, 1980),
    CLIP(proud, 1540), CLIP(sit, 2420), CLIP(surprise, 990), CLIP(dizzy, 1320),
};

static uint32_t random_next(Nailong *pet)
{
    pet->rng = pet->rng * 1664525u + 1013904223u;
    return pet->rng;
}

void nailong_init(Nailong *pet, uint32_t now)
{
    *pet = (Nailong){now, now + 12000u, now ^ 0x316db2a9u, NAILONG_IDLE, 0};
}

void nailong_play(Nailong *pet, unsigned action, uint32_t now)
{
    if (action >= NAILONG_ACTION_COUNT) return;
    pet->action = action;
    pet->started = now;
    ++pet->serial;
    pet->next_idle = now + clips[action].duration + 12000u + (random_next(pet) >> 16) % 9000u;
}

void nailong_random(Nailong *pet, uint32_t now)
{
    nailong_play(pet, NAILONG_LAUGH + (random_next(pet) >> 16) % 6u, now);
}

bool nailong_tick(Nailong *pet, uint32_t now, bool ambient)
{
    if (pet->action != NAILONG_IDLE)
    {
        if (now - pet->started < clips[pet->action].duration) return false;
        pet->action = NAILONG_IDLE;
        return true;
    }
    if (!ambient || (int32_t)(now - pet->next_idle) < 0) return false;
    nailong_random(pet, now);
    return true;
}

NailongFrame nailong_frame(const Nailong *pet, uint32_t now)
{
    const Clip *clip = &clips[pet->action];
    uint32_t age = now - pet->started;
    if (!clip->count || age >= clip->duration)
    {
        static const int8_t breathing[] = {0, 1, 2, 3, 3, 2, 1, 0, -1, -1};
        unsigned frame = now / FRAME_MS;
        unsigned sprite = frame % 34u == 12 ? NAILONG_BLINK_SPRITE : NAILONG_STAND_SPRITE;
        return (NailongFrame){sprite, 0, 0, 0, breathing[frame % 10u], 0, false};
    }

    unsigned step = age / FRAME_MS;
    if (pet->action == NAILONG_LAUGH && step >= clip->count - 1)
        step = age >= clip->duration - FRAME_MS * 2u ? clip->count - 1 : 3u + step % 5u;
    else if (pet->action == NAILONG_WAVE && step >= clip->count)
        step = 2 + step % 4;
    else if (pet->action == NAILONG_WALK || pet->action == NAILONG_DIZZY)
        step %= clip->count;
    else if (pet->action == NAILONG_SIT && age >= clip->duration - 3u * FRAME_MS)
        step = (clip->duration - age - 1) / FRAME_MS;
    else if (step >= clip->count)
        step = clip->count - 1;

    NailongFrame frame = clip->frames[step];
    if (pet->action == NAILONG_WALK)
    {
        /* The source poses face left. Mirror the return leg only. */
        int progress = (int)(age / 24u);
        frame.x = progress < 41 ? (int8_t)(41 - 2 * progress) : (int8_t)(-123 + 2 * progress);
        frame.mirrored = progress >= 41;
    }
    return frame;
}
