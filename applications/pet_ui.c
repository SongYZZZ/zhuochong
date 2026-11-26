#include "pet_ui.h"
#include "pet_voice.h"
#include "pet_assets.h"
#include "nailong_assets.h"
#include "pet_volume.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SIDE PET_LCD_SIDE
#define ROWS 12
#define COLOR(r, g, b) ((uint16_t)(((r) >> 3) << 11 | ((g) >> 2) << 5 | ((b) >> 3)))

typedef struct {
    int y, rows, height;
    uint16_t *pixels;
} Band;

typedef struct {
    uint16_t ink, soft, card, edge, accent, top, bottom;
} Theme;

typedef struct {
    int cx, cy, du, dv, xu, xv;
    unsigned mood, eyelid;
    uint32_t phase;
} Pose;

static uint16_t buffer[SIDE * ROWS];

static const Theme daylight = {
    COLOR(21, 54, 64), COLOR(69, 102, 108), COLOR(253, 255, 250),
    COLOR(202, 225, 215), COLOR(20, 125, 107), COLOR(243, 250, 246), COLOR(203, 231, 222)
};
static const Theme moonlight = {
    COLOR(228, 244, 252), COLOR(167, 197, 218), COLOR(32, 55, 81),
    COLOR(59, 90, 114), COLOR(129, 231, 213), COLOR(21, 37, 65), COLOR(39, 72, 100)
};
static const Theme custard = {
    COLOR(75, 42, 23), COLOR(117, 74, 44), COLOR(255, 249, 227),
    COLOR(222, 178, 108), COLOR(160, 75, 28), COLOR(255, 246, 210), COLOR(248, 205, 136)
};
static const Theme amber_night = {
    COLOR(255, 241, 210), COLOR(224, 195, 152), COLOR(79, 50, 38),
    COLOR(117, 77, 50), COLOR(255, 189, 106), COLOR(61, 37, 33), COLOR(110, 66, 43)
};
static const uint16_t turquoise = COLOR(45, 175, 148), amber = COLOR(247, 190, 85);
static const uint16_t pink = COLOR(233, 108, 136), lilac = COLOR(140, 113, 215);

static const char *const moods[] = {
    "自在", "开心", "撒娇", "睡觉", "眩晕", "生气", "惊讶", "吃东西", "好热",
    "有点冷", "好奇", "好刺眼", "有点闷", "太干了"
};
static const char *const labels[] = {"饱腹", "精力", "快乐", "亲密", "舒适", "压力"};
static const uint16_t metric_color[] = {
    COLOR(243, 162, 91), COLOR(72, 157, 222), COLOR(232, 119, 153),
    COLOR(148, 119, 221), COLOR(45, 175, 148), COLOR(212, 112, 96)
};
static const char *const arrows[] = {"↑", "→", "↓", "←"};
static const char *const characters[] = {"星火小龙", "奶蛙"};
static const char *const nailong_actions[] = {
    "待机", "捧腹大笑", "挥手打招呼", "奶蛙散步", "得意叉腰", "坐下休息", "惊讶表情", "晕乎乎"
};

static int clamp(int n, int lo, int hi)
{
    if (n < lo) return lo;
    if (n > hi) return hi;
    return n;
}

static uint16_t blend(uint16_t background, uint16_t fill, unsigned a)
{
    if (a == 15) return fill;
    unsigned b = 15 - a;
    unsigned r = (((background >> 11) * b + (fill >> 11) * a + 7) / 15) << 11;
    unsigned g = (((background >> 5 & 63) * b + (fill >> 5 & 63) * a + 7) / 15) << 5;
    unsigned bl = ((background & 31) * b + (fill & 31) * a + 7) / 15;
    return (uint16_t)(r | g | bl);
}

static unsigned coverage(const uint8_t *packed, unsigned index)
{
    return (packed[index >> 1] >> ((index & 1u) * 4)) & 15u;
}

static void dot(Band *band, int x, int y, uint16_t color, unsigned a)
{
    if (x >= 0 && x < SIDE && y >= band->y && y < band->y + band->rows && a)
    {
        uint16_t *p = &band->pixels[(y - band->y) * SIDE + x];
        *p = blend(*p, color, a);
    }
}

static void span(Band *band, int x0, int x1, int y, uint16_t color)
{
    int start = clamp(x0, 0, SIDE), end = clamp(x1, 0, SIDE);
    uint16_t *dst = band->pixels + (y - band->y) * SIDE;
    for (int x = start; x < end; ++x) dst[x] = color;
}

static void rect(Band *band, int x, int y, int w, int h, int r, uint16_t color)
{
    int start = y > band->y ? y : band->y;
    int end = y + h < band->y + band->rows ? y + h : band->y + band->rows;
    for (int yy = start; yy < end; ++yy)
    {
        int d = yy < y + r ? y + r - yy - 1 : yy > y + h - 1 - r ? yy - (y + h - r) : 0;
        int inset = 0;
        while ((r - inset) * (r - inset) + d * d > r * r) ++inset;
        span(band, x + inset, x + w - inset, yy, color);
    }
}

static void ellipse(Band *band, int cx, int cy, int rx, int ry, uint16_t color)
{
    if (cy + ry < band->y || cy - ry >= band->y + band->rows) return;
    int ry2 = ry * ry, rx2 = rx * rx;
    for (int y = clamp(cy - ry, band->y, band->y + band->rows);
         y <= cy + ry && y < band->y + band->rows; ++y)
    {
        int d = y - cy;
        int reach = (int)sqrtf((float)(ry2 - d * d) * rx2 / ry2);
        span(band, cx - reach, cx + reach + 1, y, color);
    }
}

static void star(Band *b, int x, int y, int r, uint16_t color)
{
    for (int yy = -r; yy <= r; ++yy)
        for (int xx = -r; xx <= r; ++xx)
        {
            int ax = xx < 0 ? -xx : xx, ay = yy < 0 ? -yy : yy;
            if (ax + ay <= r && (ax * ay <= r / 2 || ax + ay <= r / 2))
                dot(b, x + xx, y + yy, color, 15);
        }
}

static unsigned next_code(const unsigned char **text)
{
    unsigned first = *(*text)++;
    if (first < 128) return first;
    unsigned second = *(*text)++ & 63u;
    if (first < 224) return (first & 31u) << 6 | second;
    return (first & 15u) << 12 | second << 6 | (*(*text)++ & 63u);
}

static const MimoGlyph *glyph(unsigned code, unsigned face)
{
    const MimoGlyph *base = &mimo_glyphs[face * MIMO_GLYPHS];
    int lo = 0, hi = MIMO_GLYPHS;
    while (lo < hi)
    {
        int mid = (lo + hi) / 2;
        if (base[mid].code < code) lo = mid + 1;
        else hi = mid;
    }
    return lo < MIMO_GLYPHS && base[lo].code == code ? &base[lo] : &base['?' - ' '];
}

static const uint8_t font_heights[] = {15, 17, 19, 25, 31};

static int width(const char *text, unsigned face)
{
    const unsigned char *p = (const unsigned char *)text;
    int count = 0;
    while (*p) count += glyph(next_code(&p), face)->advance;
    return count;
}

