#include <board.h>
#include <rtdevice.h>
#include <finsh.h>
#include <stdlib.h>
#include <string.h>

#include "drv_matrix_led.h"
#include "pet_board.h"
#include "pet_lcd.h"
#include "pet_lights.h"
#include "pet_remote.h"
#include "pet_store.h"
#include "pet_voice.h"
#include "pet_tf.h"
#include "pet_volume.h"

enum { QUEUE_CAP = 32, FEEDBACK_BIT = 1, SAVE_DIRTY = 1, SAVE_FORCE = 2 };
#define BEEP GET_PIN(B, 0)
#define MS(n) rt_tick_from_millisecond(n)
#define ALIGN_UP(n) (((n) + RT_ALIGN_SIZE - 1u) & ~(RT_ALIGN_SIZE - 1u))

static const rt_base_t keys[PET_KEY_COUNT] = {
    GET_PIN(C, 5), GET_PIN(C, 4), GET_PIN(C, 1), GET_PIN(C, 0)
};

static struct rt_semaphore key_sem;
static struct rt_mutex pet_mutex;
static struct rt_messagequeue pet_mq;
static struct rt_mailbox gui_mb;
static struct rt_event feedback_evt, storage_evt;
ALIGN(RT_ALIGN_SIZE)
static uint8_t mq_pool[QUEUE_CAP * (ALIGN_UP(sizeof(PetEvent)) + sizeof(void *))];
static rt_ubase_t gui_pool[8];
static PetDisplay snapshot;
static PetStats stats;
static PetModel life;
static PetStore store;
static uint32_t profile_version;
static volatile uint32_t key_interrupts, missed_events, muted_until;
static volatile uint8_t simulated_faults, started, lcd_request;
static bool matrix_ok;
extern DMA_HandleTypeDef hdma_tim3_ch2;

static uint32_t tick_ms(void)
{
    /* The course configuration has a 1 ms kernel tick. */
    return rt_tick_get();
}

static bool reached(uint32_t now, uint32_t due) { return (int32_t)(now - due) >= 0; }
static void lock(void) { rt_mutex_take(&pet_mutex, RT_WAITING_FOREVER); }
static void unlock(void) { rt_mutex_release(&pet_mutex); }

static void play_cue(unsigned cue, uint32_t now)
{
    if (cue == PET_FX_NONE) return;
    muted_until = now + 330;  /* Suppress acoustic feedback into clap detection. */
    pet_audio_feedback(cue);
}

void pet_emit_at(unsigned kind, int a, int b, uint32_t tick)
{
    const PetEvent event = {tick, a, b, kind};
    if (rt_mq_send(&pet_mq, &event, sizeof(event)) != RT_EOK)
    {
        rt_base_t old = rt_hw_interrupt_disable();
        ++missed_events;
        rt_hw_interrupt_enable(old);
    }
}

void pet_emit(unsigned kind, int a, int b)
{
    pet_emit_at(kind, a, b, tick_ms());
}

bool pet_hw_enabled(unsigned bit) { return (simulated_faults & bit) == 0; }
bool pet_audio_quiet(void) { return !reached(tick_ms(), muted_until); }

void pet_hw_health(unsigned bit, bool ok)
{
    lock();
    if (ok) snapshot.health |= bit;
    else snapshot.health &= ~bit;
    unlock();
}

void pet_hw_shake(uint32_t duration)
{
    lock();
    ++stats.shake_events;
    stats.shake_duration = duration;
    unlock();
}

void pet_hw_motion(int16_t ax, int16_t ay, int16_t az, int16_t x, int16_t y)
{
    lock();
    stats.ax = ax; stats.ay = ay; stats.az = az;
    snapshot.ax = ax; snapshot.ay = ay; snapshot.az = az;
    stats.mx = x; stats.my = y;
    ++stats.imu_samples;
    snapshot.health |= PET_HW_IMU;
    unlock();
}

void pet_hw_light(uint32_t lux10, uint16_t proximity, uint16_t near_at, uint16_t away_at)
{
    lock();
    snapshot.lux10 = lux10;
    snapshot.proximity = proximity;
    stats.near_at = near_at;
    stats.away_at = away_at;
    ++stats.ap_samples;
    snapshot.health |= PET_HW_LIGHT;
    unlock();
}

void pet_hw_weather(int16_t t, int16_t h)
{
    lock();
    snapshot.temp10 = t; snapshot.hum10 = h;
    ++stats.aht_samples;
    snapshot.health |= PET_HW_AHT;
    unlock();
}

void pet_hw_clock(unsigned hour, unsigned minute)
{
    lock();
    snapshot.hour = hour; snapshot.minute = minute;
    unlock();
}

void pet_hw_audio(unsigned peak, unsigned floor, unsigned clap)
{
    lock();
    stats.mic_peak = peak; stats.mic_floor = floor;
    snapshot.mic_peak = peak;
    ++stats.audio_blocks;
    stats.claps += clap;
    if (peak) stats.signal = 1;
    if (stats.signal) snapshot.health |= PET_HW_AUDIO;
    unlock();
}

