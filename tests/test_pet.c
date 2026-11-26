#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "pet_core.h"
#include "pet_motion.h"
#include "pet_lights.h"
#include "pet_record.h"
#include "frog_laugh_asset.h"

static PetModel make_pet(uint32_t now)
{
    PetProfile saved;
    PetModel p;
    pet_defaults(&saved);
    pet_init(&p, &saved, now);
    return p;
}

static unsigned event(PetModel *p, uint32_t t, unsigned kind, int a, int b)
{
    PetEvent e = {t, (int16_t)a, (int16_t)b, (uint8_t)kind};
    return pet_handle(p, e, t);
}

static void startup_and_controls(void)
{
    PetModel p = make_pet(20);
    assert(p.page == PET_HOME && p.mood == PET_CALM);
    assert(event(&p, 29, PET_KEY, PET_LEFT, 0) & PET_UPDATE_SAVE);
    assert(p.mood == PET_EAT && p.profile.value[PET_FOOD] == 87);
    event(&p, 30, PET_KEY, PET_UP, 0);
    assert(p.profile.interactions == 2);
    event(&p, 31, PET_KEY, PET_DOWN, 0);
    assert(p.page == PET_STATUS);
    event(&p, 33, PET_KEY, PET_RIGHT, 0);
    assert(p.page == PET_MENU);
    for (int i = PET_MAZE; i <= PET_REACTION; ++i)
    {
        event(&p, 40, PET_OPEN, i, 0);
        assert(p.page == i);
        event(&p, 50, PET_BACK, 0, 0);
        assert(p.page == PET_MENU);
    }
    uint32_t n = p.profile.interactions;
    event(&p, 60, PET_OPEN, PET_DEMO, 0);
    for (int i = PET_CALM; i < PET_DRY; ++i) event(&p, 70 + i, PET_KEY, PET_DOWN, 0);
    assert(p.mood == PET_DRY && p.profile.interactions == n);
    puts("PASS instant home, keys, unrestricted features and isolated action demo");
}

static void pet_room_menu(void)
{
    static const uint8_t pages[] = {PET_RESTAURANT, PET_MAGIC, PET_WARDROBE,
        PET_SCENES, PET_STATUS, PET_DEMO, PET_VOICE, PET_SELECT};
    const PetMenu *menu = pet_menu_for(PET_ORIGINAL);
    assert(menu->count == sizeof(pages) && menu->columns == 2);
    assert(memcmp(menu->pages, pages, sizeof(pages)) == 0);
    PetModel p = make_pet(0);
    uint32_t now = 100;
    event(&p, now++, PET_OPEN, PET_MENU, 0);
    for (unsigned index = 0; index < menu->count; ++index)
    {
        assert(p.menu == index);
        event(&p, now++, PET_CONFIRM, 0, 0);
        assert(p.page == pages[index]);
        if (p.page == PET_STATUS)
            event(&p, now++, PET_CONFIRM, 0, 0);
        else if (p.page != PET_MENU)
            event(&p, now++, PET_BACK, 0, 0);
        assert(p.page == PET_MENU);
        event(&p, now++, PET_KEY, PET_DOWN, 0);
    }
    assert(p.menu == 0 && p.profile.style == PET_AUTO && p.profile.quiet == 0);
    event(&p, now++, PET_MENU_SHORTCUT, 9, 0);
    assert(p.page == PET_MENU && p.menu == 0);
    event(&p, now++, PET_OPEN, PET_WARDROBE, 0);
    event(&p, now++, PET_KEY, PET_UP, 0);
    assert(p.appearance == PET_WEAR_HEADPHONES);
    event(&p, now++, PET_KEY, PET_DOWN, 0);
    event(&p, now++, PET_KEY, PET_DOWN, 0);
    assert(p.appearance == PET_WEAR_HAT);
    event(&p, now++, PET_CONFIRM, 0, 0);
    event(&p, now++, PET_OPEN, PET_SCENES, 0);
    event(&p, now++, PET_KEY, PET_DOWN, 0);
    assert(p.appearance == PET_WEAR_HAT && p.scene == PET_SCENE_GARDEN);
    event(&p, now++, PET_KEY, PET_LEFT, 0);
    assert(p.page == PET_MENU && p.scene == PET_SCENE_GARDEN);
    puts("PASS pet-only menu, clothing preview, room selection and legacy save fields");
}