static void write_text(Band *band, int x, int y, const char *text, unsigned face, uint16_t color)
{
    int height = font_heights[face];
    if (y + height <= band->y || y >= band->y + band->rows) return;
    const unsigned char *p = (const unsigned char *)text;
    int y0 = clamp(band->y - y, 0, height);
    int y1 = clamp(band->y + band->rows - y, 0, height);
    while (*p && x < SIDE)
    {
        const MimoGlyph *g = glyph(next_code(&p), face);
        for (int yy = y0; yy < y1; ++yy)
        {
            unsigned offset = g->offset + yy * g->width;
            for (int xx = 0; xx < g->width; ++xx)
                dot(band, x + xx, y + yy, color, coverage(mimo_font, offset + xx));
        }
        x += g->advance;
    }
}

static void center(Band *band, int x, int y, const char *label, unsigned font, uint16_t col)
{
    if (y + font_heights[font] <= band->y || y >= band->y + band->rows) return;
    write_text(band, x - width(label, font) / 2, y, label, font, col);
}

static const char *page_title(unsigned page)
{
    static const char *const names[PET_PAGE_COUNT] = {
        [PET_HOME] = "SparkLife", [PET_MENU] = "互动菜单", [PET_STATUS] = "科学实验室",
        [PET_MAZE] = "体感迷宫", [PET_MEMORY] = "灯光记忆", [PET_REACTION] = "隔空反应",
        [PET_DEMO] = "动作展台", [PET_MAGIC] = "元素魔法", [PET_RESTAURANT] = "美食餐厅",
        [PET_BALANCE] = "平衡挑战", [PET_EXPRESSION] = "表情挑战", [PET_CATCH] = "水果接接乐",
        [PET_WARDROBE] = "宠物换装", [PET_SCENES] = "场景选择", [PET_VOICE] = "AI 语音对话",
        [PET_SELECT] = "切换宠物", [PET_NAILONG_PARK] = "奶蛙乐园", [PET_NAILONG_STAGE] = "奶蛙乐园"
    };
    return page < PET_PAGE_COUNT && names[page] ? names[page] : names[PET_HOME];
}

static void header(Band *b, const PetDisplay *d, const Theme *t)
{
    if (b->y >= 31) return;
    ellipse(b, 16, 15, 4, 4, t->accent);
    const char *title = page_title(d->pet.page);
    if (d->pet.page == PET_HOME && d->pet.character == PET_NAILONG) title = "奶蛙来袭";
    if (d->pet.page == PET_MENU) title = d->pet.character == PET_NAILONG ? "奶蛙菜单" : "小龙菜单";
    write_text(b, 26, 6, title, 2, t->ink);
    char date[18];
    if (d->simulated)
        snprintf(date, sizeof(date), "%s", "演示");
    else if (d->hour < 24)
        snprintf(date, sizeof(date), "%02u:%02u", d->hour, d->minute);
    else
        snprintf(date, sizeof(date), "%s", d->store == 1 ? "已连接" : "星火一号");
    write_text(b, 228 - width(date, 0), 9, date, 0, t->soft);
    rect(b, 12, 29, 216, 1, 0, t->edge);
}

static void footer(Band *b, const Theme *t, const char *label, const char *hint)
{
    const bool tall = b->height == PET_LCD_PORTRAIT;
    int top = b->height - (tall ? 40 : 26);
    rect(b, 0, top, SIDE, b->height - top, 0, t->card);
    rect(b, 0, top, SIDE, 1, 0, t->edge);
    center(b, 120, top + (tall && !hint ? 12 : 5), label, 0, t->soft);
    if (tall && hint) center(b, 120, top + 22, hint, 0, t->soft);
}

static Pose pose(const PetDisplay *d)
{
    const PetModel *p = &d->pet;
    const bool tall = d->height == PET_LCD_PORTRAIT;
    const bool dining = p->page == PET_RESTAURANT && p->game.state == PET_GAME_SHOW;
    uint32_t age = d->now - p->since;
    unsigned mood = p->mood;
    float angle = p->lean_x * 0.0062f;
    int bob = (int)(sinf(d->now % 3600 * 0.00174533f) * (mood == PET_SLEEP ? 1.0f : 2.5f));
    float zoom = (tall ? 1.34f : 0.98f) - fabsf(angle) * 0.27f;
    float pitch = 1.0f + p->lean_y * 0.0013f;
    if ((mood == PET_HAPPY || mood == PET_CURIOUS) && p->duration && age < 650)
        bob -= (int)(sinf(age * 0.0048332f) * 12);
    if (mood == PET_DIZZY || mood == PET_ANGRY)
    {
        angle += 0.20f * sinf(age * 0.025f);
        bob -= 4;
    }
    if (mood == PET_EAT || (dining && age < 820))
    {
        pitch += 0.06f * sinf(age * 0.028f);
        bob -= 2;
    }
    if (mood == PET_SURPRISE && age < 500)
    {
        zoom += 0.06f * sinf(age * 0.00628319f);
        bob -= 5;
    }
    if (mood == PET_HOT || mood == PET_DAMP) { pitch *= 0.94f; bob += 4; }
    if (mood == PET_BRIGHT) { angle -= 0.07f; zoom *= 0.97f; }
    if (mood == PET_DRY || mood == PET_COLD)
    {
        bob += (int)(sinf(age * 0.029f) * 2.5f);
        angle += 0.045f * sinf(age * 0.046f);
    }
    unsigned blink = (d->now + 650) % 4027u < 120u ? 1 : 0;
    if (mood == PET_SLEEP) blink = 1;
    if (mood == PET_DIZZY) blink = 2;
    if (mood == PET_ANGRY || mood == PET_BRIGHT) blink = 3;
    if (mood == PET_HOT || mood == PET_DAMP) blink = age % 1300 < 580 ? 1 : blink;
    if (mood == PET_SHY && age % 700 < 240) blink = 1;
    float c = cosf(angle) * 1024.0f, s = sinf(angle) * 1024.0f;
    int x = 120 + p->lean_x / (tall ? 6 : 4);
    int y = (tall ? 145 : 107) + p->lean_y / 9 + bob;
    return (Pose){x, y, (int)(c / zoom), (int)(-s / (zoom * pitch)),
                  (int)(s / zoom), (int)(c / (zoom * pitch)), mood, blink, age};
}

static uint16_t expression(const Pose *p, int x, int y, uint16_t original)
{
    if (!p->eyelid) return original;
    for (unsigned i = 0; i < (p->mood == PET_SLEEP ? 3u : 2u); ++i)
    {
        MimoFeature f = mimo_face[i];
        int dx = x - f.x, dy = y - f.y;
        if (dx < -f.rx || dx > f.rx || dy < -f.ry || dy > f.ry) continue;
        if (dx * dx * f.ry * f.ry + dy * dy * f.rx * f.rx >
            f.rx * f.rx * f.ry * f.ry) continue;
        uint16_t above = mimo_rgb[(f.y - f.ry - 3) * MIMO_WIDTH + x];
        uint16_t below = mimo_rgb[(f.y + f.ry + 3) * MIMO_WIDTH + x];
        if (i < 2) below = mimo_rgb[(f.y + f.ry + 3) * MIMO_WIDTH + f.x];
        uint16_t skin = blend(above, below, (unsigned)((dy + f.ry) * 15 / (2 * f.ry)));
        if (i == 2)
            return (dx >= -3 && dx <= 3 && dy >= 0 && dy <= 2) ? COLOR(34, 103, 116) : skin;
        int line = dx * dx / (2 * f.rx) - 1;
        if (p->eyelid == 2 && dx >= -5 && dx <= 5 && dy >= -5 && dy <= 5 &&
            (abs(dx - dy) <= 1 || abs(dx + dy) <= 1))
            return COLOR(16, 63, 89);
        if (p->eyelid != 2 && abs(dx) < f.rx - 2)
        {
            if (p->eyelid == 3) line = (i == 0 ? dx : -dx) / 3 + 1;
            if (abs(dy - line) <= 1) return COLOR(16, 73, 94);
        }
        return skin;
    }
    return original;
}

