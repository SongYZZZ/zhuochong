#include "pet_tls.h"
#include <bearssl.h>
#include <errno.h>
#include <lwip/netdb.h>
#include <lwip/sockets.h>
#include <rtthread.h>
#include <stm32f4xx_hal.h>
#include <string.h>

#include "pet_deepseek_root.h"

enum {
    NO_TIME = -1, NO_DNS = -2, NO_SOCKET = -3, TCP_FAILED = -4,
    NO_RANDOM = -5, IO_FAILED = -6
};

struct PetTlsLink {
    br_ssl_client_context client;
    br_x509_minimal_context certificates;
    br_sslio_context io;
    int fd, error;
    bool raw_eof;
    bool (*cancelled)(void);
    rt_tick_t opened_at, opening_limit;
};

enum {
    CHAT_RECORDS = 4096 + (BR_SSL_BUFSIZE_INPUT - 16384),
    SPEECH_INPUT = 2048 + (BR_SSL_BUFSIZE_INPUT - 16384),
    SPEECH_OUTPUT = 2048 + (BR_SSL_BUFSIZE_OUTPUT - 16384)
};

typedef struct {
    PetTlsLink speech;
    uint8_t chat_records[CHAT_RECORDS];
    uint8_t speech_input[SPEECH_INPUT];
    uint8_t speech_output[SPEECH_OUTPUT];
} ParallelRecords;

/* In full-record mode, the second link is closed and its storage belongs to
   the request link. Both modes fit in the original TLS record area. */
typedef char parallel_records_fit[
    sizeof(ParallelRecords) <= BR_SSL_BUFSIZE_MONO ? 1 : -1];

static struct {
    PetTlsLink request;
    union {
        uint8_t full[BR_SSL_BUFSIZE_MONO];
        ParallelRecords parallel;
    } records;
} memory __attribute__((section(".voice_buffers"), aligned(8)));

static bool request_initialized, speech_initialized;
static bool compact = true;
static uint64_t utc_base;
static rt_tick_t sync_tick;
static struct sockaddr_in cached_address;
static rt_tick_t dns_tick;

bool pet_tls_random(void *out, size_t length)
{
    static RNG_HandleTypeDef rng;
    uint8_t *bytes = out;
    if (!rng.Instance)
    {
        __HAL_RCC_RNG_CLK_ENABLE();
        rng.Instance = RNG;
        if (HAL_RNG_Init(&rng) != HAL_OK)
        {
            rng.Instance = NULL;
            return false;
        }
    }
    while (length)
    {
        uint32_t value;
        if (HAL_RNG_GenerateRandomNumber(&rng, &value) != HAL_OK) return false;
        size_t count = length < sizeof(value) ? length : sizeof(value);
        memcpy(bytes, &value, count);
        bytes += count;
        length -= count;
    }
    return true;
}

static bool resolve(const char *host, unsigned port, struct sockaddr_in *address)
{
    const struct hostent *result = lwip_gethostbyname(host);
    if (!result || result->h_length != sizeof(address->sin_addr.s_addr) ||
        result->h_addrtype != AF_INET || !result->h_addr_list[0]) return false;
    memset(address, 0, sizeof(*address));
    address->sin_family = AF_INET;
    address->sin_port = htons(port);
    memcpy(&address->sin_addr.s_addr, result->h_addr_list[0], sizeof(address->sin_addr.s_addr));
    return true;
}

static bool link_waiting(const PetTlsLink *link)
{
    return (!link->cancelled || !link->cancelled()) &&
           (!link->opening_limit || rt_tick_get() - link->opened_at < link->opening_limit);
}

static bool wait_socket(PetTlsLink *link, int socket_fd, bool writing, unsigned limit_ms)
{
    rt_tick_t begin = rt_tick_get();
    while (link_waiting(link) && rt_tick_get() - begin < rt_tick_from_millisecond(limit_ms))
    {
        fd_set ready;
        FD_ZERO(&ready);
        FD_SET(socket_fd, &ready);
        struct timeval interval = {0, link->opening_limit ? 10000 : 200000};
        int count = lwip_select(socket_fd + 1, writing ? NULL : &ready,
                                writing ? &ready : NULL, NULL, &interval);
        if (count) return count > 0;
    }
    return false;
}

