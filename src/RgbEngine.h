#pragma once
// The bundled lighting engine: an unmodified OpenRGB 1.1, stripped to what its server needs.
// It is stored inside our exe, unpacked once to %LOCALAPPDATA%\SerbiaWare\RGB, and runs without a
// window. Windows ends it together with this app, even after a crash.
#include <windows.h>
#include <atomic>
#include <string>
#include <thread>

class RgbEngine {
public:
    enum State { Idle, Starting, Running, Failed };

    ~RgbEngine() { Stop(); }
    void Start();               // returns at once; unpacking and launching happen on a thread
    void Stop();
    State Poll();               // current state; notices when the engine has died
    DWORD Pid() const { return pid_; }

private:
    void Run();
    std::thread thread_;
    std::atomic<int> state_{ Idle };
    std::atomic<DWORD> pid_{ 0 };
    HANDLE job_ = nullptr, process_ = nullptr;
    ULONGLONG startedAt_ = 0;
    std::wstring dir_;
};
