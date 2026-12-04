// Hide typed keys from DirectInput 8 keyboard reads.
//
// The third in-game log showed FH6 has dinput8.dll loaded and no GameInput,
// while keys still leaked past the low-level keyboard hook. DirectInput reads
// the keyboard itself, so while search mode is on its keyboard reads report
// no new key presses:
//   * GetDeviceState (the 256-byte key array): searched keys read as up;
//   * GetDeviceData (buffered events): key-down events of searched keys are
//     dropped. Key-ups always pass, so no key can get stuck down in the game.
// Keys pressed during search stay hidden until released, so the Enter that
// picks a car doesn't also open it.
//
// The functions are found on a keyboard device we create ourselves; every
// DirectInput device uses the same implementation, so the game's go through
// the hooks too. Only DirectInput's functions are hooked.
#define DIRECTINPUT_VERSION 0x0800
#include <windows.h>
#include <dinput.h>

#include <atomic>
#include <mutex>
#include <unordered_set>

#include "MinHook.h"

#include "app.hpp"

namespace qs {
namespace {

constexpr int kGetCapabilities = 3;   // IDirectInputDevice8{A,W} vtable slots
constexpr int kGetDeviceState = 9;
constexpr int kGetDeviceData = 10;

using GetCapsFn = HRESULT(STDMETHODCALLTYPE*)(void*, DIDEVCAPS*);
using GetStateFn = HRESULT(STDMETHODCALLTYPE*)(void*, DWORD, void*);
using GetDataFn = HRESULT(STDMETHODCALLTYPE*)(void*, DWORD, DIDEVICEOBJECTDATA*, DWORD*, DWORD);
using CreateFn = HRESULT(WINAPI*)(HINSTANCE, DWORD, REFIID, void**, IUnknown*);

constexpr int kMaxSlots = 4;   // A and W interfaces may or may not share code
struct Slot {
    void* state_target = nullptr;
    void* data_target = nullptr;
    GetStateFn o_state = nullptr;
    GetDataFn o_data = nullptr;
};
Slot g_slots[kMaxSlots];
int g_slot_count = 0;

UINT g_dik_to_vk[256];
std::mutex g_kb_mu;
std::unordered_set<void*> g_seen_keyboards;   // for the log only
std::atomic<bool> g_logged{false};

// Asked again on every read during search (not cached by address): the game
// may release a device and get a new one at the same address, e.g. a mouse
// where a keyboard was, and a stale answer would let keys through.
bool is_keyboard(void* dev) {
    DIDEVCAPS caps{};
    caps.dwSize = sizeof(caps);
    auto get_caps = reinterpret_cast<GetCapsFn>((*reinterpret_cast<void***>(dev))[kGetCapabilities]);
    bool kb = SUCCEEDED(get_caps(dev, &caps)) && GET_DIDEVICE_TYPE(caps.dwDevType) == DI8DEVTYPE_KEYBOARD;
    stat(kb ? kStatDiKbReads : kStatDiOtherReads);
    if (kb) {
        std::lock_guard<std::mutex> lock(g_kb_mu);
        if (g_seen_keyboards.insert(dev).second && g_seen_keyboards.size() <= 16)
            log("DirectInput: game keyboard device %p (%zu so far)", dev, g_seen_keyboards.size());
    }
    return kb;
}

bool active() { return g_search_mode.load() || any_key_held_back(); }
bool hide_dik(DWORD dik) {
    return g_search_mode.load() || (dik < 256 && key_is_held_back(g_dik_to_vk[dik]));
}

void note() {
    stat(kStatDiHid);
    if (!g_logged.exchange(true)) log("DirectInput: hid keys from the game (working)");
}

template <int N>
HRESULT STDMETHODCALLTYPE hk_state(void* dev, DWORD size, void* data) {
    HRESULT hr = g_slots[N].o_state(dev, size, data);
    if (SUCCEEDED(hr) && data && size == 256 && active() && is_keyboard(dev)) {
        auto* keys = static_cast<BYTE*>(data);
        for (DWORD dik = 0; dik < 256; ++dik) {
            if ((keys[dik] & 0x80) && hide_dik(dik)) {
                keys[dik] = 0;
                note();
            }
        }
    }
    return hr;
}

template <int N>
HRESULT STDMETHODCALLTYPE hk_data(void* dev, DWORD stride, DIDEVICEOBJECTDATA* items, DWORD* count, DWORD flags) {
    HRESULT hr = g_slots[N].o_data(dev, stride, items, count, flags);
    if (SUCCEEDED(hr) && items && count && *count && stride >= sizeof(DIDEVICEOBJECTDATA_DX3) && active() &&
        is_keyboard(dev)) {
        auto* base = reinterpret_cast<BYTE*>(items);
        DWORD w = 0;
        for (DWORD i = 0; i < *count; ++i) {
            auto* e = reinterpret_cast<DIDEVICEOBJECTDATA*>(base + static_cast<size_t>(i) * stride);
            bool down = (e->dwData & 0x80) != 0;
            if (down && hide_dik(e->dwOfs)) {
                note();
                continue;
            }
            if (w != i) memmove(base + static_cast<size_t>(w) * stride, e, stride);
            ++w;
        }
        *count = w;
    }
    return hr;
}

void* state_detour(int i) {
    static void* const t[] = {(void*)&hk_state<0>, (void*)&hk_state<1>, (void*)&hk_state<2>, (void*)&hk_state<3>};
    return t[i];
}
void* data_detour(int i) {
    static void* const t[] = {(void*)&hk_data<0>, (void*)&hk_data<1>, (void*)&hk_data<2>, (void*)&hk_data<3>};
    return t[i];
}

void hook_device(void* dev, const char* which) {
    void** vt = *reinterpret_cast<void***>(dev);
    void* st = vt[kGetDeviceState];
    void* dt = vt[kGetDeviceData];
    for (int i = 0; i < g_slot_count; ++i)
        if (g_slots[i].state_target == st && g_slots[i].data_target == dt) {
            log("DirectInput %s: shares hooks", which);
            return;
        }
    if (g_slot_count >= kMaxSlots) return;
    int i = g_slot_count;
    Slot& s = g_slots[i];
    MH_STATUS a = MH_CreateHook(st, state_detour(i), reinterpret_cast<LPVOID*>(&s.o_state));
    MH_STATUS b = a == MH_OK ? MH_CreateHook(dt, data_detour(i), reinterpret_cast<LPVOID*>(&s.o_data)) : a;
    if (a != MH_OK || b != MH_OK) {
        if (a == MH_OK) MH_RemoveHook(st);
        log("DirectInput %s: hook failed (%s / %s)", which, MH_StatusToString(a), MH_StatusToString(b));
        return;
    }
    s.state_target = st;
    s.data_target = dt;
    g_slot_count = i + 1;
    MH_EnableHook(st);
    MH_EnableHook(dt);
    log("DirectInput %s: keyboard reads hooked", which);
}

}  // namespace

void install_dinput_hooks() {
    for (UINT dik = 0; dik < 256; ++dik) {
        UINT sc = dik & 0x7F;
        if (dik & 0x80) sc |= 0xE000;   // extended keys (arrows, right Ctrl, ...)
        g_dik_to_vk[dik] = MapVirtualKeyW(sc, MAPVK_VSC_TO_VK_EX);
    }
    HMODULE m = LoadLibraryW(L"dinput8.dll");
    auto create = m ? reinterpret_cast<CreateFn>(reinterpret_cast<void*>(GetProcAddress(m, "DirectInput8Create"))) : nullptr;
    if (!create) {
        log("DirectInput: dinput8.dll not available");
        return;
    }
    HINSTANCE inst = GetModuleHandleW(nullptr);
    struct { const IID* iid; const char* name; } kinds[] = {{&IID_IDirectInput8W, "W"}, {&IID_IDirectInput8A, "A"}};
    for (auto& k : kinds) {
        IDirectInput8W* di = nullptr;   // A and W share the layout of CreateDevice
        HRESULT hr = create(inst, DIRECTINPUT_VERSION, *k.iid, reinterpret_cast<void**>(&di), nullptr);
        if (FAILED(hr) || !di) {
            log("DirectInput %s: create failed 0x%08lX", k.name, static_cast<unsigned long>(hr));
            continue;
        }
        IDirectInputDevice8W* dev = nullptr;
        hr = di->CreateDevice(GUID_SysKeyboard, &dev, nullptr);
        if (SUCCEEDED(hr) && dev) {
            hook_device(dev, k.name);
            dev->Release();
        } else {
            log("DirectInput %s: keyboard device failed 0x%08lX", k.name, static_cast<unsigned long>(hr));
        }
        di->Release();
    }
}

}  // namespace qs