static uint64_t query_time(PetTlsLink *link, const char *host)
{
    struct sockaddr_in address;
    if (!resolve(host, 123, &address)) return 0;
    int socket_fd = lwip_socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (socket_fd < 0) return 0;
    uint8_t packet[48] = {0x23};
    uint8_t nonce[8];
    uint64_t utc = 0;
    if (pet_tls_random(nonce, sizeof(nonce)))
    {
        memcpy(packet + 40, nonce, sizeof(nonce));
        if (lwip_connect(socket_fd, (const struct sockaddr *)&address, sizeof(address)) == 0 &&
            lwip_send(socket_fd, packet, sizeof(packet), 0) == sizeof(packet) &&
            wait_socket(link, socket_fd, false, 1600) &&
            lwip_recv(socket_fd, packet, sizeof(packet), 0) == sizeof(packet) &&
            (packet[0] & 7) == 4 && (packet[0] >> 6) != 3 &&
            packet[1] >= 1 && packet[1] <= 15 && memcmp(nonce, packet + 24, sizeof(nonce)) == 0)
        {
            uint64_t ntp = (uint32_t)packet[40] << 24 | (uint32_t)packet[41] << 16 |
                           (uint32_t)packet[42] << 8 | packet[43];
            if (ntp < 2208988800ULL) ntp += 1ULL << 32;
            utc = ntp - 2208988800ULL;
            if (utc < 1704067200ULL || utc > 4102444800ULL) utc = 0;
        }
    }
    lwip_close(socket_fd);
    return utc;
}

static uint64_t utc_now(PetTlsLink *link)
{
    rt_tick_t age = rt_tick_get() - sync_tick;
    if (!utc_base || age / RT_TICK_PER_SECOND >= 12 * 60 * 60)
    {
        uint64_t seconds = query_time(link, "ntp.aliyun.com");
        if (!seconds) seconds = query_time(link, "time.cloudflare.com");
        if (!seconds) return 0;
        utc_base = seconds;
        sync_tick = rt_tick_get();
        age = 0;
    }
    return utc_base + age / RT_TICK_PER_SECOND;
}

uint64_t pet_tls_utc_seconds(void)
{
    if (!utc_base) return 0;
    return utc_base + (rt_tick_t)(rt_tick_get() - sync_tick) / RT_TICK_PER_SECOND;
}

static int read_record(void *context, unsigned char *data, size_t length)
{
    PetTlsLink *link = context;
    if (!wait_socket(link, link->fd, false, 10000)) return -1;
    int count = lwip_recv(link->fd, data, length, 0);
    if (!count) link->raw_eof = true;
    return count > 0 ? count : -1;
}

static int write_record(void *context, const unsigned char *data, size_t length)
{
    PetTlsLink *link = context;
    if (!wait_socket(link, link->fd, true, 8000)) return -1;
    int count = lwip_send(link->fd, data, length, 0);
    return count > 0 ? count : -1;
}

static void save_error(PetTlsLink *link)
{
    link->error = br_ssl_engine_last_error(&link->client.eng);
    if (link->error == BR_ERR_OK) link->error = IO_FAILED;
}

static void configure_link(PetTlsLink *link, void *input, size_t input_size,
                           void *output, size_t output_size)
{
    static const uint16_t suites[] = {
        BR_TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256,
        BR_TLS_ECDHE_RSA_WITH_AES_256_GCM_SHA384,
        BR_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256,
        BR_TLS_ECDHE_ECDSA_WITH_AES_256_GCM_SHA384,
    };
    br_ssl_client_init_full(&link->client, &link->certificates, &deepseek_ca, 1);
    br_ssl_engine_set_versions(&link->client.eng, BR_TLS12, BR_TLS12);
    br_ssl_engine_set_suites(&link->client.eng, suites, sizeof(suites) / sizeof(*suites));
    br_ssl_engine_add_flags(&link->client.eng, BR_OPT_NO_RENEGOTIATION);
    br_ssl_engine_set_buffers_bidi(&link->client.eng, input, input_size, output, output_size);
    link->fd = -1;
}

void pet_tls_link_close(PetTlsLink *link)
{
    if (link->fd >= 0) lwip_close(link->fd);
    link->fd = -1;
    link->cancelled = NULL;
}

