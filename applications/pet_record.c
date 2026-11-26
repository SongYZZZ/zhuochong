#include "pet_record.h"
#include <stddef.h>
#include <string.h>

uint32_t pet_crc32(const void *data, unsigned length)
{
    const uint8_t *bytes = data;
    uint32_t crc = 0xffffffffu;
    while (length--)
    {
        crc ^= *bytes++;
        for (int i = 0; i < 8; ++i) crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

void pet_record_make(PetRecord *record, const PetProfile *profile, uint32_t sequence)
{
    memset(record, 0, sizeof(*record));
    record->magic = PET_RECORD_MAGIC;
    record->version = 1;
    record->sequence = sequence;
    record->profile = *profile;
    record->crc = pet_crc32(record, offsetof(PetRecord, crc));
    record->commit = PET_RECORD_COMMIT;
}

bool pet_record_valid(const PetRecord *record)
{
    return record->magic == PET_RECORD_MAGIC && record->version == 1 &&
           record->commit == PET_RECORD_COMMIT && pet_profile_valid(&record->profile) &&
           record->crc == pet_crc32(record, offsetof(PetRecord, crc));
}

int pet_record_latest(const PetRecord *a, const PetRecord *b)
{
    bool va = pet_record_valid(a), vb = pet_record_valid(b);
    if (!va) return vb ? 1 : -1;
    if (!vb) return 0;
    return (int32_t)(b->sequence - a->sequence) > 0 ? 1 : 0;
}
