#pragma once
#include <windows.h>
#include <atomic>
#include <memory>
#include <string>
#include <thread>
#include "Profiles.h"

namespace Gdiplus { class Graphics; }

// Counts the frames of whichever program is in front, with any graphics card. Windows itself reports every finished
// frame (event tracing, what Intel's PresentMon uses), so nothing is injected into a game or read from it.
// Windows only lets administrators and members of "Performance Log Users" listen. Otherwise an elevated copy of this
// exe ("--fps <pid>") does the listening while the app runs.
struct FpsShared {
    volatile LONG stop, ready;            // ready: 1 listening, 2 failed
    volatile DWORD target;                // the program to count
    volatile float fps, low;              // now, and the slowest 1% of the last 10 seconds; 0 = no frames
};

class FpsMeter {
public:
    enum State { Off, Starting, Running, Denied, Failed };
    ~FpsMeter() { Stop(); }
    void Start(HWND owner, bool ask);                 // ask: may show Windows' permission prompt
    void Stop();
    State Now() const { return (State)state_.load(); }
    bool Elevated() const { return elevated_; }       // a permission prompt was needed
    void Watch(DWORD pid) { if (shared_) shared_->target = pid; }
    float Fps() const { return shared_ ? shared_->fps : 0; }
    float Low() const { return shared_ ? shared_->low : 0; }

private:
    void Run(HWND owner, bool ask);
    std::thread thread_;
    HANDLE stop_ = nullptr, map_ = nullptr;
    FpsShared* shared_ = nullptr;
    std::atomic<int> state_{ Off };
    std::atomic<bool> elevated_{ false };
};

int FpsHelper(const std::wstring& args);          // the elevated copy
int FpsAllow(const std::wstring& args);           // elevated: adds the user of process <pid> to "Performance Log Users"

// The number itself: size is the height of the digits' font in pixels.
SIZE DrawFps(Gdiplus::Graphics& gr, float x, float y, const FpsSettings& s, int fps, int low);

class FpsOverlay {
public:
    ~FpsOverlay() { if (hwnd_) DestroyWindow(hwnd_); }
    void Show(const FpsSettings& s, const RECT& area, int fps, int low);
    void Hide() { if (hwnd_ && shown_) ShowWindow(hwnd_, SW_HIDE); shown_ = false; }
    bool Visible() const { return shown_; }

private:
    HWND hwnd_ = nullptr;
    bool shown_ = false;
    FpsSettings last_;
    RECT area_{};
    int fps_ = -1, low_ = -1;
};
