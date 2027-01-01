// Maps the real title (no code of it is started), loads QuietHud.dll beside it, and calls the title's own
// HUD and marker functions with made-up objects. Usage: offline.exe <title.exe> <QuietHud.dll>
#include <windows.h>
#include <intrin.h>
#include <cstdint>
#include <cstdio>
#include <cstring>
using u8 = std::uint8_t; using u32 = std::uint32_t; using u64 = std::uint64_t;

static u8* base;
static int failed = 0;
template <class T> void set(void* p, std::size_t o, T v) { std::memcpy(static_cast<u8*>(p) + o, &v, sizeof v); }
template <class T> T get(void* p, std::size_t o) { T v; std::memcpy(&v, static_cast<u8*>(p) + o, sizeof v); return v; }
static void check(const char* what, double got, double want)
{
    const bool ok = got > want - 0.001 && got < want + 0.001;
    failed += !ok;
    std::printf("%s  %-62s got %.2f, want %.2f\n", ok ? "pass" : "FAIL", what, got, want);
}

alignas(16) static u8 control[0x40], ped[0x100], occupancy[0x1000], pools[0x500], gps[0x40], target[0x40], node[0x40];
alignas(16) static u8 normal_set[0x80], held_set[0x80], component[0x50], widget[0x80], blip[0x160], item[0x20], entry[0x20], walk[0x20];
static std::uint16_t ids[0x100];
alignas(16) static u8 law[0x6000];
static u8 mode_info[8];
static void* items[1];
static u8* slots;

static void* t_info(void*) { return mode_info; }
static bool t_false(void*, u64) { return false; }

static u32 minimap(u32 fallback)
{
    set<u32>(node, 4, 0); set<u32>(node, 8, fallback); set<u32>(node, 0xC, 34);
    reinterpret_cast<void (*)(void*, void*, bool)>(base + 0x8EE80)(node, nullptr, false);
    return get<u32>(node, 4);
}
static float opacity(float metres)
{
    set<float>(blip, 0x108, metres * metres); set<float>(widget, 0x24, -1.0f);
    reinterpret_cast<void (*)(void*, void*)>(base + 0x2A57410)(blip, walk);
    return get<float>(widget, 0x24);
}
static void ranges(u8* set_, float start, float end)
{
    for (int i = 0; i < 4; ++i) { u8* r = set_ + i * 0x1C; set<float>(r, 0, 1.0f); set<float>(r, 0x14, start * start); set<float>(r, 0x18, end * end); }
}