enum { PET_SHOW_LEAN = 240, PET_SHOW_ENV, PET_SHOW_LIGHT };
typedef struct { uint32_t until; int16_t a, b; } Override;

static void engine_thread(void *parameter)
{
    (void)parameter;
    uint32_t last_tick = tick_ms();
    uint32_t button_delay = 0;
    bool standby_mode = false;
    unsigned volume = snapshot.volume;
    unsigned previous_volume = volume;
    uint32_t volume_changed_at = 0;
    bool volume_overlay = false;
    bool was_frog = false, laughing = false;
    uint8_t laugh_serial = 0;
    Override tilt = {0}, air = {0}, light = {0};
    for (;;)
    {
        unsigned changes = 0;
        unsigned audio_cue = PET_FX_NONE;
        PetEvent event;
        for (unsigned count = 0; count < QUEUE_CAP &&
             rt_mq_recv(&pet_mq, &event, sizeof(event), count == 0 ? MS(18) : 0) == RT_EOK; ++count)
        {
            uint32_t now = tick_ms();
            if (event.kind == PET_REMOTE_VOLUME || event.kind == PET_REMOTE_STANDBY)
            {
                if (event.kind == PET_REMOTE_VOLUME)
                {
                    previous_volume = volume;
                    volume = pet_volume_adjust(volume, event.a);
                    volume_changed_at = now;
                    volume_overlay = true;
                    if (life.character == PET_ORIGINAL) audio_cue = PET_FX_CUE;
                }
                else
                {
                    standby_mode = !standby_mode;
                    volume_overlay = false;
                    if (standby_mode)
                    {
                        pet_voice_cancel();
                        if (life.nailong.action == NAILONG_LAUGH)
                            nailong_play(&life.nailong, NAILONG_IDLE, now);
                    }
                }
                changes |= PET_UPDATE_VIEW;
            }
            else if (event.kind == PET_SHOW_LEAN)
                tilt = (Override){now + 4200, event.a, event.b};
            else if (event.kind == PET_SHOW_ENV)
            {
                air = (Override){now + 4200, 0, 0};
                changes |= pet_handle(&life, (PetEvent){now, event.a, event.b, PET_ENV}, now);
            }
            else if (event.kind == PET_SHOW_LIGHT)
            {
                light = (Override){now + 4200, life.dark, life.glare};
                changes |= pet_handle(&life, (PetEvent){now, 0, 0, event.a == 1 ? PET_DARK : PET_LIGHT}, now);
                changes |= pet_handle(&life, (PetEvent){now, event.a == 2, 0, PET_GLARE}, now);
            }
            else if (event.kind == PET_ENV && air.until && !reached(now, air.until))
            {
                /* Keep collecting live readings while an explicit diagnostic animation is shown. */
            }
            else if ((event.kind == PET_DARK || event.kind == PET_LIGHT || event.kind == PET_GLARE) &&
                     light.until && !reached(now, light.until))
            {
                if (event.kind == PET_GLARE) light.b = event.a != 0;
                else light.a = event.kind == PET_DARK;
            }
            else if (!standby_mode || event.kind == PET_DARK || event.kind == PET_LIGHT ||
                     event.kind == PET_GLARE || event.kind == PET_ENV)
            {
                if (life.page == PET_VOICE && (event.kind == PET_CONFIRM ||
                    (event.kind == PET_KEY && event.a == PET_RIGHT)))
                {
                    lock();
                    pet_voice_toggle(life.character, snapshot.health, snapshot.temp10,
                                     snapshot.hum10, snapshot.lux10);
                    unlock();
                    changes |= PET_UPDATE_VIEW;
                }
                else
                {
                    const unsigned old_page = life.page;
                    changes |= pet_handle(&life, event, now);
                    if (old_page == PET_VOICE && life.page != PET_VOICE) pet_voice_cancel();
                }
            }
            pet_audio_set_volume(standby_mode ? 0 : volume);
            if (event.kind == PET_KEY || event.kind == PET_BACK || event.kind == PET_CONFIRM ||
                event.kind == PET_NAVIGATE || event.kind == PET_MENU_SHORTCUT)
                button_delay = now - event.stamp;
        }
        uint32_t now = tick_ms();
        if (volume_overlay && now - volume_changed_at >= 1200) volume_overlay = false;
        int16_t x = 0, y = 0;
        lock();
        if (snapshot.health & PET_HW_IMU) { x = stats.mx; y = stats.my; }
        unlock();
        if (tilt.until && !reached(now, tilt.until)) { x = tilt.a; y = tilt.b; }
        if (air.until && reached(now, air.until))
        {
            air.until = 0;
            life.ambient = 0;         /* next AHT reading restores the live baseline */
        }
        if (light.until && reached(now, light.until))
        {
            pet_handle(&life, (PetEvent){now, light.b, 0, PET_GLARE}, now);
            pet_handle(&life, (PetEvent){now, 0, 0, light.a ? PET_DARK : PET_LIGHT}, now);
            light.until = 0;
        }
        pet_handle(&life, (PetEvent){now, x, y, PET_MOVE}, now);
        if (now - last_tick >= 18)
        {
            changes |= pet_tick(&life, now, now - last_tick);
            last_tick = now;
        }
        bool frog = life.character == PET_NAILONG;
        if (frog != was_frog)
        {
            pet_audio_set_frog(frog);
            was_frog = frog;
        }
        bool frog_visible = frog && !standby_mode &&
                            (life.page == PET_HOME || life.page == PET_NAILONG_STAGE);
        bool laugh_now = frog_visible && life.nailong.action == NAILONG_LAUGH;
        if (laugh_now && (!laughing || laugh_serial != life.nailong.serial))
        {
            laugh_serial = life.nailong.serial;
            pet_audio_laugh(true);
        }
        else if (!laugh_now && laughing && (!frog_visible || laugh_serial != life.nailong.serial))
            pet_audio_laugh(false);
        laughing = laugh_now;
        lock();
        snapshot.pet = life;
        snapshot.volume = volume;
        snapshot.previous_volume = previous_volume;
        snapshot.volume_changed_at = volume_changed_at;
        snapshot.volume_overlay = volume_overlay;
        snapshot.standby = standby_mode;
        snapshot.simulated = tilt.until || air.until || light.until || simulated_faults;
        if (changes & PET_UPDATE_SAVE) ++profile_version;
        ++stats.beat;
        stats.last_dispatch = button_delay;
        if (button_delay > stats.max_dispatch) stats.max_dispatch = button_delay;
        unlock();
        if (!standby_mode && !frog && volume) play_cue(audio_cue, now);

        if (changes & PET_UPDATE_VIEW) rt_mb_send(&gui_mb, life.page + 1u);
        if (changes & PET_UPDATE_FEEDBACK) rt_event_send(&feedback_evt, FEEDBACK_BIT);
        if (changes & PET_UPDATE_SAVE) rt_event_send(&storage_evt, SAVE_DIRTY);
    }
}

