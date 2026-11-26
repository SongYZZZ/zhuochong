#include <board.h>
#include <rtdevice.h>
#include <string.h>
#include "pet_board.h"
#include "pet_voice.h"
#include "frog_audio.h"
#include "pet_volume.h"

#define HALF_WORDS 640
#define CODEC_ADDR 0x10

static I2S_HandleTypeDef audio_i2s;
static DMA_HandleTypeDef dma_rx, dma_tx;
static struct rt_semaphore audio_sem;
static volatile uint32_t block_counter;
static volatile bool dma_error;
static int16_t samples[2 * HALF_WORDS], playback[2 * HALF_WORDS];
static volatile uint32_t cue_request, played_blocks;
static volatile uint32_t laugh_request, laugh_starts, laugh_samples;
static volatile unsigned sound_level = PET_VOLUME_DEFAULT;
static volatile bool frog_active;
static volatile bool output_ready;
static struct rt_i2c_bus_device *codec_bus;

static bool codec_mute(bool mute)
{
    const uint8_t command[] = {0x19, mute ? 0x04 : 0x00};
    return rt_i2c_master_send(codec_bus, CODEC_ADDR, 0, command, sizeof(command)) == sizeof(command);
}

/* Keep the DAC muted until the capture and playback DMA is running. */
static bool codec_start(void)
{
    static const uint8_t setup[][2] = {
        {0x19, 0x04}, {0x03, 0xff}, {0x04, 0xc0}, {0x01, 0x50}, {0x02, 0}, {0x08, 0},
        {0x00, 0x12}, {0x09, 0x88}, {0x0a, 0x10}, {0x0b, 0x02}, {0x0c, 0x0c},
        {0x0d, 0x02}, {0x10, 0}, {0x11, 0}, {0x17, 0x18}, {0x18, 0x02},
        {0x2b, 0x80}, {0x03, 0x00}
    };
    codec_bus = rt_i2c_bus_device_find("i2c2");
    if (!codec_bus) return false;
    for (unsigned i = 0; i < sizeof(setup) / sizeof(setup[0]); ++i)
        if (rt_i2c_master_send(codec_bus, CODEC_ADDR, 0, setup[i], 2) != 2) return false;
    return true;
}

static bool codec_playback_start(void)
{
    static const uint8_t setup[][2] = {
        {0x26, 0x00}, {0x27, 0x90}, {0x2a, 0x90}, {0x1a, 0x00}, {0x1b, 0x00},
        {0x2e, 0x1e}, {0x2f, 0x1e}, {0x04, 0x30}
    };
    for (unsigned i = 0; i < sizeof(setup) / sizeof(setup[0]); ++i)
        if (rt_i2c_master_send(codec_bus, CODEC_ADDR, 0, setup[i], 2) != 2) return false;
    rt_thread_mdelay(60);
    return true;
}

static void enqueue_cue(unsigned cue)
{
    cue_request = ((cue_request + 256u) & ~255u) | cue;
}

void pet_audio_set_volume(unsigned level)
{
    if (level > PET_VOLUME_MAX) return;
    rt_base_t irq = rt_hw_interrupt_disable();
    if (!level && sound_level) enqueue_cue(PET_FX_NONE);
    sound_level = level;
    rt_hw_interrupt_enable(irq);
}

void pet_audio_set_frog(bool active)
{
    rt_base_t irq = rt_hw_interrupt_disable();
    frog_active = active;
    enqueue_cue(PET_FX_NONE);
    rt_hw_interrupt_enable(irq);
}

void pet_audio_laugh(bool play)
{
    rt_base_t irq = rt_hw_interrupt_disable();
    laugh_request = ((laugh_request + 2u) & ~1u) | play;
    rt_hw_interrupt_enable(irq);
}

void pet_audio_laugh_stats(uint32_t *starts, uint32_t *samples_played)
{
    *starts = laugh_starts;
    *samples_played = laugh_samples;
}

