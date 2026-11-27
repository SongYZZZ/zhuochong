#include "pet_http.h"
#include "pet_tls.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* PCM can be several megabytes even when the text fits in the chat buffer. */
enum { LIMIT = 5u * 1024u * 1024u };

typedef struct {
    uint8_t bytes[1024];
    unsigned cursor, length, status, remaining, consumed;
    bool chunked, sized, connection_close, pcm, chunk_crlf, ended;
} Response;

#if defined(__GNUC__)
static Response response __attribute__((section(".voice_buffers"), aligned(8)));
#else
static Response response;
#endif

bool pet_http_request(const char *method, const char *path, const char *key,
                      const char *content_type, size_t length)
{
    char header[416];
    int n = snprintf(header, sizeof(header),
                     "%s %s HTTP/1.1\r\nHost: " PET_TLS_HOST
                     "\r\nAuthorization: Bearer %s\r\nAccept-Encoding: identity\r\n"
                     "Connection: keep-alive\r\nContent-Type: %s\r\nContent-Length: %lu\r\n\r\n",
                     method, path, key, content_type, (unsigned long)length);
    return n > 0 && (unsigned)n < sizeof(header) && pet_tls_write(header, (size_t)n);
}

static int refill(void)
{
    if (response.cursor == response.length)
    {
        int count = pet_tls_read(response.bytes, sizeof(response.bytes));
        if (count <= 0) return count;
        response.length = (unsigned)count;
        response.cursor = 0;
    }
    return (int)(response.length - response.cursor);
}

static int raw_byte(void)
{
    return refill() > 0 ? response.bytes[response.cursor++] : -1;
}

static bool line(char *text, unsigned capacity)
{
    for (unsigned i = 0; i < capacity; ++i)
    {
        int byte = raw_byte();
        if (byte == '\r')
        {
            text[i] = 0;
            return raw_byte() == '\n';
        }
        if (byte <= 0 || byte == '\n') return false;
        text[i] = (char)byte;
    }
    return false;
}

static int lowercase(int ch)
{
    return ch >= 'A' && ch <= 'Z' ? ch + ('a' - 'A') : ch;
}

static bool iequal(const char *text, const char *lower)
{
    while (*lower && lowercase(*text) == *lower) { ++text; ++lower; }
    return !*text && !*lower;
}

static bool number(const char *str, unsigned base, unsigned *value)
{
    unsigned digits = 0, result = 0;
    while (*str && (base == 10 || *str != ';'))
    {
        int ch = lowercase(*str++);
        int digit = ch >= '0' && ch <= '9' ? ch - '0' : ch >= 'a' && ch <= 'f' ? ch - 'a' + 10 : -1;
        if (digit < 0 || (unsigned)digit >= base || result > (LIMIT - digit) / base)
            return false;
        result = result * base + (unsigned)digit;
        ++digits;
    }
    *value = result;
    return digits != 0;
}

bool pet_http_response(void)
{
    memset(&response, 0, sizeof(response));
    char text[512];
    if (!line(text, sizeof(text)) || strncmp(text, "HTTP/1.", 7) != 0 ||
        (text[7] != '0' && text[7] != '1') || text[8] != ' ')
        return false;
    for (unsigned i = 9; i <= 11; ++i)
    {
        if (text[i] < '0' || text[i] > '9') return false;
        response.status = response.status * 10 + (unsigned)(text[i] - '0');
    }
    response.connection_close = text[7] == '0';
    for (unsigned fields = 0; fields < 40; ++fields)
    {
        if (!line(text, sizeof(text))) return false;
        if (!text[0]) return !(response.sized && response.chunked);
        char *value = strchr(text, ':');
        if (!value) return false;
        *value++ = 0;
        while (*value == ' ' || *value == '\t') ++value;
        char *end = value + strlen(value);
        while (end > value && (end[-1] == ' ' || end[-1] == '\t')) *--end = 0;
        if (iequal(text, "content-length"))
        {
            unsigned length;
            if (!number(value, 10, &length) || (response.sized && response.remaining != length)) return false;
            response.sized = true;
            response.remaining = length;
        }
        else if (iequal(text, "transfer-encoding"))
        {
            if (response.chunked || !iequal(value, "chunked")) return false;
            response.chunked = true;
        }
        else if (iequal(text, "connection") && iequal(value, "close"))
            response.connection_close = true;
        else if (iequal(text, "content-encoding") && !iequal(value, "identity"))
            return false;
        else if (iequal(text, "content-type"))
        {
            end = strchr(value, ';');
            if (end) *end = 0;
            response.pcm = iequal(value, "audio/pcm") || iequal(value, "audio/x-pcm") ||
                           iequal(value, "audio/raw") || iequal(value, "application/octet-stream");
        }
    }
    return false;
}

unsigned pet_http_status(void) { return response.status; }
bool pet_http_keepalive(void)
{
    return !response.connection_close && (response.sized || response.chunked);
}
bool pet_http_audio(void) { return response.pcm; }

static int next_chunk(void)
{
    if (response.chunk_crlf && (raw_byte() != '\r' || raw_byte() != '\n')) return -1;
    char text[128];
    if (!line(text, sizeof(text)) || !number(text, 16, &response.remaining)) return -1;
    response.chunk_crlf = true;
    if (response.remaining) return 1;
    for (unsigned i = 0; i < 16; ++i)
    {
        if (!line(text, sizeof(text))) return -1;
        if (!text[0])
        {
            response.ended = true;
            return 0;
        }
    }
    return -1;
}

int pet_http_read(void *output, size_t length)
{
    if (!length || response.ended) return 0;
    if (!response.remaining)
    {
        if (response.chunked)
        {
            int next = next_chunk();
            if (next <= 0) return next;
        }
        else if (response.sized) return 0;
    }
    int available = refill();
    if (available <= 0) return response.chunked || response.sized ? -1 : available;
    if (length > (unsigned)available) length = (unsigned)available;
    if ((response.chunked || response.sized) && length > response.remaining)
        length = response.remaining;
    if (length > LIMIT - response.consumed) return -1;
    memcpy(output, response.bytes + response.cursor, length);
    const unsigned count = (unsigned)length;
    response.cursor += count;
    response.consumed += count;
    if (response.chunked || response.sized) response.remaining -= count;
    return (int)length;
}
