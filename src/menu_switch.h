// On/off settings, shown in the menus the player has:
//   ViceMenu > Plugins (ViceHook's menu pages, ViceHook 0.12.0 and newer; looked up, so older ones just don't get it)
//   Kerosene > Addons  (Kerosene's addon API; Kerosene finds the plugin by the three exports at the end)
// Include it once. Define kMenuMod, kMenuSwitches and kMenuSwitchCount, call menuSwitchAdd() when the script starts and
// menuSwitchSync() after a setting changed some other way.
#pragma once
#include <windows.h>
#include <cstdio>
#include "main.h"
#include "../sdk/kerosene/kerosene_addon.h"
#include "kerosene_off.h"
#include <string>

struct MenuMod {
    const char *id, *name, *version;  // its Kerosene addon id, its name (the page's title), its version
};
struct MenuSwitch {
    const char *label, *description;
    bool (*get)();         // the setting now (read from the settings file, if that hasn't happened yet)
    void (*set)(bool on);  // the player changed it: use it and save it. On the script thread
};
constexpr int kMaxMenuSwitches = 4;
extern const MenuMod kMenuMod;
extern const MenuSwitch kMenuSwitches[];
extern const int kMenuSwitchCount;  // at most kMaxMenuSwitches

namespace menuswitch {
inline int g_page = 0, g_item[kMaxMenuSwitches] = {-1, -1, -1, -1};
inline BOOL (*g_itemSet)(int, int, int) = nullptr;
inline const KeroseneApiV1* g_kero = nullptr;
inline KeroItem g_keroItem[kMaxMenuSwitches] = {};
inline bool g_keroTicks = false;  // Kerosene calls us every frame: its items are changed there, on its own fiber
inline int g_keroWant[kMaxMenuSwitches] = {-1, -1, -1, -1};  // the value each switch should get there; -1: nothing to do
}  // namespace menuswitch

inline void menuSwitchSync() {
    using namespace menuswitch;
    const KeroseneApiV1* const kero = g_kero;  // read once: menuSwitchLeave() can come from another thread (VISE)
    for (int i = 0; i < kMenuSwitchCount; ++i) {
        const int on = kMenuSwitches[i].get() ? 1 : 0;
        if (g_itemSet && g_page > 0 && g_item[i] >= 0) g_itemSet(g_page, g_item[i], on);
        if (g_keroTicks) g_keroWant[i] = on;
        else if (kero && g_keroItem[i]) kero->item_set_toggle(kero->context, g_keroItem[i], on);
    }
}

// Before the plugin goes: Kerosene notices that only once a second, and would call our tick until then. It counts that as a
// fault, and switches an addon off after a few.
inline void menuSwitchLeave() {
    using namespace menuswitch;
    const KeroseneApiV1* kero = g_kero;
    g_kero = nullptr;
    g_keroTicks = false;
    __try {
        if (kero) kero->register_tick(kero->context, nullptr, nullptr);
    } __except (EXCEPTION_EXECUTE_HANDLER) {  // Kerosene went first
    }
}

inline void menuSwitchUsed(int i, bool on) {
    if (i < 0 || i >= kMenuSwitchCount) return;
    if (on != kMenuSwitches[i].get()) kMenuSwitches[i].set(on);
    menuSwitchSync();  // the other menu's switch too
}

