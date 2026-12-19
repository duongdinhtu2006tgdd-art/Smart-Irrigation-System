#include "signals.h"
#include "board.h"
#include <cJSON.h>
#include <string.h>
#include <stdio.h>

Soil measure(const uint16_t samples[16], const Config &c, Ms now, uint32_t sample) {
    int sum = 0, lo = 4095, hi = 0;
    for (int i = 0; i < 16; ++i) {
        const int a = samples[i];
        if (a < lo)
            lo = a;
        if (a > hi)
            hi = a;
        sum += a;
    }
    Soil s;
    s.at = now;
    s.sample = sample;
    s.raw = (sum + 8) / 16;
    s.span = hi - lo;
    // This is a plausibility filter. Floating inputs cannot be detected reliably by ADC alone.
    if (lo < 50 || hi > 4045 || s.span > board::MAX_SPAN || !c.valid())
        return s;
    const float pct = 100.0f * (float(c.dry) - s.raw) / (float(c.dry) - c.wet);
    if (pct < -15 || pct > 115)
        return s;
    s.pct = pct < 0 ? 0 : (pct > 100 ? 100 : pct);
    return s;
}

bool Line::feed(char c, Ms now) {
    if (len && now - first > 1500)
        dropping = true;
    if (c == '\n') {
        text[len] = 0;
        const bool ready = !dropping && len;
        dropping = false;
        len = 0;
        return ready;
    }
    if (c == '\r')
        return false;
    if (dropping)
        return false;
    if (!c || len + 1 >= sizeof text) {
        dropping = true;
        return false;
    }
    if (!len)
        first = now;
    text[len++] = c;
    return false;
}

namespace {
struct Doc {
    cJSON *p;
    explicit Doc(const char *data) : p(cJSON_ParseWithOpts(data, nullptr, 1)) {}
    ~Doc() { cJSON_Delete(p); }
    cJSON *field(const char *k) const { return cJSON_GetObjectItemCaseSensitive(p, k); }
    bool number(const char *key, double max, double &value) const {
        auto v = field(key);
        if (!cJSON_IsNumber(v) || !(v->valuedouble >= 0 && v->valuedouble <= max) ||
            floor(v->valuedouble) != v->valuedouble)
            return false;
        value = v->valuedouble;
        return true;
    }
    bool unique() const {
        if (!cJSON_IsObject(p))
            return false;
        for (auto a = p->child; a; a = a->next)
            for (auto b = a->next; b; b = b->next)
                if (!strcmp(a->string, b->string))
                    return false;
        return true;
    }
};
} // namespace
bool readPi(const char *json, Ms now, Vision &out) {
    Doc d(json);
    double seq;
    if (!d.unique() || !d.number("seq", 4294967295., seq) || !cJSON_IsBool(d.field("valid")))
        return false;
    if (out.fresh(now) && (int32_t(uint32_t(seq) - out.seq) <= 0))
        return false;
    Vision v;
    v.known = true;
    v.seq = uint32_t(seq);
    v.at = now;
    if (cJSON_IsFalse(d.field("valid"))) {
        if (!cJSON_IsNull(d.field("stage")))
            return false;
        out = v;
        return true;
    }
    double stage, g, r;
    if (!d.number("stage", 2, stage) || !d.number("green", 10000, g) || !d.number("ripe", 10000, r))
        return false;
    if (stage != (r > 0 ? 2 : (g > 0 ? 1 : 0)))
        return false;
    auto pct = d.field("ripe_pct");
    if (g + r == 0 && pct && !cJSON_IsNull(pct))
        return false;
    if (g + r > 0 && pct && (!cJSON_IsNumber(pct) || fabs(pct->valuedouble - 100 * r / (g + r)) > .11))
        return false;
    v.valid = true;
    v.stage = int(stage);
    v.green = int(g);
    v.ripe = int(r);
    out = v;
    return true;
}

bool decodeCommand(const char *text, Ms now, uint32_t session, uint32_t &last, Command &out) {
    Doc d(text);
    double n, link, until, ml;
    if (!d.unique() || !d.number("id", UINT32_MAX, n) || n <= last ||
        !d.number("link", UINT32_MAX, link) || !session || link != session ||
        !d.number("until_ms", 9007199254740991., until) || until <= now || until > now + 10000)
        return false;
    const auto op = d.field("op");
    if (!cJSON_IsString(op))
        return false;
    const bool stop = strcmp(op->valuestring, "stop") == 0;
    ml = 0;
    if (!stop && (strcmp(op->valuestring, "water") || !d.number("ml", 5000, ml) || ml <= 0))
        return false;
    last = uint32_t(n);
    out = Command{};
    out.session = session;
    out.ml = uint32_t(ml);
    out.until = Ms(until);
    out.stop = stop;
    snprintf(out.id, sizeof out.id, "%08x-%u", unsigned(session), unsigned(last));
    return true;
}
