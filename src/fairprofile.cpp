// Fair Profile 0.3 (test build): fairer criminal profile (temperament) in GTA VI 1.0.2.1 story mode.
//
// Rules:
//   1. Non-lethal is fine: a penalty whose victim is still alive (knocked out, hit, shot but not killed) doesn't count.
//      Killing still counts.
//   2. Bikers are exempt: no penalty for hitting or running over someone who was riding a bicycle, e-bike, scooter,
//      mobility scooter or motorcycle (within the last 30 seconds), even if it kills them.
//   Rewards, zero-weight events and the game's own tier steps always go through unchanged.
//
// How: every change to Jason's or Lucia's profile goes through one function, at 0x14451CE00 (ECX character key, EDX
// event, R8 pointer to the victim's 16-byte entity), reached from native 0x708516B9C4A33070 (character, event,
// victim). The plugin jumps from its first 15 bytes (no relative addresses in them) to a hook. A penalty (negative
// weight in the event table: the game's story tuning file, built in) is held there; a frame later, on the
// plugin's own script fiber where natives are safe, the plugin looks at the victim and either drops it or hands it
// back to the game through the same native, which then scores it as it would have.
//
// FairProfile.log, next to this .asi: every event with its weight, the victim, and what was decided; each score
// change. A plugin reload (Insert) takes the hook out. Riders are noticed best with ViceHook 0.14 or newer (it lists
// every ped, so riders are remembered before a hit); older ViceHook builds see the victim only from the hit on.
#include "natives.h"

#include <intrin.h>

#include <cstdarg>
#include <cstdio>
#include <cstring>

