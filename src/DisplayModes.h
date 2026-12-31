#pragma once
#include <windows.h>
#include <string>
#include <vector>

struct DisplayMode {
    int w = 0, h = 0, hz = 0;
    bool operator==(const DisplayMode&) const = default;
};

// All functions use Windows' own display-mode API (ChangeDisplaySettingsEx). Nothing touches games.
std::wstring TargetDevice(const std::wstring& configured);         // configured device, else the primary display
bool CurrentMode(const std::wstring& dev, DisplayMode& out);
std::vector<DisplayMode> ListModes(const std::wstring& dev);        // unique, largest first
std::vector<DisplayMode> ListResolutions(const std::wstring& dev);  // unique w x h (hz = highest), largest first
bool FindBestMode(const std::wstring& dev, int w, int h, int hz, DisplayMode& out);  // hz 0 = highest
bool TestMode(const std::wstring& dev, const DisplayMode& m);
bool SetModeTemporary(const std::wstring& dev, const DisplayMode& m);   // not saved; Windows restores it later
bool SetModePermanent(const std::wstring& dev, const DisplayMode& m);   // saved as the desktop mode
bool RestoreSavedMode(const std::wstring& dev);                         // back to the saved desktop mode; false = try again

// Crash recovery: one line per display that is on a mode we set temporarily ("device|w|h|hz|w|h|hz": original, ours).
std::vector<std::wstring> SaveOriginalModes();
// Puts those displays back, but only where our mode is still on. Returns how many were put back.
int RecoverModes(const std::vector<std::wstring>& saved);

std::wstring MonitorId(const std::wstring& dev);    // the monitor's own path, stays the same when Windows renumbers displays
bool IsHdrOn(const std::wstring& dev);

// Stretch: when on, modes set by SetModeTemporary / SetModePermanent ask the driver for stretched
// output (GPU scaling), so a lower resolution fills the whole panel with no black bars.
void SetStretch(bool on);
// Scaling of the display right now: 1 identity, 2 centered, 3 stretched, 4 aspect-ratio, 0 unknown.
int CurrentScaling(const std::wstring& dev);
bool MonitorRectForDevice(const std::wstring& dev, RECT& out);
