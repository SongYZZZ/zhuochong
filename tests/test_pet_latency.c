#include "pet_tts_ws.h"
#include "pet_voice_trim.h"
#include "pet_voice_buffers.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

struct PetTlsLink { unsigned tag; };
static PetTlsLink link;
static const uint8_t *input;
static size_t length, cursor;
static unsigned polls;
static uint8_t sent[4096];
static size_t sent_length;
static bool opened, closed;

static void wire(const void *bytes, size_t size)
{
    input = bytes;
    length = size;
    cursor = polls = 0;
}

bool pet_tls_random(void *out, size_t size)
{
    static const uint8_t sample_mask[] = {0x37, 0xfa, 0x21, 0x3d};
    if (size == 16) memcpy(out, "the sample nonce", 16);
    else
    {
        assert(size == sizeof(sample_mask));
        memcpy(out, sample_mask, sizeof(sample_mask));
    }
    return true;
}

PetTlsLink *pet_tls_speech_connect(bool (*interrupted)(void))
{
    assert(!interrupted());
    sent_length = 0;
    opened = closed = false;
    return &link;
}

void pet_tls_link_opened(PetTlsLink *socket)
{
    assert(socket == &link);
    opened = true;
}

void pet_tls_link_close(PetTlsLink *socket)
{
    assert(socket == &link);
    closed = true;
}

int pet_tls_link_error(const PetTlsLink *socket)
{
    assert(socket == &link);
    return 0;
}

bool pet_tls_link_flush(PetTlsLink *socket) { return socket == &link; }

bool pet_tls_link_write(PetTlsLink *socket, const void *data, size_t size)
{
    assert(socket == &link && size < sizeof(sent) - sent_length);
    memcpy(sent + sent_length, data, size);
    sent_length += size;
    sent[sent_length] = 0;
    return true;
}

int pet_tls_link_read(PetTlsLink *socket, void *out, size_t room)
{
    assert(socket == &link);
    size_t size = length - cursor;
    if (size > room) size = room;
    memcpy(out, input + cursor, size);
    cursor += size;
    return (int)size;
}

int pet_tls_link_read_now(PetTlsLink *socket, void *out, size_t room)
{
    if (++polls % 3 == 0) return 0;
    return pet_tls_link_read(socket, out, room < 3 ? room : 3);
}

static bool stay(void) { return false; }

static void expect_frame(unsigned opcode, const void *payload, size_t length_expected)
{
    assert(sent_length >= 6 && sent[0] == (0x80u | opcode));
    assert(sent[1] & 0x80);
    size_t count = sent[1] & 127u;
    unsigned header = 2;
    if (count == 126)
    {
        count = (unsigned)sent[2] << 8 | sent[3];
        header = 4;
    }
    assert(count == length_expected && sent_length == header + 4 + count);
    for (size_t i = 0; i < count; ++i)
        assert((sent[header + 4 + i] ^ sent[header + (i & 3u)]) == ((const uint8_t *)payload)[i]);
    sent_length = 0;
}

