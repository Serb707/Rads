#define NOMINMAX
#include "Holo.h"
#include "HoloCompute.h"
#include <avrt.h>
#include <dcomp.h>
#include <dxgi1_6.h>
#include <algorithm>
#pragma comment(lib, "avrt.lib")
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "dcomp.lib")

using Microsoft::WRL::ComPtr;

namespace {
const wchar_t* const kClass = L"SerbiaWareHoloRemap";

constexpr LONGLONG kAimMs = 2;          // how often it looks at the right mouse button

struct Area { int x = 0, y = 0, size = 0, height = 0; bool operator==(const Area&) const = default; };     // screen pixels

double Ms() {
    static const double f = [] { LARGE_INTEGER q; QueryPerformanceFrequency(&q); return 1000.0 / q.QuadPart; }();
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return t.QuadPart * f;
}

// The round patch in the middle of the game's picture.
bool Patch(HWND game, Area& a) {
    RECT rc{};
    POINT p{};
    if (GetForegroundWindow() != game || IsIconic(game) || !GetClientRect(game, &rc) || !ClientToScreen(game, &p) || rc.bottom < 300) return false;
    a.height = rc.bottom;
    a.size = HoloShader::SizeFor(rc.bottom);
    a.x = p.x + rc.right / 2 - a.size / 2;
    a.y = p.y + rc.bottom / 2 - a.size / 2;
    return true;
}

// Everything that lives on the graphics card of one display.
class Screen {
public:
    enum Result { Same, New, Lost, Wrong };

    // Off = it worked, otherwise why it didn't.
    HoloRemap::State Open(const Area& a, HWND window, HANDLE stop) {
        Close();
        ComPtr<IDXGIFactory2> factory;
        if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return HoloRemap::NoCapture;
        const HMONITOR want = MonitorFromPoint({ a.x + a.size / 2, a.y + a.size / 2 }, MONITOR_DEFAULTTONEAREST);
        ComPtr<IDXGIAdapter1> adapter;
        ComPtr<IDXGIOutput> output, found;
        for (UINT i = 0; !found && factory->EnumAdapters1(i, adapter.ReleaseAndGetAddressOf()) == S_OK; ++i)
            for (UINT j = 0; !found && adapter->EnumOutputs(j, output.ReleaseAndGetAddressOf()) == S_OK; ++j) {
                DXGI_OUTPUT_DESC d{};
                output->GetDesc(&d);
                if (d.Monitor != want) continue;
                if (d.Rotation > DXGI_MODE_ROTATION_IDENTITY) return HoloRemap::Rotated;
                rc_ = d.DesktopCoordinates;
                DEVMODEW mode{};
                mode.dmSize = sizeof(mode);
                refreshMs_ = EnumDisplaySettingsW(d.DeviceName, ENUM_CURRENT_SETTINGS, &mode) && mode.dmDisplayFrequency > 1 ? 1000.0 / mode.dmDisplayFrequency : 1000.0 / 60;
                found = output;
            }
        if (!found || !Covers(a)) return HoloRemap::NoCapture;
        ComPtr<IDXGIOutput6> six;
        DXGI_OUTPUT_DESC1 d1{};
        if (SUCCEEDED(found.As(&six)) && SUCCEEDED(six->GetDesc1(&d1)) && d1.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020) return HoloRemap::Hdr;
        ComPtr<IDXGIOutput1> one;
        ComPtr<IDXGIDevice1> dxgi;
        if (FAILED(D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &device_, nullptr, &context_))
            || FAILED(device_.As(&dxgi)) || FAILED(found.As(&one)) || FAILED(one->DuplicateOutput(device_.Get(), &dup_))) { Close(); return HoloRemap::NoCapture; }
        if (FAILED(dxgi->SetGPUThreadPriority(7))) dxgi->SetGPUThreadPriority(5);          // so a busy game doesn't hold up this small job
        dxgi->SetMaximumFrameLatency(1);
        size_ = a.size;
        wrong_ = drawn_ = 0;
        fast_ = !noFast_ && quick_.Create(device_.Get(), context_.Get(), a.size, a.height, stop) && Attach(quick_.Composition(), quick_.Surface(), window);
        if (fast_) return HoloRemap::Off;
        quick_.Close();
        target_.Reset(); visual_.Reset();
        const DXGI_SWAP_CHAIN_DESC1 s{ (UINT)a.size, (UINT)a.size, DXGI_FORMAT_B8G8R8A8_UNORM, FALSE, { 1, 0 }, DXGI_USAGE_RENDER_TARGET_OUTPUT, 2,
                                       DXGI_SCALING_STRETCH, DXGI_SWAP_EFFECT_FLIP_DISCARD, DXGI_ALPHA_MODE_PREMULTIPLIED, 0 };
        if (FAILED(factory->CreateSwapChainForComposition(device_.Get(), &s, nullptr, &chain_))
            || FAILED(DCompositionCreateDevice(dxgi.Get(), IID_PPV_ARGS(&comp_))) || !Attach(comp_.Get(), chain_.Get(), window)
            || !shader_.Create(device_.Get(), context_.Get(), stop) || !shader_.SetSize(a.size, a.height)) { Close(); return HoloRemap::NoCapture; }
        return HoloRemap::Off;
    }

