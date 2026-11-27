#include "pet_tts_ws.h"

#include <bearssl_hash.h>
#include <stdio.h>
#include <string.h>

enum {
    OP_CONTINUATION = 0, OP_TEXT = 1, OP_BINARY = 2,
    OP_CLOSE = 8, OP_PING = 9, OP_PONG = 10, WS_FIN = 0x80,
    MAX_FRAME = 2 * 1024 * 1024
};

static void base64(char *out, const uint8_t *data, unsigned length)
{
    static const char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    for (unsigned i = 0; i < length; i += 3)
    {
        unsigned bytes = length - i;
        unsigned value = (unsigned)data[i] << 16;
        if (bytes > 1) value |= (unsigned)data[i + 1] << 8;
        if (bytes > 2) value |= data[i + 2];
        *out++ = alphabet[value >> 18];
        *out++ = alphabet[(value >> 12) & 63];
        *out++ = bytes > 1 ? alphabet[(value >> 6) & 63] : '=';
        *out++ = bytes > 2 ? alphabet[value & 63] : '=';
    }
    *out = 0;
}

static bool match_name(const char *text, size_t length, const char *lower)
{
    if (length != strlen(lower)) return false;
    for (size_t i = 0; i < length; ++i)
    {
        int ch = text[i];
        if (ch >= 'A' && ch <= 'Z') ch += 'a' - 'A';
        if (ch != lower[i]) return false;
    }
    return true;
}

static bool has_token(const char *text, const char *lower)
{
    do {
        while (*text == ' ' || *text == '\t') ++text;
        const char *next = strchr(text, ',');
        const char *end = next ? next : text + strlen(text);
        while (end > text && (end[-1] == ' ' || end[-1] == '\t')) --end;
        if (match_name(text, (size_t)(end - text), lower)) return true;
        if (!next) return false;
        text = next + 1;
    } while (*text);
    return false;
}

static bool read_line(PetTlsLink *link, char *out, size_t capacity)
{
    for (size_t i = 0; i < capacity; ++i)
    {
        char byte;
        if (pet_tls_link_read(link, &byte, 1) != 1 || byte == 0 || byte == '\n') return false;
        if (byte == '\r')
        {
            out[i] = 0;
            return pet_tls_link_read(link, &byte, 1) == 1 && byte == '\n';
        }
        out[i] = byte;
    }
    return false;
}

static bool upgrade_response(PetTtsWs *ws, const char *accept)
{
    PetTlsLink *link = ws->link;
    char line[512];
    if (!read_line(link, line, sizeof(line))) return false;
    if (strncmp(line, "HTTP/1.1 ", 9) != 0 || strlen(line) < 12 ||
        (line[12] && line[12] != ' ')) return false;
    for (unsigned i = 9; i < 12; ++i)
    {
        if (line[i] < '0' || line[i] > '9') return false;
        ws->upgrade_status = ws->upgrade_status * 10 + (unsigned)(line[i] - '0');
    }
    if (ws->upgrade_status != 101) return false;
    bool upgraded = false, connection = false, accepted = false;
    for (unsigned fields = 0; fields < 32; ++fields)
    {
        if (!read_line(link, line, sizeof(line))) return false;
        if (!line[0]) return upgraded && connection && accepted;
        const char *colon = strchr(line, ':');
        if (!colon) return false;
        size_t name_length = (size_t)(colon - line);
        const char *value = colon + 1;
        while (*value == ' ' || *value == '\t') ++value;
        char *end = line + strlen(line);
        while (end > value && (end[-1] == ' ' || end[-1] == '\t')) *--end = 0;

        if (match_name(line, name_length, "upgrade")) upgraded = has_token(value, "websocket");
        else if (match_name(line, name_length, "connection")) connection = has_token(value, "upgrade");
        else if (match_name(line, name_length, "sec-websocket-accept"))
        {
            if (accepted || strcmp(value, accept) != 0) return false;
            accepted = true;
        }
        else if (match_name(line, name_length, "sec-websocket-extensions") ||
                 match_name(line, name_length, "sec-websocket-protocol"))
            return false;  /* The client did not offer extensions or subprotocols. */
    }
    return false;
}

