#include "pet_core.h"
#include <string.h>

const char *const pet_maze[9] = {
    "#########",
    "#S#.....#",
    "#.#.###.#",
    "#...#C#.#",
    "###.#.#.#",
    "#C..#...#",
    "#.#####.#",
    "#......G#",
    "#########"
};

static const uint8_t original_pages[] = {
    PET_RESTAURANT, PET_MAGIC, PET_WARDROBE, PET_SCENES, PET_STATUS, PET_DEMO, PET_VOICE, PET_SELECT
};
static const uint8_t frog_pages[] = {PET_NAILONG_PARK, PET_VOICE, PET_SELECT};

const PetMenu *pet_menu_for(unsigned character)
{
    static const PetMenu original = {original_pages, sizeof(original_pages), 2};
    static const PetMenu frog = {frog_pages, sizeof(frog_pages), 1};
    return character == PET_NAILONG ? &frog : &original;
}

const uint8_t pet_expression_mood[PET_EXPRESSION_COUNT] = {
    PET_DIZZY, PET_SLEEP, PET_BRIGHT, PET_SURPRISE
};

static const uint8_t expression_input[PET_EXPRESSION_COUNT] = {
    PET_SHAKE, PET_DARK, PET_GLARE, PET_CLAP
};

/* Keep the journal codes readable by the previous firmware. */
enum { PET_NO_JOURNAL = UINT8_MAX };

static bool reached(uint32_t now, uint32_t target)
{
    return (int32_t)(now - target) >= 0;
}

static int limit(int value, int low, int high)
{
    if (value < low) return low;
    if (value > high) return high;
    return value;
}

static uint32_t random_next(uint32_t *state)
{
    uint32_t x = *state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return *state = x;
}

void pet_defaults(PetProfile *profile)
{
    static const uint32_t initial[] = {72, 86, 78, 50, 84, 9};
    memset(profile, 0, sizeof(*profile));
    memcpy(profile->value, initial, sizeof(initial));
    for (unsigned i = 0; i < 4; ++i) profile->preference[i] = 128;
}

bool pet_profile_valid(const PetProfile *profile)
{
    if (profile->style >= PET_STYLE_COUNT || profile->quiet > 1 ||
        profile->journal_size > PET_JOURNAL_MAX || profile->best_memory > PET_MEMORY_MAX)
        return false;
    for (unsigned i = 0; i < PET_VALUE_COUNT; ++i)
        if (profile->value[i] > 100) return false;
    for (unsigned i = 0; i < 4; ++i)
        if (profile->preference[i] > 255) return false;
    for (unsigned i = 0; i < profile->journal_size; ++i)
        if (profile->journal[i] > PET_START_REACTION) return false;
    return true;
}

void pet_init(PetModel *pet, const PetProfile *profile, uint32_t now)
{
    memset(pet, 0, sizeof(*pet));
    pet->profile = *profile;
    pet->rng = 0x8e14b79du ^ now;
    if (!pet->rng) pet->rng = 1;
    pet->last_input = now;
    pet->mood = PET_CALM;
    nailong_init(&pet->nailong, now);
}

unsigned pet_score(const PetProfile *p)
{
    const uint32_t *v = p->value;
    return (unsigned)limit(((int)(25 * v[PET_FOOD] + 20 * v[PET_ENERGY] +
        25 * v[PET_JOY] + 15 * v[PET_BOND] + 15 * v[PET_COMFORT]) -
        (int)(30 * v[PET_STRESS]) + 50) / 100, 0, 100);
}

unsigned pet_personality(const PetProfile *p)
{
    if (p->style != PET_AUTO) return p->style;
    unsigned best = 0;
    for (unsigned i = 1; i < 4; ++i)
        if (p->preference[i] > p->preference[best]) best = i;
    return p->preference[best] > 139 ? best + 1 : PET_AUTO;
}

static void adjust(PetModel *pet, unsigned metric, int delta)
{
    pet->profile.value[metric] = (uint32_t)limit((int)pet->profile.value[metric] + delta, 0, 100);
}

static void remember(PetModel *pet, uint8_t kind, unsigned style)
{
    PetProfile *p = &pet->profile;
    if (p->interactions < UINT32_MAX) ++p->interactions;
    for (unsigned i = 0; i < 4; ++i)
    {
        /* EMA alpha 1/20. Signed rounding preserves small updates. */
        int delta = (i == style ? 244 : 60) - (int)p->preference[i];
        p->preference[i] += (delta >= 0 ? delta + 10 : delta - 10) / 20;
    }
    if (kind == PET_NO_JOURNAL) return;
    for (unsigned i = PET_JOURNAL_MAX - 1; i > 0; --i)
        p->journal[i] = p->journal[i - 1];
    p->journal[0] = kind;
    if (p->journal_size < PET_JOURNAL_MAX) ++p->journal_size;
}