static void dragon(Band *b, const Pose *p)
{
    const bool tall = b->height == PET_LCD_PORTRAIT;
    const int bottom = tall ? 252 : 191;
    const int half_width = tall ? 118 : 96;
    int y0 = clamp(b->y, 32, bottom), y1 = clamp(b->y + b->rows, 32, bottom);
    int x0 = clamp(p->cx - half_width, 0, SIDE), x1 = clamp(p->cx + half_width + 1, 0, SIDE);
    for (int y = y0; y < y1; ++y)
    {
        int u = MIMO_WIDTH * 512 + (x0 - p->cx) * p->du + (y - p->cy) * p->xu;
        int v = MIMO_HEIGHT * 512 + (x0 - p->cx) * p->dv + (y - p->cy) * p->xv;
        uint16_t *dest = &b->pixels[(y - b->y) * SIDE + x0];
        for (int x = x0; x < x1; ++x, u += p->du, v += p->dv, ++dest)
        {
            unsigned source_x = (unsigned)u >> 10, source_y = (unsigned)v >> 10;
            if (source_x >= MIMO_WIDTH || source_y >= MIMO_HEIGHT) continue;
            unsigned index = source_y * MIMO_WIDTH + source_x;
            unsigned alpha = coverage(mimo_alpha, index);
            if (!alpha) continue;
            uint16_t color = mimo_rgb[index];
            if (p->eyelid && source_y > 34 && source_y < 88)
                color = expression(p, source_x, source_y, color);
            *dest = blend(*dest, color, alpha);
        }
    }
}

static void scenery(Band *b, const Theme *t, const PetDisplay *d, const Pose *p)
{
    const bool night = t == &moonlight || t == &amber_night;
    if (b->height == PET_LCD_PORTRAIT)
    {
        const bool garden = !night && (d->pet.scene == PET_SCENE_GARDEN ||
              (d->pet.scene == PET_SCENE_COTTAGE && (d->pet.glare || d->lux10 >= 1800)));
        const bool park = !night && d->pet.scene == PET_SCENE_PARK;
        const uint16_t floor = night ? COLOR(31, 60, 89) : park ? COLOR(224, 193, 236)
                              : garden ? COLOR(165, 219, 181) : COLOR(239, 218, 189);
        const uint16_t wall = night ? COLOR(28, 47, 77) : park ? COLOR(247, 222, 238)
                             : garden ? COLOR(218, 244, 239) : COLOR(252, 242, 225);
        rect(b, 0, 31, SIDE, 183, 0, wall);
        rect(b, 0, 214, SIDE, 42, 0, floor);
        rect(b, 0, 214, SIDE, 2, 0, blend(floor, t->soft, 4));
        ellipse(b, 120, 222, 105, 20, blend(floor, t->card, 5));
        ellipse(b, p->cx, 230, 73, 9, blend(floor, t->ink, 4));
        if (!garden && !park)
        {
            rect(b, 15, 47, 69, 80, 16, blend(wall, t->edge, 10));
            rect(b, 20, 52, 59, 70, 12, night ? COLOR(52, 83, 123) : COLOR(170, 218, 230));
            ellipse(b, 44, 71, 9, 9, night ? COLOR(242, 224, 176) : amber);
            if (night) ellipse(b, 48, 67, 8, 8, COLOR(52, 83, 123));
            rect(b, 48, 53, 2, 67, 0, blend(wall, t->edge, 10));
            rect(b, 22, 91, 55, 2, 0, blend(wall, t->edge, 10));
            rect(b, 15, 118, 70, 7, 3, blend(wall, t->edge, 9));
            rect(b, 191, 172, 17, 14, 4, COLOR(208, 145, 116));
            ellipse(b, 190, 167, 7, 6, turquoise);
            ellipse(b, 202, 165, 8, 5, blend(turquoise, wall, 3));
        }
        else if (garden)
        {
            ellipse(b, 188, 66, 15, 15, COLOR(255, 225, 151));
            ellipse(b, 41, 104, 31, 9, COLOR(243, 252, 250));
            ellipse(b, 37, 96, 15, 12, COLOR(243, 252, 250));
            ellipse(b, 28, 219, 25, 16, COLOR(128, 201, 166));
            ellipse(b, 204, 221, 35, 15, COLOR(142, 212, 167));
        }
        else
        {
            const uint16_t flags[] = {pink, amber, turquoise, lilac};
            for (unsigned i = 0; i < 9; ++i)
            {
                int x = 15 + i * 26;
                int y = 51 + (i < 5 ? i : 8 - i) * 4;
                rect(b, x - 9, y - 3, 26, 2, 0, blend(wall, t->ink, 5));
                for (int row = 0; row < 10; ++row)
                    rect(b, x - 7 + row / 2, y + row, 14 - row, 1, 0, flags[i % 4]);
            }
            ellipse(b, 26, 224, 20, 9, COLOR(235, 160, 196));
            ellipse(b, 202, 226, 26, 11, COLOR(237, 174, 203));
        }
        for (unsigned i = 0; i < 5; ++i)
        {
            int x = i % 2 == 0 ? 208 - (int)i * 5 : 30 + (int)i * 3;
            int y = 71 + (int)i * 29 + (int)((d->now / 125 + i) % 3);
            star(b, x, y, i % 2 ? 3 : 5, night ? COLOR(234, 217, 164) : COLOR(255, 250, 222));
        }
        return;
    }
    ellipse(b, 120, 109, 86, 62, blend(t->bottom, t->card, 9));
    ellipse(b, 120, 110, 78, 55, blend(t->bottom, t->card, 11));
    ellipse(b, 120, 171, 97, 16, blend(t->bottom, t->card, 3));
    ellipse(b, p->cx, 175, 61, 9, blend(t->bottom, t->soft, 4));
    ellipse(b, p->cx, 175, 48, 6, blend(t->bottom, t->soft, 6));
    unsigned phase = d->now / 130;
    for (unsigned i = 0; i < 7; ++i)
    {
        int x = i % 2 ? 198 + (int)i * 3 : 27 - (int)i * 2;
        int y = 55 + (int)i * 16 + (int)((phase + i) % 3);
        star(b, x, y, i % 3 == 0 ? 4 : 2, night ? COLOR(232, 212, 163) : COLOR(251, 255, 247));
    }
    if (night)
    {
        ellipse(b, 196, 55, 10, 10, amber);
        ellipse(b, 201, 51, 8, 8, blend(t->bottom, t->card, 9));
    }
    else
    {
        ellipse(b, 197, 55, 10, 10, COLOR(252, 224, 147));
        ellipse(b, 195, 52, 5, 4, COLOR(255, 240, 185));
    }
}

