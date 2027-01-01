#pragma once
#include <windows.h>
#include <atomic>
#include <mutex>
#include <thread>
#include "HoloShader.h"

// Changes the color of Rust's holosight and nothing else. A thread takes the finished picture of the middle of the
// screen from Windows, remaps the reticle's color on the graphics card (HoloCompute, or HoloShader on older PCs) and shows the result in a
// click-through window at the same spot. Because the whole round patch is redrawn, the old color can't show next to the
// new one when the sight moves. Nothing is injected into, read from or sent to the game.
class HoloRemap {
public:
    enum State { Off, Waiting, On, NoCapture, Hdr, OldWindows, Rotated };       // the last four: it can't run, and why
    struct Stats { int pictures = 0, shown = 0; double worstMs = 0, totalMs = 0; };     // from picture to finished patch, for tests
    // What one drawn picture costs, since the last start. 0 frames: nothing measured yet. The graphics card is asked every fourth picture.
    struct Cost { bool fast = false; int frames = 0, gpuFrames = 0; double cpuAverageMs = 0, cpuWorstMs = 0, gpuAverageMs = 0, gpuWorstMs = 0; };

    ~HoloRemap() { Stop(); }
    // Gets the slow part of the first start done in the background. Returns at once.
    static void Warm() { HoloShader::Warm(); }
    // Starts it or changes its settings. aimOnly: only while the right mouse button is down.
    void Update(HWND game, const HoloLook& look, bool aimOnly);
    void Stop();                       // waits until it is over, which can take a second
    void End();                        // the same without waiting, so the window that calls it keeps reacting. Update() starts it again at any time.
    State Now() const { return ending_ ? Off : (State)state_.load(); }
    // The last reason it couldn't run, or Off. Stays after Stop(), so it can still be read when the game isn't in front
    // anymore. Goes away once it runs again or its settings change.
    State Problem() const { return (State)problem_.load(); }
    void ClearProblem() { if (problem_ != OldWindows) problem_ = Off; }
    Cost Measured();
    std::atomic<bool> covered = false; // something of ours lies over the middle, so the holo takes a break
    Stats Timing() { std::lock_guard l(lock_); return stats_; }

private:
    void Run();
    std::thread thread_;
    HANDLE stop_ = nullptr;
    std::atomic<int> state_{ Off }, problem_{ Off };
    std::atomic<bool> ending_ = false;
    std::mutex lock_;                  // for everything below
    bool again_ = false, over_ = false;        // again_: wanted again before it was over
    HWND game_ = nullptr;
    HoloLook look_;
    bool aimOnly_ = true;
    Stats stats_;
    Cost cost_;                        // the averages are sums in here
};