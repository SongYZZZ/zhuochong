#include "pet_cloud.h"
#include "pet_http.h"
#include "pet_tls.h"
#include "pet_tts_ws.h"
#include "pet_voice_store.h"
#include "pet_voice_buffers.h"
#include "nailong.h"

#include <cJSON.h>
#include <rtthread.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

enum {
    HISTORY = 2, AUDIO_BLOCK = 640, MAX_AUDIO = 100 * 48000,
    SPEECH_TIMEOUT_MS = 10000
};

/* The answer and history stay live during playback. */
typedef struct {
    char question[256], answer[352];
} ChatTurn;

typedef struct {
    char question[680], answer[900];
    ChatTurn recent[HISTORY];
    unsigned body_length, used;
} CloudMemory;

static CloudMemory cloud __attribute__((section(".voice_buffers"), aligned(8)));
static uint8_t *json_arena;
static size_t json_capacity;
static bool connection_open;
static rt_tick_t last_response;
static unsigned conversation_character = PET_CHARACTER_COUNT;

static void *json_alloc(size_t size)
{
    size_t aligned = (cloud.used + 7u) & ~7u;
    if (aligned > json_capacity || size > json_capacity - aligned) return NULL;
    cloud.used = (unsigned)(aligned + size);
    return json_arena + aligned;
}

static void json_free(void *pointer) { (void)pointer; }

static bool append(const char *str, size_t length)
{
    if (length >= sizeof(pet_voice_buffers.preparing.json) - cloud.body_length) return false;
    memcpy(pet_voice_buffers.preparing.json + cloud.body_length, str, length);
    cloud.body_length += length;
    pet_voice_buffers.preparing.json[cloud.body_length] = 0;
    return true;
}

static bool literal(const char *str) { return append(str, strlen(str)); }

static bool json_string(const char *text)
{
    if (!literal("\"")) return false;
    for (const unsigned char *p = (const unsigned char *)text; *p; ++p)
    {
        if (*p == '"' || *p == '\\')
        {
            const char escape[] = {'\\', (char)*p};
            if (!append(escape, sizeof(escape))) return false;
        }
        else if (*p < 32)
        {
            static const char hex[] = "0123456789abcdef";
            const char escape[] = {'\\', 'u', '0', '0', hex[*p >> 4], hex[*p & 15]};
            if (!append(escape, sizeof(escape))) return false;
        }
        else if (!append((const char *)p, 1)) return false;
    }
    return literal("\"");
}

static bool add_message(const char *role, const char *content)
{
    return literal("{\"role\":") && json_string(role) && literal(",\"content\":") &&
           json_string(content) && literal("}");
}

static void copy_trimmed(char *out, size_t capacity, const char *text)
{
    while (*text && (unsigned char)*text <= ' ') ++text;
    size_t length = strlen(text);
    while (length && (unsigned char)text[length - 1] <= ' ') --length;
    if (length >= capacity)
    {
        length = capacity - 1;
        while (length && ((uint8_t)text[length] & 0xc0) == 0x80) --length;
    }
    memcpy(out, text, length);
    out[length] = 0;
}

void pet_cloud_reset_history(void)
{
    memset(cloud.recent, 0, sizeof(cloud.recent));
    conversation_character = PET_CHARACTER_COUNT;
}

void pet_cloud_disconnect(void)
{
    if (connection_open) pet_tls_close();
    connection_open = false;
}

void pet_cloud_expire(void)
{
    if (connection_open && rt_tick_get() - last_response >= rt_tick_from_millisecond(18000))
        pet_cloud_disconnect();
}

static bool connect(bool (*interrupted)(void))
{
    if (connection_open && !pet_tls_alive()) pet_cloud_disconnect();
    if (connection_open) return true;
    connection_open = pet_tls_connect(interrupted);
    return connection_open;
}

static void use_full_records(void)
{
    pet_cloud_disconnect();
    pet_tls_use_full_records();
    rt_kprintf("[direct] falling back to full TLS records\n");
}

bool pet_cloud_warm(bool (*interrupted)(void))
{
    bool ok = connect(interrupted) && pet_tls_flush();
    if (!ok && !interrupted() && pet_tls_record_limit_error())
    {
        use_full_records();
        ok = connect(interrupted) && pet_tls_flush();
    }
    if (ok)
    {
        last_response = rt_tick_get();
        return true;
    }
    pet_cloud_disconnect();
    return false;
}