static unsigned action(PetModel *p, unsigned mood, unsigned fx, uint32_t now, uint32_t length)
{
    p->mood = mood;
    p->feedback = fx;
    p->since = now;
    p->duration = length;
    ++p->revision;
    return PET_UPDATE_VIEW | (fx ? PET_UPDATE_FEEDBACK : 0);
}

static unsigned enter(PetModel *p, unsigned page, uint32_t now)
{
    if (p->character == PET_NAILONG)
    {
        if (page != PET_HOME && page != PET_MENU && page != PET_VOICE &&
            page != PET_SELECT && page != PET_NAILONG_PARK && page != PET_NAILONG_STAGE)
            return 0;
        if (page != PET_HOME && page != PET_NAILONG_STAGE && p->nailong.action == NAILONG_LAUGH)
            nailong_play(&p->nailong, NAILONG_IDLE, now);
    }
    else if (page > PET_SELECT || (page > PET_STATUS && page < PET_MAZE)) return 0;
    if (page == PET_SELECT) p->selection = p->character;
    else if (page == PET_MENU && p->menu >= pet_menu_for(p->character)->count) p->menu = 0;
    else if (page == PET_NAILONG_PARK && p->page != PET_NAILONG_STAGE) p->selection = 0;
    p->page = page;
    ++p->revision;
    if (page >= PET_VOICE) return PET_UPDATE_VIEW;
    if (page == PET_DEMO)
    {
        p->demo = PET_CALM;
        return action(p, PET_CALM, PET_FX_NONE, now, 0);
    }
    if (page == PET_WARDROBE || page == PET_SCENES) return action(p, PET_CALM, PET_FX_NONE, now, 0);
    if (page < PET_MAZE) return PET_UPDATE_VIEW;
    memset(&p->game, 0, sizeof(p->game));
    p->game.start = now;
    p->game.due = p->game.control_due = now;
    p->game.rng = random_next(&p->rng);
    p->game.flash_key = UINT8_MAX;
    if (page == PET_MAZE)
    {
        p->game.x = p->game.y = 384;
        p->game.state = PET_GAME_INPUT;
    }
    if (page == PET_MEMORY)
    {
        p->game.state = PET_GAME_SHOW;
        p->game.length = 1;
        p->game.sequence[0] = random_next(&p->game.rng) % PET_KEY_COUNT;
        p->game.flash_key = p->game.sequence[0];
        p->game.index = 1;
        p->game.due = now + 500;
        p->feedback = PET_FX_CUE;
        return PET_UPDATE_VIEW | PET_UPDATE_FEEDBACK;
    }
    if (page == PET_CATCH)
    {
        p->game.lane = PET_CATCH_LANES / 2;
        p->game.lives = PET_CATCH_LIVES;
    }
    if (page >= PET_MAGIC) return action(p, PET_CALM, PET_FX_NONE, now, 0);
    return PET_UPDATE_VIEW;
}

static unsigned game_won(PetModel *p, unsigned kind, uint32_t now)
{
    remember(p, kind, 0);
    adjust(p, PET_JOY, 10);
    adjust(p, PET_STRESS, -4);
    p->game.state = PET_GAME_DONE;
    return action(p, PET_HAPPY, PET_FX_GOOD, now, 1300) | PET_UPDATE_SAVE;
}

static unsigned magic_cast(PetModel *p, uint32_t now)
{
    static const uint8_t moods[PET_ELEMENT_COUNT] = {PET_HOT, PET_CURIOUS, PET_SURPRISE, PET_COLD};
    PetGame *g = &p->game;
    if (g->state == PET_GAME_SHOW) return 0;
    g->state = PET_GAME_SHOW;
    g->flash_key = g->target;
    g->due = now + 1200;
    if (g->result < UINT32_MAX) ++g->result;
    remember(p, PET_NO_JOURNAL, 2);
    adjust(p, PET_JOY, 3);
    return action(p, moods[g->target], PET_FX_GOOD, now, 1200) | PET_UPDATE_SAVE;
}

static unsigned restaurant_serve(PetModel *p, uint32_t now)
{
    static const uint8_t moods[PET_DISH_COUNT] = {PET_HAPPY, PET_EAT, PET_CURIOUS, PET_HOT, PET_COLD};
    static const uint8_t food[PET_DISH_COUNT] = {10, 15, 12, 7, 8};
    PetGame *g = &p->game;
    if (g->state == PET_GAME_SHOW) return 0;
    g->state = PET_GAME_SHOW;
    g->flash_key = g->target;
    g->due = now + 1100;
    if (g->result < UINT32_MAX) ++g->result;
    adjust(p, PET_FOOD, food[g->target]);
    adjust(p, PET_JOY, g->target == PET_DISH_STRAWBERRY ? 8 : 3);
    remember(p, PET_FEED, 3);
    return action(p, moods[g->target], PET_FX_GOOD, now, 1100) | PET_UPDATE_SAVE;
}