static void mood_fx(Band *b, const Pose *p)
{
    unsigned age = p->phase;
    if (p->mood == PET_SLEEP)
    {
        int drift = (int)(age / 180 % 8);
        write_text(b, 165, 78 - drift, "z", 0, COLOR(189, 217, 237));
        write_text(b, 179, 62 - drift, "Z", 2, COLOR(200, 222, 249));
    }
    if (p->mood == PET_HAPPY || p->mood == PET_SHY || p->mood == PET_CURIOUS)
    {
        int drift = (int)(age / 85 % 13);
        star(b, p->cx + 60, 89 - drift, 7, pink);
        star(b, p->cx - 65, 108 + drift, 4, amber);
        star(b, p->cx + 47, 52 + drift, 4, amber);
    }
    if (p->mood == PET_DIZZY || p->mood == PET_ANGRY)
    {
        for (int i = 0; i < 3; ++i)
        {
            float a = age * 0.009f + i * 2.094f;
            star(b, p->cx + (int)(57 * cosf(a)), 55 + (int)(13 * sinf(a)), 6, amber);
        }
    }
    if (p->mood == PET_EAT)
    {
        ellipse(b, p->cx + 59, 145 - age / 65 % 12, 5, 5, amber);
        ellipse(b, p->cx - 45, 132 + age / 45 % 11, 3, 3, amber);
        star(b, p->cx + 43, 123, 4, amber);
    }
    if (p->mood == PET_HOT || p->mood == PET_DAMP)
    {
        int y = 94 + age / 35 % 40;
        ellipse(b, p->cx + 68, y, 3, 6, COLOR(76, 181, 226));
        dot(b, p->cx + 67, y - 1, COLOR(215, 246, 253), 15);
    }
    if (p->mood == PET_BRIGHT)
    {
        star(b, p->cx + 67, 71, 9, amber);
        star(b, p->cx + 80, 90, 5, amber);
    }
    if (p->mood == PET_COLD || p->mood == PET_DRY)
    {
        int drift = age / 70 % 12;
        star(b, p->cx - 56 + drift, 96 - drift, 5, p->mood == PET_COLD ? COLOR(116, 190, 230) : amber);
        star(b, p->cx + 64 + drift, 121 - drift, 3, p->mood == PET_COLD ? COLOR(116, 190, 230) : amber);
    }
    if (p->mood == PET_SURPRISE)
    {
        write_text(b, p->cx + 65, 86, "!", 3, lilac);
    }
}

static const char *const rooms[] = {"随光小屋", "精灵花园", "星空卧室", "缤纷乐园"};
static const char *const wear[] = {"原始装扮", "魔法帽", "星星眼镜", "小皇冠", "围巾", "耳机"};

static void dress(Band *b, const Pose *p, unsigned item)
{
    int x = p->cx, y = p->cy;
    bool tall = b->height == PET_LCD_PORTRAIT;
    int head = y - (tall ? 76 : 57), eyes = y - (tall ? 17 : 13);
    if (item == PET_WEAR_HAT)
    {
        for (int i = 0; i < 21; ++i)
            rect(b, x - i, head - 8 + i, i * 2 + 1, 1, 0, lilac);
        rect(b, x - 24, head + 12, 48, 4, 2, COLOR(86, 59, 141));
        star(b, x + 3, head + 6, 5, amber);
    }
    if (item == PET_WEAR_GLASSES)
    {
        ellipse(b, x - 27, eyes, 17, 13, lilac);
        ellipse(b, x + 27, eyes, 17, 13, lilac);
        ellipse(b, x - 27, eyes, 14, 10, COLOR(58, 89, 155));
        ellipse(b, x + 27, eyes, 14, 10, COLOR(58, 89, 155));
        rect(b, x - 10, eyes - 2, 20, 3, 1, lilac);
        star(b, x - 28, eyes, 5, amber);
        star(b, x + 28, eyes, 5, amber);
    }
    if (item == PET_WEAR_CROWN)
    {
        rect(b, x - 21, head + 9, 42, 11, 3, amber);
        for (int i = -1; i <= 1; ++i)
        {
            rect(b, x + i * 15 - 4, head + 2, 8, 12, 2, amber);
            ellipse(b, x + i * 15, head + 1, 3, 3, pink);
        }
        star(b, x, head + 14, 4, COLOR(255, 241, 162));
    }
    if (item == PET_WEAR_SCARF)
    {
        rect(b, x - 32, y + 39, 64, 12, 5, pink);
        rect(b, x + 17, y + 47, 12, 21, 4, pink);
        rect(b, x + 17, y + 58, 12, 3, 1, amber);
    }
    if (item == PET_WEAR_HEADPHONES)
    {
        for (int i = 0; i < 13; ++i)
            rect(b, x - 40 - i / 2, head + 10 + i, 80 + i, 1, 0, lilac);
        rect(b, x - 54, eyes - 16, 12, 30, 5, lilac);
        rect(b, x + 42, eyes - 16, 12, 30, 5, lilac);
    }
}

static void pet_stage(Band *b, const PetDisplay *d, const Theme *t, const Pose *p)
{
    if (b->y + b->rows <= 30 || b->y >= (b->height == PET_LCD_PORTRAIT ? 249 : 187)) return;
    scenery(b, t, d, p);
    dragon(b, p);
    dress(b, p, d->pet.appearance);
    mood_fx(b, p);
}

static void home(Band *b, const PetDisplay *d, const Theme *t, const Pose *p)
{
    const bool tall = b->height == PET_LCD_PORTRAIT;
    int summary = tall ? 249 : 187;
    pet_stage(b, d, t, p);
    if (b->y + b->rows <= summary) return;
    rect(b, 12, summary, 216, 24, 11, t->card);
    ellipse(b, 24, summary + 12, 3, 3, p->mood == PET_DIZZY || p->mood == PET_HOT ? pink : turquoise);
    const char *mood = moods[p->mood];
    write_text(b, 32, summary + 5, mood, 1, t->ink);
    if (d->pet.page == PET_DEMO)
    {
        write_text(b, 148, summary + 7, "即时预览", 0, t->soft);
        footer(b, t, tall ? "方向键换动作    OK 重播" : "↑ ↓ 换动作   → 重播   ← 菜单",
               "0 返回菜单");
        return;
    }
    char readings[32];
    if (tall)
        snprintf(readings, sizeof(readings), "%s",
                 d->pet.scene ? rooms[d->pet.scene] : d->pet.dark ? rooms[PET_SCENE_BEDROOM] :
                 d->pet.glare || d->lux10 >= 1800 ? rooms[PET_SCENE_GARDEN] : "宠物小屋");
    else if (d->health & 4)
        snprintf(readings, sizeof(readings), "%d C   %u%%", d->temp10 / 10, d->hum10 / 10);
    else
        snprintf(readings, sizeof(readings), "%s", "感知启动中");
    write_text(b, 217 - width(readings, 0), summary + 7, readings, 0, t->soft);
    footer(b, t, tall ? "方向键或 OK 打开菜单" : "← 喂食    ↑ 抚摸    ↓ 实况    → 菜单",
           "1-8 直达");
}

static void menu(Band *b, const PetDisplay *d, const Theme *t)
{
    const PetMenu *layout = pet_menu_for(d->pet.character);
    int step = pet_menu_row_height(b->height);
    int card = layout->columns == 2 ? 106 : 216;
    for (unsigned i = 0; i < layout->count; ++i)
    {
        int x = 12 + (i % layout->columns) * 110;
        int y = pet_menu_row_top(b->height, i / layout->columns);
        bool selected = d->pet.menu == i;
        rect(b, x, y, card, step - 7, 9, selected ? t->accent : t->card);
        uint16_t ink = selected ? (t == &daylight || t == &custard ? t->card : t->top) : t->ink;
        const char shortcut[] = {(char)('1' + i), '\0'};
        center(b, x + 12, y + (step - 22) / 2, shortcut, 0, selected ? ink : t->accent);
        if (layout->columns == 1) center(b, x + card / 2, y + (step - 24) / 2, page_title(layout->pages[i]), 1, ink);
        else write_text(b, x + 23, y + (step - 22) / 2, page_title(layout->pages[i]), 0, ink);
    }
    char keys[] = "1-8 直达    0 返回";
    keys[2] = (char)('0' + layout->count);
    footer(b, t, "方向键选择    OK 确定", keys);
}

