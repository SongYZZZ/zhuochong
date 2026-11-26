#include "pet_voice_store.h"
#include "pet_record.h"
#include "pet_tls.h"

#include <bearssl.h>
#include <spi_flash_sfud.h>
#include <stddef.h>
#include <string.h>

enum {
    SECTOR = 4096u, BLOCK = 64u * 1024u, CHIP_MIN = 8u * 1024u * 1024u,
    MAGIC = 0x534c5631u, COMMITTED = 0x434f4d31u
};

typedef struct {
    uint32_t magic, version, sequence;
    PetVoiceSettings value;
    uint8_t reserved;
    uint32_t crc, commit;
} SettingsRecord;

static sfud_flash *storage;
static uint32_t slots[2], audio_base;
static int current_slot = -1;
static uint32_t sequence, recorded, dirty_bytes;
static bool slots_safe;
static bool slot_erased[2];
static uint8_t audio_key[32];
static const unsigned char audio_nonce[12] = {0};

static bool bytes_erased(const uint8_t *data, unsigned length)
{
    for (unsigned i = 0; i < length; ++i)
        if (data[i] != 0xff) return false;
    return true;
}

static bool region_erased(uint32_t offset, unsigned length)
{
    uint8_t block[256];
    while (length)
    {
        unsigned size = length < sizeof(block) ? length : sizeof(block);
        if (sfud_read(storage, offset, size, block) != SFUD_SUCCESS ||
            !bytes_erased(block, size)) return false;
        offset += size;
        length -= size;
    }
    return true;
}

static bool valid(const SettingsRecord *record)
{
    return record->magic == MAGIC && record->version == 1 &&
           record->commit == COMMITTED && record->value.ssid[0] &&
           record->value.ssid[32] == 0 && record->value.password[32] == 0 &&
           record->value.api_key[PET_VOICE_KEY_MAX] == 0 && record->value.api_key[0] &&
           record->crc == pet_crc32(record, offsetof(SettingsRecord, crc));
}

bool pet_voice_store_open(PetVoiceSettings *settings)
{
    SettingsRecord records[2];
    storage = rt_sfud_flash_find_by_dev_name("petflash");
    if (!storage || storage->chip.capacity < CHIP_MIN || storage->chip.erase_gran != SECTOR)
        return false;
    const uint32_t capacity = storage->chip.capacity;
    /* Keep the last two sectors for the original SparkLife profile journal. */
    slots[0] = capacity - 4 * SECTOR;
    slots[1] = capacity - 3 * SECTOR;
    audio_base = capacity - 2 * PET_VOICE_RECORD_BYTES;
    slots_safe = true;
    for (int i = 0; i < 2; ++i)
    {
        SettingsRecord *record = &records[i];
        if (sfud_read(storage, slots[i], sizeof(*record), (uint8_t *)record) != SFUD_SUCCESS)
        {
            slots_safe = false;
            return false;
        }
        bool recognized = record->magic == MAGIC && record->version == 1;
        slot_erased[i] = bytes_erased((const uint8_t *)record, sizeof(*record));
        if ((!recognized && !slot_erased[i]) ||
            !region_erased(slots[i] + sizeof(*record), SECTOR - sizeof(*record)))
            slots_safe = false;
        if (valid(record) &&
            (current_slot < 0 || (int32_t)(record->sequence - sequence) > 0))
        {
            current_slot = i;
            sequence = record->sequence;
        }
    }
    if (current_slot < 0) return false;
    *settings = records[current_slot].value;
    memset(records, 0, sizeof(records));
    /* After power loss, any previous audio is opaque without its lost RAM key. */
    dirty_bytes = PET_VOICE_RECORD_BYTES;
    return true;
}

bool pet_voice_store_writable(void) { return slots_safe; }

bool pet_voice_store_save(const PetVoiceSettings *settings)
{
    if (!slots_safe) return false;
    /* Claim the voice area only after confirming it contains no existing data. */
    if (current_slot < 0 && !region_erased(audio_base, PET_VOICE_RECORD_BYTES)) return false;
    const int target = current_slot == 0 ? 1 : 0;
    const uint32_t address = slots[target];
    SettingsRecord record = {0};
    SettingsRecord readback;
    record.magic = MAGIC;
    record.version = 1;
    record.sequence = sequence + 1;
    record.value = *settings;
    record.crc = pet_crc32(&record, offsetof(SettingsRecord, crc));
    record.commit = COMMITTED;
    const unsigned length = offsetof(SettingsRecord, commit);
    if (!slot_erased[target] && sfud_erase(storage, address, SECTOR) != SFUD_SUCCESS)
        return false;
    slot_erased[target] = false;
    if (sfud_write(storage, address, length, (const uint8_t *)&record) != SFUD_SUCCESS ||
        sfud_read(storage, address, length, (uint8_t *)&readback) != SFUD_SUCCESS ||
        memcmp(&record, &readback, length) != 0 ||
        sfud_write(storage, address + length, sizeof(record.commit),
                   (const uint8_t *)&record.commit) != SFUD_SUCCESS ||
        sfud_read(storage, address, sizeof(readback), (uint8_t *)&readback) != SFUD_SUCCESS ||
        !valid(&readback)) return false;
    current_slot = target;
    sequence = record.sequence;
    memset(&record, 0, sizeof(record));
    memset(&readback, 0, sizeof(readback));
    return true;
}

bool pet_voice_spool_prepare(void)
{
    if (current_slot < 0) return false;
    if (!dirty_bytes) return true;
    unsigned length = (dirty_bytes + BLOCK - 1) & ~(BLOCK - 1);
    if (sfud_erase(storage, audio_base, length) != SFUD_SUCCESS) return false;
    dirty_bytes = 0;
    return true;
}

bool pet_voice_spool_begin(void)
{
    recorded = 0;
    /* A fresh random key makes fixed nonces safe for this one recording. */
    return current_slot >= 0 && !dirty_bytes && pet_tls_random(audio_key, sizeof(audio_key));
}

bool pet_voice_spool_write(uint8_t *data, unsigned length)
{
    if (!length || length % 64 || length > PET_VOICE_RECORD_BYTES - recorded) return false;
    br_chacha20_ct_run(audio_key, audio_nonce, recorded / 64, data, length);
    dirty_bytes = recorded + length;
    if (sfud_write(storage, audio_base + recorded, length, data) != SFUD_SUCCESS) return false;
    recorded += length;
    return true;
}

bool pet_voice_spool_read(uint8_t *data, unsigned offset, unsigned length)
{
    if (offset % 64 || offset > recorded || length > recorded - offset ||
        sfud_read(storage, audio_base + offset, length, data) != SFUD_SUCCESS) return false;
    br_chacha20_ct_run(audio_key, audio_nonce, offset / 64, data, length);
    return true;
}

void pet_voice_spool_end(void)
{
    volatile uint8_t *p = audio_key;
    for (unsigned i = 0; i < sizeof(audio_key); ++i) p[i] = 0;
    recorded = 0;
}