    bool Ready(const Area& a) const { return dup_ && a.size == size_ && Covers(a); }

    // Waits a moment for the next picture and copies the patch out of it. The fast way also draws it already, because the picture has
    // to be given back afterwards.
    Result Take(const Area& a, const HoloLook& look, bool any, double& since) {
        DXGI_OUTDUPL_FRAME_INFO info{};
        ComPtr<IDXGIResource> res;
        const HRESULT hr = dup_->AcquireNextFrame(8, &info, &res);
        since = Ms();
        if (hr == DXGI_ERROR_WAIT_TIMEOUT) return Same;
        if (FAILED(hr)) { Close(); return Lost; }           // display mode changed, a UAC prompt, the lock screen ...
        ComPtr<ID3D11Texture2D> tex;
        D3D11_TEXTURE2D_DESC d{};
        const bool good = SUCCEEDED(res.As(&tex));
        if (good) tex->GetDesc(&d);
        if (d.Format == DXGI_FORMAT_B8G8R8A8_UNORM) wrong_ = 0;
        else if (++wrong_ >= 5) { dup_->ReleaseFrame(); return Wrong; }       // one can happen, this many means it stays like that
        if (good && d.Format == DXGI_FORMAT_B8G8R8A8_UNORM && (info.LastPresentTime.QuadPart || any)) {
            if (any) Forget();
            const UINT l = (UINT)(a.x - rc_.left), t = (UINT)(a.y - rc_.top);
            const D3D11_BOX box{ l, t, 0, l + a.size, t + a.size, 1 };
            if (info.LastPresentTime.QuadPart) {            // how long the picture before this one was up
                gap_ = (info.LastPresentTime.QuadPart - when_) * perMs_;
                when_ = info.LastPresentTime.QuadPart;
            }
            if (fast_) {
                ready_ = quick_.Draw(res.Get(), (int)l, (int)t, look, Lead());
                dup_->ReleaseFrame();
                if (ready_) { broken_ = 0; return New; }
                noFast_ = ++broken_ >= 2;       // the other way works on every card
                Close();
                return Lost;
            }
            context_->CopySubresourceRegion(shader_.Input(), 0, 0, 0, 0, tex.Get(), 0, &box);
            dup_->ReleaseFrame();
            return New;
        }
        dup_->ReleaseFrame();
        return Same;
    }

    bool Draw(const HoloLook& look) {
        if (fast_) {
            if (!ready_ && !quick_.Draw(nullptr, 0, 0, look, Lead())) { Close(); return false; }
            ready_ = false;
            ++drawn_;
            return true;
        }
        ComPtr<ID3D11Texture2D> back;
        ComPtr<ID3D11RenderTargetView> to;
        if (FAILED(chain_->GetBuffer(0, IID_PPV_ARGS(&back))) || FAILED(device_->CreateRenderTargetView(back.Get(), nullptr, &to))) { Close(); return false; }
        shader_.Draw(look, to.Get(), Lead());
        if (FAILED(chain_->Present(0, 0))) { Close(); return false; }
        ++drawn_;
        return true;
    }

