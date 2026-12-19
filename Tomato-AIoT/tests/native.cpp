#include "storage.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <algorithm>
#include <climits>

std::map<std::string, std::string> flash;
int relayLevel = 1;
static int checks;
#define CHECK(x)                                                                                        \
    do {                                                                                                \
        assert(x);                                                                                      \
        ++checks;                                                                                       \
    } while (0)
struct Fake : IO {
    bool on = false, writeOK = true;
    Reason locked = Reason::NONE;
    Record last;
    void relay(bool v) override { on = v; }
    bool persist(const Record &v) override {
        assert(!on);
        last = v;
        return writeOK;
    }
    void lock(Reason r) override {
        assert(!on);
        locked = r;
    }
};
Config config() {
    Config c;
    c.dry = 3200;
    c.wet = 1300;
    c.k = 500;
    c.threshold = 35;
    c.dose = 100;
    c.limit = 250;
    c.soakSec = 30;
    return c;
}
struct Lab {
    Fake io;
    Controller ctl;
    Inputs in;
    Ms t = 0;
    Lab() : ctl(io) { ctl.init(0x1234, config(), Mode::AUTO, Reason::NONE); }
    void sample(float pct, Ms dt = 2000) {
        t += dt;
        in.soil.pct = pct;
        in.soil.at = t;
        in.soil.sample++;
        ctl.tick(t, in);
    }
    void pass(Ms dt, int n = 0) {
        t += dt;
        if (n) {
            in.flow.count += n;
            in.flow.last = t;
        }
        ctl.tick(t, in);
    }
    void start() {
        sample(20);
        sample(20);
        sample(20);
        CHECK(ctl.phase == Phase::START && !io.on);
        pass(5);
        CHECK(io.on && ctl.pumping());
    }
    void dose() {
        pass(1000, 49);
        CHECK(io.on);
        pass(50, 1);
        CHECK(!io.on && ctl.phase == Phase::STOP);
        pass(550);
        CHECK(ctl.phase == Phase::SOAK && io.last.revision == 1);
    }
};

