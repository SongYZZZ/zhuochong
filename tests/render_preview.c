#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "pet_ui.h"
#include "pet_voice.h"
#include "pet_volume.h"

static uint16_t frame[PET_LCD_SIDE * PET_LCD_PORTRAIT];
static int height;
static int next_row;

static void rows(int first, int n, const uint16_t *image, void *context)
{
    (void)context;
    assert(first == next_row && first >= 0 && n > 0 && first + n <= height);
    memcpy(frame + first * PET_LCD_SIDE, image, n * PET_LCD_SIDE * sizeof(*image));
    next_row += n;
}

static void render(PetDisplay *d, const char *name)
{
    height = d->height ? d->height : PET_LCD_SIDE;
    next_row = 0;
    pet_draw(d, -1, height + 1, rows, NULL);
    assert(next_row == height);
    FILE *file = fopen(name, "wb");
    assert(file);
    fprintf(file, "P6\n%d %d\n255\n", PET_LCD_SIDE, height);
    for (int i = 0; i < PET_LCD_SIDE * height; ++i)
    {
        uint16_t px = frame[i];
        uint8_t rgb[3] = {(px >> 11) * 255 / 31, (px >> 5 & 63) * 255 / 63, (px & 31) * 255 / 31};
        fwrite(rgb, 1, 3, file);
    }
    fclose(file);
}

