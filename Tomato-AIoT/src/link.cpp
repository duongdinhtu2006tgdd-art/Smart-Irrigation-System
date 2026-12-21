// The network task never accesses the relay, ADC, flow counter, or flash journal.
#include <Arduino.h>
#include <WiFi.h>
#include <esp_websocket_client.h>
#include <esp_timer.h>
#include <mbedtls/md.h>
#include <cJSON.h>
#include <atomic>
#include "board.h"
#include "link.h"

namespace Link {
namespace {
struct Packet {
    Snapshot s;
    Record oldest;
};
struct Rx {
    uint32_t epoch;
    char data[640];
};
struct Ack {
    Command command;
    char reason[24];
};
QueueHandle_t snapshots, requests, receipts, replies, received;
std::atomic<uint32_t> active(0), generation(0);
esp_websocket_client_handle_t ws = nullptr;
uint32_t link = 0, lastId = 0;
char challenge[33] = {};
Ms ticks() {
    return esp_timer_get_time() / 1000;
}
void onEvent(void *, esp_event_base_t, int32_t event, void *arg) {
    if (event == WEBSOCKET_EVENT_CONNECTED || event == WEBSOCKET_EVENT_DISCONNECTED ||
        event == WEBSOCKET_EVENT_CLOSED || event == WEBSOCKET_EVENT_ERROR) {
        Serial.printf("[LINK] WS event=%ld\n", (long)event);
        active.store(0);
        ++generation;
        return;
    }
    if (event != WEBSOCKET_EVENT_DATA)
        return;
    auto *e = (esp_websocket_event_data_t *)arg;
    Rx r;
    if (e->op_code != 1 || e->payload_offset || e->data_len != e->payload_len || e->data_len <= 0 ||
        size_t(e->data_len) >= sizeof r.data || memchr(e->data_ptr, 0, e->data_len))
        return;
    r.epoch = generation.load();
    memcpy(r.data, e->data_ptr, e->data_len);
    r.data[e->data_len] = 0;
    xQueueSend(received, &r, 0);
}
bool digest(const char *body, char out[65]) {
    unsigned char hash[32];
    mbedtls_md_context_t ctx;
    mbedtls_md_init(&ctx);
    bool ok =
        !mbedtls_md_setup(&ctx, mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), 1) &&
        !mbedtls_md_hmac_starts(&ctx, (const unsigned char *)DEVICE_SECRET, strlen(DEVICE_SECRET)) &&
        !mbedtls_md_hmac_update(&ctx, (const unsigned char *)challenge, strlen(challenge)) &&
        !mbedtls_md_hmac_update(&ctx, (const unsigned char *)body, strlen(body)) &&
        !mbedtls_md_hmac_finish(&ctx, hash);
    mbedtls_md_free(&ctx);
    if (ok)
        for (int i = 0; i < 32; i++)
            snprintf(out + 2 * i, 3, "%02x", hash[i]);
    return ok;
}
void send(cJSON *obj) {
    if (!obj)
        return;
    cJSON_AddNumberToObject(obj, "link", link);
    char *body = cJSON_PrintUnformatted(obj);
    cJSON_Delete(obj);
    char sig[65];
    if (body && digest(body, sig)) {
        auto envelope = cJSON_CreateObject();
        cJSON_AddStringToObject(envelope, "mac", sig);
        cJSON_AddStringToObject(envelope, "payload", body);
        char *raw = cJSON_PrintUnformatted(envelope);
        if (raw && active.load() == link)
            esp_websocket_client_send_text(ws, raw, strlen(raw), pdMS_TO_TICKS(350));
        cJSON_free(raw);
        cJSON_Delete(envelope);
    }
    cJSON_free(body);
}
const char *field(cJSON *p, const char *k) {
const auto v = cJSON_GetObjectItemCaseSensitive(p, k);
    return cJSON_IsString(v) ? v->valuestring : "";
}
void ingest(Rx &r) {
    if (r.epoch != generation.load())
        return;
    auto env = cJSON_ParseWithOpts(r.data, nullptr, 1);
    if (!env)
        return;
    if (!active.load()) {
        const char *ch = field(env, "challenge");
        if (strlen(ch) == 32 && strspn(ch, "0123456789abcdef") == 32) {
            strcpy(challenge, ch);
            link = esp_random() | 1;
            lastId = 0;
            active.store(link);
            if (r.epoch != generation.load())
                active.store(0);
        }
    } else {
        const char *payload = field(env, "payload"), *mac = field(env, "mac");
        char expected[65];
        if (strlen(mac) == 64 && digest(payload, expected)) {
            unsigned diff = 0;
            for (int i = 0; i < 64; ++i)
                diff |= expected[i] ^ mac[i];
            if (!diff) {
                auto o = cJSON_ParseWithOpts(payload, nullptr, 1);
                auto session = cJSON_GetObjectItemCaseSensitive(o, "link");
                if (cJSON_IsNumber(session) && session->valuedouble == link &&
                    !strcmp(field(o, "op"), "stored")) {
                    auto rev = cJSON_GetObjectItemCaseSensitive(o, "revision");
                    if (strlen(field(o, "id")) == 20 && cJSON_IsNumber(rev) && rev->valuedouble == 2) {
                        Receipt got;
                        strcpy(got.id, field(o, "id"));
                        got.revision = 2;
                        xQueueSend(receipts, &got, 0);
                    }
                } else {
                    Command cmd;
                    if (decodeCommand(payload, ticks(), link, lastId, cmd)) {
                        if (cmd.stop) {
                            xQueueReset(requests);
                            xQueueSendToFront(requests, &cmd, 0);
                        } else
                            xQueueSend(requests, &cmd, 0);
                    }
                }
                cJSON_Delete(o);
            }
        }
    }
    cJSON_Delete(env);
}
void num(cJSON *p, const char *k, double v, bool valid = true) {
    if (valid)
        cJSON_AddNumberToObject(p, k, v);
    else
        cJSON_AddNullToObject(p, k);
}
void str(cJSON *p, const char *k, const char *v) {
    cJSON_AddStringToObject(p, k, v);
}
void boolean(cJSON *p, const char *k, bool v) {
    cJSON_AddBoolToObject(p, k, v);
}
void environment(cJSON *o, const Air &a, const Vision &ai, Ms ref) {
    num(o, "temperature", a.t, a.valid);
    num(o, "rh", a.rh, a.valid);
    bool valid = ai.valid && ai.fresh(ref);
    boolean(o, "ai_valid", valid);
    num(o, "stage", ai.stage, valid);
    num(o, "green", ai.green, valid);
    num(o, "ripe", ai.ripe, valid);
    num(o, "ai_seq", ai.seq, ai.known);
    num(o, "ai_age_ms", ref - ai.at, ai.known && ref >= ai.at);
    const int n = ai.green + ai.ripe;
num(o, "ripe_pct", n > 0 ? 100.0 * ai.ripe / n : 0, valid && n > 0);
}
void status(const Snapshot &s) {
    auto o = cJSON_CreateObject();
    str(o, "type", "state");
    num(o, "ms", s.ms);
    str(o, "phase", name(s.phase));
    str(o, "mode", name(s.mode));
    str(o, "fault", name(s.fault));
    boolean(o, "storage", s.storage);
    const auto &r = s.current;
    const auto &in = s.in;
    num(o, "soil", in.soil.pct, in.soil.good(s.ms));
    num(o, "raw", in.soil.raw, in.soil.raw >= 0);
    num(o, "span", in.soil.span);
    num(o, "sample", in.soil.sample);
    environment(o, in.air, in.ai, s.ms);
    boolean(o, "relay", s.phase == Phase::RUN);
    boolean(o, "flow_confirmed", s.phase == Phase::RUN && r.pulses > 0);
    num(o, "lpm", s.lpm);
    num(o, "target_ml", r.target);
    num(o, "actual_ml", r.ml());
    num(o, "pulse_count", in.flow.count);
    num(o, "wait_s", s.wait);
    str(o, "run_id", r.id);
    str(o, "cmd", r.command);
    str(o, "reason", name(r.why));
    str(o, "source", !r.id[0] ? "" : r.manual ? "MANUAL" : "AUTO");
    num(o, "threshold", s.cfg.threshold);
    num(o, "dose_ml", s.cfg.dose);
    num(o, "limit_ml", s.cfg.limit);
    num(o, "offline_pending", s.unsent);
    num(o, "lost_records", s.lost);
    send(o);
}
void event(const Record &r, const Snapshot &s) {
    if (!r.revision)
        return;
    auto o = cJSON_CreateObject();
    str(o, "type", "run");
    str(o, "id", r.id);
    str(o, "cmd", r.command);
    num(o, "revision", r.revision);
    str(o, "source", r.manual ? "MANUAL" : "AUTO");
    str(o, "reason", name(r.why));
    num(o, "target_ml", r.target);
    num(o, "actual_ml", r.ml());
    num(o, "pulses", r.pulses);
    num(o, "k", r.k);
    boolean(o, "partial", r.partial);
    num(o, "start_ms", r.start);
    num(o, "duration_ms", r.stopped - r.start, r.stopped >= r.start);
    num(o, "age_ms", s.ms - r.start, s.boot == r.boot && s.ms >= r.start);
    num(o, "before", r.before, r.before >= 0);
    num(o, "after", r.after, r.after >= 0);
    num(o, "raw_before", r.rawBefore, r.rawBefore >= 0);
    num(o, "raw_after", r.rawAfter, r.rawAfter >= 0);
    environment(o, r.air, r.ai, r.start);
    send(o);
}
void worker(void *) {
    WiFi.persistent(false);
    WiFi.mode(WIFI_STA);
    WiFi.setSleep(false);
    WiFi.setAutoReconnect(true);
    WiFi.begin(WIFI_NAME, WIFI_PASSWORD);
    esp_websocket_client_config_t cfg = {};
    cfg.uri = WS_URI;
    cfg.buffer_size = 2048;
    cfg.task_stack = 6144;
    cfg.ping_interval_sec = 8;
    ws = esp_websocket_client_init(&cfg);
    if (!ws) {
        vTaskDelete(nullptr);
        return;
    }
    esp_websocket_register_events(ws, WEBSOCKET_EVENT_ANY, onEvent, nullptr);
    bool started = false, wifiUp = false;
    Ms lastConnect = 0, lastSend = 0, lastEvent = 0, progress = 0;
    char sentId[21] = {};
    uint8_t sentRev = 0;
    uint32_t sentLink = 0;
    Serial.printf("[LINK] Connecting WiFi '%s' -> %s\n", WIFI_NAME, WS_URI);
    for (;;) {
const Ms now = ticks();
        if (WiFi.status() != WL_CONNECTED) {
            wifiUp = false;
            active.store(0);
            if (started) {
                esp_websocket_client_stop(ws);
                started = false;
                ++generation;
            }
            if (now - lastConnect > 15000) {
                lastConnect = now;
                Serial.printf("[LINK] WiFi status=%d, retrying...\n", int(WiFi.status()));
                WiFi.reconnect();
            }
        } else if (!started) {
            if (!wifiUp) {
                wifiUp = true;
                Serial.printf("[LINK] WiFi OK! IP=%s\n", WiFi.localIP().toString().c_str());
            }
            started = esp_websocket_client_start(ws) == ESP_OK;
            progress = now;
        } else if (active.load() && esp_websocket_client_is_connected(ws)) {
            progress = now;
        } else if (now - progress >= 30000) {
            // A clean close or a missing challenge must not leave a dead socket forever.
            active.store(0);
            esp_websocket_client_stop(ws);
            ++generation;
            started = false;
        }
        Rx r;
        for (int i = 0; i < 4 && xQueueReceive(received, &r, 0) == pdTRUE; i++)
            ingest(r);
        if (started && active.load() && esp_websocket_client_is_connected(ws)) {
            Ack a;
            if (xQueueReceive(replies, &a, 0) == pdTRUE && a.command.session == link) {
                auto o = cJSON_CreateObject();
                str(o, "type", "ack");
                str(o, "id", a.command.id);
                str(o, "result", a.reason);
                send(o);
                lastSend = 0;
            }
            Packet p;
            if (xQueuePeek(snapshots, &p, 0) == pdTRUE) {
                if (now - lastSend >= 1000 || sentLink != link) {
                    lastSend = now;
                    status(p.s);
                }
                const auto &v = p.oldest;
                if (v.revision && (sentLink != link || strcmp(sentId, v.id) || sentRev != v.revision ||
                                   now - lastEvent >= 5000)) {
                    event(v, p.s);
                    lastEvent = now;
                    sentRev = v.revision;
                    strcpy(sentId, v.id);
                }
                sentLink = link;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(40));
    }
}
} // namespace
bool start() {
    if (!strlen(WIFI_NAME) || !strlen(WS_URI) || strlen(DEVICE_SECRET) < 32)
        return false;
    snapshots = xQueueCreate(1, sizeof(Packet));
    requests = xQueueCreate(5, sizeof(Command));
    receipts = xQueueCreate(4, sizeof(Receipt));
    replies = xQueueCreate(6, sizeof(Ack));
    received = xQueueCreate(5, sizeof(Rx));
    if (!snapshots || !requests || !receipts || !replies || !received)
        return false;
    return xTaskCreatePinnedToCore(worker, "ws", 12288, nullptr, 1, nullptr, 0) == pdPASS;
}
bool pop(Command &c) {
    return requests && xQueueReceive(requests, &c, 0) == pdTRUE;
}
bool valid(const Command &c, Ms now) {
    return c.session == active.load() && c.session && c.until > now;
}
bool stored(Receipt &a) {
    return receipts && xQueueReceive(receipts, &a, 0) == pdTRUE;
}
void reply(const Command &c, const char *r) {
    Ack a;
    a.command = c;
    snprintf(a.reason, sizeof a.reason, "%s", r);
    xQueueSend(replies, &a, 0);
}
void update(const Snapshot &s, const Record &oldest) {
    if (snapshots) {
        Packet p;
        p.s = s;
        p.oldest = oldest;
        xQueueOverwrite(snapshots, &p);
    }
}
} // namespace Link
