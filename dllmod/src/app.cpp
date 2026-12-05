// Search state and drawing. Everything here runs on the game's render thread
// (inside Present), except post_key_event, which the keyboard hook calls.
// Layout and colours follow the companion overlay (quicksearch/ingame.py).
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <vector>

#include "imgui.h"

#include "app.hpp"
#include "screen_view.hpp"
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
int g_view_session = 0;               // which screen reading belongs to this search
Clock::time_point g_results_at;       // when the result cards first appeared (slide-in)
bool g_anim_reset = false;            // search reopened: start the effects from nothing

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
    bool was_empty = g_results.empty();
    g_results = g_query.find_first_not_of(' ') == std::string::npos
                    ? std::vector<const Car*>{}
                    : search(g_cars, g_query, static_cast<size_t>(config().overlay_results));
    g_sel = 0;
    if (was_empty) g_results_at = Clock::now();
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
            g_anim_reset = true;
            if (config().style == "cards" && (config().highlight_on_screen || config().blur_background))
                view_start(++g_view_session);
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

// ---------------------------------------------------------------- "cards" style
// Two looks that blend into each other:
//  * the selected car's card is on screen: the game's own grid is the UI.
//    Other cards fade to grey, matching ones glow, the pick gets an ENTER tag.
//  * otherwise: the game fades and blurs, and a strip of game-style cards with
//    pictures (collected from the game's own cards) slides in.

const unsigned LIME = 0xc8ff00;
const ImU32 CARD_BG = hex(0xf4f5f7);
const ImU32 CARD_TITLE = hex(0x111318);
const ImU32 CARD_SUB = hex(0x6b7280);
const ImU32 PLACEHOLDER = hex(0xe2e5ea);
const ImU32 SILHOUETTE = hex(0xc6cbd2);

struct Anim {
    Clock::time_point last = Clock::now();
    float blur = 0;      // 0..1 game faded and blurred behind the strip
    float ghost = 0;     // 0..1 in-grid highlight
    float strip = 0;     // smoothed selection index in the strip
    float time = 0;      // seconds, for pulsing
} g_anim;

// Which result each card on screen shows (-1 = none), recomputed when the
// results or the screen reading change.
std::shared_ptr<const ScreenView> g_match_view;
std::vector<const Car*> g_match_results;
std::vector<int> g_card_result;

void update_matches(const std::shared_ptr<const ScreenView>& v) {
    if (v == g_match_view && g_results == g_match_results) return;
    g_match_view = v;
    g_match_results = g_results;
    g_card_result.assign(v ? v->cards.size() : 0, -1);
    if (!v) return;
    for (size_t c = 0; c < v->cards.size(); ++c)
        for (size_t r = 0; r < g_results.size(); ++r)
            if (jump::card_matches(v->cards[c].card, *g_results[r])) {
                g_card_result[c] = static_cast<int>(r);
                break;
            }
}

float approach(float v, float target, float step) {
    return v < target ? std::min(target, v + step) : std::max(target, v - step);
}

float ease(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return 1 - (1 - t) * (1 - t) * (1 - t);
}

ImU32 with_alpha(unsigned rgb, float a) { return hex(rgb, static_cast<int>(std::clamp(a, 0.0f, 1.0f) * 255)); }

// A soft glow: rings fading outwards, then a crisp edge.
void glow(ImDrawList* dl, ImVec2 a, ImVec2 b, unsigned rgb, float alpha, float s) {
    const int layers = 7;
    for (int i = layers; i >= 1; --i) {
        float e = i * 3.0f * s;
        float k = 1.0f - static_cast<float>(i) / (layers + 1);
        dl->AddRect(ImVec2(a.x - e, a.y - e), ImVec2(b.x + e, b.y + e), with_alpha(rgb, alpha * k * k * 0.55f),
                    6 * s + e, 0, 3.5f * s);
    }
    dl->AddRect(a, b, with_alpha(rgb, alpha), 5 * s, 0, 4.5f * s);
}

