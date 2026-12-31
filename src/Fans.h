#pragma once
// Fan speed control. Windows only lets administrators with a system driver (PawnIO) reach the fan
// chip, so a small separate helper does that (src\fans\FanHelper.cs) and this class talks to it over
// a private pipe. The helper gives the fans back to the BIOS when this app closes or crashes.
#include <windows.h>
#include <atomic>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

struct FanInfo {
    std::wstring id, name;
    int rpm = -1, percent = -1, min = 30;      // -1 = unknown
    bool failed = false;                       // the last attempt to set it was refused
    bool stalled = false;                      // it stopped spinning, so it is held at 100 %
};

struct FanStatus {
    enum State { Off, Installing, Starting, Running, Declined, NeedsRestart, Failed, Stopping };
    State state = Off;
    std::vector<FanInfo> fans;
    int cpu = -1, gpu = -1;                    // degrees C
    bool hot = false;                          // overheat protection has all set fans at 100 %
    bool responding = true;                    // false: Running, but no report for 5 seconds
    bool handBackFailed = false;               // a fan may still be at a fixed speed: restart the PC
    bool restartAdvised = false;               // left over from an earlier crash: restart the PC
    const wchar_t* Warning() const;            // one plain sentence about the above, or nullptr
};

class FanController {
public:
    ~FanController() { Stop(); }
    // May show Windows' administrator prompt. Fine to call while stopping: it starts again after that.
    void Start(HWND owner, void (*notify)());
    void Stop();                               // fans go back to automatic; waits for it (when the app closes)
    void StopAsync();                          // same without waiting: Stopping, then Off or Failed
    void Set(const std::wstring& id, int percent);   // -1 = automatic
    void Reapply();                            // after sleep
    FanStatus Status();

    static bool Installed();
    // Runs in an elevated copy of this exe (--install-fans): puts the helper in Program Files, where
    // only administrators can change it, and installs the driver. Returns a process exit code.
    static int Install();

private:
    void Loop(HWND owner);
    void Run(HWND owner);
    void Finish(HANDLE helper);
    void Change(FanStatus::State s);
    bool Talk(HANDLE pipe, HANDLE helper);
    void Read(const std::string& line, FanStatus& next);

    std::thread thread_;
    std::mutex mu_;
    FanStatus status_;
    std::map<std::wstring, int> wanted_, pending_;
    bool reapply_ = false;
    bool running_ = false, stopping_ = false, restart_ = false;    // thread at work, asked to stop, start again after that
    bool handBackFailed_ = false, restartAdvised_ = false;         // how the last helper ended
    std::atomic<bool> exiting_{ false };
    HANDLE stop_ = nullptr, wake_ = nullptr;
    void (*notify_)() = nullptr;
};