static void output_rows(int first, int rows, const uint16_t *pixels, void *ctx)
{
    (void)ctx;
    pet_lcd_blit_rows(first, rows, pixels);
}

static void draw_menu_row(const PetDisplay *d, unsigned row)
{
    int first = pet_menu_row_top(d->height, row);
    pet_draw(d, first, first + pet_menu_row_height(d->height), output_rows, NULL);
}

static void gui_thread(void *parameter)
{
    (void)parameter;
    PetDisplay d;
    uint8_t previous = 255, last_dark = 255, last_demo = 255;
    uint8_t last_character = 255, last_focus = 255, last_hour = 255, last_minute = 255;
    bool last_standby = false, last_simulated = false, last_overlay = false;
    bool backlight_on = false, panel_ready = true;
    uint32_t full_at = 0, check_at = 0, bars_until = 0, dark_until = 0;
    uint32_t next = tick_ms(), drawn_at = next - 22u;
    for (;;)
    {
        rt_ubase_t command = 0, later;
        rt_mb_recv(&gui_mb, &command, MS(4));
        while (rt_mb_recv(&gui_mb, &later, 0) == RT_EOK) command = later;
        uint32_t now = tick_ms();
        if (!reached(now, next) && (!command || now - drawn_at < 22)) continue;
        lock();
        d = snapshot;
        d.frames = stats.frames;
        d.longest_frame = stats.longest_frame;
        d.dropped_events = missed_events;
        unlock();
        d.now = now;
        d.voice = pet_voice_state();
        uint8_t request = lcd_request;
        lcd_request = 0;
        if (request == 2) bars_until = dark_until = 0;
        if (request == 4)
        {
            dark_until = now + 3500;
            pet_lcd_set_backlight(false);
            backlight_on = false;
            rt_kprintf("[pet-lcd] backlight off for 3.5 seconds\n");
        }
        if (request == 1 || request == 2 || reached(now, check_at))
        {
            unsigned state = pet_lcd_service(request == 2, request == 1);
            panel_ready = state != PET_LCD_RETRY;
            if (state != PET_LCD_READY)
            {
                backlight_on = false;
                bars_until = 0;
                full_at = 0;
            }
            now = d.now = tick_ms();
            check_at = now + (panel_ready ? 2000 : 600);
        }
        if (!panel_ready)
        {
            next = now + 100;
            continue;
        }
        if (request == 3 && !d.standby)
        {
            pet_lcd_test_bars();
            bars_until = tick_ms() + 10000;
            full_at = 0;
        }
        if (d.standby || (dark_until && !reached(now, dark_until)))
        {
            if (backlight_on)
            {
                pet_lcd_set_backlight(false);
                backlight_on = false;
            }
        }
        else if (!backlight_on && bars_until && !reached(now, bars_until))
        {
            pet_lcd_set_backlight(true);
            backlight_on = true;
        }
        if (bars_until && !reached(now, bars_until))
        {
            next = now + 80;
            continue;
        }
        bars_until = 0;
        if (d.standby && last_standby)
        {
            next = now + 300;
            continue;
        }
        bool menu_page = d.pet.page == PET_MENU;
        bool static_page = menu_page || d.pet.page == PET_SELECT || d.pet.page == PET_NAILONG_PARK;
        uint8_t focus = menu_page ? d.pet.menu : d.pet.selection;
        bool overlay = d.volume_overlay || last_overlay;
        bool full = d.pet.page != previous || d.pet.dark != last_dark || d.pet.demo != last_demo ||
                    d.pet.character != last_character || d.standby != last_standby ||
                    d.simulated != last_simulated || d.hour != last_hour || d.minute != last_minute ||
                    reached(now, full_at);
        if (static_page && !full && !overlay && focus == last_focus && backlight_on)
        {
            next = now + 90;
            continue;
        }
        if (full)
        {
            full_at = now + (static_page ? 5000 : 700);
            previous = d.pet.page; last_dark = d.pet.dark; last_demo = d.pet.demo;
            last_character = d.pet.character; last_hour = d.hour; last_minute = d.minute;
            last_standby = d.standby;
            last_simulated = d.simulated;
        }
        bool nailong_scene = d.pet.character == PET_NAILONG &&
                             (d.pet.page == PET_HOME || d.pet.page == PET_NAILONG_STAGE);
        bool pet_scene = nailong_scene || d.pet.page == PET_HOME || d.pet.page == PET_DEMO ||
                         d.pet.page == PET_MAGIC || d.pet.page == PET_RESTAURANT ||
                         d.pet.page == PET_WARDROBE || d.pet.page == PET_SCENES || d.pet.page == PET_VOICE;
        if (menu_page && !full && !overlay && focus != last_focus)
        {
            unsigned columns = pet_menu_for(d.pet.character)->columns;
            if (last_focus / columns != focus / columns) draw_menu_row(&d, last_focus / columns);
            draw_menu_row(&d, focus / columns);
        }
        else
            pet_draw(&d, full ? 0 : pet_scene ? 31 : 36,
                     full ? d.height : d.height == PET_LCD_PORTRAIT ? 275 : 212, output_rows, NULL);
        last_focus = focus;
        last_overlay = d.volume_overlay;
        if (!backlight_on && !d.standby && (!dark_until || reached(now, dark_until)))
        {
            pet_lcd_set_backlight(true);
            backlight_on = true;
            dark_until = 0;
        }
        drawn_at = now;
        uint32_t dt = tick_ms() - now;
        lock();
        ++stats.frames;
        if (dt > stats.longest_frame) stats.longest_frame = dt;
        unlock();
        next = now + (nailong_scene ? 110 : pet_scene ? 33 : static_page && !overlay ? 90 : 54);
        if (reached(tick_ms(), next)) rt_thread_mdelay(1);
    }
}