std::string fit(ImFont* f, float size, std::string text, float max_w) {
    auto width = [&](const std::string& t) { return f->CalcTextSizeA(size, FLT_MAX, 0.0f, t.c_str()).x; };
    if (width(text) <= max_w) return text;
    const std::string ell = "\xE2\x80\xA6";
    while (text.size() > 2 && width(text + ell) > max_w) {
        text.pop_back();
        while (!text.empty() && (static_cast<unsigned char>(text.back()) & 0xC0) == 0x80) text.pop_back();
    }
    while (!text.empty() && text.back() == ' ') text.pop_back();
    return text + ell;
}

void text_at(ImDrawList* dl, ImFont* f, float size, float cx, float cy, const std::string& t, ImU32 col) {
    ImVec2 sz = f->CalcTextSizeA(size, FLT_MAX, 0.0f, t.c_str());
    dl->AddText(f, size, ImVec2(cx - sz.x / 2, cy - sz.y / 2), col, t.c_str());
}

// Outlined text at any size (the query font scaled down at the top of the screen).
void outlined_sized(ImDrawList* dl, ImFont* f, float size, float cx, float cy, const std::string& t, ImU32 col,
                    float o, float alpha) {
    ImVec2 sz = f->CalcTextSizeA(size, FLT_MAX, 0.0f, t.c_str());
    ImVec2 p(cx - sz.x / 2, cy - sz.y / 2);
    const float d[8][2] = {{-1, 0}, {1, 0}, {0, -1}, {0, 1}, {-1, -1}, {1, 1}, {-1, 1}, {1, -1}};
    ImU32 out = with_alpha(0x0b0c0f, alpha);
    for (auto& v : d) dl->AddText(f, size, ImVec2(p.x + v[0] * o, p.y + v[1] * o), out, t.c_str());
    ImU32 c = (col & 0x00FFFFFF) | (static_cast<ImU32>(((col >> 24) & 0xFF) * alpha) << 24);
    dl->AddText(f, size, p, c, t.c_str());
}

// A wide pill with lime edge, like the game's prompts.
void hint_pill(ImDrawList* dl, const Fonts& F, float cx, float cy, const std::string& label, float alpha) {
    float s = F.s;
    float w = text_w(F.hint, label) + 56 * s, h = 54 * s;
    ImVec2 a(cx - w / 2, cy - h / 2), b(cx + w / 2, cy + h / 2);
    dl->AddRectFilled(a, b, with_alpha(0x0e1014, 0.92f * alpha), h / 2);
    dl->AddRect(a, b, with_alpha(LIME, alpha), h / 2, 0, 3 * s);
    text_at(dl, F.hint, F.hint->FontSize, cx, cy, label, with_alpha(LIME, alpha));
}

std::string subtitle(const Car& car) {
    return (car.year ? std::to_string(*car.year) + " " : std::string()) + upper(car.make);
}

void draw_placeholder(ImDrawList* dl, const Fonts& F, ImVec2 a, ImVec2 b, float alpha) {
    float s = F.s;
    dl->AddRectFilled(a, b, (PLACEHOLDER & 0x00FFFFFF) | (static_cast<ImU32>(255 * alpha) << 24), 4 * s);
    float cx = (a.x + b.x) / 2, w = b.x - a.x, h = b.y - a.y, base = a.y + h * 0.7f;
    ImU32 col = (SILHOUETTE & 0x00FFFFFF) | (static_cast<ImU32>(255 * alpha) << 24);
    dl->AddRectFilled(ImVec2(cx - w * 0.36f, base - h * 0.22f), ImVec2(cx + w * 0.36f, base), col, h * 0.1f);
    dl->AddRectFilled(ImVec2(cx - w * 0.2f, base - h * 0.38f), ImVec2(cx + w * 0.16f, base - h * 0.18f), col, h * 0.1f);
    dl->AddCircleFilled(ImVec2(cx - w * 0.22f, base), h * 0.12f, col);
    dl->AddCircleFilled(ImVec2(cx + w * 0.22f, base), h * 0.12f, col);
    text_at(dl, F.text_small, F.text_small->FontSize, cx, a.y + h * 0.13f, "picture after you see it once",
            (CARD_SUB & 0x00FFFFFF) | (static_cast<ImU32>(255 * alpha) << 24));
}

