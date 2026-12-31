#pragma once
#include <windows.h>
#include <atomic>
#include <thread>
#include "HoloFind.h"

namespace Gdiplus { class Graphics; }

// Draws the black reticle that covers Rust's own: ring, short ticks and dot. darkness 50..100 %.
// grow: extra width while it moves, so a kick doesn't uncover the color. width 0..100: how far the soft edge reaches over the glow.
void DrawHoloCover(Gdiplus::Graphics& gr, float x, float y, float rx, float ry, int darkness, float grow = 0, int width = 60);

// Keeps Rust's holosight reticle black. A thread looks at a copy of the middle of the screen each time it
// changes, finds the colored ring and covers it in a click-through window, like the crosshair.
// Nothing is injected into, read from or sent to the game.
class HoloOverlay {
public:
    enum State { Off, Watching, Covering, Blind };      // Blind: this Windows can't keep our window out of the copy
    struct Status { State state = Off; int color = -1; bool gdi = false; float x = 0, y = 0; };

    ~HoloOverlay() { Hide(); }
    void Update(HWND game, int sensitivity, int darkness, int width);   // starts it, or changes its settings
    void Hide();
    Status Now() const { return { (State)state_.load(), color_.load(), gdi_.load(), x_.load(), y_.load() }; }

private:
    void Run();
    std::thread thread_;
    HANDLE stop_ = nullptr;
    std::atomic<HWND> game_{ nullptr };
    std::atomic<int> sensitivity_{ 75 }, darkness_{ 100 }, width_{ 60 }, state_{ Off }, color_{ -1 };
    std::atomic<bool> gdi_{ false };
    std::atomic<float> x_{ 0 }, y_{ 0 };                     // where the cover is, in screen pixels
};
