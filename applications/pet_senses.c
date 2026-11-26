#include <board.h>
#include <rtdevice.h>
#include <stdlib.h>
#include "lab_sensors.h"
#include "pet_board.h"
#include "pet_motion.h"

#define WAIT_MS(ms) rt_tick_from_millisecond(ms)

static bool reached(uint32_t time, uint32_t due) { return (int32_t)(time - due) >= 0; }

void pet_motion_thread(void *parameter)
{
    (void)parameter;
    struct rt_i2c_bus_device *bus = rt_i2c_bus_device_find("i2c2");
    uint8_t address = 0, who = 0, failures = 0;
    PetMotion motion = {0};
    bool online = false;
    lab_motion_raw raw;
    uint32_t retry = rt_tick_get();
    uint32_t next = retry;
    for (;;)
    {
        uint32_t now = rt_tick_get();
        if (pet_hw_enabled(PET_HW_IMU))
        {
            if (!online && reached(now, retry))
            {
                online = lab_imu_init(bus, &address, &who) == 0;
                retry = now + WAIT_MS(2500);
                if (online) rt_kprintf("[pet] ICM20608 ready id=0x%02x\n", who);
            }
            if (online)
            {
                if (lab_imu_read(bus, address, &raw) == 0)
                {
                    int16_t x, y;
                    failures = 0;
                    if (pet_motion_sample(&motion, raw.ax, raw.ay, raw.az,
                                          raw.gx, raw.gy, raw.gz, now, &x, &y))
                    {
                        pet_hw_shake(motion.last_duration);
                        pet_emit_at(PET_SHAKE, 0, 0, now);
                    }
                    pet_hw_motion(raw.ax, raw.ay, raw.az, x, y);
                }
                else if (++failures >= 3)
                {
                    online = false;
                    retry = now + WAIT_MS(2500);
                }
            }
        }
        if (!online || !pet_hw_enabled(PET_HW_IMU)) pet_hw_health(PET_HW_IMU, false);
        next += WAIT_MS(20);
        now = rt_tick_get();
        if (!reached(now, next)) rt_thread_delay(next - now);
        else { next = now; rt_thread_mdelay(2); }
    }
}

static RTC_HandleTypeDef rtc;
static uint32_t clock_input;                 /* minute of day plus one */
static bool clock_started;

bool pet_clock_request(unsigned hour, unsigned minute)
{
    if (hour > 23 || minute > 59) return false;
    rt_base_t level = rt_hw_interrupt_disable();
    clock_input = 1 + hour * 60 + minute;
    rt_hw_interrupt_enable(level);
    return true;
}

static void read_clock(void)
{
    if (!clock_started)
    {
        if (!__HAL_RCC_GET_FLAG(RCC_FLAG_LSERDY)) return;
        HAL_PWR_EnableBkUpAccess();
        __HAL_RCC_RTC_ENABLE();
        rtc.Instance = RTC;
        rtc.Init.HourFormat = RTC_HOURFORMAT_24;
        rtc.Init.AsynchPrediv = 127;
        rtc.Init.SynchPrediv = 255;
        rtc.Init.OutPut = RTC_OUTPUT_DISABLE;
        rtc.Init.OutPutPolarity = RTC_OUTPUT_POLARITY_HIGH;
        rtc.Init.OutPutType = RTC_OUTPUT_TYPE_OPENDRAIN;
        clock_started = HAL_RTC_Init(&rtc) == HAL_OK;
        if (!clock_started) return;
    }
    rt_base_t level = rt_hw_interrupt_disable();
    uint32_t request = clock_input;
    clock_input = 0;
    rt_hw_interrupt_enable(level);
    RTC_TimeTypeDef t = {0};
    RTC_DateTypeDef d = {0};
    if (request)
    {
        t.Hours = (request - 1) / 60;
        t.Minutes = (request - 1) % 60;
        if (HAL_RTC_SetTime(&rtc, &t, RTC_FORMAT_BIN) == HAL_OK)
            HAL_RTCEx_BKUPWrite(&rtc, RTC_BKP_DR12, 0x53504b37u);
    }
    if (HAL_RTCEx_BKUPRead(&rtc, RTC_BKP_DR12) == 0x53504b37u &&
        HAL_RTC_GetTime(&rtc, &t, RTC_FORMAT_BIN) == HAL_OK)
    {
        /* Reading the date also unlocks the RTC shadow registers. */
        HAL_RTC_GetDate(&rtc, &d, RTC_FORMAT_BIN);
        pet_hw_clock(t.Hours, t.Minutes);
    }
}

