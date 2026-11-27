#include <rtthread.h>
#include <rthw.h>
#include <rtdevice.h>
#include <finsh.h>
#include <ipc/ringbuffer.h>
#include <sal_socket.h>
#include <netdev.h>
#include <sys/time.h>
#include <wlan_mgnt.h>
#include <string.h>

#include "pet_voice.h"
#include "pet_voice_buffers.h"
#include "pet_cloud.h"
#include "pet_record.h"
#include "pet_tls.h"
#include "pet_voice_store.h"
#include "pet_voice_trim.h"
#include "pet_volume.h"
#include "nailong.h"

enum {
    PORT = 37420, MIC_BYTES = 8192, SPEAKER_BYTES = PET_VOICE_PCM_BYTES, FRAME_BYTES = 960,
    AUDIO_FRAMES = PET_VOICE_FRAME_SAMPLES,
    PREFILL = 3840, DIRECT_PREFILL = 21760, DIRECT_REFILL = 23040,
    RECORD_LIMIT_MS = PET_VOICE_RECORD_LIMIT_MS, REPLY_TIMEOUT_MS = 18000
};

typedef struct {
    PetVoiceSettings settings;
    uint8_t token[16];
} VoiceConfig;

static VoiceConfig configuration;
static volatile uint32_t config_version;
static struct rt_ringbuffer microphone, speaker;
/* CPU-only scratch. Recording and playback exchange data with separate I2S DMA buffers. */
PetVoiceBuffers pet_voice_buffers __attribute__((section(".voice_buffers"), aligned(8)));
static int16_t mono[AUDIO_FRAMES];
static volatile uint8_t state;
static volatile bool stopped, cancelled, overrun;
static volatile bool direct_mode;
static uint8_t request[10];
static uint32_t conversations, uploaded_bytes, played_bytes;
static uint32_t dropouts, rebuffered, gap_blocks;
static volatile bool end_of_reply;
static bool refill_speaker;
static volatile bool probe_requested;
static volatile bool check_requested;
static char check_question[96];
static rt_tick_t stopped_at, reply_started;
static uint32_t direct_rounds, active_direct_version;
static struct rt_thread voice_worker, record_worker;
static struct rt_semaphore record_start, record_done;
static PetVoiceSlice recording;
static unsigned recorded_bytes;
static uint8_t voice_stack[9216] __attribute__((section(".voice_buffers"), aligned(8)));
static uint8_t record_stack[2816] __attribute__((aligned(8)));

extern int wifi_spi_device_init(void);

unsigned pet_voice_state(void) { return state; }

bool pet_voice_busy(void)
{
    return state >= PET_VOICE_STARTING && state <= PET_VOICE_SPEAKING;
}

void pet_voice_toggle(unsigned character, unsigned health, int16_t temperature, int16_t humidity, uint32_t light)
{
    rt_base_t irq = rt_hw_interrupt_disable();
    if (state == PET_VOICE_READY)
    {
        const uint16_t t = (uint16_t)temperature;
        const uint16_t h = (uint16_t)humidity;
        request[0] = 'V';
        request[1] = (health & 0x0f) | (character == PET_NAILONG ? 0x10 : 0);
        request[2] = t >> 8;
        request[3] = t & 255;
        request[4] = h >> 8;
        request[5] = h & 255;
        for (unsigned i = 0; i < 4; ++i) request[6 + i] = light >> (24 - 8 * i);
        stopped = cancelled = overrun = false;
        state = PET_VOICE_STARTING;
    }
    else if (state == PET_VOICE_RECORDING || state == PET_VOICE_STARTING)
    {
        stopped_at = rt_tick_get();
        stopped = true;
    }
    else if (pet_voice_busy()) cancelled = true;
    rt_hw_interrupt_enable(irq);
}

void pet_voice_cancel(void)
{
    if (pet_voice_busy()) cancelled = true;
}

