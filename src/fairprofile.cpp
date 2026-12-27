// Fair Profile 0.5.4: fairer criminal profile (temperament) in GTA VI 1.0.2.1 story mode.
//
// Rules:
//   1. Non-lethal is fine for snitches: a penalty whose victim is still alive (knocked out, hit, shot but not killed) and
//      was on the phone within the last 2 minutes doesn't count. With "Snitches only" off that goes for everyone.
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
// (from the game's own search around the player, a few peds in each frame).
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
    static FILE* f = files::open(L"FairProfile.log", L"a");  // stays open: opening it takes longer than writing to it
    if (f) {
        SYSTEMTIME t;
        GetLocalTime(&t);
        fprintf(f, "%02d:%02d:%02d.%03d  %s\n", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, line);
        fflush(f);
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
        if (i >= 1024) continue;  // full: lines further down can still replace one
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
    bool has(Entity ped, DWORD now, DWORD within = kMemoryMs) const {
        for (const Seen& s : seen)
            if (s.ped == ped && now - s.when <= within) return true;
        return false;
    }
};
Memory<256> g_riders;
Memory<256> g_cops;
Memory<256> g_callers;  // on the phone lately

// ---- Settings (FairProfile.ini, read again whenever it's saved) ------------------------------------------------------------
struct Setting {
    const wchar_t* key;
    const char* name;
    bool on;
    bool inFile;           // what the file said when it was last read or written
    bool unsaved = false;  // changed in a menu, but it couldn't be written: tried again whenever the file is read
};
enum { kAcab, kSnitchesOnly, kBikersFree, kSettings };
Setting g_settings[kSettings] = {
    {L"acab", "ACAB", false, false},
    {L"snitches_only", "Snitches only", true, true},
    {L"bikers_free", "Bikers are free", true, true},
};
bool on(int setting) { return g_settings[setting].on; }
const wchar_t kIni[] = L"FairProfile.ini", kSection[] = L"FairProfile";
HMODULE g_module = nullptr;

// An editor or a sync program can have the file to itself for a moment, and then every line of it would look like it isn't there. So it's
// held open while its lines are read: nobody can take it in between. False: it can't be read right now.
bool readLines(std::wstring (&lines)[kSettings]) {
    const HANDLE h = CreateFileW(files::path(kIni).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    for (int i = 0; i < kSettings; ++i) lines[i] = files::iniText(kIni, kSection, g_settings[i].key, L"");
    CloseHandle(h);
    return true;
}

// True when the file was new or changed. A line that isn't there leaves its setting as it is; at the start it's added, so
// a file from an older version shows the new settings too.
bool readSettings() {
    static FILETIME last = {};
    static bool first = true;
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!files::info(kIni, &a)) {
        if (!first) return false;
        if (FILE* f = files::open(kIni, L"wx")) {  // x: never over a file that appeared just now
            const bool written = fputs("; Fair Profile. You can change this while you play: save the file and it counts within a few seconds.\n"
                  "; All of these are also switches in ViceMenu (Plugins) and Kerosene (Addons).\n"
                  "[FairProfile]\n"
                  "; ACAB: yes = killing cops doesn't count against your Criminal Profile either. no = it does, as in the game.\n"
                  "acab=no\n"
                  "; Snitches only: yes = you can knock out people on the phone for free, hurting anyone else counts, as in the game.\n"
                  "; no = nobody who survives counts against you.\n"
                  "snitches_only=yes\n"
                  "; Bikers are free: yes = hitting someone on a bicycle, scooter or motorcycle never counts. no = it does, as in the game.\n"
                  "bikers_free=yes\n", f) >= 0;
            if (fclose(f) != 0 || !written) DeleteFileW(files::path(kIni).c_str());  // the disk is full: rather none than half of one
        }
        if (!files::info(kIni, &a)) {
            first = false;
            return false;
        }
    }
    const bool unsaved = std::any_of(std::begin(g_settings), std::end(g_settings), [](const Setting& g) { return g.unsaved; });
    if (!first && !unsaved && CompareFileTime(&a.ftLastWriteTime, &last) == 0) return false;
    std::wstring found[kSettings];
    if (!readLines(found)) return false;  // the next look tries again
    last = a.ftLastWriteTime;
    int lines = 0;
    for (Setting& g : g_settings) {
        const std::wstring& v = found[&g - g_settings];
        if (v.empty() && first && files::iniWrite(kIni, kSection, g.key, g.on ? L"yes" : L"no") && files::info(kIni, &a)) last = a.ftLastWriteTime;
        lines += !v.empty();
        const std::wstring word = v.substr(0, v.find_first_of(L" \t;#"));
        const auto is = [&](std::initializer_list<const wchar_t*> words) {
            for (const wchar_t* w : words)
                if (_wcsicmp(word.c_str(), w) == 0) return true;
            return false;
        };
        const bool yes = is({L"yes", L"y", L"1", L"true", L"t", L"on"}), no = is({L"no", L"n", L"0", L"false", L"f", L"off"});
        if (g.unsaved && (!(yes || no) || yes == g.inFile)) {  // still what it was before the menu: the menu's choice is newer
            if (files::iniWrite(kIni, kSection, g.key, g.on ? L"yes" : L"no")) {
                g.unsaved = false;
                g.inFile = g.on;
                if (files::info(kIni, &a)) last = a.ftLastWriteTime;
            }
        } else if (yes || no) {
            g.on = g.inFile = yes;
            g.unsaved = false;
        } else if (!v.empty()) logf("FairProfile.ini: %ls=%ls isn't yes or no, so it stays %s", g.key, v.c_str(), g.on ? "yes" : "no");
    }
    if (!lines && !first) last = {};  // not one of them: maybe it was half written, look again
    first = false;
    return true;
}

