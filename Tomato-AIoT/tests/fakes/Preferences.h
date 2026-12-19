#pragma once
#include <map>
#include <string>
#include <cstring>
extern std::map<std::string, std::string> flash;
struct Preferences {
    bool begin(const char *, bool) { return true; }
    bool isKey(const char *k) { return flash.count(k) > 0; }
    unsigned putBytes(const char *k, const void *d, unsigned n) {
        flash[k] = std::string((const char *)d, n);
        return n;
    }
    unsigned getBytes(const char *k, void *d, unsigned n) {
        if (!isKey(k) || flash[k].size() != n)
            return 0;
        memcpy(d, flash[k].data(), n);
        return n;
    }
    unsigned getUInt(const char *k, unsigned fallback) {
        unsigned x;
        return getBytes(k, &x, 4) ? x : fallback;
    }
    unsigned putUInt(const char *k, unsigned v) { return putBytes(k, &v, 4); }
    bool remove(const char *k) { return flash.erase(k) > 0; }
};