bool pet_audio_output_ready(void) { return output_ready; }
uint32_t pet_audio_played_blocks(void) { return played_blocks; }

void pet_audio_feedback(unsigned cue)
{
    rt_base_t irq = rt_hw_interrupt_disable();
    if (output_ready && sound_level && !frog_active && cue != PET_FX_NONE)
        enqueue_cue(cue);
    rt_hw_interrupt_enable(irq);
}

static bool render_cue(int16_t *out, unsigned cue, unsigned block, unsigned level, uint32_t *phase)
{
    static const int16_t sine[] = {
        0, 200, 392, 569, 724, 851, 946, 1004, 1024, 1004, 946, 851, 724, 569, 392, 200,
        0, -200, -392, -569, -724, -851, -946, -1004, -1024, -1004, -946, -851, -724, -569, -392, -200
    };
    unsigned hz = 0;
    if (cue == PET_FX_GOOD) hz = block < 3 ? 523 : block >= 5 && block < 9 ? 784 : 0;
    if (cue == PET_FX_WARN && block < 4) hz = 330;
    if (cue == PET_FX_MOVE && block < 2) hz = 560;
    if (cue == PET_FX_CUE && block < 3) hz = 680;
    if (cue == PET_FX_SLEEP && block < 5) hz = 392;
    if (!hz || !level)
    {
        memset(out, 0, HALF_WORDS * sizeof(*out));
        return false;
    }
    uint32_t step = hz * 65536u / 16000u;
    int amplitude = pet_volume_sample(5600, level);
    for (unsigned i = 0; i < HALF_WORDS / 2; ++i)
    {
        unsigned margin = i < 160 ? i : 319u - i;
        unsigned envelope = margin < 24 ? margin : 24;
        int sample = sine[*phase >> 11 & 31u] * amplitude * (int)envelope / (24 * 1024);
        out[2 * i] = out[2 * i + 1] = (int16_t)sample;
        *phase += step;
    }
    return true;
}

static bool setup_dma(DMA_HandleTypeDef *dma, DMA_Stream_TypeDef *stream,
                      uint32_t channel, uint32_t direction)
{
    dma->Instance = stream;
    dma->Init.Channel = channel;
    dma->Init.Direction = direction;
    dma->Init.PeriphInc = DMA_PINC_DISABLE;
    dma->Init.MemInc = DMA_MINC_ENABLE;
    dma->Init.PeriphDataAlignment = DMA_PDATAALIGN_HALFWORD;
    dma->Init.MemDataAlignment = DMA_MDATAALIGN_HALFWORD;
    dma->Init.Mode = DMA_CIRCULAR;
    dma->Init.Priority = DMA_PRIORITY_HIGH;
    dma->Init.FIFOMode = DMA_FIFOMODE_DISABLE;
    return HAL_DMA_Init(dma) == HAL_OK;
}