    // Puts what was drawn on the screen. The slow way did that already.
    bool Show() {
        if (!fast_ || quick_.Show()) return true;
        noFast_ = true;                         // this PC says it can do it but doesn't, so use the other way from now on
        Close();
        return false;
    }

    // The graphics driver prepares its things during the first few pictures, which says nothing about the rest.
    bool Settled() const { return drawn_ > 8; }
    bool GpuTime(double& ms) { return fast_ ? quick_.GpuTime(ms) : shader_.GpuTime(ms); }
    bool Fast() const { return fast_; }

    // An empty picture, so the next aim doesn't start with what was left from this one.
    void Clear() {
        if (fast_) { quick_.Clear(); return; }
        ComPtr<ID3D11Texture2D> back;
        ComPtr<ID3D11RenderTargetView> to;
        if (!chain_ || FAILED(chain_->GetBuffer(0, IID_PPV_ARGS(&back))) || FAILED(device_->CreateRenderTargetView(back.Get(), nullptr, &to))) return;
        const float none[4] = {};
        context_->ClearRenderTargetView(to.Get(), none);
        chain_->Present(0, 0);
    }

    int Seen() { return fast_ ? quick_.Seen() : shader_.Seen(); }
    void Forget() { shader_.Forget(); quick_.Forget(); }

    void Close() {
        dup_.Reset(); target_.Reset(); visual_.Reset(); comp_.Reset(); chain_.Reset();
        shader_ = HoloShader();
        quick_.Close();
        fast_ = ready_ = false;
        if (context_) { context_->ClearState(); context_->Flush(); }
        context_.Reset(); device_.Reset();
        size_ = 0;
    }

private:
    bool Attach(IDCompositionDevice* comp, IUnknown* content, HWND window) {
        return SUCCEEDED(comp->CreateTargetForHwnd(window, TRUE, target_.ReleaseAndGetAddressOf())) && SUCCEEDED(comp->CreateVisual(visual_.ReleaseAndGetAddressOf()))
            && SUCCEEDED(visual_->SetContent(content)) && SUCCEEDED(target_->SetRoot(visual_.Get())) && SUCCEEDED(comp->Commit());
    }
    // Ours is on the screen one refresh after the picture it was made from. After a pause there is no speed to go by.
    float Lead() {
        if (gap_ > 70 || gap_ <= 0) Forget();
        return (float)std::clamp(refreshMs_ / std::max(gap_, 1.0), 0.0, 1.0);
    }
    bool Covers(const Area& a) const { return a.x >= rc_.left && a.y >= rc_.top && a.x + a.size <= rc_.right && a.y + a.size <= rc_.bottom; }
    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11DeviceContext> context_;
    ComPtr<IDXGIOutputDuplication> dup_;
    ComPtr<IDXGISwapChain1> chain_;
    ComPtr<IDCompositionDevice> comp_;
    ComPtr<IDCompositionTarget> target_;
    ComPtr<IDCompositionVisual> visual_;
    HoloShader shader_;
    HoloCompute quick_;                 // the fast way, if this Windows has it
    bool fast_ = false, ready_ = false, noFast_ = false;     // ready_: Take drew it already
    RECT rc_{};
    int size_ = 0, wrong_ = 0, drawn_ = 0, broken_ = 0;
    LONGLONG when_ = 0;
    double gap_ = 0, refreshMs_ = 7;
    const double perMs_ = [] { LARGE_INTEGER q; QueryPerformanceFrequency(&q); return 1000.0 / q.QuadPart; }();
};

HWND MakeWindow() {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = kClass;
    RegisterClassExW(&wc);
    HWND h = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP | WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                             kClass, L"", WS_POPUP, 0, 0, 8, 8, nullptr, nullptr, wc.hInstance, nullptr);
    if (h) SetLayeredWindowAttributes(h, 0, 255, LWA_ALPHA);
    return h;
}
}

