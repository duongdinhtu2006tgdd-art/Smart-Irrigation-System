#pragma once
#include <stdint.h>
#include <cstdio>
#include <cstring>
enum { LOW = 0, HIGH = 1 };
extern int relayLevel;
inline void digitalWrite(int, int level) {
    relayLevel = level;
}