static void test_websocket(void)
{
    const char upgrade[] = "HTTP/1.1 101 Switching Protocols\r\n"
                           "uPgRaDe: websocket\r\nConnection: keep-alive, Upgrade\r\n"
                           "Sec-WebSocket-Accept: s3pPLMBiTxaQ9kYGzzhZRbK+xOo=\r\n\r\n";
    PetTtsWs ws;
    wire(upgrade, strlen(upgrade));
    assert(pet_tts_ws_open(&ws, "fake-test-key", stay) && opened && !closed);
    assert(strstr((const char *)sent, "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"));
    sent_length = 0;

    const char line[] = "\xe7\x8e\xa9\"\\\n";
    const char escaped[] = "{\"event\":\"text\",\"text\":\"\xe7\x8e\xa9\\\"\\\\\\u000a\"}";
    assert(pet_tts_ws_text(&ws, line, sizeof(line) - 1));
    expect_frame(1, escaped, sizeof(escaped) - 1);
    char large[170], json[224];
    memset(large, 'x', sizeof(large) - 1);
    large[sizeof(large) - 1] = 0;
    snprintf(json, sizeof(json), "{\"event\":\"text\",\"text\":\"%s\"}", large);
    assert(pet_tts_ws_text(&ws, large, strlen(large)));
    expect_frame(1, json, strlen(json));
    assert(pet_tts_ws_finish(&ws));
    expect_frame(1, "{\"event\":\"finish_text\"}", 23);

    const uint8_t stream[] = {
        0x02, 3, 1, 2, 3, 0x89, 1, 99, 0x80, 3, 4, 5, 6,
        0x01, 2, '{', '"', 0x80, 5, 'o', 'k', '"', '}', ' '
    };
    uint8_t result[6], data[5];
    wire(stream, sizeof(stream));
    size_t used = 0;
    bool event = false;
    for (unsigned i = 0; i < 40 && !event; ++i)
    {
        int n = pet_tts_ws_read(&ws, data, sizeof(data));
        assert(n != PET_TTS_WS_ERROR);
        if (n > 0)
        {
            assert((size_t)n <= sizeof(result) - used);
            memcpy(result + used, data, (size_t)n);
            used += (size_t)n;
        }
        else if (n == PET_TTS_WS_EVENT) event = true;
    }
    const uint8_t pcm[] = {1, 2, 3, 4, 5, 6};
    assert(event && strcmp(ws.event, "{\"ok\"} ") == 0);
    assert(used == sizeof(result) && memcmp(result, pcm, sizeof(pcm)) == 0);
    expect_frame(10, "c", 1);

    uint8_t bad_frame[] = {0x82, 0x82, 0, 0, 0, 0, 4, 8};
    wire(bad_frame, sizeof(bad_frame));
    assert(pet_tts_ws_read(&ws, data, sizeof(data)) == PET_TTS_WS_ERROR);
    pet_tts_ws_close(&ws);
    assert(closed);

    char reject[sizeof(upgrade)];
    memcpy(reject, upgrade, sizeof(reject));
    *strstr(reject, "s3pPL") = 'x';
    wire(reject, strlen(reject));
    assert(!pet_tts_ws_open(&ws, "fake-test-key", stay) && !opened && closed);
}

static void test_voice_buffers(void)
{
    PetVoiceBuffers buffers;
    assert(sizeof(buffers) == PET_VOICE_PCM_BYTES && sizeof(buffers) == 27392);
    assert(sizeof(buffers) <= INT16_MAX);
    buffers.preparing.json[0] = 'a';
    buffers.preparing.arena[0] = 42;
    assert(buffers.pcm[PET_VOICE_AUDIO_AREA] == 'a');
    assert(buffers.pcm[PET_VOICE_AUDIO_AREA + PET_VOICE_JSON_BYTES] == 42);
}

static void intervals(PetVoiceTrim *trim, unsigned count, int magnitude)
{
    int16_t frame[PET_VOICE_FRAME_SAMPLES];
    for (unsigned i = 0; i < PET_VOICE_FRAME_SAMPLES; ++i)
        frame[i] = (int16_t)(180 + ((i & 1u) ? magnitude : -magnitude));
    for (unsigned i = 0; i < count; ++i) pet_voice_trim_add(trim, frame);
}

static void test_trim(void)
{
    PetVoiceTrim trim = {0};
    intervals(&trim, 40, 10);
    intervals(&trim, 8, 27);
    intervals(&trim, 18, 400);
    intervals(&trim, 25, 10);
    intervals(&trim, 10, 164);
    intervals(&trim, 36, 10);
    PetVoiceSlice slice = pet_voice_trim_slice(&trim);
    assert(slice.offset == (40 - 12) * PET_VOICE_FRAME_BYTES);
    assert(slice.length == (8 + 18 + 25 + 10 + 24) * PET_VOICE_FRAME_BYTES);
    assert(slice.offset % 64 == 0 && slice.length % 64 == 0);

    PetVoiceTrim quiet = {0}, near = {0};
    intervals(&quiet, 30, 10);
    intervals(&quiet, 2, 164); /* A click. */
    intervals(&quiet, 30, 10);
    slice = pet_voice_trim_slice(&quiet);
    assert(!slice.offset && slice.length == 62 * PET_VOICE_FRAME_BYTES);

    intervals(&near, 3, 10);
    intervals(&near, 9, 150);
    intervals(&near, 4, 10);
    slice = pet_voice_trim_slice(&near);
    assert(!slice.offset && slice.length == 16 * PET_VOICE_FRAME_BYTES);
}

int main(void)
{
    test_websocket();
    test_voice_buffers();
    test_trim();
    puts("PASS TLS WebSocket upgrade, frame masking and fragmentation, shared PCM workspace, and recording edge trim");
    return 0;
}
