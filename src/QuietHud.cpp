// QuietHud: two HUD changes for GTA VI build 1.0.2.1 (offline, single player).
//
//  1. In a vehicle the minimap is hidden until D-pad down reveals the HUD, or while the player is wanted.
//  2. The marker of the current destination is drawn at any distance, as it is while D-pad down is held.
//
// All addresses are for 1.0.2.1. Every piece of game code this relies on is compared with the bytes it
// should have first; a feature whose code differs is left out and the log says so.
//
// The way of finding the title and of detouring it follows x3GPS (MIT, (c) 2026 Alexr03). The layout of
// the HUD visibility tree comes from the notes of VISE (MIT).
#include <windows.h>
#include <psapi.h>
#include <xinput.h>

#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

namespace {

using u8 = std::uint8_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;

constexpr u32 kImageSize = 0xB06D000;

// Code that is hooked or relied on, with the bytes it starts with.
struct Code { const char* name; u32 rva; u8 size; u8 bytes[16]; };
constexpr Code kEvalRules   {"HUD rule evaluation", 0x04DDA0F0, 15, {0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54,0x56,0x57,0x53,0x48,0x83,0xEC,0x20}};
constexpr Code kInVehicle   {"in-vehicle test",     0x00B43640, 16, {0x56,0x57,0x55,0x53,0x48,0x83,0xEC,0x28,0x89,0xD5,0xBA,0x02,0x00,0x00,0x00,0x44}};
constexpr Code kWantedLevel {"wanted level",        0x0053C100, 16, {0x56,0x57,0x48,0x83,0xEC,0x28,0xE8,0x45,0x00,0x00,0x00,0x31,0xF6,0x48,0x85,0xC0}};
constexpr Code kPlayerPed   {"player ped",          0x0517294B, 7,  {0x48,0x8B,0x0D,0xE6,0x44,0x9E,0x05}};
constexpr Code kRevealGetter{"HUD reveal state",    0x051CC760, 8,  {0x48,0x8B,0x05,0x61,0xC3,0x32,0x02,0xC3}};
constexpr Code kBlipUpdate  {"marker update",       0x02A57410, 16, {0x56,0x57,0x48,0x83,0xEC,0x28,0x0F,0xB7,0x81,0x14,0x01,0x00,0x00,0xA8,0x01,0x0F}};
constexpr Code kRangeFade   {"marker range fade",   0x051CC600, 15, {0x41,0x56,0x56,0x57,0x53,0x48,0x83,0xEC,0x48,0xC5,0xF8,0x29,0x74,0x24,0x30}};
constexpr Code kGpsGetter   {"GPS manager",         0x00936F40, 7,  {0x48,0x8B,0x15,0x41,0x0F,0x29,0x07}};
constexpr Code kGpsSlot     {"GPS slot layout",     0x00936F20, 16, {0x48,0x89,0xD0,0x49,0x0F,0xBE,0xD0,0x89,0xD2,0x48,0x69,0xD2,0x90,0xFB,0x02,0x00}};

constexpr u32 kPlayerPedPtr = 0x0AB56E38, kRevealPtr = 0x074F8AC8, kGpsPtr = 0x07BC7E88;
constexpr int kMinimapNode = 34;
constexpr u32 kStateHidden = 0x2, kStateDynamicHidden = 0x8;
constexpr u32 kRevealTapA = 1, kRevealTapB = 2, kRevealHeld = 4;
constexpr std::size_t kGpsSlotSize = 0x2FB90, kGpsSlotActive = 0x2F990, kGpsSlotTarget = 0x2FA00;
constexpr u8 kTargetBlip = 2;

struct HudNode { u32 committed, evaluated, fallback; std::int32_t id; };

HMODULE g_self = nullptr;
std::uintptr_t g_base = 0;
FILE* g_log = nullptr;
std::wstring g_ini;

// Settings, read again every two seconds so they can be tried in the game.
std::atomic<bool> s_hide{true}, s_wanted{true}, s_own_button{true}, s_marker{true}, s_missions{true};
std::atomic<int> s_show_ms{6000};
std::atomic<float> s_range_sq{1000.0f * 1000.0f};

// What the hooks saw, for the log.
std::atomic<bool> g_driving{false}, g_hidden{false}, g_revealed{false}, g_faulted{false};
std::atomic<u32> g_reveal_mode{0}, g_target[2]{};
std::atomic<int> g_stars{0};
bool g_wanted_works = false; // set before the hooks go in
std::atomic<u64> g_button_until{0}, g_tree_updates{0}, g_marker_updates{0};
std::atomic<float> g_marker_dist_sq{-1.0f}, g_marker_alpha{-1.0f};
DWORD g_tls = TLS_OUT_OF_INDEXES;

void log(const char* format, ...)
{
    if (!g_log)
        return;
    SYSTEMTIME t;
    GetLocalTime(&t);
    std::fprintf(g_log, "%02d:%02d:%02d.%03d  ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    va_list args;
    va_start(args, format);
    std::vfprintf(g_log, format, args);
    va_end(args);
    std::fputc('\n', g_log);
    std::fflush(g_log);
}

// --- reading the game (under a guard: a fault gives "nothing", not a crash) ---

template <class T> T at(const void* p, std::size_t offset) { return *reinterpret_cast<const T*>(static_cast<const u8*>(p) + offset); }

__attribute__((noinline)) bool in_vehicle_raw()
{
    void* ped = at<void*>(reinterpret_cast<void*>(g_base), kPlayerPedPtr);
    using Fn = bool (*)(void*, bool, bool, bool);
    return ped && reinterpret_cast<Fn>(g_base + kInVehicle.rva)(ped, false, false, false);
}

bool in_vehicle()
{
    __try {
        return in_vehicle_raw();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_faulted = true;
        return false;
    }
}

// The stars as PLAYER::GET_PLAYER_WANTED_LEVEL gives them, 0 to 6.
__attribute__((noinline)) int wanted_level_raw()
{
    void* ped = at<void*>(reinterpret_cast<void*>(g_base), kPlayerPedPtr);
    return ped ? reinterpret_cast<int (*)(void*)>(g_base + kWantedLevel.rva)(ped) : 0;
}

int wanted_level()
{
    if (!g_wanted_works)
        return 0;
    __try {
        return wanted_level_raw();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_faulted = true;
        return 0;
    }
}

__attribute__((noinline)) u32 gps_target_raw(int slot)
{
    const u8* gps = at<const u8*>(reinterpret_cast<void*>(g_base), kGpsPtr);
    const u8* slots = gps ? at<const u8*>(gps, 0x30) : nullptr;
    if (!slots)
        return 0;
    const u8* s = slots + slot * kGpsSlotSize;
    if (!s[kGpsSlotActive])
        return 0;
    const u8* target = at<const u8*>(s, kGpsSlotTarget);
    return target && target[8] == kTargetBlip ? at<u32>(target, 0x18) : 0;
}

u32 gps_target(int slot)
{
    __try {
        return gps_target_raw(slot);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_faulted = true;
        return 0;
    }
}

u32 reveal_mode()
{
    const void* control = at<const void*>(reinterpret_cast<void*>(g_base), kRevealPtr);
    return control ? at<u32>(control, 0x10) : 0;
}

// --- 1: the minimap ---

using EvalRules = void (*)(HudNode*, void*);
EvalRules g_eval = nullptr;

// Once per HUD update, on the thread that walks the visibility tree.
void on_minimap(HudNode* node)
{
    ++g_tree_updates;
    g_target[0] = gps_target(0);
    g_target[1] = s_missions ? gps_target(1) : 0;

    const u32 mode = reveal_mode();
    const bool driving = in_vehicle();
    const int stars = wanted_level();
    const bool revealed = mode == kRevealTapA || mode == kRevealTapB || mode == kRevealHeld
        || (s_own_button && GetTickCount64() < g_button_until);
    // A state the game hides itself (menus, cutscenes) is left as it is.
    const bool hide = s_hide && driving && !revealed && !(s_wanted && stars > 0) && !(node->evaluated & (kStateHidden | kStateDynamicHidden));
    if (hide)
        node->evaluated = kStateDynamicHidden;
    g_reveal_mode = mode;
    g_driving = driving;
    g_stars = stars;
    g_revealed = revealed;
    g_hidden = hide;
}

void eval_hook(HudNode* node, void* context)
{
    g_eval(node, context);
    if (node->id == kMinimapNode)
        on_minimap(node);
}

// --- 2: the destination's marker ---
//
// A marker's icon has one set of distance ranges per HUD reveal state, and the set for "held" is the one
// that shows it far away. While the destination's marker is updated, and only on that thread, the
// getter of the reveal state answers with a copy that says "held". Everything else sees the real one.

using BlipUpdate = u64 (*)(u8*, void*);
using RangeFade = u64 (*)(void*, u8*, u8*, void*, float);
BlipUpdate g_blip_update = nullptr;
RangeFade g_range_fade = nullptr;

u64 blip_update_hook(u8* blip, void* context)
{
    const u32 handle = at<u32>(blip, 0x140);
    if (!s_marker || !handle || (handle != g_target[0] && handle != g_target[1]))
        return g_blip_update(blip, context);
    const void* real = at<const void*>(reinterpret_cast<void*>(g_base), kRevealPtr);
    if (!real)
        return g_blip_update(blip, context);
    alignas(16) u8 held[0x40];
    std::memcpy(held, real, 0x20); // what the marker code reads is within the first 0x20 bytes
    std::memset(held + 0x20, 0, 0x20);
    std::memcpy(held + 0x10, &kRevealHeld, 4);
    ++g_marker_updates;
    g_marker_dist_sq = at<float>(blip, 0x108);
    TlsSetValue(g_tls, held);
    const u64 result = g_blip_update(blip, context);
    TlsSetValue(g_tls, nullptr);
    return result;
}

// Even the "held" ranges may end somewhere, so a farther destination fades as if it were at the limit.
u64 range_fade_hook(void* component, u8* widget, u8* blip, void* context, float dist_sq)
{
    if (!TlsGetValue(g_tls))
        return g_range_fade(component, widget, blip, context, dist_sq);
    const float limit = s_range_sq;
    const u64 result = g_range_fade(component, widget, blip, context, dist_sq > limit ? limit : dist_sq);
    g_marker_alpha = at<float>(widget, 0x24);
    return result;
}

// --- installing ---

bool matches(const Code& code)
{
    const void* p = reinterpret_cast<void*>(g_base + code.rva);
    MEMORY_BASIC_INFORMATION region{};
    return VirtualQuery(p, &region, sizeof region) && region.State == MEM_COMMIT && !(region.Protect & (PAGE_NOACCESS | PAGE_GUARD))
        && !std::memcmp(p, code.bytes, code.size);
}

u8* alloc_near(std::uintptr_t target, std::size_t size)
{
    const std::uintptr_t low = target > 0x70000000 ? target - 0x70000000 : 0x10000, high = target + 0x70000000;
    for (std::uintptr_t a = low; a < high;) {
        MEMORY_BASIC_INFORMATION region{};
        if (!VirtualQuery(reinterpret_cast<void*>(a), &region, sizeof region))
            break;
        const auto begin = reinterpret_cast<std::uintptr_t>(region.BaseAddress);
        const std::uintptr_t start = (begin + 0xFFFF) & ~std::uintptr_t{0xFFFF};
        if (region.State == MEM_FREE && start >= low && start + size <= begin + region.RegionSize)
            if (void* p = VirtualAlloc(reinterpret_cast<void*>(start), size, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE))
                return static_cast<u8*>(p);
        a = begin + region.RegionSize;
    }
    return nullptr;
}

u8* put(u8* p, const void* bytes, std::size_t n) { std::memcpy(p, bytes, n); return p + n; }
u8* put_jump(u8* p, u64 to)
{
    const u8 op[6] = {0xFF, 0x25, 0, 0, 0, 0}; // jmp [rip+0]
    return put(put(p, op, 6), &to, 8);
}

// Puts a jump to `stub` over the first `stolen` (5 to 8) bytes. The targets are 16-byte aligned, so it is
// one aligned write: no other thread can run a half-written jump.
bool patch(u32 rva, std::size_t stolen, const u8* stub)
{
    auto* target = reinterpret_cast<u8*>(g_base + rva);
    u8 code[8];
    std::memcpy(code, target, 8);
    std::memset(code, 0x90, stolen);
    code[0] = 0xE9;
    const auto distance = static_cast<std::int32_t>(stub - (target + 5));
    std::memcpy(code + 1, &distance, 4);
    LONG64 value;
    std::memcpy(&value, code, 8);
    DWORD old = 0;
    if (!VirtualProtect(target, 8, PAGE_EXECUTE_READWRITE, &old))
        return false;
    InterlockedExchange64(reinterpret_cast<LONG64*>(target), value);
    VirtualProtect(target, 8, old, &old);
    FlushInstructionCache(GetCurrentProcess(), target, 8);
    return true;
}

// `stolen` must cover whole, position-independent instructions.
template <class F> bool detour(const Code& code, std::size_t stolen, F hook, F& original)
{
    u8* memory = alloc_near(g_base + code.rva, 64);
    if (!memory)
        return false;
    u8* trampoline = put_jump(memory, reinterpret_cast<u64>(hook));
    put_jump(put(trampoline, code.bytes, stolen), g_base + code.rva + stolen);
    original = reinterpret_cast<F>(trampoline); // before the patch: the hook may run at once
    return patch(code.rva, stolen, memory);
}

// The getter is `mov rax,[control]; ret`. The new one first looks at this thread's own answer, and like
// the old one changes no register but rax.
bool replace_getter()
{
    u8* memory = alloc_near(g_base + kRevealGetter.rva, 64);
    if (!memory)
        return false;
    u8* p = memory;
    const u8 load[5] = {0x65, 0x48, 0x8B, 0x04, 0x25}; // mov rax, gs:[TEB.TlsSlots + slot*8]
    const u32 offset = 0x1480 + g_tls * 8;
    p = put(put(p, load, 5), &offset, 4);
    const u8 test[6] = {0x48, 0x85, 0xC0, 0x74, 0x01, 0xC3}; // test rax,rax; jz +1; ret
    p = put(p, test, 6);
    const u8 imm[2] = {0x48, 0xB8}; // mov rax, &control
    const u64 control = g_base + kRevealPtr;
    p = put(put(p, imm, 2), &control, 8);
    const u8 read[4] = {0x48, 0x8B, 0x00, 0xC3}; // mov rax,[rax]; ret
    put(p, read, 4);
    return patch(kRevealGetter.rva, 8, memory);
}

template <std::size_t N> bool all_match(const char* feature, const Code* const (&codes)[N])
{
    bool ok = true;
    for (const Code* code : codes)
        if (!matches(*code)) {
            log("%s: \"%s\" at %08X is not the expected code (another build, or another mod changed it)", feature, code->name, code->rva);
            ok = false;
        }
    return ok;
}

std::uintptr_t find_title()
{
    HMODULE modules[1024];
    DWORD bytes = 0;
    if (!EnumProcessModules(GetCurrentProcess(), modules, sizeof modules, &bytes))
        return 0;
    for (DWORD i = 0; i < bytes / sizeof(HMODULE) && i < 1024; ++i) {
        MODULEINFO info{};
        if (!GetModuleInformation(GetCurrentProcess(), modules[i], &info, sizeof info) || info.SizeOfImage < kImageSize)
            continue;
        g_base = reinterpret_cast<std::uintptr_t>(info.lpBaseOfDll);
        if (matches(kInVehicle) && matches(kGpsSlot)) // code nothing hooks: it says which build this is
            return g_base;
    }
    return g_base = 0;
}

void read_settings()
{
    auto number = [](const wchar_t* section, const wchar_t* name, int fallback) {
        return static_cast<int>(GetPrivateProfileIntW(section, name, fallback, g_ini.c_str()));
    };
    auto clamp = [](int v, int low, int high) { return v < low ? low : v > high ? high : v; };
    s_hide = number(L"Minimap", L"HideWhileDriving", 1) != 0;
    s_wanted = number(L"Minimap", L"ShowWhenWanted", 1) != 0;
    s_own_button = number(L"Minimap", L"OwnButton", 1) != 0;
    s_show_ms = clamp(number(L"Minimap", L"ShowSeconds", 6), 1, 60) * 1000;
    s_marker = number(L"Marker", L"AlwaysShowDestination", 1) != 0;
    s_missions = number(L"Marker", L"IncludeMissionRoute", 1) != 0;
    const float range = static_cast<float>(clamp(number(L"Marker", L"RangeLimitMetres", 1000), 50, 20000));
    s_range_sq = range * range;
}

// --- the button, read here too in case the game does not reveal the HUD in a vehicle ---

bool button_down()
{
    DWORD owner = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &owner);
    if (owner != GetCurrentProcessId())
        return false;
    if (GetAsyncKeyState(VK_DOWN) & 0x8000)
        return true;
    using GetState = DWORD(WINAPI*)(DWORD, XINPUT_STATE*);
    static GetState get = nullptr;
    static u64 retry[4] = {};
    if (!get)
        if (HMODULE xinput = GetModuleHandleW(L"xinput1_4.dll"))
            get = reinterpret_cast<GetState>(reinterpret_cast<void*>(GetProcAddress(xinput, "XInputGetState")));
    if (!get)
        return false;
    for (DWORD pad = 0; pad < 4; ++pad) {
        if (GetTickCount64() < retry[pad])
            continue; // asking for a pad that is not there is slow
        XINPUT_STATE state{};
        if (get(pad, &state) != ERROR_SUCCESS)
            retry[pad] = GetTickCount64() + 3000;
        else if (state.Gamepad.wButtons & XINPUT_GAMEPAD_DPAD_DOWN)
            return true;
    }
    return false;
}

void watch()
{
    bool driving = false, hidden = false, revealed = false, button = false, faulted = false;
    u32 mode = 0, target[2] = {};
    int stars = 0;
    u64 settings_at = 0, report_at = GetTickCount64() + 10000, markers = 0;
    for (;; Sleep(30)) {
        const u64 now = GetTickCount64();
        if (now >= settings_at) {
            settings_at = now + 2000;
            read_settings();
        }
        const bool down = button_down();
        if (down)
            g_button_until = now + s_show_ms;
        if (down != button)
            log("button: %s", (button = down) ? "down" : "up");
        if (g_reveal_mode != mode)
            log("game reveal state: %u", mode = g_reveal_mode);
        if (g_stars != stars)
            log("wanted level: %d", stars = g_stars);
        if (g_driving != driving || g_hidden != hidden || g_revealed != revealed) {
            driving = g_driving, hidden = g_hidden, revealed = g_revealed;
            log("minimap: in vehicle %d, revealed %d, hidden by this mod %d", driving, revealed, hidden);
        }
        if (g_target[0] != target[0] || g_target[1] != target[1]) {
            target[0] = g_target[0], target[1] = g_target[1];
            log("destination markers: own %08X, mission %08X", target[0], target[1]);
        }
        if (g_faulted && !faulted) {
            faulted = true;
            log("a read of the game's memory faulted and was skipped");
        }
        if (now >= report_at) {
            report_at = now + 10000;
            if (target[0] || target[1]) {
                const u64 count = g_marker_updates;
                const float d = g_marker_dist_sq;
                log("marker: %llu updates in 10 s, %.0f m away, opacity %.2f", static_cast<unsigned long long>(count - markers),
                    d >= 0 ? std::sqrt(d) : -1.0f, static_cast<float>(g_marker_alpha));
                markers = count;
            }
        }
    }
}

DWORD WINAPI start(void*)
{
    wchar_t path[MAX_PATH] = {};
    GetModuleFileNameW(g_self, path, MAX_PATH);
    std::wstring stem = path;
    stem.resize(stem.find_last_of(L'.'));
    g_ini = stem + L".ini";
    g_log = _wfopen((stem + L".log").c_str(), L"w");
    log("QuietHud 0.2 loaded, waiting for the game");
    read_settings();
    for (int i = 0; i < 12000 && !find_title(); ++i) // ten minutes
        Sleep(50);
    if (!g_base) {
        log("no 1.0.2.1 title found: nothing is changed");
        return 0;
    }
    log("title found at %p", reinterpret_cast<void*>(g_base));

    const Code* const tree[] = {&kEvalRules, &kPlayerPed, &kRevealGetter, &kGpsGetter};
    const Code* const marker[] = {&kBlipUpdate, &kRangeFade};
    if (!all_match("minimap", tree)) {
        log("nothing is changed");
        return 0;
    }
    const Code* const wanted[] = {&kWantedLevel};
    g_wanted_works = all_match("wanted level (the minimap does not show for it)", wanted);
    const bool marker_code = all_match("marker", marker);
    if (!detour(kEvalRules, 8, &eval_hook, g_eval)) {
        log("the HUD hook could not be placed: nothing is changed");
        return 0;
    }
    log("minimap: ready");
    if (marker_code) {
        g_tls = TlsAlloc();
        // The first 64 slots are in the thread block itself, where the getter looks.
        const bool ok = g_tls < 64 && replace_getter() && detour(kRangeFade, 5, &range_fade_hook, g_range_fade)
            && detour(kBlipUpdate, 6, &blip_update_hook, g_blip_update);
        log(ok ? "marker: ready" : "marker: the hooks could not be placed, markers stay as they are");
    }
    watch();
    return 0;
}

} // namespace

BOOL WINAPI DllMain(HINSTANCE self, DWORD reason, void*)
{
    if (reason == DLL_PROCESS_ATTACH) {
        g_self = self;
        DisableThreadLibraryCalls(self);
        HMODULE pinned; // the game keeps jumping into this code: it must never be unloaded
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, reinterpret_cast<const wchar_t*>(&DllMain), &pinned);
        if (HANDLE thread = CreateThread(nullptr, 0, &start, nullptr, 0, nullptr))
            CloseHandle(thread);
    }
    return TRUE;
}
