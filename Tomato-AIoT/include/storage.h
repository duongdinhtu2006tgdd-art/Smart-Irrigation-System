#pragma once
#include <Preferences.h>
#include "board.h"
#include "link.h"
struct Settings {
    uint32_t schema = 0x544f4d31;
    Config cfg;
    Mode mode = Mode::OFF;
    Reason fault = Reason::NONE;
};
class Store : public IO {
    static constexpr unsigned N = 16;
    Preferences nvs;
    Record records[N];
    char keys[N][5];
    int current = -1;
    unsigned scan = 0;

  public:
    Settings settings;
    bool ok = false;
    uint32_t lost = 0;
    void relay(bool on) override;
    bool persist(const Record &r) override;
    void lock(Reason r) override;
    bool open();
    bool save();
    Record pending() const;
    void acknowledge(const Receipt &a);
    unsigned count() const;
};