// What doesn't count now, for the player and the log.
std::string rules() {
    std::string t = on(kSnitchesOnly) ? "non-lethal hits on snitches" : "non-lethal hits";
    if (on(kBikersFree)) t += on(kAcab) ? ", bikers" : " and bikers";
    if (on(kAcab)) t += " and cops";
    return t + " don't count";
}

// Written back when a menu's switch changes it (the comments in the file stay).
bool saveSetting(Setting& g) {
    g.unsaved = !files::iniWrite(kIni, kSection, g.key, g.on ? L"yes" : L"no");
    if (!g.unsaved) {
        g.inFile = g.on;
        return true;
    }
    logf("couldn't save FairProfile.ini (error %lu)", GetLastError());
    showNotification("Fair Profile: couldn't save the setting (read-only folder?). It counts for now, and saving it is tried again.");
    return false;
}

// ---- Whole-tier drops ----------------------------------------------------------------------------------------------
// Four events have no weight but take the profile down a whole tier at once (1.25 -> -25, seen 5 s after a non-lethal hit
// with nobody killed). They count only when something else did lately; without this, non-lethal wasn't free after all.
bool tierDrop(uint32_t event) {
    return event == 0x6D9937B9u || event == 0x2EA3ED76u || event == 0x414F429Cu || event == 0xA884AB67u;
}
constexpr DWORD kLatelyMs = 5 * 60 * 1000;
DWORD g_counted[2] = {};  // when a penalty last counted: Jason, Lucia (0: not since the start)
bool isOne(uint32_t character) { return character == (uint32_t)kJason || character == (uint32_t)kLucia; }
DWORD& countedAt(uint32_t character) {  // with the lock below
    static DWORD other;
    return isOne(character) ? g_counted[character == (uint32_t)kLucia] : other = 0;
}
// The game runs its scripts on several threads at once, also while the plugin's own runs (see ViceHook's main.h). This guards
// both queues, g_counted and g_decided. Held for a few copies only: never around a native, a WAIT or the game's own function.
SRWLOCK g_lock = SRWLOCK_INIT;
struct Locked {
    Locked() { AcquireSRWLockExclusive(&g_lock); }
    ~Locked() { ReleaseSRWLockExclusive(&g_lock); }
    Locked(const Locked&) = delete;
};

// ---- The hook ------------------------------------------------------------------------------------------------------
// Calls are queued here (the hook runs inside the game's native call, where calling natives ourselves isn't safe) and
// dealt with from the plugin's own script fiber.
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
volatile LONG g_off = 0;       // being unloaded, or a hook had to stay: everything goes straight to the game
volatile DWORD g_replayer = 0;  // the thread that is handing a held penalty back to the game
volatile LONG g_inside = 0;     // calls that are in one of the two hooks now
struct Inside {
    Inside() { InterlockedIncrement(&g_inside); }
    ~Inside() { InterlockedDecrement(&g_inside); }
    Inside(const Inside&) = delete;
};

uint8_t* g_base = nullptr;
uint8_t* g_target = nullptr;
uint8_t g_saved[15];
using Fn = void(__fastcall*)(uint64_t, uint64_t, uint64_t, uint64_t);
Fn g_original = nullptr;

bool copyVictim(uint64_t from, Entity* to) {
    if (!from) return false;
    __try {
        memcpy(to, (const void*)from, sizeof(Entity));
        return to->valid();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        *to = Entity{};
        return false;
    }
}

