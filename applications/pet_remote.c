#include <stddef.h>
#include "pet_remote.h"

#ifndef PET_REMOTE_HOST_TEST
#include <board.h>
#include <rtdevice.h>
#include "pet_board.h"
#endif

enum { REMOTE_ADDRESS = 0x00 };

/* The supplied remote has different labels from common Car MP3 code sheets.
 * These command bytes match two identical, ordered captures of its 0-9 keys. */
static const uint8_t digit_commands[] = {
    0x42, 0x16, 0x19, 0x0d, 0x0c, 0x18, 0x5e, 0x08, 0x1c, 0x5a
};

typedef struct {
    uint8_t command, kind;
    int8_t value;
} RemoteBinding;

static const RemoteBinding bindings[] = {
    {0x46, PET_NAVIGATE, PET_UP},
    {0x15, PET_NAVIGATE, PET_DOWN},
    {0x44, PET_NAVIGATE, PET_LEFT},
    {0x43, PET_NAVIGATE, PET_RIGHT},
    {0x45, PET_REMOTE_STANDBY, 0},
    {0x40, PET_CONFIRM, 0},
    {0x09, PET_REMOTE_VOLUME, 1},
    {0x07, PET_REMOTE_VOLUME, -1},
};

bool pet_remote_digit(unsigned digit, PetEvent *event)
{
    if (digit >= sizeof(digit_commands) / sizeof(digit_commands[0]) || event == NULL)
        return false;
    *event = (PetEvent){.kind = digit ? PET_MENU_SHORTCUT : PET_BACK, .a = (int16_t)digit};
    return true;
}

bool pet_remote_map(uint8_t address, uint8_t command, PetEvent *event)
{
    if (address != REMOTE_ADDRESS || event == NULL) return false;
    for (unsigned digit = 0; digit < sizeof(digit_commands) / sizeof(digit_commands[0]); ++digit)
        if (command == digit_commands[digit]) return pet_remote_digit(digit, event);
    for (unsigned i = 0; i < sizeof(bindings) / sizeof(bindings[0]); ++i)
    {
        const RemoteBinding *binding = &bindings[i];
        if (command != binding->command) continue;
        *event = (PetEvent){.kind = binding->kind, .a = binding->value};
        return true;
    }
    return false;
}

/* Edge decoder derived from the tested lab06_remote lab6_nec implementation.
 * The receiver idles high. TIM2 provides a 32-bit 1 MHz timestamp. */
enum {
    NEC_IDLE, NEC_LEADER_LOW, NEC_LEADER_HIGH, NEC_BIT_LOW, NEC_BIT_HIGH,
    NEC_STOP_LOW, NEC_REPEAT_LOW
};

typedef struct {
    uint32_t last_edge_us, last_valid_us, bits;
    uint8_t state, bit_count, last_address, last_command;
    bool have_valid;
} NecDecoder;

typedef struct {
    uint8_t address, command;
    bool repeat;
} NecFrame;

static bool within(uint32_t width, unsigned min, unsigned max)
{
    return width >= min && width <= max;
}

static void nec_restart(NecDecoder *decoder, bool high)
{
    decoder->state = high ? NEC_IDLE : NEC_LEADER_LOW;
    decoder->bits = 0;
    decoder->bit_count = 0;
}

