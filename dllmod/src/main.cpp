// Entry point. DllMain only starts a thread; everything else happens there,
// outside the loader lock.
#include <windows.h>

#include <cstdarg>
#include <cwctype>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "MinHook.h"

#include "app.hpp"
#include "ocr.hpp"

#ifndef QS_VERSION
#define QS_VERSION "dev"
#endif

namespace qs {
namespace {

HMODULE g_self = nullptr;
std::wstring g_dir;
Config g_config;
std::mutex g_log_mu;

std::wstring module_path(HMODULE m) {
    std::wstring buf(MAX_PATH, L'\0');
    for (;;) {
        DWORD n = GetModuleFileNameW(m, buf.data(), static_cast<DWORD>(buf.size()));
        if (n == 0) return L"";
        if (n < buf.size()) {
            buf.resize(n);
            return buf;
        }
        buf.resize(buf.size() * 2);
    }
}

std::wstring dir_of(const std::wstring& path) {
    auto pos = path.find_last_of(L"\\/");
    return pos == std::wstring::npos ? L"." : path.substr(0, pos);
}

std::wstring file_of(const std::wstring& path) {
    auto pos = path.find_last_of(L"\\/");
    return pos == std::wstring::npos ? path : path.substr(pos + 1);
}

std::wstring lower(std::wstring s) {
    for (auto& c : s) c = static_cast<wchar_t>(towlower(c));
    return s;
}

const struct { const char* name; int vk; } kToggleKeys[] = {
    {"capslock", VK_CAPITAL}, {"f1", VK_F1}, {"f2", VK_F2}, {"f3", VK_F3}, {"f4", VK_F4},
    {"f5", VK_F5}, {"f6", VK_F6}, {"f7", VK_F7}, {"f8", VK_F8}, {"f9", VK_F9},
    {"f10", VK_F10}, {"f11", VK_F11}, {"f12", VK_F12}, {"scrolllock", VK_SCROLL},
    {"pause", VK_PAUSE}, {"insert", VK_INSERT}, {"backquote", VK_OEM_3}, {"`", VK_OEM_3},
};

void load_config() {
    std::ifstream f(std::filesystem::path(data_dir() + L"\\config.json"), std::ios::binary);
    if (!f) {
        log("no config.json, using defaults");
        return;
    }
    try {
        std::stringstream ss;
        ss << f.rdbuf();
        auto j = nlohmann::json::parse(ss.str());
        Config c;
        c.toggle_key = j.value("toggle_key", c.toggle_key);
        c.clear_after_seconds = j.value("clear_after_seconds", c.clear_after_seconds);
        c.overlay_rows = j.value("overlay_rows", c.overlay_rows);
        c.overlay_results = j.value("overlay_results", c.overlay_results);
        c.exit_search_after_pick = j.value("exit_search_after_pick", c.exit_search_after_pick);
        c.scale = j.value("scale", c.scale);
        c.jump_on_enter = j.value("jump_on_enter", c.jump_on_enter);
        c.jump_click = j.value("jump_click", c.jump_click);
        c.save_debug_screens = j.value("save_debug_screens", c.save_debug_screens);
        c.style = j.value("style", c.style);
        if (c.style != "cards" && c.style != "list") c.style = "cards";
        c.blur_background = j.value("blur_background", c.blur_background);
        c.highlight_on_screen = j.value("highlight_on_screen", c.highlight_on_screen);
        bool found = false;
        for (const auto& k : kToggleKeys) {
            if (c.toggle_key == k.name) {
                c.toggle_vk = k.vk;
                found = true;
            }
        }
        if (!found) {
            log("unknown toggle_key '%s', using capslock", c.toggle_key.c_str());
            c.toggle_key = "capslock";
            c.toggle_vk = VK_CAPITAL;
        }
        if (c.overlay_rows < 1) c.overlay_rows = 1;
        if (c.overlay_results < c.overlay_rows) c.overlay_results = c.overlay_rows;
        if (c.scale < 0.3 || c.scale > 4.0) c.scale = 1.0;
        g_config = c;
        log("config: toggle=%s rows=%d scale=%.2f jump=%d click=%d debug_screens=%d style=%s blur=%d highlight=%d",
            c.toggle_key.c_str(), c.overlay_rows, c.scale, c.jump_on_enter, c.jump_click, c.save_debug_screens,
            c.style.c_str(), c.blur_background, c.highlight_on_screen);
    } catch (const std::exception& e) {
        log("config.json ignored: %s", e.what());
    }
}

// When this file is the game's version.dll, also load other mods' renamed
// "<name>-version.dll" files, the same convention as the multiverse loader,
// so it can sit next to e.g. a radio mod. When loaded by multiverse or a mod
// manager under another name, they do this already.
void load_sibling_version_dlls() {
    std::wstring self_name = lower(file_of(module_path(g_self)));
    if (self_name != L"version.dll") return;
    std::wstring game_dir = dir_of(module_path(g_self));
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((game_dir + L"\\*-version.dll").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        std::wstring path = game_dir + L"\\" + fd.cFileName;
        HMODULE m = LoadLibraryW(path.c_str());
        char name[MAX_PATH];
        WideCharToMultiByte(CP_UTF8, 0, fd.cFileName, -1, name, sizeof(name), nullptr, nullptr);
        log("loaded %s: %s", name, m ? "ok" : "FAILED");
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

// FH6QS_SELF_TEST=1 (smoke test only): grab one frame and try Windows OCR on it.
DWORD WINAPI self_test_thread(void*) {
    Frame f;
    if (capture_frame(f, 15000)) log("self-test capture: ok %dx%d", f.w, f.h);
    else log("self-test capture: FAILED");
    std::string err;
    if (ocr_thread_begin(err)) {
        try {
            log("self-test ocr: %zu words", ocr_words(f, nullptr).size());
        } catch (const std::exception& e) {
            log("self-test ocr: %s", e.what());
        }
        ocr_thread_end();
    } else {
        log("self-test ocr unavailable: %s", err.c_str());
    }
    return 0;
}

DWORD WINAPI init_thread(void*) {
    log("---- FH6 Quick Search (in-game) %s starting, pid %lu", QS_VERSION, GetCurrentProcessId());
    load_sibling_version_dlls();
    load_config();
    if (!app_load_cars()) {
        log("no car list, search disabled");
        return 0;
    }
    MH_Initialize();
    start_keyboard_hook();
    install_win32_key_hooks();
    install_dinput_hooks();
    start_gameinput_hooks();
    if (!install_render_hooks()) {
        log("render hooks failed; overlay disabled");
        return 0;
    }
    app_toast("FH6 Quick Search loaded  \xC2\xB7  press " + [] {
        std::string k = g_config.toggle_key;
        for (auto& c : k) c = static_cast<char>(toupper(static_cast<unsigned char>(c)));
        return k == "CAPSLOCK" ? std::string("CAPS LOCK") : k;
    }() + " in a car list", 8.0);
    wchar_t env[8];
    if (GetEnvironmentVariableW(L"FH6QS_SELF_TEST", env, 8) > 0) {
        HANDLE t = CreateThread(nullptr, 0, self_test_thread, nullptr, 0, nullptr);
        if (t) CloseHandle(t);
    }
    return 0;
}

bool is_game_process() {
    wchar_t env[8];
    if (GetEnvironmentVariableW(L"FH6QS_ANY_PROCESS", env, 8) > 0) return true;
    return lower(file_of(module_path(nullptr))) == L"forzahorizon6.exe";
}

}  // namespace

const std::wstring& data_dir() { return g_dir; }
const Config& config() { return g_config; }

void log(const char* fmt, ...) {
    char msg[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    SYSTEMTIME t;
    GetLocalTime(&t);
    std::lock_guard<std::mutex> lock(g_log_mu);
    FILE* f = _wfopen((g_dir + L"\\quicksearch.log").c_str(), L"a");
    if (!f) return;
    fprintf(f, "%02d:%02d:%02d.%03d %s\n", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, msg);
    fclose(f);
}

}  // namespace qs

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        qs::g_self = inst;
        DisableThreadLibraryCalls(inst);
        if (!qs::is_game_process()) return TRUE;   // other programs only get the proxy
        qs::g_dir = qs::dir_of(qs::module_path(inst)) + L"\\quicksearch";
        HANDLE t = CreateThread(nullptr, 0, qs::init_thread, nullptr, 0, nullptr);
        if (t) CloseHandle(t);
    }
    return TRUE;
}