static bool upgrade(PetTtsWs *ws, const char *key)
{
    PetTlsLink *link = ws->link;
    static const char guid[] = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
    uint8_t random[16], digest[20];
    char nonce[25], accept[29], request[416];
    if (!pet_tls_random(random, sizeof(random))) return false;
    base64(nonce, random, sizeof(random));
    br_sha1_context sha;
    br_sha1_init(&sha);
    br_sha1_update(&sha, nonce, sizeof(nonce) - 1);
    br_sha1_update(&sha, guid, sizeof(guid) - 1);
    br_sha1_out(&sha, digest);
    base64(accept, digest, sizeof(digest));

    int length = snprintf(request, sizeof(request),
                          "GET /v1/tools/tts?voice_id=stella&format=pcm HTTP/1.1\r\n"
                          "Host: " PET_TLS_HOST "\r\nAuthorization: Bearer %s\r\n"
                          "Connection: Upgrade\r\nUpgrade: websocket\r\n"
                          "Sec-WebSocket-Key: %s\r\nSec-WebSocket-Version: 13\r\n\r\n",
                          key, nonce);
    bool sent = length > 0 && (size_t)length < sizeof(request) &&
                pet_tls_link_write(link, request, (size_t)length) && pet_tls_link_flush(link);
    memset(request, 0, sizeof(request));
    return sent && upgrade_response(ws, accept);
}

bool pet_tts_ws_open(PetTtsWs *ws, const char *key, bool (*interrupted)(void))
{
    memset(ws, 0, sizeof(*ws));
    ws->link = pet_tls_speech_connect(interrupted);
    if (!ws->link) return false;
    if (!upgrade(ws, key))
    {
        ws->upgrade_error = pet_tls_link_error(ws->link);
        pet_tts_ws_close(ws);
        return false;
    }
    pet_tls_link_opened(ws->link);
    return true;
}

void pet_tts_ws_close(PetTtsWs *ws)
{
    if (ws->link) pet_tls_link_close(ws->link);
    ws->link = NULL;
}

typedef struct {
    PetTlsLink *link;
    unsigned offset;
    uint8_t mask[4];
} FrameWriter;

static bool send_header(FrameWriter *frame, PetTlsLink *link, unsigned opcode, size_t length)
{
    uint8_t header[8];
    if (length > 65535 || !pet_tls_random(frame->mask, sizeof(frame->mask))) return false;
    frame->link = link;
    frame->offset = 0;
    header[0] = (uint8_t)(WS_FIN | opcode);
    unsigned used = 2;
    if (length < 126) header[1] = (uint8_t)(0x80 | length);
    else
    {
        header[1] = 0x80 | 126;
        header[2] = (uint8_t)(length >> 8);
        header[3] = (uint8_t)length;
        used = 4;
    }
    memcpy(header + used, frame->mask, sizeof(frame->mask));
    return pet_tls_link_write(link, header, used + sizeof(frame->mask));
}

static bool masked_write(FrameWriter *frame, const void *data, size_t length)
{
    const uint8_t *input = data;
    uint8_t bytes[128];
    while (length)
    {
        size_t count = length < sizeof(bytes) ? length : sizeof(bytes);
        for (size_t i = 0; i < count; ++i)
            bytes[i] = input[i] ^ frame->mask[frame->offset++ & 3u];
        if (!pet_tls_link_write(frame->link, bytes, count)) return false;
        input += count;
        length -= count;
    }
    return true;
}

static bool send_frame(PetTtsWs *ws, unsigned opcode, const void *bytes, size_t length)
{
    FrameWriter frame;
    return send_header(&frame, ws->link, opcode, length) &&
           masked_write(&frame, bytes, length) && pet_tls_link_flush(ws->link);
}

static unsigned escape_size(uint8_t ch)
{
    if (ch < 32) return 6;
    return ch == '"' || ch == '\\' ? 2 : 1;
}

bool pet_tts_ws_text(PetTtsWs *ws, const char *text, size_t length)
{
    static const char prefix[] = "{\"event\":\"text\",\"text\":\"";
    static const char suffix[] = "\"}";
    static const char hex[] = "0123456789abcdef";
    if (!length || length > 4096) return false;
    size_t size = sizeof(prefix) + sizeof(suffix) - 2;
    for (size_t i = 0; i < length; ++i) size += escape_size((uint8_t)text[i]);

    FrameWriter frame;
    if (!send_header(&frame, ws->link, OP_TEXT, size) ||
        !masked_write(&frame, prefix, sizeof(prefix) - 1)) return false;

    char buffer[128];
    unsigned used = 0;
    for (size_t i = 0; i < length; ++i)
    {
        uint8_t ch = (uint8_t)text[i];
        unsigned escaped = escape_size(ch);
        if (used + escaped > sizeof(buffer))
        {
            if (!masked_write(&frame, buffer, used)) return false;
            used = 0;
        }
        if (escaped == 6)
        {
            const char control[] = {'\\','u','0','0',hex[ch >> 4],hex[ch & 15]};
            memcpy(buffer + used, control, sizeof(control));
            used += sizeof(control);
        }
        else
        {
            if (escaped == 2) buffer[used++] = '\\';
            buffer[used++] = (char)ch;
        }
    }
    return masked_write(&frame, buffer, used) && masked_write(&frame, suffix, sizeof(suffix) - 1) &&
           pet_tls_link_flush(ws->link);
}