static bool read_headers(const char *stage)
{
    if (!pet_tls_flush() || !pet_http_response())
    {
        rt_kprintf("[direct] %s transport error tls=%d\n", stage, pet_tls_error());
        return false;
    }
    unsigned status = pet_http_status();
    if (status == 200) return true;
    rt_kprintf("[direct] %s HTTP %u\n", stage, status);
    return false;
}

static bool read_json(void)
{
    unsigned length = 0;
    while (length < sizeof(pet_voice_buffers.preparing.json) - 1)
    {
        int n = pet_http_read(pet_voice_buffers.preparing.json + length, sizeof(pet_voice_buffers.preparing.json) - 1 - length);
        if (n < 0) return false;
        if (!n)
        {
            pet_voice_buffers.preparing.json[length] = 0;
            if (!pet_http_keepalive()) pet_cloud_disconnect();
            return true;
        }
        length += (unsigned)n;
    }
    return false;
}

static bool check_models(const char *key, bool (*interrupted)(void))
{
    bool ok = connect(interrupted) &&
              pet_http_request("GET", "/v1/models", key, "application/json", 0) &&
              read_headers("API");
    if (ok)
    {
        char bytes[256];
        int n;
        do { n = pet_http_read(bytes, sizeof(bytes)); } while (n > 0 && !interrupted());
        ok = n == 0;
    }
    if (!ok) rt_kprintf("[direct] API unavailable tls=%d\n", pet_tls_error());
    if (ok && pet_http_keepalive()) last_response = rt_tick_get();
    else pet_cloud_disconnect();
    return ok;
}

bool pet_cloud_ready(const char *key, bool (*interrupted)(void))
{
    if (check_models(key, interrupted)) return true;
    if (interrupted() || !pet_tls_record_limit_error()) return false;
    use_full_records();
    return check_models(key, interrupted);
}

static cJSON *parse_json_in(const char *text, uint8_t *arena, size_t capacity)
{
    cJSON_Hooks hooks = {json_alloc, json_free};
    cloud.used = 0;
    json_arena = arena;
    json_capacity = capacity;
    cJSON_InitHooks(&hooks);
    return cJSON_ParseWithLengthOpts(text, strlen(text) + 1, NULL, 1);
}

static cJSON *parse_json(const char *text)
{
    return parse_json_in(text, pet_voice_buffers.preparing.arena, PET_VOICE_PARSE_BYTES);
}

static void release_json(cJSON *root)
{
    cJSON_Delete(root);
    cJSON_InitHooks(NULL);
    json_arena = NULL;
    json_capacity = 0;
}

static bool extract_transcript(char *out, size_t capacity)
{
    cJSON *root = parse_json(pet_voice_buffers.preparing.json);
    const cJSON *value = cJSON_GetObjectItemCaseSensitive(root, "text");
    out[0] = 0;
    if (cJSON_IsString(value)) copy_trimmed(out, capacity, value->valuestring);
    release_json(root);
    return out[0] != 0;
}

static void le32(uint8_t *p, unsigned value)
{
    for (unsigned i = 0; i < 4; ++i) p[i] = (uint8_t)(value >> (i * 8));
}

static bool transcribe(const char *key, unsigned recording_offset, unsigned length,
                       bool (*interrupted)(void))
{
    static const char type[] = "multipart/form-data; boundary=SparkLifeAudioF407";
    static const char part[] = "--SparkLifeAudioF407\r\nContent-Disposition: form-data; "
                               "name=\"file\"; filename=\"speech.wav\"\r\nContent-Type: audio/wav\r\n\r\n";
    static const char end[] = "\r\n--SparkLifeAudioF407--\r\n";
    uint8_t wave[44] = {
        'R','I','F','F',0,0,0,0,'W','A','V','E','f','m','t',' ',
        16,0,0,0,1,0,1,0,0x80,0x3e,0,0,0x00,0x7d,0,0,2,0,16,0,'d','a','t','a'
    };
    le32(wave + 4, length + 36);
    le32(wave + 40, length);
    size_t size = sizeof(part) - 1 + sizeof(wave) + length + sizeof(end) - 1;
    rt_tick_t begin = rt_tick_get();
    if (!connect(interrupted) || !pet_http_request("POST", "/v1/tools/asr", key, type, size) ||
        !pet_tls_write(part, sizeof(part) - 1) || !pet_tls_write(wave, sizeof(wave))) return false;
    rt_tick_t transfer = rt_tick_get();
    uint8_t audio[1024];
    for (unsigned offset = 0; offset < length; )
    {
        unsigned count = length - offset < sizeof(audio) ? length - offset : sizeof(audio);
        if (interrupted() || !pet_voice_spool_read(audio, recording_offset + offset, count) ||
            !pet_tls_write(audio, count)) return false;
        offset += count;
    }
    if (!pet_tls_write(end, sizeof(end) - 1) || !pet_tls_flush()) return false;
    rt_kprintf("[direct] uploaded %u bytes, request=%lu ms, transfer=%lu ms\n", length,
               (unsigned long)((transfer - begin) * 1000 / RT_TICK_PER_SECOND),
               (unsigned long)((rt_tick_get() - transfer) * 1000 / RT_TICK_PER_SECOND));
    if (!read_headers("ASR") || !read_json()) return false;
    if (extract_transcript(cloud.question, sizeof(cloud.question))) return true;
    rt_kprintf("[direct] ASR returned no usable transcript\n");
    return false;
}

