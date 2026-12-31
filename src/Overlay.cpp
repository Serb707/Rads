#define NOMINMAX
#include "Overlay.h"
#include "DisplayModes.h"
#include <algorithm>
#include <cmath>
#include <cwctype>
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

bool HasArms(const CrosshairSettings& c) { return c.style == 0 || c.style == 1 || c.style == 4; }

// A disc, or a ring with an inner radius. GDI+'s own circles are up to 20% off between left and right, so each pixel is worked out here.
void Ring(gp::Graphics& gr, unsigned rgb, float x, float y, float outer, float inner) {
    const int n = (int)std::lround(2 * outer);
    std::vector<UINT32> px((size_t)n * n);
    for (int j = 0; j < n; ++j)
        for (int i = 0; i < n; ++i) {
            const float dx = i + 0.5f - outer, dy = j + 0.5f - outer, far_ = std::sqrt(dx * dx + dy * dy);
            const float a = std::clamp(outer + 0.5f - far_, 0.0f, 1.0f) - (inner > 0 ? std::clamp(inner + 0.5f - far_, 0.0f, 1.0f) : 0);
            auto part = [&](unsigned v) { return (UINT32)std::lround((v & 255) * a); };
            px[(size_t)j * n + i] = part(255) << 24 | part(rgb >> 16) << 16 | part(rgb >> 8) << 8 | part(rgb);
        }
    gp::Bitmap bmp(n, n, n * 4, PixelFormat32bppPARGB, (BYTE*)px.data());
    gr.DrawImage(&bmp, gp::Rect((int)std::lround(x - outer), (int)std::lround(y - outer), n, n), 0, 0, n, n, gp::UnitPixel);
}
}

void PaintCrosshair(gp::Graphics& gr, int cx, int cy, const CrosshairSettings& c, int k) {
    const gp::SolidBrush fill(gp::Color(255, (BYTE)(c.color >> 16), (BYTE)(c.color >> 8), (BYTE)c.color)), outline(gp::Color(255, 0, 0, 0));
    const bool arms = HasArms(c), dot = c.style == 1 || c.style == 2;

    // One exact center for everything: a line of an odd width has it in the middle of a pixel, an even one between two.
    // A dot of the other kind can't share it, so next to arms it gets 1 px bigger.
    int d = c.dot;
    if (arms && (d - c.thickness) % 2) ++d;
    const bool odd = (c.style == 2 ? d : c.thickness) % 2 != 0;
    const float s = (float)k, half = odd ? 0.5f : 0.0f, x = cx + half * s, y = cy + half * s;
    const float O = c.outline * s, T = c.thickness * s, L = c.length * s, G = (c.gap + half) * s;

    const gp::SmoothingMode oldMode = gr.GetSmoothingMode();
    const gp::PixelOffsetMode oldOffset = gr.GetPixelOffsetMode();
    const gp::InterpolationMode oldScaling = gr.GetInterpolationMode();
    gr.SetPixelOffsetMode(gp::PixelOffsetModeHalf);      // whole numbers are the edges of pixels
    gr.SetSmoothingMode(gp::SmoothingModeNone);
    gr.SetInterpolationMode(gp::InterpolationModeNearestNeighbor);
    if (arms) {
        gp::RectF bars[] = { { x - G - L, y - T / 2, L, T }, { x + G, y - T / 2, L, T }, { x - T / 2, y + G, T, L }, { x - T / 2, y - G - L, T, L } };
        const int n = c.style == 4 ? 3 : 4;              // no top in T style
        if (O > 0) for (int i = 0; i < n; ++i) gr.FillRectangle(&outline, bars[i].X - O, bars[i].Y - O, bars[i].Width + 2 * O, bars[i].Height + 2 * O);
        for (int i = 0; i < n; ++i) gr.FillRectangle(&fill, bars[i]);
    }
    if (dot && d <= 3) {                                 // too small to be round
        const float r = d * s / 2;
        if (O > 0) gr.FillRectangle(&outline, x - r - O, y - r - O, 2 * (r + O), 2 * (r + O));
        gr.FillRectangle(&fill, x - r, y - r, 2 * r, 2 * r);
    } else if (dot || c.style == 3) {
        const float r = dot ? d * s / 2 : c.circle * s + T / 2, in = dot ? 0 : c.circle * s - T / 2;
        if (O > 0) Ring(gr, 0, x, y, r + O, in - O);
        Ring(gr, c.color, x, y, r, in);
    }
    gr.SetPixelOffsetMode(oldOffset);
    gr.SetInterpolationMode(oldScaling);
    gr.SetSmoothingMode(oldMode);
}

