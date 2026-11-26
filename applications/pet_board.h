#ifndef SPARKLIFE_BOARD_H
#define SPARKLIFE_BOARD_H

#include <rtthread.h>
#include "pet_ui.h"

enum { PET_HW_IMU = 1, PET_HW_LIGHT = 2, PET_HW_AHT = 4, PET_HW_AUDIO = 8 };
enum { PET_SAVE_PENDING, PET_SAVE_READY, PET_SAVE_PROTECTED, PET_SAVE_ERROR };

typedef struct {
    uint32_t led_frames, imu_samples, ap_samples, aht_samples, audio_blocks;
    uint32_t frames, longest_frame, led_crc, led_center, last_dispatch, max_dispatch;
    uint32_t saves, sequence, lcd_id, mic_peak, mic_floor, claps;
    uint32_t beat;
    int16_t ax, ay, az, mx, my;
    uint16_t signal, near_at, away_at;
    uint32_t shake_events, shake_duration;
} PetStats;

void pet_emit_at(unsigned kind, int a, int b, uint32_t tick);
void pet_emit(unsigned kind, int a, int b);
void pet_hw_health(unsigned bit, bool ok);
void pet_hw_shake(uint32_t duration);
void pet_hw_motion(int16_t ax, int16_t ay, int16_t az, int16_t mx, int16_t my);
void pet_hw_light(uint32_t lux10, uint16_t proximity, uint16_t near_at, uint16_t away_at);
void pet_hw_weather(int16_t temp10, int16_t humidity10);
void pet_hw_clock(unsigned hour, unsigned minute);
void pet_hw_audio(unsigned peak, unsigned floor, unsigned clap);
bool pet_hw_enabled(unsigned bit);
bool pet_audio_quiet(void);
void pet_audio_set_volume(unsigned level);
void pet_audio_set_frog(bool active);
void pet_audio_laugh(bool play);
void pet_audio_laugh_stats(uint32_t *starts, uint32_t *samples);
void pet_audio_feedback(unsigned cue);
bool pet_audio_output_ready(void);
uint32_t pet_audio_played_blocks(void);
void pet_motion_thread(void *parameter);
void pet_env_thread(void *parameter);
void pet_audio_thread(void *parameter);
bool pet_clock_request(unsigned hour, unsigned minute);

#endif