static void remote_menu_navigation(void)
{
    const PetMenu *menu = pet_menu_for(PET_ORIGINAL);
    PetModel p = make_pet(0);
    uint32_t now = 100;
    event(&p, now++, PET_NAVIGATE, PET_LEFT, 0);
    assert(p.page == PET_MENU && p.menu == 0);
    event(&p, now++, PET_NAVIGATE, PET_UP, 0);
    event(&p, now++, PET_NAVIGATE, PET_LEFT, 0);
    assert(p.page == PET_MENU && p.menu == 0);
    event(&p, now++, PET_NAVIGATE, PET_RIGHT, 0);
    assert(p.page == PET_MENU && p.menu == 1);
    event(&p, now++, PET_NAVIGATE, PET_RIGHT, 0);
    assert(p.menu == 1);
    event(&p, now++, PET_NAVIGATE, PET_DOWN, 0);
    assert(p.menu == 3);
    event(&p, now++, PET_NAVIGATE, PET_LEFT, 0);
    assert(p.menu == 2);
    event(&p, now++, PET_CONFIRM, 0, 0);
    assert(p.page == PET_WARDROBE);
    event(&p, now++, PET_NAVIGATE, PET_RIGHT, 0);
    assert(p.page == PET_WARDROBE && p.appearance == PET_WEAR_HAT);
    event(&p, now++, PET_NAVIGATE, PET_LEFT, 0);
    assert(p.page == PET_WARDROBE && p.appearance == PET_WEAR_NONE);
    event(&p, now++, PET_BACK, 0, 0);
    assert(p.page == PET_MENU);
    for (unsigned digit = 1; digit <= menu->count; ++digit)
    {
        event(&p, now++, PET_OPEN, PET_MENU, 0);
        event(&p, now++, PET_MENU_SHORTCUT, digit, 0);
        assert(p.page == menu->pages[digit - 1]);
    }
    assert(p.profile.style == PET_AUTO && p.profile.quiet == 0);
    event(&p, now++, PET_BACK, 0, 0);
    assert(p.page == PET_MENU && p.menu == 7);
    event(&p, now++, PET_NAVIGATE, PET_LEFT, 0);
    assert(p.menu == 6);
    event(&p, now++, PET_CONFIRM, 0, 0);
    assert(p.page == PET_VOICE);
    event(&p, now++, PET_BACK, 0, 0);
    event(&p, now++, PET_BACK, 0, 0);
    assert(p.page == PET_HOME);
    event(&p, now++, PET_MENU_SHORTCUT, 5, 0);
    assert(p.page == PET_STATUS);
    event(&p, now++, PET_MENU_SHORTCUT, 3, 0);
    assert(p.page == PET_WARDROBE);
    puts("PASS remote grid edges, OK, return and sequential shortcuts");
}

