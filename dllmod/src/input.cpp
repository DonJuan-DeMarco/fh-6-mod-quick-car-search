// Keyboard: a low-level keyboard hook (the same mechanism the companion app
// uses), running on its own thread inside the game process. Blocking a key
// here hides it from the game whether the game reads window messages, Raw
// Input or GameInput. Mirrors quicksearch/keys.py.
#include <windows.h>

#include <set>

#include "app.hpp"

namespace qs {

std::atomic<bool> g_search_mode{false};

namespace {

HHOOK g_hook = nullptr;
std::set<DWORD> g_swallowed;   // keys whose press we hid, so we hide the release too
std::atomic<bool> g_held[256];  // same set, readable from the game's threads
std::atomic<int> g_held_count{0};

void mark_held(DWORD vk, bool held) {
    if (vk >= 256) return;
    if (g_held[vk].exchange(held) != held) g_held_count += held ? 1 : -1;
}

bool down(int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; }

bool swallow(DWORD vk) {
    g_swallowed.insert(vk);
    mark_held(vk, true);
    return true;
}

DWORD g_thread_id = 0;
constexpr UINT kRehook = WM_APP + 1;

void set_mode(bool on) {
    if (g_search_mode.exchange(on) != on) post_key_event(on ? KeyEvent::ModeOn : KeyEvent::ModeOff);
    // Low-level hooks run newest first. Anything the game hooked after us
    // (DirectInput, overlays) would see keys before we can hide them, so put
    // ours back at the front whenever search starts.
    if (on) PostThreadMessageW(g_thread_id, kRehook, 0, 0);
}

// Map a key to a search event. Virtual-key codes don't depend on the
// keyboard layout for letters and digits, so this works on Cyrillic layouts too.
bool route(DWORD vk, bool shift) {
    if (vk >= 'A' && vk <= 'Z') return post_key_event(KeyEvent::Char, static_cast<char>(vk - 'A' + 'a')), true;
    if (vk >= '0' && vk <= '9' && !shift) return post_key_event(KeyEvent::Char, static_cast<char>(vk)), true;
    if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) return post_key_event(KeyEvent::Char, static_cast<char>('0' + vk - VK_NUMPAD0)), true;
    switch (vk) {
        case VK_SPACE: post_key_event(KeyEvent::Char, ' '); return true;
        case VK_OEM_MINUS: post_key_event(KeyEvent::Char, '-'); return true;
        // Filter operators (c:s1, pi>800, y<1990), US layout positions.
        case VK_OEM_1: if (shift) { post_key_event(KeyEvent::Char, ':'); return true; } return false;
        case VK_OEM_PERIOD: if (shift) { post_key_event(KeyEvent::Char, '>'); return true; } return false;
        case VK_OEM_COMMA: if (shift) { post_key_event(KeyEvent::Char, '<'); return true; } return false;
        case VK_OEM_PLUS: if (!shift) { post_key_event(KeyEvent::Char, '='); return true; } return false;
        case VK_BACK: post_key_event(KeyEvent::Back); return true;
        case VK_RETURN: post_key_event(KeyEvent::Enter); return true;
        case VK_ESCAPE: post_key_event(KeyEvent::Esc); return true;
        case VK_UP: post_key_event(KeyEvent::Move, 0, -1); return true;
        case VK_DOWN: post_key_event(KeyEvent::Move, 0, 1); return true;
        case VK_LEFT: post_key_event(KeyEvent::Move, 0, -1); return true;
        case VK_RIGHT: post_key_event(KeyEvent::Move, 0, 1); return true;
        case VK_PRIOR: post_key_event(KeyEvent::Move, 0, -5); return true;
        case VK_NEXT: post_key_event(KeyEvent::Move, 0, 5); return true;
        default: return false;
    }
}

// true = hide this key from the game.
bool decide(DWORD vk, bool is_down) {
    if (!is_down) {
        mark_held(vk, false);
        if (g_swallowed.erase(vk)) return true;
        return false;
    }
    bool ctrl = down(VK_CONTROL), alt = down(VK_MENU), shift = down(VK_SHIFT);
    bool mode = g_search_mode.load();
    if (static_cast<int>(vk) == config().toggle_vk && !ctrl && !alt) {
        if (mode || game_has_focus()) {
            set_mode(!mode);
            return swallow(vk);
        }
        return false;
    }
    if (!mode) return false;
    if (ctrl || alt || down(VK_LWIN) || down(VK_RWIN)) return false;
    if (!game_has_focus()) {
        set_mode(false);   // alt-tabbed away: give keys back
        return false;
    }
    if (!route(vk, shift)) return false;
    return swallow(vk);
}

LRESULT CALLBACK hook_proc(int code, WPARAM wp, LPARAM lp) {
    if (code == HC_ACTION) {
        auto* k = reinterpret_cast<KBDLLHOOKSTRUCT*>(lp);
        bool injected = (k->flags & LLKHF_INJECTED) != 0;
        bool is_down = wp == WM_KEYDOWN || wp == WM_SYSKEYDOWN;
        bool is_up = wp == WM_KEYUP || wp == WM_SYSKEYUP;
        if (injected && is_down && g_search_mode.load()) stat(kStatLLInjected);
        if (!injected && (is_down || is_up)) {
            bool hide = decide(k->vkCode, is_down);
            if (is_down && g_search_mode.load()) stat(hide ? kStatLLRouted : kStatLLPassed);
            if (hide) return 1;
        }
    }
    return CallNextHookEx(g_hook, code, wp, lp);
}

DWORD WINAPI hook_thread(void*) {
    g_keyboard_hook_thread = GetCurrentThreadId();
    g_thread_id = GetCurrentThreadId();
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&hook_proc), &self);
    g_hook = SetWindowsHookExW(WH_KEYBOARD_LL, hook_proc, self, 0);
    if (!g_hook) {
        log("keyboard hook failed: %lu", GetLastError());
        return 0;
    }
    log("keyboard hook on");
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (msg.message == kRehook && msg.hwnd == nullptr) {
            HHOOK fresh = SetWindowsHookExW(WH_KEYBOARD_LL, hook_proc, self, 0);
            if (fresh) {
                HHOOK old = g_hook;
                g_hook = fresh;
                UnhookWindowsHookEx(old);
            }
            continue;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    UnhookWindowsHookEx(g_hook);
    return 0;
}

}  // namespace

bool key_is_held_back(unsigned vk) { return vk < 256 && g_held[vk].load(); }
bool any_key_held_back() { return g_held_count.load() > 0; }

bool game_has_focus() {
    HWND fg = GetForegroundWindow();
    if (!fg) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(fg, &pid);
    return pid == GetCurrentProcessId();
}

void start_keyboard_hook() {
    HANDLE t = CreateThread(nullptr, 0, hook_thread, nullptr, 0, nullptr);
    if (t) {
        // Low-level hooks are called synchronously for every key in the
        // system; keep this thread responsive even when the game is busy.
        SetThreadPriority(t, THREAD_PRIORITY_TIME_CRITICAL);
        CloseHandle(t);
    }
}

}  // namespace qs