static unsigned balance_begin(PetModel *p, uint32_t now)
{
    p->game.start = now;
    p->game.due = now + PET_BALANCE_MS;
    p->game.state = PET_GAME_INPUT;
    return action(p, PET_CALM, PET_FX_CUE, now, 300);
}

static unsigned balance_tick(PetModel *p, uint32_t now, unsigned elapsed_ms)
{
    static const int8_t wind[] = {0, 24, -28, 19, -38, 34, 26, -29};
    PetGame *g = &p->game;
    unsigned elapsed = now - g->start;
    unsigned dt = elapsed_ms > 60 ? 60 : elapsed_ms;
    if (elapsed < dt) dt = elapsed;
    unsigned target = elapsed / 1500;
    if (target >= sizeof(wind) / sizeof(wind[0])) target = sizeof(wind) / sizeof(wind[0]) - 1;
    g->y = wind[target];
    if (reached(now, g->control_due))
    {
        int decay = (int)(dt / 5);
        g->control += g->control > 0 ? -limit(g->control, 0, decay) : limit(-g->control, 0, decay);
    }
    g->x = limit(p->lean_x + g->y + g->control, -100, 100);
    if (reached(now, g->due))
    {
        unsigned overrun = now - g->due;
        dt = overrun < dt ? dt - overrun : 0;
    }
    if (g->x >= -24 && g->x <= 24) g->result += dt;
    if (g->x < -78 || g->x > 78) g->unstable_ms += dt;
    else g->unstable_ms = 0;
    if (g->unstable_ms < 900 && !reached(now, g->due)) return 0;
    if (g->unstable_ms < 900 && g->result >= 7000) return game_won(p, PET_NO_JOURNAL, now);
    g->state = PET_GAME_MISS;
    return action(p, PET_DIZZY, PET_FX_WARN, now, 1100);
}

static unsigned expression_round(PetModel *p, uint32_t now)
{
    PetGame *g = &p->game;
    unsigned selected = random_next(&g->rng) % PET_EXPRESSION_COUNT;
    if (g->index && selected == g->target) selected = (selected + 1) % PET_EXPRESSION_COUNT;
    g->target = selected;
    g->state = PET_GAME_INPUT;
    g->start = now;
    g->due = now + 10000;
    g->flash_key = UINT8_MAX;
    return action(p, PET_CALM, PET_FX_CUE, now, 200);
}

static unsigned expression_answer(PetModel *p, bool correct, uint32_t now)
{
    PetGame *g = &p->game;
    if (correct) ++g->result;
    g->flash_key = correct ? g->target : UINT8_MAX;
    g->state = PET_GAME_SHOW;
    g->due = now + 900;
    return action(p, correct ? pet_expression_mood[g->target] : PET_SHY,
                  correct ? PET_FX_GOOD : PET_FX_WARN, now, 900);
}

static void catch_drop(PetGame *g, uint32_t now)
{
    g->target = random_next(&g->rng) % PET_CATCH_LANES;
    g->start = now;
    g->due = now + 1740 - g->result * 82;
    g->state = PET_GAME_INPUT;
}

static void catch_move(PetGame *g, int direction, uint32_t now)
{
    g->lane = limit(g->lane + direction, 0, PET_CATCH_LANES - 1);
    g->control_due = now + 165;
}

static unsigned catch_tick(PetModel *p, uint32_t now)
{
    PetGame *g = &p->game;
    if (reached(now, g->control_due) && (p->lean_x < -20 || p->lean_x > 20))
        catch_move(g, p->lean_x < 0 ? -1 : 1, now);
    if (!reached(now, g->due)) return 0;
    bool caught = g->lane == g->target;
    if (caught && ++g->result >= PET_CATCH_GOAL) return game_won(p, PET_NO_JOURNAL, now);
    if (!caught && !--g->lives)
    {
        g->state = PET_GAME_MISS;
        return action(p, PET_SHY, PET_FX_WARN, now, 950);
    }
    catch_drop(g, now);
    return action(p, caught ? PET_HAPPY : PET_SHY, caught ? PET_FX_GOOD : PET_FX_WARN, now, 450);
}

static unsigned reaction_begin(PetModel *p, uint32_t now)
{
    p->game.state = PET_GAME_SHOW;
    p->game.due = now + 500 + random_next(&p->game.rng) % 950;
    return PET_UPDATE_VIEW;
}

static unsigned reaction_hit(PetModel *p, uint32_t stamp, uint32_t now)
{
    if (p->game.state == PET_GAME_SHOW ||
        (p->game.state == PET_GAME_INPUT && !reached(stamp, p->game.start)))
    {
        p->game.state = PET_GAME_MISS;
        return action(p, PET_SURPRISE, PET_FX_WARN, now, 650);
    }
    if (p->game.state != PET_GAME_INPUT) return 0;
    uint32_t result = stamp - p->game.start;
    p->game.result = result ? result : 1;
    if (p->game.result > 5000) { p->game.state = PET_GAME_MISS; return PET_UPDATE_VIEW; }
    if (!p->profile.best_reaction_ms || p->game.result < p->profile.best_reaction_ms)
        p->profile.best_reaction_ms = p->game.result;
    if (p->profile.reactions < 100000)
    {
        ++p->profile.reactions;
        p->profile.reaction_total_ms += p->game.result;
    }
    return game_won(p, PET_START_REACTION, now);
}