namespace {

char g_dir[MAX_PATH] = {};
char g_logPath[MAX_PATH] = {};

void logf(const char* fmt, ...) {
    char line[768];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    if (g_logPath[0]) {
        FILE* f = nullptr;
        if (fopen_s(&f, g_logPath, "a") == 0 && f) {
            SYSTEMTIME t;
            GetLocalTime(&t);
            fprintf(f, "%02d:%02d:%02d.%03d  %s\n", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, line);
            fclose(f);
        }
    }
    char tagged[800];
    snprintf(tagged, sizeof tagged, "[FairProfile] %s", line);
    logLine(tagged);
}

constexpr uint32_t kJason = 0x257E5BAC, kLucia = 0x2FE5AF54;  // joaat("jason"), joaat("lucia")
constexpr uint64_t kSubmitNative = 0x708516B9C4A33070ull;      // (int character, int event, Entity victim)
const char* who(uint32_t c) { return c == kJason ? "Jason" : c == kLucia ? "Lucia" : "?"; }

// Bicycles, e-bikes, scooters, mobility scooter, motorcycles: name64 of the model names (GET_ENTITY_MODEL's keys).
// From the game's vehicle catalog: bmx cruiser crusher erode lombike scorcher tribike, aphid eboost nimbe alvinov1
// avarus carbonrs cliffhanger double enduro esskey fcr lectro manchez nightblade2 pulsebike ragno sanchez sfb1000
// sovereign107 zombieb, mobilityscooter.
const uint64_t kRiderModels[] = {
    0x70D54E4D43616BCBull, 0xC90B5928E300DA7Full, 0x475005FA83394E3Eull, 0x80E3E11FE143AFD4ull, 0x51FE21298AB08763ull,
    0xB8A9409BD69C586Cull, 0xC6886898E7AAE4AFull, 0x64C00B97DCD65192ull, 0x8EA8FC103C513F9Aull, 0xA4E829B7E368EF47ull,
    0x303FCE14BF767611ull, 0x94A0AD092C470C9Dull, 0x736D06980A834213ull, 0x0664E3ECEF2012C2ull, 0xBBE573F0B7DA49A8ull,
    0xC63881012176A9D4ull, 0x87B6C9B709DD0B2Full, 0xC7F646CD87F9A2F4ull, 0x3E6C5CF47EB6609Dull, 0x502184DCCEADEC47ull,
    0xA31EFFE428B7274Cull, 0x036FE6FD0A3959A0ull, 0x5CC62112F58B4E42ull, 0x10D323D555AC74DBull, 0x074C429DDE950BC5ull,
    0x9E726DFFC8D22DECull, 0xABC6A0AF403D7B74ull, 0x3CBD42C50F146E14ull,
};
bool isRiderModel(uint64_t m) {
    for (uint64_t r : kRiderModels)
        if (r == m) return true;
    return false;
}

// ---- The event table (FairProfileEvents.txt: event, offset, weight, a, b, ticker, flags, flags) -----------------------
struct EventInfo {
    uint32_t id;
    float weight;
    int a, b;
    uint32_t ticker;
};
EventInfo g_events[1024];
int g_eventCount = 0;
bool g_eventsFromFile = false;

// The game's 563 events, built in (tools/events_to_inc.py); FairProfileEvents.txt beside the plugin overrides them.
const EventInfo kBuiltInEvents[] = {
#include "events.inc"
};

void loadEvents() {
    char path[MAX_PATH];
    snprintf(path, sizeof path, "%sFairProfileEvents.txt", g_dir);
    FILE* f = nullptr;
    if (fopen_s(&f, path, "r") != 0 || !f) {
        for (const EventInfo& e : kBuiltInEvents)
            if (g_eventCount < 1024) g_events[g_eventCount++] = e;
        return;
    }
    g_eventsFromFile = true;
    char line[256];
    while (g_eventCount < 1024 && fgets(line, sizeof line, f)) {
        unsigned id = 0, ticker = 0, off = 0;
        float w = 0;
        int a = 0, b = 0;
        if (sscanf_s(line, "0x%x\t+0x%x\t%f\t%d\t%d\t0x%x", &id, &off, &w, &a, &b, &ticker) == 6)
            g_events[g_eventCount++] = {id, w, a, b, ticker};
    }
    fclose(f);
}

const EventInfo* eventInfo(uint32_t id) {
    for (int i = 0; i < g_eventCount; ++i)
        if (g_events[i].id == id) return &g_events[i];
    return nullptr;
}

// ---- Riders seen lately ------------------------------------------------------------------------------------------------
struct Seen {
    Entity ped;
    DWORD when;
};
constexpr int kRiders = 256;
constexpr DWORD kRiderMemoryMs = 30000;
Seen g_riders[kRiders];
int g_nextRider = 0;

void rememberRider(Entity ped, DWORD now) {
    for (Seen& s : g_riders)
        if (s.ped == ped) {
            s.when = now;
            return;
        }
    g_riders[g_nextRider] = {ped, now};
    g_nextRider = (g_nextRider + 1) % kRiders;
}

bool wasRiding(Entity ped, DWORD now) {
    for (const Seen& s : g_riders)
        if (s.ped == ped && now - s.when <= kRiderMemoryMs) return true;
    return false;
}

// ---- The hook ------------------------------------------------------------------------------------------------------
// Calls are queued here (the hook runs inside the game's native call, where calling natives ourselves isn't safe) and
// dealt with from the plugin's own script fiber. Both run on the game's script thread, never at the same time.
struct Call {
    uint32_t character, event;
    Entity victim;
    bool hasVictim;
    bool held;  // a penalty, not passed on yet
    uint64_t caller;
};
constexpr int kQueue = 512;
Call g_queue[kQueue];
volatile LONG g_head = 0, g_tail = 0, g_dropped = 0;
bool g_replaying = false;  // set while the plugin hands a held penalty back to the game

uint8_t* g_base = nullptr;
uint8_t* g_target = nullptr;
uint8_t g_saved[15];
using Fn = void(__fastcall*)(uint64_t, uint64_t, uint64_t, uint64_t);
Fn g_original = nullptr;

void __fastcall hooked(uint64_t rcx, uint64_t rdx, uint64_t r8, uint64_t r9) {
    if (g_replaying) {  // our own hand-back: score it
        g_original(rcx, rdx, r8, r9);
        return;
    }
    const EventInfo* e = eventInfo((uint32_t)rdx);
    bool penalty = e && e->weight < 0.0f;
    LONG h = g_head;
    if (h - g_tail < kQueue) {
        Call& c = g_queue[h % kQueue];
        c.character = (uint32_t)rcx;
        c.event = (uint32_t)rdx;
        c.hasVictim = false;
        c.victim = Entity{};
        if (r8) {
            __try {
                memcpy(&c.victim, (const void*)r8, sizeof(Entity));
                c.hasVictim = c.victim.valid();
            } __except (EXCEPTION_EXECUTE_HANDLER) {
            }
        }
        c.held = penalty;
        c.caller = (uint64_t)((uint8_t*)_ReturnAddress() - g_base);
        g_head = h + 1;
    } else {
        g_dropped = g_dropped + 1;
        penalty = false;  // no room to hold it: let the game have it
    }
    if (!penalty) g_original(rcx, rdx, r8, r9);
}

const uint8_t kPrologue[15] = {0x56, 0x57, 0x48, 0x83, 0xEC, 0x28, 0x4C, 0x89, 0xC6, 0x89, 0xD7, 0x89, 0x54, 0x24, 0x24};

uint8_t* findPrologue(uint8_t* base) {
    auto dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
    auto nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt);
    for (int i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++s) {
        if (memcmp(s->Name, ".text", 6) != 0) continue;
        uint8_t* p = base + s->VirtualAddress;
        size_t n = s->Misc.VirtualSize;
        uint8_t* found = nullptr;
        int count = 0;
        for (size_t k = 0; k + sizeof kPrologue <= n; ++k) {
            if (p[k] == 0x56 && memcmp(p + k, kPrologue, sizeof kPrologue) == 0) {
                if (!count) found = p + k;
                ++count;
            }
        }
        return count == 1 ? found : nullptr;
    }
    return nullptr;
}