static unsigned ring_get(struct rt_ringbuffer *ring, void *out, unsigned count)
{
    rt_base_t irq = rt_hw_interrupt_disable();
    unsigned length = rt_ringbuffer_get(ring, out, count);
    rt_hw_interrupt_enable(irq);
    return length;
}

static unsigned ring_put(struct rt_ringbuffer *ring, const void *in, unsigned count)
{
    rt_base_t irq = rt_hw_interrupt_disable();
    unsigned length = rt_ringbuffer_put(ring, in, count);
    rt_hw_interrupt_enable(irq);
    return length;
}

static unsigned buffered(struct rt_ringbuffer *ring)
{
    rt_base_t irq = rt_hw_interrupt_disable();
    unsigned length = rt_ringbuffer_data_len(ring);
    rt_hw_interrupt_enable(irq);
    return length;
}

void pet_voice_capture(const int16_t *stereo, unsigned frames)
{
    if (state != PET_VOICE_RECORDING || stopped || cancelled || frames != AUDIO_FRAMES) return;
    uint32_t left = 0, right = 0;
    for (unsigned i = 2; i < frames * 2; i += 2)
    {
        int l = (int)stereo[i] - stereo[i - 2];
        int r = (int)stereo[i + 1] - stereo[i - 1];
        left += l < 0 ? -l : l;
        right += r < 0 ? -r : r;
    }
    unsigned channel = right > left ? 1u : 0u;
    for (unsigned i = 0; i < frames; ++i) mono[i] = stereo[2 * i + channel];
    unsigned length = frames * sizeof(*mono);
    if (ring_put(&microphone, mono, length) != length)
        overrun = true;
}

bool pet_voice_play(int16_t *stereo, unsigned frames, unsigned volume)
{
    if (!pet_voice_busy() || frames != AUDIO_FRAMES) return false;
    unsigned count = 0;
    if (state == PET_VOICE_SPEAKING && !cancelled)
    {
        unsigned bytes = frames * sizeof(*mono);
        unsigned ready = buffered(&speaker);
        if (direct_mode && !end_of_reply)
        {
            if (!refill_speaker && ready < bytes)
            {
                refill_speaker = true;
                ++rebuffered;
            }
            if (ready >= DIRECT_REFILL) refill_speaker = false;
        }
        if (refill_speaker && !end_of_reply) ++gap_blocks;
        else count = ring_get(&speaker, mono, bytes) / sizeof(*mono);
        played_bytes += count * sizeof(*mono);
        if (!direct_mode && !count && !end_of_reply) ++dropouts;
    }
    for (unsigned i = 0; i < frames; ++i)
    {
        int value = i < count ? pet_volume_sample(mono[i], volume) : 0;
        stereo[2 * i] = stereo[2 * i + 1] = (int16_t)value;
    }
    return true;
}

static bool send_all(int link, const void *bytes, unsigned size)
{
    const uint8_t *p = bytes;
    while (size)
    {
        int n = sal_sendto(link, p, size, 0, RT_NULL, 0);
        if (n <= 0) return false;
        size -= n;
        p += n;
    }
    return true;
}

static bool recv_all(int link, void *bytes, unsigned size, unsigned timeout_ms)
{
    uint8_t *p = bytes;
    uint32_t start = rt_tick_get();
    while (size && !cancelled && rt_tick_get() - start < rt_tick_from_millisecond(timeout_ms))
    {
        int n = sal_recvfrom(link, p, size, 0, RT_NULL, RT_NULL);
        if (n == 0) return false;
        if (n < 0) continue;
        size -= n;
        p += n;
    }
    return size == 0;
}

