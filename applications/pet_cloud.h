#ifndef SPARKLIFE_CLOUD_H
#define SPARKLIFE_CLOUD_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    unsigned health;
    int temperature, humidity;
    uint32_t light;
    unsigned character;
} PetCloudSensors;

bool pet_cloud_ready(const char *key, bool (*cancelled)(void));
bool pet_cloud_warm(bool (*cancelled)(void));
void pet_cloud_prepare_speech(const char *key, bool (*record_finished)(void),
                              bool (*cancelled)(void));
void pet_cloud_discard_speech(void);
bool pet_cloud_check(const char *key, const char *question, const PetCloudSensors *sensors,
                     bool (*cancelled)(void));
typedef struct {
    bool (*write)(const uint8_t *pcm, unsigned length);
    /* Discard buffered data only if playback has not started. */
    bool (*reset)(void);
} PetCloudPlayback;

bool pet_cloud_reply(const char *key, unsigned recording_offset, unsigned recording_bytes,
                     const PetCloudSensors *sensors, bool (*cancelled)(void),
                     const PetCloudPlayback *playback);
void pet_cloud_disconnect(void);
void pet_cloud_expire(void);
void pet_cloud_reset_history(void);

#endif
