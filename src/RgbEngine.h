#pragma once
// The bundled lighting engine: an unmodified OpenRGB 1.1, stripped to what its server needs.
// It is stored inside our exe, unpacked once to %LOCALAPPDATA%\SerbiaWare\RGB (to Program Files when
// this app runs as administrator, so that other programs cannot swap it), and runs without a window. Windows ends it together with this app, even after a crash.
#include <windows.h>
#include <atomic>
#include <mutex>
#include <string>
#include <thread>

class RgbEngine {
public:
    enum State { Idle, Starting, Running, Failed, Stopping };

    ~RgbEngine() { Stop(); }
    void Start();               // returns at once; unpacking and launching happen on a thread
    void Stop();                // waits until it is gone (when the app closes)
    void StopAsync();           // same without waiting; Start() may be called right after it
    State Poll();               // current state; notices when the engine has died
    DWORD Pid() const { return pid_; }

private:
    void Next(State now, bool run);
    void Run(unsigned turn);
    void Kill();
    bool Report(unsigned turn, State s);
    std::thread thread_;        // the last step asked for; it first waits for the one before it
    std::mutex mu_;
    std::atomic<unsigned> turn_{ 0 };           // steps that are no longer the newest report nothing
    std::atomic<int> state_{ Idle };
    std::atomic<DWORD> pid_{ 0 };
    HANDLE job_ = nullptr, process_ = nullptr;
    ULONGLONG startedAt_ = 0;
    std::wstring dir_;
};
