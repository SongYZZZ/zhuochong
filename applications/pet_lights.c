#include "pet_lights.h"
#include <stdlib.h>

/* SK6805 chain: outer ring 0–11 clockwise from the top,
   inner ring 12–17, center 18. Individual brightness capped below 1/3 full duty. */
static const PetRgb mint = {21, 70, 52}, ice = {18, 51, 83}, gold = {85, 49, 10};
static const PetRgb rose = {78, 21, 34}, plum = {48, 17, 72}, red = {81, 12, 8};
static const PetRgb indigo = {8, 13, 42}, pearl = {59, 66, 60}, dark = {0, 0, 0};
static const PetRgb keys[] = {{13, 75, 48}, {85, 54, 14}, {81, 18, 33}, {42, 22, 84}};

static PetRgb bright(PetRgb color, unsigned intensity)
{
    if (intensity > 100) intensity = 100;
    return (PetRgb){color.r * intensity / 100, color.g * intensity / 100, color.b * intensity / 100};
}

static PetRgb crossfade(PetRgb a, PetRgb b, unsigned w)
{
    unsigned v = 100 - w;
    return (PetRgb){(a.r * v + b.r * w) / 100, (a.g * v + b.g * w) / 100,
                    (a.b * v + b.b * w) / 100};
}

static unsigned triangle(uint32_t time, unsigned period)
{
    unsigned phase = (time % period) * 200u / period;
    return phase < 100u ? phase : 200u - phase;
}

static unsigned trail(unsigned i, unsigned lead, unsigned n, bool reverse)
{
    const unsigned tail[] = {99, 62, 39, 18};
    unsigned gap = reverse ? (i + n - lead) % n : (lead + n - i) % n;
    return gap < sizeof(tail) / sizeof(tail[0]) ? tail[gap] : 8;
}

static unsigned direction(int x, int y)
{
    if (abs(x) * 2 < abs(y)) return y > 0 ? 6 : 0;
    if (abs(y) * 2 < abs(x)) return x > 0 ? 3 : 9;
    if (x >= 0) return y >= 0 ? 4 : 1;
    return y >= 0 ? 7 : 10;
}

static void spill(PetRgb led[], PetRgb col, unsigned a, unsigned b, unsigned c)
{
    for (unsigned i = 0; i < PET_OUTER; ++i) led[i] = bright(col, a);
    for (unsigned i = PET_OUTER; i < PET_PIXEL_CENTER; ++i) led[i] = bright(col, b);
    led[PET_PIXEL_CENTER] = bright(col, c);
}

static void arcade(const PetModel *p, uint32_t now, PetRgb led[])
{
    const PetGame *g = &p->game;
    unsigned flow = triangle(now, 1000);
    if (p->page == PET_REACTION)
    {
        if (g->state == PET_GAME_INPUT) spill(led, mint, 100, 91, 100);
        else if (g->state == PET_GAME_MISS) spill(led, red, 54, 30, 87);
        else if (g->state == PET_GAME_SHOW) spill(led, gold, 15 + flow / 4, 49, 55);
        else if (g->state == PET_GAME_DONE) spill(led, mint, 47, 65, 90);
        else spill(led, plum, 9, 16, 45);
        return;
    }
    if (p->page == PET_MEMORY)
    {
        if (g->state == PET_GAME_MISS) { spill(led, red, 40, 24, 75); return; }
        if (g->state == PET_GAME_DONE) { spill(led, mint, 70, 80, 100); return; }
        if (g->flash_key < PET_KEY_COUNT)
        {
            unsigned axis = g->flash_key * 3;
            PetRgb tone = keys[g->flash_key];
            spill(led, tone, 9, 16, 79);
            led[(axis + PET_OUTER - 1) % PET_OUTER] = bright(tone, 60);
            led[axis] = tone;
            led[(axis + 1) % PET_OUTER] = bright(tone, 60);
            led[PET_OUTER + g->flash_key * PET_INNER / PET_KEY_COUNT] = bright(tone, 80);
        }
        else
        {
            spill(led, indigo, 14, 22, 42);
            for (unsigned i = 0; i < g->index; ++i) led[i] = bright(mint, 47);
        }
        return;
    }
    if (g->state == PET_GAME_DONE) { spill(led, gold, 50 + flow / 2, 67, 95); return; }
    spill(led, ice, 12, 22, 41);
    unsigned bounty = (g->coins & 1u ? 3 : 0) + (g->coins & 2u ? 3 : 0);
    for (unsigned i = 0; i < bounty; ++i) led[PET_OUTER + i] = bright(gold, 77);
    if (abs(p->lean_x) + abs(p->lean_y) >= 8)
    {
        unsigned i = direction(p->lean_x, p->lean_y);
        led[(i + PET_OUTER - 1) % PET_OUTER] = bright(mint, 52);
        led[i] = pearl;
        led[(i + 1) % PET_OUTER] = bright(mint, 52);
    }
    if (p->mood == PET_HAPPY && now - p->since < 750)
        led[PET_PIXEL_CENTER] = bright(gold, 65 + flow / 3);
}

