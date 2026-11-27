#ifndef SPARKLIFE_VOICE_TRIM_H
#define SPARKLIFE_VOICE_TRIM_H

#include <stdint.h>

enum {
    PET_VOICE_FRAME_MS = 20,
    PET_VOICE_FRAME_SAMPLES = 320,
    PET_VOICE_FRAME_BYTES = PET_VOICE_FRAME_SAMPLES * sizeof(int16_t),
    PET_VOICE_RECORD_LIMIT_MS = 7900,
    PET_VOICE_LEVELS = PET_VOICE_RECORD_LIMIT_MS / PET_VOICE_FRAME_MS + 2
};

typedef struct {
    uint16_t levels[PET_VOICE_LEVELS];
    unsigned count;
} PetVoiceTrim;

typedef struct {
    unsigned offset, length;
} PetVoiceSlice;

void pet_voice_trim_add(PetVoiceTrim *trim, const int16_t *frame);
PetVoiceSlice pet_voice_trim_slice(const PetVoiceTrim *trim);

#endif