void DrawCrosshair(gp::Graphics& gr, float cx, float cy, const CrosshairSettings& c, float scale) {
    gp::Matrix m;
    gr.GetTransform(&m);
    gp::REAL e[6];
    m.GetElements(e);
    gp::PointF at(cx, cy);
    m.TransformPoints(&at);
    const int k = std::max(1, (int)std::lround(scale * std::hypot(e[0], e[1])));
    const int r = k * ((HasArms(c) ? c.gap + c.length : c.style == 3 ? c.circle : 0) + std::max(c.thickness, c.dot) + c.outline + 2);
    gp::Bitmap bmp(2 * r, 2 * r, PixelFormat32bppPARGB);
    {
        gp::Graphics b(&bmp);
        b.Clear(gp::Color(0, 0, 0, 0));
        PaintCrosshair(b, r, r, c, k);
    }
    gp::ColorMatrix fade = { { { 1, 0, 0, 0, 0 }, { 0, 1, 0, 0, 0 }, { 0, 0, 1, 0, 0 }, { 0, 0, 0, c.opacity / 100.0f, 0 }, { 0, 0, 0, 0, 1 } } };
    gp::ImageAttributes attr;
    attr.SetColorMatrix(&fade);
    const gp::GraphicsState old = gr.Save();
    gr.ResetTransform();                                 // pixel for pixel
    gr.SetPixelOffsetMode(gp::PixelOffsetModeHalf);
    gr.SetInterpolationMode(gp::InterpolationModeNearestNeighbor);
    gr.DrawImage(&bmp, gp::Rect((int)std::lround(at.X) - r, (int)std::lround(at.Y) - r, 2 * r, 2 * r), 0, 0, 2 * r, 2 * r, gp::UnitPixel, &attr);
    gr.Restore(old);
}

bool OverlayArea(HWND game, const std::wstring& monitor, RECT& out) {
    const PhysicalPixels px;
    RECT rc{};
    POINT at{};
    if (game && IsWindowVisible(game) && !IsIconic(game) && GetClientRect(game, &rc) && !IsRectEmpty(&rc) && ClientToScreen(game, &at)) {
        OffsetRect(&rc, at.x, at.y);
        out = rc;
        return true;
    }
    return MonitorRectForDevice(TargetDevice(monitor), out);
}

// ------------------------------------------------------------- share codes ----

namespace {
struct Field { int CrosshairSettings::*v; int bits, lo, hi; };
// The limits of Profiles.cpp. Changing this table or its order needs a new version: RADS2-
constexpr Field kCodeFields[] = {
    { &CrosshairSettings::style, 3, 0, 4 },     { &CrosshairSettings::length, 6, 1, 40 }, { &CrosshairSettings::thickness, 4, 1, 10 },
    { &CrosshairSettings::gap, 5, 0, 20 },      { &CrosshairSettings::dot, 4, 1, 10 },    { &CrosshairSettings::circle, 6, 3, 40 },
    { &CrosshairSettings::outline, 2, 0, 3 },   { &CrosshairSettings::opacity, 7, 10, 100 },
};
constexpr int kDataBits = 24 + 3 + 6 + 4 + 5 + 4 + 6 + 2 + 7, kChars = 15;              // 61 bits and a 14-bit checksum
const wchar_t kPrefix[] = L"RADS1", kDigits[] = L"0123456789ABCDEFGHJKMNPQRSTVWXYZ";   // no I, L, O or U: easy to mix up

unsigned Checksum(unsigned long long data) {             // CRC-14: finds any one wrong character and any two swapped neighbors
    unsigned crc = 0x3FFF;
    for (int i = kDataBits - 1; i >= 0; --i) {
        const unsigned top = ((crc >> 13) ^ (unsigned)(data >> i)) & 1;
        crc = (crc << 1 & 0x3FFF) ^ (top ? 0x0805 : 0);
    }
    return crc;
}
}