static void room(const PetModel *p, uint32_t now, PetRgb led[])
{
    uint32_t phase = p->duration ? now - p->since : now;
    unsigned calm = triangle(now, 2400), pulse = triangle(phase, 580);
    unsigned lead = (now / 98u) % PET_OUTER;
    switch (p->mood)
    {
    case PET_SLEEP:
        spill(led, indigo, 3, 11, 16 + calm / 6);
        led[lead] = bright(ice, 17);
        led[(lead + 4) % PET_OUTER] = bright(plum, 13);
        break;
    case PET_EAT:
    {
        /* A visible low-brightness pulse travels from the center to the two rings. */
        unsigned center = phase < 190 ? 100 - phase * 70 / 190 : 12;
        unsigned inner = phase >= 115 && phase < 480 ? 60 + triangle(phase - 115, 365) * 2 / 5 : 0;
        unsigned outer = phase >= 310 && phase < 970 ? 35 + triangle(phase - 310, 660) / 2 : 0;
        spill(led, gold, outer / 5, inner / 3, center);
        if (inner)
        {
            unsigned at = (phase - 115) / 48 % PET_INNER;
            led[PET_OUTER + at] = bright(gold, inner);
            led[PET_OUTER + (at + 3) % PET_INNER] = bright(rose, inner);
        }
        if (outer)
        {
            unsigned at = (phase - 310) / 47 % PET_OUTER;
            for (unsigned i = 0; i < PET_OUTER; ++i)
                led[i] = bright(gold, outer * (trail(i, at, PET_OUTER, false) +
                                               trail(i, (at + 6) % PET_OUTER, PET_OUTER, false)) / 110);
        }
        break;
    }
    case PET_HAPPY: case PET_CURIOUS: case PET_SHY:
        for (unsigned i = 0; i < PET_OUTER; ++i)
        {
            unsigned mix = triangle(now + i * 94u, 1100);
            PetRgb from = p->mood == PET_SHY ? rose : mint;
            led[i] = bright(crossfade(from, p->mood == PET_CURIOUS ? ice : gold, mix),
                            22 + trail(i, lead, PET_OUTER, false) * 3 / 4);
        }
        for (unsigned i = 0; i < PET_INNER; ++i)
            led[PET_OUTER + i] = bright(p->mood == PET_CURIOUS ? ice : rose,
                                        24 + triangle(now + 135u * i, 1050) / 2);
        led[PET_PIXEL_CENTER] = bright(p->mood == PET_SHY ? rose : gold, 58 + pulse / 3);
        break;
    case PET_DIZZY:
        for (unsigned i = 0; i < PET_OUTER; ++i)
            led[i] = bright(plum, trail(i, phase / 76 % PET_OUTER, PET_OUTER, false));
        for (unsigned i = 0; i < PET_INNER; ++i)
            led[PET_OUTER + i] = bright(ice, trail(i, phase / 88 % PET_INNER, PET_INNER, true));
        led[PET_PIXEL_CENTER] = bright(pearl, 26 + pulse / 2);
        break;
    case PET_ANGRY:
        spill(led, red, 31 + triangle(phase, 890) / 2, 51, 30 + pulse * 2 / 3);
        break;
    case PET_SURPRISE:
    {
        unsigned ring = phase / 115 % 7;
        spill(led, pearl, ring >= 2 ? 72 - 11 * (ring - 2) : 8,
              ring == 1 ? 84 : 16, ring == 0 ? 100 : 33);
        break;
    }
    case PET_HOT: case PET_COLD: case PET_DAMP: case PET_DRY: case PET_BRIGHT:
    {
        PetRgb col = p->mood == PET_HOT ? red : p->mood == PET_DRY ? gold :
                     p->mood == PET_DAMP ? plum : p->mood == PET_BRIGHT ? pearl : ice;
        unsigned power = p->mood == PET_BRIGHT ? 39 : 70;
        for (unsigned i = 0; i < PET_OUTER; ++i)
            led[i] = bright(col, power / 4 + power * trail(i, lead, PET_OUTER, p->mood == PET_COLD) / 140);
        for (unsigned i = PET_OUTER; i < PET_PIXEL_CENTER; ++i)
            led[i] = bright(p->mood == PET_HOT ? gold : col, 23 + calm / 3);
        led[PET_PIXEL_CENTER] = bright(col, power);
        break;
    }
    default:
        spill(led, mint, 13 + calm / 4, 8, 23 + calm / 3);
        for (unsigned i = 0; i < p->profile.value[PET_ENERGY] * PET_INNER / 100; ++i)
            led[PET_OUTER + i] = bright(ice, 34);
        led[lead] = bright(mint, 63);
        if (abs(p->lean_x) + abs(p->lean_y) > 14)
            led[direction(p->lean_x, p->lean_y)] = bright(pearl, 58);
        break;
    }
}

