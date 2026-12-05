// Search state and drawing. Everything here runs on the game's render thread
// (inside Present), except post_key_event, which the keyboard hook calls.
// Layout and colours follow the companion overlay (quicksearch/ingame.py).
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <vector>

#include "imgui.h"

#include "app.hpp"
#include "search.hpp"

namespace qs {
namespace {

using Clock = std::chrono::steady_clock;

struct Event {
    KeyEvent kind;
    char ch;
    int move;
};

std::mutex g_ev_mu;
std::deque<Event> g_events;

std::vector<Car> g_cars;
std::vector<std::string> g_brand_order;   // all makes, upper case, A-Z: the game's brand tab order
std::string g_query;
std::vector<const Car*> g_results;
int g_sel = 0;
Clock::time_point g_last_input;
std::string g_toast;
Clock::time_point g_toast_until;

ImU32 hex(unsigned rgb, int alpha = 255) {
    return IM_COL32((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF, alpha);
}

const ImU32 ROW = hex(0x1a1d24, 235);
const ImU32 ROW_SEL = hex(0x26344d, 245);
const ImU32 ROW_EDGE = hex(0x8fb4ff);
const ImU32 FG = hex(0xf2f4f8);
const ImU32 FG_NAME = hex(0xd4d8e0);
const ImU32 FG_DIM = hex(0x9aa1ae);
const ImU32 ACCENT = hex(0xffb000);
const ImU32 OUTLINE = hex(0x0b0c0f);

ImU32 class_color(const std::string& cls) {
    if (cls == "D") return hex(0x3db7e4);
    if (cls == "C") return hex(0xf2c230);
    if (cls == "B") return hex(0xf08a24);
    if (cls == "A") return hex(0xe2443a);
    if (cls == "S1") return hex(0xa35bd6);
    if (cls == "S2") return hex(0x2f6be0);
    if (cls == "R") return hex(0xd94a9a);
    if (cls == "X") return hex(0x2fbf71);
    return hex(0x555b66);
}

// Uppercase ASCII and Latin-1 letters in UTF-8 text (é -> É), like Python's upper().
std::string upper(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        if (c >= 'a' && c <= 'z') {
            out += static_cast<char>(c - 32);
        } else if (c == 0xC3 && i + 1 < s.size()) {
            unsigned char n = static_cast<unsigned char>(s[i + 1]);
            // U+00E0..U+00FE except U+00F7 (division sign) live at C3 A0..C3 BE.
            if (n >= 0xA0 && n <= 0xBE && n != 0xB7) n = static_cast<unsigned char>(n - 0x20);
            out += static_cast<char>(c);
            out += static_cast<char>(n);
            ++i;
        } else {
            out += static_cast<char>(c);
        }
    }
    return out;
}

void refresh_results() {
    g_results = g_query.find_first_not_of(' ') == std::string::npos
                    ? std::vector<const Car*>{}
                    : search(g_cars, g_query, static_cast<size_t>(config().overlay_results));
    g_sel = 0;
}

void clear_query() {
    g_query.clear();
    g_results.clear();
    g_sel = 0;
}

bool copy_to_clipboard(const std::string& utf8) {
    int n = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, nullptr, 0);
    if (n <= 0 || !OpenClipboard(nullptr)) return false;
    EmptyClipboard();
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, static_cast<SIZE_T>(n) * sizeof(wchar_t));
    bool ok = false;
    if (mem) {
        auto* p = static_cast<wchar_t*>(GlobalLock(mem));
        MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, p, n);
        GlobalUnlock(mem);
        ok = SetClipboardData(CF_UNICODETEXT, mem) != nullptr;
        if (!ok) GlobalFree(mem);
    }
    CloseClipboard();
    return ok;
}

std::string title(const Car& c) {
    if (!c.display_name.empty()) return c.display_name;
    return (c.year ? std::to_string(*c.year) + " " : std::string()) + c.name();
}

void pick() {
    if (g_results.empty()) return;
    if (jump_running()) {
        app_toast("Still finding the last car\xE2\x80\xA6", 2.0);
        return;
    }
    const Car& car = *g_results[static_cast<size_t>(g_sel)];
    std::string t = title(car);
    copy_to_clipboard(t);
    log("picked %s", car.id.c_str());
    bool jump = config().jump_on_enter;
    if (config().exit_search_after_pick || jump) {
        g_search_mode = false;   // the game needs its keys (and our clicks) back
        clear_query();
    }
    if (!jump || !start_jump(car, g_brand_order)) app_toast(t + "  \xC2\xB7  copied", 3.0);
}

