#pragma once
#include "signals.h"
struct Snapshot {
    Ms ms = 0;
    uint64_t boot = 0;
    Inputs in;
    Phase phase = Phase::INIT;
    Mode mode = Mode::OFF;
    Reason fault = Reason::NONE;
    Config cfg;
    Record current;
    float lpm = 0;
    uint32_t wait = 0, lost = 0, unsent = 0;
    bool storage = true;
};
struct Receipt {
    char id[21] = {};
    uint8_t revision = 0;
};
namespace Link {
bool start();
bool pop(Command &c);
bool valid(const Command &c, Ms now);
bool stored(Receipt &receipt);
void reply(const Command &c, const char *result);
void update(const Snapshot &s, const Record &oldest);
} // namespace Link
