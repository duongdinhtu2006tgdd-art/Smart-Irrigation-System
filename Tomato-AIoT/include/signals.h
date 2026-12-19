#pragma once
#include "control.h"
#include <stddef.h>

Soil measure(const uint16_t samples[16], const Config &c, Ms now, uint32_t sample);
bool readPi(const char *json, Ms now, Vision &out);
struct Line {
    char text[224] = {};
    unsigned len = 0;
    bool dropping = false;
    Ms first = 0;
    bool feed(char c, Ms now);
};
struct Command {
    char id[25] = {};
    Ms until = 0;
    uint32_t ml = 0;
    uint32_t session = 0;
    bool stop = false;
};
bool decodeCommand(const char *text, Ms now, uint32_t session, uint32_t &last, Command &out);