void HoloRemap::Update(HWND game, const HoloLook& look, bool aimOnly) {
    {
        std::lock_guard l(lock_);
        // Not the filter, which comes and goes with the color profile.
        if (look.color != look_.color || look.rgb != look_.rgb || look.strength != look_.strength || look.thick != look_.thick || aimOnly != aimOnly_) ClearProblem();
        game_ = game;
        look_ = look;
        aimOnly_ = aimOnly;
        if (ending_ && !over_) {
            again_ = true;
            ending_ = false;
            return;
        }
    }
    if (ending_) Stop();                                    // over already, so this is quick
    if (thread_.joinable()) return;
    stop_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!stop_) return;
    state_ = Waiting;
    stats_ = {};
    cost_ = {};
    thread_ = std::thread([this] {
        for (;;) {
            Run();
            std::lock_guard l(lock_);
            if (!again_) { over_ = true; return; }
            again_ = false;
            ResetEvent(stop_);
            state_ = Waiting;
            stats_ = {};
            cost_ = {};
        }
    });
}

void HoloRemap::End() {
    if (!thread_.joinable()) return;
    std::lock_guard l(lock_);
    again_ = false;
    ending_ = true;
    SetEvent(stop_);
}

void HoloRemap::Stop() {
    End();
    if (thread_.joinable()) thread_.join();
    if (stop_) CloseHandle(stop_);
    stop_ = nullptr;
    over_ = ending_ = false;
    state_ = Off;
}

HoloRemap::Cost HoloRemap::Measured() {
    std::lock_guard l(lock_);
    Cost c = cost_;
    c.cpuAverageMs /= std::max(c.frames, 1);
    c.gpuAverageMs /= std::max(c.gpuFrames, 1);
    return c;
}

// Asks Windows to let our small jobs go before the game's big ones on the graphics card. Needs no admin rights.
static void GoFirst() {
    using Set = LONG(WINAPI*)(HANDLE, int);
    const HMODULE gdi = GetModuleHandleW(L"gdi32.dll");
    if (const auto set = gdi ? reinterpret_cast<Set>(GetProcAddress(gdi, "D3DKMTSetProcessSchedulingPriorityClass")) : nullptr) set(GetCurrentProcess(), 4);    // high
}