static void local_time(char *text, size_t capacity)
{
    uint64_t utc = pet_tls_utc_seconds();
    if (!utc) return;
    time_t seconds = (time_t)(utc + 8 * 3600);
    struct tm local;
    if (!gmtime_r(&seconds, &local)) return;
    static const char *const days[] = {"日", "一", "二", "三", "四", "五", "六"};
    snprintf(text, capacity, "北京时间 %04d 年 %d 月 %d 日，星期%s，%02d:%02d",
             local.tm_year + 1900, local.tm_mon + 1, local.tm_mday,
             days[local.tm_wday], local.tm_hour, local.tm_min);
}

static bool chat_body(const PetCloudSensors *s, bool history)
{
    char info[640];
    char time_text[92] = "本地时间待同步";
    local_time(time_text, sizeof(time_text));
    int temperature = s->temperature < 0 ? -s->temperature : s->temperature;
    char climate[112] = "温湿度无有效读数";
    char light[72] = "光照无有效读数";
    if (s->health & 4)
        snprintf(climate, sizeof(climate), "温度%s%d.%d摄氏度，湿度%d.%d%%",
                 s->temperature < 0 ? "-" : "", temperature / 10, temperature % 10,
                 s->humidity / 10, s->humidity % 10);
    if (s->health & 2)
        snprintf(light, sizeof(light), "光照%lu.%lu勒克斯", (unsigned long)(s->light / 10),
                 (unsigned long)(s->light % 10));
    snprintf(info, sizeof(info),
             "你是星火桌宠%s，一个通用中文语音助手。直接回答用户当前的问题。"
             "用自然口语先说结论。日常问题默认一到两句话，约四十到六十个汉字，只补最必要的理由。"
             "复杂问题或用户明确希望详细讲时，讲清必要的步骤和细节。"
             "参考信息只在相关时使用。当前设备时间是%s。"
             "设备周围实测为%s，%s。实测只代表设备所在位置。"
             "需要查证近期的外部事实时可以联网。",
             s->character == PET_NAILONG ? "奶蛙" : "小龙", time_text, climate, light);
    cloud.body_length = 0;
    if (!literal("{\"model\":\"deepseek-flash\",\"reasoning_effort\":\"low\","
                 "\"tools\":[{\"type\":\"deepseek_web_search\"}],\"max_tokens\":960,"
                 "\"stream\":true,\"stream_options\":{\"include_usage\":true},\"messages\":[") ||
        !add_message("system", info)) return false;
    if (history)
        for (unsigned i = 0; i < HISTORY; ++i)
        {
            const ChatTurn *turn = &cloud.recent[i];
            if (turn->question[0] &&
                (!literal(",") || !add_message("user", turn->question) ||
                 !literal(",") || !add_message("assistant", turn->answer))) return false;
        }
    return literal(",") && add_message("user", cloud.question) && literal("]}");
}

static bool send_json(const char *path, const char *key, bool (*interrupted)(void))
{
    return connect(interrupted) &&
           pet_http_request("POST", path, key, "application/json", cloud.body_length) &&
           pet_tls_write(pet_voice_buffers.preparing.json, cloud.body_length) && pet_tls_flush();
}

static unsigned milliseconds_since(rt_tick_t start)
{
    return (rt_tick_get() - start) * 1000 / RT_TICK_PER_SECOND;
}

typedef struct {
    unsigned samples, length, incoming;
    int low;
    int16_t group[3];
    uint8_t bytes[AUDIO_BLOCK];
} Resampler;

