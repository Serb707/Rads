#define NOMINMAX
#include "Holo.h"
#include <d3d11.h>
#include <dxgi1_2.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>
namespace Gdiplus { using std::min; using std::max; }
#include <gdiplus.h>
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")

namespace gp = Gdiplus;
using Microsoft::WRL::ComPtr;

void DrawHoloCover(gp::Graphics& gr, float x, float y, float rx, float ry, int darkness, float grow, int width) {
    const float r = (rx + ry) / 2, w = std::clamp(width, 0, 100) / 100.0f;
    // A solid black core over the reticle's line, and a soft edge that fades out over its glow.
    const float core = std::max(3.0f, r * (0.26f + 0.22f * w)) + grow, soft = r * (0.10f + 0.40f * w);
    const float dot = std::max(1.5f, r * (0.11f + 0.04f * w)), tick = r * 0.22f;
    const BYTE ink = (BYTE)std::lround(darkness * 2.55);
    gr.SetSmoothingMode(gp::SmoothingModeAntiAlias);
    gr.SetPixelOffsetMode(gp::PixelOffsetModeHalf);
    // One shape per layer: the ring (inner edge the other way round, a hole) and the dot.
    auto layer = [&](float half, float dotR, BYTE alpha) {
        gp::GraphicsPath p(gp::FillModeWinding);
        const float ox = rx + half, oy = ry + half, ix = std::max(0.5f, rx - half), iy = std::max(0.5f, ry - half);
        p.AddArc(x - ox, y - oy, 2 * ox, 2 * oy, 0, 360); p.CloseFigure();
        if (ix > dotR + 0.5f) { p.AddArc(x - ix, y - iy, 2 * ix, 2 * iy, 0, -360); p.CloseFigure(); p.AddEllipse(x - dotR, y - dotR, 2 * dotR, 2 * dotR); }
        gp::SolidBrush b(gp::Color(alpha, 0, 0, 0));
        gr.FillPath(&b, &p);
    };
    constexpr int kSoft = 12;
    // Drawn from the outside in: step k ends up as dark as `want`, fading from the core's darkness to nothing.
    const float full = ink / 255.0f;
    float before = 0;
    for (int k = kSoft; k >= 0; --k) {
        const float f = k / (kSoft + 1.0f), want = full * (1 - f * f);      // dark most of the way, then fading
        const float a = before >= 0.999f ? 1.0f : 1 - (1 - want) / (1 - before);
        layer(core / 2 + soft * k / kSoft, dot + soft * 0.2f * k / kSoft, (BYTE)std::lround(255 * std::clamp(a, 0.0f, 1.0f)));
        before = want;
    }
    gp::SolidBrush b(gp::Color(ink, 0, 0, 0));
    const float h = core * 0.42f, ox = rx + core / 2, oy = ry + core / 2;
    gr.FillRectangle(&b, x - ox - tick, y - h, tick + 0.4f, 2 * h); gr.FillRectangle(&b, x + ox - 0.4f, y - h, tick + 0.4f, 2 * h);
    gr.FillRectangle(&b, x - h, y - oy - tick, 2 * h, tick + 0.4f); gr.FillRectangle(&b, x - h, y + oy - 0.4f, 2 * h, tick + 0.4f);
}
namespace {
const wchar_t* const kClass = L"SerbiaWareHoloOverlay";

struct Area { int x = 0, y = 0, size = 0; bool operator==(const Area&) const = default; };   // screen pixels

// Copies a square of the screen. Desktop Duplication hands over every finished frame at once and costs the
// game next to nothing; if Windows refuses it (some laptops, rotated screens), an ordinary copy is used.
class Grabber {
public:
    enum Result { Same, New, Failed };
    bool Gdi() const { return !dup_; }