std::wstring EncodeCrosshair(const CrosshairSettings& c) {
    unsigned long long data = c.color & 0xFFFFFF;
    for (const Field& f : kCodeFields) data = data << f.bits | (unsigned)std::clamp(c.*f.v, f.lo, f.hi);
    const unsigned sum = Checksum(data);
    std::wstring o = kPrefix;
    for (int i = 0; i < kChars; ++i) {
        if (i % 5 == 0) o += L'-';
        const int low = (kChars - 1 - i) * 5;            // where this character's 5 bits start in data:checksum
        const unsigned long long v = low >= 14 ? data >> (low - 14) : data << (14 - low) | sum >> low;
        o += kDigits[v & 31];
    }
    return o;
}

bool DecodeCrosshair(const std::wstring& code, CrosshairSettings& c) {
    if (code.size() > 128) return false;
    std::wstring t;
    for (wchar_t ch : code) if (!iswspace(ch) && ch != L'-') t += ch >= L'a' && ch <= L'z' ? (wchar_t)(ch - 32) : ch;
    const size_t p = std::size(kPrefix) - 1;
    if (t.size() != p + kChars || t.compare(0, p, kPrefix) != 0) return false;
    unsigned long long data = 0;
    unsigned sum = 0;
    for (int i = 0; i < kChars; ++i) {
        wchar_t ch = t[p + i];
        if (ch == L'O') ch = L'0';
        if (ch == L'I' || ch == L'L') ch = L'1';
        const wchar_t* at = ch ? wcschr(kDigits, ch) : nullptr;
        if (!at) return false;
        const unsigned v = (unsigned)(at - kDigits);
        if (i < 12) data = data << 5 | v;                // 60 bits, then the last one with the checksum's first four
        else if (i == 12) { data = data << 1 | v >> 4; sum = v & 15; }
        else sum = sum << 5 | v;
    }
    if (sum != Checksum(data)) return false;
    for (int i = (int)std::size(kCodeFields) - 1; i >= 0; --i) {
        const Field& f = kCodeFields[i];
        c.*f.v = std::clamp((int)(data & ((1u << f.bits) - 1)), f.lo, f.hi);
        data >>= f.bits;
    }
    c.color = (unsigned)data & 0xFFFFFF;
    return true;
}

void ApplyCrosshairLook(CrosshairSettings& to, const CrosshairSettings& look) {
    const bool on = to.enabled, games = to.onlyInGames, hide = to.hideOnAim;
    to = look;
    to.enabled = on;
    to.onlyInGames = games;
    to.hideOnAim = hide;
}

const CrosshairPreset kCrosshairPresets[4] = {
    { L"Classic",  { .style = 0, .color = 0x00FF78, .length = 6, .thickness = 2, .gap = 4, .outline = 1 } },
    { L"Pinpoint", { .style = 2, .color = 0x22D3EE, .dot = 4, .outline = 1 } },
    { L"Fine",     { .style = 1, .color = 0xFFFFFF, .length = 5, .thickness = 1, .gap = 5, .dot = 1, .outline = 1 } },
    { L"Ring",     { .style = 3, .color = 0xFFE600, .thickness = 2, .circle = 9, .outline = 1, .opacity = 85 } },
};

// ----------------------------------------------------------------- window ----

CrosshairOverlay::~CrosshairOverlay() {
    if (hwnd_) DestroyWindow(hwnd_);
}

void CrosshairOverlay::Show(const CrosshairSettings& c, const RECT& mon) {
    const PhysicalPixels px;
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

POINT CrosshairOverlay::Position() const {
    return { lastMon_.left + (lastMon_.right - lastMon_.left) / 2 - kSize / 2, lastMon_.top + (lastMon_.bottom - lastMon_.top) / 2 - kSize / 2 };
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
        PaintCrosshair(gr, kSize / 2, kSize / 2, last_);
    }
    POINT pos = Position();
    SIZE size{ kSize, kSize };
    POINT src{ 0, 0 };
    // The opacity goes over the finished picture, so the outline doesn't shine through the color.
    BLENDFUNCTION bf{ AC_SRC_OVER, 0, (BYTE)std::lround(std::clamp(last_.opacity, 0, 100) * 2.55), AC_SRC_ALPHA };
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
    if (!hwnd_ || !visible_) return;
    const PhysicalPixels px;
    const POINT at = Position();                         // Windows moves windows around when monitors change
    SetWindowPos(hwnd_, HWND_TOPMOST, at.x, at.y, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
}