static bool open_link(PetTlsLink *link, bool (*interrupted)(void), unsigned opening_ms)
{
    pet_tls_link_close(link);
    link->error = 0;
    link->raw_eof = false;
    link->cancelled = interrupted;
    link->opened_at = rt_tick_get();
    link->opening_limit = rt_tick_from_millisecond(opening_ms);
    uint64_t now = utc_now(link);
    if (!now) { link->error = NO_TIME; return false; }
    if (!cached_address.sin_port || rt_tick_get() - dns_tick >= rt_tick_from_millisecond(90000))
    {
        if (!resolve(PET_TLS_HOST, 443, &cached_address)) { link->error = NO_DNS; return false; }
        dns_tick = rt_tick_get();
    }
    link->fd = lwip_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (link->fd < 0) { link->error = NO_SOCKET; return false; }
    unsigned long nonblocking = 1;
    int one = 1;
    int connect_error = 0;
    socklen_t size = sizeof(connect_error);
    lwip_setsockopt(link->fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    if (lwip_ioctl(link->fd, FIONBIO, &nonblocking) != 0 ||
        (lwip_connect(link->fd, (const struct sockaddr *)&cached_address, sizeof(cached_address)) != 0 &&
         (!wait_socket(link, link->fd, true, 5000) ||
          lwip_getsockopt(link->fd, SOL_SOCKET, SO_ERROR, &connect_error, &size) != 0 || connect_error)))
    {
        link->error = TCP_FAILED;
        if (link == &memory.request) cached_address.sin_port = 0;
        pet_tls_link_close(link);
        return false;
    }
    unsigned char entropy[32];
    if (!pet_tls_random(entropy, sizeof(entropy)))
    {
        link->error = NO_RANDOM;
        pet_tls_link_close(link);
        return false;
    }
    br_ssl_engine_inject_entropy(&link->client.eng, entropy, sizeof(entropy));
    memset(entropy, 0, sizeof(entropy));
    br_x509_minimal_set_time(&link->certificates, now / 86400 + 719528, now % 86400);
    if (!br_ssl_client_reset(&link->client, PET_TLS_HOST, 1))
    {
        save_error(link);
        pet_tls_link_close(link);
        return false;
    }
    br_sslio_init(&link->io, &link->client.eng, read_record, link, write_record, link);
    return true;
}

bool pet_tls_connect(bool (*interrupted)(void))
{
    if (!request_initialized)
    {
        void *input = compact ? memory.records.parallel.chat_records : memory.records.full;
        size_t size = compact ? sizeof(memory.records.parallel.chat_records) : sizeof(memory.records.full);
        configure_link(&memory.request, input, size, NULL, 0);
        request_initialized = true;
    }
    return open_link(&memory.request, interrupted, 0);
}

bool pet_tls_alive(void)
{
    PetTlsLink *link = &memory.request;
    if (!request_initialized || link->fd < 0 ||
        br_ssl_engine_current_state(&link->client.eng) == BR_SSL_CLOSED) return false;
    fd_set ready;
    FD_ZERO(&ready);
    FD_SET(link->fd, &ready);
    struct timeval now = {0, 0};
    /* Requests are sequential on this link. Data or EOF on idle ends reuse. */
    return lwip_select(link->fd + 1, &ready, NULL, NULL, &now) == 0;
}

bool pet_tls_link_write(PetTlsLink *link, const void *data, size_t length)
{
    if (br_sslio_write_all(&link->io, data, length) == 0) return true;
    save_error(link);
    return false;
}

bool pet_tls_link_flush(PetTlsLink *link)
{
    if (br_sslio_flush(&link->io) == 0) return true;
    save_error(link);
    return false;
}

int pet_tls_link_read(PetTlsLink *link, void *data, size_t length)
{
    int count = br_sslio_read(&link->io, data, length);
    if (count >= 0) return count;
    if (!link->raw_eof && br_ssl_engine_last_error(&link->client.eng) == BR_ERR_OK) return 0;
    save_error(link);
    return -1;
}

/* Service an established second link without waiting on either socket. */
int pet_tls_link_read_now(PetTlsLink *link, void *out, size_t capacity)
{
    br_ssl_engine_context *engine = &link->client.eng;
    for (unsigned progress = 0; progress < 8 && link_waiting(link); ++progress)
    {
        unsigned state = br_ssl_engine_current_state(engine);
        size_t size;
        if (state & BR_SSL_CLOSED) break;
        if (state & BR_SSL_RECVAPP)
        {
            const unsigned char *data = br_ssl_engine_recvapp_buf(engine, &size);
            if (size > capacity) size = capacity;
            memcpy(out, data, size);
            br_ssl_engine_recvapp_ack(engine, size);
            return (int)size;
        }

        int count;
        if (state & BR_SSL_SENDREC)
        {
            const unsigned char *data = br_ssl_engine_sendrec_buf(engine, &size);
            count = lwip_send(link->fd, data, size, 0);
            if (count > 0) br_ssl_engine_sendrec_ack(engine, count);
        }
        else if (state & BR_SSL_RECVREC)
        {
            unsigned char *data = br_ssl_engine_recvrec_buf(engine, &size);
            count = lwip_recv(link->fd, data, size, 0);
            if (count > 0) br_ssl_engine_recvrec_ack(engine, count);
        }
        else return 0;

        if (count < 0 && (errno == EWOULDBLOCK || errno == EAGAIN || errno == EINTR)) return 0;
        if (count <= 0) break;
        if (progress == 7) return 0;
    }
    save_error(link);
    return -1;
}

PetTlsLink *pet_tls_speech_connect(bool (*interrupted)(void))
{
    if (!compact) return NULL;
    ParallelRecords *records = &memory.records.parallel;
    if (!speech_initialized)
    {
        configure_link(&records->speech, records->speech_input, sizeof(records->speech_input),
                       records->speech_output, sizeof(records->speech_output));
        speech_initialized = true;
    }
    return open_link(&records->speech, interrupted, 3500) ? &records->speech : NULL;
}

void pet_tls_link_opened(PetTlsLink *link) { link->opening_limit = 0; }
void pet_tls_link_set_cancel(PetTlsLink *link, bool (*interrupted)(void))
{
    link->cancelled = interrupted;
}
int pet_tls_link_error(const PetTlsLink *link) { return link->error; }

bool pet_tls_record_limit_error(void)
{
    int error = pet_tls_error();
    return compact && (error == BR_ERR_TOO_LARGE || error == BR_ERR_BAD_LENGTH ||
                       error == BR_ERR_BAD_FRAGLEN);
}

void pet_tls_use_full_records(void)
{
    pet_tls_close();
    if (speech_initialized) pet_tls_link_close(&memory.records.parallel.speech);
    compact = request_initialized = speech_initialized = false;
}

bool pet_tls_write(const void *data, size_t length)
{
    return pet_tls_link_write(&memory.request, data, length);
}

bool pet_tls_flush(void) { return pet_tls_link_flush(&memory.request); }
int pet_tls_read(void *data, size_t length) { return pet_tls_link_read(&memory.request, data, length); }
int pet_tls_error(void) { return request_initialized ? memory.request.error : 0; }
void pet_tls_close(void)
{
    if (request_initialized) pet_tls_link_close(&memory.request);
}

bool pet_tls_probe(void)
{
    static const char request[] = "GET /v1/models HTTP/1.1\r\nHost: " PET_TLS_HOST
                                  "\r\nConnection: close\r\n\r\n";
    char line[12];
    unsigned used = 0;
    rt_tick_t start = rt_tick_get();
    if (pet_tls_connect(NULL) && pet_tls_write(request, sizeof(request) - 1) && pet_tls_flush())
    {
        while (used < sizeof(line))
        {
            int n = pet_tls_read(line + used, sizeof(line) - used);
            if (n <= 0) break;
            used += n;
        }
    }
    pet_tls_close();
    if (used != sizeof(line) || memcmp(line, "HTTP/1.", 7) != 0)
    {
        rt_kprintf("[direct] HTTPS probe failed tls=%d\n", pet_tls_error());
        return false;
    }
    rt_kprintf("[direct] HTTPS certificate verified, HTTP %c%c%c in %lu ms\n",
               line[9], line[10], line[11],
               (unsigned long)((rt_tick_get() - start) * 1000 / RT_TICK_PER_SECOND));
    return true;
}
