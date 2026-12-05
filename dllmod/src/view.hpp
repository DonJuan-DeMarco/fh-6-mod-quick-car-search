// The game's car cards as pictures: where a card sits on screen, which car it
// shows, its picture cut out as a small thumbnail, and a blurred copy of the
// whole frame for behind the search. Pure logic on BGRA pixels, so it is
// tested on any platform.
#pragma once

#include <cstdint>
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

constexpr int kThumbW = 200, kThumbH = 96;

// The whole card (white tile) and the car picture inside it, in frame pixels.
// Built from jump::find_cards' click point, which sits in the same place on
// every card.
Box card_box(const jump::Card& card, int w, int h);
Box picture_box(const jump::Card& card, int w, int h);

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