void __fastcall hooked(uint64_t rcx, uint64_t rdx, uint64_t r8, uint64_t r9) {
    Inside inside;
    // Our own hand-back, or the plugin is on its way out: score it.
    bool hold = false;
    if (g_replayer != GetCurrentThreadId() && !g_off && !kerooff::isOff()) {
        const EventInfo* e = eventInfo((uint32_t)rdx);
        Call c = {(uint32_t)rcx, (uint32_t)rdx};
        c.held = (e && e->weight < 0.0f) || tierDrop((uint32_t)rdx);
        c.hasVictim = copyVictim(r8, &c.victim);
        c.caller = (uint64_t)((uint8_t*)_ReturnAddress() - g_base);
        Locked lock;
        if (g_off || kerooff::isOff()) {
        } else if (g_head - g_tail < kQueue) {
            g_queue[g_head % kQueue] = c;
            g_head = g_head + 1;
            hold = c.held;
        } else {
            g_dropped = g_dropped + 1;  // no room to hold it: let the game have it
        }
    }
    if (!hold) g_original(rcx, rdx, r8, r9);
}
bool nextCall(Call* c) {
    Locked lock;
    if (g_tail == g_head) return false;
    *c = g_queue[g_tail % kQueue];
    g_tail = g_tail + 1;
    return true;
}