typedef struct {
    const NailongSprite *sprite;
    int x, y, dx, dy, ux, uy, limb;
} NailongPose;

static NailongPose nailong_pose(const PetDisplay *d, int height)
{
    const PetModel *pet = &d->pet;
    const bool tall = height == PET_LCD_PORTRAIT;
    NailongFrame frame;
    if (pet->page == PET_VOICE)
    {
        const Nailong idle = {0};
        frame = nailong_frame(&idle, d->now);
        if (d->voice == PET_VOICE_RECORDING || d->voice == PET_VOICE_STARTING)
            frame.angle = 6;
        if (d->voice == PET_VOICE_THINKING)
            frame.angle = -4;
        if (d->voice == PET_VOICE_SPEAKING && (d->now / 180u) % 2u == 0)
            frame.sprite = NAILONG_SURPRISE_SPRITE;
    }
    else frame = nailong_frame(&pet->nailong, d->now);
    int floor = tall ? 235 : 176;
    float scale = tall ? (frame.angle < -7 ? 1.16f : 1.23f) : 0.85f;
    float angle = (frame.angle * 2 + pet->lean_x / 3) * 0.00872665f;
    float vertical = scale * (1.0f + (frame.stretch + pet->lean_y / 12) * 0.008f);
    float c = cosf(angle) * 1024.0f, s = sinf(angle) * 1024.0f;
    int mirror = frame.mirrored ? -1 : 1;
    return (NailongPose){&nailong_sprites[frame.sprite], 120 + frame.x + pet->lean_x / 8,
                         floor - (int)(NAILONG_HEIGHT * vertical / 2) + frame.y,
                         (int)(c / scale) * mirror, (int)(-s / vertical),
                         (int)(s / scale) * mirror, (int)(c / vertical), frame.limb};
}

static void nailong_sprite(Band *b, const NailongPose *p, int y0, int y1)
{
    const NailongSprite *sprite = p->sprite;
    int first = clamp(y0, b->y, b->y + b->rows);
    int last = clamp(y1, first, b->y + b->rows);
    int left = clamp(p->x - 86, 0, SIDE), right = clamp(p->x + 86, 0, SIDE);
    for (int y = first; y < last; ++y)
    {
        int py = y - p->y;
        int u = (NAILONG_WIDTH / 2) * 1024 + py * p->ux + (left - p->x) * p->dx;
        int v = (NAILONG_HEIGHT / 2) * 1024 + py * p->uy + (left - p->x) * p->dy;
        uint16_t *row = b->pixels + (y - b->y) * SIDE;
        for (int x = left; x < right; ++x, u += p->dx, v += p->dy)
        {
            int sx = u >> 10, sy = v >> 10;
            if (p->limb && sy >= 0 && sy < 70 && sx < NAILONG_WIDTH / 3)
            {
                int weight = 70 - sy;
                if (sx > 18) weight = weight * (NAILONG_WIDTH / 3 - sx) / (NAILONG_WIDTH / 3 - 18);
                sx -= p->limb * weight / 55;
            }
            if ((unsigned)sx >= NAILONG_WIDTH || (unsigned)sy >= NAILONG_HEIGHT) continue;
            unsigned start = sprite->rows[sy];
            unsigned length = sprite->rows[sy + 1] - start;
            unsigned column = (unsigned)sx - sprite->left[sy];
            if (column >= length) continue;
            unsigned index = sprite->indices[start + column];
            if (index) row[x] = blend(row[x], sprite->colors[index], sprite->alpha[index]);
        }
    }
}

static void nailong_scene(Band *b, const Theme *t, const NailongPose *p, int summary)
{
    bool tall = b->height == PET_LCD_PORTRAIT;
    int base = tall ? 235 : 176;
    if (b->y < summary && b->y + b->rows > 32)
    {
        uint16_t halo = blend(t->top, t->card, 10);
        ellipse(b, 120, tall ? 135 : 110, tall ? 95 : 76, tall ? 88 : 63, halo);
        ellipse(b, p->x, base - 2, tall ? 46 : 36, 6, blend(t->bottom, t->soft, 4));
        star(b, 28, tall ? 88 : 75, 5, t->accent);
        star(b, 210, tall ? 178 : 143, 6, t->edge);
        nailong_sprite(b, p, 32, summary);
    }
}

static void nailong_stage(Band *b, const PetDisplay *d, const Theme *t, const NailongPose *p)
{
    bool tall = b->height == PET_LCD_PORTRAIT;
    int summary = tall ? 249 : 187;
    nailong_scene(b, t, p, summary);
    rect(b, 12, summary, 216, 24, 11, t->card);
    unsigned action = d->pet.nailong.action;
    center(b, 120, summary + 4, nailong_actions[action], 1, t->ink);
    if (d->pet.page == PET_NAILONG_STAGE)
        footer(b, t, "OK 重播    0 返回", NULL);
    else
        footer(b, t, "OK 菜单    ↓ 互动", tall ? "板载  ← 大笑    ↑ 挥手" : NULL);
}

static void dlc_choices(Band *b, const PetDisplay *d, const Theme *t, const char *const *names,
                        unsigned count, bool grid, unsigned active)
{
    bool tall = b->height == PET_LCD_PORTRAIT;
    int step = tall ? 51 : 38;
    for (unsigned i = 0; i < count; ++i)
    {
        int x = grid ? 12 + (i % 2) * 110 : 18;
        int y = 43 + (grid ? i / 2 : i) * step;
        int w = grid ? 106 : 204;
        bool selected = i == d->pet.selection;
        uint16_t ink = selected ? (t == &daylight || t == &custard ? t->card : t->top) : t->ink;
        rect(b, x, y, w, step - 5, 9, selected ? t->accent : t->card);
        if (grid)
        {
            char number[] = {(char)('1' + i), 0};
            center(b, x + 10, y + (step - 19) / 2, number, 0, ink);
        }
        if (active == i) ellipse(b, x + w - 15, y + (step - 5) / 2, 3, 3, selected ? ink : t->accent);
        center(b, x + w / 2 + (grid ? 6 : 0), y + (step - 19) / 2,
               names[i], grid ? 0 : 1, ink);
    }
    footer(b, t, "方向键选择    OK 确定", grid ? "数字键直达    0 返回" : "0 返回");
}

