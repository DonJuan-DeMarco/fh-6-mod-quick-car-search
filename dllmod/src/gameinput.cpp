// Hide typed keys from the game's GameInput keyboard readings.
//
// FH6 reads the keyboard through GameInput, which gets keys from its own
// service, not from window messages or Raw Input. The low-level keyboard hook
// (input.cpp) therefore can't stop them: the first in-game test showed "a"/"d"
// moving through the car list and Enter opening a car while typing a search.
//
// So while search mode is on, keyboard readings report no keys pressed. Keys
// that were pressed during search stay hidden until released, so the Enter that
// picks a car (and leaves search) doesn't also reach the game.
//
// How: once the game has loaded GameInput (GameInput.dll or GameInputRedist.dll),
// create our own GameInput object for every interface version (v0..v4), take a
// keyboard reading from each, and hook the reading's GetKeyCount/GetKeyState
// functions. The game's readings are the same classes, so they go through the
// hooks too. Only GameInput's functions are hooked; the game's code and memory
// are untouched. Vtable slots and IIDs come from the GameInput NuGet headers.
#include <windows.h>
#include <unknwn.h>

#include <atomic>
#include <cstdint>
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
constexpr int kGetCurrentReading = 4;      // IGameInput slot, all versions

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

using GetKeyCountFn = uint32_t(STDMETHODCALLTYPE*)(void*);
using GetKeyStateFn = uint32_t(STDMETHODCALLTYPE*)(void*, uint32_t, KeyState*);
using GetCurrentReadingFn = HRESULT(STDMETHODCALLTYPE*)(void*, uint32_t, void*, void**);
using GameInputInitializeFn = HRESULT(WINAPI*)(REFIID, void**);
using GameInputCreateFn = HRESULT(WINAPI*)(void**);

// One pair of hooks per distinct (GetKeyCount, GetKeyState) implementation.
// Versions usually share them, but a separate trampoline per address keeps it
// right either way.
constexpr int kMaxSlots = 8;
struct Slot {
    void* count_target = nullptr;
    void* state_target = nullptr;
    GetKeyCountFn o_count = nullptr;
    GetKeyStateFn o_state = nullptr;
};
Slot g_slots[kMaxSlots];
int g_slot_count = 0;
std::atomic<bool> g_logged_block{false};

bool hide(uint8_t vk) { return g_search_mode.load() || key_is_held_back(vk); }

// All keys the reading reports, minus the hidden ones.
uint32_t visible_keys(const Slot& s, void* reading, std::vector<KeyState>& out) {
    uint32_t total = s.o_count(reading);
    out.resize(total);
    uint32_t n = total ? s.o_state(reading, total, out.data()) : 0;
    out.resize(n);
    size_t w = 0;
    for (size_t i = 0; i < out.size(); ++i)
        if (!hide(out[i].virtualKey)) out[w++] = out[i];
    if (w != out.size() && !g_logged_block.exchange(true)) log("GameInput: hiding keys from the game while searching");
    out.resize(w);
    return static_cast<uint32_t>(w);
}

template <int N>
uint32_t STDMETHODCALLTYPE hk_count(void* reading) {
    const Slot& s = g_slots[N];
    if (!g_search_mode.load() && !any_key_held_back()) return s.o_count(reading);
    thread_local std::vector<KeyState> keys;
    return visible_keys(s, reading, keys);
}

template <int N>
uint32_t STDMETHODCALLTYPE hk_state(void* reading, uint32_t count, KeyState* arr) {
    const Slot& s = g_slots[N];
    if (!g_search_mode.load() && !any_key_held_back()) return s.o_state(reading, count, arr);
    thread_local std::vector<KeyState> keys;
    uint32_t n = visible_keys(s, reading, keys);
    if (n > count) n = count;
    for (uint32_t i = 0; i < n; ++i) arr[i] = keys[i];
    return n;
}

template <int... I>
struct Detours {
    static void* count(int i) {
        static void* const table[] = {reinterpret_cast<void*>(&hk_count<I>)...};
        return table[i];
    }
    static void* state(int i) {
        static void* const table[] = {reinterpret_cast<void*>(&hk_state<I>)...};
        return table[i];
    }
};
using AllDetours = Detours<0, 1, 2, 3, 4, 5, 6, 7>;

