// Hide typed keys from the other ways a game can read the keyboard:
// GetAsyncKeyState / GetKeyState / GetKeyboardState polling, Raw Input and
// key messages in the game's message queue.
// The low-level hook in input.cpp should already stop these, so these hooks
// are a safety net; each logs the first time it actually hides a key, which
// tells us which path the game uses.
#include <windows.h>

#include <atomic>

#include "MinHook.h"

#include "app.hpp"

namespace qs {

std::atomic<unsigned long> g_keyboard_hook_thread{0};   // input.cpp's thread sees real key states

namespace {

using GetAsyncKeyStateFn = SHORT(WINAPI*)(int);
using GetKeyStateFn = SHORT(WINAPI*)(int);
using GetKeyboardStateFn = BOOL(WINAPI*)(PBYTE);
using GetRawInputDataFn = UINT(WINAPI*)(HRAWINPUT, UINT, LPVOID, PUINT, UINT);
using GetRawInputBufferFn = UINT(WINAPI*)(PRAWINPUT, PUINT, UINT);
using GetMessageFn = BOOL(WINAPI*)(LPMSG, HWND, UINT, UINT);
using PeekMessageFn = BOOL(WINAPI*)(LPMSG, HWND, UINT, UINT, UINT);
using SetHookFn = HHOOK(WINAPI*)(int, HOOKPROC, HINSTANCE, DWORD);

GetAsyncKeyStateFn o_async = nullptr;
GetKeyStateFn o_keystate = nullptr;
GetKeyboardStateFn o_kbstate = nullptr;
GetRawInputDataFn o_rawdata = nullptr;
GetRawInputBufferFn o_rawbuf = nullptr;
GetMessageFn o_getmsg_w = nullptr, o_getmsg_a = nullptr;
PeekMessageFn o_peekmsg_w = nullptr, o_peekmsg_a = nullptr;
SetHookFn o_sethook_w = nullptr, o_sethook_a = nullptr;

std::atomic<unsigned> g_logged{0};

bool active() { return g_search_mode.load() || any_key_held_back(); }
bool hide(int vk) { return vk >= 0 && vk < 256 && (g_search_mode.load() || key_is_held_back(static_cast<unsigned>(vk))); }
bool ours() { return GetCurrentThreadId() == g_keyboard_hook_thread.load(); }

void note(unsigned bit, const char* what) {
    stat(bit == 8 ? kStatRawHid : bit == 16 ? kStatMsgHid : kStatWin32Hid);
    if (!(g_logged.fetch_or(bit) & bit)) log("hid a key from the game via %s", what);
}

SHORT WINAPI hk_async(int vk) {
    SHORT r = o_async(vk);
    if (r && active() && !ours() && hide(vk)) {
        note(1, "GetAsyncKeyState");
        return 0;
    }
    return r;
}

SHORT WINAPI hk_keystate(int vk) {
    SHORT r = o_keystate(vk);
    if ((r & 0x8000) && active() && !ours() && hide(vk)) {
        note(2, "GetKeyState");
        return static_cast<SHORT>(r & 1);   // keep the toggle bit
    }
    return r;
}

BOOL WINAPI hk_kbstate(PBYTE keys) {
    BOOL ok = o_kbstate(keys);
    if (ok && keys && active() && !ours()) {
        for (int vk = 0; vk < 256; ++vk) {
            if ((keys[vk] & 0x80) && hide(vk)) {
                keys[vk] &= 0x01;
                note(4, "GetKeyboardState");
            }
        }
    }
    return ok;
}

// A hidden key becomes an unassigned one, which games ignore.
void scrub(RAWINPUT* r) {
    if (r->header.dwType == RIM_TYPEKEYBOARD && hide(r->data.keyboard.VKey)) {
        r->data.keyboard.VKey = 0xFF;
        r->data.keyboard.MakeCode = 0;
        r->data.keyboard.Message = WM_NULL;
        note(8, "Raw Input");
    }
}

UINT WINAPI hk_rawdata(HRAWINPUT h, UINT cmd, LPVOID data, PUINT size, UINT header) {
    UINT r = o_rawdata(h, cmd, data, size, header);
    if (cmd == RID_INPUT && data && r != static_cast<UINT>(-1) && r >= sizeof(RAWINPUTHEADER) && active() && !ours())
        scrub(static_cast<RAWINPUT*>(data));
    return r;
}

UINT WINAPI hk_rawbuf(PRAWINPUT data, PUINT size, UINT header) {
    UINT n = o_rawbuf(data, size, header);
    if (data && n != static_cast<UINT>(-1) && n > 0 && active() && !ours()) {
        RAWINPUT* r = data;
        for (UINT i = 0; i < n; ++i) {
            scrub(r);
            // NEXTRAWINPUTBLOCK: records are 8-byte aligned in a 64-bit process.
            r = reinterpret_cast<RAWINPUT*>((reinterpret_cast<ULONG_PTR>(r) + r->header.dwSize + 7) & ~static_cast<ULONG_PTR>(7));
        }
    }
    return n;
}

// Key messages that reach the game's queue although the low-level hook
// blocked the key (seen in Vladyslav's logs: the game's own key state showed
// searched keys as down on every other search). Turn them into WM_NULL before
// the game sees them. Key-ups always pass so nothing sticks.
void filter(MSG* m) {
    if (!m || !active() || ours()) return;
    switch (m->message) {
        case WM_KEYDOWN:
        case WM_SYSKEYDOWN:
            if (hide(static_cast<int>(m->wParam))) break;
            return;
        case WM_CHAR:
        case WM_SYSCHAR:
        case WM_DEADCHAR:
        case WM_SYSDEADCHAR:
        case WM_UNICHAR:
            if (g_search_mode.load()) break;
            return;
        default:
            return;
    }
    m->message = WM_NULL;
    m->wParam = 0;
    m->lParam = 0;
    note(16, "window messages");
}

BOOL WINAPI hk_getmsg_w(LPMSG m, HWND h, UINT a, UINT b) {
    BOOL r = o_getmsg_w(m, h, a, b);
    if (r > 0) filter(m);
    return r;
}
BOOL WINAPI hk_getmsg_a(LPMSG m, HWND h, UINT a, UINT b) {
    BOOL r = o_getmsg_a(m, h, a, b);
    if (r > 0) filter(m);
    return r;
}
BOOL WINAPI hk_peekmsg_w(LPMSG m, HWND h, UINT a, UINT b, UINT flags) {
    BOOL r = o_peekmsg_w(m, h, a, b, flags);
    if (r) filter(m);
    return r;
}
BOOL WINAPI hk_peekmsg_a(LPMSG m, HWND h, UINT a, UINT b, UINT flags) {
    BOOL r = o_peekmsg_a(m, h, a, b, flags);
    if (r) filter(m);
    return r;
}

// Who else hooks the keyboard in this process: a hook installed after ours
// sees keys first, before we can hide them.
void note_hook(int id, HOOKPROC proc, DWORD thread) {
    if (id != WH_KEYBOARD_LL && id != WH_KEYBOARD) return;
    if (GetCurrentThreadId() == g_keyboard_hook_thread.load()) return;
    HMODULE m = nullptr;
    char name[MAX_PATH] = "?";
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(proc), &m))
        GetModuleFileNameA(m, name, MAX_PATH);
    log("keyboard hook (%s) installed by %s, thread %lu", id == WH_KEYBOARD_LL ? "low-level" : "thread", name, thread);
}
HHOOK WINAPI hk_sethook_w(int id, HOOKPROC proc, HINSTANCE inst, DWORD thread) {
    note_hook(id, proc, thread);
    return o_sethook_w(id, proc, inst, thread);
}
HHOOK WINAPI hk_sethook_a(int id, HOOKPROC proc, HINSTANCE inst, DWORD thread) {
    note_hook(id, proc, thread);
    return o_sethook_a(id, proc, inst, thread);
}