static void spell(unsigned element, uint32_t age, PetRgb led[])
{
    unsigned head = age / 60 % PET_OUTER;
    switch (element)
    {
    case PET_ELEMENT_FIRE:
        spill(led, dark, 0, 0, 0);
        led[PET_PIXEL_CENTER] = bright(gold, 85 - age / 16);
        for (unsigned i = 0; i < PET_INNER; ++i)
            led[PET_OUTER + i] = bright(gold, trail(i, head % PET_INNER, PET_INNER, false));
        for (unsigned i = 0; i < PET_OUTER; ++i)
            led[i] = bright(red, trail(i, head, PET_OUTER, false));
        break;
    case PET_ELEMENT_WATER:
        spill(led, ice, 4, 8, 42);
        led[head] = ice;
        led[(head + 11) % PET_OUTER] = bright(ice, 60);
        led[(head + 6) % PET_OUTER] = mint;
        led[PET_OUTER + head % PET_INNER] = bright(mint, 66);
        break;
    case PET_ELEMENT_THUNDER:
    {
        unsigned beat = age % 355;
        spill(led, plum, 0, 10, beat < 85 ? 92 : 14);
        if (beat < 85)
        {
            led[(age / 355 * 5) % PET_OUTER] = gold;
            led[PET_OUTER + (age / 355) % PET_INNER] = pearl;
        }
        break;
    }
    case PET_ELEMENT_ICE:
        spill(led, ice, 0, 11, 57);
        for (unsigned i = 0; i < 6; ++i)
            if (age >= 135 * i) led[i * 2] = bright(ice, 56 + triangle(age - 135 * i, 430) / 3);
        break;
    default:
        spill(led, dark, 0, 0, 0);
        break;
    }
}

static void meal(unsigned dish, uint32_t age, PetRgb led[])
{
    static const PetRgb flavors[PET_DISH_COUNT] = {
        {78, 21, 41}, {85, 49, 10}, {16, 76, 40}, {81, 12, 8}, {31, 47, 85}
    };
    if (dish >= PET_DISH_COUNT) { spill(led, dark, 0, 0, 0); return; }
    PetRgb tone = flavors[dish];
    unsigned step = age / 110;
    spill(led, tone, 0, 0, 43 + triangle(age, 320) / 2);
    if (step >= 1)
    {
        led[PET_OUTER + step % PET_INNER] = bright(tone, 83);
        led[PET_OUTER + (step + 3) % PET_INNER] = bright(tone, 55);
    }
    if (step >= 3)
    {
        led[step % PET_OUTER] = bright(tone, 66);
        led[(step + 6) % PET_OUTER] = bright(tone, 45);
    }
}