int main(int argc, char** argv)
{
    if (argc < 3) return 2;
    setvbuf(stdout, nullptr, _IONBF, 0);
    base = reinterpret_cast<u8*>(LoadLibraryExA(argv[1], nullptr, DONT_RESOLVE_DLL_REFERENCES));
    if (!base) { std::printf("cannot map the title: %lu\n", GetLastError()); return 2; }
    std::memset(*reinterpret_cast<void**>(__readgsqword(0x58)), 0, 16); // the title's per-thread block

    set<void*>(base, 0x74F8AC8, control);
    set<void*>(base, 0xAB56E38, nullptr);
    set<u32>(ped, 0x9C, 0x60000);
    set<u32>(base, 0xABBEECC, 0); set<void*>(base, 0xABBEED8, ids); set<void*>(base, 0xABBEEE8, pools);
    set<u64>(pools, 0x478, 0x1000); set<void*>(pools, 0x470, occupancy);
    set<u64>(pools, 0x4A8, sizeof law); set<void*>(pools, 0x4A0, law); set<u32>(law, 0x56F0, 0x1FFFF); // no police incident
    slots = static_cast<u8*>(calloc(2, 0x2FB90));
    set<void*>(base, 0x7BC7E88, gps); set<void*>(gps, 0x30, slots);
    set<void*>(slots, 0x2FA00, target); target[8] = 2; set<u32>(target, 0x18, 0x1234);
    static void* vt[8]; vt[4] = (void*)t_info; vt[5] = (void*)t_false; vt[6] = (void*)t_false;
    static void* transport[1] = {vt}; set<void*>(base, 0x7C32790, transport);

    ranges(normal_set, 80, 90); ranges(held_set, 3000, 4000);
    set<void*>(component, 0, base + 0x619AC10); // a real marker range class of the title
    set<void*>(component, 8, normal_set); set<float>(component, 0x10, -1.0f);
    set<void*>(component, 0x28, normal_set); set<void*>(component, 0x30, normal_set); set<void*>(component, 0x38, held_set);
    set<u32>(item, 4, 1); set<void*>(item, 8, entry); set<void*>(entry, 0, component);
    items[0] = item;
    set<u32>(blip, 0x14, 1); set<void*>(blip, 0x18, items); set<void*>(blip, 0x58, widget);
    set<std::uint16_t>(blip, 0x114, 0x201); set<u32>(blip, 0x140, 0x1234);
    set<void*>(walk, 0, blip); walk[0x15] = 1;

    auto with = [](u32 reveal) { set<u32>(control, 0x10, reveal); };
    std::printf("-- the title alone\n");
    check("marker at 50 m, HUD at rest", opacity(50), 1);
    check("marker at 1100 m, HUD at rest", opacity(1100), 0);
    with(4); check("marker at 1100 m, D-pad down held", opacity(1100), 1); with(0);
    check("minimap state", minimap(4), 4);

    char ini[MAX_PATH]; lstrcpynA(ini, argv[2], MAX_PATH); lstrcpyA(ini + lstrlenA(ini) - 3, "ini");
    if (!LoadLibraryA(argv[2])) { std::printf("cannot load the mod: %lu\n", GetLastError()); return 2; }
    for (int i = 0; i < 100 && base[0x2A57410] != 0xE9; ++i) Sleep(50);
    std::printf("-- with the mod\n");
    check("minimap, no player", minimap(4), 4);
    set<void*>(base, 0xAB56E38, ped);
    check("minimap, on foot", minimap(4), 4);
    check("minimap, on foot, hidden by the game", minimap(8), 8);
    occupancy[0x10] = 0x20; set<void*>(occupancy, 0x898, ped);
    check("minimap, driving", minimap(4), 8);
    check("minimap, driving, in a menu (game hides it)", minimap(2), 2);
    for (int stars = 1; stars <= 6; ++stars) {
        char text[64]; std::snprintf(text, sizeof text, "minimap, driving, wanted level %d", stars);
        set<int>(law, 0x5F2C, stars); check(text, minimap(4), 4);
    }
    check("minimap, driving, wanted, in a menu (game hides it)", minimap(2), 2);
    WritePrivateProfileStringA("Minimap", "ShowWhenWanted", "0", ini); Sleep(2300);
    check("minimap, driving, wanted, setting off", minimap(4), 8);
    WritePrivateProfileStringA("Minimap", "ShowWhenWanted", "1", ini); Sleep(2300);
    check("minimap, driving, wanted, setting on again", minimap(4), 4);
    set<int>(law, 0x5F2C, 0);
    check("minimap, driving, no longer wanted", minimap(4), 8);
    for (u32 m = 1; m <= 5; ++m) {
        char text[64]; std::snprintf(text, sizeof text, "minimap, driving, reveal state %u", m);
        with(m); check(text, minimap(4), m == 1 || m == 2 || m == 4 ? 4 : 8);
    }
    with(0);
    minimap(4);
    check("marker at 1100 m, no destination set", opacity(1100), 0);
    slots[0x2F990] = 1; minimap(4);
    check("destination at 1100 m", opacity(1100), 1);
    check("destination at 6000 m (past the held range too)", opacity(6000), 1);
    check("destination at 50 m", opacity(50), 1);
    set<u32>(blip, 0x140, 0x9999);
    check("another marker at 1100 m", opacity(1100), 0);
    check("another marker at 50 m", opacity(50), 1);
    set<u32>(blip, 0x140, 0x1234); slots[0x2F990] = 0; minimap(4);
    check("same marker after the destination is cleared", opacity(1100), 0);
    check("reveal state left untouched", get<u32>(control, 0x10), 0);
    set<void*>(gps, 0x30, reinterpret_cast<void*>(0x10));
    check("a bad pointer in the GPS data does not crash", minimap(4), 8);
    std::printf(failed ? "%d FAILED\n" : "all passed\n", failed);
    fflush(stdout);
    TerminateProcess(GetCurrentProcess(), failed != 0);
}
