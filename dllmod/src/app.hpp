// Shared pieces of the in-game search: config, log, the search state and the
// hooks' entry points.
#pragma once

#include <windows.h>

#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

struct ImDrawList;
struct ImFont;

namespace qs {

struct Car;

struct Config {
    std::string toggle_key = "capslock";
    int toggle_vk = VK_CAPITAL;
    double clear_after_seconds = 4.0;
    int overlay_rows = 6;
    int overlay_results = 30;
    bool exit_search_after_pick = true;
    double scale = 1.0;           // UI size on top of the automatic 1440p-based scale
    bool jump_on_enter = true;    // Enter finds the car in the game's list (reads the screen, clicks for you)
    bool jump_click = true;       // click the car's card; false = only move the mouse over it
    bool save_debug_screens = false;  // keep the pictures the jump reads, in quicksearch\debug
    std::string style = "cards";  // "cards": highlight in the game's grid / card strip with pictures; "list": plain rows
    bool blur_background = true;  // fade and blur the game behind the card strip
    bool highlight_on_screen = true;  // read the cards on screen when search opens, glow the matches, ghost the rest
};

// Folder next to the DLL that holds cars.json, config.json and the log.
const std::wstring& data_dir();
const Config& config();
void log(const char* fmt, ...);

// ---- keyboard (input.cpp): a low-level keyboard hook on its own thread.
void start_keyboard_hook();
bool game_has_focus();
extern std::atomic<bool> g_search_mode;   // keys go to the search, not the game
// Keys whose press went to the search and that are still held down: the game
// must not see them until they are released (e.g. the Enter that picks a car).
bool key_is_held_back(unsigned vk);
bool any_key_held_back();

// Per-search counters, logged as one line when search ends, to see which
// path the game reads keys through when one leaks.
enum Stat {
    kStatLLRouted,      // low-level hook: key went to the search
    kStatLLPassed,      // low-level hook: key-down passed on (not a search key)
    kStatLLInjected,    // low-level hook: injected key-down (we never touch those)
    kStatDiKbReads,     // DirectInput keyboard reads by the game
    kStatDiHid,         // DirectInput key presses hidden
    kStatDiOtherReads,  // DirectInput reads of other devices
    kStatWin32Hid,      // GetAsyncKeyState / GetKeyState / GetKeyboardState hid a key
    kStatRawHid,        // Raw Input hid a key
    kStatMsgHid,        // key messages that reached the game's queue, hidden
    kStatCount
};
void stat(Stat s, int n = 1);

// ---- GameInput (gameinput.cpp): hide keys from the game's keyboard readings.
void start_gameinput_hooks();
void log_input_modules(const char* when);
// ---- GetAsyncKeyState / GetKeyState / GetKeyboardState / Raw Input (winkeys.cpp).
void install_win32_key_hooks();
// ---- DirectInput 8 keyboard (dinput.cpp).
void install_dinput_hooks();
extern std::atomic<unsigned long> g_keyboard_hook_thread;

// ---- search state and drawing (app.cpp). Called on the game's render thread.
bool app_load_cars();
void app_tick();                    // apply queued keys, timeouts
bool app_wants_draw();              // anything on screen? (else skip all GPU work)
struct Fonts {
    ImFont* query = nullptr;
    ImFont* row = nullptr;
    ImFont* badge = nullptr;
    ImFont* text_small = nullptr;
    ImFont* pill = nullptr;
    ImFont* hint = nullptr;         // cards style: prompts and the ENTER tag
    ImFont* card_title = nullptr;   // cards style: text on the cards
    ImFont* card_text = nullptr;
    ImFont* card_bold = nullptr;
    float s = 1.0f;                 // UI scale these were built for
};
Fonts build_fonts(float screen_height);
void app_draw(ImDrawList* dl, float width, float height, const Fonts& fonts);
void app_toast(const std::string& text, double seconds);

// Key events from the hook thread to the render thread.
enum class KeyEvent { Char, Back, Enter, Esc, Move, ModeOn, ModeOff };
void post_key_event(KeyEvent kind, char ch = 0, int move = 0);

// ---- D3D12 overlay (overlay.cpp).
bool install_render_hooks();

// A copy of the game's picture, taken in Present before the overlay draws.
struct Frame {
    int w = 0, h = 0;
    std::vector<std::uint8_t> bgra;   // w * h * 4, top-down
    HWND hwnd = nullptr;              // the window it is shown in
};
// Ask the render thread for the next frame; blocks up to timeout_ms.
bool capture_frame(Frame& out, int timeout_ms);

// ---- jump to car (live_jump.cpp): read the game's list and click the car, on a worker thread.
bool start_jump(const Car& car, const std::vector<std::string>& brand_order);   // false = one is running
bool jump_running();

}  // namespace qs
