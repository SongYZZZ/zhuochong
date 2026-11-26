#ifndef SPARKLIFE_VOICE_H
#define SPARKLIFE_VOICE_H

#include <stdbool.h>
#include <stdint.h>

enum {
    PET_VOICE_OFFLINE, PET_VOICE_WIFI, PET_VOICE_GATEWAY, PET_VOICE_READY,
    PET_VOICE_STARTING, PET_VOICE_RECORDING, PET_VOICE_THINKING,
    PET_VOICE_SPEAKING, PET_VOICE_ERROR, PET_VOICE_API
};

void pet_voice_start(void);
unsigned pet_voice_state(void);
bool pet_voice_busy(void);
void pet_voice_toggle(unsigned character, unsigned health, int16_t temperature, int16_t humidity, uint32_t light);
void pet_voice_cancel(void);
void pet_voice_capture(const int16_t *stereo, unsigned frames);
bool pet_voice_play(int16_t *stereo, unsigned frames, unsigned volume);

#endif
