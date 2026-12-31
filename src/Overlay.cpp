#define NOMINMAX
#include "Overlay.h"
#include <algorithm>
#include <cmath>
#include <vector>
namespace Gdiplus { using std::min; using std::max; }
#include <gdiplus.h>

namespace gp = Gdiplus;

namespace {
constexpr int kSize = 256;   // overlay window is kSize x kSize, crosshair in the middle
const wchar_t* const kOverlayClass = L"SerbiaWareCrosshairOverlay";

LRESULT CALLBACK OverlayProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_NCHITTEST) return HTTRANSPARENT;
    if (m == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    return DefWindowProcW(h, m, w, l);
}
}

void DrawCrosshair(gp::Graphics& gr, float cx, float cy, const CrosshairSettings& c, float s) {
    const BYTE a = (BYTE)std::lround(c.opacity * 2.55);
    const gp::Color col(a, (BYTE)((c.color >> 16) & 0xFF), (BYTE)((c.color >> 8) & 0xFF), (BYTE)(c.color & 0xFF));
    const gp::Color out(a, 0, 0, 0);
    gp::SolidBrush fill(col), outline(out);

    const float L = c.length * s, T = c.thickness * s, G = c.gap * s, O = c.outline * s, D = c.dot * s;
    const bool arms = c.style == 0 || c.style == 1 || c.style == 4;
    const bool dot = c.style == 1 || c.style == 2;

    struct R { float x, y, w, h; };
    R bars[4];
    int n = 0;
    if (arms) {
        // Align the arms on the pixel grid so they stay crisp.
        const float half = std::floor(T / 2);
        bars[n++] = { cx - G - L, cy - half, L, T };            // left
        bars[n++] = { cx + G + (T - 2 * half), cy - half, L, T }; // right
        if (c.style != 4) bars[n++] = { cx - half, cy - G - L, T, L };  // top (not in T style)
        bars[n++] = { cx - half, cy + G + (T - 2 * half), T, L };       // bottom
    }

    const gp::SmoothingMode oldMode = gr.GetSmoothingMode();
    gr.SetSmoothingMode(gp::SmoothingModeNone);
    if (O > 0)
        for (int i = 0; i < n; ++i) gr.FillRectangle(&outline, bars[i].x - O, bars[i].y - O, bars[i].w + 2 * O, bars[i].h + 2 * O);
    for (int i = 0; i < n; ++i) gr.FillRectangle(&fill, bars[i].x, bars[i].y, bars[i].w, bars[i].h);

    gr.SetSmoothingMode(gp::SmoothingModeAntiAlias);
    if (c.style == 3) {
        const float r = c.circle * s;
        if (O > 0) {
            gp::Pen po(out, T + 2 * O);
            gr.DrawEllipse(&po, cx - r, cy - r, 2 * r, 2 * r);
        }
        gp::Pen pf(col, T);
        gr.DrawEllipse(&pf, cx - r, cy - r, 2 * r, 2 * r);
    }
    if (dot) {
        if (O > 0) gr.FillEllipse(&outline, cx - D / 2 - O, cy - D / 2 - O, D + 2 * O, D + 2 * O);
        gr.FillEllipse(&fill, cx - D / 2, cy - D / 2, D, D);
    }
    gr.SetSmoothingMode(oldMode);
}

CrosshairOverlay::~CrosshairOverlay() {
    if (hwnd_) DestroyWindow(hwnd_);
}

void CrosshairOverlay::Show(const CrosshairSettings& c, const RECT& mon) {
    if (!hwnd_) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = OverlayProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = kOverlayClass;
        RegisterClassExW(&wc);
        hwnd_ = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                                kOverlayClass, L"", WS_POPUP, 0, 0, kSize, kSize, nullptr, nullptr, wc.hInstance, nullptr);
        if (!hwnd_) return;
    }
    const bool changed = !haveLast_ || !(c == last_) || !EqualRect(&mon, &lastMon_);
    last_ = c;
    lastMon_ = mon;
    haveLast_ = true;
    if (changed || !visible_) Render();
    if (!visible_) {
        ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
        visible_ = true;
    }
    KeepOnTop();
}

void CrosshairOverlay::Render() {
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = kSize;
    bi.bmiHeader.biHeight = -kSize;   // top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HDC screen = GetDC(nullptr);
    HDC mem = CreateCompatibleDC(screen);
    HBITMAP dib = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!dib) { DeleteDC(mem); ReleaseDC(nullptr, screen); return; }
    HGDIOBJ old = SelectObject(mem, dib);
    {
        gp::Bitmap bmp(kSize, kSize, kSize * 4, PixelFormat32bppPARGB, (BYTE*)bits);
        gp::Graphics gr(&bmp);
        gr.Clear(gp::Color(0, 0, 0, 0));
        gr.SetPixelOffsetMode(gp::PixelOffsetModeHalf);
        DrawCrosshair(gr, kSize / 2.0f, kSize / 2.0f, last_, 1.0f);
    }
    const int mw = lastMon_.right - lastMon_.left, mh = lastMon_.bottom - lastMon_.top;
    POINT pos{ lastMon_.left + mw / 2 - kSize / 2, lastMon_.top + mh / 2 - kSize / 2 };
    SIZE size{ kSize, kSize };
    POINT src{ 0, 0 };
    BLENDFUNCTION bf{ AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    UpdateLayeredWindow(hwnd_, screen, &pos, &size, mem, &src, 0, &bf, ULW_ALPHA);
    SelectObject(mem, old);
    DeleteObject(dib);
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);
}

void CrosshairOverlay::Hide() {
    if (hwnd_ && visible_) {
        ShowWindow(hwnd_, SW_HIDE);
        visible_ = false;
    }
}

void CrosshairOverlay::KeepOnTop() {
    if (hwnd_ && visible_)
        SetWindowPos(hwnd_, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
}