int main(void)
{
    PetDisplay d = {0};
    PetProfile p;
    pet_defaults(&p);
    pet_init(&d.pet, &p, 0);
    d.now = 520;
    d.temp10 = 246; d.hum10 = 497; d.hour = 10; d.minute = 24;
    d.health = 15; d.store = 1;
    render(&d, "build/home.ppm");

    d.pet.lean_x = -57; d.pet.lean_y = 39;
    pet_handle(&d.pet, (PetEvent){0, 0, 0, PET_SHAKE}, 70);
    render(&d, "build/tilt.ppm");

    d.pet.lean_x = d.pet.lean_y = 0;
    pet_handle(&d.pet, (PetEvent){0, 0, 0, PET_DARK}, 90);
    render(&d, "build/night.ppm");

    pet_handle(&d.pet, (PetEvent){0, 0, 0, PET_LIGHT}, 120);
    pet_handle(&d.pet, (PetEvent){0, 0, 0, PET_FEED}, 125);
    render(&d, "build/snack.ppm");

    pet_handle(&d.pet, (PetEvent){0, PET_MENU, 0, PET_OPEN}, 100);
    render(&d, "build/menu.ppm");
    pet_handle(&d.pet, (PetEvent){0, PET_STATUS, 0, PET_OPEN}, 100);
    render(&d, "build/status.ppm");
    pet_handle(&d.pet, (PetEvent){0, PET_MAZE, 0, PET_OPEN}, 100);
    render(&d, "build/maze.ppm");
    pet_handle(&d.pet, (PetEvent){0, PET_MEMORY, 0, PET_OPEN}, 100);
    render(&d, "build/memory.ppm");
    pet_handle(&d.pet, (PetEvent){0, PET_REACTION, 0, PET_OPEN}, 100);
    render(&d, "build/reaction.ppm");
    pet_handle(&d.pet, (PetEvent){0, PET_DEMO, 0, PET_OPEN}, 200);
    d.pet.mood = PET_BRIGHT;
    render(&d, "build/bright.ppm");
    d.pet.mood = PET_HOT;
    d.now = 320;
    render(&d, "build/hot.ppm");
    d.pet.mood = PET_COLD;
    render(&d, "build/cold.ppm");
    d.height = PET_LCD_PORTRAIT;
    d.lux10 = 380;
    const struct { unsigned page; const char *name; } portrait[] = {
        {PET_HOME, "home"}, {PET_MENU, "menu"}, {PET_STATUS, "status"},
        {PET_DEMO, "demo"}, {PET_MAGIC, "magic"}, {PET_RESTAURANT, "food"},
        {PET_WARDROBE, "wardrobe"}, {PET_SCENES, "scenes"}
    };
    for (unsigned i = 0; i < sizeof(portrait) / sizeof(portrait[0]); ++i)
    {
        char path[52];
        unsigned page = portrait[i].page;
        pet_handle(&d.pet, (PetEvent){450, page, 0, PET_OPEN}, 450);
        if (page == PET_MENU) d.pet.menu = 0;
        if (page == PET_MAGIC || page == PET_RESTAURANT)
            pet_handle(&d.pet, (PetEvent){450, 0, 0, PET_CONFIRM}, 450);
        if (page == PET_WARDROBE) d.pet.appearance = PET_WEAR_CROWN;
        if (page == PET_SCENES) d.pet.scene = PET_SCENE_BEDROOM;
        snprintf(path, sizeof(path), "build/portrait-%s.ppm", portrait[i].name);
        render(&d, path);
    }
    pet_handle(&d.pet, (PetEvent){1000, PET_HOME, 0, PET_OPEN}, 1000);
    d.now = 1600;
    render(&d, "build/portrait-overlay-base.ppm");
    uint16_t reference = frame[153 * PET_LCD_SIDE + 225];
    d.volume_changed_at = 1300;
    d.previous_volume = 1;
    d.volume = PET_VOLUME_MAX;
    d.volume_overlay = true;
    render(&d, "build/portrait-volume.ppm");
    assert(frame[153 * PET_LCD_SIDE + 225] != reference);
    d.volume_changed_at = 0;
    render(&d, "build/portrait-volume-expired.ppm");
    assert(frame[153 * PET_LCD_SIDE + 225] == reference);
    d.standby = true;
    render(&d, "build/portrait-standby.ppm");
    for (unsigned i = 0; i < PET_LCD_SIDE * PET_LCD_PORTRAIT; ++i) assert(frame[i] == 0);
    puts("PASS core screens including the 10-level volume overlay and expiry");

    pet_init(&d.pet, &p, 0);
    d.standby = d.volume_overlay = false;
    pet_handle(&d.pet, (PetEvent){0, PET_MENU, 0, PET_OPEN}, 0);
    render(&d, "build/original-menu.ppm");
    pet_handle(&d.pet, (PetEvent){0, 8, 0, PET_MENU_SHORTCUT}, 0);
    pet_handle(&d.pet, (PetEvent){0, PET_RIGHT, 0, PET_NAVIGATE}, 0);
    render(&d, "build/dlc-select.ppm");
    pet_handle(&d.pet, (PetEvent){0, 0, 0, PET_CONFIRM}, 0);
    pet_tick(&d.pet, 1500, 20);
    d.now = 1500;
    render(&d, "build/dlc-home.ppm");
    pet_handle(&d.pet, (PetEvent){0, PET_MENU, 0, PET_OPEN}, 0);
    render(&d, "build/frog-menu.ppm");
    pet_handle(&d.pet, (PetEvent){0, 1, 0, PET_MENU_SHORTCUT}, 0);
    render(&d, "build/dlc-park.ppm");
    pet_handle(&d.pet, (PetEvent){0, 1, 0, PET_MENU_SHORTCUT}, 0);
    for (unsigned move = NAILONG_LAUGH; move < NAILONG_ACTION_COUNT; ++move)
    {
        nailong_play(&d.pet.nailong, move, 0);
        for (unsigned step = 0; step <= 23; ++step)
        {
            char path[52];
            d.now = step * 110;
            snprintf(path, sizeof(path), "build/dlc-%u-%02u.ppm", move, step);
            render(&d, path);
        }
    }
    puts("PASS portrait pet-specific menus, character selector and frog animations");
    pet_handle(&d.pet, (PetEvent){0, PET_VOICE, 0, PET_OPEN}, 0);
    d.voice = PET_VOICE_RECORDING;
    render(&d, "build/dlc-voice-record.ppm");
    uint16_t listening[sizeof(frame) / sizeof(frame[0])];
    memcpy(listening, frame, sizeof(frame));
    d.voice = PET_VOICE_SPEAKING;
    d.now = 0;
    render(&d, "build/dlc-voice-speak.ppm");
    assert(memcmp(listening, frame, sizeof(frame)) != 0);
    d.pet.character = PET_ORIGINAL;
    d.voice = PET_VOICE_API;
    render(&d, "build/original-voice.ppm");
    assert(memcmp(listening, frame, sizeof(frame)) != 0);
    puts("PASS shared voice page with both characters and direct API status");
    return 0;
}