static void nailong_mode(void)
{
    PetModel p = make_pet(0);
    PetProfile original = p.profile;
    assert(p.character == PET_ORIGINAL);
    event(&p, 100, PET_OPEN, PET_MENU, 0);
    assert(!event(&p, 100, PET_OPEN, PET_NAILONG_PARK, 0));
    event(&p, 100, PET_MENU_SHORTCUT, 8, 0);
    assert(p.page == PET_SELECT && p.selection == PET_ORIGINAL);
    event(&p, 101, PET_NAVIGATE, PET_RIGHT, 0);
    event(&p, 102, PET_CONFIRM, 0, 0);
    assert(p.page == PET_HOME && p.character == PET_NAILONG && p.nailong.action == NAILONG_WAVE);
    assert(nailong_frame(&p.nailong, 322).sprite == NAILONG_WAVE_SPRITE);
    assert(pet_tick(&p, 1500, 18) & PET_UPDATE_VIEW);
    assert(p.nailong.action == NAILONG_IDLE);
    event(&p, 1501, PET_MOVE, -70, 42);
    assert(p.lean_x == -70 && p.lean_y == 42 && p.nailong.action == NAILONG_IDLE);
    event(&p, 1501, PET_KEY, PET_LEFT, 0);
    assert(p.nailong.action == NAILONG_LAUGH);
    unsigned first_laugh = p.nailong.serial;
    event(&p, 1501, PET_KEY, PET_LEFT, 0);
    assert(p.nailong.action == NAILONG_LAUGH && p.nailong.serial != first_laugh);
    event(&p, 1502, PET_SHAKE, 0, 0);
    assert(p.nailong.action == NAILONG_DIZZY);
    event(&p, 1503, PET_NAVIGATE, PET_DOWN, 0);
    assert(p.page == PET_NAILONG_PARK);
    for (unsigned i = 1; i < NAILONG_MENU_COUNT; ++i)
    {
        event(&p, 1600 + i, PET_MENU_SHORTCUT, i, 0);
        assert(p.page == PET_NAILONG_STAGE);
        if (i != NAILONG_RANDOM) assert(p.nailong.action == i);
        else assert(p.nailong.action >= NAILONG_LAUGH && p.nailong.action <= NAILONG_SURPRISE);
        if (i == NAILONG_LAUGH)
        {
            unsigned serial = p.nailong.serial;
            event(&p, 1601, PET_CONFIRM, 0, 0);
            assert(p.nailong.action == NAILONG_LAUGH && p.nailong.serial != serial);
        }
        event(&p, 1700 + i, PET_BACK, 0, 0);
        assert(p.page == PET_NAILONG_PARK && p.selection == i - 1);
    }
    event(&p, 1800, PET_BACK, 0, 0);
    const PetMenu *frog = pet_menu_for(PET_NAILONG);
    assert(p.page == PET_MENU && frog->count == 3 && frog->columns == 1);
    assert(frog->pages[0] == PET_NAILONG_PARK && frog->pages[1] == PET_VOICE && frog->pages[2] == PET_SELECT);
    assert(!event(&p, 1801, PET_OPEN, PET_RESTAURANT, 0));
    assert(!event(&p, 1801, PET_OPEN, PET_MAGIC, 0));
    assert(!event(&p, 1801, PET_OPEN, PET_WARDROBE, 0));
    assert(!event(&p, 1801, PET_MENU_SHORTCUT, 5, 0));
    event(&p, 1801, PET_NAVIGATE, PET_DOWN, 0);
    assert(p.menu == 1);
    event(&p, 1801, PET_CONFIRM, 0, 0);
    assert(p.page == PET_VOICE);
    event(&p, 1802, PET_ENV, 20, PET_HOT);
    event(&p, 1803, PET_OPEN, PET_HOME, 0);
    pet_tick(&p, 4500, 18);
    uint32_t next = p.nailong.next_idle;
    assert(pet_tick(&p, next, 18) & PET_UPDATE_VIEW);
    assert(p.nailong.action >= NAILONG_LAUGH && p.nailong.action <= NAILONG_SURPRISE);
    event(&p, next + 1, PET_MENU_SHORTCUT, 3, 0);
    event(&p, next + 2, PET_NAVIGATE, PET_UP, 0);
    event(&p, next + 3, PET_CONFIRM, 0, 0);
    assert(p.character == PET_ORIGINAL && p.menu == 0);
    assert(memcmp(&p.profile, &original, sizeof(original)) == 0);
    event(&p, next + 4, PET_MENU_SHORTCUT, 1, 0);
    assert(p.page == PET_RESTAURANT);

    Nailong n;
    nailong_init(&n, UINT32_MAX - 1000u);
    nailong_play(&n, NAILONG_LAUGH, UINT32_MAX - 1000u);
    uint32_t end = (UINT32_MAX - 1000u) + FROG_LAUGH_MS;
    assert(!nailong_tick(&n, end - 1, false));
    assert(nailong_tick(&n, end, false) && n.action == NAILONG_IDLE);
    puts("PASS frog menu isolation, seven park commands, home laughter, replay and sensor reactions");
}

static void sensations_and_styles(void)
{
    PetModel p = make_pet(0);
    event(&p, 10, PET_DARK, 0, 0);
    assert(p.mood == PET_SLEEP && p.dark);
    event(&p, 15, PET_CLAP, 0, 0);
    assert(p.mood == PET_SURPRISE);
    pet_tick(&p, 1015, 20);
    assert(p.mood == PET_SLEEP);
    event(&p, 1020, PET_LIGHT, 0, 0);
    assert(p.mood == PET_CURIOUS && !p.dark);
    event(&p, 1800, PET_GLARE, 1, 0);
    assert(p.mood == PET_BRIGHT);
    event(&p, 1900, PET_GLARE, 0, 0);
    event(&p, 1901, PET_ENV, 48, PET_HOT);
    pet_tick(&p, 1902, 18);
    assert(p.mood == PET_HOT && p.profile.value[PET_COMFORT] == 48);
    event(&p, 2000, PET_ENV, 52, PET_DAMP);
    pet_tick(&p, 2030, 30);
    assert(p.mood == PET_DAMP);
    for (int i = 0; i < 3; ++i)
        event(&p, 2100 + 700 * i, PET_SHAKE, 0, 0);
    assert(p.mood == PET_ANGRY);
    event(&p, 4300, PET_STYLE, PET_QUIET, 0);
    event(&p, 4310, PET_NEAR, 0, 0);
    assert(p.mood == PET_SHY);
    event(&p, 4400, PET_STYLE, PET_PLAYFUL, 0);
    event(&p, 4410, PET_NEAR, 0, 0);
    assert(p.mood == PET_HAPPY && p.duration > 1400);
    assert(p.profile.quiet == 0 && p.profile.journal_size == PET_JOURNAL_MAX);
    PetModel sociable = make_pet(0), explorer = make_pet(0);
    for (int i = 1; i < 12; ++i)
    {
        event(&sociable, i * 600, PET_NEAR, 0, 0);
        event(&explorer, i * 600, PET_WAVE, 0, 0);
    }
    assert(pet_personality(&sociable.profile) == PET_SOCIAL);
    assert(pet_personality(&explorer.profile) == PET_INQUISITIVE);
    puts("PASS sleep, light, climate, shake, clap and personality");
}

