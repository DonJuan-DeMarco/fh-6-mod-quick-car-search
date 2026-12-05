// "Jump to car" inside the game: jump.cpp's logic (the companion app's, ported)
// driven by the game's own frames, Windows OCR and synthetic mouse/keyboard
// input (SendInput), exactly what a player's hand would do. Mirrors
// LiveScreen and _jump_worker in quicksearch/ingame.py.
#include <windows.h>

#include <algorithm>
#include <cstdlib>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <memory>
#include <stdexcept>

#include "app.hpp"
#include "jump.hpp"
#include "ocr.hpp"
#include "screen_view.hpp"
#include "search.hpp"

namespace qs {
namespace {

std::atomic<bool> g_jumping{false};

struct JumpJob {
    Car car;
    std::vector<std::string> order;
};

void save_bmp(const Frame& f) {
    static int n = 0;
    std::wstring dir = data_dir() + L"\\debug";
    CreateDirectoryW(dir.c_str(), nullptr);
    wchar_t name[64];
    swprintf(name, 64, L"\\jump-%lld-%d.bmp", static_cast<long long>(time(nullptr)), ++n);
    FILE* out = _wfopen((dir + name).c_str(), L"wb");
    if (!out) return;
    std::uint32_t data = static_cast<std::uint32_t>(f.bgra.size());
    std::uint8_t h[54] = {'B', 'M'};
    auto put = [&](int at, std::uint32_t v) {
        for (int i = 0; i < 4; ++i) h[at + i] = static_cast<std::uint8_t>(v >> (8 * i));
    };
    put(2, 54 + data);
    put(10, 54);
    put(14, 40);
    put(18, static_cast<std::uint32_t>(f.w));
    put(22, static_cast<std::uint32_t>(-f.h));   // negative height = top-down rows
    h[26] = 1;
    h[28] = 32;
    put(34, data);
    fwrite(h, 1, sizeof(h), out);
    fwrite(f.bgra.data(), 1, f.bgra.size(), out);
    fclose(out);
}

void send_mouse(DWORD flags, LONG dx = 0, LONG dy = 0) {
    INPUT in{};
    in.type = INPUT_MOUSE;
    in.mi.dx = dx;
    in.mi.dy = dy;
    in.mi.dwFlags = flags;
    SendInput(1, &in, sizeof(in));
}

// Mean per-channel difference over the tabs and card grid, sampled sparsely.
double difference(const Frame& a, const Frame& b) {
    if (a.w != b.w || a.h != b.h || a.bgra.size() != b.bgra.size() || a.w < 16 || a.h < 16) return 255;
    long long sum = 0, n = 0;
    for (int y = a.h * 8 / 100; y < a.h * 88 / 100; y += 6) {
        for (int x = a.w * 5 / 100; x < a.w * 95 / 100; x += 6) {
            size_t i = (static_cast<size_t>(y) * a.w + x) * 4;
            for (int c = 0; c < 3; ++c) sum += std::abs(static_cast<int>(a.bgra[i + c]) - static_cast<int>(b.bgra[i + c]));
            n += 3;
        }
    }
    return n ? static_cast<double>(sum) / n : 0;
}

struct LiveScreen : jump::Screen {
    Frame frame;
    bool lost_focus = false;
    int reads = 0;

    bool grab(int& w, int& h) override {
        if (!game_has_focus()) {
            lost_focus = true;
            return false;
        }
        if (!capture_frame(frame, 3000)) {
            log("jump: no frame from the game");
            return false;
        }
        // The game slides the tab row and the card grid after a click; a read
        // taken mid-slide puts the next click on the wrong brand. Wait until
        // two frames in a row look the same (up to about a second).
        for (int i = 0; i < 12; ++i) {
            Sleep(60);
            Frame next;
            if (!capture_frame(next, 3000)) break;
            double d = difference(frame, next);
            frame = std::move(next);
            if (d < 2.0) break;
            if (i == 11) log("jump: picture kept moving (%.1f), reading anyway", d);
        }
        if (config().save_debug_screens) save_bmp(frame);
        w = frame.w;
        h = frame.h;
        return true;
    }

    std::vector<jump::Line> read(const int* box) override {
        auto t = std::chrono::steady_clock::now();
        auto words = ocr_words(frame, box);
        auto lines = jump::group_lines(std::move(words));
        if (!box) lines = view_fix_lines(frame, lines);   // short titles ("M3") the first pass dropped
        double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count();
        log("ocr %s: %.0f ms, %zu lines", box ? "tabs" : "full", ms, lines.size());
        ++reads;
        if (!box) view_harvest(frame, lines);   // keep pictures of the cards we pass
        return lines;
    }

