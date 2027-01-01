#define NOMINMAX
#include "Zoom.h"
#include "Overlay.h"
#include <dwmapi.h>
#include <algorithm>
#include <cmath>
#include <vector>
#pragma comment(lib, "dwmapi.lib")

namespace {
const wchar_t* const kClass = L"SerbiaWareZoom";
constexpr int kRim = 3;                         // how far the ring reaches to both sides of the edge

HWND MakeWindow() {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = kClass;
    wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
    RegisterClassExW(&wc);
    return CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                           kClass, L"", WS_POPUP, 0, 0, 8, 8, nullptr, nullptr, wc.hInstance, nullptr);
}
}

ZoomCircle::Place ZoomCircle::Where(const RECT& c, int size, int zoom) {
    const int w = c.right - c.left, h = c.bottom - c.top, cx = w / 2, cy = h / 2;
    const int r = std::max(1, std::min({ h * size / 200, cx, cy }));
    // Only whole pixels can be taken, so it takes a little more than fits and lets the edge of the window cut it off. That keeps the zoom exact.
    const int z = std::max(zoom, 10), s = std::min((r * 10 + z - 1) / z, r), half = std::max(r, (int)std::lround(s * z / 10.0));
    Place p;
    p.draw = { r - half, r - half, r + half, r + half };
    p.from = { cx - s, cy - s, cx + s, cy + s };
    p.to = { c.left + cx - r, c.top + cy - r, c.left + cx + r, c.top + cy + r };
    return p;
}

bool ZoomCircle::Show(HWND game, int size, int zoom) {
    const PhysicalPixels px;
    RECT client{};
    POINT p{};
    if (!IsWindow(game) || IsIconic(game) || !GetClientRect(game, &client) || client.bottom < 300 || !ClientToScreen(game, &p)) { Hide(); return true; }
    OffsetRect(&client, p.x, p.y);
    const Place at = Where(client, size, zoom);
    const ULONGLONG now = GetTickCount64();
    const bool same = thumb_ && game == game_ && EqualRect(&at.from, &at_.from) && EqualRect(&at.to, &at_.to) && EqualRect(&at.draw, &at_.draw);
    if (same && now - onTop_ < 1000) return true;
    if (!hwnd_) {
        hwnd_ = MakeWindow();
        rim_ = MakeWindow();
        if (!hwnd_ || !rim_) { Close(); return false; }
        SetLayeredWindowAttributes(hwnd_, 0, 255, LWA_ALPHA);
    }
    const int d = at.to.right - at.to.left;
    if (!same) {
        if (thumb_ && game != game_) { DwmUnregisterThumbnail(thumb_); thumb_ = nullptr; }
        if (!thumb_ && FAILED(DwmRegisterThumbnail(hwnd_, game, &thumb_))) { thumb_ = nullptr; Hide(); return false; }
        // Windows counts from the corner of the whole window, which in windowed mode has a title bar.
        RECT whole{};
        GetWindowRect(game, &whole);
        DWM_THUMBNAIL_PROPERTIES t{};
        t.dwFlags = DWM_TNP_RECTDESTINATION | DWM_TNP_RECTSOURCE | DWM_TNP_OPACITY | DWM_TNP_VISIBLE;
        t.rcDestination = at.draw;
        t.rcSource = at.from;
        OffsetRect(&t.rcSource, client.left - whole.left, client.top - whole.top);
        t.opacity = 255;
        t.fVisible = TRUE;
        if (FAILED(DwmUpdateThumbnailProperties(thumb_, &t))) { Hide(); return false; }
        const bool resized = d != at_.to.right - at_.to.left;
        game_ = game;
        at_ = at;
        if (resized) SetWindowRgn(hwnd_, CreateEllipticRgn(0, 0, d + 1, d + 1), FALSE);      // belongs to Windows from here on
        if (resized) DrawRim(d);
    }
    SetWindowPos(hwnd_, HWND_TOPMOST, at.to.left, at.to.top, d, d, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    SetWindowPos(rim_, HWND_TOPMOST, at.to.left - kRim, at.to.top - kRim, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    onTop_ = now;
    return true;
}

// A dark ring, soft on both sides.
void ZoomCircle::DrawRim(int d) {
    const int n = d + 2 * kRim;
    BITMAPINFO bi{};
    bi.bmiHeader = { sizeof(BITMAPINFOHEADER), n, -n, 1, 32, BI_RGB, 0, 0, 0, 0, 0 };
    void* bits = nullptr;
    HDC screen = GetDC(nullptr), mem = CreateCompatibleDC(screen);
    if (HBITMAP dib = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0)) {
        UINT32* px = static_cast<UINT32*>(bits);
        const float mid = n / 2.0f, r = d / 2.0f;
        for (int y = 0; y < n; ++y)
            for (int x = 0; x < n; ++x) {
                const float off = std::fabs(std::hypot(x + 0.5f - mid, y + 0.5f - mid) - r);
                px[(size_t)y * n + x] = (UINT32)std::lround(230 * std::clamp(2.5f - off, 0.0f, 1.0f)) << 24;
            }
        HGDIOBJ old = SelectObject(mem, dib);
        SIZE size{ n, n };
        POINT from{};
        BLENDFUNCTION bf{ AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
        UpdateLayeredWindow(rim_, screen, nullptr, &size, mem, &from, 0, &bf, ULW_ALPHA);
        SelectObject(mem, old);
        DeleteObject(dib);
    }
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);
}

void ZoomCircle::Hide() {
    if (!thumb_) return;
    ShowWindow(rim_, SW_HIDE);
    ShowWindow(hwnd_, SW_HIDE);
    DwmUnregisterThumbnail(thumb_);             // so it costs nothing until the next time
    thumb_ = nullptr;
}

void ZoomCircle::Close() {
    Hide();
    if (rim_) DestroyWindow(rim_);
    if (hwnd_) DestroyWindow(hwnd_);
    hwnd_ = rim_ = nullptr;
    at_ = {};
}