typedef struct {
    uint32_t near_candidate, near_stamp, last_wave, previous_dark;
    uint32_t light_base_x8;
    uint16_t prox_base_x8;
    uint8_t initialized, near, dark, bright, near_count, dark_count, bright_count;
} LightFilter;

static unsigned min_u(unsigned a, unsigned b) { return a < b ? a : b; }
static unsigned max_u(unsigned a, unsigned b) { return a > b ? a : b; }

static void observe_light(LightFilter *f, const lab_light_value *light, uint32_t now)
{
    if (!f->initialized)
    {
        f->light_base_x8 = min_u(light->lux10, 26000) * 8;
        f->prox_base_x8 = min_u(light->proximity, 260) * 8;
        f->initialized = 1;
    }
    unsigned baseline = f->prox_base_x8 / 8;
    unsigned near_at = max_u(40, baseline + 38), away_at = max_u(23, baseline + 19);
    if (light->proximity_valid)
    {
        bool is_near = light->proximity >= (f->near ? away_at : near_at);
        if (is_near != f->near)
        {
            if (!f->near_count) f->near_candidate = now;
            if (++f->near_count >= 2)
            {
                f->near = is_near;
                f->near_count = 0;
                if (is_near)
                {
                    f->near_stamp = f->near_candidate;
                    pet_emit_at(PET_NEAR, 0, 0, f->near_stamp);
                }
                else if (now - f->near_stamp <= WAIT_MS(630) && now - f->last_wave > WAIT_MS(850))
                {
                    f->last_wave = now;
                    pet_emit_at(PET_WAVE, 0, 0, now);
                }
            }
        }
        else f->near_count = 0;
        if (!f->near && light->proximity < near_at)
            f->prox_base_x8 = (31 * f->prox_base_x8 + light->proximity * 8) / 32;
    }

    unsigned light_base = f->light_base_x8 / 8;
    unsigned dark_limit = min_u(170, max_u(65, light_base / 7));
    if (f->dark) dark_limit = dark_limit * 2 + 20;
    bool dark = light->lux10 < dark_limit;
    if (dark != f->dark)
    {
        unsigned confirm = dark ? 7 : 3;
        if (++f->dark_count >= confirm)
        {
            f->dark = dark;
            f->dark_count = 0;
            f->previous_dark = now;
            pet_emit_at(dark ? PET_DARK : PET_LIGHT, 0, 0, now);
        }
    }
    else f->dark_count = 0;

    unsigned bright_limit = min_u(24000, max_u(1800, light_base * 3 + 600));
    if (f->bright) bright_limit = bright_limit * 3 / 4;
    bool bright = !dark && light->lux10 > bright_limit;
    if (bright != f->bright)
    {
        if (++f->bright_count >= 3)
        {
            f->bright = bright;
            f->bright_count = 0;
            pet_emit_at(PET_GLARE, bright, 0, now);
        }
    }
    else f->bright_count = 0;
    if (!f->dark && !bright && now - f->previous_dark > WAIT_MS(800))
        f->light_base_x8 = (63 * f->light_base_x8 + min_u(light->lux10, 30000) * 8) / 64;
    pet_hw_light(light->lux10, light->proximity, near_at, away_at);
}