// One game-style card: title, year + make, picture, type bar and class/PI badge.
void draw_card(ImDrawList* dl, const Fonts& F, const Car& car, ImVec2 a, float w, float h, float alpha, float sel) {
    float s = F.s;
    ImVec2 b(a.x + w, a.y + h);
    auto A = [&](ImU32 c) { return (c & 0x00FFFFFF) | (static_cast<ImU32>(((c >> 24) & 0xFF) * alpha) << 24); };
    if (sel > 0.01f) glow(dl, ImVec2(a.x - 3 * s, a.y - 3 * s), ImVec2(b.x + 3 * s, b.y + 3 * s), LIME, sel * alpha, s);
    dl->AddRectFilled(a, b, A(CARD_BG), 6 * s);
    float pad = 12 * s, cx = a.x + w / 2;
    float ts = F.card_title->FontSize, ss = F.card_text->FontSize;
    text_at(dl, F.card_title, ts, cx, a.y + 30 * s, fit(F.card_title, ts, upper(car.model), w - 2 * pad), A(CARD_TITLE));
    text_at(dl, F.card_text, ss, cx, a.y + 62 * s, fit(F.card_text, ss, subtitle(car), w - 2 * pad), A(CARD_SUB));
    ImVec2 pa(a.x + pad, a.y + 82 * s);
    float pw = w - 2 * pad, ph = pw * view::kThumbH / view::kThumbW;
    ImVec2 pb(pa.x + pw, pa.y + ph);
    ImTextureID tex = 0;
    if (auto thumb = view_thumbnail(car.id)) tex = overlay_texture(thumb);
    if (tex) dl->AddImageRounded(tex, pa, pb, ImVec2(0, 0), ImVec2(1, 1), A(IM_COL32_WHITE), 4 * s);
    else draw_placeholder(dl, F, pa, pb, alpha);
    // Bottom bar: car type on the left, class letter + PI on the right, like the game.
    float by0 = b.y - pad - 40 * s, by1 = b.y - pad;
    float badge_w = 104 * s;
    dl->AddRectFilled(ImVec2(a.x + pad, by0), ImVec2(b.x - pad - badge_w - 4 * s, by1), A(hex(0x2b2f36)), 3 * s);
    if (!car.type.empty())
        dl->AddText(F.card_bold, F.card_bold->FontSize, ImVec2(a.x + pad + 10 * s, (by0 + by1) / 2 - F.card_bold->FontSize / 2),
                    A(IM_COL32_WHITE), fit(F.card_bold, F.card_bold->FontSize, upper(car.type), w - 2 * pad - badge_w - 24 * s).c_str());
    float bx = b.x - pad - badge_w;
    std::string cls = car.car_class.empty() ? "?" : car.car_class;
    float cw = 44 * s;
    dl->AddRectFilled(ImVec2(bx, by0), ImVec2(bx + cw, by1), A(class_color(car.car_class)), 3 * s, ImDrawFlags_RoundCornersLeft);
    text_at(dl, F.card_bold, F.card_bold->FontSize, bx + cw / 2, (by0 + by1) / 2, cls, A(IM_COL32_WHITE));
    dl->AddRectFilled(ImVec2(bx + cw, by0), ImVec2(b.x - pad, by1), A(hex(0x0e1014)), 3 * s, ImDrawFlags_RoundCornersRight);
    text_at(dl, F.card_bold, F.card_bold->FontSize, bx + cw + (badge_w - cw) / 2, (by0 + by1) / 2,
            car.pi ? std::to_string(*car.pi) : "?", A(IM_COL32_WHITE));
}

