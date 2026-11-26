#ifndef LAB_LOGIC_H
#define LAB_LOGIC_H

#include <stdint.h>

/* Units: temperature and humidity in tenths, light in tenths of lux. */
typedef struct {
    int32_t temperature10;
    int32_t humidity10;
} lab_aht_value;

typedef struct {
    uint32_t lux10;
    uint16_t proximity;
    int proximity_valid;
} lab_light_value;

typedef struct {
    int dark;
    int near;
    int screen_on;
    int pending_on;
    int pending_reason;
    int reason;
    int initialized;
    uint32_t pending_since_ms;
    uint32_t last_change_ms;
} lab_screen_policy;

enum {
    LAB_SCREEN_REASON_NONE = 0,
    LAB_SCREEN_REASON_DARK,
    LAB_SCREEN_REASON_NEAR,
    LAB_SCREEN_REASON_DARK_AND_NEAR,
    LAB_SCREEN_REASON_CLEAR,
    LAB_SCREEN_REASON_SENSOR_INVALID
};

uint8_t lab_crc8(const uint8_t *data, unsigned count);
int lab_decode_aht21(const uint8_t data[7], lab_aht_value *value);
lab_light_value lab_decode_light(uint8_t al, uint8_t ah, uint8_t pl, uint8_t ph);
void lab_screen_init(lab_screen_policy *policy, int screen_on, uint32_t now_ms);
int lab_screen_step(lab_screen_policy *policy, int valid, uint32_t lux10,
                    uint16_t proximity, uint32_t now_ms);
int lab_angle_degrees(int32_t y, int32_t x);
uint32_t lab_isqrt(uint32_t n);
int lab_sin1000(int degrees);

/* Relative heading for a face-up, horizontal board, not magnetic north.
 * Keep sub-degree precision in raw gyro * milliseconds (131000 per degree).
 */
typedef struct {
    int32_t phase;
    int previous_rate;
    uint32_t last_ms;
    int primed;
} lab_heading;
void lab_heading_south(lab_heading *heading);
int lab_heading_step(lab_heading *heading, int corrected_gz, uint32_t now_ms);

#endif