static void motion_filter(void)
{
    PetMotion m = {0};
    int16_t x, y;
    for (unsigned i = 0; i < 28; ++i)
        assert(!pet_motion_sample(&m, 140, -210, 16320, 0, 0, 0, i * 20, &x, &y));
    assert(m.base_count == 24 && x == 0 && y == 0);
    for (unsigned i = 28; i < 46; ++i)
        assert(!pet_motion_sample(&m, 140, -5100, 15500, 0, 0, 0, i * 20, &x, &y));
    assert(x >= 27 && x <= 32 && y == 0);
    /* Pick up, briefly overshoot, then rest in a tilted hold. */
    for (unsigned i = 0; i < 40; ++i)
    {
        int16_t yraw = i < 3 ? 13000 : (i < 6 ? -6800 : -4800);
        assert(!pet_motion_sample(&m, 160, yraw, 14800, 130, 700, 130, 980 + i * 20, &x, &y));
    }
    /* Two short taps in opposite directions are still below the gesture definition. */
    for (unsigned i = 0; i < 24; ++i)
    {
        int16_t raw = i < 4 ? 9000 : (i < 8 ? -9500 : -5000);
        assert(!pet_motion_sample(&m, 140, raw, 15000, 100, 400, 40, 1800 + i * 20, &x, &y));
    }
    /* Even repeated vertical bumps cannot trigger the lateral gesture. */
    for (unsigned i = 0; i < 45; ++i)
    {
        int16_t zraw = (i / 5) % 2 ? 22900 : 8000;
        assert(!pet_motion_sample(&m, 120, -5000, zraw, 0, 900, 0, 2300 + i * 20, &x, &y));
    }
    /* One full lateral swing and its settling wobble do not start a shake. */
    for (unsigned i = 0; i < 40; ++i)
    {
        int16_t raw = i < 6 ? 12400 : (i < 12 ? -9800 : (i < 17 ? 4900 : 0));
        assert(!pet_motion_sample(&m, 130, raw, 14900, 0, 950, 0, 3220 + i * 20, &x, &y));
    }
    /* Three deliberate round trips across the same axis reach the cadence gate. */
    int detected = 0;
    for (unsigned i = 0; i < 44; ++i)
    {
        int16_t raw = (i / 6) % 2 ? -8800 : 9000;
        detected += pet_motion_sample(&m, 150, raw, 15000, 0, 1100, 0, 4100 + i * 20, &x, &y);
        if (i < 30) assert(!detected);
    }
    assert(detected == 1 && m.last_duration >= 560);
    PetMotion moving_at_boot = {0};
    for (unsigned i = 0; i < 30; ++i)
        assert(!pet_motion_sample(&moving_at_boot, 2600, -4900, 14800, 0, 0, 0, i * 20, &x, &y));
    assert(moving_at_boot.base_count == 0 && x > 25 && y < -10);
    for (unsigned i = 30; i < 80; ++i)
        assert(!pet_motion_sample(&moving_at_boot, -350, 300, 14710, 0, 0, 0, i * 20, &x, &y));
    assert(moving_at_boot.base_count == 24 && x == 0 && y == 0);
    puts("PASS tilt calibration under startup motion, pickup, isolated wobble and deliberate shake");
}

static void maze_game(void)
{
    PetModel p = make_pet(0);
    event(&p, 100, PET_OPEN, PET_MAZE, 0);
    event(&p, 101, PET_MOVE, 80, 0);
    for (uint32_t now = 120; now < 260; now += 20) pet_tick(&p, now, 20);
    assert(p.game.x < 2 * 256);         /* wall to the right of the start */
    p.game.x = 5 * 256 + 128;
    p.game.y = 3 * 256 + 128;
    event(&p, 270, PET_MOVE, 0, 0);
    pet_tick(&p, 280, 20);
    assert(p.game.coins == 1);
    p.game.x = 7 * 256 + 128;
    p.game.y = 6 * 256 + 210;
    event(&p, 290, PET_MOVE, 0, 80);
    for (uint32_t now = 300; now < 500; now += 20) pet_tick(&p, now, 20);
    assert(p.game.state == PET_GAME_DONE && p.profile.best_maze_ms > 0);
    event(&p, 501, PET_KEY, PET_UP, 0);
    assert(p.game.state == PET_GAME_INPUT && p.game.x == 384);
    puts("PASS maze collision, collection, finish and retry");
}