static bool nec_edge(NecDecoder *decoder, uint32_t now_us, bool high, NecFrame *frame)
{
    const uint32_t width = now_us - decoder->last_edge_us;
    decoder->last_edge_us = now_us;

    switch (decoder->state)
    {
    case NEC_IDLE:
        if (!high) decoder->state = NEC_LEADER_LOW;
        break;
    case NEC_LEADER_LOW:
        if (high && within(width, 7500, 10500)) decoder->state = NEC_LEADER_HIGH;
        else nec_restart(decoder, high);
        break;
    case NEC_LEADER_HIGH:
        if (!high && within(width, 3500, 5500))
        {
            decoder->state = NEC_BIT_LOW;
            decoder->bits = 0;
            decoder->bit_count = 0;
        }
        else if (!high && within(width, 1700, 2800)) decoder->state = NEC_REPEAT_LOW;
        else nec_restart(decoder, high);
        break;
    case NEC_BIT_LOW:
        if (high && within(width, 300, 900)) decoder->state = NEC_BIT_HIGH;
        else nec_restart(decoder, high);
        break;
    case NEC_BIT_HIGH:
        if (high || (!within(width, 300, 900) && !within(width, 1200, 2100)))
        {
            nec_restart(decoder, high);
            break;
        }
        if (width >= 1200) decoder->bits |= UINT32_C(1) << decoder->bit_count;
        ++decoder->bit_count;
        decoder->state = decoder->bit_count == 32 ? NEC_STOP_LOW : NEC_BIT_LOW;
        break;
    case NEC_STOP_LOW:
    {
        if (!high || !within(width, 300, 900))
        {
            nec_restart(decoder, high);
            break;
        }
        decoder->state = NEC_IDLE;
        const uint8_t address = (uint8_t)decoder->bits;
        const uint8_t command = (uint8_t)(decoder->bits >> 16);
        if ((uint8_t)(address ^ (decoder->bits >> 8)) != UINT8_MAX ||
            (uint8_t)(command ^ (decoder->bits >> 24)) != UINT8_MAX)
            break;
        decoder->last_address = address;
        decoder->last_command = command;
        decoder->last_valid_us = now_us;
        decoder->have_valid = true;
        *frame = (NecFrame){address, command, false};
        return true;
    }
    case NEC_REPEAT_LOW:
        nec_restart(decoder, high);
        if (!high || !within(width, 300, 900) || !decoder->have_valid ||
            now_us - decoder->last_valid_us > 160000)
            break;
        decoder->last_valid_us = now_us;
        *frame = (NecFrame){decoder->last_address, decoder->last_command, true};
        return true;
    default:
        nec_restart(decoder, high);
        break;
    }
    return false;
}

#ifndef PET_REMOTE_HOST_TEST
#define IR_PIN GET_PIN(F, 8)
enum { IR_QUEUE_DEPTH = 16 };

typedef struct {
    uint32_t stamp;
    uint8_t address, command;
} RemoteSample;

static TIM_HandleTypeDef remote_timer;
static rt_mq_t remote_queue;
static NecDecoder decoder;
static volatile PetRemoteStats remote_stats;
static PetRemoteSample remote_history[PET_REMOTE_HISTORY];
static uint32_t history_count;

static void remote_edge_isr(void *argument)
{
    NecFrame frame;
    const uint32_t now_us = __HAL_TIM_GET_COUNTER(&remote_timer);
    (void)argument;
    if (!nec_edge(&decoder, now_us, rt_pin_read(IR_PIN) == PIN_HIGH, &frame)) return;
    if (frame.repeat)
    {
        /* One action per press, including when playing a memory sequence. */
        ++remote_stats.repeats;
        return;
    }
    uint32_t tick = rt_tick_get();
    remote_history[history_count++ % PET_REMOTE_HISTORY] =
        (PetRemoteSample){tick, frame.address, frame.command};
    ++remote_stats.frames;
    remote_stats.address = frame.address;
    remote_stats.command = frame.command;
    const RemoteSample sample = {tick, frame.address, frame.command};
    if (rt_mq_send(remote_queue, &sample, sizeof(sample)) != RT_EOK)
        ++remote_stats.dropped;
}

static void remote_worker(void *argument)
{
    (void)argument;
    for (;;)
    {
        RemoteSample sample;
        PetEvent event;
        if (rt_mq_recv(remote_queue, &sample, sizeof(sample), RT_WAITING_FOREVER) != RT_EOK)
            continue;
        if (!pet_remote_map(sample.address, sample.command, &event))
        {
            ++remote_stats.unmapped;
            continue;
        }
        /* Like pet_emit_at(), the application uses a 1 ms RT-Thread tick. */
        const uint32_t delay_ms = rt_tick_get() - sample.stamp;
        pet_emit_at(event.kind, event.a, event.b, sample.stamp);
        rt_base_t irq = rt_hw_interrupt_disable();
        ++remote_stats.dispatched;
        remote_stats.last_dispatch_ms = delay_ms;
        if (delay_ms > remote_stats.max_dispatch_ms) remote_stats.max_dispatch_ms = delay_ms;
        rt_hw_interrupt_enable(irq);
    }
}

