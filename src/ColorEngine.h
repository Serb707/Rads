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
    void Shutdown();                         // restore everything to how it was at startup
    void Detach();                           // exit but leave gamma ramp and driver vibrance applied
    void RefreshMonitors();
    std::vector<std::pair<std::wstring, std::wstring>> Monitors() const;   // device, friendly name

    Result Apply(const ColorSettings& s, const std::wstring& monitor);
    void Restore();
    // Turns one saturated color into another on the whole screen and leaves grays alone (Rust's holosight, see HoloMatrix).
    // color: 0 red, 1 green, 2 cyan, 3 blue, -1 off. target: 0 black, 1 white, 2 pink, 3 yellow, 4 red, 5 blue,
    // 6 cyan, 7 green. strength 0..100.
    bool SetHolo(int color, int target, int strength);
    void FilterMatrix(float (&m)[3][3]) const;       // the color filter that is on now without SetHolo, out = m * in
    void Reassert();                         // re-apply gamma if a game or Windows reset it
    void Invalidate();
    void ResetToLinear();                    // treat "original" ramps as linear (repairs a bad startup state)
    std::wstring VibranceBackendName() const { return hw_.BackendName(); }

private:
    struct Mon {
        std::wstring device, friendly;
        unsigned short orig[3][256];
        unsigned short desired[3][256];
        bool custom = false;
    };
    bool SetFilter(double saturation, int hueDeg);
    double sat_ = 1.0;
    int hue_ = 0, holo_ = -1, holoTarget_ = 0, holoStrength_ = 0;

    HardwareVibrance hw_;
    std::vector<Mon> mons_;
    bool magInit_ = false;
    bool assumeLinear_ = false;
};
