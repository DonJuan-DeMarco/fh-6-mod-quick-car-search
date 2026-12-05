#include "view.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace qs::view {

namespace {

// Card geometry relative to find_cards' click point, measured on 2560x1440
// screenshots of My Cars (tests/fh6_mycars.jpg); the game scales its UI with
// the window, so fractions of the frame hold at other sizes.
constexpr double kCardHalfW = 0.0843;
constexpr double kCardAbove = 0.133, kCardBelow = 0.089;
constexpr double kPicHalfW = 0.064;
constexpr double kPicTop = 0.056, kPicBottom = 0.18;    // below the card's top edge, down to the rarity bar

float clampf(float v, float lo, float hi) { return std::max(lo, std::min(hi, v)); }

}  // namespace

Box card_box(const jump::Card& card, int w, int h) {
    Box b;
    b.x0 = static_cast<float>(card.x - kCardHalfW * w);
    b.x1 = static_cast<float>(card.x + kCardHalfW * w);
    b.y0 = static_cast<float>(card.y - kCardAbove * h);
    b.y1 = static_cast<float>(card.y + kCardBelow * h);
    return b;
}

Box picture_box(const jump::Card& card, int w, int h) {
    float top = static_cast<float>(card.y - kCardAbove * h);
    Box b;
    b.x0 = static_cast<float>(card.x - kPicHalfW * w);
    b.x1 = static_cast<float>(card.x + kPicHalfW * w);
    b.y0 = static_cast<float>(top + kPicTop * h);
    b.y1 = static_cast<float>(top + kPicBottom * h);
    return b;
}

std::vector<jump::Line> add_missing_titles(const std::vector<jump::Line>& lines, int w, int h,
                                           const std::vector<Car>* cars,
                                           const std::function<std::string(const int* box)>& reread) {
    std::vector<jump::Line> out = lines;
    for (const auto& sub : lines) {
        int year = 0;
        std::string brand;
        if (!jump::is_subtitle(sub.text, &year, &brand)) continue;
        if (!(jump::kCardArea[0] * w <= sub.cx() && sub.cx() <= jump::kCardArea[2] * w)) continue;
        if (!(jump::kCardArea[1] * h <= sub.cy() && sub.cy() <= jump::kCardArea[3] * h)) continue;
        bool titled = false;   // the same test find_cards uses to pair a title with its subtitle
        for (const auto& t : lines) {
            if (&t == &sub) continue;
            double dy = sub.cy() - t.cy();
            if (dy < 0.3 * sub.h || dy > 3.0 * sub.h) continue;
            if (std::fabs(t.cx() - sub.cx()) > std::max(t.w, sub.w) * 0.6 + 0.02 * w) continue;
            titled = true;
            break;
        }
        if (titled) continue;
        int th = std::max(8, static_cast<int>(sub.h * 1.6));
        int box[4] = {static_cast<int>(sub.cx() - 0.08 * w), sub.y - static_cast<int>(sub.h * 2.4),
                      static_cast<int>(sub.cx() + 0.08 * w), sub.y};
        std::string title = reread ? reread(box) : std::string();
        if (title.empty() && cars) {
            jump::Card probe{"", year, brand, 0, 0};
            const Car* only = nullptr;
            int n = 0;
            for (const auto& c : *cars)
                if (c.year && *c.year == year && jump::brand_matches(probe, c)) {
                    only = &c;
                    ++n;
                }
            if (n == 1) title = only->model;
        }
        if (title.empty()) continue;
        int tw = std::max(sub.w / 2, static_cast<int>(title.size()) * th / 2);
        out.push_back({title, static_cast<int>(sub.cx()) - tw / 2, sub.y - static_cast<int>(sub.h * 1.5), tw, th});
    }
    return out;
}

