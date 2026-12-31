#pragma once
#include <windows.h>
#include "Profiles.h"

namespace Gdiplus { class Graphics; }

// Draws a crosshair centered on (cx, cy). scale > 1 is used for the in-app preview.
void DrawCrosshair(Gdiplus::Graphics& g, float cx, float cy, const CrosshairSettings& c, float scale);

// A click-through, always-on-top, per-pixel-alpha window that shows the crosshair in the
// middle of a monitor. It is an ordinary desktop window: nothing is injected into any game,
// so it is visible over windowed and borderless games (not exclusive fullscreen).
class CrosshairOverlay {
public:
    ~CrosshairOverlay();
    void Show(const CrosshairSettings& c, const RECT& monitor);   // creates or updates the window
    void Hide();
    void KeepOnTop();
    bool Visible() const { return hwnd_ && visible_; }

private:
    void Render();
    HWND hwnd_ = nullptr;
    bool visible_ = false;
    bool haveLast_ = false;
    CrosshairSettings last_{};
    RECT lastMon_{};
};