static bool upload(int link, uint8_t *frame)
{
    if (!send_all(link, request, sizeof(request))) return false;
    rt_ringbuffer_reset(&microphone);
    state = PET_VOICE_RECORDING;
    uint32_t start = rt_tick_get();
    unsigned sent = 0;
    for (;;)
    {
        if (cancelled || overrun) return false;
        uint32_t elapsed = rt_tick_get() - start;
        if (!stopped && elapsed >= rt_tick_from_millisecond(RECORD_LIMIT_MS))
        {
            stopped_at = rt_tick_get();
            stopped = true;
        }
        unsigned count = ring_get(&microphone, frame + 2, FRAME_BYTES);
        if (count)
        {
            frame[0] = count >> 8;
            frame[1] = count & 255;
            if (!send_all(link, frame, count + 2)) return false;
            sent += count;
        }
        else if (stopped) break;
        else rt_thread_mdelay(5);
    }
    state = PET_VOICE_THINKING;
    frame[0] = frame[1] = 0;
    uploaded_bytes += sent;
    rt_kprintf("[voice] uploaded %u bytes\n", sent);
    return send_all(link, frame, 2);
}

static void begin_playback(void)
{
    rt_ringbuffer_reset(&speaker);
    end_of_reply = false;
    refill_speaker = false;
    reply_started = stopped_at;
}

static void start_playback(void)
{
    state = PET_VOICE_SPEAKING;
    rt_kprintf("[voice] first playback after %lu ms\n",
               (unsigned long)((rt_tick_get() - reply_started) * 1000 / RT_TICK_PER_SECOND));
}

static bool queue_playback(const uint8_t *frame, unsigned length)
{
    rt_tick_t start = rt_tick_get();
    while (buffered(&speaker) + length > SPEAKER_BYTES)
    {
        if (cancelled || rt_tick_get() - start >= rt_tick_from_millisecond(3500)) return false;
        rt_thread_mdelay(5);
    }
    if (cancelled || ring_put(&speaker, frame, length) != length) return false;
    unsigned prefill = direct_mode ? DIRECT_PREFILL : PREFILL;
    if (state == PET_VOICE_THINKING && buffered(&speaker) >= prefill) start_playback();
    return true;
}

static bool reset_unplayed_audio(void)
{
    if (state != PET_VOICE_THINKING || cancelled) return false;
    begin_playback();
    return true;
}

static const PetCloudPlayback cloud_playback = {queue_playback, reset_unplayed_audio};

static bool finish_playback(void)
{
    if (cancelled) return false;
    end_of_reply = true;
    if (state == PET_VOICE_THINKING) start_playback();
    rt_tick_t start = rt_tick_get();
    while (buffered(&speaker))
    {
        if (cancelled || rt_tick_get() - start >= rt_tick_from_millisecond(3500)) return false;
        rt_thread_mdelay(5);
    }
    rt_thread_mdelay(45);  /* Let the last DMA half reach the jack. */
    ++conversations;
    return true;
}

static bool download(int link, uint8_t *frame)
{
    begin_playback();
    for (;;)
    {
        uint8_t header[3];
        if (!recv_all(link, header, sizeof(header), REPLY_TIMEOUT_MS)) return false;
        unsigned length = (unsigned)header[1] << 8 | header[2];
        if (length > FRAME_BYTES || (length && !recv_all(link, frame, length, 3000)))
            return false;
        if (header[0] == 'E')
        {
            state = PET_VOICE_ERROR;
            rt_thread_mdelay(1500);
            return true;
        }
        if (header[0] == 'D' && !length) break;
        if (header[0] != 'A' || !length || length % 2) return false;
        if (!queue_playback(frame, length)) return false;
    }
    return finish_playback();
}