// The second way in: native 0x4049F64BD9922282 (character, event, float amount) -> 0x14451CE40, which scores an event
// with the amount the script gives instead of the table's weight. Seen for two things: story scripts (one pushed Lucia from
// 2.5 to exactly -25), and the copy for the partner: when the two are together, the other one gets the same event 0.04 to
// 0.16 s later. A copy of a penalty that was just dropped is dropped too, one copy for each. Everything else passes.
// Of two penalties of the same event, one counted and one dropped, the first copy is always taken for the counted one's: the
// game was only ever seen sending copies of those it scored itself, and all copies of one event are alike anyway.
struct Decided {
    uint32_t character, event;
    DWORD when;
    bool counted;
};
constexpr int kDecided = 256;
Decided g_decided[kDecided] = {};
int g_nextDecided = 0;
constexpr DWORD kCopyMs = 1000;
void rememberDecided(uint32_t character, uint32_t event, DWORD now, bool counted) {
    if (!isOne(character)) return;
    Locked lock;
    g_decided[g_nextDecided] = {character, event, now, counted};
    g_nextDecided = (g_nextDecided + 1) % kDecided;
}
bool copyOfDropped(uint32_t character, uint32_t event, DWORD now) {  // with the lock
    if (!isOne(character)) return false;
    for (const bool counted : {true, false})
        for (Decided& d : g_decided)
            if (d.counted == counted && d.event == event && d.character && d.character != character && now - d.when <= kCopyMs) {
                d = {};
                return !counted;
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
    Inside inside;
    const uint32_t character = (uint32_t)rcx, event = (uint32_t)rdx;
    bool drop = false;
    {
        Locked lock;
        const DWORD now = GetTickCount();  // in the lock: never before a time another thread has just noted
        const bool active = !kerooff::isOff();
        if (!g_off && active) {
            drop = (amount < 0.0f || (tierDrop(event) && !(amount > 0.0f))) && copyOfDropped(character, event, now);
            if (g_aHead - g_aTail < 64) {
                g_amounts[g_aHead % 64] = {character, event, amount, drop};
                g_aHead = g_aHead + 1;
            }
        }
        if (active && !drop && amount < 0.0f) countedAt(character) = now ? now : 1;
    }
    if (!drop) g_original2(rcx, rdx, amount);
}
bool nextAmount(AmountCall* a) {
    Locked lock;
    if (g_aTail == g_aHead) return false;
    *a = g_amounts[g_aTail % 64];
    g_aTail = g_aTail + 1;
    return true;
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

// Writes LEN bytes over code that other threads may be calling right now. Doing it in one go isn't enough, even 16 bytes at
// once: the processor reads a jump first and its address after that. So: a jump to itself holds callers at the door, those already
// reading get through, then everything behind the door is written, and last the door.
bool writeCode(uint8_t* target, const uint8_t* bytes, size_t len) {
    DWORD old = 0, dummy = 0;
    if (!VirtualProtect(target, len, PAGE_EXECUTE_READWRITE, &old)) return false;
    uint16_t door;
    memcpy(&door, bytes, 2);
    *reinterpret_cast<volatile uint16_t*>(target) = 0xFEEB;  // EB FE
    FlushInstructionCache(GetCurrentProcess(), target, len);
    Sleep(1);
    memcpy(target + 2, bytes + 2, len - 2);
    FlushInstructionCache(GetCurrentProcess(), target, len);
    MemoryBarrier();
    *reinterpret_cast<volatile uint16_t*>(target) = door;
    FlushInstructionCache(GetCurrentProcess(), target, len);
    VirtualProtect(target, len, old, &dummy);
    return true;
}

// Jumps from TARGET's first LEN bytes to HOOK; *ORIGINAL calls the function as it was. EXPECTED: what those bytes have to be
// (no relative addresses in them). False: they aren't, or it can't be written, and nothing was changed.
bool hookAt(uint8_t* target, size_t len, const uint8_t* expected, const void* hook, void** original, uint8_t* saved) {
    auto tramp = static_cast<uint8_t*>(VirtualAlloc(nullptr, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    if (!tramp) return false;
    memcpy(tramp, expected, len);
    writeAbsJump(tramp + len, target + len);
    uint8_t jump[32];
    memset(jump, 0x90, sizeof jump);
    writeAbsJump(jump, hook);
    memcpy(saved, expected, len);
    *original = tramp;
    if (memcmp(target, expected, len) == 0 && writeCode(target, jump, len)) return true;  // another mod may have come first
    VirtualFree(tramp, 0, MEM_RELEASE);
    return false;
}

// Puts the first bytes back, if our jump is still there. False: another mod has put its own over it since (putting ours
// back would undo theirs, and theirs still leads here), or the page can't be written.
bool unhookAt(uint8_t* target, size_t len, const void* hook, const uint8_t* saved) {
    uint8_t ours[14];
    writeAbsJump(ours, hook);
    return memcmp(target, ours, sizeof ours) == 0 && writeCode(target, saved, len);
}

constexpr uint32_t kBuild = 1794606036;  // Xbox Series 1.0.2.1

bool install() {
    uint8_t* score = findBytes(g_base, kPrologue, sizeof kPrologue);
    if (!score) return false;
    uint8_t* amount = findAmountPath(g_base);
    // In the known build the two are 0x40 apart. In another one, that has to be so too, or it may be some other function.
    if (getGameVersion() != kBuild && (!amount || amount - score != 0x40)) return false;
    if (!hookAt(score, sizeof kPrologue, kPrologue, reinterpret_cast<void*>(&hooked), reinterpret_cast<void**>(&g_original), g_saved))
        return false;
    g_target = score;
    if (amount && hookAt(amount, sizeof kPrologue2, kPrologue2, reinterpret_cast<void*>(&hooked2),
                         reinterpret_cast<void**>(&g_original2), g_saved2))
        g_target2 = amount;
    return true;
}

// Takes both hooks out and waits until nobody is in them anymore: the DLL can go. False: something still leads here.
bool takeOut() {
    InterlockedExchange(&g_off, 1);
    const bool out = !g_target || unhookAt(g_target, sizeof kPrologue, reinterpret_cast<void*>(&hooked), g_saved);
    const bool out2 = !g_target2 || unhookAt(g_target2, sizeof kPrologue2, reinterpret_cast<void*>(&hooked2), g_saved2);
    if (!out || !out2) return false;
    for (int i = 0; i < 200; ++i) {
        const bool empty = g_inside == 0;
        Sleep(1);  // also for the few instructions before and after the count
        if (empty && g_inside == 0) return true;
    }
    return false;
}

bool installGuarded() {
    __try {
        if (install()) return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        takeOut();  // not one hook without the rest
    }
    return false;
}

void handBack(const Call& c) {
    rememberDecided(c.character, c.event, GetTickCount(), true);  // the next copy for the partner is this one's
    g_replayer = GetCurrentThreadId();
    vh::invoke<void>(kSubmitNative, (int)c.character, (int)c.event, c.victim);
    g_replayer = 0;
}

// ---- Looking at victims and riders (from the fiber) ----------------------------------------------------------------------
uint64_t modelKey(Entity e) { return vh::invoke<uint64_t>(0x6DEF2C9A2589560Cull, e); }  // GET_ENTITY_MODEL, all 64 bits

// Whether a vehicle is one of the rider models never changes: asked once for each.
bool riderVehicle(Entity veh, Entity ped) {
    struct Known { Entity veh; bool rider; };
    static Known known[256] = {};
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < sizeof veh; ++i) h = (h ^ reinterpret_cast<const uint8_t*>(&veh)[i]) * 16777619u;
    Known& k = known[(h ^ h >> 16) % 256];
    if (!(k.veh == veh)) {
        if (!ENTITY::DOES_ENTITY_EXIST(veh)) return false;
        const bool rider = isRiderModel(modelKey(veh)) || PED::IS_PED_ON_ANY_BIKE(ped);
        if (!rider && !PED::IS_PED_SITTING_IN_VEHICLE(ped, veh)) return false;  // still getting on: ask again next time
        k = {veh, rider};
    }
    return k.rider;
}

bool ridingNow(Entity ped) {
    if (PED::IS_PED_ON_ANY_BIKE(ped)) return true;
    Entity veh = PED::GET_VEHICLE_PED_IS_USING(ped, FALSE);
    return veh.valid() && riderVehicle(veh, ped);
}

constexpr uint32_t kCopGroup = 0xA49E591C;  // joaat("COP"): police and SWAT are created in it (Kerosene's research)
bool onPhone(Entity ped) {
    return PED::IS_PED_RUNNING_MOBILE_PHONE_TASK(ped, TRUE) || PED::IS_PED_RUNNING_MOBILE_PHONE_TASK(ped, FALSE);
}
bool isCop(Entity ped) { return (uint32_t)PED::GET_PED_RELATIONSHIP_GROUP_HASH(ped) == kCopGroup; }

// Watching the peds nearby, a few in each frame, with the game's own search: everything of a kind around a point, into an
// itemset, read bit by bit. Not ViceHook's worldGetAll: each call copies the game's whole ped storage, which took
// milliseconds, and calling it four times a second (0.5.1 and older) made the game stutter.
int g_set = 0;                    // the itemset being read
int g_watchCount = 0, g_watchNext = 0;
// How long one native takes differs a lot from one start of the game to the next (1 to 25 us under ViceHook 0.31). Where it's
// slow, a round through everyone within 150 m would take seconds, and a biker who came near meanwhile wouldn't be known in
// time. So there only the nearer ones are looked at, with a little more time in each frame.
struct Pace {
    float radius;     // metres
    DWORD listMs;     // a new list this long after the last one, once that's done
    double budgetMs;  // looking at people stops for this frame after this long
};
constexpr Pace kQuick = {150.0f, 500, 0.1}, kSlow = {90.0f, 1000, 0.2};
constexpr double kSlowMs = 0.04;  // for one person
Pace g_pace = kQuick;
constexpr int kPerFrame = 6;      // and never more people than this in one frame
constexpr DWORD kFreshMs = 30000; // a rider or cop seen this lately isn't looked at again
constexpr DWORD kSeenMs = kMemoryMs + kFreshMs;  // so the last look can be this much older

double msSince(LARGE_INTEGER from) {
    static const double perMs = [] { LARGE_INTEGER f; QueryPerformanceFrequency(&f); return f.QuadPart / 1000.0; }();
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return (t.QuadPart - from.QuadPart) / perMs;
}

// ridingNow for the watcher: one native for most people. Whether a vehicle is a bike never changes, so that's asked once.
bool ridingCheap(Entity ped) {
    Entity veh = PED::GET_VEHICLE_PED_IS_USING(ped, FALSE);
    return veh.valid() && riderVehicle(veh, ped);
}

void dropSet() {
    if (g_set) ITEMSET::DESTROY_ITEMSET(g_set);
    g_set = 0;
    g_watchCount = g_watchNext = 0;
}

void startList() {
    dropSet();
    Ped me = PLAYER::PLAYER_PED_ID();
    if (!me.valid() || !ENTITY::DOES_ENTITY_EXIST(me)) return;
    int set = ITEMSET::CREATE_ITEMSET(TRUE);
    if (!ITEMSET::IS_ITEMSET_VALID(set)) return;
    vh::invoke<int>(0xF9ACE1E1A64A83B4ull, ENTITY::GET_ENTITY_COORDS(me, TRUE), g_pace.radius, set, 1);  // _GET_ENTITIES_NEAR_POINT, 1: peds
    g_set = set;
    g_watchCount = ITEMSET::GET_ITEMSET_SIZE(set);
}

Entity watchedPed(int i) {
    int item = ITEMSET::GET_INDEXED_ITEM_IN_ITEMSET(i, g_set);
    return item ? vh::invoke<Entity>(0xBF98232BC004EAACull, item) : Entity{};  // _GET_PED_FROM_INDEXED_ITEM
}

void watchPeds(DWORD now) {
    static DWORD listed = 0;
    static int riders = 0, cops = 0;
    static bool said = false;
    static double spent = 0;  // on this round's people, ms
    if (g_watchNext >= g_watchCount) {
        if (g_watchCount > 4) g_pace = spent / g_watchCount > kSlowMs ? kSlow : kQuick;
        if (g_watchCount) spent = 0;
        if (g_watchCount > 1 && !said) {
            said = true;
            logf("watching the peds nearby: %d now, %d riding, %d cops%s", g_watchCount, riders, cops, on(kAcab) ? "" : " (only looked for with ACAB on)");
        }
        dropSet();
        if (listed && now - listed < g_pace.listMs) return;
        listed = now ? now : 1;
        riders = cops = 0;
        startList();
        return;  // that's this frame's work
    }
    LARGE_INTEGER began;
    QueryPerformanceCounter(&began);
    for (int i = 0; i < kPerFrame && g_watchNext < g_watchCount && (!i || msSince(began) < g_pace.budgetMs); ++i) {
        Entity ped = watchedPed(g_watchNext++);
        if (!ped.valid() || !ENTITY::DOES_ENTITY_EXIST(ped)) continue;
        if (on(kBikersFree)) {
            const bool known = g_riders.has(ped, now, kFreshMs);
            if (!known && ridingCheap(ped)) g_riders.remember(ped, now);
            if (known || g_riders.has(ped, now, 0)) {
                ++riders;
                continue;  // free whatever else they are
            }
        }
        if (on(kSnitchesOnly) && onPhone(ped)) g_callers.remember(ped, now);
        if (!on(kAcab)) continue;  // a victim is asked itself; this is only for cops that are gone by then
        if (g_cops.has(ped, now, kFreshMs)) ++cops;
        else if (isCop(ped)) g_cops.remember(ped, now), ++cops;
    }
    spent += msSince(began);
}

// Decide a held penalty: drop it (the reason) or hand it back (nullptr).
const char* exemption(const Call& c, DWORD now, char* about, size_t cap) {
    if (!c.hasVictim) {
        snprintf(about, cap, "no victim");
        return nullptr;
    }
    Entity v = c.victim;
    if (!ENTITY::DOES_ENTITY_EXIST(v) || !ENTITY::IS_ENTITY_A_PED(v)) {
        bool rider = g_riders.has(v, now, kSeenMs), cop = g_cops.has(v, now, kSeenMs);
        snprintf(about, cap, "victim gone or not a ped%s%s", rider ? " was-riding" : "", cop ? " cop" : "");
        return rider && on(kBikersFree) ? "a biker" : on(kAcab) && cop ? "a cop" : nullptr;
    }
    bool riding = ridingNow(v);
    if (riding) g_riders.remember(v, now);
    bool rider = riding || g_riders.has(v, now, kSeenMs);
    const bool copNow = isCop(v);
    if (copNow) g_cops.remember(v, now);
    bool cop = copNow || g_cops.has(v, now, kSeenMs);
    int health = ENTITY::GET_ENTITY_HEALTH(v);
    bool dead = PED::IS_PED_DEAD_OR_DYING(v, TRUE) != 0 || health <= 0;
    bool ko = PED::WAS_PED_KNOCKED_OUT(v) != 0;
    bool phone = onPhone(v), caller = phone || g_callers.has(v, now);
    if (phone) g_callers.remember(v, now);  // hit more than once: still a snitch
    snprintf(about, cap, "victim %016llX health %d%s%s%s%s%s", (unsigned long long)modelKey(v), health, dead ? " dead" : "",
             ko ? " knocked-out" : "", phone ? " on-phone" : caller ? " was-on-phone" : "", rider ? (riding ? " riding" : " was-riding") : "", cop ? " cop" : "");
    if (rider && on(kBikersFree)) return "a biker";
    if (!dead && !on(kSnitchesOnly)) return "non-lethal";
    if (!dead && caller) return "non-lethal, a snitch";
    if (on(kAcab) && cop) return "a cop";
    return nullptr;
}

// The same for every held call; remembers what counted.
const char* judge(const Call& c, DWORD now, char* about, size_t cap) {
    const char* why = exemption(c, now, about, cap);
    Locked lock;
    now = GetTickCount();  // hooked2 may have noted a time since NOW
    DWORD& at = countedAt(c.character);
    if (tierDrop(c.event)) return why ? why : at && now - at < kLatelyMs ? nullptr : "a whole tier, but nothing counted lately";
    if (!why) at = now ? now : 1;
    return why;
}

// Penalties still held get their decision first. Older VISE versions call this on a thread of their own, where natives do nothing:
// that frame's penalties are let go.
void decideRest() {
    if (!MISC::GET_GAME_TIMER()) return;
    dropSet();
    Call c;
    while (nextCall(&c)) {
        char about[300];
        if (c.held && !judge(c, GetTickCount(), about, sizeof about)) handBack(c);
    }
}
void decideRestGuarded() {
    __try {
        decideRest();
    } __except (EXCEPTION_EXECUTE_HANDLER) {  // whatever happens there: the hooks have to go
        g_replayer = 0;
    }
}

void uninstall() {
    menuSwitchLeave();
    InterlockedExchange(&g_off, 1);  // what the game sends from now on goes straight through
    decideRestGuarded();
    if (!g_target) return;
    if (takeOut()) {
        logf("hooks taken out");
    } else {
        // Something still leads here: this copy stays in memory, passing everything on, until the game is closed.
        HMODULE self = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN | GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                           reinterpret_cast<LPCWSTR>(&hooked), &self);
        scriptUnregister(g_module);
        logf("the function is still in use, or another mod changed it since: restart the game to use Fair Profile again");
    }
    // The trampoline stays allocated: a call already inside it must be able to finish.
}

float scoreOf(uint32_t character) { return vh::invoke<float>(0xDBC5FD94E329B1B7ull, (int)character); }  // Kerosene's notes

// A score that changed with no event for 2 s: another save was loaded, and what counted before it is gone. An event that came in after
// this frame's were dealt with is still waiting, and may be what changed it: one that went through, not one that's held or was dropped.
// Call it right after the scores were read.
bool saveLoaded(DWORD now, DWORD lastEvent) {
    Locked lock;
    if (now - lastEvent <= 2000 || !(g_counted[0] || g_counted[1])) return false;
    for (LONG i = g_tail; i != g_head; ++i)
        if (!g_queue[i % kQueue].held) return false;
    for (LONG i = g_aTail; i != g_aHead; ++i)
        if (!g_amounts[i % 64].dropped) return false;
    g_counted[0] = g_counted[1] = 0;
    return true;
}

// Kerosene's Off switch. The hooks look at it themselves, so it counts from the next call on; this is the rest of it, for the script. True
// when it just changed: then it starts over, since what counted before says nothing about a save that may have been loaded meanwhile.
bool switchedByKerosene() {
    static bool was = false;
    const bool off = kerooff::now();
    if (off == was) return false;
    was = off;
    {
        Locked lock;
        g_counted[0] = g_counted[1] = 0;
        for (Decided& d : g_decided) d = {};
    }
    logf(off ? "switched off in Kerosene: everything counts as in the game" : "switched on in Kerosene");
    return true;
}

// build.bat measure: what a frame of this costs, into the log every 10 s.
#ifdef MEASURE
LARGE_INTEGER g_frameStart;
double g_costSum = 0, g_costMost = 0;
int g_costFrames = 0;
DWORD g_costSince = 0;
void measureEnd() {
    LARGE_INTEGER t, f;
    QueryPerformanceCounter(&t);
    QueryPerformanceFrequency(&f);
    const double ms = (t.QuadPart - g_frameStart.QuadPart) * 1000.0 / f.QuadPart;
    g_costSum += ms;
    ++g_costFrames;
    if (ms > g_costMost) g_costMost = ms;
    if (!g_costSince) g_costSince = GetTickCount();
    if (GetTickCount() - g_costSince < 10000) return;
    logf("COST: %.4f ms a frame, most %.3f ms, %d frames, %d peds", g_costSum / g_costFrames, g_costMost, g_costFrames, g_watchCount);
    g_costSum = g_costMost = 0;
    g_costFrames = 0;
    g_costSince = GetTickCount();
}
#define MEASURE_BEGIN() QueryPerformanceCounter(&g_frameStart)
#define MEASURE_END() measureEnd()
#else
#define MEASURE_BEGIN() ((void)0)
#define MEASURE_END() ((void)0)
#endif

void scriptMain() {
    loadEvents();
    logf("0.5.4 loaded (ViceHook %06X, game %u): %d events (%d from FairProfileEvents.txt)", getHookVersion(), getGameVersion(),
         g_eventCount, g_eventsFromFile);
    readSettings();
    logf("%s (FairProfile.ini)", rules().c_str());
    g_base = static_cast<uint8_t*>(getGameBase());
    kerooff::now();  // off already? Before anything is hooked
    const bool ok = g_eventCount > 0 && g_base && installGuarded();
    if (!ok) {
        logf(g_eventCount ? "couldn't find the scoring function (not build 1.0.2.1?): nothing hooked"
                          : "no events: nothing hooked");
        showNotification("Fair Profile: not active (see FairProfile.log)");
        for (;;) WAIT(1000);
    }
    logf("hooked the scoring function at game+%llX%s", (unsigned long long)(g_target - g_base),
         g_target2 ? ", and the amount path too" : " (the amount path wasn't found)");
    if (!kerooff::quiet()) showNotification(("Fair Profile 0.5.4: " + rules() + " against your profile").c_str());

    logf("ViceMenu page: %s", menuSwitchAdd(g_module) ? "added" : "this ViceHook has no menu pages");
    menuSwitchSync();  // Kerosene may have shown its switches before the file was read again
    float lastJ = scoreOf(kJason), lastL = scoreOf(kLucia);
    logf("scores now: Jason %.2f, Lucia %.2f", lastJ, lastL);
    LONG dropped = 0;
    bool wasFront = true, checkIni = false;
    DWORD lastIni = GetTickCount(), lastLook = lastIni, lastEvent = 0, lastScores = GetTickCount();
    for (;;) {
        MEASURE_BEGIN();
        DWORD now = GetTickCount();
        const bool switched = switchedByKerosene();
        for (Call c; nextCall(&c);) {
            lastEvent = now;
            const EventInfo* e = eventInfo(c.event);
            char about[300] = "";
            const char* why = nullptr;
            if (c.held) {
                why = judge(c, now, about, sizeof about);
                if (why) rememberDecided(c.character, c.event, now, false);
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
        for (AmountCall a; nextAmount(&a);) {
            lastEvent = now;
            logf("%s event 0x%08X with an amount from the script: %+.2f (%s)", who(a.character), a.event, a.amount,
                 a.dropped ? "the partner's copy of a dropped one: DROPPED" : "passed");
        }
        if (g_dropped != dropped) {
            logf("%ld calls passed on without a look (queue full)", g_dropped - dropped);
            dropped = g_dropped;
        }
        if (kerooff::isOff()) {
            dropSet();
            WAIT(0);  // a penalty that comes right after it's on again shouldn't have to wait
            continue;
        }
        if (switched) {  // on again: whatever the scores did meanwhile isn't a loaded save
            lastJ = scoreOf(kJason);
            lastL = scoreOf(kLucia);
        }
        watchPeds(now);
        // The settings file: each second while another window is in front (someone may be editing it) and right after that,
        // else every 10 s. Asking Windows about a file takes longer than all the rest here.
        if (now - lastLook >= 1000) {
            lastLook = now;
            DWORD pid = 0;
            GetWindowThreadProcessId(GetForegroundWindow(), &pid);
            const bool front = pid == GetCurrentProcessId();
            if (!front || !wasFront || now - lastIni >= 10000) lastIni = now, checkIni = true;
            wasFront = front;
        }
        if (checkIni) {
            checkIni = false;
            const std::string was = rules();
            if (readSettings() && rules() != was) {
                logf("now: %s", rules().c_str());
                if (!kerooff::quiet()) showNotification(("Fair Profile: " + rules() + ".").c_str());
                menuSwitchSync();
            }
        }
        if (now - lastScores < 1000 && !(lastEvent && now - lastEvent < 1000)) {  // only something to log
            MEASURE_END();
            WAIT(0);
            continue;
        }
        lastScores = now;
        float j = scoreOf(kJason), l = scoreOf(kLucia);
        const bool loaded = (j != lastJ || l != lastL) && saveLoaded(now, lastEvent);
        if (j != lastJ) logf("score Jason %.2f -> %.2f (%+.2f)", lastJ, j, j - lastJ);
        if (l != lastL) logf("score Lucia %.2f -> %.2f (%+.2f)", lastL, l, l - lastL);
        if (loaded) logf("a save was loaded: starting over");
        lastJ = j;
        lastL = l;
        MEASURE_END();
        WAIT(0);
    }
}

}  // namespace

// ---- The switches in ViceMenu and Kerosene --------------------------------------------------------------------------
namespace {
template <int N> bool settingGet() {
    static bool read = false;
    if (!read) { read = true; readSettings(); }  // Kerosene can ask before the script starts
    return on(N);
}
template <int N> void settingSet(bool value) {
    settingGet<N>();
    g_settings[N].on = value;
    if (saveSetting(g_settings[N])) readSettings();  // our own save isn't news
    logf("%s is %s now (menu)", g_settings[N].name, on(N) ? "on" : "off");
}
}  // namespace
#define MOD_ID "io.github.darthpotato.fairprofile"
const char* const kerooff::id = MOD_ID;

#define MOD_NAME "Fair Profile"
#define MOD_VERSION "0.5.4"
KEROSENE_ADDON_MANIFEST(MOD_ID, MOD_NAME, MOD_VERSION, 0);  // the same as in kerosene_addon_info: the Workshop reads it from the file
const MenuMod kMenuMod = {MOD_ID, MOD_NAME, MOD_VERSION};
const MenuSwitch kMenuSwitches[] = {
    {"ACAB", "On: killing cops doesn't count against your Criminal Profile.", settingGet<kAcab>, settingSet<kAcab>},
    {"Snitches only", "On: only people on the phone are free to knock out. Off: everyone who survives is free.",
     settingGet<kSnitchesOnly>, settingSet<kSnitchesOnly>},
    {"Bikers are free", "On: hitting someone on a bicycle, scooter or motorcycle never counts.", settingGet<kBikersFree>,
     settingSet<kBikersFree>},
};
const int kMenuSwitchCount = (int)(sizeof kMenuSwitches / sizeof *kMenuSwitches);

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