int main() {
    Config c = config();
    CHECK(c.valid());
    CHECK(!Config{}.valid());
    uint16_t raw[16];
    std::fill(raw, raw + 16, 2250);
    auto s = measure(raw, c, 500, 1);
    CHECK(s.raw == 2250 && s.pct == 50 && s.good(1000));
    CHECK(!s.good(6001));
    raw[0] = 0;
    CHECK(!measure(raw, c, 1, 2).good(2));
    raw[0] = 2600;
    CHECK(!measure(raw, c, 1, 3).good(2));
    {
        Lab a;
        a.sample(30);
        a.pass(3);
        a.pass(4);
        CHECK(!a.io.on && a.ctl.drySamples == 1);
        a.sample(-1);
        a.sample(45);
        CHECK(!a.io.on && a.ctl.drySamples == 0);
        a.start();
        a.dose();
        CHECK(!a.ctl.rec.manual && a.ctl.rec.ml() == 100);
        CHECK(!strcmp("BUSY", a.ctl.request(a.t, a.in, 20, "x")));
        a.pass(30000);
        CHECK(a.ctl.phase == Phase::SOAK);
        a.sample(55);
        CHECK(a.ctl.phase == Phase::IDLE && a.io.last.after == 55 && a.io.last.before == 20);
        CHECK(a.io.last.revision == 2 && a.io.last.why == Reason::TARGET);
    }
    {
        Lab a;
        a.ctl.mode = Mode::MANUAL;
        a.sample(20);
        a.sample(20);
        a.sample(20);
        a.pass(10);
        CHECK(!a.io.on);
        a.sample(80);
        CHECK(!strcmp(a.ctl.request(a.t, a.in, 0, "a"), "VOLUME"));
        CHECK(!strcmp(a.ctl.request(a.t, a.in, 251, "a"), "VOLUME"));
        CHECK(!strcmp(a.ctl.request(a.t, a.in, 40, "a"), "ACCEPTED"));
        a.pass(5);
        a.pass(500, 20);
        CHECK(!a.io.on && a.ctl.rec.manual);
        a.pass(100, 1);
        a.pass(510);
        CHECK(a.io.last.ml() == 42);
    }
    {
        Lab a;
        a.start();
        a.pass(5000);
        CHECK(!a.io.on && a.ctl.fault == Reason::NO_FLOW);
        CHECK(!strcmp(a.ctl.request(a.t, a.in, 30, "a"), "FAULT"));
        CHECK(a.ctl.reset(a.t, a.in));
        CHECK(a.ctl.mode == Mode::OFF && !a.io.on);
    }
    {
        Lab a;
        a.start();
        a.pass(100, 1);
        a.pass(3000);
        CHECK(!a.io.on && a.ctl.fault == Reason::LOST_FLOW);
    }
    {
        Lab a;
        a.ctl.cfg.runMs = 5000;
        a.start();
        a.pass(2000, 1);
        a.pass(2000, 1);
        a.pass(1000, 1);
        CHECK(!a.io.on && a.ctl.fault == Reason::TIMEOUT);
    }
    {
        Lab a;
        a.start();
        a.sample(-1);
        CHECK(!a.io.on && a.ctl.fault == Reason::SOIL);
    }
    {
        Lab a;
        a.start();
        a.pass(100, 50);
        for (int i = 0; i < 30; i++)
            a.pass(100, 1);
        CHECK(a.ctl.fault == Reason::LEAK && !a.io.on);
        CHECK(!a.ctl.reset(a.t, a.in));
    }
    {
        Lab a;
        a.start();
        a.pass(300, 5);
        a.ctl.stop(a.t, a.in);
        CHECK(!a.io.on);
        a.pass(500);
        CHECK(a.io.last.why == Reason::USER && a.io.last.ml() == 10);
    }
    {
        Lab a;
        a.io.writeOK = false;
        a.sample(10);
        a.sample(10);
        a.sample(10);
        CHECK(!a.io.on && a.ctl.fault == Reason::STORE);
    }
    {
        Lab a;
        a.t = uint64_t(UINT32_MAX) - 3000;
        a.ctl.mode = Mode::OFF;
        a.pass(1, UINT32_MAX - 8);
        a.ctl.mode = Mode::AUTO;
        a.start();
        a.dose();
        CHECK(a.ctl.rec.pulses == 50);
    }
    {
        Lab a;
        for (int i = 0; i < 3; i++) {
            a.start();
            a.dose();
            a.sample(15, 30001);
        }
        a.sample(10);
        a.sample(10);
        a.sample(10);
        CHECK(a.ctl.fault == Reason::DRY_LIMIT && !a.io.on);
    }
    {
        Vision ai;
        CHECK(readPi(R"({"seq":1,"valid":true,"stage":0,"green":0,"ripe":0,"ripe_pct":null})", 10, ai));
        CHECK(ai.stage == 0 && ai.valid);
        CHECK(readPi(R"({"seq":2,"valid":true,"stage":1,"green":2,"ripe":0,"ripe_pct":0})", 20, ai));
        CHECK(!readPi(R"({"seq":2,"valid":false,"stage":null})", 25, ai));
        CHECK(readPi(R"({"seq":42,"valid":true,"stage":2,"green":2,"ripe":1,"ripe_pct":33.3})", 30, ai));
        CHECK(ai.valid && ai.stage == 2 && !ai.fresh(30030));
        CHECK(!readPi(R"({"seq":43,"valid":true,"stage":0,"green":2,"ripe":1})", 40, ai));
        CHECK(readPi(R"({"seq":43,"valid":false,"stage":null})", 41, ai));
        CHECK(!ai.valid && ai.stage == -1);
        CHECK(!readPi("{", 100, ai));
        Line line;
        for (int i = 0; i < 300; i++)
            line.feed('a', 40);
        CHECK(!line.feed('\n', 45));
        line.feed('x', 100);
        CHECK(!line.feed('\n', 1800));
        line.feed('y', 2400);
        CHECK(line.feed('\n', 2450) && !strcmp(line.text, "y"));
    }
    {
        uint32_t last = 0;
        Command cmd;
        const char *txt = R"({"op":"water","id":5,"link":4294967295,"ml":45,"until_ms":9000})";
        CHECK(!decodeCommand(txt, 9001, UINT32_MAX, last, cmd));
        CHECK(!decodeCommand(txt, 2000, 99, last, cmd));
        CHECK(decodeCommand(txt, 2000, UINT32_MAX, last, cmd));
        CHECK(cmd.ml == 45 && !strcmp(cmd.id, "ffffffff-5"));
        CHECK(!decodeCommand(txt, 3000, UINT32_MAX, last, cmd));
        CHECK(!decodeCommand(R"({"op":"water","ml":0,"id":6,"link":1,"until_ms":5000})", 3000, 1, last,
                             cmd));
        CHECK(decodeCommand(R"({"op":"stop","id":7,"link":1,"until_ms":5000})", 3000, 1, last, cmd));
        CHECK(cmd.stop);
    }
    {
        flash.clear();
        Store a;
        CHECK(a.open());
        a.settings.cfg = c;
        a.settings.mode = Mode::AUTO;
        CHECK(a.save());
        Record r;
        r.k = 500;
        strcpy(r.id, "0123456789abcdef1234");
        CHECK(a.persist(r));
        Store b;
        CHECK(b.open());
        CHECK(b.settings.fault == Reason::REBOOT && b.settings.mode == Mode::OFF);
        CHECK(b.pending().partial && b.pending().revision == 2 && b.pending().why == Reason::REBOOT);
        Receipt ack;
        strcpy(ack.id, r.id);
        ack.revision = 2;
        b.acknowledge(ack);
        CHECK(b.count() == 0);
        for (int i = 0; i < 18; i++) {
            snprintf(r.id, sizeof r.id, "%020d", i);
            r.revision = 0;
            CHECK(b.persist(r));
            r.revision = 2;
            CHECK(b.persist(r));
        }
        Store d;
        CHECK(d.open() && d.count() == 16 && d.lost == 2);
    }
    {
        Lab a;
        a.sample(5);
        a.sample(5);
        a.ctl.stop(a.t, a.in);
        a.sample(5);
        CHECK(a.ctl.phase == Phase::IDLE && !a.io.on && a.ctl.waitSeconds(a.t) == 28);
        CHECK(!strcmp(a.ctl.request(a.t, a.in, 50, "x"), "BUSY"));
    }
    {
        Lab a;
        a.start();
        a.pass(200, 130);
        a.pass(500);
        CHECK(!a.io.on && a.ctl.fault == Reason::TOO_MUCH);
    }
    {
        Lab a;
        a.start();
        a.dose();
        a.pass(36000);
        CHECK(!a.io.on && a.ctl.fault == Reason::SOIL);
    }
    {
        Lab a;
        a.sample(50);
        a.pass(6500);
        CHECK(!strcmp(a.ctl.request(a.t, a.in, 50, "x"), "SOIL"));
    }
    printf("PASS: %d logic and persistence checks\n", checks);
}