    // Frame pixel -> screen pixel (the frame may be rendered at another size than the window).
    bool to_screen(int x, int y, POINT& p) {
        HWND wnd = frame.hwnd;
        RECT rc{};
        if (!wnd || !GetClientRect(wnd, &rc) || rc.right <= 0 || rc.bottom <= 0 || frame.w <= 0 || frame.h <= 0)
            return false;
        p.x = static_cast<LONG>(static_cast<long long>(x) * rc.right / frame.w);
        p.y = static_cast<LONG>(static_cast<long long>(y) * rc.bottom / frame.h);
        return ClientToScreen(wnd, &p) != 0;
    }

    bool move_to(int x, int y) {
        if (!game_has_focus()) {
            lost_focus = true;
            return false;
        }
        POINT p;
        if (!to_screen(x, y, p)) return false;
        SetCursorPos(p.x, p.y);
        int vx = GetSystemMetrics(SM_XVIRTUALSCREEN), vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
        int vw = std::max(2, GetSystemMetrics(SM_CXVIRTUALSCREEN)), vh = std::max(2, GetSystemMetrics(SM_CYVIRTUALSCREEN));
        send_mouse(MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK,
                   static_cast<LONG>((p.x - vx) * 65535LL / (vw - 1)), static_cast<LONG>((p.y - vy) * 65535LL / (vh - 1)));
        return true;
    }

    void click(int x, int y) override {
        if (!move_to(x, y)) return;
        Sleep(60);   // let the game register the hover first
        send_mouse(MOUSEEVENTF_LEFTDOWN);
        Sleep(30);
        send_mouse(MOUSEEVENTF_LEFTUP);
    }

    void point(int x, int y) override { move_to(x, y); }

    void key(const std::string& name, int times) override {
        WORD scan = 0;
        bool extended = true;
        if (name == "left") scan = 0x4B;
        else if (name == "right") scan = 0x4D;
        else if (name == "up") scan = 0x48;
        else if (name == "down") scan = 0x50;
        else if (name == "backspace") scan = 0x0E, extended = false;   // the game's Jump to ... panel
        else if (name == "x") scan = 0x2D, extended = false;           // the game's Sort menu
        else if (name == "esc") scan = 0x01, extended = false;         // close a panel
        else return;
        for (int i = 0; i < times; ++i) {
            if (!game_has_focus()) {
                lost_focus = true;
                return;
            }
            INPUT in{};
            in.type = INPUT_KEYBOARD;
            in.ki.wScan = scan;
            in.ki.dwFlags = KEYEVENTF_SCANCODE | (extended ? KEYEVENTF_EXTENDEDKEY : 0);
            SendInput(1, &in, sizeof(in));
            Sleep(30);
            in.ki.dwFlags |= KEYEVENTF_KEYUP;
            SendInput(1, &in, sizeof(in));
            Sleep(80);
        }
    }

    void wait(double seconds) override { Sleep(static_cast<DWORD>(seconds * 1000)); }
};

std::string shown_title(const Car& c) {
    if (!c.display_name.empty()) return c.display_name;
    return (c.year ? std::to_string(*c.year) + " " : std::string()) + c.name();
}

DWORD WINAPI jump_thread(void* p) {
    std::unique_ptr<JumpJob> job(static_cast<JumpJob*>(p));
    std::string title = shown_title(job->car);
    log("jump: looking for %s", job->car.id.c_str());
    app_toast("Finding " + title + "\xE2\x80\xA6", 30.0);
    Sleep(150);   // let the game settle after the keys we hid
    auto t0 = std::chrono::steady_clock::now();
    jump::Result res{false, ""};
    std::string err;
    LiveScreen screen;
    if (!ocr_thread_begin(err)) {
        res = {false, "Jump unavailable: " + err};
    } else {
        try {
            res = jump::jump_to(job->car, screen, config().jump_click, &job->order, 80,
                                [](const std::string& s) { log("jump: %s", s.c_str()); });
        } catch (const std::exception& e) {
            res = {false, std::string("Jump failed: ") + e.what()};
        }
        ocr_thread_end();
        if (screen.lost_focus && !res.found) res.message = "Jump stopped: the game lost focus";
    }
    double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    log("jump %s in %.1f s (%d reads): %s", res.found ? "ok" : "failed", s, screen.reads, res.message.c_str());
    // Our pill font has no check mark; say it in words.
    const std::string tick = "\xE2\x9C\x93 ";
    std::string msg = res.message.rfind(tick, 0) == 0 ? title + "  \xC2\xB7  found" : res.message;
    app_toast(msg, res.found ? 2.5 : 4.0);
    g_jumping = false;
    return 0;
}

}  // namespace

bool jump_running() { return g_jumping.load(); }

bool start_jump(const Car& car, const std::vector<std::string>& brand_order) {
    if (g_jumping.exchange(true)) return false;
    auto* job = new JumpJob{car, brand_order};
    HANDLE t = CreateThread(nullptr, 0, jump_thread, job, 0, nullptr);
    if (!t) {
        delete job;
        g_jumping = false;
        return false;
    }
    CloseHandle(t);
    return true;
}

}  // namespace qs
