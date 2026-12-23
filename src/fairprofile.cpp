// Fair Profile 0.5.2: fairer criminal profile (temperament) in GTA VI 1.0.2.1 story mode.
//
// Rules:
//   1. Non-lethal is fine: a penalty whose victim is still alive (knocked out, hit, shot but not killed) doesn't count.
//      Killing still counts.
//   2. Bikers are exempt: no penalty for hitting or running over someone who was riding a bicycle, e-bike, scooter,
//      mobility scooter or motorcycle (within the last 2 minutes), even if it kills them.
//   3. ACAB (FairProfile.ini, off unless you turn it on): no penalty for killing cops, anyone in the game's COP group.
//   4. The game's whole-tier drops only count if a penalty counted in the last 5 minutes.
//   5. When Jason and Lucia are together the game gives the other one the same penalty: one that was dropped is dropped there too.
//   Rewards and other zero-weight events always go through unchanged.
//
// How: every change to Jason's or Lucia's profile goes through one function, at 0x14451CE00 (ECX character key, EDX
// event, R8 pointer to the victim's 16-byte entity), reached from native 0x708516B9C4A33070 (character, event,
// victim). The plugin jumps from its first 15 bytes (no relative addresses in them) to a hook. A penalty (negative
// weight in the event table: the game's story tuning file, built in) is held there; a frame later, on the
// plugin's own script fiber where natives are safe, the plugin looks at the victim and either drops it or hands it
// back to the game through the same native, which then scores it as it would have.
//
// FairProfile.log, next to this .asi: every event with its weight, the victim, and what was decided; each score
// change. A plugin reload (Insert) takes the hook out. Riders and cops nearby are remembered from before a hit
// (every ped from ViceHook 0.14's worldGetAll, or, where that can't, from the game's own search around the player).
#include "natives.h"

#include <intrin.h>

#include <cstdarg>
#include <cstdio>
#include <cstring>

#include "files.h"
#include "menu_switch.h"