static void key_irq(void *parameter)
{
    (void)parameter;
    ++key_interrupts;
    rt_sem_release(&key_sem);
}

static void key_thread(void *parameter)
{
    (void)parameter;
    uint8_t raw[PET_KEY_COUNT] = {0}, stable[PET_KEY_COUNT] = {0}, held = 0;
    uint32_t edge[PET_KEY_COUNT] = {0}, down[PET_KEY_COUNT] = {0};
    bool polling = false;
    for (unsigned i = 0; i < PET_KEY_COUNT; ++i)
    {
        rt_pin_mode(keys[i], PIN_MODE_INPUT_PULLUP);
        if (rt_pin_attach_irq(keys[i], PIN_IRQ_MODE_RISING_FALLING, key_irq, NULL) != RT_EOK ||
            rt_pin_irq_enable(keys[i], PIN_IRQ_ENABLE) != RT_EOK)
            polling = true;
    }
    for (;;)
    {
        bool active = polling;
        uint32_t now = tick_ms();
        for (unsigned i = 0; i < PET_KEY_COUNT; ++i)
        {
            uint8_t bit = 1u << i;
            uint8_t pressed = rt_pin_read(keys[i]) == PIN_LOW;
            if (pressed != raw[i]) { raw[i] = pressed; edge[i] = now; }
            if (pressed != stable[i] && now - edge[i] >= 18)
            {
                stable[i] = pressed;
                if (pressed)
                {
                    down[i] = edge[i];
                    held &= (uint8_t)~bit;
                }
                else if (!(held & bit))
                    pet_emit_at(PET_KEY, i, 0, edge[i]);
            }
            if (stable[i] && i == PET_DOWN && !(held & bit) && now - down[i] >= 650)
            {
                held |= bit;
                pet_emit(PET_BACK, 0, 0);
            }
            active |= raw[i] || stable[i];
        }
        rt_sem_take(&key_sem, active ? MS(13) : MS(80));
    }
}