static bool audio_start(void)
{
    __HAL_RCC_GPIOA_CLK_ENABLE();
    __HAL_RCC_GPIOB_CLK_ENABLE();
    __HAL_RCC_GPIOC_CLK_ENABLE();
    __HAL_RCC_SPI3_CLK_ENABLE();
    __HAL_RCC_DMA1_CLK_ENABLE();
    GPIO_InitTypeDef pins = {0};
    pins.Mode = GPIO_MODE_AF_PP;
    pins.Pull = GPIO_NOPULL;
    pins.Speed = GPIO_SPEED_FREQ_HIGH;
    pins.Alternate = GPIO_AF6_SPI3;
    pins.Pin = GPIO_PIN_15;
    HAL_GPIO_Init(GPIOA, &pins);
    pins.Pin = GPIO_PIN_3 | GPIO_PIN_5;
    HAL_GPIO_Init(GPIOB, &pins);
    pins.Pin = GPIO_PIN_7;
    HAL_GPIO_Init(GPIOC, &pins);
    pins.Pin = GPIO_PIN_4;
    pins.Alternate = GPIO_AF7_I2S3ext;
    HAL_GPIO_Init(GPIOB, &pins);

    RCC_PeriphCLKInitTypeDef clk = {0};
    clk.PeriphClockSelection = RCC_PERIPHCLK_I2S;
    clk.PLLI2S.PLLI2SN = 192;
    clk.PLLI2S.PLLI2SR = 2;
    if (HAL_RCCEx_PeriphCLKConfig(&clk) != HAL_OK) return false;

    audio_i2s.Instance = SPI3;
    audio_i2s.Init.Mode = I2S_MODE_MASTER_TX;
    audio_i2s.Init.Standard = I2S_STANDARD_PHILIPS;
    audio_i2s.Init.DataFormat = I2S_DATAFORMAT_16B;
    audio_i2s.Init.MCLKOutput = I2S_MCLKOUTPUT_ENABLE;
    audio_i2s.Init.AudioFreq = I2S_AUDIOFREQ_16K;
    audio_i2s.Init.CPOL = I2S_CPOL_LOW;
    audio_i2s.Init.ClockSource = I2S_CLOCK_PLL;
    audio_i2s.Init.FullDuplexMode = I2S_FULLDUPLEXMODE_ENABLE;
    if (HAL_I2S_Init(&audio_i2s) != HAL_OK ||
        !setup_dma(&dma_rx, DMA1_Stream2, DMA_CHANNEL_2, DMA_PERIPH_TO_MEMORY) ||
        !setup_dma(&dma_tx, DMA1_Stream7, DMA_CHANNEL_0, DMA_MEMORY_TO_PERIPH)) return false;

    __HAL_LINKDMA(&audio_i2s, hdmarx, dma_rx);
    __HAL_LINKDMA(&audio_i2s, hdmatx, dma_tx);
    HAL_NVIC_SetPriority(DMA1_Stream2_IRQn, 4, 0);
    HAL_NVIC_SetPriority(DMA1_Stream7_IRQn, 4, 0);
    HAL_NVIC_EnableIRQ(DMA1_Stream2_IRQn);
    HAL_NVIC_EnableIRQ(DMA1_Stream7_IRQn);
    return HAL_I2SEx_TransmitReceive_DMA(&audio_i2s, (uint16_t *)playback, (uint16_t *)samples,
                                        2 * HALF_WORDS) == HAL_OK;
}

static void ready(I2S_HandleTypeDef *device)
{
    if (device == &audio_i2s)
    {
        ++block_counter;
        rt_sem_release(&audio_sem);
    }
}

void HAL_I2SEx_TxRxHalfCpltCallback(I2S_HandleTypeDef *device) { ready(device); }
void HAL_I2SEx_TxRxCpltCallback(I2S_HandleTypeDef *device) { ready(device); }
void HAL_I2S_ErrorCallback(I2S_HandleTypeDef *device)
{
    if (device == &audio_i2s)
    {
        dma_error = true;
        rt_sem_release(&audio_sem);
    }
}

void DMA1_Stream2_IRQHandler(void)
{
    rt_interrupt_enter();
    HAL_DMA_IRQHandler(&dma_rx);
    rt_interrupt_leave();
}

void DMA1_Stream7_IRQHandler(void)
{
    rt_interrupt_enter();
    HAL_DMA_IRQHandler(&dma_tx);
    rt_interrupt_leave();
}