void** vtable(void* com) { return *reinterpret_cast<void***>(com); }

void hook_reading(void* reading, const Version& v) {
    void** vt = vtable(reading);
    void* count_target = vt[v.key_count_slot];
    void* state_target = vt[v.key_state_slot];
    for (int i = 0; i < g_slot_count; ++i)
        if (g_slots[i].count_target == count_target && g_slots[i].state_target == state_target) return;
    if (g_slot_count >= kMaxSlots) return;
    int i = g_slot_count;
    Slot& s = g_slots[i];
    if (MH_CreateHook(count_target, AllDetours::count(i), reinterpret_cast<LPVOID*>(&s.o_count)) != MH_OK ||
        MH_CreateHook(state_target, AllDetours::state(i), reinterpret_cast<LPVOID*>(&s.o_state)) != MH_OK) {
        log("GameInput %s: hooking key functions failed", v.name);
        MH_RemoveHook(count_target);
        return;
    }
    s.count_target = count_target;
    s.state_target = state_target;
    g_slot_count = i + 1;
    MH_EnableHook(count_target);
    MH_EnableHook(state_target);
    log("GameInput %s: keyboard readings hooked", v.name);
}

// Try every interface version on one GameInput module. Returns how many
// versions gave a keyboard reading (0 = try again later).
int hook_module(HMODULE mod, const char* mod_name) {
    auto init = reinterpret_cast<GameInputInitializeFn>(reinterpret_cast<void*>(GetProcAddress(mod, "GameInputInitialize")));
    auto create = reinterpret_cast<GameInputCreateFn>(reinterpret_cast<void*>(GetProcAddress(mod, "GameInputCreate")));
    IUnknown* legacy = nullptr;
    if (create && FAILED(create(reinterpret_cast<void**>(&legacy)))) legacy = nullptr;
    int found = 0;
    for (const auto& v : kVersions) {
        void* gi = nullptr;
        if (init && SUCCEEDED(init(v.iid, &gi)) && gi) {
        } else if (legacy && SUCCEEDED(legacy->QueryInterface(v.iid, &gi)) && gi) {
        } else {
            continue;
        }
        void* reading = nullptr;
        auto get = reinterpret_cast<GetCurrentReadingFn>(vtable(gi)[kGetCurrentReading]);
        if (SUCCEEDED(get(gi, kKindKeyboard, nullptr, &reading)) && reading) {
            hook_reading(reading, v);
            static_cast<IUnknown*>(reading)->Release();
            ++found;
        }
        static_cast<IUnknown*>(gi)->Release();
    }
    if (legacy) legacy->Release();
    if (found) log("GameInput: %s checked, %d version(s) hooked", mod_name, found);
    return found;
}

DWORD WINAPI gameinput_thread(void*) {
    const struct { const wchar_t* w; const char* a; } mods[] = {
        {L"GameInputRedist.dll", "GameInputRedist.dll"},
        {L"GameInput.dll", "GameInput.dll"},
    };
    bool done[2] = {false, false};
    // The game loads GameInput during start-up; keyboard readings exist once a
    // key has been seen. Keep looking for a few minutes, cheaply.
    for (int t = 0; t < 600; ++t) {
        for (int i = 0; i < 2; ++i) {
            if (done[i]) continue;
            HMODULE m = GetModuleHandleW(mods[i].w);
            if (m && hook_module(m, mods[i].a) > 0) done[i] = true;
        }
        if (done[0] || done[1]) {
            // Give the other module a little longer in case the game uses both.
            if (t > 30 || (done[0] && done[1])) break;
        }
        Sleep(t < 60 ? 500 : 1000);
    }
    if (!done[0] && !done[1]) log("GameInput: not found or no keyboard reading; keys may reach the game");
    return 0;
}

}  // namespace

void start_gameinput_hooks() {
    HANDLE t = CreateThread(nullptr, 0, gameinput_thread, nullptr, 0, nullptr);
    if (t) CloseHandle(t);
}

}  // namespace qs