void apply(const Event& e) {
    switch (e.kind) {
        case KeyEvent::ModeOn: {
            clear_query();
            static bool logged = false;
            if (!logged) {
                logged = true;
                log("search mode on for the first time");
                log_input_modules("first search");
            }
            break;
        }
        case KeyEvent::ModeOff:
            clear_query();
            break;
        case KeyEvent::Char:
            if (g_query.size() < 40 && !(e.ch == ' ' && (g_query.empty() || g_query.back() == ' '))) {
                g_query += e.ch;
                refresh_results();
            }
            break;
        case KeyEvent::Back:
            if (!g_query.empty()) {
                g_query.pop_back();
                refresh_results();
            }
            break;
        case KeyEvent::Esc:
            if (!g_query.empty()) clear_query();
            else g_search_mode = false;
            break;
        case KeyEvent::Move:
            if (!g_results.empty())
                g_sel = std::clamp(g_sel + e.move, 0, static_cast<int>(g_results.size()) - 1);
            break;
        case KeyEvent::Enter:
            pick();
            break;
    }
    g_last_input = Clock::now();
}

float text_w(ImFont* f, const std::string& s) {
    return f->CalcTextSizeA(f->FontSize, FLT_MAX, 0.0f, s.c_str()).x;
}

// Text with a dark outline so it reads on any background. anchor: 0 left, 0.5 centre.
void outlined(ImDrawList* dl, ImFont* f, float x, float y, const std::string& s, ImU32 col, float o,
              float anchor = 0.5f) {
    ImVec2 size = f->CalcTextSizeA(f->FontSize, FLT_MAX, 0.0f, s.c_str());
    ImVec2 p(x - size.x * anchor, y - size.y * 0.5f);
    const float d[8][2] = {{-1, 0}, {1, 0}, {0, -1}, {0, 1}, {-1, -1}, {1, 1}, {-1, 1}, {1, -1}};
    for (auto& v : d) dl->AddText(f, f->FontSize, ImVec2(p.x + v[0] * o, p.y + v[1] * o), OUTLINE, s.c_str());
    dl->AddText(f, f->FontSize, p, col, s.c_str());
}

void centred(ImDrawList* dl, ImFont* f, float cx, float cy, const std::string& s, ImU32 col) {
    ImVec2 size = f->CalcTextSizeA(f->FontSize, FLT_MAX, 0.0f, s.c_str());
    dl->AddText(f, f->FontSize, ImVec2(cx - size.x * 0.5f, cy - size.y * 0.5f), col, s.c_str());
}

void draw_pill(ImDrawList* dl, const Fonts& F, float cx, float y, const std::string& label, ImU32 edge, ImU32 fg) {
    float s = F.s;
    float w = text_w(F.pill, label) + 40 * s, h = 44 * s;
    dl->AddRectFilled(ImVec2(cx - w / 2, y), ImVec2(cx + w / 2, y + h), ROW, 6 * s);
    dl->AddRect(ImVec2(cx - w / 2, y), ImVec2(cx + w / 2, y + h), edge, 6 * s, 0, 2 * s);
    centred(dl, F.pill, cx, y + h / 2, label, fg);
}

