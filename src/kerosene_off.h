// Kerosene's Off switch: Addon Settings, "Addons Enabled", and Remove in its Workshop. Kerosene only tells the ADDON to stop, by its shutdown
// call. The plugin is a script of ViceHook's too, and that one runs on: so the plugin has to stop itself.
// An addon that is already off gets no call at all when the game starts. So the plugin looks in Kerosene's own settings then (Kerosene\settings.ini:
// addons_enabled=0, or the addon's id in addon_disabled=; both are in Kerosene's ADDONS.md). Without Kerosene the plugin is on.
// Include it once, and define kerooff::id. Call set(false) from kerosene_addon_init and set(true) from kerosene_addon_shutdown (neither comes at a
// plugin reload), now() from the plugin's own script, and isOff() anywhere.
#pragma once
#include <windows.h>
#include <cstdlib>
#include <string>
#include "files.h"

namespace kerooff {
extern const char* const id;            // as in kerosene_addon_info
enum { kAsk, kOn, kOff, kOffAtStart };  // kAsk: Kerosene hasn't said anything, and its settings haven't been read yet
inline volatile LONG g_state = kAsk;
inline volatile bool g_clean = false;   // Kerosene's clean recording mode, noted by the addon's tick: nothing may be drawn over the game then

inline void set(bool off) { InterlockedExchange(&g_state, off ? kOff : kOn); }
inline bool isOff() { return g_state >= kOff; }
inline bool quiet() { return g_clean || isOff(); }  // no message that the player didn't ask for

inline std::string trim(const std::string& t) {
    const size_t a = t.find_first_not_of(" \t\r"), b = t.find_last_not_of(" \t\r");
    return a == std::string::npos ? "" : t.substr(a, b - a + 1);
}
// Is it off in Kerosene's settings? An addon always sits in the same folder as Kerosene.asi.
inline bool saved() {
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!files::info(L"Kerosene.asi", &a)) return false;
    FILE* const f = _wfsopen(files::path(L"Kerosene\\settings.ini").c_str(), L"rb", _SH_DENYNO);
    if (!f) return false;
    std::string all;
    char piece[4096];
    for (size_t n; all.size() < (1u << 20) && (n = fread(piece, 1, sizeof piece, f)) > 0;) all.append(piece, n);
    fclose(f);
    bool off = false;
    for (size_t i = 0; i < all.size();) {
        const size_t end = (std::min)(all.find('\n', i), all.size());
        const std::string line = all.substr(i, end - i);
        i = end + 1;
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = trim(line.substr(0, eq)), value = trim(line.substr(eq + 1));
        if (key == "addons_enabled" && !value.empty() && !atoi(value.c_str())) off = true;
        if (key == "addon_disabled")
            for (size_t j = 0; j < value.size();) {
                const size_t comma = (std::min)(value.find(',', j), value.size());
                if (trim(value.substr(j, comma - j)) == id) off = true;
                j = comma + 1;
            }
    }
    return off;
}
// For every frame: the settings are read once.
inline bool now() {
    static bool asked = false;
    if (!asked) {
        asked = true;
        if (g_state == kAsk && saved()) InterlockedCompareExchange(&g_state, kOffAtStart, kAsk);  // unless Kerosene has just said it
    }
    return isOff();
}
}  // namespace kerooff
