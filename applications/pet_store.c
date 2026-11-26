#include "pet_store.h"
#include "pet_board.h"
#include "spi_flash_sfud.h"
#include "drv_spi.h"
#include <stddef.h>
#include <string.h>

#define SECTOR 4096u

static bool blank(const uint8_t *data, unsigned length)
{
    for (unsigned i = 0; i < length; ++i)
        if (data[i] != 0xff) return false;
    return true;
}

static bool probe_slot(PetStore *s, int slot, PetRecord *r)
{
    uint8_t raw[128];
    sfud_flash *flash = s->flash;
    if (sfud_read(flash, s->addresses[slot], sizeof(*r), (uint8_t *)r) != SFUD_SUCCESS)
        return false;
    bool tail_clear = true;
    for (uint32_t offset = sizeof(*r); offset < SECTOR; offset += sizeof(raw))
    {
        unsigned size = SECTOR - offset < sizeof(raw) ? SECTOR - offset : sizeof(raw);
        if (sfud_read(flash, s->addresses[slot] + offset, size, raw) != SFUD_SUCCESS)
            return false;
        if (!blank(raw, size)) { tail_clear = false; break; }
    }
    s->erased[slot] = tail_clear && blank((const uint8_t *)r, sizeof(*r));
    /* Preserve any data owned by a different firmware or filesystem. */
    s->claimed[slot] = tail_clear &&
                       (s->erased[slot] || (r->magic == PET_RECORD_MAGIC && r->version == 1));
    if (!s->claimed[slot]) r->magic = 0;
    return true;
}

int pet_store_open(PetStore *s, PetProfile *p)
{
    memset(s, 0, sizeof(*s));
    s->active = -1;
    rt_pin_mode(GET_PIN(F, 10), PIN_MODE_OUTPUT);
    rt_pin_write(GET_PIN(F, 10), PIN_HIGH);  /* RW007 shares SPI2; keep it deselected. */
    __HAL_RCC_GPIOB_CLK_ENABLE();
    if (rt_hw_spi_device_attach("spi2", "petnor", GPIOB, GPIO_PIN_12) != RT_EOK ||
        rt_sfud_flash_probe("petflash", "petnor") == RT_NULL)
        return PET_SAVE_ERROR;
    sfud_flash *flash = rt_sfud_flash_find_by_dev_name("petflash");
    if (!flash || flash->chip.erase_gran != SECTOR || flash->chip.capacity < 4 * SECTOR)
        return PET_SAVE_ERROR;
    s->flash = flash;
    s->addresses[0] = flash->chip.capacity - 2 * SECTOR;
    s->addresses[1] = flash->chip.capacity - SECTOR;
    PetRecord records[2];
    if (!probe_slot(s, 0, &records[0]) || !probe_slot(s, 1, &records[1]))
        return PET_SAVE_ERROR;
    s->active = pet_record_latest(&records[0], &records[1]);
    if (s->active >= 0)
    {
        *p = records[s->active].profile;
        s->sequence = records[s->active].sequence;
    }
    return s->claimed[0] && s->claimed[1] ? PET_SAVE_READY : PET_SAVE_PROTECTED;
}

bool pet_store_write(PetStore *s, const PetProfile *p)
{
    if (!s->flash || !s->claimed[0] || !s->claimed[1] || !pet_profile_valid(p)) return false;
    int slot = s->active == 0 ? 1 : 0;
    PetRecord record, readback;
    pet_record_make(&record, p, s->sequence + 1);
    uint32_t addr = s->addresses[slot];
    unsigned length = offsetof(PetRecord, commit);
    if (!s->erased[slot] && sfud_erase(s->flash, addr, SECTOR) != SFUD_SUCCESS)
        return false;
    s->erased[slot] = 0;
    if (sfud_write(s->flash, addr, length, (uint8_t *)&record) != SFUD_SUCCESS ||
        sfud_read(s->flash, addr, length, (uint8_t *)&readback) != SFUD_SUCCESS ||
        memcmp(&record, &readback, length) != 0 ||
        sfud_write(s->flash, addr + length, sizeof(record.commit), (uint8_t *)&record.commit) != SFUD_SUCCESS ||
        sfud_read(s->flash, addr, sizeof(readback), (uint8_t *)&readback) != SFUD_SUCCESS ||
        !pet_record_valid(&readback))
        return false;
    s->active = slot;
    s->sequence = record.sequence;
    return true;
}
