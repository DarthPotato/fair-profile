// One on/off setting, shown in the menus the player has:
//   ViceMenu > Plugins (ViceHook's menu pages, ViceHook 0.12.0 and newer; looked up, so older ones just don't get it)
//   Kerosene > Addons  (Kerosene's addon API; Kerosene finds the plugin by the three exports at the end)
// Include it once. Define the three functions below, call menuSwitchAdd() when the script starts and menuSwitchSync()
// after the setting changed some other way.
#pragma once
#include <windows.h>
#include <cstdio>
#include "main.h"
#include "../sdk/kerosene/kerosene_addon.h"

struct MenuSwitch {
    const char *id, *name, *version;    // the mod: its Kerosene addon id, its name (the page's title), its version
    const char *label, *description;    // the switch
};
extern const MenuSwitch kMenuSwitch;
bool menuSwitchGet();          // the setting now (read from the settings file, if that hasn't happened yet)
void menuSwitchSet(bool on);   // the player changed it: use it and save it. On the script thread

namespace menuswitch {
inline int g_page = 0, g_item = -1;
inline BOOL (*g_itemSet)(int, int, int) = nullptr;
inline const KeroseneApiV1* g_kero = nullptr;
inline KeroItem g_keroItem = 0;
inline bool g_keroTicks = false;  // Kerosene calls us every frame: its items are changed there, on its own fiber
inline int g_keroWant = -1;      // the value its switch should get there; -1: nothing to do
}  // namespace menuswitch

inline void menuSwitchSync() {
    using namespace menuswitch;
    const int on = menuSwitchGet() ? 1 : 0;
    if (g_itemSet && g_page > 0 && g_item >= 0) g_itemSet(g_page, g_item, on);
    if (g_keroTicks) g_keroWant = on;
    else if (g_kero && g_keroItem) g_kero->item_set_toggle(g_kero->context, g_keroItem, on);
}

inline void menuSwitchUsed(bool on) {
    if (on != menuSwitchGet()) menuSwitchSet(on);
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
    if (!pageAdd || !itemAdd || (g_page = pageAdd(self, kMenuSwitch.name)) <= 0) return false;
    VhMenuItem it{};
    it.size = sizeof it;
    it.kind = VH_ITEM_TOGGLE;
    it.label = kMenuSwitch.label;
    it.value = menuSwitchGet() ? 1 : 0;
    it.max = it.step = 1;
    it.callback = [](int, int, int value, void*) { menuSwitchUsed(value != 0); };
    g_item = itemAdd(g_page, &it);
    VhMenuItem info{};
    info.size = sizeof info;
    info.kind = VH_ITEM_INFO;
    info.label = kMenuSwitch.description;
    itemAdd(g_page, &info);
    return g_item >= 0;
}

extern "C" {
KEROSENE_EXPORT int32_t KEROSENE_CALL kerosene_addon_info(KeroseneAddonInfoV1* out) {
    out->abi_major = KEROSENE_ADDON_ABI_MAJOR;
    out->abi_minor = 0;
    snprintf(out->id, sizeof out->id, "%s", kMenuSwitch.id);
    snprintf(out->name, sizeof out->name, "%s", kMenuSwitch.name);
    snprintf(out->version, sizeof out->version, "%s", kMenuSwitch.version);
    return KEROSENE_OK;
}

KEROSENE_EXPORT int32_t KEROSENE_CALL kerosene_addon_init(const KeroseneApiV1* api) {
    if (api->abi_major != KEROSENE_ADDON_ABI_MAJOR) return KEROSENE_UNSUPPORTED_ABI;
    using namespace menuswitch;
    g_kero = api;
    const KeroMenu menu = api->menu_create(api->context, kMenuSwitch.name);
    g_keroItem = api->add_toggle(api->context, menu, kMenuSwitch.label, kMenuSwitch.description, menuSwitchGet() ? 1 : 0,
                                 [](void*, int32_t value) { menuSwitchUsed(value != 0); }, nullptr);
    g_keroTicks = api->register_tick(api->context, [](void*, double) {
        if (g_keroWant < 0 || !g_kero || !g_keroItem) return;
        g_kero->item_set_toggle(g_kero->context, g_keroItem, g_keroWant);
        g_keroWant = -1;
    }, nullptr) == KEROSENE_OK;
    return KEROSENE_OK;
}

KEROSENE_EXPORT void KEROSENE_CALL kerosene_addon_shutdown(void) {
    menuswitch::g_kero = nullptr;
    menuswitch::g_keroItem = 0;
    menuswitch::g_keroTicks = false;
    menuswitch::g_keroWant = -1;
}
}
