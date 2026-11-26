#ifndef SPARKLIFE_VOICE_STORE_H
#define SPARKLIFE_VOICE_STORE_H

#include <stdbool.h>
#include <stdint.h>

#define PET_VOICE_KEY_MAX 80
#define PET_VOICE_RECORD_BYTES (256u * 1024u)

typedef struct {
    char ssid[33];
    char password[33];
    char api_key[PET_VOICE_KEY_MAX + 1];
} PetVoiceSettings;

bool pet_voice_store_open(PetVoiceSettings *settings);
bool pet_voice_store_save(const PetVoiceSettings *settings);
bool pet_voice_store_writable(void);
bool pet_voice_spool_prepare(void);
bool pet_voice_spool_begin(void);
bool pet_voice_spool_write(uint8_t *data, unsigned length);
bool pet_voice_spool_read(uint8_t *data, unsigned offset, unsigned length);
void pet_voice_spool_end(void);

#endif
