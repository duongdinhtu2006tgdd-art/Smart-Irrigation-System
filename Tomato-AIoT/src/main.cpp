// One pot, one ADC channel. Only Controller can command a start.
#include <Arduino.h>
#include <esp_timer.h>
#include <esp_system.h>
#include <driver/gpio.h>
#include <dht22.h>
#include "storage.h"

static Store store;
static Controller ctl(store);
static Inputs in;
static Config draft;
static dht22_t dht;
static Line piLine, usbLine;
static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
static volatile uint32_t pulses = 0;
static volatile uint64_t lastUs = 0;
static uint32_t basePulses = 0;
static Ms airAt = 0, soilAt = 0, rateAt = 0, published = 0, printed = 0;
static float lpm = 0;
static uint32_t rateN = 0;
static bool linkEnabled = false, calibratingFlow = false;

static Ms clockMs() {
    return esp_timer_get_time() / 1000;
}
void IRAM_ATTR flow_sensor_isr() {
    const uint64_t t = esp_timer_get_time();
    portENTER_CRITICAL_ISR(&mux);
    if (t - lastUs >= board::MIN_PULSE_US) {
        ++pulses;
        lastUs = t;
    }
    portEXIT_CRITICAL_ISR(&mux);
}
static Flow readFlow() {
    Flow f;
    portENTER_CRITICAL(&mux);
    f.count = pulses;
    uint64_t us = lastUs;
    portEXIT_CRITICAL(&mux);
    f.last = us / 1000;
    return f;
}
static Soil probe() {
    uint16_t raw[16];
    for (auto &n : raw)
        n = analogRead(board::SOIL);
    return measure(raw, ctl.cfg, clockMs(), in.soil.sample + 1);
}
static void disableIfBadStore() {
    if (store.ok)
        return;
    store.relay(false);
    ctl.mode = Mode::OFF;
    ctl.phase = Phase::FAULT;
    ctl.fault = Reason::STORE;
}
static void sample() {
    const Ms t = clockMs();
    if (t - soilAt >= board::SOIL_MS) {
        in.soil = probe();
        soilAt = in.soil.at;
    }
    // Never mask flow interrupts for the DHT protocol while metering water.
    if (!calibratingFlow && (!ctl.busy() || ctl.phase == Phase::SOAK)) {
        if (t - airAt >= board::AIR_MS) {
            const auto status = dht22_read(&dht);
            airAt = clockMs();
            in.air.valid = status == DHT22_OK && dht.valid;
            in.air.t = dht.temperature;
            in.air.rh = dht.humidity;
        }
    }
    if (in.air.valid && clockMs() - airAt > 10000)
        in.air.valid = false;
    int budget = 128;
    while (budget-- && Serial2.available()) {
        if (piLine.feed(char(Serial2.read()), clockMs()))
            readPi(piLine.text, clockMs(), in.ai);
    }
}
static void report() {
    const auto &s = in.soil;
    const auto &c = ctl.cfg;
    Serial.printf("%s %s fault=%s raw=%d span=%d pct=%.1f flow=%lu ml=%.1f stage=%d\n", name(ctl.phase),
                  name(ctl.mode), name(ctl.fault), s.raw, s.span, s.good(clockMs()) ? s.pct : -1,
                  (unsigned long)(in.flow.count - basePulses), ctl.rec.ml(),
                  in.ai.valid && in.ai.fresh(clockMs()) ? in.ai.stage : -1);
    if (!ctl.pumping()) {
        Serial.printf("cfg dry=%u wet=%u K=%.2f threshold=%u dose=%u max=%u soak=%us air=%.1f rh=%.1f "
                      "airOK=%u pending=%u\n",
                      c.dry, c.wet, c.k, c.threshold, c.dose, c.limit, c.soakSec, in.air.t, in.air.rh,
                      unsigned(in.air.valid), store.count());
    }
}
static bool setMode(Mode m) {
    store.settings.mode = m;
    if (!store.save()) {
        disableIfBadStore();
        return false;
    }
    ctl.mode = m;
    ctl.drySamples = 0;
    return true;
}
// Strict unsigned decimal input. Do not accept accidental suffixes or overflow.
static bool numbers(const char *s, uint32_t *values, unsigned count) {
    for (unsigned j = 0; j < count; ++j) {
        while (*s == ' ')
            ++s;
        if (*s < '0' || *s > '9')
            return false;
        uint32_t v = 0;
        while (*s >= '0' && *s <= '9') {
            if (v > 1000000)
                return false;
            v = 10 * v + uint32_t(*s++ - '0');
        }
        values[j] = v;
        if (j + 1 < count && *s != ' ')
            return false;
    }
    return !*s;
}
static bool console(const char *s) {
    if (!strcmp(s, "STOP")) {
        ctl.stop(clockMs(), in);
        return true;
    }
    if (!strcmp(s, "STATUS")) {
        report();
        return true;
    }
    if (!strcmp(s, "DISARM")) {
        ctl.stop(clockMs(), in);
        return setMode(Mode::OFF);
    }
    if (ctl.busy() || !store.ok)
        return false;
    if (!strcmp(s, "RESET")) {
        if (!ctl.reset(clockMs(), in))
            return false;
        store.settings.fault = Reason::NONE;
        return setMode(Mode::OFF);
    }
    if (ctl.phase == Phase::FAULT)
        return false;
    if (!strcmp(s, "ARM AUTO") || !strcmp(s, "ARM MANUAL")) {
        if (calibratingFlow || !ctl.cfg.valid() || !in.soil.good(clockMs()) ||
            (in.flow.last && clockMs() - in.flow.last < 3000))
            return false;
        return setMode(!strcmp(s, "ARM AUTO") ? Mode::AUTO : Mode::MANUAL);
    }
    if (ctl.mode != Mode::OFF)
        return false;
    if (!strcmp(s, "ZERO")) {
        calibratingFlow = true;
        basePulses = in.flow.count;
        return true;
    }
    if (!strcmp(s, "CANCEL")) {
        calibratingFlow = false;
        draft = ctl.cfg;
        return true;
    }
    if (!strcmp(s, "CAL DRY") || !strcmp(s, "CAL WET")) {
        // Average 8 independently checked bursts. Calibration works before the first SAVE.
        uint32_t sum = 0;
        for (int i = 0; i < 8; i++) {
            const auto v = probe();
            if (v.raw < 50 || v.raw > 4045 || v.span > board::MAX_SPAN)
                return false;
            sum += v.raw;
            delay(4);
        }
        uint32_t &value = !strcmp(s, "CAL DRY") ? draft.dry : draft.wet;
        value = (sum + 4) / 8;
        Serial.printf("draft raw=%u\n", value);
        return true;
    }
    uint32_t v[4];
    if (!strncmp(s, "CAL FLOW ", 9) && numbers(s + 9, v, 1)) {
        uint32_t n = in.flow.count - basePulses;
        if (!calibratingFlow || !n || !v[0])
            return false;
        calibratingFlow = false;
        draft.k = 1000.0f * n / v[0];
        Serial.printf("draft K=%.3f\n", draft.k);
        return true;
    }
    if (!strncmp(s, "SET WATER ", 10) && numbers(s + 10, v, 4)) {
        draft.threshold = v[0];
        draft.dose = v[1];
        draft.limit = v[2];
        draft.soakSec = v[3];
        return true;
    }
    if (!strncmp(s, "SET TIME ", 9) && numbers(s + 9, v, 3)) {
        draft.firstMs = v[0];
        draft.gapMs = v[1];
        draft.runMs = v[2];
        return true;
    }
    if (!strcmp(s, "DRAFT")) {
        Serial.printf("raw %u/%u K %.3f water %u %u %u %u time %u %u %u valid %u\n", draft.dry,
                      draft.wet, draft.k, draft.threshold, draft.dose, draft.limit, draft.soakSec,
                      draft.firstMs, draft.gapMs, draft.runMs, unsigned(draft.valid()));
        return true;
    }
    if (!strcmp(s, "SAVE") && !calibratingFlow && draft.valid()) {
        store.settings.cfg = draft;
        if (!store.save()) {
            disableIfBadStore();
            return false;
        }
        ctl.cfg = draft;
        in.soil.pct = -1;
        ctl.drySamples = 0;
        return true;
    }
    return false;
}
void setup() {
    // Preload HIGH for active-low hardware. A hardware off-bias is still needed at reset.
    gpio_set_level(static_cast<gpio_num_t>(board::RELAY), 1);
    gpio_set_direction(static_cast<gpio_num_t>(board::RELAY), GPIO_MODE_OUTPUT);
    store.relay(false);
    Serial.begin(board::BAUD);
    pinMode(board::SOIL, INPUT);
    analogReadResolution(12);
    analogSetPinAttenuation(board::SOIL, ADC_11db);
    pinMode(board::FLOW, INPUT);
    attachInterrupt(digitalPinToInterrupt(board::FLOW), flow_sensor_isr, RISING);
    dht22_setup(&dht, board::DHT);
    Serial2.setRxBufferSize(512);
    Serial2.begin(board::BAUD, SERIAL_8N1, board::PI_RX, board::PI_TX);
    bool ok = store.open();
    const auto &st = store.settings;
    ctl.init((uint64_t(esp_random()) << 32) | esp_random(), ok ? st.cfg : Config{},
             ok ? st.mode : Mode::OFF, ok ? st.fault : Reason::STORE);
    draft = ctl.cfg;
    // Do not repeat an automatic dose immediately after power cycling.
    if (ctl.mode != Mode::OFF)
        ctl.earliest = clockMs() + Ms(ctl.cfg.soakSec) * 1000;
    linkEnabled = Link::start();
    Serial.printf("Tomato AIoT | mode=%s | ws task=%u | STATUS / DISARM / DRAFT\n", name(ctl.mode),
                  unsigned(linkEnabled));
}
void loop() {
    sample();
    in.flow = readFlow();
    Ms now = clockMs();
    if (now - rateAt >= 1000) {
        lpm = ctl.cfg.valid() ? 60000.0f * (in.flow.count - rateN) / (ctl.cfg.k * (now - rateAt)) : 0;
        rateN = in.flow.count;
        rateAt = now;
    }
    int budget = 64;
    while (budget-- && Serial.available()) {
        if (usbLine.feed(char(Serial.read()), clockMs())) {
            bool ok = console(usbLine.text);
            Serial.println(ok ? "OK" : "REJECT");
            break;
        }
    }
    // A web command is checked before AUTO. No queue entry survives its TTL/link.
    Command cmd;
    bool manualFrame = false;
    if (linkEnabled && Link::pop(cmd)) {
        now = clockMs();
        in.flow = readFlow();
        const char *result = "EXPIRED";
        if (Link::valid(cmd, now)) {
            if (cmd.stop) {
                ctl.stop(now, in);
                result = "STOPPED";
            } else {
                result = ctl.request(now, in, cmd.ml, cmd.id);
                manualFrame = ctl.phase == Phase::START;
            }
        }
        Link::reply(cmd, result);
    }
    in.flow = readFlow();
    now = clockMs();
    if (!manualFrame)
        ctl.tick(now, in);
    disableIfBadStore();
    if (!ctl.pumping() && ctl.phase != Phase::STOP && ctl.phase != Phase::START) {
        Receipt a;
        if (linkEnabled && Link::stored(a))
            store.acknowledge(a);
    }
    if (linkEnabled && now - published >= 150) {
        Snapshot s;
        s.ms = now;
        s.boot = ctl.boot;
        s.in = in;
        s.phase = ctl.phase;
        s.mode = ctl.mode;
        s.fault = ctl.fault;
        s.cfg = ctl.cfg;
        s.current = ctl.rec;
        s.lpm = lpm;
        s.wait = ctl.waitSeconds(now);
        s.lost = store.lost;
        s.unsent = store.count();
        s.storage = store.ok;
        Link::update(s, store.pending());
        published = now;
    }
    if (!ctl.pumping() && now - printed >= 3000) {
        printed = now;
        report();
    }
    delay(5);
}
