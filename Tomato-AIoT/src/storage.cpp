#include <Arduino.h>
#include "storage.h"

void Store::relay(bool on) {
    digitalWrite(board::RELAY, on ? LOW : HIGH);
}
bool Store::save() {
    if (!ok || nvs.putBytes("settings", &settings, sizeof settings) != sizeof settings) {
        ok = false;
        relay(false);
        return false;
    }
    return true;
}
void Store::lock(Reason r) {
    settings.mode = Mode::OFF;
    settings.fault = r;
    save();
}
bool Store::open() {
    if (!nvs.begin("tomato1", false))
        return false;
    if (nvs.isKey("settings") &&
        (nvs.getBytes("settings", &settings, sizeof settings) != sizeof settings ||
         settings.schema != 0x544f4d31 || unsigned(settings.mode) > 2 ||
         unsigned(settings.fault) > unsigned(Reason::TOO_MUCH) ||
         (settings.mode != Mode::OFF && !settings.cfg.valid())))
        return false;
    ok = true;
    scan = nvs.getUInt("next", 0) % N;
    lost = nvs.getUInt("lost", 0);
    for (unsigned i = 0; i < N; i++) {
        snprintf(keys[i], sizeof keys[i], "r%02u", i);
        if (!nvs.isKey(keys[i]))
            continue;
        Record &r = records[i];
        if (nvs.getBytes(keys[i], &r, sizeof r) != sizeof r || !r.id[0] || r.id[20] || r.revision > 2 ||
            !(r.k > 0) || r.command[24]) {
            ok = false;
            return false;
        }
        if (r.revision < 2) {
            // Boot after loss of power, including the soak interval. Never resume.
            lock(Reason::REBOOT);
            if (!r.revision) {
                r.partial = true;
                r.why = Reason::REBOOT;
            }
            r.revision = 2;
            if (nvs.putBytes(keys[i], &r, sizeof r) != sizeof r) {
                ok = false;
                return false;
            }
        }
    }
    return ok;
}
bool Store::persist(const Record &r) {
    if (!ok)
        return false;
    if (r.revision == 0) {
        current = -1;
        for (unsigned j = 0; j < N; j++) {
            unsigned i = (scan + j) % N;
            if (!records[i].id[0]) {
                current = int(i);
                break;
            }
        }
        if (current < 0) {
            current = int(scan);
            ++lost;
            if (!nvs.putUInt("lost", lost))
                return ok = false;
        }
        scan = (unsigned(current) + 1) % N;
        if (!nvs.putUInt("next", scan))
            return ok = false;
    }
    if (current < 0 || nvs.putBytes(keys[current], &r, sizeof r) != sizeof r)
        return ok = false;
    records[current] = r;
    return true;
}
Record Store::pending() const {
    for (unsigned j = 0; j < N; j++) {
        const auto &r = records[(scan + j) % N];
        if (r.id[0] && r.revision == 2)
            return r;
    }
    if (current >= 0 && records[current].revision == 1)
        return records[current];
    return Record{};
}
unsigned Store::count() const {
    unsigned n = 0;
    for (const auto &r : records)
        if (r.id[0])
            ++n;
    return n;
}
void Store::acknowledge(const Receipt &a) {
    for (unsigned i = 0; i < N; ++i) {
        if (records[i].revision == 2 && !strcmp(records[i].id, a.id)) {
            if (nvs.remove(keys[i]))
                records[i] = Record{};
            return;
        }
    }
}