static bool put_sample(Resampler *r, int sample, bool (*play)(const uint8_t *, unsigned))
{
    r->bytes[r->length++] = (uint8_t)sample;
    r->bytes[r->length++] = (uint8_t)((uint16_t)sample >> 8);
    if (r->length < sizeof(r->bytes)) return true;
    r->length = 0;
    return play(r->bytes, sizeof(r->bytes));
}

static bool resample_pcm(Resampler *r, const uint8_t *input, unsigned count,
                         bool (*play)(const uint8_t *, unsigned))
{
    r->incoming += count;
    if (r->incoming > MAX_AUDIO) return false;
    for (unsigned i = 0; i < count; ++i)
    {
        if (r->low < 0) { r->low = input[i]; continue; }
        r->group[r->samples++] = (int16_t)(r->low | (unsigned)input[i] << 8);
        r->low = -1;
        if (r->samples != 3) continue;
        int a = r->group[0], b = r->group[1], c = r->group[2];
        if (!put_sample(r, (2 * a + b) / 3, play) ||
            !put_sample(r, (b + 2 * c) / 3, play)) return false;
        r->samples = 0;
    }
    return true;
}

static bool finish_pcm(Resampler *r, bool (*play)(const uint8_t *, unsigned))
{
    if (r->low >= 0 || !r->incoming) return false;
    if (r->samples)
    {
        int sample = r->group[0];
        if (r->samples == 2) sample = (2 * sample + r->group[1]) / 3;
        if (!put_sample(r, sample, play)) return false;
        if (r->samples == 2 && !put_sample(r, r->group[1], play)) return false;
    }
    return !r->length || play(r->bytes, r->length);
}

static PetTtsWs speech_ws __attribute__((section(".voice_buffers"), aligned(8)));
static bool speech_prepared;
static rt_tick_t speech_prepared_at;

void pet_cloud_discard_speech(void)
{
    if (!speech_prepared) return;
    pet_tts_ws_close(&speech_ws);
    speech_prepared = false;
}

void pet_cloud_prepare_speech(const char *key, bool (*record_finished)(void),
                              bool (*interrupted)(void))
{
    pet_cloud_discard_speech();
    if (record_finished() || !pet_tts_ws_open(&speech_ws, key, record_finished)) return;
    pet_tls_link_set_cancel(speech_ws.link, interrupted);
    speech_prepared_at = rt_tick_get();
    speech_prepared = true;
}

static bool speech_event(const char *message, bool *finished)
{
    /* The chat parser's arena now belongs to the speaker ring. */
    union { uint64_t alignment; uint8_t bytes[768]; } arena;
    cJSON *event = parse_json_in(message, arena.bytes, sizeof(arena.bytes));
    const cJSON *kind = cJSON_GetObjectItemCaseSensitive(event, "event");
    const cJSON *code = cJSON_GetObjectItemCaseSensitive(event, "code");
    *finished = cJSON_IsString(kind) && strcmp(kind->valuestring, "finish") == 0;
    bool ok = event && (!*finished ||
                       (cJSON_IsString(code) && strcmp(code->valuestring, "success") == 0));
    release_json(event);
    return ok;
}

static bool stream_websocket(bool (*interrupted)(void), bool (*play)(const uint8_t *, unsigned),
                             rt_tick_t start)
{
    if (!pet_tts_ws_text(&speech_ws, cloud.answer, strlen(cloud.answer)) ||
        !pet_tts_ws_finish(&speech_ws)) return false;

    Resampler pcm = {.low = -1};
    uint8_t bytes[768];
    rt_tick_t progress = rt_tick_get();
    while (!interrupted())
    {
        int count = pet_tts_ws_read(&speech_ws, bytes, sizeof(bytes));
        if (count == 0)
        {
            if (milliseconds_since(progress) >= SPEECH_TIMEOUT_MS) return false;
            rt_thread_mdelay(5);
            continue;
        }
        if (count == PET_TTS_WS_EVENT)
        {
            bool finished;
            if (!speech_event(speech_ws.event, &finished)) return false;
            if (finished) return finish_pcm(&pcm, play);
        }
        else
        {
            if (count < 0) return false;
            if (!pcm.incoming)
                rt_kprintf("[direct] first streamed PCM after %u ms\n", milliseconds_since(start));
            if (!resample_pcm(&pcm, bytes, (unsigned)count, play)) return false;
        }
        progress = rt_tick_get();
    }
    return false;
}

typedef struct {
    unsigned length, searches;
    bool done, full;
} ChatAnswer;

