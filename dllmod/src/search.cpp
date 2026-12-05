// C++ port of quicksearch/search.py and the loader in quicksearch/data.py.
// Keep the two in step: tests/search_test.cpp checks this port against
// rankings produced by the Python version.
#include "search.hpp"

#include <algorithm>
#include <cctype>
#include <functional>
#include <map>
#include <stdexcept>

#include <nlohmann/json.hpp>

namespace qs {
namespace {

const char* const kClassOrder[] = {"D", "C", "B", "A", "S1", "S2", "R", "X"};
constexpr int kStrong = 380;  // scores below this come from the loose typo fallback

// Community nicknames that apply to every car of a make (keys are normalized makes).
const std::map<std::string, std::vector<std::string>> kMakeNicknames = {
    {"lamborghini", {"lambo"}},
    {"mercedes amg", {"merc", "mercedes", "benz"}},
    {"mercedes benz", {"merc", "benz"}},
    {"volkswagen", {"vw", "vdub"}},
    {"chevrolet", {"chevy"}},
    {"bmw", {"beemer", "bimmer"}},
    {"alfa romeo", {"alfa"}},
    {"aston martin", {"aston", "am"}},
    {"rolls royce", {"rr", "rolls"}},
    {"land rover", {"landie", "lr"}},
    {"mclaren", {"macca"}},
    {"porsche", {"porker"}},
    {"koenigsegg", {"kegg"}},
    {"volvo", {"swedish brick"}},
    {"mitsubishi", {"mitsu", "mitsi"}},
    {"nissan", {"nis"}},
    {"toyota", {"yota"}},
    {"gordon murray automotive", {"gma"}},
    {"hennessey", {"hpe"}},
    {"de tomaso", {"detomaso"}},
    {"mini", {"cooper"}},
    {"fiat", {"fix it again tony"}},
    {"datsun", {"nissan"}},
    {"eunos", {"mazda"}},
    {"autozam", {"mazda"}},
    {"gr", {"toyota", "gazoo"}},
    {"srt", {"dodge"}},
};

// Nicknames tied to a word in the model name.
const std::map<std::string, std::vector<std::string>> kModelWordNicknames = {
    {"corvette", {"vette"}}, {"mustang", {"stang"}}, {"beetle", {"bug"}},
    {"camaro", {"maro"}},    {"lancer", {"evo"}},     {"impreza", {"scooby"}},
    {"sprinter", {"hachiroku"}}, {"civic", {"ctr"}},  {"huracan", {"hura"}},
    {"aventador", {"aventa"}},
};

// Decode one UTF-8 code point; advances i. Bad bytes come back as U+FFFD.
char32_t next_cp(const std::string& s, size_t& i) {
    unsigned char c = static_cast<unsigned char>(s[i++]);
    if (c < 0x80) return c;
    int extra = (c >= 0xF0) ? 3 : (c >= 0xE0) ? 2 : (c >= 0xC0) ? 1 : -1;
    if (extra < 0) return 0xFFFD;
    char32_t cp = c & (0x3F >> extra);
    for (int k = 0; k < extra; ++k) {
        if (i >= s.size()) return 0xFFFD;
        unsigned char cc = static_cast<unsigned char>(s[i]);
        if ((cc & 0xC0) != 0x80) return 0xFFFD;
        cp = (cp << 6) | (cc & 0x3F);
        ++i;
    }
    return cp;
}

// What NFKD + dropping combining marks + lower() leaves for accented Latin
// letters. 0 = not a letter we keep (becomes a space, like Python's regex).
char fold(char32_t cp) {
    if (cp < 0x80) {
        char c = static_cast<char>(cp);
        if (c >= 'A' && c <= 'Z') return static_cast<char>(c - 'A' + 'a');
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) return c;
        return 0;
    }
    // Latin-1 Supplement.
    static const char* const latin1 =
        // C0-CF: À Á Â Ã Ä Å Æ Ç È É Ê Ë Ì Í Î Ï
        "aaaaaa\0ceeeeiiii"
        // D0-DF: Ð Ñ Ò Ó Ô Õ Ö × Ø Ù Ú Û Ü Ý Þ ß
        "\0nooooo\0\0uuuuy\0\0"
        // E0-EF
        "aaaaaa\0ceeeeiiii"
        // F0-FF: ð ñ ò ó ô õ ö ÷ ø ù ú û ü ý þ ÿ
        "\0nooooo\0\0uuuuy\0y";
    if (cp >= 0xC0 && cp <= 0xFF) return latin1[cp - 0xC0];
    // Latin Extended-A letters that decompose to a base letter plus a mark.
    struct Range { char32_t lo, hi; char base; };
    static const Range ext[] = {
        {0x100, 0x105, 'a'}, {0x106, 0x10D, 'c'}, {0x10E, 0x10F, 'd'}, {0x112, 0x11B, 'e'},
        {0x11C, 0x123, 'g'}, {0x124, 0x125, 'h'}, {0x128, 0x130, 'i'}, {0x134, 0x135, 'j'},
        {0x136, 0x137, 'k'}, {0x139, 0x13E, 'l'}, {0x143, 0x148, 'n'}, {0x14C, 0x151, 'o'},
        {0x154, 0x159, 'r'}, {0x15A, 0x161, 's'}, {0x162, 0x165, 't'}, {0x168, 0x173, 'u'},
        {0x174, 0x175, 'w'}, {0x176, 0x178, 'y'}, {0x179, 0x17E, 'z'},
    };
    for (const auto& r : ext)
        if (cp >= r.lo && cp <= r.hi) return r.base;
    return 0;
}

std::vector<std::string> split(const std::string& s) {
    std::vector<std::string> out;
    std::string cur;
    for (char c : s) {
        if (std::isspace(static_cast<unsigned char>(c))) {
            if (!cur.empty()) out.push_back(std::move(cur)), cur.clear();
        } else {
            cur += c;
        }
    }
    if (!cur.empty()) out.push_back(std::move(cur));
    return out;
}

std::string without_spaces(const std::string& s) {
    std::string out;
    for (char c : s)
        if (c != ' ') out += c;
    return out;
}

std::string lower_ascii(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

int subsequence_score(const std::string& needle, const std::string& hay) {
    long pos = -1;
    int score = 0, run = 0;
    for (char ch : needle) {
        size_t nxt = hay.find(ch, static_cast<size_t>(pos + 1));
        if (nxt == std::string::npos) return 0;
        run = (static_cast<long>(nxt) == pos + 1) ? run + 1 : 1;
        score += run;
        pos = static_cast<long>(nxt);
    }
    return score;
}

bool compare(const std::string& op, int value, int target) {
    if (op == ">") return value > target;
    if (op == "<") return value < target;
    if (op == ">=") return value >= target;
    if (op == "<=") return value <= target;
    return value == target;  // "=" and ":"
}

bool all_digits(const std::string& s) {
    return !s.empty() && std::all_of(s.begin(), s.end(), [](unsigned char c) { return c >= '0' && c <= '9'; });
}

using Filter = std::function<bool(const Car&)>;

// Same as the Python regex ^(c|class|pi|y|year)(:|>=|<=|>|<|=)(.+)$ (case-insensitive).
bool match_filter(const std::string& raw, std::string& key, std::string& op, std::string& val) {
    static const char* const keys[] = {"c", "class", "pi", "y", "year"};
    static const char* const ops[] = {":", ">=", "<=", ">", "<", "="};
    std::string low = lower_ascii(raw);
    for (const char* k : keys) {
        std::string ks = k;
        if (low.compare(0, ks.size(), ks) != 0) continue;
        for (const char* o : ops) {
            std::string os = o;
            if (raw.compare(ks.size(), os.size(), os) != 0) continue;
            if (raw.size() <= ks.size() + os.size()) continue;  // (.+) needs a character
            key = ks;
            op = os;
            val = raw.substr(ks.size() + os.size());
            return true;
        }
    }
    return false;
}

void parse_query(const std::string& query, std::vector<std::string>& words, std::vector<Filter>& filters) {
    for (const auto& raw : split(query)) {
        std::string key, op, val;
        if (match_filter(raw, key, op, val)) {
            if (key == "c" || key == "class") {
                std::string wanted;
                for (char c : val) wanted += static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
                filters.push_back([wanted](const Car& car) {
                    std::string cls;
                    for (char c : car.car_class) cls += static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
                    return cls == wanted;
                });
                continue;
            }
            if (all_digits(val)) {
                int n = std::stoi(val);
                if (key == "pi")
                    filters.push_back([op, n](const Car& car) { return car.pi && compare(op, *car.pi, n); });
                else
                    filters.push_back([op, n](const Car& car) { return car.year && compare(op, *car.year, n); });
                continue;
            }
        }
        for (auto& w : split(normalize(raw))) words.push_back(std::move(w));
    }
}

std::optional<int> int_or_none(const nlohmann::json& v, const char* field, const std::string& id) {
    if (v.is_null()) return std::nullopt;
    if (v.is_number_integer()) return v.get<int>();
    if (v.is_number()) return static_cast<int>(v.get<double>());
    if (v.is_string()) {
        auto s = v.get<std::string>();
        if (s.empty()) return std::nullopt;
        try {
            size_t used = 0;
            int n = std::stoi(s, &used);
            if (used == s.size()) return n;
        } catch (...) {
        }
    }
    throw std::runtime_error("car '" + id + "': " + field + " must be a number");
}

std::string str_field(const nlohmann::json& raw, const char* key) {
    auto it = raw.find(key);
    if (it == raw.end() || it->is_null()) return {};
    if (it->is_string()) return it->get<std::string>();
    return it->dump();
}

}  // namespace

std::string normalize(const std::string& utf8) {
    std::string out;
    bool pending_space = false;
    size_t i = 0;
    while (i < utf8.size()) {
        char c = fold(next_cp(utf8, i));
        if (!c) {
            pending_space = true;
            continue;
        }
        if (pending_space && !out.empty()) out += ' ';
        pending_space = false;
        out += c;
    }
    return out;
}

void build_index(Car& car) {
    std::string make = normalize(car.make);
    std::string model = normalize(car.model);
    std::vector<std::string> words = split(make);
    auto mw = split(model);
    words.insert(words.end(), mw.begin(), mw.end());
    // Joined neighbours, so "gtr" is an exact hit on "GT-R" and "rx7" on "RX-7".
    for (size_t k = 0; k + 1 < mw.size(); ++k)
        if (mw[k].size() + mw[k + 1].size() <= 8) words.push_back(mw[k] + mw[k + 1]);
    // Nicknames and other extras come after, so name words win ties.
    std::vector<std::string> extras = car.aliases;
    if (auto it = kMakeNicknames.find(make); it != kMakeNicknames.end())
        extras.insert(extras.end(), it->second.begin(), it->second.end());
    for (const auto& w : mw)
        if (auto it = kModelWordNicknames.find(w); it != kModelWordNicknames.end())
            extras.insert(extras.end(), it->second.begin(), it->second.end());
    if (car.year && *car.year) extras.push_back(std::to_string(*car.year));
    for (const auto& p : extras)
        for (const auto& w : split(normalize(p)))
            if (std::find(words.begin(), words.end(), w) == words.end()) words.push_back(w);
    car.words = std::move(words);
    car.compact = without_spaces(make) + without_spaces(model);
    car.initials.clear();
    for (const auto& w : split(make + " " + model)) car.initials += w[0];
}

int score_token(const std::string& token, const Car& car) {
    int best = 0;
    for (size_t i = 0; i < car.words.size(); ++i) {
        const auto& w = car.words[i];
        int bonus = std::max(0, 5 - static_cast<int>(i));
        if (w == token) {
            best = std::max(best, 1000 + bonus);
        } else if (w.compare(0, token.size(), token) == 0 && w.size() >= token.size()) {
            int tail = std::min(static_cast<int>(w.size() - token.size()), 50);
            best = std::max(best, 800 + bonus - tail);
        } else if (w.find(token) != std::string::npos) {
            best = std::max(best, 500 + bonus);
        }
    }
    if (best) return best;
    if (car.compact.find(token) != std::string::npos) return 450;
    if (token.size() >= 2 && car.initials.compare(0, token.size(), token) == 0 && car.initials.size() >= token.size())
        return 420;
    if (token.size() >= 2 && car.initials.find(token) != std::string::npos) return 380;
    // Loose fallback for typos/skipped letters.
    if (token.size() < 3 || car.initials.find(token[0]) == std::string::npos) return 0;
    int sub = subsequence_score(token, car.compact);
    if (sub > static_cast<int>(token.size())) return 100 + sub;
    return 0;
}

std::vector<const Car*> search(const std::vector<Car>& cars, const std::string& query, size_t limit) {
    std::vector<std::string> words;
    std::vector<Filter> filters;
    parse_query(query, words, filters);
    std::vector<std::pair<int, const Car*>> scored, fuzzy;
    for (const auto& car : cars) {
        bool pass = true;
        for (const auto& f : filters)
            if (!f(car)) { pass = false; break; }
        if (!pass) continue;
        int total = 0;
        bool loose = false, matched = true;
        for (const auto& w : words) {
            int s = score_token(w, car);
            if (!s) { matched = false; break; }
            loose = loose || s < kStrong;
            total += s;
        }
        if (matched) (loose ? fuzzy : scored).emplace_back(total, &car);
    }
    // Loose typo matches only appear when nothing matches properly.
    if (scored.empty()) scored = std::move(fuzzy);
    std::stable_sort(scored.begin(), scored.end(), [](const auto& a, const auto& b) {
        if (a.first != b.first) return a.first > b.first;
        auto am = lower_ascii(a.second->make), bm = lower_ascii(b.second->make);
        if (am != bm) return am < bm;
        auto ao = lower_ascii(a.second->model), bo = lower_ascii(b.second->model);
        if (ao != bo) return ao < bo;
        return a.second->year.value_or(0) < b.second->year.value_or(0);
    });
    std::vector<const Car*> out;
    for (const auto& [s, c] : scored) {
        if (limit && out.size() >= limit) break;
        out.push_back(c);
    }
    return out;
}

std::vector<Car> parse_cars_json(const std::string& text) {
    nlohmann::json doc;
    try {
        doc = nlohmann::json::parse(text);
    } catch (const std::exception& e) {
        throw std::runtime_error(std::string("cars.json is not valid JSON: ") + e.what());
    }
    if (doc.is_array()) doc = nlohmann::json{{"cars", doc}};
    if (doc.value("schema_version", 1) != 1)
        throw std::runtime_error("cars.json: unsupported schema_version (expected 1)");
    std::vector<Car> cars;
    for (const auto& raw : doc.value("cars", nlohmann::json::array())) {
        if (!raw.is_object()) throw std::runtime_error("cars.json: each car must be an object");
        Car car;
        car.id = str_field(raw, "id");
        car.make = str_field(raw, "make");
        car.model = str_field(raw, "model");
        if (car.id.empty() || car.make.empty() || car.model.empty())
            throw std::runtime_error("cars.json: a car is missing id, make or model");
        car.year = int_or_none(raw.value("year", nlohmann::json()), "year", car.id);
        car.pi = int_or_none(raw.value("pi", nlohmann::json()), "pi", car.id);
        for (char c : str_field(raw, "class")) car.car_class += static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        if (!car.car_class.empty() &&
            std::none_of(std::begin(kClassOrder), std::end(kClassOrder), [&](const char* k) { return car.car_class == k; }))
            throw std::runtime_error("car '" + car.id + "': unknown class " + car.car_class);
        auto al = raw.value("aliases", nlohmann::json());
        if (al.is_string()) car.aliases.push_back(al.get<std::string>());
        else if (al.is_array())
            for (const auto& a : al) car.aliases.push_back(a.is_string() ? a.get<std::string>() : a.dump());
        car.type = str_field(raw, "type");
        car.display_name = str_field(raw, "display_name");
        build_index(car);
        cars.push_back(std::move(car));
    }
    return cars;
}

}  // namespace qs
