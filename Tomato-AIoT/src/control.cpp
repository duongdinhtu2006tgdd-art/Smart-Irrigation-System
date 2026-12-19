#include "control.h"
#include <cstdio>
#include <cstring>

bool Config::valid() const {
    return dry >= 50 && dry <= 4045 && wet >= 50 && wet <= 4045 &&
           (dry > wet ? dry - wet : wet - dry) >= 150 && isfinite(k) && k >= 1 && k <= 100000 &&
           threshold >= 1 && threshold <= 95 && dose > 0 && dose <= limit && limit <= 5000 &&
           dose * k >= 1000 && soakSec >= 30 && soakSec <= 86400 && firstMs >= 500 && firstMs <= runMs &&
           gapMs >= 500 && gapMs <= runMs && runMs >= 1000 && runMs <= 180000;
}
const char *name(Phase x) {
    static const char *a[] = {"INIT", "IDLE", "START", "RUN", "STOP", "SOAK", "FAULT"};
    return unsigned(x) < 7 ? a[unsigned(x)] : "?";
}
const char *name(Mode x) {
    static const char *a[] = {"OFF", "MANUAL", "AUTO"};
    return unsigned(x) < 3 ? a[unsigned(x)] : "?";
}
const char *name(Reason x) {
    static const char *a[] = {"NONE", "TARGET", "USER",   "NO_FLOW", "LOST_FLOW", "TIMEOUT",
                              "LEAK", "SOIL",   "REBOOT", "STORE",   "DRY_LIMIT", "TOO_MUCH"};
    return unsigned(x) < 12 ? a[unsigned(x)] : "?";
}

