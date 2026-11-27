#include "pet_http.h"
#include "pet_tls.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static const char *input;
static size_t offset, input_length;
static unsigned reads;

static void response(const char *wire)
{
    input = wire;
    input_length = strlen(wire);
    offset = reads = 0;
}

int pet_tls_read(void *out, size_t capacity)
{
    size_t count = reads++ % 7 + 1;
    if (count > capacity) count = capacity;
    if (count > input_length - offset) count = input_length - offset;
    memcpy(out, input + offset, count);
    offset += count;
    return (int)count;
}

bool pet_tls_write(const void *data, size_t length)
{
    return length && strstr(data, "Host: " PET_TLS_HOST "\r\n") &&
           strstr(data, "Content-Length: 12\r\n\r\n");
}

int main(void)
{
    char body[16];
    unsigned used = 0;
    int n;
    assert(pet_http_request("POST", "/v1/tools/asr", "fake-test-key", "application/json", 12));

    response("HTTP/1.1 200 OK\r\nContent-Type: audio/pcm\r\n"
             "Transfer-Encoding: chunked\r\n\r\n"
             "3\r\nab\r\r\n4;demo=value\r\n\ncde\r\n0\r\nX-Test: yes\r\n\r\n");
    assert(pet_http_response());
    assert(pet_http_status() == 200 && pet_http_audio() && pet_http_keepalive());
    while ((n = pet_http_read(body + used, sizeof(body) - used)) > 0) used += (unsigned)n;
    assert(n == 0 && used == 7 && memcmp(body, "ab\r\ncde", used) == 0);
    assert(pet_http_read(body, sizeof(body)) == 0);

    response("HTTP/1.1 200 OK\r\nContent-Length: 4\r\nConnection: close\r\n\r\nOK");
    assert(pet_http_response() && !pet_http_keepalive());
    do { n = pet_http_read(body, sizeof(body)); } while (n > 0);
    assert(n < 0);

    response("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n1\r\na\r\n");
    assert(pet_http_response());
    assert(pet_http_read(body, sizeof(body)) == 1 && body[0] == 'a');
    assert(pet_http_read(body, sizeof(body)) < 0);

    response("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\nContent-Length: 5\r\n\r\n");
    assert(!pet_http_response());
    response("HTTP/1.1 200 OK\r\nContent-Type: audio/pcm\r\n"
             "Content-Length: 2640000\r\n\r\n");
    assert(pet_http_response() && pet_http_audio());

    puts("PASS HTTP fragmented and chunked audio, truncated body, conflicting headers");
    return 0;
}
