#include <board.h>
#include <rtdevice.h>
#include <stdbool.h>

#include "drv_lcd.h"
#include "pet_lcd.h"

enum {
    ILI9341_ID = 0x9341,
    LCD_DATA_E = 0xf800,
    LCD_DATA_D = 0x0700,
    LCD_DATA_G = 0x00ff
};

/* Spark-1 P2 parallel panel: CS, RS, WR, RD, RST, then BL. */
static const rt_base_t lcd_cs = GET_PIN(B, 7);
static const rt_base_t lcd_rs = GET_PIN(B, 6);
static const rt_base_t lcd_wr = GET_PIN(A, 8);
static const rt_base_t lcd_rd = GET_PIN(A, 0);
static const rt_base_t lcd_rst = GET_PIN(A, 1);
static const rt_base_t lcd_bl = GET_PIN(F, 15);
static const rt_base_t control_pins[] = {
    GET_PIN(B, 7), GET_PIN(B, 6), GET_PIN(A, 8), GET_PIN(A, 0), GET_PIN(A, 1)
};
static bool external_active;
static bool external_ready;
static unsigned recoveries;

typedef struct {
    uint8_t power, direction, format;
} PanelStatus;

static void configure_bus(uint32_t mode, uint32_t pull)
{
    GPIO_InitTypeDef pins = {0};
    pins.Mode = mode;
    pins.Pull = pull;
    pins.Speed = GPIO_SPEED_FREQ_LOW;
    pins.Pin = LCD_DATA_E;
    HAL_GPIO_Init(GPIOE, &pins);
    pins.Pin = LCD_DATA_D;
    HAL_GPIO_Init(GPIOD, &pins);
    pins.Pin = LCD_DATA_G;
    HAL_GPIO_Init(GPIOG, &pins);
}

static inline void write_bus(uint16_t value)
{
    /* Atomic BSRR writes leave the other pins on these shared ports alone.
       D0-4 = PE11-15, D5-7 = PD8-10, D8-15 = PG0-7. */
    const uint32_t pe = ((uint32_t)value & 0x1fu) << 11;
    const uint32_t pd = ((uint32_t)value & 0xe0u) << 3;
    const uint32_t pg = (uint32_t)value >> 8;
    GPIOE->BSRR = ((LCD_DATA_E ^ pe) << 16) | pe;
    GPIOD->BSRR = ((LCD_DATA_D ^ pd) << 16) | pd;
    GPIOG->BSRR = ((LCD_DATA_G ^ pg) << 16) | pg;
}

static void write_register_word(uint8_t value)
{
    write_bus(value);
    rt_pin_write(lcd_wr, PIN_LOW);
    rt_hw_us_delay(3);
    rt_pin_write(lcd_wr, PIN_HIGH);
    rt_hw_us_delay(3);
}

static inline void write_pixel(uint16_t color)
{
    write_bus(color);
    GPIOA->BSRR = (uint32_t)GPIO_PIN_8 << 16;
    /* Allow extra settling time on the external jumper-wired bus. */
    rt_hw_us_delay(1);
    GPIOA->BSRR = GPIO_PIN_8;
    rt_hw_us_delay(1);
}

static void panel_command(uint8_t command, const uint8_t *bytes, unsigned count)
{
    rt_pin_write(lcd_cs, PIN_LOW);
    rt_pin_write(lcd_rs, PIN_LOW);
    write_register_word(command);
    rt_pin_write(lcd_rs, PIN_HIGH);
    for (unsigned i = 0; i < count; ++i)
        write_register_word(bytes[i]);
    rt_pin_write(lcd_cs, PIN_HIGH);
}

static void read_bytes(uint8_t command, uint32_t pull, uint8_t *bytes, unsigned count)
{
    /* Hold the read strobe high whenever the MCU is driving the data bus. */
    rt_pin_write(lcd_rd, PIN_HIGH);
    rt_pin_write(lcd_rs, PIN_LOW);
    configure_bus(GPIO_MODE_OUTPUT_PP, GPIO_NOPULL);
    rt_pin_write(lcd_cs, PIN_LOW);
    write_register_word(command);
    configure_bus(GPIO_MODE_INPUT, pull);
    rt_pin_write(lcd_rs, PIN_HIGH);
    rt_hw_us_delay(3);
    for (unsigned i = 0; i < count; ++i)
    {
        rt_pin_write(lcd_rd, PIN_LOW);
        rt_hw_us_delay(3);
        bytes[i] = ((GPIOE->IDR & LCD_DATA_E) >> 11) |
                   ((GPIOD->IDR & LCD_DATA_D) >> 3);
        rt_pin_write(lcd_rd, PIN_HIGH);
        rt_hw_us_delay(3);
    }
    rt_pin_write(lcd_cs, PIN_HIGH);
    configure_bus(GPIO_MODE_INPUT, GPIO_NOPULL);
}

