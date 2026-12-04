// Find a car in FH6's car list by reading the screen, then point at it.
// C++ port of quicksearch/jump.py and the line grouping in quicksearch/ocr.py;
// see jump.py for the layout this is built for. Pure logic (OCR lines in,
// actions out), so it is tested on any platform with the same fixtures.
#pragma once

#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "search.hpp"

namespace qs::jump {

struct Word {
    std::string text;
    int x, y, w, h;
};

struct Line {
    std::string text;
    int x, y, w, h;
    double cx() const { return x + w / 2.0; }
    double cy() const { return y + h / 2.0; }
};

struct Card {
    std::string title;
    std::optional<int> year;
    std::string brand;
    int x, y;   // where to click
};

struct Tab {
    std::string text;
    int x, y;
};

struct Action {
    enum Kind { Click, Page } kind;
    int x, y;
};

// difflib.SequenceMatcher(None, a, b).ratio()
double ratio(const std::string& a, const std::string& b);

std::vector<Line> group_lines(std::vector<Word> words);
std::vector<Card> find_cards(const std::vector<Line>& lines, int w, int h);
std::vector<Tab> find_tabs(const std::vector<Line>& lines, int w, int h);
bool card_matches(const Card& card, const Car& car);
bool brand_matches(const Card& card, const Car& car);
std::optional<Action> tab_action(const std::vector<Tab>& tabs, const std::string& make, int w, int h,
                                 const std::vector<std::string>* order = nullptr);

// What jump_to needs from the game. read(box) returns OCR lines in screen
// coordinates; box = {x0, y0, x1, y1}, or nullopt for the whole screen.
struct Screen {
    virtual ~Screen() = default;
    virtual bool grab(int& w, int& h) = 0;   // take a fresh frame; false = no frame
    virtual std::vector<Line> read(const int* box) = 0;
    virtual void click(int x, int y) = 0;
    virtual void point(int x, int y) = 0;
    virtual void key(const std::string& name, int times) = 0;   // "left" / "right"
    virtual void wait(double seconds) = 0;
};

struct Result {
    bool found;
    std::string message;
};

Result jump_to(const Car& car, Screen& io, bool click_card = true, const std::vector<std::string>* order = nullptr,
               int max_steps = 80, const std::function<void(const std::string&)>& log = nullptr);

}  // namespace qs::jump
