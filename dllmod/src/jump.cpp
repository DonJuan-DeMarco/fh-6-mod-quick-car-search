// C++ port of quicksearch/jump.py (and group_lines from quicksearch/ocr.py).
// Keep in step with the Python: tests/jump_test.cpp runs the same fixtures and
// the same simulated car list as tests/test_jump.py.
#include "jump.hpp"

#include <algorithm>
#include <array>
#include <cfenv>
#include <cmath>
#include <map>
#include <regex>
#include <set>

namespace qs::jump {
namespace {

// Where things are, as fractions of the screen (from 16:9 screenshots).
constexpr double CARD_X0 = 0.20, CARD_X1 = 0.92;
constexpr double CARD_Y0 = 0.18, CARD_Y1 = 0.88;
constexpr double TAB_Y0 = 0.12, TAB_Y1 = 0.20;
constexpr double TAB_X0 = 0.08, TAB_X1 = 0.92;
constexpr double LEFT_ARROW_X = 0.074, LEFT_ARROW_Y = 0.164;
constexpr double RIGHT_ARROW_X = 0.925, RIGHT_ARROW_Y = 0.164;
constexpr double ROW_PITCH = 0.233;
constexpr double CLICK_BELOW_SUBTITLE = 0.09;
constexpr int kScrollKeys = 3;   // arrow presses per scroll: 4 columns show, so each view overlaps the last

// ---------------------------------------------------------------- UTF-8 helpers

std::vector<std::string> codepoints(const std::string& s) {
    std::vector<std::string> out;
    for (size_t i = 0; i < s.size();) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        size_t n = c < 0x80 ? 1 : c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1;
        out.push_back(s.substr(i, n));
        i += n;
    }
    return out;
}

std::string join(const std::vector<std::string>& cps, size_t from, size_t to) {
    std::string out;
    for (size_t i = from; i < to && i < cps.size(); ++i) out += cps[i];
    return out;
}

bool is_space_cp(const std::string& cp) {
    return cp.size() == 1 && std::isspace(static_cast<unsigned char>(cp[0]));
}

std::string strip(const std::string& s) {
    auto cps = codepoints(s);
    size_t a = 0, b = cps.size();
    while (a < b && is_space_cp(cps[a])) ++a;
    while (b > a && is_space_cp(cps[b - 1])) --b;
    return join(cps, a, b);
}

bool ends_with(const std::string& s, const std::string& suffix) {
    return s.size() >= suffix.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

std::string no_spaces(std::string s) {
    s.erase(std::remove(s.begin(), s.end(), ' '), s.end());
    return s;
}

// Cyrillic letters OCR sometimes returns for look-alike Latin ones and digits.
const std::map<std::string, std::string> kCyrillic = {
    {"\xD0\x90", "A"}, {"\xD0\x92", "B"}, {"\xD0\xA1", "C"}, {"\xD0\x95", "E"}, {"\xD0\x9D", "H"},
    {"\xD0\x86", "I"}, {"\xD0\x9A", "K"}, {"\xD0\x9C", "M"}, {"\xD0\x9E", "O"}, {"\xD0\xA0", "P"},
    {"\xD0\xA2", "T"}, {"\xD0\xA5", "X"}, {"\xD0\xA3", "Y"}, {"\xD0\xB0", "a"}, {"\xD0\xB5", "e"},
    {"\xD0\xBE", "o"}, {"\xD1\x80", "p"}, {"\xD1\x81", "c"}, {"\xD1\x83", "y"}, {"\xD1\x85", "x"},
    {"\xD1\x96", "i"}, {"\xD0\x97", "3"}, {"\xD0\xB7", "3"},   // З з read for 3 (M3 -> МЗ)
};

struct Cleaned {
    std::string text;
    bool truncated;
};

// Normalize OCR text; also report whether the game cut it short ('...').
Cleaned clean(const std::string& raw) {
    std::string t;
    for (const auto& cp : codepoints(raw)) {
        auto it = kCyrillic.find(cp);
        t += it == kCyrillic.end() ? cp : it->second;
    }
    t = strip(t);
    const std::string ell = "\xE2\x80\xA6";
    bool truncated = ends_with(t, "...") || ends_with(t, ell) || ends_with(t, "..");
    auto cps = codepoints(t);
    while (!cps.empty() && (cps.back() == "." || cps.back() == ell || cps.back() == " ")) cps.pop_back();
    return {normalize(join(cps, 0, cps.size())), truncated};
}

// OCR mixes up these in short titles (i8 -> "18", 850CSi -> "850CSl"); compare
// both sides with them folded together.
std::string fold(std::string s) {
    for (auto& ch : s) {
        if (ch == 'i' || ch == 'l') ch = '1';
        else if (ch == 'o') ch = '0';
    }
    return s;
}

bool same(const std::string& ocr_text, const std::string& real, double min_ratio = 0.82) {
    Cleaned c = clean(ocr_text);
    std::string t = fold(c.text);
    std::string r = fold(normalize(real));
    if (t.empty()) return false;
    if (t == r || no_spaces(t) == no_spaces(r)) return true;
    if (c.truncated && t.size() >= 4 && no_spaces(r).rfind(no_spaces(t), 0) == 0) return true;
    if (c.truncated && t.size() >= 4) r = r.substr(0, std::min(r.size(), t.size() + 1));
    return ratio(t, r) >= min_ratio;
}

const std::regex& sub_re() {
    static const std::regex re(R"(^\s*([12]\d{3})\s+(.+?)\s*$)");
    return re;
}

bool sub_match(const std::string& text, int* year = nullptr, std::string* brand = nullptr) {
    std::smatch m;
    if (!std::regex_match(text, m, sub_re())) return false;
    if (year) *year = std::stoi(m[1].str());
    if (brand) *brand = m[2].str();
    return true;
}

}  // namespace

bool is_subtitle(const std::string& text, int* year, std::string* brand) { return sub_match(text, year, brand); }
const double kCardArea[4] = {CARD_X0, CARD_Y0, CARD_X1, CARD_Y1};

namespace {

double py_round(double v) {   // Python's round(): ties to even
    int old = std::fegetround();
    std::fesetround(FE_TONEAREST);
    double r = std::nearbyint(v);
    std::fesetround(old);
    return r;
}

bool has_alpha(const std::string& s) {
    return std::any_of(s.begin(), s.end(), [](unsigned char c) { return std::isalpha(c); });
}

const std::set<std::string> kNotTitles = {"common", "rare", "epic", "legendary", "new", "forza edition", "unique"};

// OCR sometimes drops the small grey '<year> <BRAND>' line. Fall back to big
// title-sized text in the card grid; take the brand from another card in the
// same column (a column only ever holds one brand).
std::vector<Card> title_only_cards(const std::vector<Line>& lines, const std::vector<Card>& cards,
                                   const std::vector<bool>& used, int w, int h) {
    std::vector<const Line*> titles;
    for (size_t i = 0; i < lines.size(); ++i)
        if (used[i] && !sub_match(lines[i].text)) titles.push_back(&lines[i]);
    if (titles.empty()) return {};
    std::vector<int> hs;
    for (auto* t : titles) hs.push_back(t->h);
    std::sort(hs.begin(), hs.end());
    double th = hs[hs.size() / 2];
    auto by_cy = titles;
    std::stable_sort(by_cy.begin(), by_cy.end(), [](const Line* a, const Line* b) { return a->cy() < b->cy(); });
    std::vector<double> rows;
    for (auto* t : by_cy)
        if (rows.empty() || t->cy() - rows.back() > th) rows.push_back(t->cy());
    double pitch = 0;
    bool have_gap = false;
    for (size_t i = 1; i < rows.size(); ++i) {
        double g = rows[i] - rows[i - 1];
        if (g > 0.15 * h && (!have_gap || g < pitch)) {
            pitch = g;
            have_gap = true;
        }
    }
    if (!have_gap) pitch = ROW_PITCH * h;
    static const std::regex pi_badge(R"([a-z]{0,3} ?\d{3})");
    std::vector<Card> out;
    for (size_t i = 0; i < lines.size(); ++i) {
        const Line& ln = lines[i];
        if (used[i] || sub_match(ln.text)) continue;
        if (!(CARD_X0 * w <= ln.cx() && ln.cx() <= CARD_X1 * w)) continue;
        if (!(CARD_Y0 * h <= ln.cy() && ln.cy() <= CARD_Y1 * h)) continue;
        std::string text = clean(ln.text).text;
        if (codepoints(text).size() < 2 || kNotTitles.count(text) || !has_alpha(text)) continue;
        if (!(0.85 * th <= ln.h && ln.h <= 1.5 * th)) continue;
        double k = (ln.cy() - rows[0]) / pitch;
        if (std::fabs(k - py_round(k)) * pitch > 0.5 * th) continue;
        if (std::regex_match(text, pi_badge)) continue;
        std::string brand;
        for (const auto& c : cards)
            if (std::fabs(c.x - ln.cx()) < 0.06 * w) {
                brand = c.brand;
                break;
            }
        out.push_back({ln.text, std::nullopt, brand, static_cast<int>(ln.cx()),
                       static_cast<int>(ln.cy() + (CLICK_BELOW_SUBTITLE + 0.025) * h)});
    }
    return out;
}

std::string sort_key(const std::string& name) { return no_spaces(clean(name).text); }

std::optional<size_t> index_in(const std::vector<std::string>& order, const std::string& text) {
    std::string t = clean(text).text;
    std::optional<size_t> best;
    double best_r = 0.0;
    for (size_t i = 0; i < order.size(); ++i) {
        if (same(text, order[i], 0.8)) {
            double r = ratio(t, normalize(order[i]));
            if (r > best_r) {
                best = i;
                best_r = r;
            }
        }
    }
    return best;
}

std::optional<std::string> scroll_direction(const std::vector<Card>& cards, const Car& car) {
    std::vector<int> years;
    for (const auto& c : cards)
        if (brand_matches(c, car) && c.year) years.push_back(*c.year);
    if (years.empty() || !car.year) return std::nullopt;
    if (*car.year < *std::min_element(years.begin(), years.end())) return std::string("right");
    if (*car.year > *std::max_element(years.begin(), years.end())) return std::string("left");
    return std::nullopt;
}

std::string car_title(const Car& car) {
    return (car.year ? std::to_string(*car.year) + " " : std::string()) + car.make + " " + car.model;
}

}  // namespace

// ------------------------------------------------------------------ difflib

double ratio(const std::string& a, const std::string& b) {
    // SequenceMatcher(None, a, b) without junk (our strings are < 200 chars,
    // where difflib's autojunk doesn't kick in). Same tie-breaking as
    // find_longest_match, though the ratio only depends on the total.
    if (a.empty() && b.empty()) return 1.0;
    std::vector<std::vector<int>> b2j(256);
    for (size_t j = 0; j < b.size(); ++j) b2j[static_cast<unsigned char>(b[j])].push_back(static_cast<int>(j));
    int matches = 0;
    std::vector<std::array<int, 4>> queue{{0, static_cast<int>(a.size()), 0, static_cast<int>(b.size())}};
    while (!queue.empty()) {
        auto [alo, ahi, blo, bhi] = queue.back();
        queue.pop_back();
        int besti = alo, bestj = blo, bestsize = 0;
        std::map<int, int> j2len;
        for (int i = alo; i < ahi; ++i) {
            std::map<int, int> newj2len;
            for (int j : b2j[static_cast<unsigned char>(a[i])]) {
                if (j < blo) continue;
                if (j >= bhi) break;
                auto it = j2len.find(j - 1);
                int k = (it == j2len.end() ? 0 : it->second) + 1;
                newj2len[j] = k;
                if (k > bestsize) {
                    besti = i - k + 1;
                    bestj = j - k + 1;
                    bestsize = k;
                }
            }
            j2len.swap(newj2len);
        }
        if (bestsize) {
            matches += bestsize;
            if (alo < besti && blo < bestj) queue.push_back({alo, besti, blo, bestj});
            if (besti + bestsize < ahi && bestj + bestsize < bhi)
                queue.push_back({besti + bestsize, ahi, bestj + bestsize, bhi});
        }
    }
    return 2.0 * matches / static_cast<double>(a.size() + b.size());
}

// ------------------------------------------------------------------ lines

std::vector<Line> group_lines(std::vector<Word> words) {
    words.erase(std::remove_if(words.begin(), words.end(), [](const Word& w) { return strip(w.text).empty(); }),
                words.end());
    std::stable_sort(words.begin(), words.end(),
                     [](const Word& a, const Word& b) { return a.x != b.x ? a.x < b.x : a.y < b.y; });
    std::vector<std::vector<Word>> rows;
    for (const auto& w : words) {
        bool placed = false;
        for (auto& row : rows) {
            const Word& r = row.back();
            bool same_row = std::fabs((r.y + r.h / 2.0) - (w.y + w.h / 2.0)) < std::max(r.h, w.h) * 0.6;
            int gap = w.x - (r.x + r.w);
            bool close = 0 <= gap && gap < std::max(r.h, w.h) * 1.2;
            if (same_row && close) {
                row.push_back(w);
                placed = true;
                break;
            }
        }
        if (!placed) rows.push_back({w});
    }
    std::vector<Line> lines;
    for (auto& row : rows) {
        std::stable_sort(row.begin(), row.end(), [](const Word& a, const Word& b) { return a.x < b.x; });
        int x0 = row[0].x, y0 = row[0].y, x1 = row[0].x + row[0].w, y1 = row[0].y + row[0].h;
        std::string text;
        for (size_t i = 0; i < row.size(); ++i) {
            const Word& w = row[i];
            x0 = std::min(x0, w.x);
            y0 = std::min(y0, w.y);
            x1 = std::max(x1, w.x + w.w);
            y1 = std::max(y1, w.y + w.h);
            text += (i ? " " : "") + w.text;
        }
        lines.push_back({text, x0, y0, x1 - x0, y1 - y0});
    }
    return lines;
}

// ------------------------------------------------------------------ cards

std::vector<Card> find_cards(const std::vector<Line>& lines, int w, int h) {
    std::vector<Card> cards;
    std::vector<bool> used(lines.size(), false);
    for (size_t si = 0; si < lines.size(); ++si) {
        const Line& sub = lines[si];
        int year = 0;
        std::string brand;
        if (!sub_match(sub.text, &year, &brand)) continue;
        if (!(CARD_X0 * w <= sub.cx() && sub.cx() <= CARD_X1 * w)) continue;
        if (!(CARD_Y0 * h <= sub.cy() && sub.cy() <= CARD_Y1 * h)) continue;
        long best = -1;
        for (size_t ti = 0; ti < lines.size(); ++ti) {
            if (ti == si) continue;
            const Line& t = lines[ti];
            double dy = sub.cy() - t.cy();
            if (!(0.3 * sub.h <= dy && dy <= 3.0 * sub.h)) continue;
            if (std::fabs(t.cx() - sub.cx()) > std::max(t.w, sub.w) * 0.6 + 0.02 * w) continue;
            if (best < 0 || dy < sub.cy() - lines[static_cast<size_t>(best)].cy()) best = static_cast<long>(ti);
        }
        if (best < 0) continue;
        cards.push_back({lines[static_cast<size_t>(best)].text, year, brand, static_cast<int>(sub.cx()),
                         static_cast<int>(sub.cy() + CLICK_BELOW_SUBTITLE * h)});
        used[static_cast<size_t>(best)] = true;
        used[si] = true;
    }
    auto more = title_only_cards(lines, cards, used, w, h);
    cards.insert(cards.end(), more.begin(), more.end());
    std::stable_sort(cards.begin(), cards.end(),
                     [](const Card& a, const Card& b) { return a.x != b.x ? a.x < b.x : a.y < b.y; });
    return cards;
}

bool brand_matches(const Card& card, const Car& car) { return same(card.brand, car.make, 0.8); }

bool card_matches(const Card& card, const Car& car) {
    if (car.year && card.year && *card.year != *car.year) return false;
    if (card.brand.empty()) return same(card.title, car.model, 0.95);   // title-only card: be strict
    return brand_matches(card, car) && same(card.title, car.model);
}

// ------------------------------------------------------------------ tabs

std::vector<Tab> find_tabs(const std::vector<Line>& lines, int w, int h) {
    std::vector<Tab> tabs;
    for (const auto& ln : lines) {
        if (!(TAB_Y0 * h <= ln.cy() && ln.cy() <= TAB_Y1 * h)) continue;
        // Tab separators sometimes come back as "|" and glue tabs together.
        auto cps = codepoints(ln.text);
        size_t n = std::max<size_t>(1, cps.size());
        size_t pos = 0, start = 0;
        for (size_t i = 0; i <= cps.size(); ++i) {
            if (i < cps.size() && cps[i] != "|") continue;
            std::string part = join(cps, start, i);
            size_t len = i - start;
            size_t part_start = pos;
            pos = pos + len + 1;
            start = i + 1;
            std::string text = clean(part).text;
            if (codepoints(text).size() < 2 || !has_alpha(text)) continue;
            double cx = ln.x + ln.w * (part_start + len / 2.0) / static_cast<double>(n);
            if (TAB_X0 * w <= cx && cx <= TAB_X1 * w)
                tabs.push_back({strip(part), static_cast<int>(cx), static_cast<int>(ln.cy())});
        }
    }
    std::stable_sort(tabs.begin(), tabs.end(), [](const Tab& a, const Tab& b) { return a.x < b.x; });
    return tabs;
}

std::optional<Action> tab_action(const std::vector<Tab>& tabs, const std::string& make, int w, int h,
                                 const std::vector<std::string>* order) {
    if (tabs.empty()) return std::nullopt;
    for (const auto& t : tabs)
        if (same(t.text, make, 0.8)) return Action{Action::Click, t.x, t.y};
    Action left{Action::Page, tabs.front().x, tabs.front().y};
    Action right{Action::Page, tabs.back().x, tabs.back().y};
    if (tabs.size() < 3) {   // too little read to aim at a tab; use the arrows
        left = {Action::Page, static_cast<int>(LEFT_ARROW_X * w), static_cast<int>(LEFT_ARROW_Y * h)};
        right = {Action::Page, static_cast<int>(RIGHT_ARROW_X * w), static_cast<int>(RIGHT_ARROW_Y * h)};
    }
    if (order && !order->empty()) {
        auto target = index_in(*order, make);
        std::vector<size_t> seen;
        for (const auto& t : tabs)
            if (auto i = index_in(*order, t.text)) seen.push_back(*i);
        if (target && !seen.empty()) {
            long n = static_cast<long>(order->size());
            long first = static_cast<long>(seen.front()), last = static_cast<long>(seen.back());
            long tg = static_cast<long>(*target);
            long d_right = ((tg - last) % n + n) % n;
            long d_left = ((first - tg) % n + n) % n;
            long step_right = std::max<long>(1, static_cast<long>(tabs.size()) - 2);
            long clicks_right = (d_right + step_right - 1) / step_right;
            return clicks_right <= d_left ? right : left;
        }
    }
    std::string target = sort_key(make);
    std::string first = sort_key(tabs.front().text), last = sort_key(tabs.back().text);
    if (target < first) return left;
    if (target > last.substr(0, std::min(last.size(), target.size())) || target > last) return right;
    return std::nullopt;   // should be between visible tabs but isn't: brand not in this list
}

// ------------------------------------------------------------------ the game's own menus
// The footer says how the list is grouped ("Backspace Jump to Manufacturer");
// Backspace opens a panel of those groups and X opens "Sort Selection".
namespace {

constexpr double FOOTER_Y = 0.88;
constexpr double PANEL_TITLE_Y0 = 0.12, PANEL_TITLE_Y1 = 0.36;
constexpr double PANEL_X0 = 0.12, PANEL_X1 = 0.88;
constexpr double PANEL_BOTTOM = 0.86;
constexpr int kPanelPage = 11;   // arrow presses that scroll a group panel by most of a page

const std::vector<std::pair<std::string, std::string>>& sorts() {
    static const std::vector<std::pair<std::string, std::string>> s = {
        {"manufacturer", "Manufacturer"}, {"class", "Performance Class"}, {"year", "Year"}, {"value", "Value"},
        {"type", "Car Type"}, {"country", "Country"}, {"recent", "Recently Added"}};
    return s;
}

std::string sort_label(const std::string& key) {
    for (const auto& [k, l] : sorts())
        if (k == key) return l;
    return key;
}

// First `n` code points of a UTF-8 string (Python's s[:n]).
std::string prefix_cps(const std::string& s, size_t n) {
    auto cps = codepoints(s);
    return join(cps, 0, std::min(n, cps.size()));
}

bool starts_like(const std::string& text, const std::string& label) {
    std::string t = clean(text).text;
    std::string k = normalize(label);
    if (t.rfind(k, 0) == 0) return true;
    return ratio(prefix_cps(t, codepoints(k).size()), k) >= 0.8;
}

struct Panel {
    std::optional<std::string> key;
    std::vector<Line> cells;
};

Panel find_panel_impl(const std::vector<Line>& lines, int w, int h) {
    std::vector<std::pair<std::string, std::string>> titles = {{"sort selection", "Sort Selection"}};
    for (const auto& kv : sorts()) titles.push_back(kv);
    const Line* tl = nullptr;
    std::string key;
    for (const auto& ln : lines) {
        if (!(PANEL_TITLE_Y0 * h <= ln.cy() && ln.cy() <= PANEL_TITLE_Y1 * h && std::fabs(ln.cx() - w / 2.0) < 0.1 * w))
            continue;
        std::string t = clean(ln.text).text;
        for (const auto& [k, label] : titles)
            if (t == normalize(label)) {
                tl = &ln;
                key = k;
            }
    }
    Panel p;
    if (!tl) return p;
    p.key = key;
    for (const auto& ln : lines)
        if (&ln != tl && tl->cy() + 0.02 * h < ln.cy() && ln.cy() < PANEL_BOTTOM * h && PANEL_X0 * w <= ln.cx() &&
            ln.cx() <= PANEL_X1 * w)
            p.cells.push_back(ln);
    return p;
}

std::optional<Line> best_cell(const std::vector<Line>& cells, const std::string& label) {
    std::optional<Line> best;
    double best_r = -1;
    std::string k = normalize(label);
    for (const auto& c : cells) {
        if (!same(c.text, label, 0.9)) continue;   // panel text is big and clean
        double r = ratio(clean(c.text).text, k);
        if (r > best_r) {
            best = c;
            best_r = r;
        }
    }
    return best;
}

Panel read_panel(Screen& io) {
    int w = 0, h = 0;
    io.grab(w, h);
    return find_panel_impl(io.read(nullptr), w, h);
}

std::string group_label(const Car& car, const std::string& sort) {
    return sort == "manufacturer" ? car.make : std::to_string(car.year.value_or(0) / 10 * 10) + "S";
}

std::string seen_cards(const std::vector<Card>& cards) {
    std::string seen;
    for (const auto& c : cards) seen += (seen.empty() ? "" : ", ") + c.title + " / " + (c.year ? std::to_string(*c.year) : "?");
    return seen;
}

const Card* best_hit(const std::vector<Card>& cards, const Car& car) {
    const Card* hit = nullptr;
    for (const auto& c : cards)   // prefer cards whose year was read too
        if (card_matches(c, car) && (!hit || (!hit->year && c.year))) hit = &c;
    return hit;
}

// Right after jumping to the car's group: step right through it (then back
// left, to be safe) until the car shows up or the group ends.
Result scan(const Car& car, Screen& io, const std::string& sort, bool click_card, int max_steps,
            const std::function<void(const std::string&)>& say) {
    int decade = car.year.value_or(0) / 10;
    auto member = [&](const Card& c) {
        if (sort == "manufacturer") return brand_matches(c, car);
        return c.year.has_value() && *c.year / 10 == decade;
    };
    auto known = [&](const Card& c) { return sort == "manufacturer" ? !c.brand.empty() : c.year.has_value(); };
    const std::string not_here = car_title(car) + " isn't in this list";
    std::string direction = "right";
    bool turned = false;
    std::optional<std::vector<std::pair<std::string, std::optional<int>>>> last_view;
    int blank = 0;
    for (int step = 0; step < max_steps; ++step) {
        int w = 0, h = 0;
        if (!io.grab(w, h)) return {false, "Couldn't capture the game's picture"};
        auto cards = find_cards(io.read(nullptr), w, h);
        say("scan " + std::to_string(step) + ": " + seen_cards(cards));
        if (cards.empty() && blank < 2) {
            ++blank;
            io.wait(0.3);
            continue;
        }
        if (const Card* hit = best_hit(cards, car)) {
            if (click_card) io.click(hit->x, hit->y);
            else io.point(hit->x, hit->y);
            return {true, "\xE2\x9C\x93 " + car_title(car)};
        }
        bool mine = std::any_of(cards.begin(), cards.end(), member);
        if (!mine && !last_view) return {false, not_here};   // the group's first view has none of it
        const Card* edge = nullptr;
        for (const auto& c : cards) {
            if (!known(c)) continue;
            if (direction == "right" || !edge) edge = &c;
            if (direction == "left") break;
        }
        std::vector<std::pair<std::string, std::optional<int>>> view;
        for (const auto& c : cards) view.emplace_back(c.title, c.year);
        if (!mine || !edge || !member(*edge) || (last_view && view == *last_view)) {
            if (turned) return {false, not_here};
            turned = true;
            direction = direction == "right" ? "left" : "right";
            say("  end of the group reached, turning " + direction);
        }
        last_view = view;
        io.key(direction, kScrollKeys);
        io.wait(0.25);
    }
    return {false, "Gave up looking for " + car_title(car)};
}

}  // namespace

std::optional<std::string> find_sort(const std::vector<Line>& lines, int w, int h) {
    (void)w;
    for (const auto& ln : lines) {
        if (ln.cy() < FOOTER_Y * h) continue;
        std::string t = clean(ln.text).text;
        auto i = t.find("jump to ");
        if (i == std::string::npos) continue;
        std::string rest = t.substr(i + 8);
        for (const auto& [key, label] : sorts())
            if (starts_like(rest, label)) return key;
    }
    return std::nullopt;
}

std::pair<std::optional<std::string>, std::vector<Line>> find_panel(const std::vector<Line>& lines, int w, int h) {
    Panel p = find_panel_impl(lines, w, h);
    return {p.key, p.cells};
}

std::optional<Result> jump_with_menus(const Car& car, Screen& io, std::string sort, bool click_card, int max_steps,
                                      const std::function<void(const std::string&)>& log) {
    auto say = [&](const std::string& s) {
        if (log) log(s);
    };
    if (sort != "manufacturer" && sort != "year") {
        // Groups like performance class or value can't be told from the car
        // list's data (upgrades change the class): sort by manufacturer.
        say("  sorted by " + sort_label(sort) + "; switching to Manufacturer");
        io.key("x", 1);
        io.wait(0.4);
        Panel p = read_panel(io);
        std::optional<Line> cell;
        if (p.key == std::optional<std::string>("sort selection")) cell = best_cell(p.cells, "Manufacturer");
        if (!cell) {
            say("  sort menu not found");
            if (p.key) {
                io.key("esc", 1);
                io.wait(0.3);
            }
            return std::nullopt;
        }
        io.click(static_cast<int>(cell->cx()), static_cast<int>(cell->cy()));
        io.wait(0.6);
        sort = "manufacturer";
    }
    if (sort == "year" && !car.year) return std::nullopt;
    std::string label = group_label(car, sort);
    io.key("backspace", 1);
    io.wait(0.4);
    Panel p = read_panel(io);
    if (p.key != std::optional<std::string>(sort)) {
        say("  jump panel not found");
        if (p.key) {
            io.key("esc", 1);
            io.wait(0.3);
        }
        return std::nullopt;
    }
    for (const char* direction : {"down", "up"}) {
        std::optional<std::vector<std::string>> seen;
        int still = 0;
        for (int i = 0; i < 14; ++i) {
            if (auto cell = best_cell(p.cells, label)) {
                say("  jump panel: " + cell->text);
                io.click(static_cast<int>(cell->cx()), static_cast<int>(cell->cy()));
                io.wait(0.6);
                return scan(car, io, sort, click_card, max_steps, say);
            }
            std::vector<std::string> names;
            for (const auto& c : p.cells) names.push_back(c.text);
            // The highlight first travels to the edge of the view before the
            // panel scrolls: only twice the same view means its end.
            still = (seen && names == *seen) ? still + 1 : 0;
            if (still >= 2) break;
            seen = names;
            io.key(direction, kPanelPage);
            io.wait(0.3);
            p = read_panel(io);
        }
    }
    io.key("esc", 1);
    io.wait(0.3);
    if (sort == "manufacturer") return Result{false, "No " + car.make + " cars in this list"};
    std::string lower = label;
    for (auto& ch : lower) ch = static_cast<char>(tolower(static_cast<unsigned char>(ch)));
    return Result{false, "No cars from the " + lower + " in this list"};
}

// ------------------------------------------------------------------ driver

Result jump_to(const Car& car, Screen& io, bool click_card, const std::vector<std::string>* order, int max_steps,
               const std::function<void(const std::string&)>& log) {
    auto say = [&](const std::string& s) {
        if (log) log(s);
    };
    std::string phase = "look";
    // First look: the car may be on screen already; the footer tells the sort.
    int w = 0, h = 0;
    if (!io.grab(w, h)) return {false, "Couldn't capture the game's picture"};
    std::vector<Line> lines = io.read(nullptr);
    for (int i = 0; i < 2; ++i) {
        if (!find_cards(lines, w, h).empty() || !find_tabs(lines, w, h).empty()) break;
        io.wait(0.3);   // caught a fade or a transition: look again
        io.grab(w, h);
        lines = io.read(nullptr);
    }
    {
        auto cards = find_cards(lines, w, h);
        say("look: " + seen_cards(cards));
        if (const Card* hit = best_hit(cards, car)) {
            if (click_card) io.click(hit->x, hit->y);
            else io.point(hit->x, hit->y);
            return {true, "\xE2\x9C\x93 " + car_title(car)};
        }
    }
    auto sort = find_sort(lines, w, h);
    if (sort) {
        say("  list sorted by " + sort_label(*sort));
        if (auto res = jump_with_menus(car, io, *sort, click_card, max_steps, log)) return *res;
    }
    std::optional<std::string> direction;   // scrolling within the brand
    bool turned = false;
    std::optional<std::vector<std::pair<std::string, std::optional<int>>>> last_view;
    std::vector<std::string> last_tabs;
    int stalls = 0;
    int blank = 0;
    const std::string not_here = car_title(car) + " isn't in this list";
    for (int step = 0; step < max_steps; ++step) {
        bool reuse = step == 0 && !sort;   // nothing changed since the look above
        if (!reuse && !io.grab(w, h)) return {false, "Couldn't capture the game's picture"};
        std::vector<Card> cards;
        if (phase == "tabs") {
            int box[4] = {0, static_cast<int>(0.08 * h), w, static_cast<int>(0.24 * h)};
            lines = io.read(box);
            if (find_tabs(lines, w, h).empty()) {
                // The tab row may still be sliding, or the cropped read came
                // back empty: wait a moment and read the whole screen instead.
                say("  tab row unreadable, retrying with a full read");
                io.wait(0.2);
                io.grab(w, h);
                lines = io.read(nullptr);
            }
        } else {
            if (!reuse) lines = io.read(nullptr);
            cards = find_cards(lines, w, h);
            say("step " + std::to_string(step) + ": " + seen_cards(cards));
            if (cards.empty() && find_tabs(lines, w, h).empty() && blank < 2) {
                ++blank;   // caught a fade or a transition: look again
                io.wait(0.3);
                continue;
            }
            const Card* hit = nullptr;
            for (const auto& c : cards)   // prefer cards whose year was read too
                if (card_matches(c, car) && (!hit || (!hit->year && c.year))) hit = &c;
            if (hit) {
                if (click_card) io.click(hit->x, hit->y);
                else io.point(hit->x, hit->y);
                return {true, "\xE2\x9C\x93 " + car_title(car)};
            }
            bool mine = std::any_of(cards.begin(), cards.end(), [&](const Card& c) { return brand_matches(c, car); });
            if (mine || direction) {
                if (!direction) {
                    // Right after a tab click the brand starts at the left edge;
                    // otherwise guess from the years (newest first is the default sort).
                    if (phase == "cards") direction = "right";
                    else direction = scroll_direction(cards, car).value_or("right");
                }
                const Card* edge = nullptr;
                for (const auto& c : cards) {
                    if (c.brand.empty()) continue;
                    if (*direction == "right" || !edge) edge = &c;
                    if (*direction == "left") break;
                }
                std::vector<std::pair<std::string, std::optional<int>>> view;
                for (const auto& c : cards) view.emplace_back(c.title, c.year);
                if (!mine || !edge || !brand_matches(*edge, car) || (last_view && view == *last_view)) {
                    // This end of the brand (or of the list) is reached.
                    if (turned) return {false, not_here};
                    turned = true;
                    direction = *direction == "right" ? "left" : "right";
                    say("  end of " + car.make + " reached, turning " + *direction);
                }
                last_view = view;
                io.key(*direction, kScrollKeys);
                io.wait(0.25);
                continue;
            }
        }
        auto tabs = find_tabs(lines, w, h);
        std::vector<std::string> names;
        std::string shown;
        for (const auto& t : tabs) {
            names.push_back(t.text);
            shown += (shown.empty() ? "" : ", ") + t.text;
        }
        say("  tabs: " + shown);
        if (!names.empty() && names == last_tabs) {
            if (++stalls >= 3) return {false, "The brand tabs stopped moving; couldn't reach " + car.make};
        } else {
            stalls = 0;
        }
        last_tabs = names;
        auto act = tab_action(tabs, car.make, w, h, order);
        if (!act) {
            if (tabs.empty() && cards.empty()) return {false, "Couldn't read the car list here"};
            return {false, "No " + car.make + " cars in this list"};
        }
        io.click(act->x, act->y);
        if (act->kind == Action::Click) {
            phase = "cards";
            io.wait(0.35);   // let the grid slide over
        } else {
            phase = "tabs";
            io.wait(0.3);    // let the tab row finish sliding before the next read
        }
    }
    return {false, "Gave up looking for " + car_title(car)};
}

}  // namespace qs::jump
