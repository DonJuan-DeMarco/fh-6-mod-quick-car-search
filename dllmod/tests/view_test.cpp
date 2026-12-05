// Checks the card pictures logic (view.cpp) on the real My Cars screenshot's
// OCR fixture: card boxes land on the cards, cards name the right cars, and
// the pixel helpers (crop, blur, BMP cache) behave.
// Usage: view_test <cars.json> <fixtures_mycars_winocr_lines.json>
#include <cmath>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>

#include <nlohmann/json.hpp>

#include "../src/view.hpp"

using nlohmann::json;
using namespace qs;

static int failures = 0;
#define CHECK(cond, what)                                   \
    do {                                                    \
        if (!(cond)) {                                      \
            ++failures;                                     \
            std::cerr << "FAIL: " << what << "\n";          \
        }                                                   \
    } while (0)

static std::string slurp(const char* path) {
    std::ifstream f(path, std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

int main(int argc, char** argv) {
    if (argc < 3) {
        std::cerr << "usage: view_test <cars.json> <lines fixture>\n";
        return 2;
    }
    auto cars = parse_cars_json(slurp(argv[1]));
    auto fx = json::parse(slurp(argv[2]));
    int w = fx["size"][0], h = fx["size"][1];
    std::vector<jump::Line> lines;
    for (const auto& l : fx["lines"]) lines.push_back({l[0], l[1], l[2], l[3], l[4]});
    auto cards = jump::find_cards(lines, w, h);
    CHECK(cards.size() == 10, "cards found: " << cards.size());

    // Measured by hand on tests/fh6_mycars.jpg: the top-left Integra card's
    // white tile spans x 544..976, y 284..605.
    for (const auto& c : cards) {
        if (c.x == 760 && c.y == 477) {
            auto b = view::card_box(c, w, h);
            CHECK(std::fabs(b.x0 - 544) < 12 && std::fabs(b.x1 - 976) < 12, "Integra card x " << b.x0 << ".." << b.x1);
            CHECK(std::fabs(b.y0 - 284) < 12 && std::fabs(b.y1 - 605) < 12, "Integra card y " << b.y0 << ".." << b.y1);
            auto p = view::picture_box(c, w, h);
            CHECK(p.x0 > b.x0 && p.x1 < b.x1 && p.y0 > b.y0 && p.y1 < b.y1, "picture inside the card");
        }
    }

    // Which car each card shows (title, year as the OCR read them).
    std::map<std::string, std::string> want = {
        {"INTEGRA TYPE R|2001", "Integra Type R"},
        {"GIULIA QUADRIFOGLIO|2017", "Giulia Quadrifoglio"},
        {"8C COMPETIZIONE|2007", "8C Competizione"},
        {"SE 048SP|1990", "SE 048SP"},
    };
    int named = 0;
    for (const auto& c : cards) {
        const Car* car = view::identify(c, cars);
        std::string key = c.title + "|" + (c.year ? std::to_string(*c.year) : "?");
        std::cout << "  " << key << " -> " << (car ? car->id : std::string("(unsure)")) << "\n";
        auto it = want.find(key);
        if (it == want.end()) continue;
        ++named;
        CHECK(car && normalize(car->model) == normalize(it->second), key << " named " << (car ? car->model : "nothing"));
    }
    CHECK(named == 4, "expected cards present: " << named);

    // Windows OCR dropping a short title loses the card; add_missing_titles
    // brings it back, from a second read or from cars.json.
    {
        std::vector<jump::Line> without;
        for (const auto& l : lines)
            if (l.text != "SE 048SP") without.push_back(l);
        auto has_se = [&](const std::vector<jump::Line>& ls) {
            for (const auto& c : jump::find_cards(ls, w, h)) {
                const Car* car = view::identify(c, cars);
                if (car && normalize(car->model) == normalize("SE 048SP") && c.year && *c.year == 1990) return true;
            }
            return false;
        };
        CHECK(!has_se(without), "fixture without the title should lose the card");
        int asked = 0;
        auto by_cars = view::add_missing_titles(without, w, h, &cars, [&](const int* box) {
            ++asked;
            CHECK(box[3] > box[1] && box[2] > box[0], "title box");
            return std::string();
        });
        CHECK(asked == 1, "one subtitle without a title, asked " << asked);
        CHECK(has_se(by_cars), "only Alfa Romeo of 1990 named from cars.json");
        auto by_reread = view::add_missing_titles(without, w, h, nullptr, [](const int*) { return std::string("SE 048SP"); });
        CHECK(has_se(by_reread), "title from the second read");
        CHECK(view::add_missing_titles(lines, w, h, &cars, nullptr).size() == lines.size(), "complete screen unchanged");
    }

    // Pixels: a two-colour frame, left half red, right half blue.
    int fw = 64, fh = 32;
    std::vector<std::uint8_t> px(static_cast<size_t>(fw) * fh * 4);
    for (int y = 0; y < fh; ++y)
        for (int x = 0; x < fw; ++x) {
            auto* p = &px[(static_cast<size_t>(y) * fw + x) * 4];
            p[0] = x < fw / 2 ? 0 : 200;
            p[1] = 0;
            p[2] = x < fw / 2 ? 200 : 0;
            p[3] = 255;
        }
    auto crop = view::crop_scaled(px.data(), fw, fh, {0, 0, 32, 32}, 8, 8);
    CHECK(crop.w == 8 && crop.h == 8 && crop.bgra[2] == 200 && crop.bgra[0] == 0, "crop keeps the red half");
    auto half = view::crop_scaled(px.data(), fw, fh, {16, 0, 48, 32}, 1, 1);
    CHECK(half.bgra[0] == 100 && half.bgra[2] == 100, "box filter averages: " << int(half.bgra[0]));
    auto blur = view::blurred(px.data(), fw, fh, 16);
    CHECK(blur.w == 16 && blur.h == 8, "blur size " << blur.w << "x" << blur.h);
    int mid = blur.bgra[(4 * 16 + 8) * 4 + 2], edge = blur.bgra[(4 * 16 + 0) * 4 + 2];
    CHECK(edge == 200 && mid > 40 && mid < 160, "blur softens the edge only: edge " << edge << " mid " << mid);
    view::Image back;
    CHECK(view::from_bmp(view::to_bmp(crop), back) && back.w == 8 && back.bgra == crop.bgra, "BMP round trip");
    CHECK(!view::from_bmp({'B', 'M', 0}, back), "short BMP rejected");

    std::cout << "view: " << cards.size() << " cards, " << failures << " failed\n";
    return failures ? 1 : 0;
}