static void dlc_page(Band *b, const PetDisplay *d, const Theme *t)
{
    static const char *const park[] = {"捧腹大笑", "挥手打招呼", "奶蛙散步", "得意叉腰",
                                      "坐下休息", "惊讶表情", "随机动作"};
    switch (d->pet.page)
    {
    case PET_SELECT:
        if (b->height != PET_LCD_PORTRAIT)
        {
            dlc_choices(b, d, t, characters, PET_CHARACTER_COUNT, false, d->pet.character);
            break;
        }
        for (unsigned i = 0; i < PET_CHARACTER_COUNT; ++i)
        {
            int x = 12 + i * 110, cx = x + 53;
            bool selected = d->pet.selection == i;
            rect(b, x, 48, 106, 165, 11, selected ? t->accent : t->edge);
            rect(b, x + 2, 50, 102, 161, 10, i == PET_ORIGINAL ? daylight.card : custard.card);
            rect(b, x + 2, 181, 102, 30, 9, selected ? t->accent : t->card);
            uint16_t ink = selected ? (t == &daylight || t == &custard ? t->card : t->top) : t->ink;
            center(b, cx, 187, characters[i], 1, ink);
            if (i == d->pet.character) ellipse(b, x + 91, 63, 3, 3, t->accent);
        }
        if (b->y < 181 && b->y + b->rows > 65)
        {
            const Pose original = {65, 121, 1664, 0, 0, 1664, PET_CALM, 0, 0};
            const NailongPose preview = {&nailong_sprites[NAILONG_STAND_SPRITE], 175, 121,
                                          1510, 0, 0, 1510, 0};
            dragon(b, &original);
            nailong_sprite(b, &preview, 65, 181);
        }
        footer(b, t, "方向键选择    OK 确定", "0 返回");
        break;
    case PET_NAILONG_PARK: dlc_choices(b, d, t, park, NAILONG_MENU_COUNT - 1, true, UINT8_MAX); break;
    }
}

static void voice_page(Band *b, const PetDisplay *d, const Theme *t, const Pose *pose,
                       const NailongPose *nailong)
{
    static const char *const label[] = {
        "等待热点", "连接热点", "等待电脑", "按 OK 开始", "准备录音",
        "小龙在听", "小龙在思考", "小龙在回答", "请再试一次", "连接 API"
    };
    const bool tall = b->height == PET_LCD_PORTRAIT;
    const int y = tall ? 247 : 181;
    const unsigned state = d->voice < sizeof(label) / sizeof(label[0]) ? d->voice : PET_VOICE_OFFLINE;
    const char *message = label[state];
    if (nailong)
    {
        nailong_scene(b, t, nailong, y);
        if (state == PET_VOICE_RECORDING) message = "奶蛙在听";
        if (state == PET_VOICE_THINKING) message = "奶蛙在思考";
        if (state == PET_VOICE_SPEAKING) message = "奶蛙在回答";
    }
    else pet_stage(b, d, t, pose);
    rect(b, 12, y, 216, 26, 12, t->card);
    center(b, 119, y + 3, message, 1, t->ink);
    if (state == PET_VOICE_RECORDING || state == PET_VOICE_SPEAKING)
    {
        for (unsigned i = 0; i < 5; ++i)
        {
            unsigned height = 4 + (d->now / 78 + i * 5) % 12;
            rect(b, 19 + i * 4, y + 13 - height / 2, 2, height, 1, t->accent);
        }
    }
    footer(b, t, state == PET_VOICE_RECORDING ? "说完按 OK 发送" :
           !d->volume ? "静音中" : "说一句  听一句", "0 返回");
}

static void status(Band *b, const PetDisplay *d, const Theme *t)
{
    const PetProfile *p = &d->pet.profile;
    char line[48];
    snprintf(line, sizeof(line), "%s    情绪 %u", moods[d->pet.mood], pet_score(p));
    write_text(b, 14, 41, line, 1, t->accent);
    for (unsigned i = 0; i < PET_VALUE_COUNT; ++i)
    {
        int x = 12 + (i % 2) * 110, y = 62 + (i / 2) * 35;
        rect(b, x, y, 106, 30, 7, t->card);
        write_text(b, x + 8, y + 4, labels[i], 0, t->ink);
        snprintf(line, sizeof(line), "%u", (unsigned)p->value[i]);
        write_text(b, x + 97 - width(line, 0), y + 4, line, 0, t->soft);
        rect(b, x + 8, y + 21, 90, 3, 1, t->edge);
        rect(b, x + 8, y + 21, 90 * p->value[i] / 100, 3, 1, metric_color[i]);
    }
    rect(b, 12, 169, 216, 35, 7, t->card);
    if (d->health & 2)
        snprintf(line, sizeof(line), "光 %lu lx   接近 %u", (unsigned long)(d->lux10 / 10), d->proximity);
    else
        snprintf(line, sizeof(line), "%s", "光照接近不可用");
    write_text(b, 20, 174, line, 0, t->ink);
    snprintf(line, sizeof(line), "六轴 %s    麦克风 %s", d->health & 1 ? "正常" : "离线",
             d->health & 8 ? "正常" : "离线");
    write_text(b, 20, 189, line, 0, t->soft);
    if (b->height == PET_LCD_PORTRAIT)
    {
        rect(b, 12, 208, 216, 66, 7, t->card);
        snprintf(line, sizeof(line), "温湿 %d C %u%%   声音 %u", d->temp10 / 10,
                 (unsigned)(d->hum10 > 0 ? d->hum10 / 10 : 0), d->mic_peak);
        write_text(b, 20, 213, line, 0, t->ink);
        snprintf(line, sizeof(line), "XYZ %d / %d / %d", d->ax, d->ay, d->az);
        write_text(b, 20, 232, line, 0, t->soft);
        snprintf(line, sizeof(line), "帧 %lu    最慢 %lu ms   丢 %lu",
                 (unsigned long)d->frames, (unsigned long)d->longest_frame,
                 (unsigned long)d->dropped_events);
        write_text(b, 20, 251, line, 0, t->soft);
    }
    footer(b, t, b->height == PET_LCD_PORTRAIT ? "0 返回     OK 菜单" : "← 返回     → 菜单", NULL);
}

static void maze(Band *b, const PetDisplay *d, const Theme *t)
{
    const PetGame *g = &d->pet.game;
    char line[40];
    uint32_t elapsed = g->state == PET_GAME_DONE ? g->result : d->now - g->start;
    snprintf(line, sizeof(line), "%lu.%lu s", (unsigned long)(elapsed / 1000),
             (unsigned long)(elapsed / 100 % 10));
    center(b, 120, 41, line, 2, t->accent);
    rect(b, 53, 61, 134, 134, 8, t->card);
    for (int y = 0; y < 9; ++y)
        for (int x = 0; x < 9; ++x)
        {
            int cx = 57 + x * 14, cy = 65 + y * 14;
            char tile = pet_maze[y][x];
            if (tile == '#') rect(b, cx, cy, 13, 13, 3, blend(t->soft, t->accent, 8));
            if (tile == 'C' && !(g->coins & (x == 5 ? 1u : 2u)))
                star(b, cx + 6, cy + 6, 4, amber);
            if (tile == 'G') ellipse(b, cx + 6, cy + 6, 5, 5, pink);
        }
    int x = 57 + g->x * 14 / 256, y = 65 + g->y * 14 / 256;
    ellipse(b, x, y, 5, 5, COLOR(17, 106, 120));
    ellipse(b, x - 1, y - 2, 3, 2, COLOR(143, 224, 234));
    center(b, 25, 100, "星星", 0, t->soft);
    snprintf(line, sizeof(line), "%u/2", (unsigned)((g->coins & 1) != 0) + ((g->coins & 2) != 0));
    center(b, 25, 116, line, 1, t->ink);
    const bool cheer = d->pet.mood == PET_HAPPY && d->now - d->pet.since < 750;
    int mascot_y = 100 - (cheer ? 5 + (int)(d->now / 60 % 5) : 0);
    for (int dy = 0; dy < 37; ++dy)
        for (int dx = 0; dx < 32; ++dx)
        {
            int i = (dy * MIMO_HEIGHT / 37) * MIMO_WIDTH + dx * MIMO_WIDTH / 32;
            dot(b, 191 + dx, mascot_y + dy, mimo_rgb[i], coverage(mimo_alpha, i));
        }
    if (cheer) star(b, 224, mascot_y + 6, 4, amber);
    center(b, 207, 142, "加油", 1, t->accent);
    center(b, 120, 199, g->state == PET_GAME_DONE ? "到达！短按重玩" : "倾斜板子或按方向键", 0, t->ink);
    footer(b, t, "0 或长按 ↓ 返回菜单", NULL);
}