static unsigned memory_key(PetModel *p, unsigned key, uint32_t now)
{
    PetGame *g = &p->game;
    if (g->state == PET_GAME_DONE || g->state == PET_GAME_MISS)
        return enter(p, PET_MEMORY, now);
    if (g->state != PET_GAME_INPUT) return 0;
    if (key != g->sequence[g->index])
    {
        g->state = PET_GAME_MISS;
        g->result = g->length - 1;
        return action(p, PET_SURPRISE, PET_FX_WARN, now, 650);
    }
    if (++g->index < g->length)
    {
        g->flash_key = key;
        g->due = now + 150;
        p->feedback = PET_FX_MOVE;
        return PET_UPDATE_VIEW | PET_UPDATE_FEEDBACK;
    }
    if (g->length > p->profile.best_memory) p->profile.best_memory = g->length;
    g->result = g->length;
    if (g->length == PET_MEMORY_MAX) return game_won(p, PET_OPEN, now);
    remember(p, PET_OPEN, 0);
    adjust(p, PET_JOY, 4);
    g->sequence[g->length++] = random_next(&g->rng) % PET_KEY_COUNT;
    g->index = 0;
    g->state = PET_GAME_SHOW;
    g->flash_key = PET_KEY_COUNT;
    g->due = now + 650;
    return action(p, PET_HAPPY, PET_FX_GOOD, now, 500) | PET_UPDATE_SAVE;
}

static bool passable(int x, int y)
{
    return x >= 0 && y >= 0 && x < 9 && y < 9 && pet_maze[y][x] != '#';
}

static bool marble_fits(int x, int y)
{
    const int radius = 50;
    return passable((x - radius) / 256, (y - radius) / 256) &&
           passable((x + radius) / 256, (y - radius) / 256) &&
           passable((x - radius) / 256, (y + radius) / 256) &&
           passable((x + radius) / 256, (y + radius) / 256);
}

static unsigned maze_step(PetModel *p, int dx, int dy, uint32_t now)
{
    PetGame *g = &p->game;
    if (g->state != PET_GAME_INPUT) return 0;
    if (marble_fits(g->x + dx, g->y)) g->x += dx;
    else g->vx = 0;
    if (marble_fits(g->x, g->y + dy)) g->y += dy;
    else g->vy = 0;
    int x = g->x / 256, y = g->y / 256;
    if (pet_maze[y][x] == 'C')
    {
        unsigned bit = x == 5 ? 1 : 2;
        if (!(g->coins & bit))
        {
            g->coins |= bit;
            p->feedback = PET_FX_MOVE;
            return PET_UPDATE_VIEW | PET_UPDATE_FEEDBACK;
        }
    }
    if (pet_maze[y][x] != 'G') return 0;
    g->result = now - g->start;
    if (!g->result) g->result = 1;
    if (!p->profile.best_maze_ms || g->result < p->profile.best_maze_ms)
        p->profile.best_maze_ms = g->result;
    return game_won(p, PET_MOVE, now);
}

static unsigned activate_menu_item(PetModel *p, uint32_t now)
{
    const PetMenu *menu = pet_menu_for(p->character);
    return p->menu < menu->count ? enter(p, menu->pages[p->menu], now) : 0;
}

static unsigned nailong_action(PetModel *p, uint32_t now)
{
    if (p->selection == NAILONG_RANDOM - 1u) nailong_random(&p->nailong, now);
    else nailong_play(&p->nailong, p->selection + 1u, now);
    return enter(p, PET_NAILONG_STAGE, now);
}

static unsigned back(PetModel *p, uint32_t now)
{
    if (p->page == PET_NAILONG_STAGE) return enter(p, PET_NAILONG_PARK, now);
    return enter(p, p->page > PET_MENU ? PET_MENU : PET_HOME, now);
}

static unsigned dlc_key(PetModel *p, unsigned key, uint32_t now)
{
    if (key == PET_LEFT) return back(p, now);
    if (p->page == PET_NAILONG_STAGE)
        return key == PET_RIGHT ? nailong_action(p, now) : 0;
    unsigned count = p->page == PET_SELECT ? PET_CHARACTER_COUNT : NAILONG_MENU_COUNT - 1;
    if (key != PET_RIGHT)
    {
        p->selection = (p->selection + (key == PET_UP ? count - 1 : 1)) % count;
        return PET_UPDATE_VIEW;
    }
    if (p->page == PET_SELECT)
    {
        if (p->character != p->selection)
        {
            p->character = p->selection;
            p->menu = 0;
            p->feedback = PET_FX_NONE;
            if (p->character == PET_NAILONG) nailong_play(&p->nailong, NAILONG_WAVE, now);
            else nailong_play(&p->nailong, NAILONG_IDLE, now);
        }
        return enter(p, PET_HOME, now);
    }
    return nailong_action(p, now);
}

