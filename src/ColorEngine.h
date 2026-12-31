#pragma once
#include <string>
#include <utility>
#include <vector>
#include "Profiles.h"
#include "Vibrance.h"

// Applies a ColorSettings to the screen using three layers:
//   1. GPU gamma ramp per display  -> brightness, contrast, gamma, shadows, temperature, RGB gains
//   2. GPU driver                  -> digital vibrance (NVIDIA / AMD)
//   3. Windows color matrix        -> saturation, hue (and vibrance when no driver API exists)
class ColorEngine {
public:
    struct Result { bool gammaOk = true; bool filterOk = true; };

    void Init(bool assumeDefaults = false);  // true: last run left colors applied, so originals = defaults
    // The displays we changed and how they were before, one line each. Save it whenever it changes and before Detach();
    // load it before Init(true). Returns false (and Init falls back to plain defaults) when there is nothing usable.
    std::vector<std::wstring> SaveOriginals() const;
    bool LoadOriginals(const std::vector<std::wstring>& saved);
    void Shutdown();                         // restore everything we changed
    void Detach();                           // exit but leave gamma ramp and driver vibrance applied
    void RefreshMonitors();                  // after WM_DISPLAYCHANGE
    void RefreshHardware();                  // after sleep: also finds the driver's displays again
    std::vector<std::pair<std::wstring, std::wstring>> Monitors() const;   // device, friendly name

    Result Apply(const ColorSettings& s, const std::wstring& monitor);
    void Restore();
    // Turns one saturated color into another on the whole screen and leaves grays alone (Rust's holosight, see HoloMatrix).
    // color: 0 red, 1 green, 2 cyan, 3 blue, -1 off. target: 0 black, 1 white, 2 pink, 3 yellow, 4 red, 5 blue,
    // 6 cyan, 7 green. strength 0..100.
    bool SetHolo(int color, int target, int strength);
    void FilterMatrix(float (&m)[3][3]) const;       // the color filter that is on now without SetHolo, out = m * in
    void Reassert();                         // re-apply gamma if a game or Windows reset it, and retry what the driver refused
    void Invalidate();
    void ResetToLinear();                    // treat "original" ramps as linear (repairs a bad startup state)
    bool VibranceMatches(const std::wstring& monitor) const { return hw_.Matches(monitor); }   // false: only the software filter works there
    std::wstring VibranceBackendName() const { return hw_.BackendName(); }

private:
    struct Mon {
        std::wstring device, friendly, id;   // id: MonitorId
        unsigned short orig[3][256];
        unsigned short desired[3][256];
        unsigned short back[3][256];     // what the driver made of desired
        bool custom = false;
        bool touched = false;            // our ramp may be on it, so orig has to be put back
        bool sent = false;               // desired was handed to the driver
        bool rejected = false;           // and refused
        bool hasBack = false;
    };
    struct Saved { std::wstring id; unsigned short orig[3][256]; };    // changed by us, but unplugged now
    bool ScanMonitors();                 // true when displays came, went or were renumbered
    bool Write(Mon& m, const unsigned short ramp[3][256]);
    void RestoreMon(Mon& m);
    bool SetFilter(double saturation, int hueDeg);
    double sat_ = 1.0;
    int hue_ = 0, holo_ = -1, holoTarget_ = 0, holoStrength_ = 0;

    HardwareVibrance hw_;
    std::vector<Mon> mons_;
    bool magInit_ = false;
    bool assumeLinear_ = false;
    bool loaded_ = false;
    std::vector<Saved> saved_;

    bool active_ = false;                // Apply was called after the last Restore
    int level_ = 50;
    double baseSat_ = 1.0;
    std::wstring hwMonitor_;
    unsigned long long retryAt_ = 0, retryWait_ = 2000;
};