static bool matrix_complete(void)
{
    uint32_t start = tick_ms();
    while (HAL_DMA_GetState(&hdma_tim3_ch2) != HAL_DMA_STATE_READY)
    {
        if (HAL_DMA_GetError(&hdma_tim3_ch2) != HAL_DMA_ERROR_NONE ||
            tick_ms() - start > 6)
            return false;
        rt_thread_mdelay(1);
    }
    return HAL_DMA_GetError(&hdma_tim3_ch2) == HAL_DMA_ERROR_NONE;
}

static void feedback_thread(void *parameter)
{
    (void)parameter;
    uint32_t buzz_at = 0;
    unsigned tone = PET_FX_NONE;
    PetRgb previous[PET_NUM_LEDS] = {{0}};
    for (;;)
    {
        rt_uint32_t flags;
        bool signal = rt_event_recv(&feedback_evt, FEEDBACK_BIT,
                                    RT_EVENT_FLAG_OR | RT_EVENT_FLAG_CLEAR, MS(36), &flags) == RT_EOK;
        PetModel p;
        lock();
        p = snapshot.pet;
        bool standby = snapshot.standby;
        bool muted = standby || !snapshot.volume || p.character == PET_NAILONG;
        unlock();
        uint32_t now = tick_ms();
        if (signal && !muted)
        {
            tone = p.feedback;
            buzz_at = now;
            play_cue(tone, now);
        }
        uint32_t age = now - buzz_at;
        bool beep = !pet_audio_output_ready() && !muted &&
                    ((tone == PET_FX_GOOD && (age < 40 || (age >= 90 && age < 130))) ||
                    (tone == PET_FX_WARN && age < 74) || (tone == PET_FX_CUE && age < 43) ||
                    (tone == PET_FX_MOVE && age < 37));
        rt_pin_write(BEEP, beep ? PIN_HIGH : PIN_LOW);
        if (!matrix_ok) continue;

        PetRgb frame[PET_NUM_LEDS];
        if (standby) memset(frame, 0, sizeof(frame));
        else pet_lights(&p, now, frame);
        if (!memcmp(frame, previous, sizeof(frame))) continue;
        for (unsigned i = 0; i < PET_NUM_LEDS; ++i)
            led_matrix_set_color(i, (pixel_rgb_t){frame[i].r, frame[i].g, frame[i].b});
        led_matrix_reflash();
        if (!matrix_complete())
        {
            matrix_ok = false;
            rt_pin_write(LED_ONBOARD_MATRIX_EN_PIN, PIN_HIGH);
            rt_kprintf("[pet] LED DMA fault; pet interaction remains active\n");
            continue;
        }
        memcpy(previous, frame, sizeof(frame));
        lock();
        ++stats.led_frames;
        stats.led_crc = pet_crc32(frame, sizeof(frame));
        stats.led_center = frame[PET_PIXEL_CENTER].r + frame[PET_PIXEL_CENTER].g +
                           frame[PET_PIXEL_CENTER].b;
        unlock();
    }
}

static void storage_thread(void *parameter)
{
    (void)parameter;
    pet_tf_init();
    if (snapshot.store != PET_SAVE_READY) return;
    uint32_t saved_version = 0;
    for (;;)
    {
        rt_uint32_t bits;
        rt_event_recv(&storage_evt, SAVE_DIRTY | SAVE_FORCE, RT_EVENT_FLAG_OR | RT_EVENT_FLAG_CLEAR,
                      RT_WAITING_FOREVER, &bits);
        if (!(bits & SAVE_FORCE))
        {
            rt_uint32_t more;
            rt_event_recv(&storage_evt, SAVE_FORCE, RT_EVENT_FLAG_OR | RT_EVENT_FLAG_CLEAR, MS(1250), &more);
        }
        PetProfile profile;
        uint32_t version;
        lock();
        profile = snapshot.pet.profile;
        version = profile_version;
        unlock();
        if (version == saved_version && !(bits & SAVE_FORCE)) continue;
        bool ok = pet_store_write(&store, &profile);
        lock();
        snapshot.store = ok ? PET_SAVE_READY : PET_SAVE_ERROR;
        if (ok)
        {
            saved_version = version;
            ++stats.saves;
            stats.sequence = store.sequence;
        }
        unlock();
        if (ok) rt_kprintf("[pet] saved slot=%c seq=%lu interactions=%lu\n",
                          'A' + store.active, (unsigned long)store.sequence, (unsigned long)profile.interactions);
        else rt_kprintf("[pet] save failed; previous slot preserved\n");
    }
}