const Car* identify(const jump::Card& card, const std::vector<Car>& cars) {
    std::vector<const Car*> hits;
    for (const auto& c : cars)
        if (jump::card_matches(card, c)) hits.push_back(&c);
    if (hits.empty()) return nullptr;
    if (card.year) {   // a read year beats a missing one
        std::vector<const Car*> exact;
        for (const Car* c : hits)
            if (c->year && *c->year == *card.year) exact.push_back(c);
        if (!exact.empty()) hits.swap(exact);
    }
    if (hits.size() == 1) return hits[0];
    // Several fit (no year read, or a cut-off title): take the clear winner by title.
    std::string t = normalize(card.title);
    const Car* best = nullptr;
    double best_r = -1, second = -1;
    for (const Car* c : hits) {
        double r = jump::ratio(t, normalize(c->model));
        if (r > best_r) {
            second = best_r;
            best_r = r;
            best = c;
        } else if (r > second) {
            second = r;
        }
    }
    return best_r - second >= 0.05 ? best : nullptr;
}

void hide_badge(Image& img) {
    if (img.w < 8 || img.h < 8) return;
    auto at = [&](int x, int y) { return &img.bgra[(static_cast<size_t>(y) * img.w + x) * 4]; };
    // The game's yellow "NEW" badge sits in the picture's bottom-right corner.
    int x0 = img.w, y0 = img.h, x1 = -1, y1 = -1;
    for (int y = img.h * 6 / 10; y < img.h; ++y)
        for (int x = img.w * 7 / 10; x < img.w; ++x) {
            const std::uint8_t* p = at(x, y);
            if (p[2] > 200 && p[1] > 170 && p[0] < 90) {
                x0 = std::min(x0, x);
                y0 = std::min(y0, y);
                x1 = std::max(x1, x);
                y1 = std::max(y1, y);
            }
        }
    if (x1 < 0 || (x1 - x0 + 1) * (y1 - y0 + 1) < 12) return;
    std::uint8_t bg[3] = {at(1, 1)[0], at(1, 1)[1], at(1, 1)[2]};   // the card's own background
    for (int y = std::max(0, y0 - 1); y <= std::min(img.h - 1, y1 + 1); ++y)
        for (int x = std::max(0, x0 - 1); x <= std::min(img.w - 1, x1 + 1); ++x) std::memcpy(at(x, y), bg, 3);
}

Image crop_scaled(const std::uint8_t* src, int w, int h, Box box, int ow, int oh) {
    Image out;
    out.w = ow;
    out.h = oh;
    out.bgra.assign(static_cast<size_t>(ow) * oh * 4, 0);
    float x0 = clampf(box.x0, 0, static_cast<float>(w)), x1 = clampf(box.x1, 0, static_cast<float>(w));
    float y0 = clampf(box.y0, 0, static_cast<float>(h)), y1 = clampf(box.y1, 0, static_cast<float>(h));
    if (x1 - x0 < 1 || y1 - y0 < 1 || ow <= 0 || oh <= 0) return out;
    float sx = (x1 - x0) / ow, sy = (y1 - y0) / oh;
    for (int oy = 0; oy < oh; ++oy) {
        int ya = static_cast<int>(y0 + oy * sy), yb = std::max(ya + 1, static_cast<int>(y0 + (oy + 1) * sy));
        yb = std::min(yb, h);
        for (int ox = 0; ox < ow; ++ox) {
            int xa = static_cast<int>(x0 + ox * sx), xb = std::max(xa + 1, static_cast<int>(x0 + (ox + 1) * sx));
            xb = std::min(xb, w);
            unsigned sum[3] = {0, 0, 0}, n = 0;
            for (int y = ya; y < yb; ++y) {
                const std::uint8_t* p = src + (static_cast<size_t>(y) * w + xa) * 4;
                for (int x = xa; x < xb; ++x, p += 4) {
                    sum[0] += p[0];
                    sum[1] += p[1];
                    sum[2] += p[2];
                    ++n;
                }
            }
            std::uint8_t* d = &out.bgra[(static_cast<size_t>(oy) * ow + ox) * 4];
            for (int c = 0; c < 3; ++c) d[c] = static_cast<std::uint8_t>(n ? sum[c] / n : 0);
            d[3] = 255;
        }
    }
    return out;
}

