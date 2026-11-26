#include "pet_tls.h"
#include <bearssl.h>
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

typedef struct {
    br_ssl_client_context client;
    br_x509_minimal_context certificates;
    br_sslio_context io;
    uint8_t records[BR_SSL_BUFSIZE_MONO];
} TlsMemory;

/* lwIP copies these bytes to and from its own ordinary-SRAM buffers. */
static TlsMemory memory __attribute__((section(".voice_buffers"), aligned(8)));
static int fd = -1;
static int error;
static bool raw_eof;
static bool configured;
static bool (*cancelled)(void);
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

static bool wait_socket(int socket_fd, bool writing, unsigned limit_ms)
{
    rt_tick_t begin = rt_tick_get();
    while ((!cancelled || !cancelled()) &&
           rt_tick_get() - begin < rt_tick_from_millisecond(limit_ms))
    {
        fd_set ready;
        FD_ZERO(&ready);
        FD_SET(socket_fd, &ready);
        struct timeval interval = {0, 200000};
        int count = lwip_select(socket_fd + 1, writing ? NULL : &ready,
                                writing ? &ready : NULL, NULL, &interval);
        if (count) return count > 0;
    }
    return false;
}

static uint64_t query_time(const char *host)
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
            wait_socket(socket_fd, false, 1600) &&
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

static uint64_t utc_now(void)
{
    rt_tick_t age = rt_tick_get() - sync_tick;
    if (!utc_base || age / RT_TICK_PER_SECOND >= 12 * 60 * 60)
    {
        uint64_t seconds = query_time("ntp.aliyun.com");
        if (!seconds) seconds = query_time("time.cloudflare.com");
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
    (void)context;
    if (!wait_socket(fd, false, 10000)) return -1;
    int count = lwip_recv(fd, data, length, 0);
    if (!count) raw_eof = true;
    return count > 0 ? count : -1;
}

static int write_record(void *context, const unsigned char *data, size_t length)
{
    (void)context;
    if (!wait_socket(fd, true, 8000)) return -1;
    int count = lwip_send(fd, data, length, 0);
    return count > 0 ? count : -1;
}

static void save_error(void)
{
    error = br_ssl_engine_last_error(&memory.client.eng);
    if (error == BR_ERR_OK) error = IO_FAILED;
}

bool pet_tls_connect(bool (*interrupted)(void))
{
    pet_tls_close();
    error = 0;
    raw_eof = false;
    cancelled = interrupted;
    uint64_t now = utc_now();
    if (!now) { error = NO_TIME; return false; }
    if (!cached_address.sin_port || rt_tick_get() - dns_tick >= rt_tick_from_millisecond(90000))
    {
        if (!resolve(PET_TLS_HOST, 443, &cached_address)) { error = NO_DNS; return false; }
        dns_tick = rt_tick_get();
    }
    fd = lwip_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (fd < 0) { error = NO_SOCKET; return false; }
    unsigned long nonblocking = 1;
    int one = 1;
    int connect_error = 0;
    socklen_t size = sizeof(connect_error);
    lwip_setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    if (lwip_ioctl(fd, FIONBIO, &nonblocking) != 0 ||
        (lwip_connect(fd, (const struct sockaddr *)&cached_address, sizeof(cached_address)) != 0 &&
         (!wait_socket(fd, true, 5000) ||
          lwip_getsockopt(fd, SOL_SOCKET, SO_ERROR, &connect_error, &size) != 0 || connect_error)))
    {
        error = TCP_FAILED;
        cached_address.sin_port = 0;
        pet_tls_close();
        return false;
    }
    if (!configured)
    {
        static const uint16_t suites[] = {
            BR_TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256,
            BR_TLS_ECDHE_RSA_WITH_AES_256_GCM_SHA384,
            BR_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256,
            BR_TLS_ECDHE_ECDSA_WITH_AES_256_GCM_SHA384,
        };
        br_ssl_client_init_full(&memory.client, &memory.certificates, &deepseek_ca, 1);
        br_ssl_engine_set_versions(&memory.client.eng, BR_TLS12, BR_TLS12);
        br_ssl_engine_set_suites(&memory.client.eng, suites, sizeof(suites) / sizeof(*suites));
        br_ssl_engine_add_flags(&memory.client.eng, BR_OPT_NO_RENEGOTIATION);
        br_ssl_engine_set_buffer(&memory.client.eng, memory.records, sizeof(memory.records), 0);
        configured = true;
    }
    unsigned char entropy[32];
    if (!pet_tls_random(entropy, sizeof(entropy)))
    {
        error = NO_RANDOM;
        pet_tls_close();
        return false;
    }
    br_ssl_engine_inject_entropy(&memory.client.eng, entropy, sizeof(entropy));
    memset(entropy, 0, sizeof(entropy));
    br_x509_minimal_set_time(&memory.certificates, now / 86400 + 719528, now % 86400);
    if (!br_ssl_client_reset(&memory.client, PET_TLS_HOST, 1))
    {
        save_error();
        pet_tls_close();
        return false;
    }
    br_sslio_init(&memory.io, &memory.client.eng, read_record, NULL, write_record, NULL);
    return true;
}

bool pet_tls_alive(void)
{
    if (fd < 0 || br_ssl_engine_current_state(&memory.client.eng) == BR_SSL_CLOSED) return false;
    fd_set ready;
    FD_ZERO(&ready);
    FD_SET(fd, &ready);
    struct timeval now = {0, 0};
    /* Requests are sequential. Data or EOF on an idle socket ends reuse. */
    return lwip_select(fd + 1, &ready, NULL, NULL, &now) == 0;
}

bool pet_tls_write(const void *data, size_t length)
{
    if (br_sslio_write_all(&memory.io, data, length) == 0) return true;
    save_error();
    return false;
}

bool pet_tls_flush(void)
{
    if (br_sslio_flush(&memory.io) == 0) return true;
    save_error();
    return false;
}

int pet_tls_read(void *data, size_t length)
{
    int count = br_sslio_read(&memory.io, data, length);
    if (count >= 0) return count;
    if (!raw_eof && br_ssl_engine_last_error(&memory.client.eng) == BR_ERR_OK) return 0;
    save_error();
    return -1;
}

int pet_tls_error(void) { return error; }

void pet_tls_close(void)
{
    if (fd >= 0) lwip_close(fd);
    fd = -1;
    cancelled = NULL;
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
        rt_kprintf("[direct] HTTPS probe failed tls=%d\n", error);
        return false;
    }
    rt_kprintf("[direct] HTTPS certificate verified, HTTP %c%c%c in %lu ms\n",
               line[9], line[10], line[11],
               (unsigned long)((rt_tick_get() - start) * 1000 / RT_TICK_PER_SECOND));
    return true;
}
