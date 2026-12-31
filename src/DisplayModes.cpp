#define NOMINMAX
#include <windows.h>
#include "DisplayModes.h"
#include <algorithm>
#include <map>

static bool g_stretch = true;   // see SetStretch

std::wstring TargetDevice(const std::wstring& configured) {
    DISPLAY_DEVICEW dd{};
    dd.cb = sizeof(dd);
    std::wstring primary;
    for (DWORD i = 0; EnumDisplayDevicesW(nullptr, i, &dd, 0); ++i, dd.cb = sizeof(dd)) {
        if (!(dd.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP)) continue;
        if (!configured.empty() && _wcsicmp(dd.DeviceName, configured.c_str()) == 0) return dd.DeviceName;
        if (dd.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE) primary = dd.DeviceName;
    }
    return primary;
}

bool CurrentMode(const std::wstring& dev, DisplayMode& out) {
    DEVMODEW dm{};
    dm.dmSize = sizeof(dm);
    if (!EnumDisplaySettingsExW(dev.c_str(), ENUM_CURRENT_SETTINGS, &dm, 0)) return false;
    out = { (int)dm.dmPelsWidth, (int)dm.dmPelsHeight, (int)dm.dmDisplayFrequency };
    return true;
}

std::vector<DisplayMode> ListModes(const std::wstring& dev) {
    std::vector<DisplayMode> modes;
    DEVMODEW dm{};
    dm.dmSize = sizeof(dm);
    for (DWORD i = 0; EnumDisplaySettingsExW(dev.c_str(), i, &dm, 0); ++i) {
        if (dm.dmBitsPerPel != 32 || dm.dmPelsWidth < 640 || dm.dmPelsHeight < 480) continue;
        DisplayMode m{ (int)dm.dmPelsWidth, (int)dm.dmPelsHeight, (int)dm.dmDisplayFrequency };
        if (std::find(modes.begin(), modes.end(), m) == modes.end()) modes.push_back(m);
    }
    std::sort(modes.begin(), modes.end(), [](const DisplayMode& a, const DisplayMode& b) {
        if (a.w * a.h != b.w * b.h) return a.w * a.h > b.w * b.h;
        if (a.w != b.w) return a.w > b.w;
        return a.hz > b.hz;
    });
    return modes;
}

std::vector<DisplayMode> ListResolutions(const std::wstring& dev) {
    std::vector<DisplayMode> res;
    for (const auto& m : ListModes(dev)) {
        auto it = std::find_if(res.begin(), res.end(), [&](const DisplayMode& r) { return r.w == m.w && r.h == m.h; });
        if (it == res.end()) res.push_back(m);
        else it->hz = std::max(it->hz, m.hz);
    }
    return res;
}

bool FindBestMode(const std::wstring& dev, int w, int h, int hz, DisplayMode& out) {
    bool found = false;
    for (const auto& m : ListModes(dev)) {
        if (m.w != w || m.h != h) continue;
        if (hz > 0 && m.hz != hz) continue;
        if (!found || m.hz > out.hz) { out = m; found = true; }
    }
    return found;
}

// ------------------------------------------------------------ scaling ----
// Stretch uses the DEVMODE "fixed output = stretch" field: the driver then scales the lower desktop
// resolution over the panel's native timing (GPU scaling), so the whole screen is filled.

namespace {
std::map<std::wstring, DisplayMode> g_orig;   // per device: the mode before we first changed it

std::wstring Key(std::wstring dev) {
    CharUpperBuffW(dev.data(), (DWORD)dev.size());
    return dev;
}

DEVMODEW ToDevMode(const DisplayMode& m, bool stretch) {
    DEVMODEW dm{};
    dm.dmSize = sizeof(dm);
    dm.dmPelsWidth = (DWORD)m.w;
    dm.dmPelsHeight = (DWORD)m.h;
    dm.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT;
    if (m.hz > 0) { dm.dmDisplayFrequency = (DWORD)m.hz; dm.dmFields |= DM_DISPLAYFREQUENCY; }
    if (stretch) { dm.dmDisplayFixedOutput = DMDFO_STRETCH; dm.dmFields |= DM_DISPLAYFIXEDOUTPUT; }
    return dm;
}

bool SetMode(const std::wstring& dev, const DisplayMode& m, bool persist) {
    const std::wstring key = Key(dev);
    if (!g_orig.count(key)) {
        DisplayMode cur{};
        if (CurrentMode(dev, cur)) g_orig[key] = cur;
    }
    const DWORD flags = persist ? CDS_UPDATEREGISTRY : CDS_FULLSCREEN;
    DEVMODEW dm = ToDevMode(m, g_stretch);
    LONG r = ChangeDisplaySettingsExW(dev.c_str(), &dm, nullptr, flags, nullptr);
    if (r != DISP_CHANGE_SUCCESSFUL && g_stretch) {          // some drivers reject the fixed-output field
        dm = ToDevMode(m, false);
        r = ChangeDisplaySettingsExW(dev.c_str(), &dm, nullptr, flags, nullptr);
    }
    if (r == DISP_CHANGE_SUCCESSFUL && persist) g_orig.erase(key);   // this is the desktop mode now
    return r == DISP_CHANGE_SUCCESSFUL;
}
}