void HoloRemap::Run() {
    Warm();
    GoFirst();
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    HWND window = MakeWindow();
    // Without this the next picture would have our own patch in it (needs Windows 10 2004).
    if (!window || !SetWindowDisplayAffinity(window, WDA_EXCLUDEFROMCAPTURE)) {
        if (window) DestroyWindow(window);
        state_ = problem_ = OldWindows;
        return;
    }
    // Windows' own class for display work. Without it a busy game holds this thread up: 1 picture in 100 came 18 ms late, now 0.1.
    DWORD group = 0;
    const HANDLE soon = AvSetMmThreadCharacteristicsW(L"DisplayPostProcessing", &group);
    if (soon) AvSetMmThreadPriority(soon, AVRT_PRIORITY_HIGH);
    // Windows rounds a normal wait of 2 ms up to about 15. This timer keeps to it (needs Windows 10 1803).
    const HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_MODIFY_STATE | SYNCHRONIZE);
    Screen screen;
    Area last;
    bool shown = false, fresh = true;      // fresh: there is no picture since the last break yet
    HoloLook drawn;
    ULONGLONG lastSeen = 0, onTop = 0, aimed = 0;
    int failed = 0;                        // how often in a row there was no picture to get
    auto hide = [&] {
        if (shown) { screen.Clear(); ShowWindow(window, SW_HIDE); }
        shown = false;
        fresh = true;
    };
    auto rest = [&](State s, DWORD ms) { hide(); state_ = s; WaitForSingleObject(stop_, ms); };
    auto restForAim = [&] {
        LARGE_INTEGER due;
        due.QuadPart = -kAimMs * 10000;
        if (!timer || !SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE)) { rest(Waiting, (DWORD)kAimMs); return; }
        hide();
        state_ = Waiting;
        const HANDLE either[] = { stop_, timer };
        WaitForMultipleObjects(2, either, FALSE, INFINITE);
    };

    while (WaitForSingleObject(stop_, 0) != WAIT_OBJECT_0) {
        MSG m;
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
        HWND game;
        HoloLook look;
        bool aimOnly;
        {
            std::lock_guard l(lock_);
            game = game_; look = look_; aimOnly = aimOnly_;
        }
        Area a;
        if (!Patch(game, a)) { rest(Waiting, 60); continue; }
        if (!screen.Ready(a)) {
            hide();
            const State why = screen.Open(a, window, stop_);
            if (WaitForSingleObject(stop_, 0) == WAIT_OBJECT_0) break;
            // Right after the display mode changed there is no picture for a moment, that isn't worth remembering.
            failed = why == NoCapture ? failed + 1 : 0;
            if (why != NoCapture || failed > 1) problem_ = why;       // Off if it worked
            if (why != Off) { rest(why, 700); continue; }
        }
        if (!(a == last)) {
            hide();
            SetWindowPos(window, HWND_TOPMOST, a.x, a.y, a.size, a.size, SWP_NOACTIVATE);
            last = a;
        }
        // The sight takes a moment to go down after the button is let go.
        if (GetAsyncKeyState(VK_RBUTTON) & 0x8000) aimed = GetTickCount64();
        if (covered || (aimOnly && (!aimed || GetTickCount64() - aimed > 350))) { restForAim(); continue; }

        double t0 = 0;                  // when the picture was there
        const Screen::Result got = screen.Take(a, look, fresh, t0);
        if (got == Screen::Lost) { rest(Waiting, 100); continue; }
        if (got == Screen::Wrong) { problem_ = NoCapture; rest(NoCapture, 100); continue; }
        if (got == Screen::New && problem_ == NoCapture) problem_ = Off;
        // Nothing new. After a break the last picture is an old one, so wait for the next instead of showing that.
        if (got == Screen::Same && (fresh || look == drawn)) continue;
        if (!screen.Draw(look)) { rest(Waiting, 100); continue; }
        drawn = look;
        fresh = false;
        const ULONGLONG now = GetTickCount64();
        const int seen = screen.Seen();
        if (seen >= (int)(25.0 * a.size / 288)) lastSeen = now;
        // While aiming the patch is always there, so the old color doesn't flash up first. Otherwise only with a sight in view.
        const bool want = aimOnly || now - lastSeen < 250;
        if (want && !screen.Show()) { rest(Waiting, 100); continue; }
        if (want && !shown) { ShowWindow(window, SW_SHOWNOACTIVATE); shown = true; onTop = 0; }
        if (!want) { if (shown) { screen.Clear(); ShowWindow(window, SW_HIDE); } shown = false; }
        if (shown && now - onTop > 1000) { onTop = now; SetWindowPos(window, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE); }
        state_ = shown && now - lastSeen < 1000 ? On : Waiting;
        std::lock_guard l(lock_);
        const double took = Ms() - t0;
        ++stats_.pictures;
        stats_.shown += shown;
        stats_.totalMs += took;
        stats_.worstMs = std::max(stats_.worstMs, took);
        double gpu = 0;
        const bool timed = screen.GpuTime(gpu);
        if (!screen.Settled()) continue;
        cost_.fast = screen.Fast();
        ++cost_.frames;
        cost_.cpuAverageMs += took;
        cost_.cpuWorstMs = std::max(cost_.cpuWorstMs, took);
        if (timed) { ++cost_.gpuFrames; cost_.gpuAverageMs += gpu; cost_.gpuWorstMs = std::max(cost_.gpuWorstMs, gpu); }
    }
    if (soon) AvRevertMmThreadCharacteristics(soon);
    if (timer) CloseHandle(timer);
    ShowWindow(window, SW_HIDE);
    screen.Close();
    DestroyWindow(window);
}