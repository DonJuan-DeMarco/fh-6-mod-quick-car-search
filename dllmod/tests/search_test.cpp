// Checks the C++ search port against rankings from the Python app
// (tests/expected_rankings.json, made by make_expected.py).
// Usage: search_test <cars.json> <expected_rankings.json>
#include <fstream>
#include <iostream>
#include <sstream>

#include <nlohmann/json.hpp>

#include "../src/search.hpp"

static std::string slurp(const char* path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) throw std::runtime_error(std::string("cannot open ") + path);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

int main(int argc, char** argv) {
    if (argc != 3) {
        std::cerr << "usage: search_test <cars.json> <expected_rankings.json>\n";
        return 2;
    }
    auto cars = qs::parse_cars_json(slurp(argv[1]));
    auto expected = nlohmann::json::parse(slurp(argv[2]));
    int failed = 0, total = 0;
    for (auto& [query, ids] : expected.items()) {
        ++total;
        std::vector<std::string> got;
        for (const auto* c : qs::search(cars, query, 50)) got.push_back(c->id);
        auto want = ids.get<std::vector<std::string>>();
        if (got != want) {
            ++failed;
            std::cerr << "MISMATCH for '" << query << "'\n  want:";
            for (size_t i = 0; i < want.size() && i < 6; ++i) std::cerr << ' ' << want[i];
            std::cerr << "\n  got: ";
            for (size_t i = 0; i < got.size() && i < 6; ++i) std::cerr << ' ' << got[i];
            std::cerr << "\n  (" << want.size() << " vs " << got.size() << " results)\n";
        }
    }
    if (qs::normalize("Huracán GT-R  ‘Spec’") != "huracan gt r spec") {
        ++failed;
        std::cerr << "normalize mismatch: '" << qs::normalize("Huracán GT-R  ‘Spec’") << "'\n";
    }
    std::cout << cars.size() << " cars, " << total << " queries, " << failed << " failed\n";
    return failed ? 1 : 0;
}
