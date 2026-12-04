// Checks the C++ jump port against the Python app: the two OCR fixtures
// (cards, tabs, tab actions) and the simulated car list from
// tests/test_jump.py. Expected results come from make_jump_expected.py.
// Usage: jump_test <expected_jump.json>
#include <cmath>
#include <fstream>
#include <iostream>
#include <sstream>

#include <nlohmann/json.hpp>

#include "../src/jump.hpp"

using nlohmann::json;
using namespace qs;
using namespace qs::jump;

static int failures = 0;
#define CHECK(cond, what)                                   \
    do {                                                    \
        if (!(cond)) {                                      \
            ++failures;                                     \
            std::cerr << "FAIL: " << what << "\n";          \
        }                                                   \
    } while (0)

static Car make_car(int year, const std::string& make, const std::string& model) {
    Car c;
    c.id = std::to_string(year) + "-" + make + "-" + model;
    c.make = make;
    c.model = model;
    c.year = year;
    build_index(c);
    return c;
}

static std::string upper(std::string s) {
    for (auto& ch : s) ch = static_cast<char>(toupper(static_cast<unsigned char>(ch)));
    return s;
}

static json action_json(const std::optional<Action>& a) {
    if (!a) return nullptr;
    return json::array({a->kind == Action::Click ? "click" : "page", a->x, a->y});
}

static void check_fixture(const std::string& name, const json& fx, const std::vector<Line>& lines) {
    int w = fx["size"][0], h = fx["size"][1];
    json got_lines = json::array();
    for (const auto& l : lines) got_lines.push_back({l.text, l.x, l.y, l.w, l.h});
    CHECK(got_lines == fx["lines"], name << ": grouped lines differ");
    auto cards = find_cards(lines, w, h);
    json got_cards = json::array();
    for (const auto& c : cards)
        got_cards.push_back({c.title, c.year ? json(*c.year) : json(nullptr), c.brand, c.x, c.y});
    CHECK(got_cards == fx["cards"], name << ": cards differ\n  want " << fx["cards"].dump() << "\n  got  " << got_cards.dump());
    auto tabs = find_tabs(lines, w, h);
    json got_tabs = json::array();
    for (const auto& t : tabs) got_tabs.push_back({t.text, t.x, t.y});
    CHECK(got_tabs == fx["tabs"], name << ": tabs differ\n  want " << fx["tabs"].dump() << "\n  got  " << got_tabs.dump());
    auto order = fx["order"].get<std::vector<std::string>>();
    for (auto& [make, want] : fx["actions"].items()) {
        json got = json::array({action_json(tab_action(tabs, make, w, h)), action_json(tab_action(tabs, make, w, h, &order))});
        CHECK(got == want, name << ": tab_action(" << make << ") want " << want.dump() << " got " << got.dump());
    }
}

// The tiny FH6 car list from tests/test_jump.py.
struct FakeGame : Screen {
    static constexpr int W = 2560, H = 1440;
    std::vector<Car> owned;
    std::vector<std::string> brands;
    int sel;
    long col0 = -1;
    json clicked = nullptr;
    json keys = json::array();
    int tab_clicks = 0;
    json reads = json::array();