static void memory_game(void)
{
    PetModel p = make_pet(0);
    event(&p, 100, PET_OPEN, PET_MEMORY, 0);
    assert(p.game.flash_key < PET_KEY_COUNT && p.game.index == 1);
    pet_tick(&p, 600, 20);
    assert(p.game.flash_key == PET_KEY_COUNT);
    pet_tick(&p, 760, 20);
    assert(p.game.state == PET_GAME_INPUT);
    for (unsigned level = 1; level <= PET_MEMORY_MAX; ++level)
    {
        uint32_t now = p.game.due + 20;
        for (unsigned k = 0; k < level; ++k) event(&p, now + k * 20, PET_KEY, p.game.sequence[k], 0);
        assert(p.profile.best_memory == level);
        if (level == PET_MEMORY_MAX) assert(p.game.state == PET_GAME_DONE);
        else
        {
            assert(p.game.state == PET_GAME_SHOW && p.game.length == level + 1);
            for (unsigned i = 0; i < 2u * p.game.length + 1u; ++i) pet_tick(&p, p.game.due, 20);
            assert(p.game.state == PET_GAME_INPUT && p.game.index == 0);
        }
    }
    event(&p, 900000, PET_KEY, PET_UP, 0);
    pet_tick(&p, p.game.due, 20);
    pet_tick(&p, p.game.due, 20);
    event(&p, 900800, PET_KEY, (p.game.sequence[0] + 1) % 4, 0);
    assert(p.game.state == PET_GAME_MISS);
    puts("PASS memory presentation, all 12 rounds, wrong input and replay");
}

static void reaction_and_rollover(void)
{
    PetModel p = make_pet(UINT32_MAX - 190);
    event(&p, UINT32_MAX - 175, PET_OPEN, PET_REACTION, 0);
    event(&p, UINT32_MAX - 120, PET_KEY, PET_UP, 0);
    event(&p, UINT32_MAX - 85, PET_NEAR, 0, 0);
    assert(p.game.state == PET_GAME_MISS);
    event(&p, UINT32_MAX - 62, PET_KEY, PET_UP, 0);
    uint32_t cue = p.game.due;
    pet_tick(&p, cue, 20);
    assert(p.game.state == PET_GAME_INPUT);
    event(&p, cue + 146, PET_NEAR, 0, 0);
    assert(p.game.state == PET_GAME_DONE && p.profile.best_reaction_ms == 146);
    assert(p.profile.reactions == 1 && p.profile.reaction_total_ms == 146);
    puts("PASS reaction false start, timing and tick wrap");
}

static void magic_and_restaurant(void)
{
    static const uint8_t gestures[] = {PET_SHAKE, PET_NEAR, PET_CLAP, PET_DARK};
    static const uint8_t reactions[] = {PET_HOT, PET_CURIOUS, PET_SURPRISE, PET_COLD};
    PetModel p = make_pet(0);
    event(&p, 100, PET_OPEN, PET_MAGIC, 0);
    for (unsigned i = 0; i < PET_ELEMENT_COUNT; ++i)
    {
        uint32_t now = 200 + 1500 * i;
        assert(p.game.state == PET_GAME_READY && p.game.target == i);
        assert(event(&p, now, PET_PETTING, 0, 0) == 0);
        assert(event(&p, now + 10, gestures[i], 0, 0) & PET_UPDATE_FEEDBACK);
        assert(p.mood == reactions[i] && p.game.flash_key == i && p.game.result == i + 1);
        assert(event(&p, now + 20, PET_CONFIRM, 0, 0) == 0);
        pet_tick(&p, p.game.due, 20);
        event(&p, now + 1240, PET_KEY, PET_DOWN, 0);
    }
    assert(p.game.target == PET_ELEMENT_FIRE && p.profile.interactions == 4);
    assert(p.profile.journal_size == 0);
    assert(event(&p, 6300, PET_CONFIRM, 0, 0) & PET_UPDATE_SAVE);
    event(&p, 7000, PET_OPEN, PET_RESTAURANT, 0);
    assert(event(&p, 7010, PET_CONFIRM, 0, 0) & PET_UPDATE_SAVE);
    assert(p.mood == PET_HAPPY && p.game.flash_key == PET_DISH_STRAWBERRY);
    assert(p.profile.value[PET_FOOD] == 82);
    pet_tick(&p, p.game.due, 20);
    event(&p, 8200, PET_KEY, PET_UP, 0);
    event(&p, 8210, PET_CONFIRM, 0, 0);
    assert(p.mood == PET_COLD && p.game.flash_key == PET_DISH_ICE_CREAM);
    pet_tick(&p, p.game.due, 20);
    event(&p, 9400, PET_KEY, PET_UP, 0);
    event(&p, 9410, PET_CONFIRM, 0, 0);
    assert(p.mood == PET_HOT && p.game.flash_key == PET_DISH_PEPPER && p.game.result == 3);
    assert(p.profile.value[PET_FOOD] == 97 && pet_profile_valid(&p.profile));
    puts("PASS four sensor spells, key casting, cooldown, menu wrap and dish reactions");
}