    Result Grab(const Area& a, std::vector<uint32_t>& out) {
        out.resize((size_t)a.size * a.size);
        if (!dup_ && GetTickCount64() >= retry_) { retry_ = GetTickCount64() + 3000; Open(a); }
        if (dup_ && !Covers(a)) { Close(); retry_ = 0; return Same; }
        return dup_ ? GrabDuplication(a, out) : GrabGdi(a, out);
    }
    ~Grabber() { Close(); FreeGdi(); }

private:
    bool Covers(const Area& a) const { return a.x >= rc_.left && a.y >= rc_.top && a.x + a.size <= rc_.right && a.y + a.size <= rc_.bottom; }

    void Close() { dup_.Reset(); staging_.Reset(); context_.Reset(); device_.Reset(); size_ = 0; }

    void Open(const Area& a) {
        ComPtr<IDXGIFactory1> factory;
        if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return;
        const HMONITOR want = MonitorFromPoint({ a.x + a.size / 2, a.y + a.size / 2 }, MONITOR_DEFAULTTONEAREST);
        ComPtr<IDXGIAdapter1> adapter;
        for (UINT i = 0; factory->EnumAdapters1(i, adapter.ReleaseAndGetAddressOf()) == S_OK; ++i) {
            ComPtr<IDXGIOutput> output;
            for (UINT j = 0; adapter->EnumOutputs(j, output.ReleaseAndGetAddressOf()) == S_OK; ++j) {
                DXGI_OUTPUT_DESC d{};
                output->GetDesc(&d);
                if (d.Monitor != want) continue;
                if (d.Rotation != DXGI_MODE_ROTATION_IDENTITY && d.Rotation != DXGI_MODE_ROTATION_UNSPECIFIED) return;
                rc_ = d.DesktopCoordinates;
                ComPtr<IDXGIOutput1> one;
                if (!Covers(a) || FAILED(output.As(&one))) return;
                if (FAILED(D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device_, nullptr, &context_))) return;
                ComPtr<IDXGIDevice> dxgi;
                if (SUCCEEDED(device_.As(&dxgi))) dxgi->SetGPUThreadPriority(5);   // so a busy game doesn't delay the small copy
                if (FAILED(one->DuplicateOutput(device_.Get(), &dup_))) Close();
                return;
            }
        }
    }

    Result GrabDuplication(const Area& a, std::vector<uint32_t>& out) {
        DXGI_OUTDUPL_FRAME_INFO info{};
        ComPtr<IDXGIResource> res;
        const HRESULT hr = dup_->AcquireNextFrame(12, &info, &res);
        if (hr == DXGI_ERROR_WAIT_TIMEOUT) return Same;
        if (FAILED(hr)) { Close(); retry_ = GetTickCount64() + 200; return Failed; }     // mode change, UAC prompt, ...
        Result result = Same;
        ComPtr<ID3D11Texture2D> tex;
        if ((info.LastPresentTime.QuadPart || !size_) && SUCCEEDED(res.As(&tex))) {
            D3D11_TEXTURE2D_DESC d{};
            tex->GetDesc(&d);
            if (d.Format == DXGI_FORMAT_B8G8R8A8_UNORM) {
                if (size_ != a.size) {
                    d.Width = d.Height = (UINT)a.size;
                    d.MipLevels = d.ArraySize = 1;
                    d.SampleDesc = { 1, 0 };
                    d.Usage = D3D11_USAGE_STAGING;
                    d.BindFlags = d.MiscFlags = 0;
                    d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                    size_ = SUCCEEDED(device_->CreateTexture2D(&d, nullptr, staging_.ReleaseAndGetAddressOf())) ? a.size : 0;
                }
                const UINT l = (UINT)(a.x - rc_.left), t = (UINT)(a.y - rc_.top);
                const D3D11_BOX box{ l, t, 0, l + a.size, t + a.size, 1 };
                D3D11_MAPPED_SUBRESOURCE m{};
                if (size_) {
                    context_->CopySubresourceRegion(staging_.Get(), 0, 0, 0, 0, tex.Get(), 0, &box);
                    if (SUCCEEDED(context_->Map(staging_.Get(), 0, D3D11_MAP_READ, 0, &m))) {
                        for (int y = 0; y < a.size; ++y)
                            std::memcpy(&out[(size_t)y * a.size], (const BYTE*)m.pData + (size_t)y * m.RowPitch, (size_t)a.size * 4);
                        context_->Unmap(staging_.Get(), 0);
                        result = New;
                    }
                }
            }
        }
        dup_->ReleaseFrame();
        return result;
    }

