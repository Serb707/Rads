#pragma once
// PC lighting control through OpenRGB's local SDK server (127.0.0.1:6742).
// All network work happens on one worker thread; the UI only calls Set() and Status().
#include "Profiles.h"
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

struct RgbHeaderInfo {         // a zone whose LED count the user sets: fans and strips on ARGB headers
    int zone = 0;
    std::wstring name;
    int leds = 0, max = 0;
};

struct RgbDeviceInfo {
    std::wstring name;
    int leds = 0;
    std::vector<RgbHeaderInfo> headers;
    bool animated = false;     // true: we stream colors; false: the device's built-in effects are used
};

struct RgbStatus {
    bool connected = false;
    bool tried = false;        // at least one connection attempt has finished
    std::vector<RgbDeviceInfo> devices;
};

class RgbController {
public:
    ~RgbController() { Stop(); }
    // notify is called on the worker thread whenever Status() changed.
    void Start(void (*notify)());
    void Stop();
    // active: lights should follow s. watch: connect even when inactive (the RGB tab is open).
    void Set(const RgbSettings& s, bool active, bool watch);
    // Sends everything again after a delay (devices forget their colors during sleep).
    void ReapplySoon();
    RgbStatus Status();

private:
    void Run();
    std::thread thread_;
    std::mutex mu_;
    std::condition_variable cv_;
    void (*notify_)() = nullptr;
    bool stop_ = false, active_ = false, watch_ = false, dirty_ = false, reapply_ = false;
    RgbSettings settings_;
    RgbStatus status_;
};