static void memory(Band *b, const PetDisplay *d, const Theme *t)
{
    const PetGame *g = &d->pet.game;
    const int spacing = b->height == PET_LCD_PORTRAIT ? 57 : 38;
    const int tile_height = b->height == PET_LCD_PORTRAIT ? 50 : 39;
    const int hint_y = b->height == PET_LCD_PORTRAIT ? 235 : 194;
    char label[32];
    snprintf(label, sizeof(label), "第 %u 轮    纪录 %lu", g->length,
             (unsigned long)d->pet.profile.best_memory);
    center(b, 120, 42, label, 1, t->accent);
    const uint16_t colors[] = {turquoise, amber, pink, lilac};
    for (unsigned i = 0; i < 4; ++i)
    {
        int x = i == PET_LEFT ? 40 : i == PET_RIGHT ? 147 : 94;
        int y = 69 + (i == PET_UP ? 0 : i == PET_DOWN ? spacing * 2 : spacing);
        bool active = g->flash_key == i &&
                      (g->state == PET_GAME_SHOW || g->state == PET_GAME_INPUT);
        rect(b, x, y, 52, tile_height, 9, active ? colors[i] : t->card);
        center(b, x + 26, y + 7, arrows[i], 3, active ? t->top : t->ink);
        if (b->height == PET_LCD_PORTRAIT)
        {
            static const char *const digit[] = {"2", "6", "8", "4"};
            center(b, x + 26, y + 32, digit[i], 0, active ? t->top : t->soft);
        }
    }
    const char *status_label = g->state == PET_GAME_MISS ? "按键重玩" :
                               g->state == PET_GAME_DONE ? "全对！再来一局" :
                               g->state == PET_GAME_SHOW ? "记住闪过的方向" : "用方向键复现顺序";
    center(b, 120, hint_y, status_label, 1, t->ink);
    if (b->height == PET_LCD_PORTRAIT)
    {
        for (unsigned i = 0; i < g->length; ++i)
            ellipse(b, 120 - ((int)g->length - 1) * 6 + (int)i * 12, 265, 3, 3,
                    (g->state == PET_GAME_INPUT && i < g->index) || g->state == PET_GAME_DONE
                    ? turquoise : t->edge);
    }
    footer(b, t, "方向键复现灯光", "0 返回菜单");
}

static void reaction(Band *b, const PetDisplay *d, const Theme *t)
{
    const PetGame *g = &d->pet.game;
    unsigned state = g->state;
    uint16_t ball = state == PET_GAME_INPUT || state == PET_GAME_DONE ? turquoise :
                    state == PET_GAME_MISS ? pink : state == PET_GAME_SHOW ? amber : lilac;
    ellipse(b, 120, 115, 60, 59, blend(t->card, ball, 4));
    ellipse(b, 120, 115, 51, 50, ball);
    ellipse(b, 109, 89, 27, 15, blend(ball, t->card, 3));
    char result[24];
    if (state == PET_GAME_DONE)
        snprintf(result, sizeof(result), "%lu", (unsigned long)g->result);
    else
        snprintf(result, sizeof(result), "%s", state == PET_GAME_INPUT ? "现在" :
                 state == PET_GAME_MISS ? "重试" : state == PET_GAME_READY ? "开始" : "准备");
    center(b, 120, 103, result, 4, t->card);
    if (state == PET_GAME_DONE) center(b, 120, 137, "ms", 0, t->card);
    center(b, 120, 183, state == PET_GAME_INPUT ? "手靠近传感器！" :
                        state == PET_GAME_SHOW ? "等变绿再靠近" :
                        state == PET_GAME_MISS ? "按任意键再试" : "按任意键开始", 1, t->ink);
    footer(b, t, "按 OK 开始    0 返回", "也可使用板载方向键");
}

static const char *const elements[] = {"火", "水", "雷", "冰"};
static const char *const magic_gestures[] = {"连续摇动", "靠近传感器", "拍手", "遮挡光线"};
static const uint16_t element_color[] = {COLOR(234, 111, 75), COLOR(63, 172, 223),
                                        COLOR(220, 160, 42), COLOR(124, 142, 219)};
static const char *const foods[] = {"草莓", "苹果", "西瓜", "辣椒", "冰淇淋"};
static const uint16_t food_color[] = {COLOR(235, 100, 134), COLOR(232, 132, 78),
    COLOR(76, 168, 115), COLOR(224, 84, 57), COLOR(148, 188, 232)};

static void food_icon(Band *b, unsigned dish, int x, int y)
{
    if (dish == PET_DISH_ICE_CREAM)
    {
        for (int i = 0; i < 13; ++i)
            rect(b, x - 8 + i / 2, y + i, 17 - i, 1, 0, amber);
        ellipse(b, x, y - 4, 10, 8, food_color[dish]);
        return;
    }
    if (dish == PET_DISH_MELON)
    {
        ellipse(b, x, y, 15, 10, food_color[dish]);
        ellipse(b, x, y - 2, 13, 7, pink);
        for (int i = -1; i <= 1; ++i) ellipse(b, x + 5 * i, y - 2, 1, 2, COLOR(84, 60, 70));
        return;
    }
    ellipse(b, x, y, dish == PET_DISH_PEPPER ? 14 : 10, dish == PET_DISH_PEPPER ? 5 : 10, food_color[dish]);
    rect(b, x - 2, y - 11, 4, 6, 2, turquoise);
    if (dish == PET_DISH_STRAWBERRY)
        for (int i = -1; i <= 1; ++i) star(b, x + i * 5, y + abs(i) * 4, 1, amber);
}