bool pet_tts_ws_finish(PetTtsWs *ws)
{
    static const char text[] = "{\"event\":\"finish_text\"}";
    return send_frame(ws, OP_TEXT, text, sizeof(text) - 1);
}

static int frame_header(PetTtsWs *ws)
{
    unsigned needed = 2;
    for (;;)
    {
        if (ws->header_size >= 2)
        {
            unsigned marker = ws->header[1] & 127u;
            needed = marker == 127 ? 10 : marker == 126 ? 4 : 2;
            if (ws->header_size == needed) break;
        }
        int n = pet_tls_link_read_now(ws->link, ws->header + ws->header_size, needed - ws->header_size);
        if (n <= 0) return n;
        ws->header_size += (unsigned)n;
    }

    unsigned first = ws->header[0], size = ws->header[1], opcode = first & 15u;
    bool final = (first & WS_FIN) != 0;
    if ((first & 0x70) || (size & 0x80)) return PET_TTS_WS_ERROR;
    if (opcode >= OP_CLOSE && (!final || size > 125 || opcode > OP_PONG)) return PET_TTS_WS_ERROR;
    if (size >= 126)
    {
        unsigned minimum = size == 126 ? 126 : 65536;
        size = 0;
        for (unsigned i = 2; i < needed; ++i)
        {
            if (size > MAX_FRAME >> 8) return PET_TTS_WS_ERROR;
            size = (size << 8) | ws->header[i];
        }
        if (size < minimum || size > MAX_FRAME) return PET_TTS_WS_ERROR;
    }
    if (opcode == OP_CONTINUATION)
    {
        if (!ws->fragment) return PET_TTS_WS_ERROR;
        opcode = ws->fragment;
    }
    else if (opcode == OP_TEXT || opcode == OP_BINARY)
    {
        if (ws->fragment) return PET_TTS_WS_ERROR;
        ws->text_size = 0;
    }
    else if (opcode < OP_CLOSE) return PET_TTS_WS_ERROR;

    if (opcode < OP_CLOSE) ws->fragment = final ? 0 : (uint8_t)opcode;
    ws->frame = (uint8_t)(opcode | (final ? WS_FIN : 0));
    ws->header_size = 0;
    ws->frame_left = size;
    ws->control_size = 0;
    ws->frame_open = true;
    return 1;
}

int pet_tts_ws_read(PetTtsWs *ws, uint8_t *audio, unsigned capacity)
{
    /* Bound work when several tiny control messages arrive together. */
    for (unsigned progress = 0; progress < 12; ++progress)
    {
        if (!ws->frame_open)
        {
            int status = frame_header(ws);
            if (status <= 0) return status;
        }
        unsigned opcode = ws->frame & 15u;
        if (ws->frame_left)
        {
            uint8_t *data = audio;
            unsigned room = capacity;
            if (opcode == OP_TEXT)
            {
                data = (uint8_t *)ws->event + ws->text_size;
                room = sizeof(ws->event) - 1 - ws->text_size;
                if (ws->frame_left > room) return PET_TTS_WS_ERROR;
            }
            else if (opcode >= OP_CLOSE)
            {
                data = ws->control + ws->control_size;
                room = sizeof(ws->control) - ws->control_size;
            }
            if (room > ws->frame_left) room = ws->frame_left;
            if (!room) return PET_TTS_WS_ERROR;
            int n = pet_tls_link_read_now(ws->link, data, room);
            if (n <= 0) return n;
            ws->frame_left -= (unsigned)n;
            if (opcode == OP_BINARY) return n;
            if (opcode == OP_TEXT) ws->text_size += (unsigned)n;
            else ws->control_size += (unsigned)n;
            if (ws->frame_left) continue;
        }
        ws->frame_open = false;
        if (opcode == OP_TEXT && (ws->frame & WS_FIN))
        {
            ws->event[ws->text_size] = 0;
            return PET_TTS_WS_EVENT;
        }
        if (opcode == OP_CLOSE)
        {
            if (ws->control_size != 1) send_frame(ws, OP_CLOSE, ws->control, ws->control_size);
            return PET_TTS_WS_ERROR;  /* Closed before the synthesis finish event. */
        }
        if (opcode == OP_PING && !send_frame(ws, OP_PONG, ws->control, ws->control_size))
            return PET_TTS_WS_ERROR;
    }
    return 0;
}