static unsigned pet_key(PetModel *p, unsigned key, uint32_t stamp, uint32_t now)
{
    if (key >= PET_KEY_COUNT) return 0;
    if (p->page >= PET_SELECT) return dlc_key(p, key, now);
    PetGame *g = &p->game;
    if (p->page == PET_WARDROBE || p->page == PET_SCENES)
    {
        bool wardrobe = p->page == PET_WARDROBE;
        if (key == PET_LEFT) return enter(p, PET_MENU, now);
        if (key == PET_RIGHT) return enter(p, PET_HOME, now);
        uint8_t *selection = wardrobe ? &p->appearance : &p->scene;
        unsigned count = wardrobe ? PET_WEAR_COUNT : PET_SCENE_COUNT;
        *selection = (*selection + (key == PET_UP ? count - 1 : 1)) % count;
        return PET_UPDATE_VIEW;
    }
    if (p->page == PET_MAGIC || p->page == PET_RESTAURANT)
    {
        bool magic = p->page == PET_MAGIC;
        if (key == PET_LEFT) return enter(p, PET_MENU, now);
        if (key == PET_RIGHT) return magic ? magic_cast(p, now) : restaurant_serve(p, now);
        unsigned count = magic ? PET_ELEMENT_COUNT : PET_DISH_COUNT;
        g->target = (g->target + (key == PET_UP ? count - 1 : 1)) % count;
        return PET_UPDATE_VIEW;
    }
    if (p->page == PET_BALANCE || p->page == PET_EXPRESSION || p->page == PET_CATCH)
    {
        if (g->state != PET_GAME_INPUT)
        {
            if (key == PET_LEFT) return enter(p, PET_MENU, now);
            if (key != PET_RIGHT || g->state == PET_GAME_SHOW) return 0;
            if (g->state != PET_GAME_READY) enter(p, p->page, now);
            if (p->page == PET_BALANCE) return balance_begin(p, now);
            if (p->page == PET_EXPRESSION) return expression_round(p, now);
            catch_drop(g, now);
            return action(p, PET_CALM, PET_FX_CUE, now, 300);
        }
        if (key != PET_LEFT && key != PET_RIGHT) return 0;
        int direction = key == PET_LEFT ? -1 : 1;
        if (p->page == PET_BALANCE)
        {
            g->control = limit(g->control + direction * 24, -72, 72);
            g->control_due = now + 850;
        }
        if (p->page == PET_CATCH && !reached(stamp, g->due)) catch_move(g, direction, now);
        return PET_UPDATE_VIEW;
    }
    if (p->page == PET_DEMO)
    {
        if (key == PET_LEFT) return enter(p, PET_MENU, now);
        unsigned count = PET_DRY + 1;
        if (key == PET_UP) p->demo = (p->demo + count - 1) % count;
        if (key == PET_DOWN) p->demo = (p->demo + 1) % count;
        unsigned fx = p->demo == PET_DIZZY || p->demo == PET_ANGRY ? PET_FX_WARN :
                      p->demo == PET_SLEEP || p->demo == PET_CALM ? PET_FX_NONE : PET_FX_GOOD;
        return action(p, p->demo, fx, now, 1850);
    }
    if (p->page == PET_MAZE)
    {
        if (p->game.state == PET_GAME_DONE) return enter(p, PET_MAZE, now);
        static const int dx[] = {0, 96, 0, -96};
        static const int dy[] = {-96, 0, 96, 0};
        return maze_step(p, dx[key], dy[key], now);
    }
    if (p->page == PET_MEMORY) return memory_key(p, key, now);
    if (p->page == PET_REACTION)
    {
        if (p->game.state == PET_GAME_READY || p->game.state >= PET_GAME_DONE)
            return reaction_begin(p, now);
        return reaction_hit(p, stamp, now);
    }
    if (p->page == PET_MENU)
    {
        unsigned count = pet_menu_for(p->character)->count;
        if (key == PET_UP) p->menu = (p->menu + count - 1) % count;
        if (key == PET_DOWN) p->menu = (p->menu + 1) % count;
        if (key == PET_LEFT) return enter(p, PET_HOME, now);
        return key == PET_RIGHT ? activate_menu_item(p, now) : PET_UPDATE_VIEW;
    }
    if (p->page != PET_HOME)
        return enter(p, key == PET_RIGHT ? PET_MENU : PET_HOME, now);
    if (key == PET_RIGHT) return enter(p, PET_MENU, now);
    if (key == PET_DOWN && p->character == PET_NAILONG) return enter(p, PET_NAILONG_PARK, now);
    if (key == PET_DOWN) return enter(p, PET_STATUS, now);
    PetEvent mapped = {stamp, 0, 0, key == PET_LEFT ? PET_FEED : PET_PETTING};
    return pet_handle(p, mapped, now);
}

