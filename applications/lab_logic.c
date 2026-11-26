#include "lab_logic.h"

/* AHT21: CRC-8, polynomial 0x31, initial value 0xFF. */
uint8_t lab_crc8(const uint8_t *data, unsigned count)
{
    uint8_t crc = 0xff;
    unsigned i, bit;
    for (i = 0; i < count; ++i) {
        crc ^= data[i];
        for (bit = 0; bit < 8; ++bit)
            crc = (crc & 0x80) ? (uint8_t)((crc << 1) ^ 0x31) : (uint8_t)(crc << 1);
    }
    return crc;
}

int lab_decode_aht21(const uint8_t data[7], lab_aht_value *value)
{
    uint32_t rh, temp;
    if ((data[0] & 0x80) || !(data[0] & 0x08) || lab_crc8(data, 6) != data[6])
        return -1;
    rh = ((uint32_t)data[1] << 12) | ((uint32_t)data[2] << 4) | (data[3] >> 4);
    temp = ((uint32_t)(data[3] & 0x0f) << 16) | ((uint32_t)data[4] << 8) | data[5];
    value->humidity10 = (int32_t)((rh * 1000u) / 1048576u);
    value->temperature10 = (int32_t)((temp * 2000u) / 1048576u) - 500;
    return 0;
}

lab_light_value lab_decode_light(uint8_t al, uint8_t ah, uint8_t pl, uint8_t ph)
{
    lab_light_value value;
    uint32_t raw = (uint32_t)al | ((uint32_t)ah << 8);
    /* AP3216C range 00: 0.35 lux/count, rounded to 0.1 lux. */
    value.lux10 = (raw * 35u + 5u) / 10u;
    value.proximity = (uint16_t)((pl & 0x0fu) | ((ph & 0x3fu) << 4));
    value.proximity_valid = ((pl | ph) & 0x40u) == 0;
    return value;
}

/* 阈值保留实验的光照和接近控制；时间确认抑制短暂波动。 */
#define SCREEN_OFF_CONFIRM_MS  2000u
#define SCREEN_ON_CONFIRM_MS   1200u
#define SCREEN_INVALID_MS      3000u
#define SCREEN_MIN_DWELL_MS    3000u

void lab_screen_init(lab_screen_policy *p, int screen_on, uint32_t now_ms)
{
    p->dark = p->near = 0;
    p->screen_on = !!screen_on;
    p->pending_on = -1;
    p->pending_reason = p->reason = LAB_SCREEN_REASON_NONE;
    p->pending_since_ms = p->last_change_ms = now_ms;
    p->initialized = 1;
}

int lab_screen_step(lab_screen_policy *p, int valid, uint32_t lux10,
                    uint16_t proximity, uint32_t now_ms)
{
    int wanted, reason;
    uint32_t confirm_ms;
    if (!p->initialized) lab_screen_init(p, 1, now_ms);

    if (valid) {
        if (lux10 < 100) p->dark = 1;       /* 低于 10 lx */
        else if (lux10 >= 200) p->dark = 0; /* 高于或等于 20 lx */
        if (proximity >= 160) p->near = 1;
        else if (proximity <= 100) p->near = 0;
        wanted = !(p->dark || p->near);
        reason = wanted ? LAB_SCREEN_REASON_CLEAR :
                 (p->dark && p->near ? LAB_SCREEN_REASON_DARK_AND_NEAR :
                  (p->dark ? LAB_SCREEN_REASON_DARK : LAB_SCREEN_REASON_NEAR));
    } else {
        /* 故障持续时才亮屏；瞬间失效不会立即打断息屏。 */
        wanted = 1;
        reason = LAB_SCREEN_REASON_SENSOR_INVALID;
    }
    if (wanted == p->screen_on) {
        p->pending_on = -1;
        return p->screen_on;
    }
    /* 数据恢复和故障亮屏各自连续计时，短暂恢复不会沿用无效数据的计时。 */
    if (p->pending_on != wanted || (wanted && p->pending_reason != reason)) {
        p->pending_on = wanted;
        p->pending_since_ms = now_ms;
    }
    p->pending_reason = reason;
    confirm_ms = reason == LAB_SCREEN_REASON_SENSOR_INVALID ? SCREEN_INVALID_MS :
                 (wanted ? SCREEN_ON_CONFIRM_MS : SCREEN_OFF_CONFIRM_MS);
    /* 无符号时间差同时支持 32 位毫秒计数回绕。 */
    if ((uint32_t)(now_ms - p->pending_since_ms) >= confirm_ms &&
        (uint32_t)(now_ms - p->last_change_ms) >= SCREEN_MIN_DWELL_MS) {
        p->screen_on = wanted;
        p->last_change_ms = now_ms;
        p->reason = p->pending_reason;
        p->pending_on = -1;
    }
    return p->screen_on;
}

