#pragma once
#include <stdint.h>

namespace board {
constexpr uint8_t SOIL = 34, DHT = 25, FLOW = 27, RELAY = 26, PI_RX = 16, PI_TX = 17;
constexpr uint32_t BAUD = 115200, MIN_PULSE_US = 1000;
constexpr uint32_t SOIL_MS = 2000, AIR_MS = 2500;
constexpr int MAX_SPAN = 280; // reject noisy ADC batches (12 bit), tune on actual probe
} // namespace board
#if __has_include("local.h")
#include "local.h"
#else
#define WIFI_NAME ""
#define WIFI_PASSWORD ""
#define WS_URI ""
#define DEVICE_SECRET ""
#endif
