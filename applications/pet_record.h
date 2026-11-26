#ifndef SPARKLIFE_RECORD_H
#define SPARKLIFE_RECORD_H
#include "pet_core.h"

#define PET_RECORD_MAGIC 0x37504c53u
#define PET_RECORD_COMMIT 0x4f4d494du

typedef struct {
    uint32_t magic, version, sequence;
    PetProfile profile;
    uint32_t crc, commit;
} PetRecord;

uint32_t pet_crc32(const void *data, unsigned length);
void pet_record_make(PetRecord *record, const PetProfile *profile, uint32_t sequence);
bool pet_record_valid(const PetRecord *record);
int pet_record_latest(const PetRecord *a, const PetRecord *b);
#endif