static bool chat_event(const char *line, ChatAnswer *answer)
{
    if (strncmp(line, "data:", 5) != 0) return true;
    const char *payload = line + 5;
    if (*payload == ' ') ++payload;
    if (strcmp(payload, "[DONE]") == 0)
    {
        answer->done = true;
        return true;
    }
    cJSON *event = parse_json(payload);
    /* Bulky search-result events may not fit in the parser arena. */
    if (!event)
    {
        release_json(NULL);
        return true;
    }
    const cJSON *choices = cJSON_GetObjectItemCaseSensitive(event, "choices");
    const cJSON *choice = cJSON_GetArrayItem(choices, 0);
    const cJSON *delta = cJSON_GetObjectItemCaseSensitive(choice, "delta");
    const cJSON *content = cJSON_GetObjectItemCaseSensitive(delta, "content");
    const cJSON *finish = cJSON_GetObjectItemCaseSensitive(choice, "finish_reason");
    const cJSON *usage = cJSON_GetObjectItemCaseSensitive(event, "usage");
    const cJSON *tools = cJSON_GetObjectItemCaseSensitive(usage, "server_tool_use");
    const cJSON *searches = cJSON_GetObjectItemCaseSensitive(tools, "tool_search");
    if (cJSON_IsNumber(searches) && searches->valueint > 0)
        answer->searches = (unsigned)searches->valueint;
    bool ok = !cJSON_GetObjectItemCaseSensitive(event, "error") &&
              !(cJSON_IsString(finish) && strcmp(finish->valuestring, "content_filter") == 0);
    if (cJSON_IsString(content) && !answer->full)
    {
        const char *text = content->valuestring;
        size_t size = strlen(text);
        if (size >= sizeof(cloud.answer) - answer->length)
        {
            size = sizeof(cloud.answer) - answer->length - 1;
            while (size && ((uint8_t)text[size] & 0xc0) == 0x80) --size;
            answer->full = true;
        }
        memcpy(cloud.answer + answer->length, text, size);
        answer->length += (unsigned)size;
        cloud.answer[answer->length] = 0;
    }
    release_json(event);
    return ok;
}

static bool read_chat(bool (*interrupted)(void), rt_tick_t start)
{
    ChatAnswer answer = {0};
    cloud.answer[0] = 0;
    unsigned length = 0;
    bool oversized = false, first_text = false;
    char block[512];
    rt_tick_t begin = rt_tick_get();
    for (;;)
    {
        if (interrupted() || rt_tick_get() - begin >= rt_tick_from_millisecond(40000)) return false;
        int n = pet_http_read(block, sizeof(block));
        if (n < 0) return false;
        if (n == 0) break;
        for (int i = 0; i < n; ++i)
        {
            if (block[i] == '\n')
            {
                if (!oversized && length)
                {
                    if (pet_voice_buffers.preparing.json[length - 1] == '\r') --length;
                    pet_voice_buffers.preparing.json[length] = 0;
                    if (!chat_event(pet_voice_buffers.preparing.json, &answer)) return false;
                }
                oversized = false;
                length = 0;
            }
            else if (length < sizeof(pet_voice_buffers.preparing.json) - 1) pet_voice_buffers.preparing.json[length++] = block[i];
            else oversized = true;
        }
        if (!first_text && answer.length)
        {
            rt_kprintf("[direct] first chat text after %u ms\n", milliseconds_since(start));
            first_text = true;
        }
    }
    if (!pet_http_keepalive()) pet_cloud_disconnect();
    /* Search metadata can make the final JSON event oversized. [DONE] still
       distinguishes a complete answer from an interrupted response. */
    if (!answer.done || !answer.length)
    {
        rt_kprintf("[direct] chat stream incomplete, done=%u, answer=%u bytes\n",
                   answer.done, answer.length);
        return false;
    }
    rt_kprintf("[direct] chat answer=%u bytes, searches=%u\n", answer.length, answer.searches);
    return true;
}

static bool ask(const char *key, const PetCloudSensors *sensors, bool history,
                bool (*interrupted)(void), rt_tick_t start)
{
    return chat_body(sensors, history) && send_json("/chat/completions", key, interrupted) &&
           read_headers("chat") && read_chat(interrupted, start);
}

bool pet_cloud_check(const char *key, const char *question, const PetCloudSensors *sensors,
                     bool (*interrupted)(void))
{
    copy_trimmed(cloud.question, sizeof(cloud.question), question);
    bool ok = ask(key, sensors, false, interrupted, rt_tick_get());
    if (ok) rt_kprintf("[direct] check answer: %s\n", cloud.answer);
    pet_cloud_disconnect();
    return ok;
}