static void observe_aht(const lab_aht_value *v, int *baseline10, int *last_ambient)
{
    int t = v->temperature10, h = v->humidity10;
    if (*baseline10 == -1000) *baseline10 = t;
    int humidity_penalty = h > 580 ? (h - 580) / 5 : h < 360 ? (360 - h) / 5 : 0;
    int temperature_penalty = abs(t - 245) / 3;
    int comfort = 100 - temperature_penalty - humidity_penalty;
    int ambient = PET_CALM;
    if (t >= (*last_ambient == PET_HOT ? 286 : 298) ||
        (t >= 256 && t - *baseline10 >= (*last_ambient == PET_HOT ? 20 : 30)))
        ambient = PET_HOT;
    else if (t <= (*last_ambient == PET_COLD ? 191 : 182))
        ambient = PET_COLD;
    else if (h >= (*last_ambient == PET_DAMP ? 702 : 748))
        ambient = PET_DAMP;
    else if (h < (*last_ambient == PET_DRY ? 322 : 284))
        ambient = PET_DRY;
    *last_ambient = ambient;
    pet_hw_weather(t, h);
    pet_emit(PET_ENV, comfort, ambient);
}

void pet_env_thread(void *parameter)
{
    (void)parameter;
    struct rt_i2c_bus_device *bus2 = rt_i2c_bus_device_find("i2c2");
    struct rt_i2c_bus_device *bus3 = rt_i2c_bus_device_find("i2c3");
    LightFilter filter = {0};
    uint32_t now = rt_tick_get();
    uint32_t light_due = now, aht_due = now, clock_due = now;
    bool ap = false, aht = false, converting = false;
    unsigned light_errors = 0;
    int baseline10 = -1000, last_ambient = PET_CALM;
    for (;;)
    {
        now = rt_tick_get();
        if (reached(now, light_due))
        {
            light_due = now + WAIT_MS(50);
            if (!pet_hw_enabled(PET_HW_LIGHT))
            {
                if (filter.dark) pet_emit(PET_LIGHT, 0, 0);
                if (filter.bright) pet_emit(PET_GLARE, 0, 0);
                filter.dark = filter.bright = 0;
                pet_hw_health(PET_HW_LIGHT, false);
            }
            else
            {
                if (!ap) ap = lab_ap_init(bus2) == 0;
                lab_light_value raw;
                if (ap && lab_ap_read(bus2, &raw) == 0)
                {
                    light_errors = 0;
                    observe_light(&filter, &raw, rt_tick_get());
                }
                else if (!ap || ++light_errors >= 3)
                {
                    if (filter.dark) pet_emit(PET_LIGHT, 0, 0);
                    if (filter.bright) pet_emit(PET_GLARE, 0, 0);
                    filter.dark = filter.bright = 0;
                    pet_hw_health(PET_HW_LIGHT, false);
                    ap = false;
                    light_due = now + WAIT_MS(1600);
                }
            }
        }
        if (reached(now, aht_due))
        {
            aht_due = now + WAIT_MS(900);
            if (!pet_hw_enabled(PET_HW_AHT))
            {
                pet_hw_health(PET_HW_AHT, false);
                converting = false;
                pet_emit(PET_ENV, 75, PET_CALM);
            }
            else
            {
                if (!aht) aht = lab_aht_init(bus3) == 0;
                if (aht && !converting)
                {
                    uint8_t req[] = {0xac, 0x33, 0};
                    converting = rt_i2c_master_send(bus3, 0x38, 0, req, sizeof(req)) == sizeof(req);
                    if (converting) aht_due = rt_tick_get() + WAIT_MS(92);
                    else aht = false;
                }
                else if (aht)
                {
                    uint8_t data[7];
                    lab_aht_value v;
                    converting = false;
                    if (rt_i2c_master_recv(bus3, 0x38, 0, data, sizeof(data)) == sizeof(data) &&
                        lab_decode_aht21(data, &v) == 0)
                        observe_aht(&v, &baseline10, &last_ambient);
                    else aht = false;
                }
                if (!aht)
                {
                    pet_hw_health(PET_HW_AHT, false);
                    pet_emit(PET_ENV, 75, PET_CALM);
                }
            }
        }
        if (reached(now, clock_due))
        {
            read_clock();
            clock_due = now + WAIT_MS(500);
        }
        rt_thread_mdelay(8);
    }
}