void hook(HMODULE m, const char* name, void* detour, void* original) {
    void* target = reinterpret_cast<void*>(GetProcAddress(m, name));
    if (!target) return;
    MH_STATUS st = MH_CreateHook(target, detour, reinterpret_cast<LPVOID*>(original));
    if (st == MH_OK) st = MH_EnableHook(target);
    if (st != MH_OK) log("hook %s failed: %s", name, MH_StatusToString(st));
}

}  // namespace

void install_win32_key_hooks() {
    HMODULE u = GetModuleHandleW(L"user32.dll");
    if (!u) u = LoadLibraryW(L"user32.dll");
    if (!u) return;
    hook(u, "GetAsyncKeyState", reinterpret_cast<void*>(&hk_async), &o_async);
    hook(u, "GetKeyState", reinterpret_cast<void*>(&hk_keystate), &o_keystate);
    hook(u, "GetKeyboardState", reinterpret_cast<void*>(&hk_kbstate), &o_kbstate);
    hook(u, "GetRawInputData", reinterpret_cast<void*>(&hk_rawdata), &o_rawdata);
    hook(u, "GetRawInputBuffer", reinterpret_cast<void*>(&hk_rawbuf), &o_rawbuf);
    hook(u, "GetMessageW", reinterpret_cast<void*>(&hk_getmsg_w), &o_getmsg_w);
    hook(u, "GetMessageA", reinterpret_cast<void*>(&hk_getmsg_a), &o_getmsg_a);
    hook(u, "PeekMessageW", reinterpret_cast<void*>(&hk_peekmsg_w), &o_peekmsg_w);
    hook(u, "PeekMessageA", reinterpret_cast<void*>(&hk_peekmsg_a), &o_peekmsg_a);
    hook(u, "SetWindowsHookExW", reinterpret_cast<void*>(&hk_sethook_w), &o_sethook_w);
    hook(u, "SetWindowsHookExA", reinterpret_cast<void*>(&hk_sethook_a), &o_sethook_a);
    log("Win32 key hooks on");
}

}  // namespace qs