void SetStretch(bool on) { g_stretch = on; }

int CurrentScaling(const std::wstring& dev) {
    UINT32 np = 0, nm = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &np, &nm) != ERROR_SUCCESS) return 0;
    std::vector<DISPLAYCONFIG_PATH_INFO> paths(np);
    std::vector<DISPLAYCONFIG_MODE_INFO> modes(nm);
    if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &np, paths.data(), &nm, modes.data(), nullptr) != ERROR_SUCCESS) return 0;
    for (UINT32 i = 0; i < np; ++i) {
        DISPLAYCONFIG_SOURCE_DEVICE_NAME sn{};
        sn.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
        sn.header.size = sizeof(sn);
        sn.header.adapterId = paths[i].sourceInfo.adapterId;
        sn.header.id = paths[i].sourceInfo.id;
        if (DisplayConfigGetDeviceInfo(&sn.header) == ERROR_SUCCESS && _wcsicmp(sn.viewGdiDeviceName, dev.c_str()) == 0)
            return (int)paths[i].targetInfo.scaling;
    }
    return 0;
}

bool TestMode(const std::wstring& dev, const DisplayMode& m) {
    DEVMODEW dm = ToDevMode(m, false);
    return ChangeDisplaySettingsExW(dev.c_str(), &dm, nullptr, CDS_TEST, nullptr) == DISP_CHANGE_SUCCESSFUL;
}

bool SetModeTemporary(const std::wstring& dev, const DisplayMode& m) { return SetMode(dev, m, false); }
bool SetModePermanent(const std::wstring& dev, const DisplayMode& m) { return SetMode(dev, m, true); }

void RestoreSavedMode(const std::wstring& dev) {
    ChangeDisplaySettingsExW(dev.c_str(), nullptr, nullptr, 0, nullptr);
    // Make sure we really are back on the mode from before the change.
    auto it = g_orig.find(Key(dev));
    if (it == g_orig.end()) return;
    DisplayMode now{};
    if (CurrentMode(dev, now) && !(now == it->second)) {
        DEVMODEW dm = ToDevMode(it->second, false);
        ChangeDisplaySettingsExW(dev.c_str(), &dm, nullptr, 0, nullptr);
    }
    g_orig.erase(it);
}
namespace {
struct MonFind { const std::wstring* dev; RECT rc; bool found; };
BOOL CALLBACK MonEnum(HMONITOR m, HDC, LPRECT, LPARAM lp) {
    auto* f = reinterpret_cast<MonFind*>(lp);
    MONITORINFOEXW mi{};
    mi.cbSize = sizeof(mi);
    if (GetMonitorInfoW(m, &mi) && _wcsicmp(mi.szDevice, f->dev->c_str()) == 0) {
        f->rc = mi.rcMonitor;
        f->found = true;
        return FALSE;
    }
    return TRUE;
}
}

bool MonitorRectForDevice(const std::wstring& dev, RECT& out) {
    MonFind f{ &dev, {}, false };
    EnumDisplayMonitors(nullptr, nullptr, MonEnum, (LPARAM)&f);
    if (f.found) { out = f.rc; return true; }
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (GetMonitorInfoW(MonitorFromPoint(POINT{ 0, 0 }, MONITOR_DEFAULTTOPRIMARY), &mi)) { out = mi.rcMonitor; return true; }
    return false;
}