    void FreeGdi() {
        if (mem_) DeleteDC(mem_);
        if (dib_) DeleteObject(dib_);
        mem_ = nullptr; dib_ = nullptr; gdiSize_ = 0;
    }

    Result GrabGdi(const Area& a, std::vector<uint32_t>& out) {
        HDC screen = GetDC(nullptr);
        if (gdiSize_ != a.size) {
            FreeGdi();
            BITMAPINFO bi{};
            bi.bmiHeader = { sizeof(bi.bmiHeader), a.size, -a.size, 1, 32, BI_RGB, 0, 0, 0, 0, 0 };
            mem_ = CreateCompatibleDC(screen);
            dib_ = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits_, nullptr, 0);
            if (mem_ && dib_) { SelectObject(mem_, dib_); gdiSize_ = a.size; }
        }
        const bool ok = gdiSize_ && BitBlt(mem_, 0, 0, a.size, a.size, screen, a.x, a.y, SRCCOPY);
        ReleaseDC(nullptr, screen);
        if (!ok) return Failed;
        GdiFlush();
        std::memcpy(out.data(), bits_, out.size() * 4);
        Sleep(4);
        return New;
    }

    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11DeviceContext> context_;
    ComPtr<IDXGIOutputDuplication> dup_;
    ComPtr<ID3D11Texture2D> staging_;
    RECT rc_{};
    int size_ = 0, gdiSize_ = 0;
    ULONGLONG retry_ = 0;
    HDC mem_ = nullptr;
    HBITMAP dib_ = nullptr;
    void* bits_ = nullptr;
};

// The click-through window, as big as the watched square.
class Cover {
public:
    bool Create() {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = DefWindowProcW;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = kClass;
        RegisterClassExW(&wc);
        hwnd_ = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                                kClass, L"", WS_POPUP, 0, 0, 8, 8, nullptr, nullptr, wc.hInstance, nullptr);
        // Without this the next look at the screen would see our black ring instead of Rust's (Windows 10 2004 or newer).
        return hwnd_ && SetWindowDisplayAffinity(hwnd_, WDA_EXCLUDEFROMCAPTURE);
    }
    ~Cover() { Free(); if (hwnd_) DestroyWindow(hwnd_); }

    void Show(const Area& a, const HoloHit& h, int darkness, float grow, int width) {
        if (shown_ && a == area_ && std::fabs(grow - grow_) < 0.3f && width == width_ && darkness == darkness_ && std::fabs(h.x - x_) < 0.2f && std::fabs(h.y - y_) < 0.2f && std::fabs(h.rx - r_) < 0.2f) return;
        HDC screen = GetDC(nullptr);
        if (a.size != size_) {
            Free();
            BITMAPINFO bi{};
            bi.bmiHeader = { sizeof(bi.bmiHeader), a.size, -a.size, 1, 32, BI_RGB, 0, 0, 0, 0, 0 };
            mem_ = CreateCompatibleDC(screen);
            dib_ = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits_, nullptr, 0);
            if (mem_ && dib_) { SelectObject(mem_, dib_); size_ = a.size; }
        }
        if (size_) {
            {
                gp::Bitmap bmp(size_, size_, size_ * 4, PixelFormat32bppPARGB, (BYTE*)bits_);
                gp::Graphics gr(&bmp);
                gr.Clear(gp::Color(0, 0, 0, 0));
                DrawHoloCover(gr, h.x, h.y, h.rx, h.ry, darkness, grow, width);
            }
            POINT pos{ a.x, a.y }, src{ 0, 0 };
            SIZE size{ size_, size_ };
            BLENDFUNCTION blend{ AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
            UpdateLayeredWindow(hwnd_, screen, &pos, &size, mem_, &src, 0, &blend, ULW_ALPHA);
        }
        ReleaseDC(nullptr, screen);
        if (!shown_) SetWindowPos(hwnd_, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        shown_ = true;
        area_ = a; darkness_ = darkness; x_ = h.x; y_ = h.y; r_ = h.rx; grow_ = grow; width_ = width;
    }
    void Hide() { if (shown_) ShowWindow(hwnd_, SW_HIDE); shown_ = false; }

private:
    void Free() {
        if (mem_) DeleteDC(mem_);
        if (dib_) DeleteObject(dib_);
        mem_ = nullptr; dib_ = nullptr; size_ = 0;
    }
    HWND hwnd_ = nullptr;
    HDC mem_ = nullptr;
    HBITMAP dib_ = nullptr;
    void* bits_ = nullptr;
    int size_ = 0, darkness_ = 0, width_ = -1;
    bool shown_ = false;
    Area area_;
    float x_ = 0, y_ = 0, r_ = 0, grow_ = 0;
};

