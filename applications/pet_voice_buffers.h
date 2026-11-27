#ifndef SPARKLIFE_VOICE_BUFFERS_H
#define SPARKLIFE_VOICE_BUFFERS_H

#include <stdint.h>

enum {
    PET_VOICE_AUDIO_AREA = 18432,
    PET_VOICE_JSON_BYTES = 4096,
    PET_VOICE_PARSE_BYTES = 4864,
    PET_VOICE_PCM_BYTES = PET_VOICE_AUDIO_AREA + PET_VOICE_JSON_BYTES + PET_VOICE_PARSE_BYTES
};

/* Transcription and chat use the scratch regions before audio is queued.
   Once synthesis starts, the ring buffer can use the entire area. */
typedef union {
    struct {
        uint8_t audio[PET_VOICE_AUDIO_AREA];
        char json[PET_VOICE_JSON_BYTES];
        uint8_t arena[PET_VOICE_PARSE_BYTES];
    } preparing;
    uint8_t pcm[PET_VOICE_PCM_BYTES];
} PetVoiceBuffers;

extern PetVoiceBuffers pet_voice_buffers;

#endif