static void status_print(bool full)
{
    PetDisplay d;
    PetStats s;
    lock();
    d = snapshot;
    s = stats;
    unlock();
    rt_kprintf("PET page=%u mood=%u style=%u quiet=%u interactions=%lu food=%lu score=%u\n",
        d.pet.page, d.pet.mood, pet_personality(&d.pet.profile), (unsigned)!d.volume,
        (unsigned long)d.pet.profile.interactions, (unsigned long)d.pet.profile.value[PET_FOOD],
        pet_score(&d.pet.profile));
    rt_kprintf("HW mask=%02x lcd=%x 240x%u led=%u t10=%d h10=%d lx10=%lu ps=%u near=%u away=%u lean=%d,%d raw=%d,%d,%d\n",
        d.health, (unsigned)s.lcd_id, d.height, matrix_ok, d.temp10, d.hum10, (unsigned long)d.lux10,
        d.proximity, s.near_at, s.away_at, d.pet.lean_x, d.pet.lean_y, s.ax, s.ay, s.az);
    rt_kprintf("SAVE state=%u seq=%lu writes=%lu GAME state=%u round=%u flash=%u index=%u result=%lu x=%ld y=%ld rtc=%02u:%02u\n",
        d.store, (unsigned long)s.sequence, (unsigned long)s.saves,
        d.pet.game.state, d.pet.game.length, d.pet.game.flash_key, d.pet.game.index,
        (unsigned long)d.pet.game.result, (long)d.pet.game.x, (long)d.pet.game.y, d.hour, d.minute);
    if (full)
    {
        rt_kprintf("GAME detail target=%u lane=%u lives=%u menu=%u\n",
                   d.pet.game.target, d.pet.game.lane, d.pet.game.lives, d.pet.menu);
        rt_kprintf("DLC character=%u selection=%u action=%u voice=%u\n",
                   d.pet.character, d.pet.selection, d.pet.nailong.action, pet_voice_state());
        uint32_t laugh_starts, laugh_samples;
        pet_audio_laugh_stats(&laugh_starts, &laugh_samples);
        rt_kprintf("LAUGH starts=%lu samples=%lu\n", (unsigned long)laugh_starts, (unsigned long)laugh_samples);
        rt_kprintf("OUTPUT volume=%u standby=%u earphone=%u samples=%lu simulated=%u\n",
                   d.volume, d.standby, pet_audio_output_ready(),
                   (unsigned long)pet_audio_played_blocks(), d.simulated);
        rt_kprintf("PERF tick=%lu imu=%lu ap=%lu aht=%lu pcm=%lu signal=%u mic=%lu/%lu claps=%lu\n",
            (unsigned long)tick_ms(), (unsigned long)s.imu_samples, (unsigned long)s.ap_samples,
            (unsigned long)s.aht_samples, (unsigned long)s.audio_blocks, s.signal,
            (unsigned long)s.mic_peak, (unsigned long)s.mic_floor, (unsigned long)s.claps);
        rt_kprintf("SHAKE events=%lu span_ms=%lu\n",
            (unsigned long)s.shake_events, (unsigned long)s.shake_duration);
        rt_kprintf("LED frames=%lu crc=%08x center=%lu\n",
            (unsigned long)s.led_frames, (unsigned)s.led_crc, (unsigned long)s.led_center);
        rt_kprintf("PERF frames=%lu frame_max_ms=%lu irq=%lu key_to_engine=%lu worst=%lu drops=%lu beat=%lu\n",
            (unsigned long)s.frames, (unsigned long)s.longest_frame, (unsigned long)key_interrupts,
            (unsigned long)s.last_dispatch, (unsigned long)s.max_dispatch,
            (unsigned long)missed_events, (unsigned long)s.beat);
    }
}

static void ir_print(void)
{
    PetRemoteStats ir;
    pet_remote_stats(&ir);
    rt_kprintf("IR ready=%u addr=%02x cmd=%02x frames=%lu repeats=%lu mapped=%lu unmapped=%lu drops=%lu\n",
               ir.ready, ir.address, ir.command, (unsigned long)ir.frames, (unsigned long)ir.repeats,
               (unsigned long)ir.dispatched, (unsigned long)ir.unmapped, (unsigned long)ir.dropped);
    rt_kprintf("IR stop-to-worker ms=%lu max=%lu\n",
               (unsigned long)ir.last_dispatch_ms, (unsigned long)ir.max_dispatch_ms);
}

static int number(const char *text, int min, int max, int *value)
{
    char *end;
    long n = strtol(text, &end, 10);
    if (!*text || *end || n < min || n > max) return 0;
    *value = n;
    return 1;
}

