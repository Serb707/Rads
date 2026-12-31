#pragma once
#include <windows.h>
#include <atomic>
#include <mutex>
#include <thread>
#include "HoloShader.h"

// Changes the color of Rust's holosight and nothing else. A thread takes the finished picture of the middle of the
// screen from Windows, remaps the reticle's color on the graphics card (see HoloShader) and shows the result in a
// click-through window at the same spot. Because the whole round patch is redrawn, the old color can't show next to the
// new one when the sight moves. Nothing is injected into, read from or sent to the game.
class HoloRemap {
public:
    enum State { Off, Waiting, On, NoCapture, Hdr, OldWindows };       // the last three: it can't run, and why
    struct Stats { int pictures = 0, shown = 0; double worstMs = 0, totalMs = 0; };     // from picture to finished patch, for tests

    ~HoloRemap() { Stop(); }
    // Starts it or changes its settings. aimOnly: only while the right mouse button is down.
    void Update(HWND game, const HoloLook& look, bool aimOnly);
    void Stop();
    State Now() const { return (State)state_.load(); }
    Stats Timing() { std::lock_guard l(lock_); return stats_; }

private:
    void Run();
    std::thread thread_;
    HANDLE stop_ = nullptr;
    std::atomic<int> state_{ Off };
    std::mutex lock_;                  // for the four below
    HWND game_ = nullptr;
    HoloLook look_;
    bool aimOnly_ = true;
    Stats stats_;
};