#ifndef SPARKLIFE_TTS_WS_H
#define SPARKLIFE_TTS_WS_H

#include "pet_tls.h"

enum { PET_TTS_WS_ERROR = -1, PET_TTS_WS_EVENT = -2 };

typedef struct {
    PetTlsLink *link;
    unsigned header_size, frame_left, text_size, control_size, upgrade_status;
    int upgrade_error;
    uint8_t frame, fragment;
    bool frame_open;
    uint8_t header[10], control[125];
    char event[384];
} PetTtsWs;

bool pet_tts_ws_open(PetTtsWs *ws, const char *key, bool (*interrupted)(void));
bool pet_tts_ws_text(PetTtsWs *ws, const char *text, size_t length);
bool pet_tts_ws_finish(PetTtsWs *ws);
/* Positive counts are PCM. Zero means the socket has no more data ready. */
int pet_tts_ws_read(PetTtsWs *ws, uint8_t *audio, unsigned capacity);
void pet_tts_ws_close(PetTtsWs *ws);

#endif