static int pet_cli(int argc, char **argv)
{
    int a, b;
    if (!started) { rt_kprintf("SparkLife is starting\n"); return 1; }
    if (argc == 1 || !strcmp(argv[1], "status")) { status_print(true); return 0; }
    if (!strcmp(argv[1], "sound") && argc == 2)
    {
        pet_emit(PET_REMOTE_VOLUME, 0, 0);
        return 0;
    }
    if (!strcmp(argv[1], "talk") && argc == 2)
    {
        pet_emit(PET_OPEN, PET_VOICE, 0);
        pet_emit(PET_CONFIRM, 0, 0);
        return 0;
    }
    if (!strcmp(argv[1], "ir"))
    {
        if (argc == 2) { ir_print(); return 0; }
        if (argc == 3 && !strcmp(argv[2], "trace"))
        {
            PetRemoteSample samples[PET_REMOTE_HISTORY];
            unsigned count = pet_remote_history(samples);
            for (unsigned i = 0; i < count; ++i)
                rt_kprintf("IR trace tick=%lu addr=%02x cmd=%02x\n",
                           (unsigned long)samples[i].tick, samples[i].address, samples[i].command);
            return 0;
        }
        PetEvent action;
        bool decoded = false;
        if (argc == 3 && number(argv[2], 0, 9, &a)) decoded = pet_remote_digit(a, &action);
        else if (argc == 4 && !strcmp(argv[2], "code"))
        {
            char *end;
            unsigned long code = strtoul(argv[3], &end, 16);
            if (*argv[3] && !*end && code <= 255) decoded = pet_remote_map(0, code, &action);
        }
        if (!decoded) return 1;
        pet_emit(action.kind, action.a, action.b);
        rt_kprintf("DIAGNOSTIC IR action=%u param=%d\n", action.kind, action.a);
        return 0;
    }
    if (!strcmp(argv[1], "lcd"))
    {
        if (argc == 2) lcd_request = 1;
        else if (argc == 3 && !strcmp(argv[2], "reset")) lcd_request = 2;
        else if (argc == 3 && !strcmp(argv[2], "bars")) lcd_request = 3;
        else if (argc == 3 && !strcmp(argv[2], "dark")) lcd_request = 4;
        else return 1;
        rt_mb_send(&gui_mb, 1);
        return 0;
    }
    if (!strcmp(argv[1], "save"))
    {
        rt_event_send(&storage_evt, SAVE_FORCE);
        return 0;
    }
    if (!strcmp(argv[1], "clock") && argc == 4 &&
        number(argv[2], 0, 23, &a) && number(argv[3], 0, 59, &b))
        return pet_clock_request(a, b) ? 0 : 1;
    if (!strcmp(argv[1], "keys"))
    {
        rt_kprintf("KEY levels UP=%u RIGHT=%u DOWN=%u LEFT=%u\n", (unsigned)rt_pin_read(keys[0]),
            (unsigned)rt_pin_read(keys[1]), (unsigned)rt_pin_read(keys[2]), (unsigned)rt_pin_read(keys[3]));
        return 0;
    }
    if (!strcmp(argv[1], "fault") && argc == 3 && number(argv[2], 0, 15, &a))
    {
        simulated_faults = a;
        rt_kprintf("DIAGNOSTIC fault mask=%02x\n", a);
        return 0;
    }
    if (!strcmp(argv[1], "sim") && argc > 2)
    {
        const char *op = argv[2];
        if (!strcmp(op, "tilt") && argc == 5 &&
            number(argv[3], -80, 80, &a) && number(argv[4], -80, 80, &b))
            pet_emit(PET_SHOW_LEAN, a, b);
        else if (!strcmp(op, "key") && argc == 4 && number(argv[3], 0, 3, &a)) pet_emit(PET_KEY, a, 0);
        else if (!strcmp(op, "feed")) pet_emit(PET_FEED, 0, 0);
        else if (!strcmp(op, "near")) pet_emit(PET_NEAR, 0, 0);
        else if (!strcmp(op, "wave")) pet_emit(PET_WAVE, 0, 0);
        else if (!strcmp(op, "shake")) pet_emit(PET_SHAKE, 0, 0);
        else if (!strcmp(op, "clap")) pet_emit(PET_CLAP, 0, 0);
        else if (!strcmp(op, "dark")) pet_emit(PET_SHOW_LIGHT, 1, 0);
        else if (!strcmp(op, "normal")) pet_emit(PET_SHOW_LIGHT, 0, 0);
        else if (!strcmp(op, "bright")) pet_emit(PET_SHOW_LIGHT, 2, 0);
        else if (!strcmp(op, "hot")) pet_emit(PET_SHOW_ENV, 48, PET_HOT);
        else if (!strcmp(op, "cold")) pet_emit(PET_SHOW_ENV, 48, PET_COLD);
        else if (!strcmp(op, "damp")) pet_emit(PET_SHOW_ENV, 52, PET_DAMP);
        else if (!strcmp(op, "dry")) pet_emit(PET_SHOW_ENV, 54, PET_DRY);
        else return 1;
        rt_kprintf("DIAGNOSTIC simulated %s\n", op);
        return 0;
    }
    if (!strcmp(argv[1], "style") && argc == 3 && number(argv[2], 0, 4, &a))
    {
        pet_emit(PET_STYLE, a, 0);
        return 0;
    }
    if (!strcmp(argv[1], "back")) { pet_emit(PET_BACK, 0, 0); return 0; }
    if (!strcmp(argv[1], "retry")) { pet_emit(PET_RESTART, 0, 0); return 0; }
    static const struct { const char *name; uint8_t page; } pages[] = {
        {"home", PET_HOME}, {"menu", PET_MENU}, {"stats", PET_STATUS},
        {"demo", PET_DEMO}, {"magic", PET_MAGIC}, {"food", PET_RESTAURANT},
        {"wardrobe", PET_WARDROBE}, {"scenes", PET_SCENES}, {"voice", PET_VOICE},
        {"pets", PET_SELECT}, {"park", PET_NAILONG_PARK}
    };
    for (unsigned i = 0; i < sizeof(pages) / sizeof(pages[0]); ++i)
        if (!strcmp(argv[1], pages[i].name)) { pet_emit(PET_OPEN, pages[i].page, 0); return 0; }
    rt_kprintf("pet status|home|menu|stats|demo|style N\n");
    rt_kprintf("pet save|clock H M|keys|back|retry|fault MASK|sim ACTION\n");
    rt_kprintf("pet magic|food|wardrobe|scenes|ir [DIGIT|code HEX]\n");
    rt_kprintf("pet pets|park|voice\n");
    return 1;
}
MSH_CMD_EXPORT_ALIAS(pet_cli, pet, SparkLife controls and diagnostics);

