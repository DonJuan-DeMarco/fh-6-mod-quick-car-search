#include "screen_view.hpp"

#include <windows.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <set>

#include "ocr.hpp"

namespace qs {
namespace {

std::mutex g_mu;
std::shared_ptr<const ScreenView> g_view;
std::map<std::string, std::shared_ptr<const view::Image>> g_thumbs;
std::set<std::string> g_not_on_disk;   // looked for once, not there
const std::vector<Car>* g_cars = nullptr;
std::atomic<int> g_want{0};
std::atomic<bool> g_running{false};

constexpr int kBackgroundWidth = 384;   // the blurred copy; stretched to full screen it is soft anyway

std::wstring thumbs_dir() { return data_dir() + L"\\thumbs"; }

std::wstring file_for(const std::string& id) {
    std::wstring name;
    for (char c : id) {
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
        name += static_cast<wchar_t>(ok ? c : '_');
    }
    return thumbs_dir() + L"\\" + name + L".bmp";
}

// From the disk cache; pictures from older builds (another size) don't count.
std::shared_ptr<const view::Image> load_thumb(const std::string& id) {
    std::ifstream f(std::filesystem::path(file_for(id)), std::ios::binary);
    if (!f) return nullptr;
    std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    auto img = std::make_shared<view::Image>();
    if (!view::from_bmp(bytes, *img) || img->w != view::kThumbW || img->h != view::kThumbH) return nullptr;
    return img;
}

bool have_thumb(const std::string& id) {
    {
        std::lock_guard<std::mutex> lock(g_mu);
        if (g_thumbs.count(id)) return true;
    }
    return load_thumb(id) != nullptr;
}

// The title Windows OCR left out, read again from just its box, enlarged.
std::string reread_title(const Frame& f, const int* box) {
    try {
        auto words = ocr_words(f, box, 3.0);
        std::string t;
        for (const auto& w : words) t += (t.empty() ? "" : " ") + w.text;
        if (t.size() < 2 || jump::is_subtitle(t)) return {};
        return t;
    } catch (const std::exception&) {
        return {};
    }
}

std::vector<jump::Line> fix_lines(const Frame& f, const std::vector<jump::Line>& lines) {
    auto fixed = view::add_missing_titles(lines, f.w, f.h, g_cars,
                                          [&](const int* box) { return reread_title(f, box); });
    for (size_t i = lines.size(); i < fixed.size(); ++i)
        log("screen read: title not read at first, now '%s'", fixed[i].text.c_str());
    return fixed;
}

// A picture with almost no detail is a card caught mid-animation or still loading.
bool looks_like_a_car(const view::Image& img) {
    double sum = 0, sq = 0;
    size_t n = 0;
    for (size_t i = 0; i + 3 < img.bgra.size(); i += 4 * 7) {
        double v = 0.3 * img.bgra[i + 2] + 0.59 * img.bgra[i + 1] + 0.11 * img.bgra[i];
        sum += v;
        sq += v * v;
        ++n;
    }
    if (!n) return false;
    double mean = sum / n, var = sq / n - mean * mean;
    return var > 150;   // a std dev above ~12 grey levels
}

std::vector<SeenCard> harvest(const Frame& f, const std::vector<jump::Line>& lines) {
    std::vector<SeenCard> seen;
    if (f.w <= 0 || f.h <= 0) return seen;
    auto cards = jump::find_cards(lines, f.w, f.h);
    int added = 0;
    for (const auto& c : cards) {
        seen.push_back({c, view::card_box(c, f.w, f.h)});
        if (!g_cars) continue;
        const Car* car = view::identify(c, *g_cars);
        if (!car) continue;
        if (have_thumb(car->id)) continue;
        auto img = std::make_shared<view::Image>(
            view::crop_scaled(f.bgra.data(), f.w, f.h, view::picture_box(c, f.w, f.h), view::kThumbW, view::kThumbH));
        view::hide_badge(*img);
        if (!looks_like_a_car(*img)) continue;
        CreateDirectoryW(thumbs_dir().c_str(), nullptr);
        auto bytes = view::to_bmp(*img);
        std::ofstream out(std::filesystem::path(file_for(car->id)), std::ios::binary);
        if (out) out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        std::lock_guard<std::mutex> lock(g_mu);
        g_thumbs[car->id] = std::move(img);
        g_not_on_disk.erase(car->id);
        ++added;
    }
    if (added) log("thumbnails: +%d new", added);
    return seen;
}

void publish(const std::shared_ptr<ScreenView>& v) {
    if (g_want.load() != v->session) return;   // search was closed or reopened meanwhile
    std::lock_guard<std::mutex> lock(g_mu);
    g_view = v;
}

void read_screen(int session, bool ocr_ok) {
    Frame f;
    if (!game_has_focus() || !capture_frame(f, 2000) || f.w <= 0) return;
    auto t0 = std::chrono::steady_clock::now();
    auto v = std::make_shared<ScreenView>();
    v->session = session;
    v->w = f.w;
    v->h = f.h;
    v->background = std::make_shared<view::Image>(view::blurred(f.bgra.data(), f.w, f.h, kBackgroundWidth));
    publish(v);
    if (!ocr_ok || !config().highlight_on_screen) return;
    std::vector<jump::Line> lines;
    try {
        lines = fix_lines(f, jump::group_lines(ocr_words(f, nullptr)));
    } catch (const std::exception& e) {
        log("screen read: %s", e.what());
        return;
    }
    auto done = std::make_shared<ScreenView>(*v);
    done->cards = harvest(f, lines);
    done->cards_read = true;
    publish(done);
    double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    log("screen read: %zu cards in %.0f ms", done->cards.size(), ms);
}

DWORD WINAPI worker(void*) {
    std::string err;
    bool ocr_ok = ocr_thread_begin(err);
    int done = -1;
    for (;;) {
        int s = g_want.load();
        if (s == done || s == 0 || !g_search_mode.load()) break;
        read_screen(s, ocr_ok);
        done = s;
    }
    if (ocr_ok) ocr_thread_end();
    g_running = false;
    // A search opened just as we stopped: go again.
    if (g_want.load() != done && g_search_mode.load() && !g_running.exchange(true)) {
        HANDLE t = CreateThread(nullptr, 0, worker, nullptr, 0, nullptr);
        if (t) CloseHandle(t);
        else g_running = false;
    }
    return 0;
}

}  // namespace

void view_set_cars(const std::vector<Car>* cars) { g_cars = cars; }

void view_start(int session) {
    g_want = session;
    {
        std::lock_guard<std::mutex> lock(g_mu);
        g_view.reset();
    }
    if (g_running.exchange(true)) return;   // the running worker picks the new session up
    HANDLE t = CreateThread(nullptr, 0, worker, nullptr, 0, nullptr);
    if (t) CloseHandle(t);
    else g_running = false;
}

std::shared_ptr<const ScreenView> view_now() {
    std::lock_guard<std::mutex> lock(g_mu);
    return g_view;
}

std::shared_ptr<const view::Image> view_thumbnail(const std::string& car_id) {
    {
        std::lock_guard<std::mutex> lock(g_mu);
        auto it = g_thumbs.find(car_id);
        if (it != g_thumbs.end()) return it->second;
        if (g_not_on_disk.count(car_id)) return nullptr;
    }
    auto img = load_thumb(car_id);   // small file, once per car
    std::lock_guard<std::mutex> lock(g_mu);
    if (img) g_thumbs[car_id] = img;
    else g_not_on_disk.insert(car_id);
    return img;
}

std::vector<jump::Line> view_fix_lines(const Frame& frame, const std::vector<jump::Line>& lines) {
    return fix_lines(frame, lines);
}

void view_harvest(const Frame& frame, const std::vector<jump::Line>& lines) { harvest(frame, lines); }

}  // namespace qs