namespace {

void logf(const char* fmt, ...) {
    char line[768];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    if (FILE* f = files::open(L"FairProfile.log", L"a")) {
        SYSTEMTIME t;
        GetLocalTime(&t);
        fprintf(f, "%02d:%02d:%02d.%03d  %s\n", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, line);
        fclose(f);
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
int g_eventsFromFile = 0;

// The game's 563 events, built in (tools/events_to_inc.py); lines of a
// FairProfileEvents.txt beside the plugin replace or add single ones.
const EventInfo kBuiltInEvents[] = {
#include "events.inc"
};

void loadEvents() {
    for (const EventInfo& e : kBuiltInEvents)
        if (g_eventCount < 1024) g_events[g_eventCount++] = e;
    FILE* f = files::open(L"FairProfileEvents.txt", L"r");
    if (!f) return;
    char line[256];
    while (fgets(line, sizeof line, f)) {
        unsigned id = 0, ticker = 0, off = 0;
        float w = 0;
        int a = 0, b = 0;
        if (sscanf_s(line, "0x%x\t+0x%x\t%f\t%d\t%d\t0x%x", &id, &off, &w, &a, &b, &ticker) != 6) continue;
        int i = 0;
        while (i < g_eventCount && g_events[i].id != id) ++i;
        if (i >= 1024) break;
        g_events[i] = {id, w, a, b, ticker};
        if (i == g_eventCount) ++g_eventCount;
        ++g_eventsFromFile;
    }
    fclose(f);
}

const EventInfo* eventInfo(uint32_t id) {
    for (int i = 0; i < g_eventCount; ++i)
        if (g_events[i].id == id) return &g_events[i];
    return nullptr;
}

// ---- Riders and cops seen lately ---------------------------------------------------------------------------------------
struct Seen {
    Entity ped;
    DWORD when;
};
constexpr DWORD kMemoryMs = 120000;  // knocked off, then run over a while later: still a biker
template <int N>
struct Memory {
    Seen seen[N];
    int next = 0;
    void remember(Entity ped, DWORD now) {
        for (Seen& s : seen)
            if (s.ped == ped) {
                s.when = now;
                return;
            }
        seen[next] = {ped, now};
        next = (next + 1) % N;
    }
    bool has(Entity ped, DWORD now) const {
        for (const Seen& s : seen)
            if (s.ped == ped && now - s.when <= kMemoryMs) return true;
        return false;
    }
};
Memory<256> g_riders;
Memory<256> g_cops;

// ---- Settings (FairProfile.ini, read again whenever it's saved) ------------------------------------------------------------
bool g_acab = false;
HMODULE g_module = nullptr;

// True when the file was new or changed.
bool readSettings() {
    static FILETIME last = {};
    static bool first = true;
    static const wchar_t kIni[] = L"FairProfile.ini";
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!files::info(kIni, &a)) {
        if (!first) return false;
        if (FILE* f = files::open(kIni, L"w")) {
            fputs("; Fair Profile. You can change this while you play: save the file and it counts right away.\n"
                  "[FairProfile]\n"
                  "; ACAB: yes = killing cops doesn't count against your Criminal Profile either. no = it does, as in the game.\n"
                  "acab=no\n", f);
            fclose(f);
        }
        if (!files::info(kIni, &a)) {
            first = false;
            return false;
        }
    }
    if (!first && CompareFileTime(&a.ftLastWriteTime, &last) == 0) return false;
    first = false;
    last = a.ftLastWriteTime;
    const std::wstring v = files::iniText(kIni, L"FairProfile", L"acab", L"no");
    g_acab = !v.empty() && (wcschr(L"yY1tT", v[0]) || _wcsnicmp(v.c_str(), L"on", 2) == 0);
    return true;
}

// Written back when a menu's switch changes it (the comments in the file stay).
void saveAcab() {
    if (files::iniWrite(L"FairProfile.ini", L"FairProfile", L"acab", g_acab ? L"yes" : L"no")) return;
    logf("couldn't save FairProfile.ini (error %lu)", GetLastError());
    showNotification("Fair Profile: couldn't save the setting (read-only folder?). It counts until you close the game.");
}

// ---- Whole-tier drops ----------------------------------------------------------------------------------------------
// Four events have no weight but take the profile down a whole tier at once (1.25 -> -25, seen 5 s after a non-lethal hit
// with nobody killed). They count only when something else did lately; without this, non-lethal wasn't free after all.
bool tierDrop(uint32_t event) {
    return event == 0x6D9937B9u || event == 0x2EA3ED76u || event == 0x414F429Cu || event == 0xA884AB67u;
}
constexpr DWORD kLatelyMs = 5 * 60 * 1000;
DWORD g_counted[2] = {};  // when a penalty last counted: Jason, Lucia (0: not since the start)
DWORD& countedAt(uint32_t character) { return g_counted[character == (uint32_t)kLucia]; }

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
bool g_off = false;        // unloaded, but a hook had to stay: everything goes straight to the game
bool g_replaying = false;  // set while the plugin hands a held penalty back to the game

uint8_t* g_base = nullptr;
uint8_t* g_target = nullptr;
uint8_t g_saved[15];
using Fn = void(__fastcall*)(uint64_t, uint64_t, uint64_t, uint64_t);
Fn g_original = nullptr;

void __fastcall hooked(uint64_t rcx, uint64_t rdx, uint64_t r8, uint64_t r9) {
    if (g_replaying || g_off) {  // our own hand-back, or the plugin is on its way out: score it
        g_original(rcx, rdx, r8, r9);
        return;
    }
    const EventInfo* e = eventInfo((uint32_t)rdx);
    bool penalty = (e && e->weight < 0.0f) || tierDrop((uint32_t)rdx);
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

// The second way in: native 0x4049F64BD9922282 (character, event, float amount) -> 0x14451CE40, which scores an event
// with the amount the script gives instead of the table's weight. Seen for two things: story scripts (one pushed Lucia from
// 2.5 to exactly -25), and the copy for the partner: when the two are together, the other one gets the same event 0.04 to
// 0.16 s later. A copy of a penalty that was just dropped is dropped too, one copy for each. Everything else passes.
struct Dropped {
    uint32_t character, event;
    DWORD when;
};
Dropped g_lastDropped[16] = {};
int g_nextDropped = 0;
constexpr DWORD kCopyMs = 1000;
void rememberDropped(uint32_t character, uint32_t event, DWORD now) {
    g_lastDropped[g_nextDropped] = {character, event, now};
    g_nextDropped = (g_nextDropped + 1) % 16;
}
bool copyOfDropped(uint32_t character, uint32_t event, DWORD now) {
    for (Dropped& d : g_lastDropped)
        if (d.event == event && d.character && d.character != character && now - d.when <= kCopyMs) {
            d = {};
            return true;
        }
    return false;
}
const uint8_t kPrologue2[17] = {0x56, 0x48, 0x83, 0xEC, 0x30, 0xC5, 0xF8, 0x29, 0x74, 0x24,
                                0x20, 0xC5, 0xF8, 0x28, 0xF2, 0x89, 0xD6};
uint8_t* g_target2 = nullptr;
uint8_t g_saved2[17];
using Fn2 = void(__fastcall*)(uint64_t, uint64_t, float);
Fn2 g_original2 = nullptr;
struct AmountCall {
    uint32_t character, event;
    float amount;
    bool dropped;
};
AmountCall g_amounts[64];
volatile LONG g_aHead = 0, g_aTail = 0;

void __fastcall hooked2(uint64_t rcx, uint64_t rdx, float amount) {
    const uint32_t character = (uint32_t)rcx, event = (uint32_t)rdx;
    const DWORD now = GetTickCount();
    const bool drop = !g_off && (amount < 0.0f || tierDrop(event)) && copyOfDropped(character, event, now);
    LONG h = g_aHead;
    if (!g_off && h - g_aTail < 64) {
        g_amounts[h % 64] = {character, event, amount, drop};
        g_aHead = h + 1;
    }
    if (drop) return;
    if (amount < 0.0f) countedAt(character) = now ? now : 1;
    g_original2(rcx, rdx, amount);
}

const uint8_t kPrologue[15] = {0x56, 0x57, 0x48, 0x83, 0xEC, 0x28, 0x4C, 0x89, 0xC6, 0x89, 0xD7, 0x89, 0x54, 0x24, 0x24};

uint8_t* findBytes(uint8_t* base, const uint8_t* bytes, size_t len) {
    auto dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
    auto nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt);
    for (int i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++s) {
        if (memcmp(s->Name, ".text", 6) != 0) continue;
        uint8_t* p = base + s->VirtualAddress;
        size_t n = s->Misc.VirtualSize;
        uint8_t* found = nullptr;
        int count = 0;
        for (size_t k = 0; k + len <= n; ++k) {
            if (p[k] == bytes[0] && memcmp(p + k, bytes, len) == 0) {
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

// The amount path's start isn't unique by its first bytes (14 functions share them), so it's found through its native's
// handler: the handler's tail loads the native's id (mov rcx, 0x4049F64BD9922282), and a little before that it calls
// the function after mov edx,[rax+8] (8B 50 08 E8 rel32). The call's target must start with kPrologue2.
uint8_t* findAmountPath(uint8_t* base) {
    static const uint8_t id[10] = {0x48, 0xB9, 0x82, 0x22, 0x92, 0xD9, 0x4B, 0xF6, 0x49, 0x40};
    uint8_t* at = findBytes(base, id, sizeof id);
    if (!at) return nullptr;
    for (uint8_t* p = at - 4; p > at - 0x60; --p) {
        if (p[0] == 0x8B && p[1] == 0x50 && p[2] == 0x08 && p[3] == 0xE8) {
            int32_t rel;
            memcpy(&rel, p + 4, 4);
            uint8_t* target = p + 8 + rel;
            __try {
                return memcmp(target, kPrologue2, sizeof kPrologue2) == 0 ? target : nullptr;
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                return nullptr;
            }
        }
    }
    return nullptr;
}

// Jumps from TARGET's first LEN bytes (no relative addresses in them) to HOOK; *ORIGINAL calls the function as it was.
// False: nothing was changed.
bool hookAt(uint8_t* target, size_t len, const void* hook, void** original, uint8_t* saved) {
    auto tramp = static_cast<uint8_t*>(VirtualAlloc(nullptr, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    if (!tramp) return false;
    memcpy(tramp, target, len);
    writeAbsJump(tramp + len, target + len);
    DWORD old = 0;
    if (!VirtualProtect(target, len, PAGE_EXECUTE_READWRITE, &old)) {
        VirtualFree(tramp, 0, MEM_RELEASE);
        return false;
    }
    *original = tramp;
    memcpy(saved, target, len);
    writeAbsJump(target, hook);
    for (size_t i = 14; i < len; ++i) target[i] = 0x90;
    DWORD dummy = 0;
    VirtualProtect(target, len, old, &dummy);
    FlushInstructionCache(GetCurrentProcess(), target, len);
    return true;
}

// Puts the first bytes back, if our jump is still there. False: another mod has put its own over it since (putting ours
// back would undo theirs, and theirs still leads here), or the page can't be written.
bool unhookAt(uint8_t* target, size_t len, const void* hook, const uint8_t* saved) {
    uint8_t ours[14];
    writeAbsJump(ours, hook);
    DWORD old = 0;
    if (memcmp(target, ours, sizeof ours) != 0 || !VirtualProtect(target, len, PAGE_EXECUTE_READWRITE, &old)) return false;
    memcpy(target, saved, len);
    DWORD dummy = 0;
    VirtualProtect(target, len, old, &dummy);
    FlushInstructionCache(GetCurrentProcess(), target, len);
    return true;
}

constexpr uint32_t kBuild = 1794606036;  // Xbox Series 1.0.2.1

bool install() {
    uint8_t* score = findBytes(g_base, kPrologue, sizeof kPrologue);
    if (!score) return false;
    uint8_t* amount = findAmountPath(g_base);
    // In the known build the two are 0x40 apart. In another one, that has to be so too, or it may be some other function.
    if (getGameVersion() != kBuild && (!amount || amount - score != 0x40)) return false;
    if (!hookAt(score, sizeof kPrologue, reinterpret_cast<void*>(&hooked), reinterpret_cast<void**>(&g_original), g_saved))
        return false;
    g_target = score;
    if (amount && hookAt(amount, sizeof kPrologue2, reinterpret_cast<void*>(&hooked2),
                         reinterpret_cast<void**>(&g_original2), g_saved2))
        g_target2 = amount;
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

constexpr uint32_t kCopGroup = 0xA49E591C;  // joaat("COP"): police and SWAT are created in it (Kerosene's research)
bool isCop(Entity ped) { return (uint32_t)PED::GET_PED_RELATIONSHIP_GROUP_HASH(ped) == kCopGroup; }

// Every ped nearby. ViceHook 0.14+ lists them; under VISE its worldGetAll is there but only returns -1, so there (and with
// an older ViceHook) the game's own search is used: everything of a kind around a point, into an itemset.
using WorldGetAll = int (*)(int, Entity*, int);
WorldGetAll g_worldGetAll = nullptr;
Entity g_peds[1024];

int listPeds() {
    if (g_worldGetAll) {
        int n = g_worldGetAll(VH_WORLD_PEDS, g_peds, 1024);
        if (n >= 0) return n > 1024 ? 1024 : n;
        g_worldGetAll = nullptr;
        logf("this ViceHook can't list the peds: using the game's own search");
    }
    Ped me = PLAYER::PLAYER_PED_ID();
    if (!me.valid() || !ENTITY::DOES_ENTITY_EXIST(me)) return 0;
    int set = ITEMSET::CREATE_ITEMSET(TRUE);
    if (!ITEMSET::IS_ITEMSET_VALID(set)) return 0;
    vh::invoke<int>(0xF9ACE1E1A64A83B4ull, ENTITY::GET_ENTITY_COORDS(me, TRUE), 150.0f, set, 1);  // _GET_ENTITIES_NEAR_POINT, 1: peds
    int size = ITEMSET::GET_ITEMSET_SIZE(set), n = 0;
    for (int i = 0; i < size && n < 1024; ++i) {
        int item = ITEMSET::GET_INDEXED_ITEM_IN_ITEMSET(i, set);
        if (!item) continue;
        Entity e = vh::invoke<Entity>(0xBF98232BC004EAACull, item);  // _GET_PED_FROM_INDEXED_ITEM
        if (e.valid()) g_peds[n++] = e;
    }
    ITEMSET::DESTROY_ITEMSET(set);
    return n;
}

void scanPeds(DWORD now) {
    static bool said = false;
    int n = listPeds(), riders = 0, cops = 0;
    for (int i = 0; i < n; ++i) {
        if (!g_peds[i].valid() || !ENTITY::DOES_ENTITY_EXIST(g_peds[i])) continue;
        if (ridingNow(g_peds[i])) g_riders.remember(g_peds[i], now), ++riders;
        if (isCop(g_peds[i])) g_cops.remember(g_peds[i], now), ++cops;
    }
    if (!said && n > 1) {
        said = true;
        logf("watching the peds nearby: %d now, %d riding, %d cops", n, riders, cops);
    }
}

// Decide a held penalty: drop it (the reason) or hand it back (nullptr).
const char* exemption(const Call& c, DWORD now, char* about, size_t cap) {
    if (!c.hasVictim) {
        snprintf(about, cap, "no victim");
        return nullptr;
    }
    Entity v = c.victim;
    if (!ENTITY::DOES_ENTITY_EXIST(v) || !ENTITY::IS_ENTITY_A_PED(v)) {
        bool rider = g_riders.has(v, now), cop = g_cops.has(v, now);
        snprintf(about, cap, "victim gone or not a ped%s%s", rider ? " was-riding" : "", cop ? " cop" : "");
        return rider ? "a biker" : g_acab && cop ? "a cop" : nullptr;
    }
    bool riding = ridingNow(v);
    if (riding) g_riders.remember(v, now);
    bool rider = riding || g_riders.has(v, now);
    bool cop = isCop(v) || g_cops.has(v, now);
    int health = ENTITY::GET_ENTITY_HEALTH(v);
    bool dead = PED::IS_PED_DEAD_OR_DYING(v, TRUE) != 0 || health <= 0;
    bool ko = PED::WAS_PED_KNOCKED_OUT(v) != 0;
    bool phone = PED::IS_PED_RUNNING_MOBILE_PHONE_TASK(v, TRUE) != 0 || PED::IS_PED_RUNNING_MOBILE_PHONE_TASK(v, FALSE) != 0;
    snprintf(about, cap, "victim %016llX health %d%s%s%s%s%s", (unsigned long long)modelKey(v), health, dead ? " dead" : "",
             ko ? " knocked-out" : "", phone ? " on-phone" : "", rider ? (riding ? " riding" : " was-riding") : "", cop ? " cop" : "");
    if (rider) return "a biker";
    if (!dead) return "non-lethal";
    if (g_acab && cop) return "a cop";
    return nullptr;
}

// The same for every held call; remembers what counted.
const char* judge(const Call& c, DWORD now, char* about, size_t cap) {
    const char* why = exemption(c, now, about, cap);
    DWORD& at = countedAt(c.character);
    if (tierDrop(c.event)) return why ? why : at && now - at < kLatelyMs ? nullptr : "a whole tier, but nothing counted lately";
    if (!why) at = now ? now : 1;
    return why;
}

void uninstall() {
    if (!g_target) return;
    // Penalties still held get their decision first.
    while (g_tail != g_head) {
        Call c = g_queue[g_tail % kQueue];
        g_tail = g_tail + 1;
        char about[300];
        if (c.held && !judge(c, GetTickCount(), about, sizeof about)) handBack(c);
    }
    const bool out = unhookAt(g_target, sizeof kPrologue, reinterpret_cast<void*>(&hooked), g_saved);
    const bool out2 = !g_target2 || unhookAt(g_target2, sizeof kPrologue2, reinterpret_cast<void*>(&hooked2), g_saved2);
    if (out && out2) {
        logf("hooks taken out");
    } else {
        // Something still jumps here: this copy stays in memory, passing everything on, until the game is closed.
        g_off = true;
        HMODULE self = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN | GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                           reinterpret_cast<LPCWSTR>(&hooked), &self);
        scriptUnregister(g_module);
        logf("another mod changed the same function since: restart the game to use Fair Profile again");
    }
    // The trampoline stays allocated: a call already inside it must be able to finish.
}

float scoreOf(uint32_t character) { return vh::invoke<float>(0xDBC5FD94E329B1B7ull, (int)character); }  // Kerosene's notes

void scriptMain() {
    loadEvents();
    logf("0.5.2 loaded (ViceHook %06X, game %u): %d events (%d from FairProfileEvents.txt)", getHookVersion(), getGameVersion(),
         g_eventCount, g_eventsFromFile);
    if (HMODULE vh = GetModuleHandleW(L"ViceHook.dll"))
        g_worldGetAll = reinterpret_cast<WorldGetAll>(GetProcAddress(vh, "worldGetAll"));
    readSettings();
    logf("ACAB is %s (FairProfile.ini)", g_acab ? "on" : "off");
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
    logf("hooked the scoring function at game+%llX%s", (unsigned long long)(g_target - g_base),
         g_target2 ? ", and the amount path too" : " (the amount path wasn't found)");
    showNotification(g_acab ? "Fair Profile 0.5.2: non-lethal hits, bikers and cops don't count against your profile"
                            : "Fair Profile 0.5.2: non-lethal hits and bikers don't count against your profile");

    logf("ViceMenu page: %s", menuSwitchAdd(g_module) ? "added" : "this ViceHook has no menu pages");
    float lastJ = scoreOf(kJason), lastL = scoreOf(kLucia);
    logf("scores now: Jason %.2f, Lucia %.2f", lastJ, lastL);
    LONG dropped = 0;
    DWORD lastScan = 0, lastIni = GetTickCount(), lastEvent = 0;
    for (;;) {
        DWORD now = GetTickCount();
        while (g_tail != g_head) {
            Call c = g_queue[g_tail % kQueue];
            g_tail = g_tail + 1;
            lastEvent = now;
            const EventInfo* e = eventInfo(c.event);
            char about[300] = "";
            const char* why = nullptr;
            if (c.held) {
                why = judge(c, now, about, sizeof about);
                if (why) rememberDropped(c.character, c.event, now);
                else handBack(c);
            } else if (c.hasVictim && ENTITY::DOES_ENTITY_EXIST(c.victim) && ENTITY::IS_ENTITY_A_PED(c.victim) &&
                       ridingNow(c.victim)) {
                g_riders.remember(c.victim, now);  // a rider in a reward or neutral event: remember for later hits
            }
            const char* what = !c.held ? "passed" : why ? "DROPPED" : "counted";
            if (e)
                logf("%s event 0x%08X weight %+.2f: %s%s%s%s", who(c.character), c.event, e->weight, what,
                     why ? " (" : "", why ? why : "", why ? ")" : "");
            else
                logf("%s event 0x%08X (not in the table): %s", who(c.character), c.event, what);
            if (about[0]) logf("    %s", about);
        }
        while (g_aTail != g_aHead) {
            AmountCall a = g_amounts[g_aTail % 64];
            g_aTail = g_aTail + 1;
            lastEvent = now;
            logf("%s event 0x%08X with an amount from the script: %+.2f (%s)", who(a.character), a.event, a.amount,
                 a.dropped ? "the partner's copy of a dropped one: DROPPED" : "passed");
        }
        if (g_dropped != dropped) {
            logf("%ld calls passed on without a look (queue full)", g_dropped - dropped);
            dropped = g_dropped;
        }
        if (now - lastScan >= 250) {
            lastScan = now;
            scanPeds(now);
        }
        if (now - lastIni >= 1000) {
            lastIni = now;
            bool was = g_acab;
            if (readSettings() && g_acab != was) {
                logf("ACAB is %s now", g_acab ? "on" : "off");
                showNotification(g_acab ? "Fair Profile: ACAB on. Killing cops doesn't count." : "Fair Profile: ACAB off. Killing cops counts again.");
                menuSwitchSync();
            }
        }
        float j = scoreOf(kJason), l = scoreOf(kLucia);
        if (j != lastJ) logf("score Jason %.2f -> %.2f (%+.2f)", lastJ, j, j - lastJ);
        if (l != lastL) logf("score Lucia %.2f -> %.2f (%+.2f)", lastL, l, l - lastL);
        if ((j != lastJ || l != lastL) && now - lastEvent > 2000 && (g_counted[0] || g_counted[1])) {
            g_counted[0] = g_counted[1] = 0;  // changed by itself: another save was loaded, and what counted before it is gone
            logf("a save was loaded: starting over");
        }
        lastJ = j;
        lastL = l;
        WAIT(0);
    }
}

}  // namespace

// ---- The switch in ViceMenu and Kerosene ----------------------------------------------------------------------------
const MenuSwitch kMenuSwitch = {"io.github.darthpotato.fairprofile", "Fair Profile", "0.5.2", "ACAB",
                                "On: killing cops doesn't count against your Criminal Profile."};
bool menuSwitchGet() {
    readSettings();
    return g_acab;
}
void menuSwitchSet(bool on) {
    g_acab = on;
    saveAcab();
    readSettings();  // our own save isn't news
    logf("ACAB is %s now (menu)", g_acab ? "on" : "off");
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_module = module;
        files::init(module);
        unloadHandlerRegister(module, uninstall);
        scriptRegister(module, scriptMain);
    } else if (reason == DLL_PROCESS_DETACH) {
        scriptUnregister(module);
    }
    return TRUE;
}