/* 不依赖 libm 的整数近似 atan2，适合演示倾角，并非精密姿态解算。 */
int lab_angle_degrees(int32_t y, int32_t x)
{
    int64_t ay = y < 0 ? -(int64_t)y : y;
    int64_t r, r2, r3, angle100;
    if (x == 0 && y == 0) return 0;
    if (x >= 0) {
        r = ((int64_t)x - ay) * 10000 / ((int64_t)x + ay);
        angle100 = 4500;
    } else {
        r = ((int64_t)x + ay) * 10000 / (ay - (int64_t)x);
        angle100 = 13500;
    }
    r2 = r * r / 10000;
    r3 = r2 * r / 10000;
    angle100 += (1125 * r3 - 5625 * r) / 10000;
    return y < 0 ? -(int)((angle100 + 50) / 100) : (int)((angle100 + 50) / 100);
}

uint32_t lab_isqrt(uint32_t n)
{
    uint32_t result = 0, bit = 1u << 30;
    while (bit > n) bit >>= 2;
    while (bit) {
        if (n >= result + bit) {
            n -= result + bit;
            result = (result >> 1) + bit;
        } else result >>= 1;
        bit >>= 2;
    }
    return result;
}

/* Bhaskara 近似：用于绘制方向箭头，输出范围 -1000～1000。 */
int lab_sin1000(int degrees)
{
    int sign = 1, product;
    degrees %= 360;
    if (degrees < 0) degrees += 360;
    if (degrees > 180) { degrees -= 180; sign = -1; }
    product = degrees * (180 - degrees);
    return sign * (4 * product * 1000 / (40500 - product));
}

#define HEADING_PER_DEGREE 131000L
#define HEADING_CIRCLE    (360L * HEADING_PER_DEGREE)

void lab_heading_south(lab_heading *h)
{
    h->phase = 180L * HEADING_PER_DEGREE;
    h->previous_rate = 0;
    h->last_ms = 0;
    h->primed = 0;
}

int lab_heading_step(lab_heading *h, int corrected_gz, uint32_t now_ms)
{
    uint32_t elapsed = now_ms - h->last_ms;
    int64_t phase;
    /* About 0.2 deg/s: suppress stationary sensor noise without rounding
     * ordinary slow turns to zero. Bias is removed before this function.
     */
    if (corrected_gz >= -26 && corrected_gz <= 26) corrected_gz = 0;
    if (corrected_gz > 65535) corrected_gz = 65535;
    if (corrected_gz < -65535) corrected_gz = -65535;
    if (h->primed && elapsed <= 200u) {
        /* Positive sensor Z rotation is CCW with the LCD face up. Compass
         * headings increase clockwise, hence subtraction. Trapezoidal
         * integration uses measured time, not the nominal thread delay.
         */
        phase = (int64_t)h->phase -
                ((int64_t)corrected_gz + h->previous_rate) * elapsed / 2;
        phase %= HEADING_CIRCLE;
        if (phase < 0) phase += HEADING_CIRCLE;
        h->phase = (int32_t)phase;
    }
    /* Do not integrate an unobserved long pause or the first sample. */
    h->previous_rate = corrected_gz;
    h->last_ms = now_ms;
    h->primed = 1;
    return (int)((h->phase + HEADING_PER_DEGREE / 2) / HEADING_PER_DEGREE) % 360;
}
