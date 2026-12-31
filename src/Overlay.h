#pragma once
#include <windows.h>
#include <string>
#include "Profiles.h"

namespace Gdiplus { class Graphics; }

// Draws a crosshair centered on (cx, cy), with its opacity. It is the overlay's own drawing, enlarged by a whole number
// of pixels, so a preview shows exactly what the game will. scale > 1 is used for the in-app preview.
void DrawCrosshair(Gdiplus::Graphics& g, float cx, float cy, const CrosshairSettings& c, float scale);
// The same at 1:1 and fully opaque. (cx, cy) is the corner between the four middle pixels; odd sizes use the pixel right below it.
void PaintCrosshair(Gdiplus::Graphics& g, int cx, int cy, const CrosshairSettings& c, int scale = 1);

// While it lives, this thread sees real screen pixels on every monitor, whatever their scaling. Overlays are placed that
// way, so also measure in it whatever is passed to an overlay's Show.
class PhysicalPixels {
public:
    PhysicalPixels() : old_(SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) {}
    ~PhysicalPixels() { if (old_) SetThreadDpiAwarenessContext(old_); }
    PhysicalPixels(const PhysicalPixels&) = delete;
    PhysicalPixels& operator=(const PhysicalPixels&) = delete;
private:
    DPI_AWARENESS_CONTEXT old_;
};

// Where a crosshair belongs, in real pixels: the inside of the game's window, or the whole monitor without a usable window.
// The crosshair goes in the middle of it.
bool OverlayArea(HWND game, const std::wstring& monitor, RECT& out);

// Crosshairs as short text to share, like RADS1-ABCDE-FGHJK-MNPQR. On/off and "only in games" are not part of it.
std::wstring EncodeCrosshair(const CrosshairSettings& c);
bool DecodeCrosshair(const std::wstring& code, CrosshairSettings& c);      // false: not a valid code, c stays as it was
void ApplyCrosshairLook(CrosshairSettings& to, const CrosshairSettings& look);

struct CrosshairPreset { const wchar_t* name; CrosshairSettings look; };
extern const CrosshairPreset kCrosshairPresets[4];

// A click-through, always-on-top, per-pixel-alpha window that shows the crosshair in the
// middle of a monitor. It is an ordinary desktop window: nothing is injected into any game,
// so it is visible over windowed and borderless games (not exclusive fullscreen).
class CrosshairOverlay {
public:
    ~CrosshairOverlay();
    void Show(const CrosshairSettings& c, const RECT& area);   // creates or updates the window; area in real pixels, see OverlayArea
    void Hide();
    void KeepOnTop();
    bool Visible() const { return hwnd_ && visible_; }

private:
    void Render();
    POINT Position() const;
    HWND hwnd_ = nullptr;
    bool visible_ = false;
    bool haveLast_ = false;
    CrosshairSettings last_{};
    RECT lastMon_{};
};