static void balance_challenge(void)
{
    PetModel p = make_pet(0);
    event(&p, 100, PET_OPEN, PET_BALANCE, 0);
    event(&p, 110, PET_CONFIRM, 0, 0);
    assert(p.game.state == PET_GAME_INPUT);
    event(&p, 115, PET_KEY, PET_RIGHT, 0);
    pet_tick(&p, 130, 20);
    assert(p.game.x == 24 && p.game.result == 20);
    event(&p, 140, PET_KEY, PET_LEFT, 0);
    for (uint32_t now = 150; now <= 110 + PET_BALANCE_MS; now += 20)
    {
        event(&p, now, PET_MOVE, -p.game.y, 0);
        pet_tick(&p, now, 20);
    }
    assert(p.game.state == PET_GAME_DONE && p.game.result >= 11800);
    event(&p, 12200, PET_CONFIRM, 0, 0);
    assert(p.game.state == PET_GAME_INPUT && p.game.result == 0);
    event(&p, 12201, PET_MOVE, 80, 0);
    for (uint32_t now = 12220; now < 13200; now += 20) pet_tick(&p, now, 20);
    assert(p.game.state == PET_GAME_MISS && p.mood == PET_DIZZY);
    puts("PASS balance manual trim, wind compensation, full duration, extreme tilt and replay");
}

static void expression_and_catch(void)
{
    static const uint8_t gestures[] = {PET_SHAKE, PET_DARK, PET_GLARE, PET_CLAP};
    uint32_t now = UINT32_MAX - 110;
    PetModel p = make_pet(now);
    event(&p, now++, PET_OPEN, PET_EXPRESSION, 0);
    event(&p, now++, PET_CONFIRM, 0, 0);
    assert(p.game.state == PET_GAME_INPUT);
    for (unsigned i = 0; i < PET_EXPRESSION_ROUNDS; ++i)
    {
        unsigned target = p.game.target;
        assert(p.game.index == i && target < PET_EXPRESSION_COUNT);
        event(&p, now++, gestures[(target + 1) % PET_EXPRESSION_COUNT], 1, 0);
        assert(p.game.state == PET_GAME_INPUT);
        if (i == 0)
        {
            /* A stale sensor event may arrive after a new prompt. */
            PetEvent stale = {p.game.start - 1, 1, 0, gestures[target]};
            assert(pet_handle(&p, stale, now) == 0 || stale.kind == PET_GLARE);
            assert(p.game.state == PET_GAME_INPUT);
            pet_tick(&p, p.game.due, 20);
            assert(p.game.state == PET_GAME_SHOW && p.game.result == 0);
        }
        else
        {
            event(&p, now++, gestures[target], 1, 0);
            assert(p.game.state == PET_GAME_SHOW && p.mood == pet_expression_mood[target]);
            assert(p.game.result == i);
        }
        now = p.game.due;
        pet_tick(&p, now++, 20);
        if (i < PET_EXPRESSION_ROUNDS - 1) assert(p.game.target != target);
    }
    assert(p.game.state == PET_GAME_DONE && p.game.result == 4);
    assert(p.profile.journal_size == 0);
    event(&p, now++, PET_OPEN, PET_CATCH, 0);
    event(&p, now++, PET_CONFIRM, 0, 0);
    assert(p.game.state == PET_GAME_INPUT && p.game.lane == PET_CATCH_LANES / 2);
    event(&p, now++, PET_MOVE, 80, 0);
    pet_tick(&p, now++, 20);
    event(&p, now++, PET_MOVE, 0, 0);
    assert(p.game.lane == PET_CATCH_LANES / 2 + 1);
    assert(event(&p, now++, PET_CONFIRM, 0, 0) == 0);
    uint32_t initial_duration = p.game.due - p.game.start;
    for (unsigned i = 0; i < PET_CATCH_GOAL; ++i)
    {
        while (p.game.lane != p.game.target)
            event(&p, now++, PET_KEY, p.game.lane < p.game.target ? PET_RIGHT : PET_LEFT, 0);
        now = p.game.due;
        pet_tick(&p, now++, 20);
        assert(p.game.result == i + 1 && p.game.lives == PET_CATCH_LIVES);
        assert(p.game.due - p.game.start <= initial_duration);
    }
    assert(p.game.state == PET_GAME_DONE);
    event(&p, now++, PET_CONFIRM, 0, 0);
    for (unsigned i = 0; i < PET_CATCH_LIVES; ++i)
    {
        if (p.game.lane == p.game.target)
            event(&p, now++, PET_KEY, p.game.lane == 0 ? PET_RIGHT : PET_LEFT, 0);
        now = p.game.due;
        pet_tick(&p, now++, 20);
    }
    assert(p.game.state == PET_GAME_MISS && p.game.lives == 0);
    puts("PASS sensor expression challenges, stale input, timeout, wrap and fruit score/lives/replay");
}