static void client_loop(int link, const VoiceConfig *config, uint32_t version)
{
    const struct timeval receive = {0, 250000};
    const struct timeval transmit = {2, 0};
    int one = 1;
    sal_setsockopt(link, SOL_SOCKET, SO_RCVTIMEO, &receive, sizeof(receive));
    sal_setsockopt(link, SOL_SOCKET, SO_SNDTIMEO, &transmit, sizeof(transmit));
    sal_setsockopt(link, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    uint8_t auth[20];
    cancelled = false;
    if (!recv_all(link, auth, sizeof(auth), 3000) || memcmp(auth, "SLV1", 4) ||
        memcmp(auth + 4, config->token, 16) || !send_all(link, "+", 1)) return;
    state = PET_VOICE_READY;
    rt_kprintf("[voice] gateway ready\n");
    uint32_t heartbeat = rt_tick_get();
    uint8_t frame[FRAME_BYTES + 2];
    while (rt_wlan_is_ready() && version == config_version)
    {
        if (state == PET_VOICE_STARTING)
        {
            if (!upload(link, frame) || !download(link, frame)) return;
            state = PET_VOICE_READY;
            heartbeat = rt_tick_get();
        }
        if (rt_tick_get() - heartbeat >= rt_tick_from_millisecond(3000))
        {
            char reply;
            if (!send_all(link, "P", 1) || !recv_all(link, &reply, 1, 800) || reply != '+') return;
            heartbeat = rt_tick_get();
        }
        rt_thread_mdelay(20);
    }
}

static int listen_on(const ip_addr_t *ip)
{
    int socket = sal_socket(AF_INET, SOCK_STREAM, 0);
    if (socket < 0) return -1;
    struct sockaddr_in local = {0};
    local.sin_family = AF_INET;
    local.sin_port = htons(PORT);
    local.sin_addr.s_addr = ip4_addr_get_u32(ip);
    int one = 1;
    const struct timeval timeout = {1, 0};
    sal_setsockopt(socket, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    sal_setsockopt(socket, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    if (!sal_bind(socket, (struct sockaddr *)&local, sizeof(local)) && !sal_listen(socket, 1))
        return socket;
    sal_closesocket(socket);
    return -1;
}

static void run_probe(void)
{
    if (!probe_requested) return;
    probe_requested = false;
    pet_cloud_disconnect();
    pet_tls_probe();
}

static bool direct_interrupted(void)
{
    return cancelled || active_direct_version != config_version || !rt_wlan_is_ready();
}

static PetVoiceSlice record_to_flash(void)
{
    int16_t frame[AUDIO_FRAMES];
    PetVoiceTrim trim = {0};
    const PetVoiceSlice empty = {0, 0};
    rt_tick_t start = rt_tick_get();
    for (;;)
    {
        if (direct_interrupted() || overrun) return empty;
        if (!stopped && rt_tick_get() - start >= rt_tick_from_millisecond(RECORD_LIMIT_MS))
        {
            stopped_at = rt_tick_get();
            stopped = true;
        }
        unsigned count = ring_get(&microphone, frame, sizeof(frame));
        if (count)
        {
            if (count != sizeof(frame)) return empty;
            pet_voice_trim_add(&trim, frame);
            if (!pet_voice_spool_write((uint8_t *)frame, count)) return empty;
        }
        else if (stopped)
        {
            recorded_bytes = trim.count * PET_VOICE_FRAME_BYTES;
            return pet_voice_trim_slice(&trim);
        }
        else rt_thread_mdelay(5);
    }
}

static void record_thread(void *parameter)
{
    (void)parameter;
    for (;;)
    {
        rt_sem_take(&record_start, RT_WAITING_FOREVER);
        recording = record_to_flash();
        state = PET_VOICE_THINKING;
        rt_sem_release(&record_done);
    }
}

static bool recording_finished(void)
{
    return stopped || overrun || direct_interrupted();
}

static PetVoiceSlice record_direct(const char *key)
{
    const PetVoiceSlice empty = {0, 0};
    recorded_bytes = 0;
    if (!pet_voice_spool_begin()) return empty;
    rt_ringbuffer_reset(&microphone);
    state = PET_VOICE_RECORDING;
    rt_sem_release(&record_start);
    if (pet_cloud_warm(direct_interrupted))
        pet_cloud_prepare_speech(key, recording_finished, direct_interrupted);
    rt_sem_take(&record_done, RT_WAITING_FOREVER);
    return recording;
}

static void check_cloud(const VoiceConfig *config)
{
    const PetCloudSensors no_sensors = {0};
    state = PET_VOICE_API;
    cancelled = false;
    if (!pet_cloud_check(config->settings.api_key, check_question, &no_sensors, direct_interrupted))
        rt_kprintf("[direct] check failed tls=%d\n", pet_tls_error());
    check_requested = false;
    state = PET_VOICE_READY;
}

static void direct_loop(const VoiceConfig *config, uint32_t version)
{
    active_direct_version = version;
    direct_mode = true;
    cancelled = false;
    state = PET_VOICE_API;
    if (!pet_cloud_ready(config->settings.api_key, direct_interrupted) || !pet_voice_spool_prepare())
    {
        pet_cloud_disconnect();
        state = PET_VOICE_ERROR;
        rt_thread_mdelay(2500);
        return;
    }
    pet_cloud_reset_history();
    rt_kprintf("[direct] DeepSeek ready, hotspot settings loaded\n");
    state = PET_VOICE_READY;
    while (rt_wlan_is_ready() && version == config_version)
    {
        run_probe();
        if (state != PET_VOICE_STARTING)
        {
            if (check_requested) check_cloud(config);
            pet_cloud_expire();
            rt_thread_mdelay(20);
            continue;
        }
        PetVoiceSlice slice = record_direct(config->settings.api_key);
        unsigned length = slice.length;
        bool played = false;
        if (length >= 5120 && !direct_interrupted())
        {
            PetCloudSensors sensors = {
                request[1] & 0x0f, (int16_t)((unsigned)request[2] << 8 | request[3]),
                (int16_t)((unsigned)request[4] << 8 | request[5]),
                (uint32_t)request[6] << 24 | (uint32_t)request[7] << 16 |
                (uint32_t)request[8] << 8 | request[9],
                request[1] & 0x10 ? PET_NAILONG : PET_ORIGINAL,
            };
            rt_kprintf("[direct] recorded %u bytes, sending %u, trimmed head=%u ms tail=%u ms\n",
                       recorded_bytes, length, slice.offset / 32,
                       (recorded_bytes - slice.offset - length) / 32);
            state = PET_VOICE_THINKING;
            begin_playback();
            if (pet_cloud_reply(config->settings.api_key, slice.offset, length, &sensors,
                                direct_interrupted, &cloud_playback))
            {
                uploaded_bytes += length;
                played = finish_playback();
            }
        }
        pet_cloud_discard_speech();
        pet_voice_spool_end();
        if (played)
        {
            ++direct_rounds;
            rt_kprintf("[direct] round %lu complete\n", (unsigned long)direct_rounds);
        }
        state = !played && !cancelled ? PET_VOICE_ERROR : PET_VOICE_API;
        if (!played && !cancelled)
        {
            rt_kprintf("[direct] round interrupted, recorded=%u overrun=%u\n", length, overrun);
            rt_thread_mdelay(1000);
        }
        if (!pet_voice_spool_prepare())
        {
            rt_kprintf("[direct] recording flash unavailable\n");
            state = PET_VOICE_ERROR;
            rt_thread_mdelay(2500);
            break;
        }
        state = PET_VOICE_READY;
    }
    pet_cloud_disconnect();
}

static void pet_voice_thread(void *parameter)
{
    (void)parameter;
    rt_ringbuffer_init(&microphone, pet_voice_buffers.pcm, MIC_BYTES);
    rt_ringbuffer_init(&speaker, pet_voice_buffers.pcm, SPEAKER_BYTES);
    if (pet_voice_store_open(&configuration.settings)) config_version = 1;
    bool initialized = false;
    for (;;)
    {
        if (!config_version)
        {
            state = PET_VOICE_OFFLINE;
            rt_thread_mdelay(150);
            continue;
        }
        rt_base_t irq = rt_hw_interrupt_disable();
        const VoiceConfig config = configuration;
        uint32_t version = config_version;
        rt_hw_interrupt_enable(irq);
        state = PET_VOICE_WIFI;
        if (!initialized) initialized = wifi_spi_device_init() == RT_EOK;
        if (!initialized)
        {
            state = PET_VOICE_ERROR;
            rt_thread_mdelay(3000);
            continue;
        }
        if (!rt_wlan_is_connected())
            rt_kprintf("[voice] Wi-Fi connect=%d\n",
                       rt_wlan_connect(config.settings.ssid, config.settings.password));
        for (unsigned i = 0; i < 40 && !rt_wlan_is_ready(); ++i) rt_thread_mdelay(200);
        if (!rt_wlan_is_ready() || !netdev_default)
        {
            rt_thread_mdelay(2000);
            continue;
        }
        const ip_addr_t ip = netdev_default->ip_addr;
        if (config.settings.api_key[0])
        {
            rt_kprintf("[direct] ip=%s\n", netdev_ip4addr_ntoa(&ip));
            direct_loop(&config, version);
            if (version != config_version) rt_wlan_disconnect();
            continue;
        }
        direct_mode = false;
        run_probe();
        int listener = listen_on(&ip);
        if (listener < 0)
        {
            rt_kprintf("[voice] listen failed\n");
            rt_thread_mdelay(1000);
            continue;
        }
        rt_kprintf("[voice] ip=%s port=%u\n", netdev_ip4addr_ntoa(&ip), PORT);
        while (rt_wlan_is_ready() && version == config_version)
        {
            state = PET_VOICE_GATEWAY;
            run_probe();
            int link = sal_accept(listener, RT_NULL, RT_NULL);
            if (link < 0) continue;
            client_loop(link, &config, version);
            sal_closesocket(link);
            if (pet_voice_busy())
            {
                state = PET_VOICE_ERROR;
                rt_thread_mdelay(900);
            }
        }
        sal_closesocket(listener);
        if (version != config_version) rt_wlan_disconnect();
    }
}

void pet_voice_start(void)
{
    if (rt_sem_init(&record_start, "record", 0, RT_IPC_FLAG_PRIO) != RT_EOK ||
        rt_sem_init(&record_done, "rec-done", 0, RT_IPC_FLAG_PRIO) != RT_EOK ||
        rt_thread_init(&record_worker, "sp-record", record_thread, RT_NULL,
                       record_stack, sizeof(record_stack), 18, 8) != RT_EOK ||
        rt_thread_startup(&record_worker) != RT_EOK ||
        rt_thread_init(&voice_worker, "sp-voice", pet_voice_thread, RT_NULL,
                       voice_stack, sizeof(voice_stack), 19, 8) != RT_EOK ||
        rt_thread_startup(&voice_worker) != RT_EOK)
        rt_kprintf("[pet] unable to start sp-voice\n");
}

static bool read_config(void *data, unsigned length)
{
    rt_device_t console = rt_console_get_device();
    if (!console) return false;
    uint8_t *raw = data;
    rt_kprintf("[voice] config binary ready\n");
    rt_tick_t start = rt_tick_get();
    unsigned used = 0;
    while (used < length && rt_tick_get() - start < rt_tick_from_millisecond(8000))
    {
        unsigned n = rt_device_read(console, 0, raw + used, length - used);
        used += n;
        if (!n) rt_thread_mdelay(1);
    }
    return used == length;
}

static bool key_char(uint8_t ch)
{
    return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
           (ch >= '0' && ch <= '9') || ch == '-' || ch == '_' || ch == '.';
}

static bool direct_config(VoiceConfig *next)
{
    enum { SSID = 7, PASS = 39, KEY = 71, CRC = KEY + PET_VOICE_KEY_MAX, SIZE = CRC + 4 };
    uint8_t raw[SIZE] = {0};
    if (!pet_voice_store_writable() || pet_voice_busy())
    {
        rt_kprintf("[direct] configuration unavailable while busy or flash protected\n");
        return false;
    }
    bool received = read_config(raw, sizeof(raw));
    uint32_t sent = (uint32_t)raw[CRC] | (uint32_t)raw[CRC + 1] << 8 |
                    (uint32_t)raw[CRC + 2] << 16 | (uint32_t)raw[CRC + 3] << 24;
    if (!received || memcmp(raw, "SLD1", 4) || !raw[4] || raw[4] > 32 || raw[5] > 32 ||
        raw[6] < 8 || raw[6] > PET_VOICE_KEY_MAX || sent != pet_crc32(raw, CRC))
        return false;
    for (unsigned i = 0; i < raw[6]; ++i)
        if (!key_char(raw[KEY + i])) return false;
    memcpy(next->settings.ssid, raw + SSID, raw[4]);
    memcpy(next->settings.password, raw + PASS, raw[5]);
    memcpy(next->settings.api_key, raw + KEY, raw[6]);
    memset(raw, 0, sizeof(raw));
    return pet_voice_store_save(&next->settings);
}

static void petnet(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1], "status"))
    {
        const char *ip = netdev_default ? netdev_ip4addr_ntoa(&netdev_default->ip_addr) : "0.0.0.0";
        rt_kprintf("[voice] state=%u ip=%s rounds=%lu up=%lu play=%lu drops=%lu mode=%s direct=%lu buffers=%lu gap_ms=%lu\n", state, ip,
                   (unsigned long)conversations, (unsigned long)uploaded_bytes,
                   (unsigned long)played_bytes, (unsigned long)dropouts,
                   configuration.settings.api_key[0] ? "direct" : "gateway",
                   (unsigned long)direct_rounds, (unsigned long)rebuffered, (unsigned long)(gap_blocks * 20));
        return;
    }
    if (argc == 2 && !strcmp(argv[1], "probe"))
    {
        probe_requested = true;
        rt_kprintf("[direct] HTTPS probe queued\n");
        return;
    }
    if (argc == 3 && !strcmp(argv[1], "check"))
    {
        size_t length = strlen(argv[2]);
        if (!direct_mode || state != PET_VOICE_READY || check_requested ||
            !length || length >= sizeof(check_question))
        {
            rt_kprintf("[direct] check unavailable\n");
            return;
        }
        rt_base_t irq = rt_hw_interrupt_disable();
        memcpy(check_question, argv[2], length + 1);
        check_requested = true;
        rt_hw_interrupt_enable(irq);
        return;
    }
    VoiceConfig next = {0};
    bool save = argc == 2 && !strcmp(argv[1], "direct");
    if (save)
    {
        if (!direct_config(&next))
        {
            rt_kprintf("[voice] config rejected\n");
            return;
        }
    }
    else if (argc == 1)
    {
        uint8_t raw[86];
        if (!read_config(raw, sizeof(raw)) || memcmp(raw, "SLC1", 4) ||
            !raw[4] || raw[4] > 32 || raw[5] > 32)
        {
            rt_kprintf("[voice] config rejected\n");
            return;
        }
        memcpy(next.settings.ssid, raw + 6, raw[4]);
        memcpy(next.settings.password, raw + 38, raw[5]);
        memcpy(next.token, raw + 70, 16);
        memset(raw, 0, sizeof(raw));
    }
    else return;
    rt_base_t irq = rt_hw_interrupt_disable();
    configuration = next;
    ++config_version;
    rt_hw_interrupt_enable(irq);
    memset(&next, 0, sizeof(next));
    rt_kprintf(save ? "[direct] configuration saved\n" : "[voice] config accepted\n");
}
MSH_CMD_EXPORT(petnet, Provision SparkLife hotspot or print voice link status);
