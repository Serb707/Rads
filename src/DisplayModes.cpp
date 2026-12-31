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
struct Changed { DisplayMode orig, ours; };
std::map<std::wstring, Changed> g_orig;       // per device: the mode before we first changed it, and the one we set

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
    DisplayMode cur{}, want = m;
    const bool haveCur = CurrentMode(dev, cur);
    if (want.hz <= 0 && !FindBestMode(dev, m.w, m.h, 0, want)) want = m;     // otherwise the driver may pick 60 Hz
    const DWORD flags = persist ? CDS_UPDATEREGISTRY : CDS_FULLSCREEN;
    DEVMODEW dm = ToDevMode(want, g_stretch);
    LONG r = ChangeDisplaySettingsExW(dev.c_str(), &dm, nullptr, flags, nullptr);
    if (r != DISP_CHANGE_SUCCESSFUL && g_stretch) {          // some drivers reject the fixed-output field
        dm = ToDevMode(want, false);
        r = ChangeDisplaySettingsExW(dev.c_str(), &dm, nullptr, flags, nullptr);
    }
    if (r != DISP_CHANGE_SUCCESSFUL) return false;
    if (persist) g_orig.erase(key);                          // this is the desktop mode now
    else if (auto it = g_orig.find(key); it != g_orig.end()) it->second.ours = want;
    else if (haveCur) g_orig[key] = { cur, want };
    return true;
}
}

void SetStretch(bool on) { g_stretch = on; }

static bool FindPath(const std::wstring& dev, DISPLAYCONFIG_PATH_INFO& out) {
    UINT32 np = 0, nm = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &np, &nm) != ERROR_SUCCESS) return false;
    std::vector<DISPLAYCONFIG_PATH_INFO> paths(np);
    std::vector<DISPLAYCONFIG_MODE_INFO> modes(nm);
    if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &np, paths.data(), &nm, modes.data(), nullptr) != ERROR_SUCCESS) return false;
    for (UINT32 i = 0; i < np; ++i) {
        DISPLAYCONFIG_SOURCE_DEVICE_NAME sn{};
        sn.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
        sn.header.size = sizeof(sn);
        sn.header.adapterId = paths[i].sourceInfo.adapterId;
        sn.header.id = paths[i].sourceInfo.id;
        if (DisplayConfigGetDeviceInfo(&sn.header) == ERROR_SUCCESS && _wcsicmp(sn.viewGdiDeviceName, dev.c_str()) == 0) {
            out = paths[i];
            return true;
        }
    }
    return false;
}

int CurrentScaling(const std::wstring& dev) {
    DISPLAYCONFIG_PATH_INFO p{};
    return FindPath(dev, p) ? (int)p.targetInfo.scaling : 0;
}

bool IsHdrOn(const std::wstring& dev) {
    DISPLAYCONFIG_PATH_INFO p{};
    if (!FindPath(dev, p)) return false;
    DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO_2 now{};           // Windows 11 24H2: tells HDR from wide color
    now.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO_2;
    now.header.size = sizeof(now);
    now.header.adapterId = p.targetInfo.adapterId;
    now.header.id = p.targetInfo.id;
    if (DisplayConfigGetDeviceInfo(&now.header) == ERROR_SUCCESS) return now.activeColorMode == DISPLAYCONFIG_ADVANCED_COLOR_MODE_HDR;
    DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO old{};
    old.header = now.header;
    old.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO;
    old.header.size = sizeof(old);
    return DisplayConfigGetDeviceInfo(&old.header) == ERROR_SUCCESS && old.advancedColorEnabled && !old.wideColorEnforced;
}

std::wstring MonitorId(const std::wstring& dev) {
    DISPLAY_DEVICEW md{};
    md.cb = sizeof(md);
    for (DWORD i = 0; EnumDisplayDevicesW(dev.c_str(), i, &md, EDD_GET_DEVICE_INTERFACE_NAME); ++i, md.cb = sizeof(md))
        if ((md.StateFlags & DISPLAY_DEVICE_ACTIVE) && md.DeviceID[0]) return Key(md.DeviceID);
    return Key(dev);
}

bool TestMode(const std::wstring& dev, const DisplayMode& m) {
    DEVMODEW dm = ToDevMode(m, false);
    return ChangeDisplaySettingsExW(dev.c_str(), &dm, nullptr, CDS_TEST, nullptr) == DISP_CHANGE_SUCCESSFUL;
}

bool SetModeTemporary(const std::wstring& dev, const DisplayMode& m) { return SetMode(dev, m, false); }
bool SetModePermanent(const std::wstring& dev, const DisplayMode& m) { return SetMode(dev, m, true); }

bool RestoreSavedMode(const std::wstring& dev) {
    bool ok = ChangeDisplaySettingsExW(dev.c_str(), nullptr, nullptr, 0, nullptr) == DISP_CHANGE_SUCCESSFUL;
    // Make sure we really are back on the mode from before the change.
    auto it = g_orig.find(Key(dev));
    if (it == g_orig.end()) return ok;
    DisplayMode now{};
    if (!CurrentMode(dev, now)) return false;
    if (!(now == it->second.orig)) {
        DEVMODEW dm = ToDevMode(it->second.orig, false);
        ok = ChangeDisplaySettingsExW(dev.c_str(), &dm, nullptr, 0, nullptr) == DISP_CHANGE_SUCCESSFUL;
    } else {
        ok = true;
    }
    if (ok) g_orig.erase(it);
    return ok;
}

std::vector<std::wstring> SaveOriginalModes() {
    std::vector<std::wstring> out;
    for (const auto& [dev, c] : g_orig) {
        std::wstring s = dev;
        for (int v : { c.orig.w, c.orig.h, c.orig.hz, c.ours.w, c.ours.h, c.ours.hz }) s += L"|" + std::to_wstring(v);
        out.push_back(std::move(s));
    }
    return out;
}

int RecoverModes(const std::vector<std::wstring>& saved) {
    int done = 0;
    for (const auto& s : saved) {
        const size_t bar = s.find(L'|');
        Changed c{};
        if (bar == std::wstring::npos || swscanf_s(s.c_str() + bar, L"|%d|%d|%d|%d|%d|%d", &c.orig.w, &c.orig.h, &c.orig.hz,
                                                   &c.ours.w, &c.ours.h, &c.ours.hz) != 6 || c.orig.w < 640 || c.orig.h < 480) continue;
        const std::wstring dev = s.substr(0, bar);
        DisplayMode now{};
        if (!CurrentMode(dev, now) || !(now == c.ours) || now == c.orig) continue;    // Windows or the user already changed it
        g_orig[Key(dev)] = c;
        if (RestoreSavedMode(dev)) ++done;
    }
    return done;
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
