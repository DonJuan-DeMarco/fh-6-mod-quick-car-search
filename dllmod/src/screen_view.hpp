// What is on screen behind the search: read once when search opens (one
// frame copy plus one OCR pass on a worker thread), and the car thumbnails
// collected from the game's own cards, cached on disk in quicksearch\thumbs.
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "app.hpp"
#include "jump.hpp"
#include "view.hpp"

namespace qs {

struct SeenCard {
    jump::Card card;
    view::Box box;   // the card's white tile, in frame pixels
};

struct ScreenView {
    int session = 0;
    int w = 0, h = 0;                                  // frame size the boxes are in
    std::shared_ptr<const view::Image> background;     // small, blurred
    bool cards_read = false;                           // OCR finished (cards may still be empty)
    std::vector<SeenCard> cards;
};

void view_set_cars(const std::vector<Car>* cars);
// Search opened: read the screen for this session (render thread; returns at once).
void view_start(int session);
// Latest reading, or nullptr. Safe from any thread.
std::shared_ptr<const ScreenView> view_now();
// A car's thumbnail, or nullptr until its card has been seen once.
std::shared_ptr<const view::Image> view_thumbnail(const std::string& car_id);
// GPU copy of an image for drawing, 0 = not available yet. Only from
// app_draw (the overlay's render pass). Implemented in overlay.cpp.
std::uint64_t overlay_texture(const std::shared_ptr<const view::Image>& img);
// Add card titles Windows OCR dropped (short ones like "M3"). Call on a
// thread that started OCR.
std::vector<jump::Line> view_fix_lines(const Frame& frame, const std::vector<jump::Line>& lines);
// Keep the pictures of the cards in a frame the jump just read.
void view_harvest(const Frame& frame, const std::vector<jump::Line>& lines);

}  // namespace qs
