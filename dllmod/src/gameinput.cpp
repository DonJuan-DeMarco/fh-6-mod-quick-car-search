// Hide typed keys from the game's GameInput keyboard readings.
//
// GameInput gets keys from its own service, not from window messages or Raw
// Input, so the low-level keyboard hook (input.cpp) can't stop them. The first
// in-game test showed "a"/"d" moving through the car list and Enter opening a
// car while typing a search.
//
// While search mode is on, keyboard readings report no keys pressed. Keys
// pressed during search stay hidden until released, so the Enter that picks a
// car (and leaves search) doesn't also reach the game.
//
// How: once the game has loaded GameInput (GameInputRedist.dll or GameInput.dll),
// create our own GameInput object for every interface version (v0..v4) and:
//   * hook its GetCurrentReading/GetNextReading/GetPreviousReading, so any
//     reading the game asks for gets its GetKeyCount/GetKeyState hooked;
//   * take a reading ourselves and hook those functions right away (covers
//     games that get readings through callbacks).
// Only GameInput's functions are hooked; the game's code and memory are
// untouched. Vtable slots and IIDs come from the GameInput NuGet headers.
#include <windows.h>
#include <unknwn.h>
#include <tlhelp32.h>

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include "MinHook.h"

#include "app.hpp"

namespace qs {
namespace {

struct KeyState {   // GameInputKeyState, identical in v0..v4
    uint32_t scanCode;
    uint32_t codePoint;
    uint8_t virtualKey;
    bool isDeadKey;
};

constexpr uint32_t kKindKeyboard = 0x10;   // GameInputKindKeyboard
constexpr uint32_t kKindMouse = 0x20;      // GameInputKindMouse
constexpr int kGetCurrentReading = 4;      // IGameInput slots, same in v0..v4
constexpr int kGetNextReading = 5;
constexpr int kGetPreviousReading = 6;

struct Version {
    const char* name;
    GUID iid;            // IGameInput IID of this version
    int key_count_slot;  // IGameInputReading::GetKeyCount
    int key_state_slot;  // IGameInputReading::GetKeyState
};

const Version kVersions[] = {
    {"v0", {0x11BE2A7E, 0x4254, 0x445A, {0x9C, 0x09, 0xFF, 0xC4, 0x0F, 0x00, 0x69, 0x18}}, 14, 15},
    {"v1", {0x40FFB7E4, 0x6150, 0x407A, {0xB4, 0x39, 0x13, 0x2B, 0xAD, 0xC0, 0x8D, 0x2D}}, 12, 13},
    {"v2", {0xBBAA66D2, 0x837A, 0x40F7, {0xA3, 0x03, 0x91, 0x7D, 0x50, 0x09, 0x55, 0xF4}}, 12, 13},
    {"v3", {0x20EFC1C7, 0x5D9A, 0x43BA, {0xB2, 0x6F, 0xB8, 0x07, 0xFA, 0x48, 0x60, 0x9C}}, 12, 13},
    {"v4", {0xF2DAAE4C, 0x4D21, 0x4250, {0x89, 0x53, 0x4F, 0x79, 0x1E, 0x62, 0x79, 0xAB}}, 12, 13},
};
constexpr int kVersionCount = 5;

using GetKeyCountFn = uint32_t(STDMETHODCALLTYPE*)(void*);
using GetKeyStateFn = uint32_t(STDMETHODCALLTYPE*)(void*, uint32_t, KeyState*);
using GetCurrentReadingFn = HRESULT(STDMETHODCALLTYPE*)(void*, uint32_t, void*, void**);
using GetNextReadingFn = HRESULT(STDMETHODCALLTYPE*)(void*, void*, uint32_t, void*, void**);
using GameInputInitializeFn = HRESULT(WINAPI*)(REFIID, void**);
using GameInputCreateFn = HRESULT(WINAPI*)(void**);

void** vtable(void* com) { return *reinterpret_cast<void***>(com); }

std::mutex g_mu;   // guards hook creation (detours themselves are lock-free)

// ---------------------------------------------------------- key functions
// One pair of hooks per distinct (GetKeyCount, GetKeyState) implementation.
constexpr int kMaxKeySlots = 8;
struct KeySlot {
    void* count_target = nullptr;
    void* state_target = nullptr;
    GetKeyCountFn o_count = nullptr;
    GetKeyStateFn o_state = nullptr;
};
KeySlot g_key[kMaxKeySlots];
std::atomic<int> g_key_count{0};
std::atomic<bool> g_version_hooked[kVersionCount];
std::atomic<bool> g_logged_hide{false};

bool hide(uint8_t vk) { return g_search_mode.load() || key_is_held_back(vk); }

uint32_t visible_keys(const KeySlot& s, void* reading, std::vector<KeyState>& out) {
    uint32_t total = s.o_count(reading);
    out.resize(total);
    uint32_t n = total ? s.o_state(reading, total, out.data()) : 0;
    if (n > total) n = total;
    out.resize(n);
    size_t w = 0;
    for (size_t i = 0; i < out.size(); ++i)
        if (!hide(out[i].virtualKey)) out[w++] = out[i];
    if (w != out.size() && !g_logged_hide.exchange(true)) log("GameInput: hid keys from a game reading (working)");
    out.resize(w);
    return static_cast<uint32_t>(w);
}

template <int N>
uint32_t STDMETHODCALLTYPE hk_count(void* reading) {
    const KeySlot& s = g_key[N];
    if (!g_search_mode.load() && !any_key_held_back()) return s.o_count(reading);
    thread_local std::vector<KeyState> keys;
    return visible_keys(s, reading, keys);
}

template <int N>
uint32_t STDMETHODCALLTYPE hk_state(void* reading, uint32_t count, KeyState* arr) {
    const KeySlot& s = g_key[N];
    if (!g_search_mode.load() && !any_key_held_back()) return s.o_state(reading, count, arr);
    thread_local std::vector<KeyState> keys;
    uint32_t n = visible_keys(s, reading, keys);
    if (n > count) n = count;
    for (uint32_t i = 0; i < n; ++i) arr[i] = keys[i];
    return n;
}

void hook_reading(void* reading, int ver) {
    if (g_version_hooked[ver].load()) return;
    std::lock_guard<std::mutex> lock(g_mu);
    if (g_version_hooked[ver].load()) return;
    const Version& v = kVersions[ver];
    void** vt = vtable(reading);
    void* count_target = vt[v.key_count_slot];
    void* state_target = vt[v.key_state_slot];
    int n = g_key_count.load();
    for (int i = 0; i < n; ++i) {
        if (g_key[i].count_target == count_target && g_key[i].state_target == state_target) {
            g_version_hooked[ver] = true;
            log("GameInput %s: keyboard readings hooked (shared)", v.name);
            return;
        }
    }
    if (n >= kMaxKeySlots) return;
    static void* const counts[] = {(void*)&hk_count<0>, (void*)&hk_count<1>, (void*)&hk_count<2>, (void*)&hk_count<3>,
                                   (void*)&hk_count<4>, (void*)&hk_count<5>, (void*)&hk_count<6>, (void*)&hk_count<7>};
    static void* const states[] = {(void*)&hk_state<0>, (void*)&hk_state<1>, (void*)&hk_state<2>, (void*)&hk_state<3>,
                                   (void*)&hk_state<4>, (void*)&hk_state<5>, (void*)&hk_state<6>, (void*)&hk_state<7>};
    KeySlot& s = g_key[n];
    MH_STATUS a = MH_CreateHook(count_target, counts[n], reinterpret_cast<LPVOID*>(&s.o_count));
    MH_STATUS b = a == MH_OK ? MH_CreateHook(state_target, states[n], reinterpret_cast<LPVOID*>(&s.o_state)) : a;
    if (a != MH_OK || b != MH_OK) {
        if (a == MH_OK) MH_RemoveHook(count_target);
        log("GameInput %s: hooking key functions failed (%s / %s)", v.name, MH_StatusToString(a), MH_StatusToString(b));
        g_version_hooked[ver] = true;   // don't retry on every reading
        return;
    }
    s.count_target = count_target;
    s.state_target = state_target;
    g_key_count = n + 1;
    MH_EnableHook(count_target);
    MH_EnableHook(state_target);
    g_version_hooked[ver] = true;
    log("GameInput %s: keyboard readings hooked", v.name);
}

// ------------------------------------------------------ reading getters
// Hooks on IGameInput::Get{Current,Next,Previous}Reading, one per distinct
// function address, remembering which interface version it belongs to.
constexpr int kMaxGetters = 16;
struct Getter {
    void* target = nullptr;
    void* original = nullptr;
    int ver = 0;
};
Getter g_get[kMaxGetters];
std::atomic<int> g_get_count{0};
std::atomic<bool> g_logged_getter{false};

void after_get(HRESULT hr, void** reading, int ver) {
    if (SUCCEEDED(hr) && reading && *reading && !g_version_hooked[ver].load()) {
        if (!g_logged_getter.exchange(true)) log("GameInput: the game reads input through %s", kVersions[ver].name);
        hook_reading(*reading, ver);
    }
}

template <int N>
HRESULT STDMETHODCALLTYPE hk_current(void* self, uint32_t kind, void* device, void** reading) {
    HRESULT hr = reinterpret_cast<GetCurrentReadingFn>(g_get[N].original)(self, kind, device, reading);
    after_get(hr, reading, g_get[N].ver);
    return hr;
}

template <int N>
HRESULT STDMETHODCALLTYPE hk_next(void* self, void* ref, uint32_t kind, void* device, void** reading) {
    HRESULT hr = reinterpret_cast<GetNextReadingFn>(g_get[N].original)(self, ref, kind, device, reading);
    after_get(hr, reading, g_get[N].ver);
    return hr;
}

template <int... I>
struct GetterDetours {
    static void* current(int i) {
        static void* const t[] = {reinterpret_cast<void*>(&hk_current<I>)...};
        return t[i];
    }
    static void* next(int i) {
        static void* const t[] = {reinterpret_cast<void*>(&hk_next<I>)...};
        return t[i];
    }
};
using AllGetters = GetterDetours<0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15>;

void hook_getter(void* target, bool is_current, int ver) {
    std::lock_guard<std::mutex> lock(g_mu);
    int n = g_get_count.load();
    for (int i = 0; i < n; ++i)
        if (g_get[i].target == target) return;   // same function already hooked (shared by versions)
    if (n >= kMaxGetters) return;
    Getter& g = g_get[n];
    g.ver = ver;
    void* detour = is_current ? AllGetters::current(n) : AllGetters::next(n);
    MH_STATUS st = MH_CreateHook(target, detour, &g.original);
    if (st != MH_OK) {
        log("GameInput %s: hooking a reading getter failed (%s)", kVersions[ver].name, MH_StatusToString(st));
        return;
    }
    g.target = target;
    g_get_count = n + 1;
    MH_EnableHook(target);
}

// ------------------------------------------------------------- set-up

std::string hr_text(HRESULT hr) {
    char b[16];
    snprintf(b, sizeof(b), "0x%08lX", static_cast<unsigned long>(hr));
    return b;
}

// Try every interface version on one GameInput module. Returns true once the
// getters are hooked (readings get hooked as soon as the game asks for one).
bool hook_module(HMODULE mod, const char* mod_name, bool verbose) {
    auto init = reinterpret_cast<GameInputInitializeFn>(reinterpret_cast<void*>(GetProcAddress(mod, "GameInputInitialize")));
    auto create = reinterpret_cast<GameInputCreateFn>(reinterpret_cast<void*>(GetProcAddress(mod, "GameInputCreate")));
    std::string report = std::string(mod_name) + ": GameInputInitialize " + (init ? "yes" : "no") +
                         ", GameInputCreate " + (create ? "yes" : "no");
    IUnknown* legacy = nullptr;
    if (create) {
        HRESULT hr = create(reinterpret_cast<void**>(&legacy));
        if (FAILED(hr)) {
            legacy = nullptr;
            report += " (create " + hr_text(hr) + ")";
        }
    }
    bool any = false;
    for (int ver = 0; ver < kVersionCount; ++ver) {
        const Version& v = kVersions[ver];
        void* gi = nullptr;
        HRESULT hr = E_NOINTERFACE;
        if (init) hr = init(v.iid, &gi);
        if ((FAILED(hr) || !gi) && legacy) hr = legacy->QueryInterface(v.iid, &gi);
        if (FAILED(hr) || !gi) {
            report += std::string("; ") + v.name + " " + hr_text(hr);
            continue;
        }
        any = true;
        void** vt = vtable(gi);
        hook_getter(vt[kGetCurrentReading], true, ver);
        hook_getter(vt[kGetNextReading], false, ver);
        hook_getter(vt[kGetPreviousReading], false, ver);
        // Also hook the key functions now if a reading is available.
        void* reading = nullptr;
        auto get = reinterpret_cast<GetCurrentReadingFn>(vt[kGetCurrentReading]);
        HRESULT rk = get(gi, kKindKeyboard, nullptr, &reading);
        if (FAILED(rk) || !reading) rk = get(gi, kKindMouse, nullptr, &reading);
        if (SUCCEEDED(rk) && reading) {
            hook_reading(reading, ver);
            static_cast<IUnknown*>(reading)->Release();
        }
        report += std::string("; ") + v.name + " ok" + (SUCCEEDED(rk) ? "" : " (no reading yet " + hr_text(rk) + ")");
        static_cast<IUnknown*>(gi)->Release();
    }
    if (legacy) legacy->Release();
    if (verbose || any) log("%s", report.c_str());
    return any;
}

DWORD WINAPI gameinput_thread(void*) {
    const struct { const wchar_t* w; const char* a; } mods[] = {
        {L"GameInputRedist.dll", "GameInputRedist.dll"},
        {L"GameInput.dll", "GameInput.dll"},
    };
    bool done[2] = {false, false};
    for (int t = 0; t < 900; ++t) {   // about 15 minutes
        for (int i = 0; i < 2; ++i) {
            if (done[i]) continue;
            HMODULE m = GetModuleHandleW(mods[i].w);
            if (m) done[i] = hook_module(m, mods[i].a, t == 0 || t == 20 || t == 120);
        }
        if (t == 20) log_input_modules("20 s after start");
        if ((done[0] && done[1]) || ((done[0] || done[1]) && t > 60)) break;
        Sleep(1000);
    }
    if (!done[0] && !done[1]) log("GameInput: no GameInput module found in the game");
    return 0;
}

}  // namespace

void log_input_modules(const char* when) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, GetCurrentProcessId());
    if (snap == INVALID_HANDLE_VALUE) return;
    MODULEENTRY32W me{};
    me.dwSize = sizeof(me);
    std::string found;
    if (Module32FirstW(snap, &me)) {
        do {
            std::wstring name = me.szModule;
            std::wstring low = name;
            for (auto& c : low) c = static_cast<wchar_t>(towlower(c));
            if (low.find(L"input") != std::wstring::npos || low.find(L"hid") != std::wstring::npos ||
                low.find(L"steam") != std::wstring::npos || low.find(L"sdl") != std::wstring::npos) {
                char a[MAX_PATH];
                WideCharToMultiByte(CP_UTF8, 0, name.c_str(), -1, a, sizeof(a), nullptr, nullptr);
                found += (found.empty() ? "" : ", ") + std::string(a);
            }
        } while (Module32NextW(snap, &me));
    }
    CloseHandle(snap);
    log("input modules loaded (%s): %s", when, found.empty() ? "none" : found.c_str());
}

void start_gameinput_hooks() {
    for (auto& h : g_version_hooked) h = false;
    HANDLE t = CreateThread(nullptr, 0, gameinput_thread, nullptr, 0, nullptr);
    if (t) CloseHandle(t);
}

}  // namespace qs
