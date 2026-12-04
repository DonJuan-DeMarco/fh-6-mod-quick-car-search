// Car search: a C++ port of quicksearch/search.py (same rules, same ranking).
// No Windows or UI code here, so it builds and tests on any platform.
#pragma once

#include <optional>
#include <string>
#include <vector>

namespace qs {

struct Car {
    std::string id;
    std::string make;
    std::string model;
    std::optional<int> year;
    std::string car_class;   // "" when unknown
    std::optional<int> pi;
    std::vector<std::string> aliases;
    std::string type;        // e.g. "Hypercars", "" when unknown
    std::string display_name;

    // Filled by build_index().
    std::vector<std::string> words;
    std::string compact;
    std::string initials;

    std::string name() const { return make + " " + model; }
};

// Lowercase, strip accents, turn punctuation into spaces, collapse spaces.
std::string normalize(const std::string& utf8);

// Precompute the words a query is matched against.
void build_index(Car& car);

// How well one (normalized) query word matches a car. 0 = no match.
int score_token(const std::string& token, const Car& car);

// Cars matching the query, best first. limit 0 = no limit.
std::vector<const Car*> search(const std::vector<Car>& cars, const std::string& query, size_t limit = 50);

// Parse cars.json (schema_version 1). Throws std::runtime_error with a readable message.
std::vector<Car> parse_cars_json(const std::string& text);

}  // namespace qs