void pet_audio_thread(void *parameter)
{
    (void)parameter;
    if (rt_sem_init(&audio_sem, "pcm", 0, RT_IPC_FLAG_PRIO) != RT_EOK ||
        !codec_start() || !audio_start())
    {
        rt_kprintf("[pet] ES8388 unavailable; other inputs active\n");
        return;
    }
    output_ready = codec_playback_start();
    rt_kprintf("[pet] ES8388 I2S capture started, earphone=%u\n", output_ready);
    uint32_t consumed = 0, last_clap = rt_tick_get();
    uint32_t request = 0, phase = 0;
    uint32_t laugh_stamp = 0;
    FrogAudio clip = {FROG_LAUGH_SAMPLES, 0, 0};
    unsigned cue_block = 10;
    unsigned floor = 100, blocks = 0;
    bool loud_before = false;
    bool dac_muted = true;
    for (;;)
    {
        if (rt_sem_take(&audio_sem, rt_tick_from_millisecond(200)) != RT_EOK || dma_error)
        {
            pet_hw_health(PET_HW_AUDIO, false);
            if (dma_error)
            {
                output_ready = false;
                HAL_I2S_DMAStop(&audio_i2s);
                rt_kprintf("[pet] I2S DMA stopped\n");
                return;
            }
            continue;
        }
        uint32_t seq = block_counter;
        if (seq == consumed) continue;
        consumed = seq;
        unsigned offset = (seq & 1) ? 0 : HALF_WORDS;
        rt_base_t irq = rt_hw_interrupt_disable();
        const uint32_t pending = cue_request;
        const uint32_t laugh = laugh_request;
        const unsigned level = sound_level;
        const bool frog = frog_active;
        rt_hw_interrupt_enable(irq);
        if (pending != request) { request = pending; cue_block = 0; phase = 0; }
        if (laugh != laugh_stamp)
        {
            laugh_stamp = laugh;
            clip.sample = (laugh & 1) && frog ? 0 : FROG_LAUGH_SAMPLES;
            if (clip.sample == 0) ++laugh_starts;
        }
        const bool voice = pet_voice_play(playback + offset, HALF_WORDS / 2, output_ready ? level : 0);
        bool laugh_audible = false;
        if (!voice && frog)
        {
            unsigned count = frog_audio_render(&clip, playback + offset, HALF_WORDS / 2,
                                               output_ready ? level : 0);
            laugh_audible = count && level && output_ready;
            if (laugh_audible) laugh_samples += count;
        }
        else if (!voice && output_ready)
        {
            if (render_cue(playback + offset, request & 255u, cue_block, level, &phase)) ++played_blocks;
        }
        if (cue_block < 10) ++cue_block;
        bool mute = !level;
        if (output_ready && mute != dac_muted && codec_mute(mute)) dac_muted = mute;
        if (!pet_hw_enabled(PET_HW_AUDIO))
        {
            pet_hw_health(PET_HW_AUDIO, false);
            continue;
        }
        const int16_t *data = samples + offset;
        unsigned mean = 0, peak = 0;
        for (unsigned j = 2; j < HALF_WORDS; ++j)
        {
            int delta = (int)data[j] - data[j - 2];  /* strip DC, compare the same channel */
            unsigned value = delta < 0 ? -delta : delta;
            if (value > peak) peak = value;
            mean += value;
        }
        if (seq != block_counter) continue;         /* DMA reclaimed the half */
        if (voice) pet_voice_capture(data, HALF_WORDS / 2);
        mean /= HALF_WORDS - 2;
        if (blocks < 25) ++blocks;
        uint32_t now = rt_tick_get();
        unsigned peak_limit = floor * 9 + 600;
        unsigned mean_limit = floor * 2 + 70;
        bool loud = peak > peak_limit && mean > mean_limit;
        bool clap = !voice && !laugh_audible && blocks >= 25 && loud && !loud_before && !pet_audio_quiet() &&
                    now - last_clap > rt_tick_from_millisecond(620);
        if (!voice && !laugh_audible && (!loud || blocks < 25) && !pet_audio_quiet())
            floor = (floor * 15 + mean + 8) / 16;
        loud_before = loud;
        if (clap)
        {
            last_clap = now;
            pet_emit_at(PET_CLAP, peak > 32767 ? 32767 : peak, 0, now);
        }
        pet_hw_audio(peak, floor, clap);
    }
}