static void record_recovery(void)
{
    assert(pet_crc32("123456789", 9) == 0xcbf43926u);
    PetModel p = make_pet(0);
    PetRecord a, b;
    pet_record_make(&a, &p.profile, UINT32_MAX);
    event(&p, 20, PET_FEED, 0, 0);
    pet_record_make(&b, &p.profile, 0);
    assert(pet_record_latest(&a, &b) == 1);
    b.commit = 0xffffffffu;
    assert(pet_record_latest(&a, &b) == 0);
    b.commit = PET_RECORD_COMMIT;
    ++b.profile.value[PET_FOOD];
    assert(pet_record_latest(&a, &b) == 0);
    a.version = 999;
    assert(pet_record_latest(&a, &b) == -1);
    puts("PASS CRC, sequence wrap, interrupted commit and corruption fallback");
}

static unsigned energy(PetRgb p) { return p.r + p.g + p.b; }

static void lamps(void)
{
    PetModel p = make_pet(0);
    PetRgb a[PET_NUM_LEDS], b[PET_NUM_LEDS];
    p.mood = PET_SLEEP;
    pet_lights(&p, 300, a);
    assert(energy(a[PET_PIXEL_CENTER]) == 0);
    for (unsigned i = 0; i < PET_OUTER; ++i) assert(energy(a[i]) == 0);
    p.duration = 1500;
    p.mood = PET_EAT;
    pet_lights(&p, 40, b);
    assert(b[PET_PIXEL_CENTER].r > b[PET_PIXEL_CENTER].b && energy(b[PET_PIXEL_CENTER]) > 12);
    assert(energy(b[0]) == 0);
    pet_lights(&p, 230, b);
    assert(energy(b[PET_OUTER + 2]) > energy(b[0]));
    pet_lights(&p, 480, b);
    assert(energy(b[3]) > energy(b[PET_PIXEL_CENTER]));
    p.mood = PET_DIZZY;
    pet_lights(&p, 300, a);
    pet_lights(&p, 400, b);
    assert(memcmp(a, b, sizeof(a)) != 0);
    pet_lights(&p, 1700, a);
    for (unsigned i = 0; i < PET_NUM_LEDS; ++i) assert(energy(a[i]) == 0);
    p.page = PET_MEMORY;
    p.game.flash_key = PET_RIGHT;
    pet_lights(&p, 100, a);
    assert(energy(a[3]) > energy(a[9]));
    assert(energy(a[PET_PIXEL_CENTER]) > energy(a[0]));
    p.page = PET_REACTION;
    p.game.state = PET_GAME_INPUT;
    pet_lights(&p, 100, a);
    p.profile.quiet = 1;
    pet_lights(&p, 100, b);
    assert(memcmp(a, b, sizeof(a)) == 0);
    p.character = PET_NAILONG;
    pet_lights(&p, 100, b);
    for (unsigned i = 0; i < PET_NUM_LEDS; ++i) assert(energy(b[i]) == 0);
    puts("PASS original lighting, legacy mute independence and no crossover into frog mode");
}