static uint16_t read_id(uint32_t pull)
{
    uint8_t bytes[4];
    read_bytes(0xd3, pull, bytes, sizeof(bytes));
    return ((uint16_t)bytes[2] << 8) | bytes[3];
}

static void reset_panel(void)
{
    rt_pin_write(lcd_rst, PIN_LOW);
    rt_thread_mdelay(15);
    rt_pin_write(lcd_rst, PIN_HIGH);
    rt_thread_mdelay(150);
}

static void init_external_panel(void)
{
    static const struct {
        uint8_t command, count, data[5];
    } settings[] = {
        {0xef, 3, {0x03, 0x80, 0x02}},
        {0xcf, 3, {0x00, 0xc1, 0x30}},
        {0xed, 4, {0x64, 0x03, 0x12, 0x81}},
        {0xe8, 3, {0x85, 0x00, 0x78}},
        {0xcb, 5, {0x39, 0x2c, 0x00, 0x34, 0x02}},
        {0xf7, 1, {0x20}},
        {0xea, 2, {0x00, 0x00}},
        {0xc0, 1, {0x23}},
        {0xc1, 1, {0x10}},
        {0xc5, 2, {0x3e, 0x28}},
        {0xc7, 1, {0x86}},
        {0xb1, 2, {0x00, 0x18}}
    };

    configure_bus(GPIO_MODE_OUTPUT_PP, GPIO_NOPULL);
    for (unsigned i = 0; i < sizeof(settings) / sizeof(settings[0]); ++i)
        panel_command(settings[i].command, settings[i].data, settings[i].count);
    panel_command(0x11, RT_NULL, 0);
    rt_thread_mdelay(150);
    /* Program these after sleep-out, which reloads controller state. */
    static const uint8_t portrait[] = {0x48};
    static const uint8_t rgb565[] = {0x55};
    panel_command(0x36, portrait, sizeof(portrait));
    panel_command(0x3a, rgb565, sizeof(rgb565));
    panel_command(0x13, RT_NULL, 0);
    panel_command(0x29, RT_NULL, 0);
    rt_thread_mdelay(25);
}

static PanelStatus panel_status(void)
{
    uint8_t power[2], direction[2], format[2];
    read_bytes(0x0a, GPIO_PULLDOWN, power, sizeof(power));
    read_bytes(0x0b, GPIO_PULLDOWN, direction, sizeof(direction));
    read_bytes(0x0c, GPIO_PULLDOWN, format, sizeof(format));
    configure_bus(GPIO_MODE_OUTPUT_PP, GPIO_NOPULL);
    return (PanelStatus){power[1], direction[1], format[1]};
}

static bool status_ok(PanelStatus s)
{
    return (s.power & 0x1cu) == 0x1cu && (s.direction & 0xfcu) == 0x48u &&
           (s.format & 7u) == 5u;
}

static void status_log(const char *stage, PanelStatus s)
{
    rt_kprintf("[pet-lcd] %s power=%02x direction=%02x format=%02x recoveries=%u\n",
               stage, s.power, s.direction, s.format, recoveries);
}

static bool initialize_checked(void)
{
    for (unsigned i = 0; i < 2; ++i)
    {
        reset_panel();
        init_external_panel();
        PanelStatus s = panel_status();
        if (status_ok(s))
        {
            status_log("ready", s);
            return true;
        }
        status_log("retry", s);
        rt_thread_mdelay(100);
    }
    configure_bus(GPIO_MODE_INPUT, GPIO_NOPULL);
    return false;
}