static void challenge(const PetModel *p, uint32_t age, PetRgb led[])
{
    const PetGame *g = &p->game;
    if (g->state == PET_GAME_READY) { spill(led, dark, 0, 0, 0); return; }
    if (g->state == PET_GAME_DONE) { spill(led, mint, 25, 49, 87); return; }
    if (g->state == PET_GAME_MISS) { spill(led, red, 22, 34, 74); return; }

    if (p->page == PET_EXPRESSION)
    {
        static const PetRgb prompts[PET_EXPRESSION_COUNT] = {
            {48, 17, 72}, {18, 51, 83}, {85, 49, 10}, {59, 66, 60}
        };
        if (g->state == PET_GAME_SHOW)
        {
            spill(led, g->flash_key == g->target ? mint : gold, 14, 35, 80);
            return;
        }
        PetRgb tone = prompts[g->target % PET_EXPRESSION_COUNT];
        spill(led, tone, 0, 0, age < 200 ? 73 : 32);
        led[(g->target * 3) % PET_OUTER] = bright(tone, 60);
        for (unsigned i = 0; i < g->result && i < PET_INNER; ++i) led[PET_OUTER + i] = bright(mint, 64);
        return;
    }
    if (p->page == PET_CATCH)
    {
        static const uint8_t targets[PET_CATCH_LANES] = {10, 11, 0, 1, 2};
        static const uint8_t baskets[PET_CATCH_LANES] = {9, 8, 6, 4, 3};
        PetRgb center = age < 420 && p->feedback == PET_FX_WARN ? red :
                        age < 420 && p->feedback == PET_FX_GOOD ? gold : ice;
        spill(led, center, 0, 0, 50);
        led[targets[g->target % PET_CATCH_LANES]] = rose;
        led[baskets[g->lane % PET_CATCH_LANES]] = mint;
        for (unsigned i = 0; i < g->lives && i < PET_INNER; ++i) led[PET_OUTER + i] = bright(gold, 67);
        return;
    }
    bool stable = abs(g->x) <= 24;
    PetRgb tone = stable ? mint : abs(g->x) > 78 ? red : gold;
    spill(led, tone, 0, 0, 76);
    led[stable ? 0 : g->x < 0 ? 9 : 3] = bright(tone, 83);
    for (unsigned i = 0; i < g->result * PET_INNER / PET_BALANCE_MS && i < PET_INNER; ++i)
        led[PET_OUTER + i] = bright(mint, 62);
}

void pet_lights(const PetModel *p, uint32_t now, PetRgb pixels[PET_NUM_LEDS])
{
    if (p->character == PET_NAILONG)
    {
        spill(pixels, dark, 0, 0, 0);
        return;
    }
    bool game = p->page >= PET_MAZE && p->page <= PET_REACTION;
    bool active_challenge = p->page == PET_BALANCE || p->page == PET_EXPRESSION || p->page == PET_CATCH;
    bool show = p->page == PET_MAGIC || p->page == PET_RESTAURANT;
    uint32_t age = now - p->since;
    unsigned left = age < p->duration ? p->duration - age : 0;
    unsigned cap = game || active_challenge ? 42 : 45;
    if (game) arcade(p, now, pixels);
    else if (active_challenge) challenge(p, age, pixels);
    else if (show && left && p->game.state == PET_GAME_SHOW)
    {
        if (p->page == PET_MAGIC) spell(p->game.flash_key, age, pixels);
        else meal(p->game.flash_key, age, pixels);
    }
    else if (left && (p->page == PET_HOME || p->page == PET_DEMO)) room(p, now, pixels);
    else
    {
        spill(pixels, dark, 0, 0, 0);
        return;
    }

    /* The response stands out against the unlit desktop. Keep the peak below 40/255. */
    if (!game && !active_challenge && left < 250) cap = cap * left / 250;
    for (unsigned i = 0; i < PET_NUM_LEDS; ++i) pixels[i] = bright(pixels[i], cap);
}