void draw_results(ImDrawList* dl, const Fonts& F, float cx, float top) {
    float s = F.s;
    float w = 620 * s, h = 64 * s, gap = 6 * s;
    float x0 = cx - w / 2, x1 = cx + w / 2;
    if (g_results.empty()) {
        outlined(dl, F.row, cx, top + h / 2, "no match", FG_DIM, 2 * s);
        return;
    }
    int n = config().overlay_rows;
    int count = static_cast<int>(g_results.size());
    int start = std::max(0, std::min(g_sel - n / 2, count - n));
    for (int i = 0; i < n && start + i < count; ++i) {
        int idx = start + i;
        const Car& car = *g_results[static_cast<size_t>(idx)];
        float y0 = top + i * (h + gap);
        bool sel = idx == g_sel;
        dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y0 + h), sel ? ROW_SEL : ROW, 4 * s);
        if (sel) dl->AddRect(ImVec2(x0, y0), ImVec2(x1, y0 + h), ROW_EDGE, 4 * s, 0, 2 * s);
        std::string cls = car.car_class.empty() ? "?" : car.car_class;
        float bw = 58 * s;
        dl->AddRectFilled(ImVec2(x0 + gap, y0 + gap), ImVec2(x0 + gap + bw, y0 + h - gap), class_color(car.car_class), 3 * s);
        centred(dl, F.badge, x0 + gap + bw / 2, y0 + h / 2 - 8 * s, cls, IM_COL32_WHITE);
        centred(dl, F.text_small, x0 + gap + bw / 2, y0 + h / 2 + 14 * s, car.pi ? std::to_string(*car.pi) : "?", IM_COL32_WHITE);
        float max_w = w - bw - 40 * s;
        std::string name = upper(car.name());
        if (text_w(F.row, name) > max_w) {
            const std::string ell = "\xE2\x80\xA6";
            while (name.size() > 4 && text_w(F.row, name + ell) > max_w) {
                name.pop_back();
                while (!name.empty() && (static_cast<unsigned char>(name.back()) & 0xC0) == 0x80) name.pop_back();
            }
            while (!name.empty() && name.back() == ' ') name.pop_back();
            name += ell;
        }
        float tx = x0 + gap + bw + 16 * s;
        float name_h = F.row->FontSize;
        dl->AddText(F.row, F.row->FontSize, ImVec2(tx, y0 + h / 2 - 6 * s - name_h / 2), sel ? FG : FG_NAME, name.c_str());
        std::string sub = car.year ? std::to_string(*car.year) : std::string();
        if (!car.type.empty()) sub += (sub.empty() ? "" : "  ") + car.type;
        dl->AddText(F.text_small, F.text_small->FontSize, ImVec2(tx, y0 + h / 2 + 19 * s - F.text_small->FontSize / 2), FG_DIM, sub.c_str());
    }
    int more = count - (start + n);
    if (more > 0) {
        char buf[64];
        snprintf(buf, sizeof(buf), "+%d more  \xC2\xB7  \xE2\x86\x91\xE2\x86\x93 to browse", more);
        outlined(dl, F.text_small, cx, top + n * (h + gap) + 14 * s, buf, FG_DIM, 1 * s);
    }
}

std::string read_file(const std::wstring& path) {
    std::ifstream f(std::filesystem::path(path), std::ios::binary);
    if (!f) return {};
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

std::atomic<int> g_stats[kStatCount];
bool g_was_searching = false;
int g_session = 0;
Clock::time_point g_session_start;

// One log line per search, for leak reports.
void track_session() {
    bool on = g_search_mode.load();
    if (on == g_was_searching) return;
    g_was_searching = on;
    if (on) {
        for (auto& v : g_stats) v = 0;
        g_session_start = Clock::now();
        ++g_session;
        return;
    }
    double secs = std::chrono::duration<double>(Clock::now() - g_session_start).count();
    log("search %d (%.1f s): hook routed %d passed %d injected %d | dinput kb reads %d hid %d other reads %d | "
        "win32 hid %d raw hid %d msg hid %d",
        g_session, secs, g_stats[kStatLLRouted].load(), g_stats[kStatLLPassed].load(), g_stats[kStatLLInjected].load(),
        g_stats[kStatDiKbReads].load(), g_stats[kStatDiHid].load(), g_stats[kStatDiOtherReads].load(),
        g_stats[kStatWin32Hid].load(), g_stats[kStatRawHid].load(), g_stats[kStatMsgHid].load());
}

}  // namespace

void stat(Stat s, int n) { g_stats[s].fetch_add(n, std::memory_order_relaxed); }

void post_key_event(KeyEvent kind, char ch, int move) {
    std::lock_guard<std::mutex> lock(g_ev_mu);
    if (g_events.size() < 256) g_events.push_back({kind, ch, move});
}

void app_toast(const std::string& text, double seconds) {
    std::lock_guard<std::mutex> lock(g_ev_mu);
    g_toast = text;
    g_toast_until = Clock::now() + std::chrono::milliseconds(static_cast<int>(seconds * 1000));
}