int main(void)
{
    if (rt_sem_init(&key_sem, "mimokey", 0, RT_IPC_FLAG_PRIO) != RT_EOK ||
        rt_mutex_init(&pet_mutex, "mimolck", RT_IPC_FLAG_PRIO) != RT_EOK ||
        rt_mq_init(&pet_mq, "mimomq", mq_pool, sizeof(PetEvent), sizeof(mq_pool), RT_IPC_FLAG_FIFO) != RT_EOK ||
        rt_mb_init(&gui_mb, "mimogui", gui_pool, sizeof(gui_pool) / sizeof(gui_pool[0]), RT_IPC_FLAG_FIFO) != RT_EOK ||
        rt_event_init(&feedback_evt, "mimosfx", RT_IPC_FLAG_FIFO) != RT_EOK ||
        rt_event_init(&storage_evt, "mimosav", RT_IPC_FLAG_FIFO) != RT_EOK)
    {
        rt_kprintf("[pet] IPC initialization failed\n");
        return -1;
    }
    rt_pin_mode(BEEP, PIN_MODE_OUTPUT);
    rt_pin_write(BEEP, PIN_LOW);
    /* PA7 is the fixed TIM3_CH2 data output to the SK6805 buffer on Spark-1. */
    __HAL_RCC_GPIOA_CLK_ENABLE();
    GPIO_InitTypeDef strip_pin = {0};
    strip_pin.Pin = GPIO_PIN_7;
    strip_pin.Mode = GPIO_MODE_AF_PP;
    strip_pin.Pull = GPIO_NOPULL;
    strip_pin.Speed = GPIO_SPEED_FREQ_VERY_HIGH;
    strip_pin.Alternate = GPIO_AF2_TIM3;
    HAL_GPIO_Init(GPIOA, &strip_pin);
    matrix_ok = led_matrix_init() == RT_EOK && matrix_complete();
    snapshot.hour = 255;
    stats.lcd_id = pet_lcd_init();
    snapshot.height = pet_lcd_height();
    PetProfile p;
    pet_defaults(&p);
    snapshot.store = pet_store_open(&store, &p);
    snapshot.volume = p.quiet ? 0 : PET_VOLUME_DEFAULT;
    p.quiet = 0;  /* The old mute flag supplies only the initial volume. */
    stats.sequence = store.sequence;
    pet_init(&life, &p, tick_ms());
    snapshot.pet = life;
    pet_audio_set_volume(snapshot.volume);
    rt_kprintf("[pet] SparkLife portrait, LCD=%x 240x%u, LED=%u, save=%u seq=%lu, interactions=%lu\n",
               (unsigned)stats.lcd_id, snapshot.height, matrix_ok, snapshot.store,
               (unsigned long)stats.sequence, (unsigned long)p.interactions);
    struct {
        const char *name;
        void (*entry)(void *);
        unsigned stack, priority;
    } threads[] = {
        {"sp-key", key_thread, 1536, 8}, {"sp-imu", pet_motion_thread, 2304, 10},
        {"sp-core", engine_thread, 2048, 12}, {"sp-ui", gui_thread, 3072, 21},
        {"sp-sfx", feedback_thread, 1792, 18}, {"sp-env", pet_env_thread, 2048, 20},
        {"sp-save", storage_thread, 2560, 25}, {"sp-mic", pet_audio_thread, 2048, 14}
    };
    for (unsigned i = 0; i < sizeof(threads) / sizeof(threads[0]); ++i)
    {
        rt_thread_t task = rt_thread_create(threads[i].name, threads[i].entry, NULL,
                                            threads[i].stack, threads[i].priority, 8);
        if (!task || rt_thread_startup(task) != RT_EOK)
            rt_kprintf("[pet] unable to start %s\n", threads[i].name);
    }
    pet_voice_start();
    if (!pet_remote_init()) rt_kprintf("[pet] IR unavailable; panel keys active\n");
    started = 1;
    return 0;
}