void draw_strip(ImDrawList* dl, const Fonts& F, float cx, float cy, float alpha) {
    float s = F.s;
    int count = static_cast<int>(g_results.size());
    int n = std::min(config().overlay_rows, count);
    float w = 360 * s, h = 356 * s, gap = 28 * s;
    float total = n * w + (n - 1) * gap;
    float first = std::clamp(g_anim.strip - (n - 1) / 2.0f, 0.0f, static_cast<float>(std::max(0, count - n)));
    float since = std::chrono::duration<float>(Clock::now() - g_results_at).count();
    int lo = std::max(0, static_cast<int>(std::floor(first)) - 1), hi = std::min(count - 1, static_cast<int>(first) + n + 1);
    for (int i = lo; i <= hi; ++i) {
        float slot = i - first;   // 0 .. n-1 when fully visible
        float edge = std::min(slot + 1.0f, n - slot);   // fades cards scrolling in and out
        float a = alpha * std::clamp(edge, 0.0f, 1.0f);
        float appear = ease((since - 0.035f * std::max(0.0f, slot)) / 0.22f);
        a *= appear;
        if (a <= 0.01f) continue;
        float sel = std::max(0.0f, 1.0f - std::fabs(i - g_anim.strip));
        float x = cx - total / 2 + slot * (w + gap);
        float y = cy - h / 2 + (1 - appear) * 46 * s - sel * 14 * s;
        draw_card(dl, F, *g_results[static_cast<size_t>(i)], ImVec2(x, y), w, h, a * (0.86f + 0.14f * sel), sel);
    }
    std::string hint = config().jump_on_enter ? "ENTER  find it in your list" : "ENTER  copy the name";
    hint += "   \xC2\xB7   \xE2\x86\x90 \xE2\x86\x92  choose   \xC2\xB7   " + std::to_string(count) + (count == 1 ? " match" : " matches");
    hint_pill(dl, F, cx, cy + h / 2 + 64 * s, hint, alpha);
}