static unsigned navigate(PetModel *p, unsigned direction, uint32_t stamp, uint32_t now)
{
    if (direction >= PET_KEY_COUNT) return 0;
    if (p->page == PET_HOME)
        return enter(p, p->character == PET_NAILONG && direction == PET_DOWN ? PET_NAILONG_PARK : PET_MENU, now);
    if (p->page == PET_MENU || p->page == PET_NAILONG_PARK)
    {
        uint8_t *focus = p->page == PET_MENU ? &p->menu : &p->selection;
        const PetMenu *menu = pet_menu_for(p->character);
        unsigned count = p->page == PET_MENU ? menu->count : NAILONG_MENU_COUNT - 1;
        unsigned columns = p->page == PET_MENU ? menu->columns : 2;
        unsigned item = *focus;
        if (direction == PET_UP && item >= columns) item -= columns;
        if (direction == PET_DOWN && item + columns < count) item += columns;
        if (direction == PET_LEFT && item % columns) --item;
        if (direction == PET_RIGHT && item % columns + 1 < columns && item + 1 < count) ++item;
        if (item == *focus) return 0;
        *focus = item;
        return PET_UPDATE_VIEW;
    }
    if (p->page == PET_WARDROBE || p->page == PET_SCENES || p->page == PET_MAGIC ||
        p->page == PET_RESTAURANT || p->page == PET_DEMO)
        direction = direction == PET_LEFT || direction == PET_UP ? PET_UP : PET_DOWN;
    if (p->page == PET_STATUS) return 0;
    if (p->page >= PET_SELECT)
    {
        if (p->page == PET_NAILONG_STAGE) return 0;
        direction = direction == PET_LEFT || direction == PET_UP ? PET_UP : PET_DOWN;
    }
    return pet_key(p, direction, stamp, now);
}

