#ifndef SPARKLIFE_REMOTE_H
#define SPARKLIFE_REMOTE_H

#include "pet_core.h"

/* These two events are handled by the application before pet_handle(). */
enum { PET_REMOTE_VOLUME = 0x80, PET_REMOTE_STANDBY };

typedef struct {
    uint32_t frames, repeats, unmapped, dropped, dispatched;
    uint32_t last_dispatch_ms, max_dispatch_ms;
    uint8_t address, command;
    bool ready;
} PetRemoteStats;

enum { PET_REMOTE_HISTORY = 32 };
typedef struct {
    uint32_t tick;
    uint8_t address, command;
} PetRemoteSample;

bool pet_remote_map(uint8_t address, uint8_t command, PetEvent *event);
bool pet_remote_digit(unsigned digit, PetEvent *event);
bool pet_remote_init(void);
void pet_remote_stats(PetRemoteStats *stats);
unsigned pet_remote_history(PetRemoteSample samples[PET_REMOTE_HISTORY]);

#endif