void draw_cards_style(ImDrawList* dl, float W, float H, const Fonts& F) {
    float s = F.s, cx = W / 2;
    auto now = Clock::now();
    float dt = std::clamp(std::chrono::duration<float>(now - g_anim.last).count(), 0.0f, 0.1f);
    g_anim.last = now;
    g_anim.time += dt;
    if (g_anim_reset) {
        g_anim_reset = false;
        g_anim.blur = g_anim.ghost = g_anim.strip = 0;
    }

    auto v = view_now();
    if (v && v->session != g_view_session) v = nullptr;
    update_matches(v);
    bool typed = !g_query.empty();
    int sel_card = -1, on_screen = 0;
    for (size_t c = 0; c < g_card_result.size(); ++c) {
        if (g_card_result[c] < 0) continue;
        ++on_screen;
        if (g_card_result[c] == g_sel && sel_card < 0) sel_card = static_cast<int>(c);
    }
    bool grid = typed && sel_card >= 0;
    bool strip = typed && !grid && !g_results.empty();
    g_anim.blur = approach(g_anim.blur, strip && config().blur_background ? 1.0f : 0.0f, dt / 0.2f);
    g_anim.ghost = approach(g_anim.ghost, grid ? 1.0f : 0.0f, dt / 0.15f);
    g_anim.strip += (g_sel - g_anim.strip) * std::min(1.0f, dt * 14);
    if (!typed) g_anim.strip = 0;

    // 1. Behind: the game, faded and blurred, while the strip shows.
    if (g_anim.blur > 0.01f) {
        ImTextureID bg = v && v->background ? overlay_texture(v->background) : 0;
        if (bg) dl->AddImage(bg, ImVec2(0, 0), ImVec2(W, H), ImVec2(0, 0), ImVec2(1, 1), with_alpha(0xffffff, g_anim.blur));
        dl->AddRectFilled(ImVec2(0, 0), ImVec2(W, H), hex(0x07090c, static_cast<int>((bg ? 120 : 170) * g_anim.blur)));
    }
    // 2. In the grid: ghost the rest, glow the matches.
    if (g_anim.ghost > 0.01f && v) {
        float kx = v->w ? W / v->w : 1, ky = v->h ? H / v->h : 1;
        float pulse = 0.8f + 0.2f * std::sin(g_anim.time * 5.0f);
        for (size_t c = 0; c < v->cards.size(); ++c) {
            const auto& bx = v->cards[c].box;
            ImVec2 a(bx.x0 * kx, bx.y0 * ky), b(bx.x1 * kx, bx.y1 * ky);
            int r = g_card_result[c];
            if (r < 0) {
                dl->AddRectFilled(a, b, hex(0x0a0c10, static_cast<int>(195 * g_anim.ghost)), 4 * s);
            } else if (static_cast<int>(c) != sel_card) {
                // Other matches: still readable, but a step back from the pick.
                dl->AddRectFilled(a, b, hex(0x0a0c10, static_cast<int>(85 * g_anim.ghost)), 4 * s);
                dl->AddRect(a, b, with_alpha(LIME, 0.6f * g_anim.ghost), 4 * s, 0, 2.5f * s);
            }
        }
        if (sel_card >= 0) {   // the pick: full glow, a thick frame and a ring that keeps pinging outwards
            const auto& bx = v->cards[static_cast<size_t>(sel_card)].box;
            ImVec2 a(bx.x0 * kx, bx.y0 * ky), b(bx.x1 * kx, bx.y1 * ky);
            glow(dl, ImVec2(a.x - 4 * s, a.y - 4 * s), ImVec2(b.x + 4 * s, b.y + 4 * s), LIME, g_anim.ghost * pulse, s);
            dl->AddRect(ImVec2(a.x - 4 * s, a.y - 4 * s), ImVec2(b.x + 4 * s, b.y + 4 * s), with_alpha(LIME, g_anim.ghost),
                        6 * s, 0, 8 * s);
            float ping = std::fmod(g_anim.time, 1.1f) / 1.1f, e = (6 + 26 * ping) * s;
            dl->AddRect(ImVec2(a.x - e, a.y - e), ImVec2(b.x + e, b.y + e),
                        with_alpha(LIME, g_anim.ghost * (1 - ping) * 0.8f), 8 * s + e, 0, 3 * s);
        }
        if (sel_card >= 0) {
            const auto& bx = v->cards[static_cast<size_t>(sel_card)].box;
            float tcx = (bx.x0 + bx.x1) / 2 * kx, ty = bx.y1 * ky;   // on the bottom edge, clear of the title
            std::string tag = "ENTER";
            float tw = text_w(F.hint, tag) + 44 * s, th = 46 * s;
            ImVec2 a(tcx - tw / 2, ty - th / 2), b(tcx + tw / 2, ty + th / 2);
            dl->AddRectFilled(a, b, with_alpha(LIME, g_anim.ghost), th / 2);
            text_at(dl, F.hint, F.hint->FontSize, tcx, ty, tag, with_alpha(0x0e1014, g_anim.ghost));
        }
    }
    // 3. The typed text: big in the middle with the strip, small at the top over the grid.
    if (typed) {
        float g = ease(g_anim.ghost);
        float size = F.query->FontSize * (1.0f - 0.5f * g);
        float qy = H * 0.27f + (H * 0.058f - H * 0.27f) * g;
        outlined_sized(dl, F.query, size, cx, qy, upper(g_query), FG, (4 - 2 * g) * s, 1.0f);
        if (g_results.empty()) {
            outlined(dl, F.row, cx, qy + 110 * s, "no match", FG_DIM, 2 * s);
        } else if (g_anim.ghost > 0.01f) {
            int off = static_cast<int>(g_results.size()) - on_screen;
            std::string hint = std::to_string(on_screen) + " on screen   \xC2\xB7   \xE2\x86\x90 \xE2\x86\x92  next match   \xC2\xB7   ENTER  pick";
            if (off > 0) hint += "   \xC2\xB7   " + std::to_string(off) + " more not on screen";
            hint_pill(dl, F, cx, H * 0.112f, hint, g_anim.ghost);
        }
        float strip_alpha = 1.0f - g_anim.ghost;
        if (strip_alpha > 0.01f && !g_results.empty()) draw_strip(dl, F, cx, H * 0.565f, strip_alpha);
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
    view_set_cars(&g_cars);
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
    F.hint = add("segoeuib.ttf", 25 * s);
    F.card_title = add("segoeuib.ttf", 34 * s);
    F.card_text = add("segoeui.ttf", 24 * s);
    F.card_bold = add("segoeuib.ttf", 21 * s);
    io.Fonts->Build();
    return F;
}

void app_draw(ImDrawList* dl, float width, float height, const Fonts& F) {
    float s = F.s, cx = width / 2;
    if (g_search_mode && g_query.empty()) {
        std::string key = config().toggle_key == "capslock" ? "CAPS LOCK" : upper(config().toggle_key);
        draw_pill(dl, F, cx, height * 0.08f, "SEARCH  \xC2\xB7  type a car  \xC2\xB7  " + key + " to exit", ACCENT, ACCENT);
    }
    if (config().style == "cards") {
        draw_cards_style(dl, width, height, F);
    } else if (!g_query.empty()) {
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
