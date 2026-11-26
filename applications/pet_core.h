#ifndef SPARKLIFE_CORE_H
#define SPARKLIFE_CORE_H

#include <stdbool.h>
#include <stdint.h>
#include "nailong.h"

enum { PET_FOOD, PET_ENERGY, PET_JOY, PET_BOND, PET_COMFORT, PET_STRESS, PET_VALUE_COUNT };
enum { PET_UP, PET_RIGHT, PET_DOWN, PET_LEFT, PET_KEY_COUNT };
enum { PET_HOME, PET_MENU, PET_STATUS, PET_MAZE = 4, PET_MEMORY, PET_REACTION, PET_DEMO,
       PET_MAGIC, PET_RESTAURANT, PET_BALANCE, PET_EXPRESSION, PET_CATCH, PET_WARDROBE, PET_SCENES,
       PET_VOICE, PET_SELECT, PET_NAILONG_PARK, PET_NAILONG_STAGE = 20,
       PET_PAGE_COUNT };
enum { PET_CALM, PET_HAPPY, PET_SHY, PET_SLEEP, PET_DIZZY, PET_ANGRY, PET_SURPRISE,
       PET_EAT, PET_HOT, PET_COLD, PET_CURIOUS, PET_BRIGHT, PET_DAMP, PET_DRY };
enum { PET_AUTO, PET_PLAYFUL, PET_QUIET, PET_INQUISITIVE, PET_SOCIAL, PET_STYLE_COUNT };
enum { PET_MOVE, PET_FEED, PET_PETTING, PET_NEAR, PET_WAVE, PET_DARK, PET_LIGHT, PET_SHAKE,
       PET_CLAP, PET_KEY, PET_BACK, PET_OPEN, PET_STYLE = 13, PET_ENV,
       PET_RESTART, PET_START_REACTION, PET_GLARE, PET_CONFIRM, PET_NAVIGATE, PET_MENU_SHORTCUT,
       PET_NAILONG_PLAY };
enum { PET_GAME_READY, PET_GAME_SHOW, PET_GAME_INPUT, PET_GAME_DONE, PET_GAME_MISS };
enum { PET_FX_NONE, PET_FX_GOOD, PET_FX_WARN, PET_FX_MOVE, PET_FX_SLEEP, PET_FX_CUE };
enum { PET_UPDATE_SAVE = 1, PET_UPDATE_VIEW = 2, PET_UPDATE_FEEDBACK = 4 };
enum { PET_MEMORY_MAX = 12, PET_JOURNAL_MAX = 6 };
enum { PET_WEAR_NONE, PET_WEAR_HAT, PET_WEAR_GLASSES, PET_WEAR_CROWN, PET_WEAR_SCARF,
       PET_WEAR_HEADPHONES, PET_WEAR_COUNT };
enum { PET_SCENE_COTTAGE, PET_SCENE_GARDEN, PET_SCENE_BEDROOM, PET_SCENE_PARK, PET_SCENE_COUNT };
enum { PET_ELEMENT_FIRE, PET_ELEMENT_WATER, PET_ELEMENT_THUNDER, PET_ELEMENT_ICE, PET_ELEMENT_COUNT };
enum { PET_DISH_STRAWBERRY, PET_DISH_APPLE, PET_DISH_MELON, PET_DISH_PEPPER, PET_DISH_ICE_CREAM,
       PET_DISH_COUNT };
enum { PET_BALANCE_MS = 12000, PET_EXPRESSION_COUNT = 4, PET_EXPRESSION_ROUNDS = 5,
       PET_CATCH_LANES = 5, PET_CATCH_GOAL = 10, PET_CATCH_LIVES = 3 };

typedef struct {
    uint32_t stamp;
    int16_t a, b;
    uint8_t kind;
} PetEvent;

typedef struct {
    uint32_t interactions, best_maze_ms, best_memory, best_reaction_ms;
    uint32_t reactions, reaction_total_ms;
    uint32_t value[PET_VALUE_COUNT];
    uint32_t preference[4];
    uint32_t style, quiet;
    uint32_t journal_size;
    uint32_t journal[PET_JOURNAL_MAX];
} PetProfile;

typedef struct {
    int32_t x, y, vx, vy;                     /* Maze Q8 coordinates, or balance lean and wind. */
    uint32_t start, result, rng, due, control_due;
    uint16_t unstable_ms;
    int16_t control;
    uint8_t state, length, index, flash_key, coins;
    uint8_t target, lane, lives;
    uint8_t sequence[PET_MEMORY_MAX];
} PetGame;

typedef struct {
    PetProfile profile;
    PetGame game;
    uint32_t since, duration, last_input, last_shake;
    uint32_t rng;
    int16_t lean_x, lean_y;
    uint8_t page, menu, mood, ambient, dark, glare, shakes, feedback, revision, demo;
    uint8_t appearance, scene;
    uint8_t character, selection;
    Nailong nailong;
} PetModel;

typedef struct {
    const uint8_t *pages;
    uint8_t count, columns;
} PetMenu;

extern const char *const pet_maze[9];
extern const uint8_t pet_expression_mood[PET_EXPRESSION_COUNT];
const PetMenu *pet_menu_for(unsigned character);
void pet_defaults(PetProfile *profile);
bool pet_profile_valid(const PetProfile *profile);
void pet_init(PetModel *pet, const PetProfile *profile, uint32_t now);
unsigned pet_handle(PetModel *pet, PetEvent event, uint32_t now);
unsigned pet_tick(PetModel *pet, uint32_t now, uint32_t elapsed_ms);
unsigned pet_score(const PetProfile *profile);
unsigned pet_personality(const PetProfile *profile);

#endif
