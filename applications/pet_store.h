#ifndef SPARKLIFE_STORE_H
#define SPARKLIFE_STORE_H
#include "pet_record.h"

typedef struct {
    uint32_t addresses[2], sequence;
    int active;
    uint8_t claimed[2], erased[2];
    void *flash;
} PetStore;

int pet_store_open(PetStore *store, PetProfile *profile);
bool pet_store_write(PetStore *store, const PetProfile *profile);
#endif