unsigned pet_handle(PetModel *p, PetEvent e, uint32_t now)
{
    if (e.kind == PET_MOVE)
    {
        p->lean_x = limit(e.a, -80, 80);
        p->lean_y = limit(e.b, -80, 80);
        return 0;
    }
    if (e.kind == PET_ENV)
    {
        unsigned previous = p->ambient;
        p->ambient = e.b == PET_HOT || e.b == PET_COLD || e.b == PET_DAMP || e.b == PET_DRY ? e.b : 0;
        if (p->character == PET_NAILONG) return 0;
        p->profile.value[PET_COMFORT] = limit(e.a, 0, 100);
        if (p->ambient && p->ambient != previous && p->page == PET_HOME && !p->dark && !p->glare &&
            (!p->duration || p->mood == previous || now - p->since >= p->duration))
            return action(p, p->ambient, PET_FX_NONE, now, 1050);
        if (!p->ambient && previous && p->mood == previous) p->duration = 0;
        return 0;
    }
    if (e.kind == PET_OPEN && e.a >= PET_HOME && e.a < PET_PAGE_COUNT)
        return enter(p, e.a, now);
    if (e.kind == PET_BACK) return back(p, now);
    if (e.kind == PET_NAVIGATE) return navigate(p, (unsigned)e.a, e.stamp, now);
    if (e.kind == PET_MENU_SHORTCUT && e.a >= 1)
    {
        if (p->page == PET_NAILONG_PARK || p->page == PET_NAILONG_STAGE)
        {
            if (e.a >= NAILONG_MENU_COUNT) return 0;
            p->selection = e.a - 1;
            return nailong_action(p, now);
        }
        if (p->page == PET_SELECT) return 0;
        if (e.a > pet_menu_for(p->character)->count) return 0;
        p->menu = e.a - 1;
        return activate_menu_item(p, now);
    }
    if (e.kind == PET_RESTART && p->page >= PET_MAZE && p->page <= PET_CATCH && p->page != PET_DEMO)
        return enter(p, p->page, now);
    if (e.kind == PET_KEY) return pet_key(p, (unsigned)e.a, e.stamp, now);
    if (e.kind == PET_CONFIRM)
    {
        unsigned state = p->game.state;
        if (p->page == PET_MENU) return activate_menu_item(p, now);
        if (p->page == PET_MAZE || p->page == PET_MEMORY)
            return state >= PET_GAME_DONE ? enter(p, p->page, now) : 0;
        if ((p->page == PET_BALANCE || p->page == PET_CATCH) && state == PET_GAME_INPUT) return 0;
        return pet_key(p, PET_RIGHT, e.stamp, now);
    }
    if (e.kind == PET_STYLE && p->character == PET_ORIGINAL && (unsigned)e.a < PET_STYLE_COUNT)
    {
        p->profile.style = e.a;
        return PET_UPDATE_VIEW | PET_UPDATE_SAVE;
    }
    if (e.kind == PET_START_REACTION && p->page == PET_REACTION)
        return reaction_begin(p, now);
    if (p->page == PET_REACTION && (e.kind == PET_NEAR || e.kind == PET_WAVE))
        return reaction_hit(p, e.stamp, now);
    if (e.kind == PET_DARK) p->dark = 1;
    if (e.kind == PET_LIGHT) p->dark = 0;
    if (e.kind == PET_GLARE) p->glare = e.a != 0;
    if (p->character == PET_NAILONG && (p->page == PET_HOME || p->page == PET_NAILONG_STAGE))
    {
        unsigned move = NAILONG_IDLE;
        switch (e.kind)
        {
        case PET_FEED: move = NAILONG_LAUGH; break;
        case PET_PETTING: case PET_NEAR: case PET_WAVE: move = NAILONG_WAVE; break;
        case PET_DARK: move = NAILONG_SIT; break;
        case PET_CLAP: move = NAILONG_SURPRISE; break;
        case PET_SHAKE: move = NAILONG_DIZZY; break;
        case PET_NAILONG_PLAY:
            if ((unsigned)e.a < NAILONG_ACTION_COUNT)
            {
                nailong_play(&p->nailong, e.a, now);
                return PET_UPDATE_VIEW;
            }
            return 0;
        default: break;
        }
        if (move != NAILONG_IDLE)
        {
            if (p->page == PET_NAILONG_STAGE && e.kind != PET_SHAKE) return 0;
            if (p->nailong.action == NAILONG_IDLE || e.kind == PET_SHAKE ||
                e.kind == PET_PETTING || e.kind == PET_FEED)
                nailong_play(&p->nailong, move, now);
            return PET_UPDATE_VIEW;
        }
        if (p->page == PET_HOME) return 0;
    }
    if (p->page == PET_EXPRESSION && p->game.state == PET_GAME_INPUT &&
        e.kind == expression_input[p->game.target] && (e.kind != PET_GLARE || e.a) &&
        reached(e.stamp, p->game.start) && !reached(e.stamp, p->game.due))
        return expression_answer(p, true, now);
    if (p->page == PET_MAGIC)
    {
        unsigned element = p->game.target;
        if ((element == PET_ELEMENT_FIRE && e.kind == PET_SHAKE) ||
            (element == PET_ELEMENT_WATER && (e.kind == PET_NEAR || e.kind == PET_WAVE)) ||
            (element == PET_ELEMENT_THUNDER && e.kind == PET_CLAP) ||
            (element == PET_ELEMENT_ICE && e.kind == PET_DARK))
            return magic_cast(p, now);
    }
    if (e.kind == PET_GLARE)
    {
        if (p->page == PET_HOME && p->glare && !p->dark)
            return action(p, PET_BRIGHT, PET_FX_NONE, now, 880);
        if (!p->glare && p->mood == PET_BRIGHT) p->duration = 0;
        return PET_UPDATE_VIEW;
    }
    if (p->page == PET_MAZE && e.kind == PET_SHAKE)
        return action(p, PET_HAPPY, PET_FX_GOOD, now, 750);
    if (p->page != PET_HOME) return 0;
    p->last_input = now;
    switch (e.kind)
    {
    case PET_FEED:
        adjust(p, PET_FOOD, 15);
        adjust(p, PET_JOY, 3);
        remember(p, PET_FEED, 3);
        return action(p, PET_EAT, PET_FX_GOOD, now, 1050) | PET_UPDATE_SAVE;
    case PET_PETTING:
    case PET_WAVE:
    case PET_NEAR:
    {
        unsigned style = pet_personality(&p->profile);
        adjust(p, PET_BOND, 2);
        adjust(p, PET_JOY, 4);
        adjust(p, PET_STRESS, -3);
        remember(p, e.kind, e.kind == PET_WAVE ? 2 : e.kind == PET_NEAR ? 3 : 0);
        unsigned mood = style == PET_QUIET ? PET_SHY : style == PET_INQUISITIVE ? PET_CURIOUS :
                        style == PET_SOCIAL ? PET_SHY : PET_HAPPY;
        return action(p, mood, PET_FX_GOOD, now, style == PET_PLAYFUL ? 1750 : 1200) |
               PET_UPDATE_SAVE;
    }
    case PET_DARK:
        adjust(p, PET_ENERGY, 6);
        adjust(p, PET_STRESS, -8);
        remember(p, e.kind, 1);
        return action(p, PET_SLEEP, PET_FX_SLEEP, now, 900) | PET_UPDATE_SAVE;
    case PET_LIGHT:
        return action(p, PET_CURIOUS, PET_FX_NONE, now, 700);
    case PET_SHAKE:
        p->shakes = p->shakes && now - p->last_shake < 3200 ? (uint8_t)((p->shakes < 3 ? p->shakes + 1 : 3)) : 1;
        p->last_shake = now;
        adjust(p, PET_STRESS, p->shakes >= 3 ? 15 : 5);
        remember(p, e.kind, 2);
        return action(p, p->shakes >= 3 ? PET_ANGRY : PET_DIZZY, PET_FX_WARN, now, 1200) |
               PET_UPDATE_SAVE;
    case PET_CLAP:
        remember(p, e.kind, 2);
        return action(p, PET_SURPRISE, PET_FX_NONE, now, 930) | PET_UPDATE_SAVE;
    default: return 0;
    }
}

