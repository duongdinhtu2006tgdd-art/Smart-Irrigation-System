#pragma once
#include <stdint.h>
#include <math.h>

// All controller times use monotonic milliseconds. No wall clock, network or Pi dependency.
using Ms = uint64_t;
struct Config {
    uint32_t dry = 0, wet = 0;
    float k = 0; // measured pulses/litre
    uint32_t threshold = 0, dose = 0, limit = 0, soakSec = 0;
    uint32_t firstMs = 5000, gapMs = 3000, runMs = 60000;
    bool valid() const;
};
enum class Mode : uint8_t { OFF, MANUAL, AUTO };
enum class Phase : uint8_t { INIT, IDLE, START, RUN, STOP, SOAK, FAULT };
enum class Reason : uint8_t {
    NONE,
    TARGET,
    USER,
    NO_FLOW,
    LOST_FLOW,
    TIMEOUT,
    LEAK,
    SOIL,
    REBOOT,
    STORE,
    DRY_LIMIT,
    TOO_MUCH
};
const char *name(Phase x);
const char *name(Mode x);
const char *name(Reason x);

struct Soil {
    int raw = -1, span = 0;
    float pct = -1;
    Ms at = 0;
    uint32_t sample = 0;
    bool good(Ms now) const { return pct >= 0 && pct <= 100 && now >= at && now - at <= 5500; }
};
struct Air {
    float t = 0, rh = 0;
    bool valid = false;
};
struct Vision {
    bool known = false, valid = false;
    int stage = -1, green = -1, ripe = -1;
    uint32_t seq = 0;
    Ms at = 0;
    bool fresh(Ms now) const { return known && now >= at && now - at < 30000; }
};
struct Flow {
    uint32_t count = 0;
    Ms last = 0;
};
struct Inputs {
    Soil soil;
    Air air;
    Vision ai;
    Flow flow;
};
struct Record {
    char id[21] = {}; // random per boot + sequence
    char command[25] = {};
    uint64_t boot = 0;
    Ms start = 0, stopped = 0, finished = 0;
    uint32_t target = 0, pulses = 0;
    float k = 0, before = -1, after = -1;
    int rawBefore = -1, rawAfter = -1;
    Air air;
    Vision ai;
    Reason why = Reason::NONE;
    uint8_t revision = 0; // 0 interrupted possible, 1 awaiting soak, 2 closed
    bool manual = false, partial = false;
    float ml() const { return k > 0 ? 1000.0f * pulses / k : 0; }
};
struct IO {
    virtual void relay(bool on) = 0;
    virtual bool persist(const Record &r) = 0; // runs only when relay OFF
    virtual void lock(Reason why) = 0;
    virtual ~IO() {}
};
class Controller {
  public:
    Config cfg;
    Mode mode = Mode::OFF;
    Phase phase = Phase::INIT;
    Reason fault = Reason::NONE;
    Record rec;
    uint64_t boot = 0;
    explicit Controller(IO &device) : io(device) {}
    void init(uint64_t bootId, const Config &c, Mode enable, Reason previous);
    void tick(Ms now, const Inputs &in);
    const char *request(Ms now, const Inputs &in, uint32_t ml, const char *id);
    void stop(Ms now, const Inputs &in);
    bool reset(Ms now, const Inputs &in);
    bool pumping() const { return phase == Phase::RUN; }
    bool busy() const {
        return phase == Phase::START || pumping() || phase == Phase::STOP || phase == Phase::SOAK;
    }
    uint32_t waitSeconds(Ms now) const;
    Ms earliest = 0;
    uint8_t drySamples = 0;

  private:
    IO &io;
    uint32_t n0 = 0, seq = 0, lastSample = 0, observed = 0;
    Ms offAt = 0;
    uint8_t consecutive = 0;
    void begin(Ms now, const Inputs &in, uint32_t ml, const char *id);
    void cutoff(Ms now, const Inputs &in, Reason reason);
    void fail(Ms now, const Inputs &in, Reason reason);
    void finish(Ms now, const Inputs &in);
};