static void pet_action_page(Band *b, const PetDisplay *d, const Theme *t, const Pose *p)
{
    const PetModel *pet = &d->pet;
    const PetGame *g = &pet->game;
    const bool tall = b->height == PET_LCD_PORTRAIT;
    const int info_y = tall ? 244 : 180;
    const char *label = "", *right = "", *footer_label = "";
    uint16_t accent = t->accent;
    pet_stage(b, d, t, p);

    if (pet->page == PET_MAGIC)
    {
        unsigned element = g->target % PET_ELEMENT_COUNT;
        bool casting = g->state == PET_GAME_SHOW;
        unsigned effect = casting ? g->flash_key % PET_ELEMENT_COUNT : element;
        label = elements[element];
        right = casting ? "小龙施法中" : magic_gestures[element];
        footer_label = tall ? "方向键选元素    OK 释放" : "↑ ↓ 选元素   → 释放   ← 返回";
        accent = element_color[effect];
        if (casting && b->y < info_y && b->y + b->rows > 32)
        {
            float shift = (d->now - pet->since) * 0.006f;
            for (unsigned i = 0; i < 8; ++i)
            {
                float a = shift + i * 0.7854f;
                int x = p->cx + (int)((76 + (i % 3) * 12) * cosf(a));
                int y = p->cy + (int)((52 + (i % 3) * 7) * sinf(a));
                if (effect == PET_ELEMENT_WATER) ellipse(b, x, y, 3 + i % 3, 6, accent);
                else star(b, x, y, 4 + i % 3, accent);
            }
        }
    }
    else if (pet->page == PET_RESTAURANT)
    {
        unsigned dish = g->target % PET_DISH_COUNT;
        bool eating = g->state == PET_GAME_SHOW;
        unsigned served = eating ? g->flash_key % PET_DISH_COUNT : dish;
        label = foods[dish];
        right = eating ? moods[pet->mood] : "选好后喂给小龙";
        footer_label = tall ? "方向键选食物    OK 投喂" : "↑ ↓ 选食物   → 投喂   ← 返回";
        accent = food_color[served];
        unsigned elapsed = d->now - pet->since;
        if (!eating) food_icon(b, dish, 205, info_y - 22);
        else if (elapsed < 490)
            food_icon(b, served, p->cx + 65 - (int)(elapsed * 65 / 490),
                      p->cy + 9 + (int)(elapsed * 6 / 490));
        else
            for (unsigned i = 0; i < 4; ++i)
                star(b, p->cx + 14 + (int)i * 11, p->cy + 16 + (int)((elapsed / 40 + i * 8) % 21), 3, accent);
    }
    else if (pet->page == PET_WARDROBE)
    {
        label = wear[pet->appearance];
        right = "正在试穿";
        footer_label = tall ? "方向键换装    OK 回小屋" : "↑ ↓ 换装   → 回小屋   ← 返回";
    }
    else
    {
        label = rooms[pet->scene];
        right = "当前场景";
        footer_label = tall ? "方向键换场景    OK 回小屋" : "↑ ↓ 换场景   → 回小屋   ← 返回";
    }
    rect(b, 12, info_y, 216, 29, 10, t->card);
    ellipse(b, 25, info_y + 14, 4, 4, accent);
    write_text(b, 36, info_y + 6, label, 1, t->ink);
    write_text(b, 217 - width(right, 0), info_y + 8, right, 0, t->soft);
    footer(b, t, footer_label, "0 返回菜单");
}



static void draw_volume_overlay(Band *b, const PetDisplay *d)
{
    enum { DURATION = 1200, EASE_MS = 400, WIDTH = 32, HEIGHT = 106, TRACK = 65 };
    const uint32_t age = d->now - d->volume_changed_at;
    const int top = (b->height - HEIGHT) / 2;
    if (!d->volume_overlay || age >= DURATION || b->y >= top + HEIGHT + 2 || b->y + b->rows <= top)
        return;

    int shift = age < 100 ? (100 - (int)age) * 9 / 100 : 0;
    if (age > DURATION - 140) shift = ((int)age - (DURATION - 140)) * 12 / 140;
    const int x = SIDE - WIDTH - 6 + shift;
    const int level = clamp(d->volume, 0, PET_VOLUME_MAX);
    const int previous = clamp(d->previous_volume, 0, PET_VOLUME_MAX);
    const int remaining = age < EASE_MS ? EASE_MS - (int)age : 0;
    const int target = level * TRACK / PET_VOLUME_MAX;
    const int filled = target + (previous * TRACK / PET_VOLUME_MAX - target) * remaining * remaining /
                                (EASE_MS * EASE_MS);
    const uint16_t panel = COLOR(28, 48, 63), shadow = COLOR(15, 30, 43);
    const uint16_t track = COLOR(57, 81, 93), fill = COLOR(109, 228, 201);
    const uint16_t icon = COLOR(226, 242, 249), muted = COLOR(248, 143, 154);
    const int track_top = top + 17, icon_y = top + 92;

    rect(b, x + 1, top + 2, WIDTH, HEIGHT, 13, shadow);
    rect(b, x, top, WIDTH, HEIGHT, 13, panel);
    const char number[] = {level == 10 ? '1' : (char)('0' + level), level == 10 ? '0' : '\0', '\0'};
    center(b, x + WIDTH / 2, top + 4, number, 0, level ? icon : muted);
    rect(b, x + 10, track_top, 12, TRACK, 6, track);
    if (filled)
        rect(b, x + 10, track_top + TRACK - filled, 12, filled, clamp(filled / 2, 0, 6), fill);

    rect(b, x + 8, icon_y - 3, 5, 7, 1, icon);
    for (int dy = -5; dy <= 5; ++dy)
        rect(b, x + 13 + (abs(dy) > 3 ? abs(dy) - 3 : 0), icon_y + dy,
             5 - (abs(dy) > 3 ? abs(dy) - 3 : 0), 1, 0, icon);
    if (level)
    {
        rect(b, x + 21, icon_y - 2, 2, 5, 1, icon);
        if (level > 1) rect(b, x + 24, icon_y - 4, 2, 9, 1, icon);
    }
    else
    {
        for (int i = 0; i < 12; ++i)
        {
            dot(b, x + 10 + i, icon_y + 5 - i, muted, 15);
            dot(b, x + 10 + i, icon_y + 6 - i, muted, 15);
        }
    }
}

void pet_draw(const PetDisplay *d, int y0, int y1, PetDrawRows put, void *ctx)
{
    const int height = d->height == PET_LCD_PORTRAIT ? PET_LCD_PORTRAIT : PET_LCD_SIDE;
    y0 = clamp(y0, 0, height);
    y1 = clamp(y1, y0, height);
    bool nailong_visible = d->pet.character == PET_NAILONG &&
                          (d->pet.page == PET_HOME || d->pet.page == PET_NAILONG_STAGE || d->pet.page == PET_VOICE);
    bool warm = d->pet.character == PET_NAILONG;
    bool night = warm ? d->pet.dark :
                 d->pet.page == PET_DEMO ? d->pet.mood == PET_SLEEP :
                 d->pet.scene == PET_SCENE_BEDROOM ||
                 (d->pet.scene == PET_SCENE_COTTAGE && d->pet.dark);
    const Theme *t = warm ? (night ? &amber_night : &custard) : (night ? &moonlight : &daylight);
    const Pose p = pose(d);
    NailongPose dlc;
    if (nailong_visible) dlc = nailong_pose(d, height);
    for (int y = y0; y < y1; y += ROWS)
    {
        Band band = {y, clamp(y1 - y, 0, ROWS), height, buffer};
        if (d->standby)
        {
            memset(buffer, 0, band.rows * SIDE * sizeof(*buffer));
            put(y, band.rows, buffer, ctx);
            continue;
        }
        for (int i = 0; i < band.rows; ++i)
            span(&band, 0, SIDE, y + i, blend(t->top, t->bottom, (y + i) * 15 / (height - 1)));
        header(&band, d, t);
        switch (d->pet.page)
        {
        case PET_HOME: case PET_NAILONG_STAGE:
            if (nailong_visible) nailong_stage(&band, d, t, &dlc);
            else home(&band, d, t, &p);
            break;
        case PET_DEMO: home(&band, d, t, &p); break;
        case PET_VOICE: voice_page(&band, d, t, &p, nailong_visible ? &dlc : NULL); break;
        case PET_MENU: menu(&band, d, t); break;
        case PET_STATUS: status(&band, d, t); break;
        case PET_MAZE: maze(&band, d, t); break;
        case PET_MEMORY: memory(&band, d, t); break;
        case PET_REACTION: reaction(&band, d, t); break;
        case PET_MAGIC: case PET_RESTAURANT: case PET_WARDROBE: case PET_SCENES:
            pet_action_page(&band, d, t, &p);
            break;
        case PET_SELECT: case PET_NAILONG_PARK:
            dlc_page(&band, d, t);
            break;
        default: break;
        }
        draw_volume_overlay(&band, d);
        put(y, band.rows, buffer, ctx);
    }
}