static void new_game_lamps(void)
{
    PetModel p = make_pet(0);
    PetRgb spells[PET_ELEMENT_COUNT][PET_NUM_LEDS];
    PetRgb a[PET_NUM_LEDS], b[PET_NUM_LEDS];
    event(&p, 100, PET_OPEN, PET_MAGIC, 0);
    pet_lights(&p, 100, a);
    for (unsigned i = 0; i < PET_NUM_LEDS; ++i) assert(energy(a[i]) == 0);
    for (unsigned element = 0; element < PET_ELEMENT_COUNT; ++element)
    {
        uint32_t cast = 1000 + element * 1300;
        event(&p, cast, PET_CONFIRM, 0, 0);
        pet_lights(&p, cast + 20, spells[element]);
        assert(energy(spells[element][PET_PIXEL_CENTER]) > 0);
        pet_lights(&p, cast + 530, a);
        assert(memcmp(a, spells[element], sizeof(a)) != 0);
        pet_tick(&p, p.game.due, 20);
        pet_lights(&p, cast + 1250, a);
        for (unsigned i = 0; i < PET_NUM_LEDS; ++i) assert(energy(a[i]) == 0);
        event(&p, cast + 1260, PET_KEY, PET_DOWN, 0);
    }
    for (unsigned a_idx = 0; a_idx < PET_ELEMENT_COUNT; ++a_idx)
        for (unsigned b_idx = a_idx + 1; b_idx < PET_ELEMENT_COUNT; ++b_idx)
            assert(memcmp(spells[a_idx], spells[b_idx], sizeof(a)) != 0);
    event(&p, 7000, PET_OPEN, PET_RESTAURANT, 0);
    event(&p, 7001, PET_KEY, PET_UP, 0);
    event(&p, 7002, PET_CONFIRM, 0, 0);
    pet_lights(&p, 7390, a);
    assert(a[PET_PIXEL_CENTER].b > a[PET_PIXEL_CENTER].r && energy(a[3]) > 0);
    event(&p, 9000, PET_OPEN, PET_BALANCE, 0);
    event(&p, 9001, PET_CONFIRM, 0, 0);
    pet_tick(&p, 9021, 20);
    pet_lights(&p, 9021, a);
    assert(a[PET_PIXEL_CENTER].g > a[PET_PIXEL_CENTER].r);
    event(&p, 9022, PET_MOVE, -80, 0);
    pet_tick(&p, 9041, 20);
    pet_lights(&p, 9041, b);
    assert(b[PET_PIXEL_CENTER].r > b[PET_PIXEL_CENTER].g && energy(b[9]) > 0);
    event(&p, 10000, PET_OPEN, PET_CATCH, 0);
    event(&p, 10001, PET_CONFIRM, 0, 0);
    pet_lights(&p, 10001, a);
    assert(a[6].g > a[6].r && energy(a[PET_OUTER + 2]) > 0 && energy(a[PET_OUTER + 3]) == 0);
    puts("PASS four distinct spell effects, idle blackout, dish color, balance and catch cues");
}

static void mixed_input_stress(void)
{
    PetModel p = make_pet(UINT32_MAX - 3000);
    uint32_t seed = 0x31a47f25u, now = UINT32_MAX - 3000;
    for (unsigned i = 0; i < 20000; ++i)
    {
        seed = 1664525u * seed + 1013904223u;
        unsigned kind = (seed >> 16) % (PET_CONFIRM + 1);
        int a = (int)((seed >> 8) & 255) - 70;
        int b = (int)(seed & 127) - 48;
        if (kind == PET_KEY) a = (seed >> 11) % PET_KEY_COUNT;
        if (kind == PET_OPEN) a = (seed >> 11) % PET_PAGE_COUNT;
        now += seed % 40 + 5;
        event(&p, now, kind, a, b);
        pet_tick(&p, now, 18);
        assert(p.page < PET_PAGE_COUNT && p.mood <= PET_DRY && pet_profile_valid(&p.profile));
        assert(p.appearance < PET_WEAR_COUNT && p.scene < PET_SCENE_COUNT);
        PetRgb colors[PET_NUM_LEDS];
        pet_lights(&p, now, colors);
        for (unsigned i = 0; i < PET_NUM_LEDS; ++i)
            assert(colors[i].r <= 39 && colors[i].g <= 39 && colors[i].b <= 39);
    }
    puts("PASS 20000 mixed events, value bounds and LED peak limit");
}

int main(void)
{
    startup_and_controls();
    pet_room_menu();
    remote_menu_navigation();
    nailong_mode();
    sensations_and_styles();
    motion_filter();
    maze_game();
    memory_game();
    reaction_and_rollover();
    magic_and_restaurant();
    balance_challenge();
    expression_and_catch();
    record_recovery();
    lamps();
    new_game_lamps();
    mixed_input_stress();
    return 0;
}