uint16_t pet_lcd_init(void)
{
    __HAL_RCC_GPIOA_CLK_ENABLE();
    __HAL_RCC_GPIOB_CLK_ENABLE();
    __HAL_RCC_GPIOD_CLK_ENABLE();
    __HAL_RCC_GPIOE_CLK_ENABLE();
    __HAL_RCC_GPIOF_CLK_ENABLE();
    __HAL_RCC_GPIOG_CLK_ENABLE();

    configure_bus(GPIO_MODE_INPUT, GPIO_NOPULL);
    rt_pin_mode(lcd_bl, PIN_MODE_INPUT_PULLDOWN);
    for (unsigned i = 0; i < sizeof(control_pins) / sizeof(control_pins[0]); ++i)
    {
        rt_pin_write(control_pins[i], PIN_HIGH);
        rt_pin_mode(control_pins[i], PIN_MODE_OUTPUT);
    }

    reset_panel();

    uint16_t down = read_id(GPIO_PULLDOWN);
    uint16_t up = read_id(GPIO_PULLUP);
    if ((down == ILI9341_ID) != (up == ILI9341_ID))
    {
        reset_panel();
        down = read_id(GPIO_PULLDOWN);
        up = read_id(GPIO_PULLUP);
    }
    external_active = down == ILI9341_ID && up == ILI9341_ID;
    if (external_active)
    {
        external_ready = initialize_checked();
        rt_kprintf("[pet-lcd] ILI9341 %ux%u portrait, 16-bit RGB565\n",
                   PET_LCD_WIDTH, PET_LCD_EXTERNAL_HEIGHT);
        return ILI9341_ID;
    }

    for (unsigned i = 0; i < sizeof(control_pins) / sizeof(control_pins[0]); ++i)
        rt_pin_mode(control_pins[i], PIN_MODE_INPUT);
    rt_pin_mode(lcd_bl, PIN_MODE_INPUT);
    rt_kprintf("[pet-lcd] P2 ID %04x/%04x, onboard %ux%u\n",
               (unsigned)down, (unsigned)up, PET_LCD_WIDTH, PET_LCD_ONBOARD_HEIGHT);
    return lcddev.id;
}

unsigned pet_lcd_service(bool restart, bool report)
{
    if (!external_active) return PET_LCD_READY;
    if (!restart && external_ready)
    {
        PanelStatus s = panel_status();
        if (status_ok(s))
        {
            if (report) status_log("status", s);
            return PET_LCD_READY;
        }
        /* A single noisy read of the jumper-wired bus does not reset the panel. */
        s = panel_status();
        if (status_ok(s)) return PET_LCD_READY;
        status_log("invalid", s);
    }
    pet_lcd_set_backlight(false);
    ++recoveries;
    external_ready = initialize_checked();
    return external_ready ? PET_LCD_RECOVERED : PET_LCD_RETRY;
}

unsigned pet_lcd_height(void)
{
    return external_active ? PET_LCD_EXTERNAL_HEIGHT : PET_LCD_ONBOARD_HEIGHT;
}

void pet_lcd_set_backlight(bool on)
{
    if (external_active)
        rt_pin_mode(lcd_bl, on ? PIN_MODE_INPUT_PULLUP : PIN_MODE_INPUT_PULLDOWN);
}

void pet_lcd_blit_rows(unsigned first, unsigned rows, const uint16_t *pixels)
{
    const unsigned height = pet_lcd_height();
    if (!pixels || !rows || first >= height || (external_active && !external_ready))
        return;
    if (rows > height - first)
        rows = height - first;
    const unsigned last = first + rows - 1;

    if (!external_active)
    {
        lcd_fill_array(0, first, PET_LCD_WIDTH - 1, last, (void *)pixels);
        return;
    }

    const uint8_t columns[] = {0, 0, 0, PET_LCD_WIDTH - 1};
    const uint8_t lines[] = {first >> 8, first & 0xffu, last >> 8, last & 0xffu};
    panel_command(0x2a, columns, sizeof(columns));
    panel_command(0x2b, lines, sizeof(lines));
    rt_pin_write(lcd_cs, PIN_LOW);
    rt_pin_write(lcd_rs, PIN_LOW);
    write_register_word(0x2c);
    rt_pin_write(lcd_rs, PIN_HIGH);
    rt_hw_us_delay(3);
    for (unsigned i = 0; i < rows * PET_LCD_WIDTH; ++i) write_pixel(pixels[i]);
    rt_pin_write(lcd_cs, PIN_HIGH);
}

void pet_lcd_test_bars(void)
{
    static const uint16_t colors[] = {0xf800, 0x07e0, 0x001f, 0xffff, 0x8410, 0x0000};
    uint16_t line[PET_LCD_WIDTH];
    const unsigned height = pet_lcd_height();
    for (unsigned y = 0; y < height; ++y)
    {
        const uint16_t color = colors[y * (sizeof(colors) / sizeof(colors[0])) / height];
        for (unsigned x = 0; x < PET_LCD_WIDTH; ++x) line[x] = color;
        pet_lcd_blit_rows(y, 1, line);
        if ((y & 15u) == 15u) rt_thread_mdelay(1);
    }
    rt_kprintf("[pet-lcd] bands red green blue white gray black\n");
}