bool app_load_cars() {
    std::string text = read_file(data_dir() + L"\\cars.json");
    if (text.empty()) {
        log("cars.json missing or empty in the quicksearch folder");
        return false;
    }
    try {
        g_cars = parse_cars_json(text);
    } catch (const std::exception& e) {
        log("cars.json: %s", e.what());
        return false;
    }
    for (const auto& c : g_cars) g_brand_order.push_back(upper(c.make));
    std::sort(g_brand_order.begin(), g_brand_order.end());
    g_brand_order.erase(std::unique(g_brand_order.begin(), g_brand_order.end()), g_brand_order.end());
    log("loaded %zu cars", g_cars.size());
    return true;
}

void app_tick() {
    std::deque<Event> events;
    {
        std::lock_guard<std::mutex> lock(g_ev_mu);
        events.swap(g_events);
    }
    track_session();
    for (const auto& e : events) {
        apply(e);
        track_session();
    }
    if (g_search_mode && !game_has_focus()) g_search_mode = false;
    track_session();
    if (!g_search_mode && !g_query.empty()) clear_query();
    auto idle = std::chrono::duration<double>(Clock::now() - g_last_input).count();
    if (!g_query.empty() && idle > config().clear_after_seconds) clear_query();
}

bool app_wants_draw() {
    if (g_search_mode) return true;
    std::lock_guard<std::mutex> lock(g_ev_mu);
    return !g_toast.empty() && Clock::now() < g_toast_until;
}

Fonts build_fonts(float screen_height) {
    Fonts F;
    F.s = std::max(0.4f, screen_height / 1440.0f) * static_cast<float>(config().scale);
    ImGuiIO& io = ImGui::GetIO();
    io.Fonts->Clear();
    static const ImWchar ranges[] = {
        0x0020, 0x00FF,   // Basic Latin + Latin-1 (é, á, ë, ·)
        0x0100, 0x017F,   // Latin Extended-A
        0x2018, 0x2019,   // ‘ ’
        0x2026, 0x2026,   // …
        0x2190, 0x2193,   // ← ↑ → ↓
        0,
    };
    char windir[MAX_PATH];
    UINT n = GetWindowsDirectoryA(windir, MAX_PATH);
    std::string fonts = std::string(n ? windir : "C:\\Windows") + "\\Fonts\\";
    auto add = [&](const char* file, float px) -> ImFont* {
        ImFontConfig cfg;
        cfg.OversampleH = 2;
        cfg.OversampleV = 1;
        ImFont* f = io.Fonts->AddFontFromFileTTF((fonts + file).c_str(), px, &cfg, ranges);
        if (!f) {
            ImFontConfig d;
            d.SizePixels = px;
            f = io.Fonts->AddFontDefault(&d);
        }
        return f;
    };
    float s = F.s;
    F.query = add("segoeuib.ttf", 130 * s);
    F.row = add("segoeuib.ttf", 30 * s);
    F.badge = add("segoeuib.ttf", 22 * s);
    F.text_small = add("segoeui.ttf", 18 * s);
    F.pill = add("segoeuib.ttf", 18 * s);
    io.Fonts->Build();
    return F;
}

void app_draw(ImDrawList* dl, float width, float height, const Fonts& F) {
    float s = F.s, cx = width / 2;
    if (g_search_mode && g_query.empty()) {
        std::string key = config().toggle_key == "capslock" ? "CAPS LOCK" : upper(config().toggle_key);
        draw_pill(dl, F, cx, height * 0.08f, "SEARCH  \xC2\xB7  type a car  \xC2\xB7  " + key + " to exit", ACCENT, ACCENT);
    }
    if (!g_query.empty()) {
        float qy = height * 0.36f;
        outlined(dl, F.query, cx, qy, upper(g_query), FG, 4 * s);
        draw_results(dl, F, cx, qy + 95 * s);
    }
    std::string toast;
    {
        std::lock_guard<std::mutex> lock(g_ev_mu);
        if (!g_toast.empty() && Clock::now() < g_toast_until) toast = g_toast;
    }
    if (!toast.empty()) draw_pill(dl, F, cx, height * 0.86f, toast, ROW_EDGE, FG);
}

}  // namespace qs