Image blurred(const std::uint8_t* src, int w, int h, int ow, int passes, int radius) {
    if (w <= 0 || h <= 0 || ow <= 0) return {};
    int oh = std::max(1, static_cast<int>(std::lround(static_cast<double>(h) * ow / w)));
    Image img = crop_scaled(src, w, h, Box{0, 0, static_cast<float>(w), static_cast<float>(h)}, ow, oh);
    std::vector<std::uint8_t> tmp(img.bgra.size());
    // Box blur along x, then y, `passes` times: close to a Gaussian.
    for (int p = 0; p < passes; ++p) {
        for (int axis = 0; axis < 2; ++axis) {
            int len = axis == 0 ? ow : oh, lines = axis == 0 ? oh : ow;
            for (int l = 0; l < lines; ++l) {
                for (int i = 0; i < len; ++i) {
                    unsigned sum[3] = {0, 0, 0};
                    int n = 0;
                    for (int k = -radius; k <= radius; ++k) {
                        int j = std::clamp(i + k, 0, len - 1);
                        size_t at = axis == 0 ? (static_cast<size_t>(l) * ow + j) * 4 : (static_cast<size_t>(j) * ow + l) * 4;
                        for (int c = 0; c < 3; ++c) sum[c] += img.bgra[at + c];
                        ++n;
                    }
                    size_t at = axis == 0 ? (static_cast<size_t>(l) * ow + i) * 4 : (static_cast<size_t>(i) * ow + l) * 4;
                    for (int c = 0; c < 3; ++c) tmp[at + c] = static_cast<std::uint8_t>(sum[c] / n);
                    tmp[at + 3] = 255;
                }
            }
            img.bgra.swap(tmp);
        }
    }
    return img;
}

std::vector<std::uint8_t> to_bmp(const Image& img) {
    std::uint32_t data = static_cast<std::uint32_t>(img.bgra.size());
    std::vector<std::uint8_t> f(54 + data, 0);
    auto put = [&](int at, std::uint32_t v) {
        for (int i = 0; i < 4; ++i) f[static_cast<size_t>(at + i)] = static_cast<std::uint8_t>(v >> (8 * i));
    };
    f[0] = 'B';
    f[1] = 'M';
    put(2, 54 + data);
    put(10, 54);
    put(14, 40);
    put(18, static_cast<std::uint32_t>(img.w));
    put(22, static_cast<std::uint32_t>(-img.h));   // negative height = top-down rows
    f[26] = 1;
    f[28] = 32;
    put(34, data);
    if (data) std::memcpy(f.data() + 54, img.bgra.data(), data);
    return f;
}

bool from_bmp(const std::vector<std::uint8_t>& f, Image& out) {
    if (f.size() < 54 || f[0] != 'B' || f[1] != 'M') return false;
    auto get = [&](int at) {
        std::uint32_t v = 0;
        for (int i = 0; i < 4; ++i) v |= static_cast<std::uint32_t>(f[static_cast<size_t>(at + i)]) << (8 * i);
        return v;
    };
    std::uint32_t off = get(10);
    int w = static_cast<int>(get(18)), h = static_cast<int>(get(22));
    bool top_down = h < 0;
    h = std::abs(h);
    if (f[28] != 32 || w <= 0 || h <= 0 || w > 4096 || h > 4096) return false;
    size_t row = static_cast<size_t>(w) * 4;
    if (off + row * h > f.size()) return false;
    out.w = w;
    out.h = h;
    out.bgra.resize(row * h);
    for (int y = 0; y < h; ++y) {
        int sy = top_down ? y : h - 1 - y;
        std::memcpy(out.bgra.data() + row * y, f.data() + off + row * sy, row);
    }
    for (int i = 0; i < w * h; ++i) out.bgra[static_cast<size_t>(i) * 4 + 3] = 255;
    return true;
}

}  // namespace qs::view