bool pet_remote_init(void)
{
    if (remote_stats.ready) return true;
    uint32_t timer_clock = HAL_RCC_GetPCLK1Freq();
    if ((RCC->CFGR & RCC_CFGR_PPRE1) != RCC_CFGR_PPRE1_DIV1) timer_clock *= 2;
    if (timer_clock < 1000000 || timer_clock % 1000000 != 0 ||
        timer_clock / 1000000 > 65536)
        return false;

    remote_queue = rt_mq_create("mimoir", sizeof(RemoteSample), IR_QUEUE_DEPTH, RT_IPC_FLAG_FIFO);
    if (remote_queue == RT_NULL) return false;
    decoder = (NecDecoder){0};
    remote_stats = (PetRemoteStats){0};
    remote_timer.Instance = TIM2;
    remote_timer.Init.Prescaler = timer_clock / 1000000 - 1;
    remote_timer.Init.CounterMode = TIM_COUNTERMODE_UP;
    remote_timer.Init.Period = UINT32_MAX;
    remote_timer.Init.ClockDivision = TIM_CLOCKDIVISION_DIV1;
    remote_timer.Init.AutoReloadPreload = TIM_AUTORELOAD_PRELOAD_DISABLE;
    if (HAL_TIM_Base_Init(&remote_timer) != HAL_OK ||
        HAL_TIM_Base_Start(&remote_timer) != HAL_OK)
        goto fail_timer;

    rt_pin_mode(IR_PIN, PIN_MODE_INPUT_PULLUP);
    if (rt_pin_attach_irq(IR_PIN, PIN_IRQ_MODE_RISING_FALLING, remote_edge_isr, RT_NULL) != RT_EOK)
        goto fail_timer;

    rt_base_t irq = rt_hw_interrupt_disable();
    __HAL_GPIO_EXTI_CLEAR_IT(GPIO_PIN_8);
    rt_err_t enabled = rt_pin_irq_enable(IR_PIN, PIN_IRQ_ENABLE);
    if (enabled == RT_EOK)
    {
        /* The BSP's double-edge mode removes the input pull-up. */
        GPIO_InitTypeDef gpio = {0};
        gpio.Pin = GPIO_PIN_8;
        gpio.Mode = GPIO_MODE_IT_RISING_FALLING;
        gpio.Pull = GPIO_PULLUP;
        gpio.Speed = GPIO_SPEED_FREQ_HIGH;
        HAL_GPIO_Init(GPIOF, &gpio);
    }
    rt_hw_interrupt_enable(irq);
    if (enabled != RT_EOK) goto fail_irq;

    rt_thread_t worker = rt_thread_create("mimoir", remote_worker, RT_NULL, 1024, 18, 8);
    if (worker != RT_NULL && rt_thread_startup(worker) == RT_EOK)
    {
        remote_stats.ready = true;
        return true;
    }
    if (worker != RT_NULL) rt_thread_delete(worker);
    rt_pin_irq_enable(IR_PIN, PIN_IRQ_DISABLE);
fail_irq:
    rt_pin_detach_irq(IR_PIN);
fail_timer:
    HAL_TIM_Base_Stop(&remote_timer);
    HAL_TIM_Base_DeInit(&remote_timer);
    rt_mq_delete(remote_queue);
    remote_queue = RT_NULL;
    return false;
}

void pet_remote_stats(PetRemoteStats *stats)
{
    rt_base_t irq = rt_hw_interrupt_disable();
    *stats = remote_stats;
    rt_hw_interrupt_enable(irq);
}

unsigned pet_remote_history(PetRemoteSample samples[PET_REMOTE_HISTORY])
{
    rt_base_t irq = rt_hw_interrupt_disable();
    unsigned count = history_count < PET_REMOTE_HISTORY ? history_count : PET_REMOTE_HISTORY;
    for (unsigned i = 0; i < count; ++i)
        samples[i] = remote_history[(history_count - count + i) % PET_REMOTE_HISTORY];
    rt_hw_interrupt_enable(irq);
    return count;
}
#endif
