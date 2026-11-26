#include <assert.h>
#include <stdio.h>

/* Exercise the firmware decoder without linking the STM32/RT-Thread layer. */
#define PET_REMOTE_HOST_TEST
#include "../applications/pet_remote.c"

static NecDecoder decoder;
static NecFrame frame;
static uint32_t now_us;
static unsigned received;

static void reset(uint32_t start_us)
{
    decoder = (NecDecoder){0};
    frame = (NecFrame){0};
    now_us = start_us;
    received = 0;
}

static void edge(uint32_t elapsed_us, bool high)
{
    now_us += elapsed_us;
    received += nec_edge(&decoder, now_us, high, &frame);
}

static void packet(uint8_t address, uint8_t address_inv, uint8_t command, uint8_t command_inv)
{
    uint32_t bits = (uint32_t)address | ((uint32_t)address_inv << 8) |
                    ((uint32_t)command << 16) | ((uint32_t)command_inv << 24);
    edge(5000, false);
    edge(9000, true);
    edge(4500, false);
    for (unsigned i = 0; i < 32; ++i)
    {
        edge(560, true);
        edge((bits & (UINT32_C(1) << i)) ? 1690 : 560, false);
    }
    edge(560, true);
}

static void repeat(uint32_t gap_us)
{
    edge(gap_us, false);
    edge(9000, true);
    edge(2250, false);
    edge(560, true);
}

static void test_decoder(void)
{
    reset(UINT32_C(0xfffff000));
    packet(0x00, 0xff, 0x1c, 0xe3);
    assert(received == 1 && !frame.repeat && frame.address == 0 && frame.command == 0x1c);
    repeat(90000);
    repeat(90000);
    assert(received == 3 && frame.repeat && frame.command == 0x1c);
    repeat(170000);
    assert(received == 3);

    reset(0);
    repeat(90000);
    packet(0x00, 0x00, 0x0c, 0xf3);
    packet(0x00, 0xff, 0x0c, 0xfe);
    assert(received == 0);

    /* A clipped packet is discarded, and the next leader resynchronizes. */
    edge(1000, false);
    edge(9000, true);
    edge(4500, false);
    edge(560, true);
    packet(0x20, 0xdf, 0x0c, 0xf3);
    assert(received == 1 && !frame.repeat && frame.address == 0x20 && frame.command == 0x0c);
    PetEvent event;
    assert(!pet_remote_map(frame.address, frame.command, &event));
}

static void test_mapping(void)
{
    static const RemoteBinding digits[] = {
        {0x42, PET_BACK, 0}, {0x16, PET_MENU_SHORTCUT, 1}, {0x19, PET_MENU_SHORTCUT, 2},
        {0x0d, PET_MENU_SHORTCUT, 3}, {0x0c, PET_MENU_SHORTCUT, 4}, {0x18, PET_MENU_SHORTCUT, 5},
        {0x5e, PET_MENU_SHORTCUT, 6}, {0x08, PET_MENU_SHORTCUT, 7},
        {0x1c, PET_MENU_SHORTCUT, 8}, {0x5a, PET_MENU_SHORTCUT, 9},
    };
    PetEvent event;
    for (unsigned digit = 0; digit < sizeof(digits) / sizeof(digits[0]); ++digit)
    {
        assert(pet_remote_digit(digit, &event));
        assert(event.kind == digits[digit].kind && event.a == digits[digit].value);
        assert(pet_remote_map(0, digits[digit].command, &event));
        assert(event.kind == digits[digit].kind && event.a == digits[digit].value);
    }
    assert(!pet_remote_digit(10, &event));
    assert(!pet_remote_map(0x01, 0x16, &event));
    assert(!pet_remote_map(0x00, 0xff, &event));
    assert(!pet_remote_map(0x00, 0x16, NULL));

    assert(pet_remote_map(0, 0x09, &event) && event.kind == PET_REMOTE_VOLUME && event.a == 1);
    assert(pet_remote_map(0, 0x07, &event) && event.kind == PET_REMOTE_VOLUME && event.a == -1);
    assert(pet_remote_map(0, 0x45, &event) && event.kind == PET_REMOTE_STANDBY);
    assert(pet_remote_map(0, 0x40, &event) && event.kind == PET_CONFIRM);
    assert(pet_remote_map(0, 0x46, &event) && event.kind == PET_NAVIGATE && event.a == PET_UP);
    assert(pet_remote_map(0, 0x15, &event) && event.kind == PET_NAVIGATE && event.a == PET_DOWN);
    assert(pet_remote_map(0, 0x44, &event) && event.kind == PET_NAVIGATE && event.a == PET_LEFT);
    assert(pet_remote_map(0, 0x43, &event) && event.kind == PET_NAVIGATE && event.a == PET_RIGHT);
    assert(!pet_remote_map(0, 0x47, &event));
}

int main(void)
{
    test_decoder();
    test_mapping();
    puts("SparkLife NEC decode and remote mapping passed");
    return 0;
}