// ViceMenu's page. False: this ViceHook has no menu pages.
inline bool menuSwitchAdd(HMODULE self) {
    using namespace menuswitch;
    HMODULE vh = GetModuleHandleW(L"ViceHook.dll");
    if (!vh) return false;
    auto pageAdd = reinterpret_cast<int (*)(HMODULE, const char*)>(GetProcAddress(vh, "menuPageAdd"));
    auto itemAdd = reinterpret_cast<int (*)(int, const VhMenuItem*)>(GetProcAddress(vh, "menuItemAdd"));
    g_itemSet = reinterpret_cast<BOOL (*)(int, int, int)>(GetProcAddress(vh, "menuItemSet"));
    if (!pageAdd || !itemAdd || (g_page = pageAdd(self, kMenuMod.name)) <= 0) return false;
    bool all = true;
    for (int i = 0; i < kMenuSwitchCount; ++i) {
        VhMenuItem it{};
        it.size = sizeof it;
        it.kind = VH_ITEM_TOGGLE;
        it.label = kMenuSwitches[i].label;
        it.value = kMenuSwitches[i].get() ? 1 : 0;
        it.max = it.step = 1;
        it.callback = [](int, int, int value, void* user) { menuSwitchUsed((int)(intptr_t)user, value != 0); };
        it.ctx = reinterpret_cast<void*>((intptr_t)i);
        g_item[i] = itemAdd(g_page, &it);
        all &= g_item[i] >= 0;
        for (std::string left = kMenuSwitches[i].description; !left.empty();) {  // ViceMenu doesn't wrap: about 44 letters fit
            size_t n = left.size() > 44 ? left.rfind(' ', 44) : left.size();
            if (n == std::string::npos) n = left.size();
            const std::string line = left.substr(0, n);
            left.erase(0, n + 1);
            VhMenuItem info{};
            info.size = sizeof info;
            info.kind = VH_ITEM_INFO;
            info.label = line.c_str();
            itemAdd(g_page, &info);
        }
    }
    return all;
}

extern "C" {
KEROSENE_EXPORT int32_t KEROSENE_CALL kerosene_addon_info(KeroseneAddonInfoV1* out) {
    out->abi_major = KEROSENE_ADDON_ABI_MAJOR;
    out->abi_minor = 0;
    snprintf(out->id, sizeof out->id, "%s", kMenuMod.id);
    snprintf(out->name, sizeof out->name, "%s", kMenuMod.name);
    snprintf(out->version, sizeof out->version, "%s", kMenuMod.version);
    return KEROSENE_OK;
}

KEROSENE_EXPORT int32_t KEROSENE_CALL kerosene_addon_init(const KeroseneApiV1* api) {
    if (api->abi_major != KEROSENE_ADDON_ABI_MAJOR) return KEROSENE_UNSUPPORTED_ABI;
    using namespace menuswitch;
    g_kero = api;
    kerooff::set(false);
    kerooff::g_clean = KEROSENE_API_HAS(api, get_state) && (api->get_state(api->context) & KEROSENE_STATE_CLEAN_MODE);
    const KeroMenu menu = api->menu_create(api->context, kMenuMod.name);
    for (int i = 0; i < kMenuSwitchCount; ++i)
        g_keroItem[i] = api->add_toggle(
            api->context, menu, kMenuSwitches[i].label, kMenuSwitches[i].description, kMenuSwitches[i].get() ? 1 : 0,
            [](void* user, int32_t value) { menuSwitchUsed((int)(intptr_t)user, value != 0); }, reinterpret_cast<void*>((intptr_t)i));
    g_keroTicks = api->register_tick(api->context, [](void*, double) {
        const KeroseneApiV1* const k = g_kero;
        kerooff::g_clean = k && KEROSENE_API_HAS(k, get_state) && (k->get_state(k->context) & KEROSENE_STATE_CLEAN_MODE);
        for (int i = 0; i < kMenuSwitchCount; ++i) {
            const KeroseneApiV1* const kero = g_kero;
            if (g_keroWant[i] < 0 || !kero || !g_keroItem[i]) continue;
            kero->item_set_toggle(kero->context, g_keroItem[i], g_keroWant[i]);
            g_keroWant[i] = -1;
        }
    }, nullptr) == KEROSENE_OK;
    return KEROSENE_OK;
}

KEROSENE_EXPORT void KEROSENE_CALL kerosene_addon_shutdown(void) {
    menuswitch::g_kero = nullptr;
    menuswitch::g_keroTicks = false;
    kerooff::g_clean = false;
    kerooff::set(true);  // switched off or removed
    for (int i = 0; i < kMaxMenuSwitches; ++i) {
        menuswitch::g_keroItem[i] = 0;
        menuswitch::g_keroWant[i] = -1;
    }
}
}