unsigned pet_tick(PetModel *p, uint32_t now, uint32_t elapsed_ms)
{
    if (p->character == PET_NAILONG && p->page == PET_HOME)
        return nailong_tick(&p->nailong, now, !p->dark) ? PET_UPDATE_VIEW : 0;
    if (p->page == PET_NAILONG_STAGE)
        return nailong_tick(&p->nailong, now, false) ? PET_UPDATE_VIEW : 0;
    PetGame *g = &p->game;
    if (p->page == PET_BALANCE && g->state == PET_GAME_INPUT) return balance_tick(p, now, elapsed_ms);
    if (p->page == PET_CATCH && g->state == PET_GAME_INPUT) return catch_tick(p, now);
    if (p->page == PET_EXPRESSION && reached(now, g->due))
    {
        if (g->state == PET_GAME_INPUT) return expression_answer(p, false, now);
        if (g->state == PET_GAME_SHOW)
        {
            if (++g->index < PET_EXPRESSION_ROUNDS) return expression_round(p, now);
            if (g->result >= 3) return game_won(p, PET_NO_JOURNAL, now);
            g->state = PET_GAME_MISS;
            return action(p, PET_SHY, PET_FX_WARN, now, 1000);
        }
    }
    if ((p->page == PET_MAGIC || p->page == PET_RESTAURANT) &&
        g->state == PET_GAME_SHOW && reached(now, g->due))
    {
        g->state = PET_GAME_READY;
        return action(p, PET_CALM, PET_FX_NONE, now, 0);
    }
    if (p->page == PET_MAZE && g->state == PET_GAME_INPUT)
    {
        int x = p->lean_x, y = p->lean_y;
        if (x > -6 && x < 6) x = 0;
        if (y > -6 && y < 6) y = 0;
        g->vx = limit((int)(g->vx * 13 / 16) + x / 3, -92, 92);
        g->vy = limit((int)(g->vy * 13 / 16) + y / 3, -92, 92);
        uint32_t dt = elapsed_ms > 38 ? 38 : elapsed_ms;
        return maze_step(p, g->vx * (int)dt / 20, g->vy * (int)dt / 20, now);
    }
    if (p->page == PET_MEMORY && g->state == PET_GAME_SHOW && reached(now, g->due))
    {
        if (g->flash_key < PET_KEY_COUNT)
        {
            g->flash_key = PET_KEY_COUNT;
            g->due = now + (g->length == 1 ? 160u : 195u - 5u * g->length);
            return PET_UPDATE_VIEW;
        }
        if (g->index < g->length)
        {
            g->flash_key = g->sequence[g->index++];
            g->due = now + 500u - 18u * g->length;
            p->feedback = PET_FX_CUE;
            return PET_UPDATE_VIEW | PET_UPDATE_FEEDBACK;
        }
        g->state = PET_GAME_INPUT;
        g->index = 0;
        return PET_UPDATE_VIEW;
    }
    if (p->page == PET_MEMORY && g->state == PET_GAME_INPUT &&
        g->flash_key < PET_KEY_COUNT && reached(now, g->due))
    {
        g->flash_key = PET_KEY_COUNT;
        return PET_UPDATE_VIEW;
    }
    if (p->page == PET_REACTION && g->state == PET_GAME_SHOW && reached(now, g->due))
    {
        g->state = PET_GAME_INPUT;
        g->start = now;
        p->feedback = PET_FX_CUE;
        return PET_UPDATE_VIEW | PET_UPDATE_FEEDBACK;
    }
    if (p->page == PET_REACTION && g->state == PET_GAME_INPUT && now - g->start > 5000)
    {
        g->state = PET_GAME_MISS;
        return PET_UPDATE_VIEW;
    }
    if (p->page == PET_HOME && (!p->duration || now - p->since >= p->duration))
    {
        unsigned mood = p->dark ? PET_SLEEP : p->glare ? PET_BRIGHT : p->ambient ? p->ambient :
                        p->profile.value[PET_STRESS] >= 65 ? PET_SHY :
                        pet_score(&p->profile) >= 85 ? PET_HAPPY : PET_CALM;
        if (mood == PET_CALM && now - p->last_input > 12000)
        {
            p->last_input = now;
            return action(p, PET_CURIOUS, PET_FX_NONE, now, 800);
        }
        if (mood != p->mood) return action(p, mood, PET_FX_NONE, now, 0);
    }
    return 0;
}