// The square around the middle of the game's picture.
bool WatchedArea(HWND game, Area& a) {
    RECT rc{};
    POINT p{ 0, 0 };
    DWORD front = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &front);
    if (front == GetCurrentProcessId()) return false;      // this app is in front, not the game
    if (!IsWindow(game) || IsIconic(game) || !GetClientRect(game, &rc) || !ClientToScreen(game, &p) || rc.bottom < 300) return false;
    a.size = HoloFinder::CropSize(rc.bottom);
    a.x = p.x + rc.right / 2 - a.size / 2;
    a.y = p.y + rc.bottom / 2 - a.size / 2;
    return true;
}
}

void HoloOverlay::Update(HWND game, int sensitivity, int darkness, int width) {
    width_ = std::clamp(width, 0, 100);
    game_ = game;
    sensitivity_ = std::clamp(sensitivity, 0, 100);
    darkness_ = std::clamp(darkness, 50, 100);
    if (thread_.joinable()) return;
    stop_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!stop_) return;
    state_ = Watching;
    thread_ = std::thread([this] { Run(); });
}

void HoloOverlay::Hide() {
    if (thread_.joinable()) { SetEvent(stop_); thread_.join(); }
    if (stop_) CloseHandle(stop_);
    stop_ = nullptr;
    state_ = Off;
}

void HoloOverlay::Run() {
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
    Cover cover;
    if (!cover.Create()) { state_ = Blind; return; }
    Grabber grab;
    HoloFinder finder;
    std::vector<uint32_t> px;
    Area last;
    HoloTracker track;
    LARGE_INTEGER freq, qpc;
    QueryPerformanceFrequency(&freq);
    auto lose = [&] { track.Lose(); cover.Hide(); state_ = Watching; };

    while (WaitForSingleObject(stop_, 0) != WAIT_OBJECT_0) {
        MSG m;
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&m);

        Area a;
        if (!WatchedArea(game_, a)) { lose(); WaitForSingleObject(stop_, 100); continue; }
        if (!(a == last)) { last = a; lose(); }
        const Grabber::Result got = grab.Grab(a, px);
        gdi_ = grab.Gdi();
        if (got == Grabber::Failed) { lose(); WaitForSingleObject(stop_, 50); continue; }
        if (got == Grabber::Same) continue;

        QueryPerformanceCounter(&qpc);
        const HoloHit* h = track.Step(finder, px.data(), a.size, sensitivity_, qpc.QuadPart * 1000.0 / freq.QuadPart);
        if (h) {
            cover.Show(a, *h, darkness_, track.Grow(), width_);
            x_ = a.x + h->x; y_ = a.y + h->y;
            color_ = h->color;
            state_ = Covering;
        } else {
            if (state_ == Covering) lose();
            if (!track.Tracking()) WaitForSingleObject(stop_, 6);      // not aiming: no need to look at every frame
        }
    }
}