void Controller::init(uint64_t id, const Config &c, Mode enable, Reason prior) {
    io.relay(false);
    boot = id;
    cfg = c;
    drySamples = 0;
    consecutive = 0;
    mode = c.valid() ? enable : Mode::OFF;
    fault = prior;
    phase = prior == Reason::NONE ? Phase::IDLE : Phase::FAULT;
    if (phase == Phase::FAULT)
        mode = Mode::OFF;
}
void Controller::begin(Ms now, const Inputs &in, uint32_t ml, const char *id) {
    rec = Record{};
    rec.boot = boot;
    rec.start = now;
    rec.manual = id != nullptr;
    snprintf(rec.id, sizeof rec.id, "%016llx%04x", (unsigned long long)boot, unsigned(++seq & 65535));
    if (id)
        snprintf(rec.command, sizeof rec.command, "%s", id);
    rec.k = cfg.k;
    rec.target = ml;
    rec.before = in.soil.pct;
    rec.rawBefore = in.soil.raw;
    rec.air = in.air;
    if (in.ai.fresh(now))
        rec.ai = in.ai;
    drySamples = 0;
    phase = Phase::START;
    // Persist intention BEFORE energizing. A reset cannot silently resume the run.
    if (!io.persist(rec))
        fail(now, in, Reason::STORE);
}
const char *Controller::request(Ms now, const Inputs &in, uint32_t ml, const char *id) {
    if (phase == Phase::FAULT)
        return "FAULT";
    if (phase != Phase::IDLE || now < earliest)
        return "BUSY";
    if (mode == Mode::OFF || !cfg.valid())
        return "DISARMED";
    if (!in.soil.good(now))
        return "SOIL";
    if (!id || !*id || strlen(id) >= sizeof rec.command || !ml || ml > cfg.limit || ml * cfg.k < 1000)
        return "VOLUME";
    if (in.flow.count != observed)
        return "FLOW_WHILE_OFF";
    begin(now, in, ml, id);
    return phase == Phase::START ? "ACCEPTED" : "STORE";
}
void Controller::cutoff(Ms now, const Inputs &in, Reason r) {
    io.relay(false);
    offAt = now;
    rec.stopped = now;
    rec.why = r;
    rec.pulses = in.flow.count - n0;
    phase = Phase::STOP;
}
void Controller::stop(Ms now, const Inputs &in) {
    if (phase == Phase::IDLE && mode != Mode::OFF) {
        // A stop arriving on the deciding dry sample takes precedence over AUTO.
        drySamples = 0;
        earliest = now + Ms(cfg.soakSec) * 1000;
    }
    if (phase == Phase::START)
        n0 = in.flow.count;
    if (phase == Phase::START || pumping())
        cutoff(now, in, Reason::USER);
}
void Controller::fail(Ms now, const Inputs &in, Reason reason) {
    io.relay(false);
    const Phase was = phase;
    phase = Phase::FAULT;
    fault = reason;
    mode = Mode::OFF;
    io.lock(reason);
    if (was == Phase::RUN || was == Phase::STOP || was == Phase::START || was == Phase::SOAK) {
        if (was == Phase::RUN || was == Phase::STOP)
            rec.pulses = in.flow.count - n0;
        if (!rec.stopped)
            rec.stopped = now;
        rec.why = reason;
        rec.revision = 2;
        rec.finished = now;
        rec.partial = reason == Reason::LOST_FLOW || reason == Reason::NO_FLOW ||
                      reason == Reason::LEAK || reason == Reason::STORE;
        if (!io.persist(rec)) {
            fault = Reason::STORE;
            io.lock(fault);
        }
    }
}
bool Controller::reset(Ms now, const Inputs &in) {
    if (phase != Phase::FAULT || fault == Reason::STORE || (in.flow.last && now - in.flow.last < 3000))
        return false;
    // Operator must explicitly re-arm after clearing a latched fault.
    phase = Phase::IDLE;
    fault = Reason::NONE;
    mode = Mode::OFF;
    consecutive = drySamples = 0;
    observed = in.flow.count;
    earliest = now + Ms(cfg.soakSec) * 1000;
    return true;
}
uint32_t Controller::waitSeconds(Ms now) const {
    return earliest > now ? uint32_t((earliest - now + 999) / 1000) : 0;
}
void Controller::finish(Ms now, const Inputs &in) {
    rec.after = in.soil.good(now) ? in.soil.pct : -1;
    rec.rawAfter = in.soil.raw;
    rec.revision = 2;
    rec.finished = now;
    if (!io.persist(rec)) {
        fail(now, in, Reason::STORE);
        return;
    }
    phase = Phase::IDLE;
    drySamples = 0;
    lastSample = in.soil.sample;
}
void Controller::tick(Ms now, const Inputs &in) {
    const bool edge = in.flow.count != observed;
    observed = in.flow.count;
    if (phase == Phase::FAULT || phase == Phase::INIT)
        return;
    if (edge && (phase == Phase::SOAK ||
                 ((phase == Phase::IDLE || phase == Phase::START) && mode != Mode::OFF))) {
        fail(now, in, Reason::LEAK);
        return;
    }
    switch (phase) {
    case Phase::IDLE:
        if (in.soil.sample == lastSample)
            return;
        lastSample = in.soil.sample;
        if (!in.soil.good(now) || now < earliest || mode != Mode::AUTO || !cfg.valid()) {
            drySamples = 0;
            return;
        }
        if (in.soil.pct >= cfg.threshold + 3)
            consecutive = 0;
        if (in.soil.pct >= cfg.threshold) {
            drySamples = 0;
            return;
        }
        if (++drySamples < 3)
            return;
        // Stop repeated watering if the probe never sees a wet recovery.
        if (consecutive >= 3) {
            fail(now, in, Reason::DRY_LIMIT);
            return;
        }
        begin(now, in, cfg.dose, nullptr);
        break;
    case Phase::START:
        if (!in.soil.good(now)) {
            fail(now, in, Reason::SOIL);
            return;
        }
        n0 = in.flow.count;
        rec.start = now;
        if (!rec.manual)
            ++consecutive;
        phase = Phase::RUN;
        io.relay(true);
        break;
    case Phase::RUN: {
        rec.pulses = in.flow.count - n0;
        const Ms run = now - rec.start;
        if (!in.soil.good(now)) {
            fail(now, in, Reason::SOIL);
            return;
        }
        if (run >= cfg.runMs) {
            fail(now, in, Reason::TIMEOUT);
            return;
        }
        if (!rec.pulses && run >= cfg.firstMs) {
            fail(now, in, Reason::NO_FLOW);
            return;
        }
        if (rec.pulses && (in.flow.last < rec.start || now - in.flow.last >= cfg.gapMs)) {
            fail(now, in, Reason::LOST_FLOW);
            return;
        }
        if (rec.ml() >= rec.target)
            cutoff(now, in, Reason::TARGET);
        break;
    }
    case Phase::STOP: {
        rec.pulses = in.flow.count - n0;
        const Ms last = in.flow.last > offAt ? in.flow.last : offAt;
        if (now - last < 500) {
            if (now - offAt >= 3000)
                fail(now, in, Reason::LEAK);
            return;
        }
        // Allow the rounding of the last pulse, but flag excess coasting.
        if (rec.ml() > cfg.limit + 1000.0f / cfg.k) {
            fail(now, in, Reason::TOO_MUCH);
            return;
        }
        rec.revision = 1;
        if (!io.persist(rec)) {
            fail(now, in, Reason::STORE);
            return;
        }
        earliest = now + Ms(cfg.soakSec) * 1000;
        phase = Phase::SOAK;
        break;
    }
    case Phase::SOAK:
        if (now >= earliest && in.soil.at >= earliest && in.soil.good(now))
            finish(now, in);
        else if (now >= earliest + 5500)
            fail(now, in, Reason::SOIL);
        break;
    default:
        break;
    }
}
