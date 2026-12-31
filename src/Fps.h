#pragma once
#include <windows.h>
#include <atomic>
#include <memory>
#include <string>
#include <thread>
#include <vector>
#include "Profiles.h"

namespace Gdiplus { class Graphics; }

// Counts the frames of whichever program is in front, with any graphics card. Windows itself reports every finished
// frame (event tracing, what Intel's PresentMon uses), so nothing is injected into a game or read from it.
// Windows only lets administrators and members of "Performance Log Users" listen. Otherwise an elevated copy of this
// exe ("--fps <pid> <number>") does the listening while the app runs.
struct FpsShared {
    volatile LONG stop, ready;            // ready: 1 listening, 2 failed
    volatile DWORD target;                // the program to count
    volatile float fps, low;              // now, and the slowest 1% of the last 10 seconds; 0 = no frames
    static constexpr int kTimes = 256;
    volatile LONG count;                  // frame times written so far; number i is in ms[i % kTimes]
    volatile float ms[kTimes];
};

class FpsMeter {
public:
    enum State { Off, Starting, Running, Denied, Failed };
    ~FpsMeter() { Stop(); }
    void Start(HWND owner, bool ask);                 // ask: may show Windows' permission prompt
    void Stop();                                      // waits until it's closed (up to 3 s), for when the app exits
    void StopAsync();                                 // closes in the background; Start may follow at once
    State Now() const;
    bool Elevated() const;                            // a permission prompt was needed
    void Watch(DWORD pid);
    float Fps() const;
    float Low() const;
    std::vector<float> Times(int most = 240) const;   // the latest frame times in ms, oldest first

private:
    struct Session;
    std::shared_ptr<Session> now_;                    // shared with its thread
    std::thread thread_;                              // the latest one; it waits for the one before
};

// Ends listening sessions a crashed copy left behind. Call it once at launch, after checking that no other copy runs.
void FpsCleanUp();

int FpsHelper(const std::wstring& args);          // the elevated copy
int FpsAllow(const std::wstring& args);           // elevated: adds the user of process <pid> to "Performance Log Users"

// The number itself: size is the height of the digits' font in pixels. times: also a thin line of these frame times.
SIZE DrawFps(Gdiplus::Graphics& gr, float x, float y, const FpsSettings& s, int fps, int low, const std::vector<float>* times = nullptr);

class FpsOverlay {
public:
    ~FpsOverlay() { if (hwnd_) DestroyWindow(hwnd_); }
    void Show(const FpsSettings& s, const RECT& area, int fps, int low, const std::vector<float>* times = nullptr);   // area: see PhysicalPixels
    void Hide() { if (hwnd_ && shown_) ShowWindow(hwnd_, SW_HIDE); shown_ = false; }
    bool Visible() const { return shown_; }

private:
    HWND hwnd_ = nullptr;
    bool shown_ = false;
    FpsSettings last_;
    RECT area_{};
    POINT pos_{};
    bool graph_ = false;
    int fps_ = -1, low_ = -1;
};
