// The game's car cards as pictures: where a card sits on screen, which car it
// shows, its picture cut out as a small thumbnail, and a blurred copy of the
// whole frame for behind the search. Pure logic on BGRA pixels, so it is
// tested on any platform.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "jump.hpp"
#include "search.hpp"

namespace qs::view {

struct Box {
    float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
};

struct Image {
    int w = 0, h = 0;
    std::vector<std::uint8_t> bgra;   // w * h * 4, top-down
};

// Same shape as the picture box (0.128w x 0.124h); 1:1 pixels at 2560x1440.
constexpr int kThumbW = 328, kThumbH = 178;

// The whole card (white tile) and the car picture inside it, in frame pixels.
// Built from jump::find_cards' click point, which sits in the same place on
// every card.
Box card_box(const jump::Card& card, int w, int h);
Box picture_box(const jump::Card& card, int w, int h);

// Windows OCR often drops very short titles such as "M3" or "M5", which
// loses the whole card. For every "<year> <BRAND>" line in the card grid with
// no title above it, ask `reread` for the text in the title's box ({x0, y0,
// x1, y1}; it may return ""), and failing that use the model when cars.json
// has only one car of that make and year. Found titles are added as lines.
std::vector<jump::Line> add_missing_titles(const std::vector<jump::Line>& lines, int w, int h,
                                           const std::vector<Car>* cars,
                                           const std::function<std::string(const int* box)>& reread);

// The one car this card shows; nullptr when OCR left it ambiguous.
const Car* identify(const jump::Card& card, const std::vector<Car>& cars);

// box of src, scaled to ow x oh with a box filter (each output pixel averages
// the source pixels it covers).
Image crop_scaled(const std::uint8_t* bgra, int w, int h, Box box, int ow, int oh);

// Paint over the game's yellow NEW badge in a thumbnail's corner.
void hide_badge(Image& img);

// The frame shrunk to `ow` pixels wide and blurred: drawn stretched to full
// screen behind the search, it reads as a strong blur at a tiny cost.
Image blurred(const std::uint8_t* bgra, int w, int h, int ow, int passes = 3, int radius = 2);

// A thumbnail as a 32-bit BMP file and back (the on-disk cache).
std::vector<std::uint8_t> to_bmp(const Image& img);
bool from_bmp(const std::vector<std::uint8_t>& file, Image& out);

}  // namespace qs::view