static bool request_speech(const char *key, const char *text, bool (*interrupted)(void))
{
    cloud.body_length = 0;
    return literal("{\"voice_id\":\"stella\",\"format\":\"pcm\",\"text\":") &&
           json_string(text) && literal("}") && send_json("/v1/tools/tts", key, interrupted);
}

static bool stream_speech(bool (*interrupted)(void), bool (*play)(const uint8_t *, unsigned))
{
    if (!pet_http_audio()) return false;
    Resampler resample = {.low = -1};
    uint8_t input[768];
    while (!interrupted())
    {
        int n = pet_http_read(input, sizeof(input));
        if (n < 0) return false;
        if (!n) return finish_pcm(&resample, play);
        if (!resample_pcm(&resample, input, (unsigned)n, play)) return false;
    }
    return false;
}

static bool whole_speech(const char *key, bool (*interrupted)(void),
                         const PetCloudPlayback *playback)
{
    if (request_speech(key, cloud.answer, interrupted) && read_headers("TTS") &&
        stream_speech(interrupted, playback->write)) return true;
    if (interrupted() || !pet_tls_record_limit_error()) return false;
    use_full_records();
    return playback->reset() && request_speech(key, cloud.answer, interrupted) &&
           read_headers("TTS") && stream_speech(interrupted, playback->write);
}

static bool speak_reply(const char *key, bool (*interrupted)(void),
                        const PetCloudPlayback *playback, rt_tick_t start)
{
    if (speech_prepared && milliseconds_since(speech_prepared_at) >= 45000)
        pet_cloud_discard_speech();
    if (speech_prepared)
    {
        rt_kprintf("[direct] using one prepared speech stream\n");
        bool ok = stream_websocket(interrupted, playback->write, start);
        if (!ok && !interrupted())
            rt_kprintf("[direct] speech transport failed, tls=%d\n", pet_tls_link_error(speech_ws.link));
        pet_cloud_discard_speech();
        if (ok) return true;
        if (interrupted() || !playback->reset()) return false;
    }
    rt_kprintf("[direct] using one HTTP speech stream\n");
    return whole_speech(key, interrupted, playback);
}

bool pet_cloud_reply(const char *key, unsigned recording_offset, unsigned recording_bytes,
                     const PetCloudSensors *sensors, bool (*interrupted)(void),
                     const PetCloudPlayback *playback)
{
    const char *step = "ASR";
    rt_tick_t start = rt_tick_get();
    if (sensors->character != conversation_character)
    {
        pet_cloud_reset_history();
        conversation_character = sensors->character;
    }
    if (!transcribe(key, recording_offset, recording_bytes, interrupted))
    {
        if (interrupted() || !pet_tls_record_limit_error()) goto failed;
        pet_cloud_discard_speech();
        use_full_records();
        if (!transcribe(key, recording_offset, recording_bytes, interrupted)) goto failed;
    }
    pet_voice_spool_end();
    rt_kprintf("[direct] ASR OK after %u ms\n", milliseconds_since(start));
    step = "chat";
    if (!ask(key, sensors, true, interrupted, start))
    {
        if (interrupted() || !pet_tls_record_limit_error()) goto failed;
        pet_cloud_discard_speech();
        use_full_records();
        if (!playback->reset() || !ask(key, sensors, true, interrupted, start)) goto failed;
    }
    rt_kprintf("[direct] chat OK after %u ms\n", milliseconds_since(start));

    step = "TTS";
    if (!speak_reply(key, interrupted, playback, start)) goto failed;
    cloud.recent[0] = cloud.recent[1];
    copy_trimmed(cloud.recent[1].question, sizeof(cloud.recent[1].question), cloud.question);
    copy_trimmed(cloud.recent[1].answer, sizeof(cloud.recent[1].answer), cloud.answer);
    if (connection_open && pet_http_keepalive()) last_response = rt_tick_get();
    else pet_cloud_disconnect();
    rt_kprintf("[direct] synthesis complete after %u ms\n", milliseconds_since(start));
    return true;

failed:
    pet_cloud_discard_speech();
    if (!interrupted()) rt_kprintf("[direct] %s failed after %u ms, tls=%d\n",
                                  step, milliseconds_since(start), pet_tls_error());
    pet_cloud_disconnect();
    return false;
}