void writeAbsJump(uint8_t* at, const void* to) {  // jmp qword ptr [rip+0]; dq to   (14 bytes)
    at[0] = 0xFF;
    at[1] = 0x25;
    memset(at + 2, 0, 4);
    memcpy(at + 6, &to, 8);
}

bool install() {
    g_target = findPrologue(g_base);
    if (!g_target) return false;
    auto tramp = static_cast<uint8_t*>(VirtualAlloc(nullptr, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    if (!tramp) return false;
    memcpy(tramp, g_target, 15);              // the 15 bytes we cover, unchanged (no relative addresses in them)
    writeAbsJump(tramp + 15, g_target + 15);  // then on into the rest of the function
    g_original = reinterpret_cast<Fn>(tramp);
    memcpy(g_saved, g_target, 15);
    DWORD old = 0;
    if (!VirtualProtect(g_target, 15, PAGE_EXECUTE_READWRITE, &old)) return false;
    writeAbsJump(g_target, reinterpret_cast<void*>(&hooked));
    g_target[14] = 0x90;
    DWORD dummy = 0;
    VirtualProtect(g_target, 15, old, &dummy);
    FlushInstructionCache(GetCurrentProcess(), g_target, 15);
    return true;
}

void handBack(const Call& c) {
    g_replaying = true;
    vh::invoke<void>(kSubmitNative, (int)c.character, (int)c.event, c.victim);
    g_replaying = false;
}

// ---- Looking at victims and riders (from the fiber) ----------------------------------------------------------------------
uint64_t modelKey(Entity e) { return vh::invoke<uint64_t>(0x6DEF2C9A2589560Cull, e); }  // GET_ENTITY_MODEL, all 64 bits

bool ridingNow(Entity ped) {
    if (PED::IS_PED_ON_ANY_BIKE(ped)) return true;
    Entity veh = PED::GET_VEHICLE_PED_IS_USING(ped, FALSE);
    return veh.valid() && ENTITY::DOES_ENTITY_EXIST(veh) && isRiderModel(modelKey(veh));
}

// ViceHook 0.14+: list every ped, and remember the riders, so a rider thrown off before the penalty still counts.
using WorldGetAll = int (*)(int, Entity*, int);
WorldGetAll g_worldGetAll = nullptr;
Entity g_peds[1024];

void scanRiders(DWORD now) {
    if (!g_worldGetAll) return;
    int n = g_worldGetAll(VH_WORLD_PEDS, g_peds, 1024);
    if (n < 0) return;
    if (n > 1024) n = 1024;
    for (int i = 0; i < n; ++i)
        if (g_peds[i].valid() && ridingNow(g_peds[i])) rememberRider(g_peds[i], now);
}

// Decide a held penalty: drop it (the reason) or hand it back (nullptr).
const char* exemption(const Call& c, DWORD now, char* about, size_t cap) {
    if (!c.hasVictim) {
        snprintf(about, cap, "no victim");
        return nullptr;
    }
    Entity v = c.victim;
    if (!ENTITY::DOES_ENTITY_EXIST(v) || !ENTITY::IS_ENTITY_A_PED(v)) {
        snprintf(about, cap, "victim gone or not a ped");
        return nullptr;
    }
    bool riding = ridingNow(v);
    if (riding) rememberRider(v, now);
    bool rider = riding || wasRiding(v, now);
    int health = ENTITY::GET_ENTITY_HEALTH(v);
    bool dead = PED::IS_PED_DEAD_OR_DYING(v, TRUE) != 0 || health <= 0;
    bool ko = PED::WAS_PED_KNOCKED_OUT(v) != 0;
    bool phone = PED::IS_PED_RUNNING_MOBILE_PHONE_TASK(v, TRUE) != 0 || PED::IS_PED_RUNNING_MOBILE_PHONE_TASK(v, FALSE) != 0;
    snprintf(about, cap, "victim %016llX health %d%s%s%s%s", (unsigned long long)modelKey(v), health, dead ? " dead" : "",
             ko ? " knocked-out" : "", phone ? " on-phone" : "", rider ? (riding ? " riding" : " was-riding") : "");
    if (rider) return "a biker";
    if (!dead) return "non-lethal";
    return nullptr;
}

void uninstall() {
    if (!g_target || !g_original) return;
    // Penalties still held get their decision first.
    while (g_tail != g_head) {
        Call c = g_queue[g_tail % kQueue];
        g_tail = g_tail + 1;
        char about[300];
        if (c.held && !exemption(c, GetTickCount(), about, sizeof about)) handBack(c);
    }
    DWORD old = 0;
    if (VirtualProtect(g_target, 15, PAGE_EXECUTE_READWRITE, &old)) {
        memcpy(g_target, g_saved, 15);
        DWORD dummy = 0;
        VirtualProtect(g_target, 15, old, &dummy);
        FlushInstructionCache(GetCurrentProcess(), g_target, 15);
        logf("hook taken out");
    }
    // The trampoline stays allocated: a call already inside it must be able to finish.
}

float scoreOf(uint32_t character) { return vh::invoke<float>(0xDBC5FD94E329B1B7ull, (int)character); }  // Kerosene's notes

void scriptMain() {
    loadEvents();
    logf("0.3 loaded (ViceHook %06X, game %u): %d events (%s)", getHookVersion(), getGameVersion(), g_eventCount,
         g_eventsFromFile ? "from FairProfileEvents.txt" : "built in");
    if (HMODULE vh = GetModuleHandleW(L"ViceHook.dll"))
        g_worldGetAll = reinterpret_cast<WorldGetAll>(GetProcAddress(vh, "worldGetAll"));
    logf(g_worldGetAll ? "riders: remembered from every ped in the world" : "riders: seen from the hit on (this ViceHook can't list peds)");
    g_base = static_cast<uint8_t*>(getGameBase());
    bool ok = false;
    if (g_eventCount > 0) {
        __try {
            ok = g_base && install();
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            ok = false;
        }
    }
    if (!ok) {
        logf(g_eventCount ? "couldn't find the scoring function (not build 1.0.2.1?): nothing hooked"
                          : "no events: nothing hooked");
        showNotification("Fair Profile: not active (see FairProfile.log)");
        for (;;) WAIT(1000);
    }
    logf("hooked the scoring function at game+%llX", (unsigned long long)(g_target - g_base));
    showNotification("Fair Profile 0.3: non-lethal hits and bikers don't count against your profile");

    float lastJ = scoreOf(kJason), lastL = scoreOf(kLucia);
    logf("scores now: Jason %.2f, Lucia %.2f", lastJ, lastL);
    LONG dropped = 0;
    DWORD lastScan = 0;
    for (;;) {
        DWORD now = GetTickCount();
        while (g_tail != g_head) {
            Call c = g_queue[g_tail % kQueue];
            g_tail = g_tail + 1;
            const EventInfo* e = eventInfo(c.event);
            char about[300] = "";
            const char* why = nullptr;
            if (c.held) {
                why = exemption(c, now, about, sizeof about);
                if (!why) handBack(c);
            } else if (c.hasVictim && ENTITY::DOES_ENTITY_EXIST(c.victim) && ENTITY::IS_ENTITY_A_PED(c.victim) &&
                       ridingNow(c.victim)) {
                rememberRider(c.victim, now);  // a rider in a reward or neutral event: remember for later hits
            }
            const char* what = !c.held ? "passed" : why ? "DROPPED" : "counted";
            if (e)
                logf("%s event 0x%08X weight %+.2f: %s%s%s%s", who(c.character), c.event, e->weight, what,
                     why ? " (" : "", why ? why : "", why ? ")" : "");
            else
                logf("%s event 0x%08X (not in the table): %s", who(c.character), c.event, what);
            if (about[0]) logf("    %s", about);
        }
        if (g_dropped != dropped) {
            logf("%ld calls passed on without a look (queue full)", g_dropped - dropped);
            dropped = g_dropped;
        }
        if (now - lastScan >= 250) {
            lastScan = now;
            scanRiders(now);
        }
        float j = scoreOf(kJason), l = scoreOf(kLucia);
        if (j != lastJ) logf("score Jason %.2f -> %.2f (%+.2f)", lastJ, j, j - lastJ);
        if (l != lastL) logf("score Lucia %.2f -> %.2f (%+.2f)", lastL, l, l - lastL);
        lastJ = j;
        lastL = l;
        WAIT(0);
    }
}

}  // namespace

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        char path[MAX_PATH];
        DWORD n = GetModuleFileNameA(module, path, MAX_PATH);
        if (n && n < MAX_PATH) {
            if (char* slash = strrchr(path, '\\')) {
                *(slash + 1) = 0;
                strncpy_s(g_dir, path, _TRUNCATE);
                snprintf(g_logPath, sizeof g_logPath, "%sFairProfile.log", g_dir);
            }
        }
        unloadHandlerRegister(module, uninstall);
        scriptRegister(module, scriptMain);
    } else if (reason == DLL_PROCESS_DETACH) {
        scriptUnregister(module);
    }
    return TRUE;
}