    FakeGame(std::vector<Car> cars, int start, const std::string& sort = "year") : owned(std::move(cars)), sel(start) {
        bool by_year = sort == "year";
        std::stable_sort(owned.begin(), owned.end(), [by_year](const Car& a, const Car& b) {
            if (upper(a.make) != upper(b.make)) return upper(a.make) < upper(b.make);
            return by_year ? *a.year > *b.year : a.model < b.model;
        });
        for (const auto& c : owned)
            if (std::find(brands.begin(), brands.end(), upper(c.make)) == brands.end()) brands.push_back(upper(c.make));
        std::sort(brands.begin(), brands.end());
    }
    int n() const { return static_cast<int>(brands.size()); }
    std::vector<std::vector<const Car*>> cols() const {
        std::vector<std::vector<const Car*>> out;
        std::vector<const Car*> col;
        const Car* last = nullptr;
        for (const auto& c : owned) {
            if ((last && c.make != last->make) || col.size() == 3) {
                out.push_back(col);
                col.clear();
            }
            col.push_back(&c);
            last = &c;
        }
        out.push_back(col);
        return out;
    }
    void find_col0() {
        auto cs = cols();
        for (size_t j = 0; j < cs.size(); ++j)
            if (upper(cs[j][0]->make) == brands[static_cast<size_t>(sel)]) {
                col0 = static_cast<long>(j);
                return;
            }
    }
    bool grab(int& w, int& h) override {
        w = W;
        h = H;
        return true;
    }
    std::vector<Line> read(const int* box) override {
        reads.push_back(box ? "tabs" : "full");
        std::vector<Line> lines;
        for (int i = 0; i < 6; ++i)
            lines.push_back({brands[static_cast<size_t>(((sel - 1 + i) % n() + n()) % n())], 330 + i * 350, 225, 150, 25});
        auto cs = cols();
        if (col0 < 0) find_col0();
        for (long ci = 0; ci < 4 && col0 + ci < static_cast<long>(cs.size()); ++ci) {
            const auto& colcars = cs[static_cast<size_t>(col0 + ci)];
            for (size_t ri = 0; ri < colcars.size(); ++ri) {
                int x = 640 + static_cast<int>(ci) * 450, y = 300 + static_cast<int>(ri) * 335;
                lines.push_back({upper(colcars[ri]->model), x - 100, y, 200, 29});
                lines.push_back({std::to_string(*colcars[ri]->year) + " " + upper(colcars[ri]->make), x - 100, y + 35, 200, 24});
            }
        }
        if (box) {
            std::vector<Line> kept;
            for (const auto& l : lines)
                if (box[1] <= l.cy() && l.cy() <= box[3]) kept.push_back(l);
            lines = kept;
        }
        return lines;
    }
    void click(int x, int y) override {
        if (y < 260) {
            ++tab_clicks;
            double v = (x - 405) / 350.0;
            int i = static_cast<int>(std::nearbyint(v));   // ties to even, like Python's round()
            sel = ((sel - 1 + i) % n() + n()) % n();
            find_col0();
        } else {
            clicked = json::array({x, y});
        }
    }
    void point(int x, int y) override { click(x, y); }
    void key(const std::string& name, int times) override {
        keys.push_back({name, times});
        long last = std::max(0L, static_cast<long>(cols().size()) - 4);
        col0 = std::min(last, std::max(0L, col0 + (name == "right" ? times : -times)));
    }
    void wait(double) override {}
};

static std::string slurp(const char* path) {
    std::ifstream f(path, std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "usage: jump_test <expected_jump.json>\n";
        return 2;
    }
    json d = json::parse(slurp(argv[1]));

    const json& wf = d["words_fixture"];
    std::vector<Word> words;
    for (const auto& x : wf["words"]) words.push_back({x[0], x[1], x[2], x[3], x[4]});
    check_fixture("words fixture", wf, group_lines(words));

    const json& of = d["winocr_fixture"];
    std::vector<Line> lines;
    for (const auto& x : of["lines"]) lines.push_back({x[0], x[1], x[2], x[3], x[4]});
    check_fixture("Windows OCR fixture", of, lines);

    const json& sim = d["simulation"];
    std::vector<Car> cars;
    for (const auto& m : sim["makes"])
        for (int i = 0; i < m[1].get<int>(); ++i) cars.push_back(make_car(2020 - i, m[0], "Model " + std::to_string(i)));
    std::vector<std::string> order;
    for (const auto& c : cars)
        if (std::find(order.begin(), order.end(), upper(c.make)) == order.end()) order.push_back(upper(c.make));
    std::sort(order.begin(), order.end());
    int cases = 0;
    for (const auto& cs : sim["cases"]) {
        ++cases;
        FakeGame g(cars, cs["start"], cs["sort"].get<std::string>());
        Car target = make_car(cs["target"][0], cs["target"][1], cs["target"][2]);
        Result r = jump_to(target, g, true, cs["order"].get<bool>() ? &order : nullptr);
        json got = {{"ok", r.found}, {"msg", r.message}, {"clicked", g.clicked}, {"keys", g.keys},
                    {"tab_clicks", g.tab_clicks}, {"reads", g.reads}};
        json want = {{"ok", cs["ok"]}, {"msg", cs["msg"]}, {"clicked", cs["clicked"]}, {"keys", cs["keys"]},
                     {"tab_clicks", cs["tab_clicks"]}, {"reads", cs["reads"]}};
        CHECK(got == want, "simulation start=" << cs["start"] << " order=" << cs["order"] << " sort=" << cs["sort"] << " target=" << cs["target"].dump()
                                               << "\n  want " << want.dump() << "\n  got  " << got.dump());
    }
    int n_match = 0;
    for (const auto& m : d["matches"]) {
        ++n_match;
        Card c{m[0], m[1].get<int>(), m[2], 0, 0};
        bool got = card_matches(c, make_car(m[3], m[4], m[5]));
        CHECK(got == m[6].get<bool>(), "card_matches" << m.dump());
    }
    CHECK(std::fabs(ratio("abcd", "bcde") - 0.75) < 1e-9, "ratio(abcd, bcde)");
    std::cout << n_match << " title matches checked\n";
    std::cout << "jump: 2 fixtures, " << cases << " simulated jumps, " << failures << " failed\n";
    return failures ? 1 : 0;
}
