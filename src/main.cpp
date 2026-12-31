// Rads - display color tuning, crosshair overlay, per-game configs and resolutions.
// The window is custom drawn with GDI+ (dark theme, tabs, cards, custom controls).
// Nothing here injects into or reads from game processes: the app only looks at which program is
// in front, and uses ordinary Windows APIs (gamma ramp, color filter, display modes, topmost windows, Windows' frame events).
#define NOMINMAX
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <commdlg.h>
#include <mmsystem.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <tlhelp32.h>
#include <algorithm>
#include <cmath>
#include <cwchar>
#include <functional>
#include <iterator>
#include <memory>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>
namespace Gdiplus { using std::min; using std::max; }
#include <gdiplus.h>
#include "Themes.h"

#include "ColorEngine.h"
#include "DisplayModes.h"
#include "Overlay.h"
#include "Profiles.h"
#include "Elevate.h"
#include "Fans.h"
#include "Tweaks.h"
#include "Rgb.h"
#include "RgbEngine.h"
#include "Bass.h"
#include "Fps.h"
#include "Holo.h"
#include "Meter.h"
#include "RustGfx.h"

#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "comdlg32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "gdiplus.lib")
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "winmm.lib")
#pragma comment(linker, "\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

namespace gp = Gdiplus;

namespace {

const wchar_t* const kAppName  = L"Rads";
const wchar_t* const kClass    = L"SerbiaWareVibranceWnd";
const wchar_t* const kRunKey   = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
const wchar_t* const kRunValue = L"Rads";
const wchar_t* const kOldRunValue = L"SerbiaWareVibrance";      // the app's name before Rads

// ----------------------------------------------------------- constants ----

constexpr float kW = 886, kH = 680;           // client size in DIPs
constexpr float kTop = 20;                    // our own title bar, above y = 0
constexpr float kSide = 100;                  // the side menu's part of the window
constexpr float kX0 = 112, kX1 = 866;         // main content left / right
constexpr float kCW = (kX1 - kX0 - 16) / 2;   // card width in two-column layouts
constexpr float kLX = kX0, kRX = kX0 + kCW + 16;

enum Page { P_HOME, P_COLOR, P_CROSS, P_FPS, P_GAMES, P_RES, P_RGB, P_RUST, P_BASS, P_OPTIMIZE, P_SETTINGS, P_COUNT };

enum : int {
    IDC_NAME = 130, IDC_RESW, IDC_RESH, IDC_RESHZ,
    IDM_EXIT = 1000, IDM_TRAY_OPEN, IDM_TRAY_ENABLED, IDM_AUTOSWITCH, IDM_CROSSHAIR, IDM_FPS,
    IDM_TRAY_PROFILE0 = 1100,
};
enum : UINT { WM_APP_TRAY = WM_APP + 1, WM_APP_FG, WM_APP_SHOW, WM_APP_RGB, WM_APP_FANS, WM_APP_JOB, WM_APP_EDITS };
enum : UINT_PTR { TIMER_SAVE = 1, TIMER_KEEPALIVE, TIMER_POLL, TIMER_ANIM, TIMER_RES, TIMER_FPS, TIMER_AIM };
enum : int { HK_TOGGLE = 1, HK_CROSS = 2, HK_FPS = 3, HK_PROFILE1 = 11 };

// The colors of the current theme, see Themes.h
namespace pal {
gp::Color bg, side, card, cardLine, item, itemHot, over, sel, track, toggle, tick;
gp::Color text, soft, muted, faint, accentA, accentB, accentText, onAccent, on, warn, danger;
void Use(const Palette& p) {
    bg = p.bg; side = p.side; card = p.card; cardLine = p.cardLine; item = p.item; itemHot = p.itemHot; over = p.over; sel = p.sel;
    track = p.track; toggle = p.toggle; tick = p.tick; text = p.text; soft = p.soft; muted = p.muted; faint = p.faint;
    accentA = p.accentA; accentB = p.accentB; accentText = p.accentText; onAccent = p.onAccent; on = p.on; warn = p.warn; danger = p.danger;
}
}

struct Anim { float from = 0, to = 0; double start = 0; unsigned frame = 0; };
struct Veil { gp::RectF r; float alpha; };
struct Hit {
    gp::RectF r;
    std::function<void()> click, rclick;
    int slider = -1;
    const wchar_t* tip = nullptr;
};

struct SliderReg { int* v; int min, max, def; float x0, x1; int kind; float y = 0; int step = 1; };   // kind: see SliderChangedKind; y: the middle of a dial (x0 = x1 then)

struct Globals {
    HINSTANCE inst{};
    HWND hwnd{}, name{}, resEdit[3]{};
    UINT dpi = 96;
    float sc = 1.0f;
    ULONG_PTR gdipToken = 0;
    std::unique_ptr<gp::Font> fTitle, fBrand, fSmall, fBody, fLabel, fValue, fSection, fItem, fSeg, fBig,
                              fPower, fIcon, fIconSm, fIconBig, fCard, fNav, fHuge;
    HFONT nameFont{}, fieldFont{};
    HBRUSH bgBrush{}, fieldBrush{};

    AppConfig cfg;
    ColorEngine engine;
    CrosshairOverlay overlay;
    FpsMeter fps;
    FpsOverlay fpsOverlay;
    int fpsShown = 0;                                 // the state the FPS page shows
    bool rustTab = false;                             // Rust page: false = Holosight, true = Graphics
    bool gfxFound = false, gfxRunning = false;        // see RefreshGfx
    RustGraphicsNow gfxNow;
    ULONGLONG gfxChecked = 0;
    RgbController rgb;
    RgbStatus rgbStatus;
    RgbEngine rgbEngine;            // bundled, hidden
    int rgbStarts = 0;              // start attempts, so a broken engine is not restarted forever
    bool rgbForeign = false;        // the user's own OpenRGB is open
    int rgbScroll = 0;
    std::wstring rgbConflict;       // other RGB software that is running
    ULONGLONG rgbChecked = 0;
    FanController fans;
    FanStatus fanStatus;
    bool fanTab = false;            // Hardware page: false = Lighting, true = Fans
    int fanScroll = 0;
    std::wstring fanRefused;        // a fan that did not accept a speed
    std::vector<TweakInfo> tweaks;  // Optimize page
    SoundOutput output;                               // Sound page: the output Windows plays on, see RefreshBass
    SoundSettings sound;                              // and how it is set
    bool bassLocked = false;                          // Equalizer APO's folder needs an administrator
    bool colorMore = false;                           // Color page: the fine tuning is open
    ULONGLONG bassChecked = 0, bassApplied = 0;
    DWORD fgPid = 0;
    HWND fgWnd = nullptr;                             // the window fgExe belongs to
    HoloRemap holo;
    int holoShown = 0;                                // the state the Rust page shows
    bool holoFailed = false;                          // Windows refused the color filter
    std::wstring windhawkExe;      // empty: not installed
    int optTab = 0;
    ULONGLONG optChecked = 0;
    std::wstring job, jobResult;    // what runs in the background, and how the last one ended
    bool suppress = false;
    Page page = P_HOME;

    std::vector<Hit> hits;
    std::vector<SliderReg> sliders;
    int hotId = -1;
    int dragSlider = -1;
    bool trackingMouse = false;
    int profScroll = 0, gameScroll = 0;

    // look and motion
    Theme theme = kThemes[0];
    bool motion = true;             // animations are on
    double now = 0;                 // time of the frame being drawn, ms
    unsigned frame = 0;
    bool animating = false;         // something in the last frame is still moving
    UINT animTimer = 0;
    bool powerOnly = false;         // the next frame is just the breathing Power button
    int powerId = -1;
    std::unordered_map<uint64_t, Anim> anims;
    double introStart = 0, pageStart = 0, revealStart = 0, rippleStart = -1e9;
    bool keepTitle = false, editsPending = false;
    std::unique_ptr<gp::Bitmap> rustLogo;   // from the installed game, see RustLogo
    bool rustLogoTried = false;
    // the light around the mouse, see DrawMouseLight; its place is in pixels
    bool lightOn = false;
    float lightLevel = 0;
    double lightAt = 0;
    POINT light{};
    HDC lightDC{};
    HBITMAP lightBmp{};
    int lightSize = 0;
    unsigned lightColor = 0;
    float rippleX = 0, rippleY = 0;
    int blockIndex = 0, setTab = 0;
    std::vector<Veil> veils;
    std::unique_ptr<gp::Matrix> base;
    gp::RectF hitClip;
    POINT revealAt{};
    HDC back{}, bg{}, snap{};       // the frame, the empty background, the old look while a theme spreads
    HBITMAP backBmp{}, bgBmp{}, snapBmp{};
    int backW = 0, backH = 0;
    bool bgDirty = true;

    // welcome screen: a blurred, darkened copy of the page behind it
    HDC blurDC{}, blurBig{}, veilDC{};
    HBITMAP blurBmp{}, blurBigBmp{}, veilBmp{};
    void* veilBits = nullptr;
    int blurW = 0, blurH = 0, blurBigW = 0, blurBigH = 0;
    HDC sharpDC{}, haloDC{};        // the page as it is, and the glow around the meter
    HBITMAP sharpBmp{}, haloBmp{};
    int haloSize = 0;
    double introCached = 0;         // the opening (its introStart) these pictures belong to

    // power animation
    ULONGLONG animStart = 0;
    bool animOn = true;

    // resolution page
    DisplayMode selRes{};
    std::wstring resNotice;
    bool resNoticeBad = false;
    struct { bool active = false; std::wstring dev; DisplayMode mode{}; ULONGLONG deadline = 0; } pending;
    bool gameResActive = false;
    std::wstring gameResDev;

    std::wstring fgExe, lastExternalExe, overrideExe;
    int overrideProfile = -1;

    int appliedProfile = -2;
    ColorSettings appliedSettings;
    std::wstring appliedMonitor;
    std::wstring message;

    NOTIFYICONDATAW nid{};
    HICON iconBig{}, iconSmall{};
    UINT wmTaskbarCreated = 0;
    HWINEVENTHOOK hook{};
    std::vector<std::pair<std::wstring, std::wstring>> running;
    bool startup = false;           // starts with Windows
    bool trayHintShown = false;
    bool startHidden = false;
} g;

// ------------------------------------------------------------- helpers ----

int S(float v) { return (int)std::lround(v * g.sc); }

std::wstring Lower(std::wstring s) {
    CharLowerBuffW(s.data(), (DWORD)s.size());
    return s;
}

std::wstring FileNameOf(const std::wstring& p) {
    size_t k = p.find_last_of(L"\\/");
    return k == std::wstring::npos ? p : p.substr(k + 1);
}

std::wstring ExeOfWindow(HWND h, DWORD* pidOut = nullptr) {
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (pidOut) *pidOut = pid;
    if (!pid) return {};
    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!p) return {};
    wchar_t buf[MAX_PATH * 2];
    DWORD n = (DWORD)std::size(buf);
    std::wstring r;
    if (QueryFullProcessImageNameW(p, 0, buf, &n)) r = Lower(FileNameOf(buf));
    CloseHandle(p);
    return r;
}

std::wstring WindowText(HWND h) {
    int n = GetWindowTextLengthW(h);
    std::wstring s((size_t)n + 1, L'\0');
    GetWindowTextW(h, s.data(), n + 1);
    s.resize((size_t)n);
    return s;
}

Profile& Sel() { return g.cfg.profiles[(size_t)g.cfg.selected]; }
void Redraw() { g.powerOnly = false; if (g.hwnd) InvalidateRect(g.hwnd, nullptr, FALSE); }

std::wstring FormatValue(int i, int v) {
    const std::wstring key = kFields[i].key;
    wchar_t b[32];
    if (key == L"Gamma")             swprintf_s(b, L"%.2f", v / 100.0);
    else if (key == L"Temperature")  { if (v < 0) swprintf_s(b, L"Warm %d", -v); else if (v > 0) swprintf_s(b, L"Cool %d", v); else wcscpy_s(b, L"Neutral"); }
    else if (key == L"Hue")          swprintf_s(b, L"%+d°", v);
    else if (key == L"Brightness" || key == L"Contrast") swprintf_s(b, L"%+d", v);
    else                             swprintf_s(b, L"%d%%", v);
    return b;
}

std::wstring ModeText(int w, int h) { return std::to_wstring(w) + L" × " + std::to_wstring(h); }

std::wstring ShortDevice(const std::wstring& dev) { return dev.rfind(L"\\\\.\\", 0) == 0 ? dev.substr(4) : dev; }

gp::Color Hsv(float h, float s, float v) {
    float c = v * s, x = c * (1 - std::fabs(std::fmod(h / 60.0f, 2.0f) - 1)), m = v - c;
    float r = 0, gg = 0, b = 0;
    if (h < 60) { r = c; gg = x; } else if (h < 120) { r = x; gg = c; } else if (h < 180) { gg = c; b = x; }
    else if (h < 240) { gg = x; b = c; } else if (h < 300) { r = x; b = c; } else { r = c; b = x; }
    return gp::Color(255, (BYTE)((r + m) * 255), (BYTE)((gg + m) * 255), (BYTE)((b + m) * 255));
}

gp::Color Lerp(const gp::Color& a, const gp::Color& b, float t, BYTE alpha = 255) {
    t = std::clamp(t, 0.0f, 1.0f);
    auto mix = [t](BYTE x, BYTE y) { return (BYTE)std::lround(x + (y - x) * t); };
    return gp::Color(alpha, mix(a.GetR(), b.GetR()), mix(a.GetG(), b.GetG()), mix(a.GetB(), b.GetB()));
}

gp::Color WithAlpha(const gp::Color& c, int a) { return gp::Color((BYTE)std::clamp(a, 0, 255), c.GetR(), c.GetG(), c.GetB()); }

// --------------------------------------------------------- startup reg ----

bool IsStartupEnabled() {
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_READ, &k) != ERROR_SUCCESS) return false;
    const bool ok = RegQueryValueExW(k, kRunValue, nullptr, nullptr, nullptr, nullptr) == ERROR_SUCCESS || RegQueryValueExW(k, kOldRunValue, nullptr, nullptr, nullptr, nullptr) == ERROR_SUCCESS;
    RegCloseKey(k);
    return ok;
}

void SetStartupEnabled(bool on) {
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kRunKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &k, nullptr) != ERROR_SUCCESS) return;
    if (on) {
        wchar_t exe[MAX_PATH];
        GetModuleFileNameW(nullptr, exe, MAX_PATH);
        std::wstring cmd = L"\"" + std::wstring(exe) + L"\" --tray";
        RegSetValueExW(k, kRunValue, 0, REG_SZ, (const BYTE*)cmd.c_str(), (DWORD)((cmd.size() + 1) * sizeof(wchar_t)));
    } else {
        RegDeleteValueW(k, kRunValue);
    }
    RegDeleteValueW(k, kOldRunValue);
    RegCloseKey(k);
}

// Different for every build.
HANDLE BuildStamp() {
    const auto* base = reinterpret_cast<const BYTE*>(GetModuleHandleW(nullptr));
    return reinterpret_cast<HANDLE>((ULONG_PTR)reinterpret_cast<const IMAGE_NT_HEADERS*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew)->FileHeader.TimeDateStamp);
}
const wchar_t* const kStampProp = L"Rads.Build";

// ---------------------------------------------------------------- icon ----

HICON MakeIcon(int sz) {
    gp::Bitmap bmp(sz, sz, PixelFormat32bppARGB);
    {
        gp::Graphics gr(&bmp);
        gr.SetSmoothingMode(gp::SmoothingModeAntiAlias);
        gr.SetPixelOffsetMode(gp::PixelOffsetModeHalf);
        gr.Clear(gp::Color(0, 0, 0, 0));
        DrawMeter(gr, sz / 2.0f, sz / 2.0f, sz / 2.0f);
    }
    HICON icon = nullptr;
    bmp.GetHICON(&icon);
    return icon;
}

// ---------------------------------------------------------------- tray ----

void TrayAdd() {
    g.nid = {};
    g.nid.cbSize = sizeof(g.nid);
    g.nid.hWnd = g.hwnd;
    g.nid.uID = 1;
    g.nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    g.nid.uCallbackMessage = WM_APP_TRAY;
    g.nid.hIcon = g.iconSmall;
    wcscpy_s(g.nid.szTip, kAppName);
    Shell_NotifyIconW(NIM_ADD, &g.nid);
}

void TrayTip(const std::wstring& text) {
    g.nid.uFlags = NIF_TIP;
    wcsncpy_s(g.nid.szTip, text.c_str(), _TRUNCATE);
    Shell_NotifyIconW(NIM_MODIFY, &g.nid);
}

void TrayBalloon(const wchar_t* title, const wchar_t* text) {
    g.nid.uFlags = NIF_INFO;
    wcsncpy_s(g.nid.szInfoTitle, title, _TRUNCATE);
    wcsncpy_s(g.nid.szInfo, text, _TRUNCATE);
    g.nid.dwInfoFlags = NIIF_INFO;
    Shell_NotifyIconW(NIM_MODIFY, &g.nid);
}

void StartPage(bool keepTitle);
double NowMs();
void ShowEdits();
// The opening: the meter picks up radiation, with its crackle. It follows the app's own Animations switch only.
void PlayIntro() {
    const Geiger& track = GeigerTrack();
    if (g.cfg.startupSound) PlaySoundW(reinterpret_cast<const wchar_t*>(track.wav.data()), nullptr, SND_MEMORY | SND_ASYNC | SND_NODEFAULT);
    g.introStart = NowMs();
}
void StopIntro() {
    g.introStart = 0;
    PlaySoundW(nullptr, nullptr, 0);
}
void ShowMain(bool opening = true) {
    if (!IsWindowVisible(g.hwnd)) {                          // the opening plays every time, also from the tray; a click skips it
        if (opening && g.cfg.animations) PlayIntro();
        StartPage(false);
        ShowEdits();
        Redraw();
    }
    ShowWindow(g.hwnd, IsIconic(g.hwnd) ? SW_RESTORE : SW_SHOW);
    SetForegroundWindow(g.hwnd);
}

// ------------------------------------------------------- core behaviour ----

int ActiveGame() { return g.cfg.autoSwitch ? FindGame(g.cfg, g.fgExe) : -1; }

// When ON, the activated (selected) profile stays applied everywhere. A focused game with a
// game config can swap in its own color profile.
int DesiredProfile() {
    const int n = (int)g.cfg.profiles.size();
    if (g.overrideProfile >= 0 && g.overrideProfile < n) return g.overrideProfile;
    const int gi = ActiveGame();
    if (gi >= 0) {
        const int p = ProfileIndexByName(g.cfg, g.cfg.games[(size_t)gi].profile);
        if (p >= 0) return p;
    }
    return g.cfg.selected;
}

void EnsureAnimTimer();

std::wstring StateText() {
    if (!g.cfg.enabled) return L"Off";
    if (g.appliedProfile >= 0 && g.appliedProfile < (int)g.cfg.profiles.size())
        return L"On: " + g.cfg.profiles[(size_t)g.appliedProfile].name;
    return L"On";
}

void UpdateStatus() {
    TrayTip(std::wstring(kAppName) + L"\n" + StateText());
    Redraw();
}

void ApplyCurrent(bool force = false) {
    const int p = g.cfg.enabled ? DesiredProfile() : -1;
    const ColorSettings neutral{};
    const ColorSettings& s = p >= 0 ? g.cfg.profiles[(size_t)p].s : neutral;
    if (!force && p == g.appliedProfile && s == g.appliedSettings && g.cfg.monitor == g.appliedMonitor) return;

    if (force) g.engine.Invalidate();
    if (p < 0) {
        g.engine.Restore();
        g.message.clear();
    } else {
        ColorEngine::Result r = g.engine.Apply(s, g.cfg.monitor);
        if (!r.gammaOk)       g.message = L"Windows limited the gamma range. Settings ▸ Unlock full gamma range";
        else if (!r.filterOk) g.message = L"Saturation and hue filter unavailable on this system";
        else                  g.message.clear();
    }
    g.appliedProfile = p;
    g.appliedSettings = s;
    g.appliedMonitor = g.cfg.monitor;
    UpdateStatus();
}

bool CrosshairWanted() {
    if (!g.cfg.enabled) return false;
    const int gi = ActiveGame();
    if (gi >= 0 && g.cfg.games[(size_t)gi].crosshair == 1) return true;
    if (gi >= 0 && g.cfg.games[(size_t)gi].crosshair == 2) return false;
    if (!g.cfg.crosshair.enabled) return false;
    if (g.cfg.crosshair.onlyInGames && gi < 0) return false;
    return true;
}

bool RustFocused() { return g.fgExe == L"rustclient.exe" || g.fgExe == L"rust.exe"; }

void UpdateCrosshair() {
    if (CrosshairWanted()) {
        RECT mon{};
        MonitorRectForDevice(TargetDevice(g.cfg.monitor), mon);
        g.overlay.Show(g.cfg.crosshair, mon);
    } else {
        g.overlay.Hide();
    }
}

const struct { const wchar_t* name; unsigned rgb; } kHoloTargets[] = { { L"Black", 0x000000 }, { L"White", 0xFFFFFF }, { L"Pink", 0xFF3CF0 }, { L"Yellow", 0xFFE81E },
    { L"Red", 0xFF2828 }, { L"Blue", 0x3C6CFF }, { L"Cyan", 0x28E6FF }, { L"Green", 0x32FF46 } };

// The holo's color remap: only while Rust is in front, so this app and other windows keep their normal colors.
// Usually only the holo changes (HoloRemap); "whole screen" is Windows' own color filter.
void UpdateHolo() {
    const HoloSettings& h = g.cfg.holo;
    const bool on = h.enabled && RustFocused() && GetForegroundWindow() == g.fgWnd;
    if (on && h.aimOnly && h.wholeScreen) SetTimer(g.hwnd, TIMER_AIM, USER_TIMER_MINIMUM, nullptr); else KillTimer(g.hwnd, TIMER_AIM);
    const bool use = on && h.wholeScreen && (!h.aimOnly || (GetAsyncKeyState(VK_RBUTTON) & 0x8000));
    g.holoFailed = !g.engine.SetHolo(use ? h.color : -1, h.target, h.strength);
    if (h.enabled && !h.wholeScreen && RustFocused() && IsWindow(g.fgWnd)) {
        HoloLook look;
        look.color = h.color;
        look.rgb = kHoloTargets[h.target].rgb;
        look.strength = h.strength;
        look.thick = h.thick;
        g.engine.FilterMatrix(look.filter);
        g.holo.Update(g.fgWnd, look, h.aimOnly);
    } else {
        g.holo.Stop();
    }
}
void UpdateGameResolution() {
    if (g.pending.active) return;
    const int gi = g.cfg.enabled ? ActiveGame() : -1;
    DisplayMode want{};
    bool has = false;
    const std::wstring dev = TargetDevice(g.cfg.monitor);
    if (gi >= 0) {
        const GameConfig& gc = g.cfg.games[(size_t)gi];
        if (gc.resW > 0 && gc.resH > 0) has = FindBestMode(dev, gc.resW, gc.resH, gc.resHz, want);
    }
    if (has) {
        DisplayMode cur{};
        CurrentMode(dev, cur);
        const bool same = cur.w == want.w && cur.h == want.h && (want.hz == 0 || cur.hz == want.hz);
        if (!same && SetModeTemporary(dev, want)) {
            g.gameResActive = true;
            g.gameResDev = dev;
        }
    } else if (g.gameResActive) {
        RestoreSavedMode(g.gameResDev);
        g.gameResActive = false;
    }
}

// ---------------------------------------------------------------- RGB ----

void UpdateRgb() {
    g.rgb.Set(g.cfg.rgb, g.cfg.enabled && g.cfg.rgb.enabled, g.page == P_RGB);
}

// Looks for other programs that control lights.
void RefreshRgbPrograms() {
    static const struct { const wchar_t* exe; const wchar_t* name; } others[] = {
        { L"iCUE.exe", L"Corsair iCUE" }, { L"SignalRgb.exe", L"SignalRGB" }, { L"LightingService.exe", L"ASUS Aura / Armoury Crate" },
        { L"LEDKeeper2.exe", L"MSI Mystic Light" }, { L"RGBFusion.exe", L"Gigabyte RGB Fusion" }, { L"AsrPolychromeRGB.exe", L"ASRock Polychrome" },
        { L"Razer Synapse 3.exe", L"Razer Synapse" }, { L"RazerAppEngine.exe", L"Razer Synapse" }, { L"NZXT CAM.exe", L"NZXT CAM" },
        { L"L-Connect 3.exe", L"Lian Li L-Connect" }, { L"lghub.exe", L"Logitech G HUB" },
    };
    g.rgbChecked = GetTickCount64();
    g.rgbConflict.clear();
    g.rgbForeign = false;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe)) {
        if (_wcsicmp(pe.szExeFile, L"OpenRGB.exe") == 0 && pe.th32ProcessID != g.rgbEngine.Pid()) g.rgbForeign = true;
        for (const auto& o : others)
            if (g.rgbConflict.empty() && _wcsicmp(pe.szExeFile, o.exe) == 0) g.rgbConflict = o.name;
    }
    CloseHandle(snap);
}

// Once a second: run the bundled engine while the user wants RGB control, and notice conflicts.
// If the user has their own OpenRGB open, that one is used instead (once its server answers).
void PollRgb() {
    const bool active = g.cfg.enabled && g.cfg.rgb.enabled;
    if (!active && g.page != P_RGB) return;
    if (g.rgbStatus.connected && (g.page != P_RGB || GetTickCount64() - g.rgbChecked < 4500)) return;
    const RgbEngine::State engine = g.rgbEngine.Poll();
    RefreshRgbPrograms();
    if (g.cfg.rgb.enabled && g.rgbStatus.tried && !g.rgbStatus.connected && !g.rgbForeign && g.rgbStarts < 3 &&
        (engine == RgbEngine::Idle || engine == RgbEngine::Failed)) {
        ++g.rgbStarts;
        g.rgbEngine.Start();
    }
    if (g.page == P_RGB) InvalidateRect(g.hwnd, nullptr, FALSE);
}

// Starts the engine again, which makes it look for lights from scratch.
void RestartRgbEngine() {
    g.rgbEngine.Stop();
    g.rgbStarts = 1;
    g.rgbEngine.Start();
    InvalidateRect(g.hwnd, nullptr, FALSE);
}

// --------------------------------------------------------------- fans ----
// Independent of Power, and never started by itself: it needs an administrator prompt.

void SendFans() {
    for (const auto& [id, s] : g.cfg.fans) g.fans.Set(id, s.manual ? s.percent : -1);
}

void ToggleFans() {
    const FanStatus::State s = g.fanStatus.state;
    g.fanRefused.clear();
    if (s == FanStatus::Running || s == FanStatus::Installing || s == FanStatus::Starting) {
        g.fans.Stop();
    } else {
        SendFans();
        g.fans.Start(g.hwnd, [] { PostMessageW(g.hwnd, WM_APP_FANS, 0, 0); });
    }
    g.fanStatus = g.fans.Status();
    InvalidateRect(g.hwnd, nullptr, FALSE);
}

void OnFanStatus() {
    g.fanStatus = g.fans.Status();
    for (const FanInfo& f : g.fanStatus.fans) {
        auto [it, added] = g.cfg.fans.try_emplace(f.id);
        if (added && f.percent > 0) it->second.percent = f.percent;
        it->second.percent = std::clamp(it->second.percent, f.min, 100);
        if (f.failed) {
            it->second.manual = false;
            g.fanRefused = f.name;
            g.fans.Set(f.id, -1);
        }
    }
    if (g.page == P_RGB && g.fanTab) InvalidateRect(g.hwnd, nullptr, FALSE);
}

// Re-evaluate everything that depends on power state and the focused program.
void Sync(bool force = false) {
    ApplyCurrent(force);
    UpdateCrosshair();
    UpdateGameResolution();
    UpdateRgb();
    UpdateHolo();
}

void ScheduleSave() { SetTimer(g.hwnd, TIMER_SAVE, 700, nullptr); }

void OnForeground() {
    HWND fg = GetForegroundWindow();
    if (!fg) return;
    DWORD pid = 0;
    std::wstring exe = ExeOfWindow(fg, &pid);
    if (pid == GetCurrentProcessId()) { UpdateHolo(); return; }     // our own window or menu: keep the profile that is applied

    if (g.overrideProfile >= 0 && exe != g.overrideExe) g.overrideProfile = -1;
    g.lastExternalExe = exe;
    const bool changed = exe != g.fgExe;
    g.fgExe = exe;
    g.fgWnd = fg;
    g.fgPid = pid;
    Sync();
    if (changed) UpdateStatus();
}

void SetOn(bool on) {
    if (g.cfg.enabled != on) {
        g.animStart = GetTickCount64();
        g.animOn = on;
        EnsureAnimTimer();
    }
    g.cfg.enabled = on;
    Sync(true);
    UpdateStatus();
    SaveConfig(g.cfg);              // save right away so the state survives a crash or power loss
}

void FitNameEdit();

void RefreshEditor() {
    g.suppress = true;
    SetWindowTextW(g.name, Sel().name.c_str());
    SendMessageW(g.name, EM_SETREADONLY, g.cfg.selected == 0, 0);
    g.suppress = false;
    FitNameEdit();
    Redraw();
}

void SelectProfile(int idx) {
    g.cfg.selected = std::clamp(idx, 0, (int)g.cfg.profiles.size() - 1);
    RefreshEditor();
    Sync();
    ScheduleSave();
}

void SetOverride(int idx) {
    if (idx < 0 || idx >= (int)g.cfg.profiles.size()) return;
    g.overrideProfile = idx;
    g.overrideExe = g.lastExternalExe;
    if (!g.cfg.enabled) SetOn(true);
    SelectProfile(idx);
    SaveConfig(g.cfg);
}

void ToggleEnabled() { SetOn(!g.cfg.enabled); }

void ToggleCrosshair() {
    g.cfg.crosshair.enabled = !g.cfg.crosshair.enabled;
    UpdateCrosshair();
    Redraw();
    ScheduleSave();
}

void ShutdownEngine() {
    static bool done = false;
    if (done) return;
    done = true;
    g.holo.Stop();
    g.overlay.Hide();
    g.fpsOverlay.Hide();
    g.fps.Stop();
    g.fans.Stop();                  // fans go back to automatic
    g.rgb.Stop();                   // lights stay as they are when Power is on
    if (g.rgbEngine.Poll() == RgbEngine::Running) Sleep(300);   // let it pass on the last command
    g.rgbEngine.Stop();
    if (g.gameResActive) RestoreSavedMode(g.gameResDev);
    if (g.pending.active) RestoreSavedMode(g.pending.dev);
    g.cfg.leftApplied = g.cfg.enabled;
    SaveConfig(g.cfg);
    if (g.cfg.enabled) g.engine.Detach();
    else g.engine.Shutdown();
}

void NewProfile(const Profile* copyOf) {
    Profile p;
    if (copyOf) {
        p = *copyOf;
        p.name = (p.name + L" copy").substr(0, 40);
    } else {
        p.name = L"New profile";
    }
    // keep names unique: game configs refer to profiles by name
    std::wstring base = p.name;
    for (int k = 2; ProfileIndexByName(g.cfg, p.name) >= 0; ++k) p.name = base + L" " + std::to_wstring(k);
    g.cfg.profiles.push_back(p);
    g.overrideProfile = -1;
    g.profScroll = std::max(0, (int)g.cfg.profiles.size() - 5);
    SelectProfile((int)g.cfg.profiles.size() - 1);
    SetFocus(g.name);
    SendMessageW(g.name, EM_SETSEL, 0, -1);
}

void DeleteProfile(int idx) {
    if (idx <= 0 || idx >= (int)g.cfg.profiles.size()) return;
    const std::wstring nm = g.cfg.profiles[(size_t)idx].name;
    std::wstring q = L"Delete the profile \"" + nm + L"\"?";
    if (MessageBoxW(g.hwnd, q.c_str(), kAppName, MB_YESNO | MB_ICONQUESTION) != IDYES) return;
    for (auto& gc : g.cfg.games) if (gc.profile == nm) gc.profile.clear();
    g.cfg.profiles.erase(g.cfg.profiles.begin() + idx);
    if (g.overrideProfile == idx) g.overrideProfile = -1;
    else if (g.overrideProfile > idx) --g.overrideProfile;
    g.appliedProfile = -2;
    int sel = g.cfg.selected;
    if (sel == idx) sel = idx - 1; else if (sel > idx) --sel;
    g.profScroll = 0;
    SelectProfile(sel);
}

void AddGame(std::wstring exe) {
    exe = Lower(exe);
    if (exe.empty()) return;
    if (FindGame(g.cfg, exe) >= 0) { g.message = exe + L" already has a game config"; Redraw(); return; }
    GameConfig gc;
    gc.exe = exe;
    g.cfg.games.push_back(gc);
    g.gameScroll = std::max(0, (int)g.cfg.games.size() - 6);
    Sync();
    Redraw();
    ScheduleSave();
}

void ChooseExeFile() {
    wchar_t file[MAX_PATH] = {};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g.hwnd;
    ofn.lpstrFilter = L"Programs (*.exe)\0*.exe\0All files\0*.*\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrTitle = L"Choose the game's executable";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileNameW(&ofn)) AddGame(FileNameOf(file));
}

BOOL CALLBACK CollectWindow(HWND h, LPARAM) {
    if (!IsWindowVisible(h) || GetWindow(h, GW_OWNER)) return TRUE;
    if (GetWindowLongW(h, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) return TRUE;
    std::wstring title = WindowText(h);
    if (title.empty()) return TRUE;
    DWORD pid = 0;
    std::wstring exe = ExeOfWindow(h, &pid);
    if (exe.empty() || pid == GetCurrentProcessId() || exe == L"explorer.exe" || exe == L"applicationframehost.exe") return TRUE;
    for (const auto& r : g.running) if (r.first == exe) return TRUE;
    if (title.size() > 50) title = title.substr(0, 47) + L"...";
    g.running.emplace_back(exe, title);
    return g.running.size() < 90;
}

POINT MenuPoint(const gp::RectF& r) {
    POINT pt{ S(r.X), S(r.GetBottom() + 4 + kTop) };
    ClientToScreen(g.hwnd, &pt);
    return pt;
}

int Popup(HMENU m, const gp::RectF& anchor) {
    POINT pt = MenuPoint(anchor);
    int cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN, pt.x, pt.y, 0, g.hwnd, nullptr);
    DestroyMenu(m);
    return cmd;
}

int PopupAtCursor(HMENU m) {
    POINT pt;
    GetCursorPos(&pt);
    int cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN, pt.x, pt.y, 0, g.hwnd, nullptr);
    DestroyMenu(m);
    return cmd;
}

void ShowAddGameMenu(const gp::RectF& anchor) {
    g.running.clear();
    EnumWindows(CollectWindow, 0);
    std::sort(g.running.begin(), g.running.end());
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING, 1, L"Browse for a game .exe…");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING | MF_GRAYED, 0, g.running.empty() ? L"No running programs found" : L"Running now:");
    for (size_t i = 0; i < g.running.size(); ++i) {
        std::wstring text = L"   " + g.running[i].first + L"\t" + g.running[i].second;
        AppendMenuW(m, MF_STRING, 100 + (UINT)i, text.c_str());
    }
    int cmd = Popup(m, anchor);
    if (cmd == 1) ChooseExeFile();
    else if (cmd >= 100 && cmd < 100 + (int)g.running.size()) AddGame(g.running[(size_t)(cmd - 100)].first);
}

void ShowDisplayMenu(const gp::RectF& anchor) {
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING | (g.cfg.monitor.empty() ? MF_CHECKED : 0), 1, L"All displays (primary for resolution and crosshair)");
    auto mons = g.engine.Monitors();
    for (size_t k = 0; k < mons.size(); ++k) {
        std::wstring text = ShortDevice(mons[k].first) + L"  –  " + mons[k].second;
        bool sel = _wcsicmp(mons[k].first.c_str(), g.cfg.monitor.c_str()) == 0;
        AppendMenuW(m, MF_STRING | (sel ? MF_CHECKED : 0), 2 + (UINT)k, text.c_str());
    }
    int cmd = Popup(m, anchor);
    if (cmd <= 0) return;
    g.cfg.monitor = cmd >= 2 && cmd - 2 < (int)mons.size() ? mons[(size_t)cmd - 2].first : std::wstring();
    g.selRes = {};
    Sync(true);
    ScheduleSave();
}

void ShowProfilePickMenu(const gp::RectF& anchor) {
    HMENU m = CreatePopupMenu();
    for (size_t i = 0; i < g.cfg.profiles.size(); ++i)
        AppendMenuW(m, MF_STRING | ((int)i == g.cfg.selected ? MF_CHECKED : 0), 1 + (UINT)i, g.cfg.profiles[i].name.c_str());
    int cmd = Popup(m, anchor);
    if (cmd >= 1) { g.overrideProfile = -1; SelectProfile(cmd - 1); }
}

void ShowProfileMenu(int idx) {
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING, 1, L"Use this profile");
    AppendMenuW(m, MF_STRING, 2, L"Duplicate");
    AppendMenuW(m, MF_STRING | (idx == 0 ? MF_GRAYED : 0), 3, L"Delete");
    int cmd = PopupAtCursor(m);
    if (cmd == 1) { g.overrideProfile = -1; SelectProfile(idx); if (!g.cfg.enabled) SetOn(true); }
    else if (cmd == 2) NewProfile(&g.cfg.profiles[(size_t)idx]);
    else if (cmd == 3) DeleteProfile(idx);
}

void UnlockGammaRange() {
    const wchar_t* text =
        L"Windows normally rejects strong gamma ramps (big brightness, contrast or temperature changes).\n\n"
        L"This sets the documented registry value\n"
        L"HKLM\\SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\ICM\\GdiIcmGammaRange = 256\n"
        L"which allows the full range. It needs administrator rights, and you may have to sign out "
        L"or restart before it takes effect.\n\nContinue?";
    if (MessageBoxW(g.hwnd, text, kAppName, MB_YESNO | MB_ICONQUESTION) != IDYES) return;
    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS;
    sei.hwnd = g.hwnd;
    sei.lpVerb = L"runas";
    sei.lpFile = L"reg.exe";
    sei.lpParameters = L"add \"HKLM\\SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\ICM\" /v GdiIcmGammaRange /t REG_DWORD /d 256 /f";
    sei.nShow = SW_HIDE;
    if (ShellExecuteExW(&sei) && sei.hProcess) {
        WaitForSingleObject(sei.hProcess, 10000);
        DWORD code = 1;
        GetExitCodeProcess(sei.hProcess, &code);
        CloseHandle(sei.hProcess);
        MessageBoxW(g.hwnd, code == 0 ? L"Done. Sign out or restart Windows, then strong settings will apply."
                                      : L"The registry change did not succeed.", kAppName, MB_OK | MB_ICONINFORMATION);
        ApplyCurrent(true);
    }
}

void ShowAbout() {
    MessageBoxW(g.hwnd,
        L"Rads\n\n"
        L"Power (Home) turns everything on or off: colors, crosshair and game configs. When on it "
        L"stays on everywhere, even with the window closed.\n\n"
        L"Hotkeys (work in-game):\n"
        L"   Ctrl+Alt+V          power on / off\n"
        L"   Ctrl+Alt+X          crosshair on / off\n"
        L"   Ctrl+Alt+F          FPS counter on / off\n"
        L"   Ctrl+Alt+1 ... 9    switch to color profile 1 ... 9\n\n"
        L"Nothing is injected into games. The crosshair is a separate click-through window on top of "
        L"the screen, so it shows over windowed and borderless games but not exclusive fullscreen.\n\n"
        L"Sliders: double-click or right-click to reset, mouse wheel to fine-tune.",
        kAppName, MB_OK | MB_ICONINFORMATION);
}

void ShowTrayMenu() {
    HMENU m = CreatePopupMenu();
    HMENU prof = CreatePopupMenu();
    for (size_t i = 0; i < g.cfg.profiles.size() && i < 200; ++i) {
        std::wstring text = g.cfg.profiles[i].name;
        if (i < 9) text += L"\tCtrl+Alt+" + std::to_wstring(i + 1);
        UINT flags = MF_STRING | ((int)i == g.cfg.selected ? MF_CHECKED : 0);
        AppendMenuW(prof, flags, IDM_TRAY_PROFILE0 + (UINT)i, text.c_str());
    }
    AppendMenuW(m, MF_STRING, IDM_TRAY_OPEN, L"Open Rads");
    SetMenuDefaultItem(m, IDM_TRAY_OPEN, FALSE);
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING | (g.cfg.enabled ? MF_CHECKED : 0), IDM_TRAY_ENABLED, L"Power\tCtrl+Alt+V");
    AppendMenuW(m, MF_STRING | (g.cfg.crosshair.enabled ? MF_CHECKED : 0), IDM_CROSSHAIR, L"Crosshair\tCtrl+Alt+X");
    AppendMenuW(m, MF_STRING | (g.cfg.fps.enabled ? MF_CHECKED : 0), IDM_FPS, L"FPS counter\tCtrl+Alt+F");
    AppendMenuW(m, MF_POPUP, (UINT_PTR)prof, L"Color profile");
    AppendMenuW(m, MF_STRING | (g.cfg.autoSwitch ? MF_CHECKED : 0), IDM_AUTOSWITCH, L"Game configs");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, IDM_EXIT, L"Exit");

    POINT pt;
    GetCursorPos(&pt);
    SetForegroundWindow(g.hwnd);
    TrackPopupMenu(m, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, pt.x, pt.y, 0, g.hwnd, nullptr);
    PostMessageW(g.hwnd, WM_NULL, 0, 0);
    DestroyMenu(m);
}

void ToggleFps();

void ToggleAutoSwitch() {
    g.cfg.autoSwitch = !g.cfg.autoSwitch;
    Sync();
    UpdateStatus();
    ScheduleSave();
}

void HandleCommand(int id) {
    if (id >= IDM_TRAY_PROFILE0 && id < IDM_TRAY_PROFILE0 + 200) { SetOverride(id - IDM_TRAY_PROFILE0); return; }
    switch (id) {
    case IDM_TRAY_OPEN: ShowMain(); break;
    case IDM_TRAY_ENABLED: ToggleEnabled(); break;
    case IDM_CROSSHAIR: ToggleCrosshair(); break;
    case IDM_FPS: ToggleFps(); break;
    case IDM_AUTOSWITCH: ToggleAutoSwitch(); break;
    case IDM_EXIT: DestroyWindow(g.hwnd); break;
    }
}

// ------------------------------------------------------------ resolution ----

void RevertPendingResolution() {
    if (!g.pending.active) return;
    g.pending.active = false;
    KillTimer(g.hwnd, TIMER_RES);
    RestoreSavedMode(g.pending.dev);
    g.resNotice = L"Reverted to your previous resolution.";
    g.resNoticeBad = false;
    Redraw();
}

void KeepPendingResolution() {
    if (!g.pending.active) return;
    g.pending.active = false;
    KillTimer(g.hwnd, TIMER_RES);
    if (SetModePermanent(g.pending.dev, g.pending.mode)) {
        g.resNotice = L"Saved " + ModeText(g.pending.mode.w, g.pending.mode.h) + L" @ " + std::to_wstring(g.pending.mode.hz) + L" Hz as your desktop resolution.";
        g.resNoticeBad = false;
    } else {
        RestoreSavedMode(g.pending.dev);
        g.resNotice = L"Windows could not save that resolution.";
        g.resNoticeBad = true;
    }
    Redraw();
}

void TryResolution(DisplayMode m) {
    const std::wstring dev = TargetDevice(g.cfg.monitor);
    if (m.w < 640 || m.h < 480) { g.resNotice = L"Enter a width of at least 640 and a height of at least 480."; g.resNoticeBad = true; Redraw(); return; }
    if (g.gameResActive) { RestoreSavedMode(g.gameResDev); g.gameResActive = false; }
    if (!TestMode(dev, m)) {
        g.resNotice = ModeText(m.w, m.h) + (m.hz ? L" @ " + std::to_wstring(m.hz) + L" Hz" : L"") +
            L" isn't offered by your graphics driver. Create it first in AMD Software (Display ▸ Custom "
            L"Resolutions) or NVIDIA Control Panel (Change resolution ▸ Customize). For stretched "
            L"resolutions, turn on GPU Scaling there too.";
        g.resNoticeBad = true;
        Redraw();
        return;
    }
    if (!SetModeTemporary(dev, m)) {
        g.resNotice = L"Windows refused to switch to that resolution.";
        g.resNoticeBad = true;
        Redraw();
        return;
    }
    CurrentMode(dev, m);
    g.pending.active = true;
    g.pending.dev = dev;
    g.pending.mode = m;
    g.pending.deadline = GetTickCount64() + 15000;
    g.resNotice.clear();
    SetTimer(g.hwnd, TIMER_RES, 250, nullptr);
    ShowMain(false);                                         // Keep has to be reachable at once
    Redraw();
}

void TryCustomResolution() {
    int v[3];
    for (int i = 0; i < 3; ++i) v[i] = _wtoi(WindowText(g.resEdit[i]).c_str());
    TryResolution({ v[0], v[1], v[2] });
}

// ------------------------------------------------------------- drawing ----

// ------------------------------------------------------------- motion ----

double NowMs() {
    static const double f = [] { LARGE_INTEGER q; QueryPerformanceFrequency(&q); return 1000.0 / (double)q.QuadPart; }();
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return (double)t.QuadPart * f;
}

float Clamp01(double t) { return (float)std::clamp(t, 0.0, 1.0); }
float EaseOut(double t) { const float u = 1 - Clamp01(t); return 1 - u * u * u * u; }
float EaseInOut(double t) { const float u = Clamp01(t); return u < 0.5f ? 4 * u * u * u : 1 - std::pow(-2 * u + 2, 3.0f) / 2; }


// Animations follow the app's own switch only: many gamers turn Windows' "Animation effects" off for speed, not to lose these.
void UpdateMotion() { g.motion = g.cfg.animations; }

// What a control looked like is remembered by where it is. One that wasn't there in the last frame starts in its final state.
uint64_t AnimKey(int kind, float x, float y, bool everywhere = false) {
    const uint64_t page = everywhere ? 255 : (uint64_t)g.page * 8 + (g.page == P_OPTIMIZE ? g.optTab : g.page == P_RGB ? g.fanTab : g.page == P_RUST ? g.rustTab : g.page == P_SETTINGS ? g.setTab : 0);
    return page << 48 | (uint64_t)kind << 40 | (uint64_t)(uint16_t)std::lround(x) << 16 | (uint16_t)std::lround(y);
}

float Animate(uint64_t key, float target, float ms) {
    Anim& a = g.anims[key];
    const bool fresh = a.frame + 1 < g.frame || a.frame == 0;
    a.frame = g.frame;
    if (fresh || !g.motion) { a.from = a.to = target; a.start = 0; return target; }
    auto at = [&] { return a.from + (a.to - a.from) * EaseOut((g.now - a.start) / ms); };
    if (a.to != target) { a.from = at(); a.to = target; a.start = g.now; }
    if (g.now - a.start < ms) g.animating = true;
    return at();
}

float Hot(int id, const gp::RectF& r, bool everywhere = false) { return Animate(AnimKey(1, r.X, r.Y, everywhere), g.hotId == id ? 1.0f : 0.0f, 180); }

constexpr double kIntroMs = Geiger::kMs, kWelcomeFade = 450, kWelcomeFill = kIntroMs - kWelcomeFade, kBlockMs = 460, kBlockStep = 45;

bool IntroRunning() { return g.introStart > 0 && NowMs() - g.introStart < kIntroMs; }
bool Transitioning() { return g.motion && NowMs() - g.pageStart < kBlockMs + 3 * kBlockStep; }

// The page's blocks (title, cards, footer) rise and fade in one after the other.
void StartPage(bool keepTitle) {
    g.pageStart = NowMs();
    g.keepTitle = keepTitle;
}

// Everything drawn until the next block moves and fades together.
void BeginBlock(gp::Graphics& gr, const gp::RectF& r, bool title = false) {
    if (!Transitioning() || IntroRunning()) return;       // the welcome screen blurs the page as it is
    const int k = title ? 0 : ++g.blockIndex;
    const float e = title && g.keepTitle ? 1.0f : EaseOut((g.now - g.pageStart - std::min(k, 7) * kBlockStep * 0.5) / kBlockMs);
    const float dy = (1 - e) * 26;
    gr.SetTransform(g.base.get());
    gr.TranslateTransform(0, dy);
    if (e < 0.999f) g.veils.push_back({ gp::RectF(r.X - 2, r.Y + dy - 2, r.Width + 4, r.Height + 4), 1 - e });
}

// A list that glides when it scrolls. Draws its rows clipped to `area`, starting at y.
struct ScrollView {
    gp::Graphics& gr;
    gp::GraphicsState state;
    bool open = true;
    int first = 0, count = 0;
    float y = 0;
    ScrollView(gp::Graphics& graphics, int kind, int scroll, int n, int visible, float rowH, const gp::RectF& area) : gr(graphics) {
        const uint64_t key = AnimKey(kind, area.X, area.Y);
        float p = Animate(key, (float)scroll, 240);
        if (std::fabs(p - scroll) > 12) { g.anims[key].start = 0; p = (float)scroll; }
        p = std::clamp(p, 0.0f, (float)std::max(0, n - visible));
        first = (int)p;
        y = area.Y - (p - first) * rowH;
        count = std::min(n - first, visible + (p > first ? 1 : 0));
        state = gr.Save();
        gr.SetClip(area, gp::CombineModeIntersect);
        g.hitClip = area;
    }
    void End() {
        if (!open) return;
        open = false;
        gr.Restore(state);
        g.hitClip = {};
    }
    ~ScrollView() { End(); }
};

void RoundPath(gp::GraphicsPath& p, const gp::RectF& r, float rad) {
    float d = std::min({ rad * 2, r.Width, r.Height });
    if (d <= 0.5f) { p.AddRectangle(r); return; }
    p.AddArc(r.X, r.Y, d, d, 180, 90);
    p.AddArc(r.GetRight() - d, r.Y, d, d, 270, 90);
    p.AddArc(r.GetRight() - d, r.GetBottom() - d, d, d, 0, 90);
    p.AddArc(r.X, r.GetBottom() - d, d, d, 90, 90);
    p.CloseFigure();
}

void FillRound(gp::Graphics& gr, const gp::RectF& r, float rad, const gp::Brush& b) {
    gp::GraphicsPath p;
    RoundPath(p, r, rad);
    gr.FillPath(&b, &p);
}

void FillRound(gp::Graphics& gr, const gp::RectF& r, float rad, const gp::Color& c) {
    gp::SolidBrush b(c);
    FillRound(gr, r, rad, b);
}

void StrokeRound(gp::Graphics& gr, const gp::RectF& r, float rad, const gp::Color& c, float w = 1.0f) {
    gp::GraphicsPath p;
    RoundPath(p, r, rad);
    gp::Pen pen(c, w);
    gr.DrawPath(&pen, &p);
}

void Text(gp::Graphics& gr, const std::wstring& s, gp::Font* f, const gp::Color& c, const gp::RectF& r,
          int align = 0, bool wrap = false) {
    gp::StringFormat sf;
    sf.SetAlignment(align == 0 ? gp::StringAlignmentNear : align == 1 ? gp::StringAlignmentCenter : gp::StringAlignmentFar);
    sf.SetLineAlignment(wrap ? gp::StringAlignmentNear : gp::StringAlignmentCenter);
    sf.SetTrimming(gp::StringTrimmingEllipsisCharacter);
    if (!wrap) sf.SetFormatFlags(gp::StringFormatFlagsNoWrap);
    gp::SolidBrush b(c);
    gr.DrawString(s.c_str(), -1, f, r, &sf, &b);
}

float TextWidth(gp::Graphics& gr, const std::wstring& s, gp::Font* f) {
    gp::RectF out;
    gp::StringFormat sf(gp::StringFormat::GenericTypographic());
    sf.SetFormatFlags(sf.GetFormatFlags() | gp::StringFormatFlagsMeasureTrailingSpaces);
    gr.MeasureString(s.c_str(), -1, f, gp::PointF(0, 0), &sf, &out);
    return out.Width;
}

int NextId() { return (int)g.hits.size(); }
bool IsHot(int id) { return g.hotId == id; }
void AddHit(const gp::RectF& r, std::function<void()> click, std::function<void()> rclick = nullptr,
            int slider = -1, const wchar_t* tip = nullptr) {
    gp::RectF at = r;
    if (g.hitClip.Width > 0) gp::RectF::Intersect(at, r, g.hitClip);       // only the visible part of a list row
    g.hits.push_back({ at, std::move(click), std::move(rclick), slider, tip });
}

gp::LinearGradientBrush Accent(const gp::RectF& r) {
    return gp::LinearGradientBrush(r, pal::accentA, pal::accentB, gp::LinearGradientModeHorizontal);
}

void DrawWheel(gp::Graphics& gr, float x, float y, float d, const gp::Color& holeColor) {
    for (int k = 0; k < 36; ++k) {
        gp::SolidBrush b(Hsv(k * 10.0f, 0.72f, 1.0f));
        gr.FillPie(&b, gp::RectF(x, y, d, d), k * 10.0f - 90.0f, 10.6f);
    }
    gp::SolidBrush hole(holeColor);
    gr.FillEllipse(&hole, gp::RectF(x + d * 0.3f, y + d * 0.3f, d * 0.4f, d * 0.4f));
}

void CrosshairIcon(gp::Graphics& gr, float cx, float cy, const gp::Color& c) {
    gp::Pen p(c, 1.6f);
    gr.DrawEllipse(&p, cx - 6, cy - 6, 12.0f, 12.0f);
    gr.DrawLine(&p, cx, cy - 10, cx, cy - 3);
    gr.DrawLine(&p, cx, cy + 3, cx, cy + 10);
    gr.DrawLine(&p, cx - 10, cy, cx - 3, cy);
    gr.DrawLine(&p, cx + 3, cy, cx + 10, cy);
}

void CardFrame(gp::Graphics& gr, const gp::RectF& r, const wchar_t* title) {
    BeginBlock(gr, r);
    FillRound(gr, r, 16, WithAlpha(pal::card, 235));
    gp::LinearGradientBrush edge(gp::RectF(r.X, r.Y - 1, r.Width, r.Height + 2), Lerp(pal::cardLine, pal::text, g.theme.light ? 0.0f : 0.07f), pal::cardLine, gp::LinearGradientModeVertical);
    gp::GraphicsPath p;
    RoundPath(p, r, 16);
    gp::Pen pen(&edge, 1.0f);
    gr.DrawPath(&pen, &p);
    if (title && *title) Text(gr, title, g.fCard.get(), pal::text, gp::RectF(r.X + 18, r.Y + 13, 320, 24));
}

void PageTitle(gp::Graphics& gr, const std::wstring& title, const std::wstring& sub, const gp::Color& subColor = pal::muted) {
    BeginBlock(gr, gp::RectF(kSide + 4, 12, kW - kSide - 8, 78), true);
    Text(gr, title, g.fTitle.get(), pal::text, gp::RectF(kX0 - 4, 22, 500, 40));
    Text(gr, sub, g.fSmall.get(), subColor, gp::RectF(kX0 - 1, 64, kX1 - kX0, 18));
}

// A circle of light that spreads from where you clicked.
void Ripple(gp::Graphics& gr, const gp::RectF& r, float rad) {
    const double age = (g.now - g.rippleStart) / 480;
    if (!g.motion || age >= 1 || !r.Contains(g.rippleX, g.rippleY)) return;
    g.animating = true;
    gp::GraphicsPath clip;
    RoundPath(clip, r, rad);
    const gp::GraphicsState st = gr.Save();
    gr.SetClip(&clip, gp::CombineModeIntersect);
    const float d = EaseOut(age) * std::max(r.Width, r.Height) * 1.1f;
    gp::SolidBrush b(WithAlpha(pal::text, (int)((1 - age) * 46)));
    gr.FillEllipse(&b, g.rippleX - d, g.rippleY - d, 2 * d, 2 * d);
    gr.Restore(st);
}

// Hover background of a list row.
void RowHot(gp::Graphics& gr, const gp::RectF& r, int id) {
    const float h = Hot(id, r);
    if (h > 0.01f) FillRound(gr, r, 10, WithAlpha(pal::itemHot, (int)(255 * h)));
    Ripple(gr, r, 10);
}

void DrawToggle(gp::Graphics& gr, float x, float y, bool on, bool hot) {
    const gp::RectF tr(x, y, 38, 22);
    const float t = Animate(AnimKey(2, x, y), on ? 1.0f : 0.0f, 260);
    const float h = Animate(AnimKey(3, x, y), hot ? 1.0f : 0.0f, 180);
    if (t < 0.99f) FillRound(gr, tr, 11, Lerp(pal::toggle, pal::tick, h * 0.5f));
    if (t > 0.01f) {
        gp::LinearGradientBrush ab(tr, WithAlpha(pal::accentA, (int)(255 * t)), WithAlpha(pal::accentB, (int)(255 * t)), gp::LinearGradientModeHorizontal);
        FillRound(gr, tr, 11, ab);
    }
    const float stretch = 6 * (1 - std::fabs(2 * t - 1)), w = 16 + stretch;      // the knob stretches while it moves
    FillRound(gr, gp::RectF(x + 3 + (16 - stretch) * t, y + 3, w, 16), 8, Lerp(g.theme.light ? gp::Color(255, 255, 255, 255) : pal::soft, pal::onAccent, t));
}

// Pill button. style 0 = subtle, 1 = accent filled, 2 = danger text
void Button(gp::Graphics& gr, const gp::RectF& r, const std::wstring& label, std::function<void()> click,
            int style = 0, const wchar_t* icon = nullptr) {
    const int id = NextId();
    const float h = Hot(id, r), rad = r.Height / 2;
    if (style == 1) {
        for (int k = 4; k >= 1 && h > 0.01f; --k)
            FillRound(gr, gp::RectF(r.X - k * 2.0f, r.Y - k * 2.0f + 2, r.Width + k * 4.0f, r.Height + k * 4.0f), rad + k * 2, WithAlpha(pal::accentA, (int)(16 * h)));
        auto ab = Accent(r);
        FillRound(gr, r, rad, ab);
        if (h > 0.01f) FillRound(gr, r, rad, gp::Color((BYTE)(36 * h), 255, 255, 255));
    } else {
        FillRound(gr, r, rad, Lerp(pal::item, pal::over, h));
        StrokeRound(gr, r, rad, Lerp(pal::cardLine, style == 2 ? pal::danger : pal::tick, h * 0.7f));
    }
    Ripple(gr, r, rad);
    const gp::Color tc = style == 1 ? pal::onAccent : style == 2 ? pal::danger : Lerp(pal::soft, pal::text, h);
    if (icon) {
        const float tw = TextWidth(gr, label, g.fSeg.get());
        const float total = tw + 22;
        const float sx = r.X + (r.Width - total) / 2;
        Text(gr, icon, g.fIconSm.get(), tc, gp::RectF(sx, r.Y, 18, r.Height));
        Text(gr, label, g.fSeg.get(), tc, gp::RectF(sx + 22, r.Y, tw + 10, r.Height));
    } else {
        Text(gr, label, g.fSeg.get(), tc, r, 1);
    }
    AddHit(r, std::move(click));
}

// Switch between the parts of a page: the highlight slides to the chosen one.
void Tabs(gp::Graphics& gr, float x, std::initializer_list<const wchar_t*> names, int sel, std::function<void(int)> pick) {
    const float w = names.size() > 2 ? 104.0f : 98.0f, hgt = 32, y = 28;
    const gp::RectF all(x, y, w * names.size(), hgt);
    FillRound(gr, all, hgt / 2, pal::item);
    StrokeRound(gr, all, hgt / 2, pal::cardLine);
    const float at = Animate(AnimKey(5, x, 0, true), (float)sel, 320);
    const gp::RectF pill(x + at * w, y, w, hgt);
    auto ab = Accent(pill);
    FillRound(gr, pill, hgt / 2, ab);
    int i = 0;
    for (const wchar_t* n : names) {
        const gp::RectF r(x + i * w, y, w, hgt);
        const int id = NextId();
        const float h = Hot(id, r, true), near1 = std::clamp(1 - std::fabs(at - i), 0.0f, 1.0f);
        Text(gr, n, g.fSeg.get(), Lerp(Lerp(pal::muted, pal::text, h), pal::onAccent, near1), r, 1);
        AddHit(r, [pick, i, sel] { if (i != sel) { pick(i); StartPage(true); Redraw(); } });
        ++i;
    }
}

// Dropdown-looking chip that opens a menu.
void Chip(gp::Graphics& gr, const gp::RectF& r, const std::wstring& label, std::function<void(const gp::RectF&)> open,
          bool accent = false) {
    const int id = NextId();
    const float h = Hot(id, r);
    FillRound(gr, r, 10, Lerp(pal::item, pal::over, h));
    StrokeRound(gr, r, 10, accent ? WithAlpha(pal::accentA, 130 + (int)(90 * h)) : Lerp(pal::cardLine, pal::tick, h * 0.6f));
    Ripple(gr, r, 10);
    Text(gr, label, g.fSmall.get(), accent ? pal::text : Lerp(pal::soft, pal::text, h), gp::RectF(r.X + 12, r.Y, r.Width - 34, r.Height));
    Text(gr, L"\uE70D", g.fIconSm.get(), Lerp(pal::faint, pal::text, h), gp::RectF(r.GetRight() - 26, r.Y + 1 + 2 * h, 18, r.Height), 1);
    gp::RectF rr = r;
    AddHit(r, [open, rr] { open(rr); });
}

void ApplyBass(bool live);
void UpdateFps();
int SliderChangedKind(int kind) {
    if (kind == 0) ApplyCurrent();
    else if (kind == 1) UpdateCrosshair();
    else if (kind == 2) UpdateRgb();
    else if (kind == 3) SendFans();
    else if (kind == 4) UpdateHolo();
    else if (kind == 5) ApplyBass(true);
    else if (kind == 6) { if (g.cfg.gfx.level) g.cfg.gfx.pending = true; }      // applied when the mouse lets go, see TIMER_POLL
    else if (kind == 7) UpdateFps();
    ScheduleSave();
    return 0;
}

void Slider(gp::Graphics& gr, float x0, float x1, float y, const std::wstring& label, int* v, int mn, int mx, int def,
            const std::wstring& valueText, int kind, const wchar_t* tip) {
    const int sid = (int)g.sliders.size();
    g.sliders.push_back({ v, mn, mx, def, x0, x1, kind });
    const int id = NextId();
    const bool drag = g.dragSlider == sid;
    const float h = Animate(AnimKey(1, x0, y), IsHot(id) || drag ? 1.0f : 0.0f, 180);
    const float press = Animate(AnimKey(6, x0, y), drag ? 1.0f : 0.0f, 160);
    const bool changed = *v != def;

    Text(gr, label, g.fLabel.get(), Lerp(pal::soft, pal::text, h), gp::RectF(x0 - 2, y, 220, 20));
    Text(gr, valueText, g.fValue.get(), changed ? pal::accentText : pal::faint, gp::RectF(x1 - 120, y, 120, 20), 2);

    const float ty = y + 31, half = 2 + 0.75f * h;
    const float t = Animate(AnimKey(4, x0, y), (float)(*v - mn) / (float)(mx - mn), drag ? 70.0f : 320.0f);
    const float td = (float)(def - mn) / (float)(mx - mn);
    const float vx = x0 + t * (x1 - x0), dx = x0 + td * (x1 - x0);
    FillRound(gr, gp::RectF(x0, ty - half, x1 - x0, 2 * half), half, pal::track);
    if (std::fabs(vx - dx) > 0.5f) {
        gp::RectF fill(std::min(vx, dx), ty - half, std::fabs(vx - dx), 2 * half);
        gp::LinearGradientBrush ab(gp::RectF(x0 - 1, ty - 3, x1 - x0 + 2, 6), pal::accentA, pal::accentB, gp::LinearGradientModeHorizontal);
        FillRound(gr, fill, half, ab);
    }
    if (def != mn) {
        gp::SolidBrush tick(pal::tick);
        gr.FillRectangle(&tick, dx - 0.75f, ty - 6, 1.5f, 12.0f);
    }
    if (h > 0.01f) {
        const float hr = 8 + 5 * h + 3 * press;
        gp::SolidBrush halo(WithAlpha(pal::accentA, (int)(50 * h + 20 * press)));
        gr.FillEllipse(&halo, vx - hr, ty - hr, 2 * hr, 2 * hr);
    }
    gp::SolidBrush thumb(changed ? pal::accentA : g.theme.light ? pal::soft : pal::text), rim(pal::card);
    gr.FillEllipse(&rim, vx - 9.5f, ty - 9.5f, 19.0f, 19.0f);                 // the track stops just before the knob
    gr.FillEllipse(&thumb, vx - 7 - press, ty - 7 - press, 14 + 2 * press, 14 + 2 * press);

    AddHit(gp::RectF(x0 - 10, y - 2, x1 - x0 + 20, 48), nullptr, nullptr, sid, tip);
}

void ColorSlider(gp::Graphics& gr, float x0, float x1, float y, int field) {
    const FieldDef& f = kFields[field];
    int* v = &(Sel().s.*f.member);
    Slider(gr, x0, x1, y, f.label, v, f.min, f.max, f.def, FormatValue(field, *v), 0, f.tip);
}

// ----------------------------------------------------------- sidebar ----

void SetPage(Page p);

// The menu. Some entries hold two pages, which their tabs switch between.
struct NavItem { Page first, second; const wchar_t *name, *icon; };
const NavItem kNav[] = {
    { P_HOME, P_HOME, L"Home", L"\uE80F" },       { P_COLOR, P_COLOR, L"Color", L"\uE790" }, { P_CROSS, P_FPS, L"Overlay", nullptr },
    { P_GAMES, P_RES, L"Games", L"\uE7FC" },      { P_RUST, P_RUST, L"Rust", nullptr },      { P_BASS, P_BASS, L"Sound", L"\uE767" },
    { P_RGB, P_RGB, L"Hardware", L"\uE950" },     { P_OPTIMIZE, P_OPTIMIZE, L"Optimize", L"\uEC4A" }, { P_SETTINGS, P_SETTINGS, L"Settings", L"\uE713" },
};

void OverlayTabs(gp::Graphics& gr) { Tabs(gr, kX0 + 114, { L"Crosshair", L"FPS" }, g.page == P_FPS, [](int i) { SetPage(i ? P_FPS : P_CROSS); }); }
void GameTabs(gp::Graphics& gr) { Tabs(gr, kX0 + 98, { L"Configs", L"Resolution" }, g.page == P_RES, [](int i) { SetPage(i ? P_RES : P_GAMES); }); }

// A holosight's ring and dot.
void HoloIcon(gp::Graphics& gr, float cx, float cy, const gp::Color& c) {
    gp::Pen p(c, 1.7f);
    gr.DrawEllipse(&p, cx - 8, cy - 8, 16.0f, 16.0f);
    gp::SolidBrush b(c);
    gr.FillEllipse(&b, cx - 2, cy - 2, 4.0f, 4.0f);
}

// Rust's real logo, read from the installed game's own exe, so its artwork isn't part of this app. Null without Rust.
gp::Bitmap* RustLogo() {
    if (g.rustLogoTried) return g.rustLogo.get();
    g.rustLogoTried = true;
    std::wstring exe = RustConfigPath();                     // ...\Rust\cfg\client.cfg
    for (int i = 0; i < 2 && !exe.empty(); ++i) exe.resize(std::min(exe.size(), exe.find_last_of(L'\\')));
    if (exe.empty()) return nullptr;
    HICON icon = nullptr;
    if (SHDefExtractIconW((exe + L"\\RustClient.exe").c_str(), 0, 0, &icon, nullptr, 256) != S_OK || !icon) return nullptr;
    gp::Bitmap big(icon);
    const int px = S(22);
    auto fit = std::make_unique<gp::Bitmap>(px, px, PixelFormat32bppPARGB);
    {
        gp::Graphics to(fit.get());
        to.SetInterpolationMode(gp::InterpolationModeHighQualityBicubic);
        to.SetPixelOffsetMode(gp::PixelOffsetModeHalf);
        gp::ImageAttributes edge;
        edge.SetWrapMode(gp::WrapModeTileFlipXY);            // no pale rim
        to.DrawImage(&big, gp::Rect(0, 0, px, px), 0, 0, (int)big.GetWidth(), (int)big.GetHeight(), gp::UnitPixel, &edge);
    }
    DestroyIcon(icon);
    if (fit->GetLastStatus() == gp::Ok) g.rustLogo = std::move(fit);
    return g.rustLogo.get();
}

void DrawSidebar(gp::Graphics& gr) {
    {   // a click on the logo plays the opening again
        const gp::RectF r(24, -12, 52, 50);
        const float hot = Hot(NextId(), r);
        MeterLook look;
        for (float& b : look.blades) b = hot;
        for (float& l : look.lights) l = std::max(l, hot);
        DrawMeter(gr, 50, 13, 22, look);
        AddHit(r, [] { PlayIntro(); StartPage(false); ShowEdits(); Redraw(); });
    }
    const gp::RectF rail(12, 46, 76, kH - 60);
    FillRound(gr, rail, 18, WithAlpha(pal::card, 235));
    StrokeRound(gr, rail, 18, pal::cardLine);

    constexpr float itemH = 58;
    const int count = (int)std::size(kNav);
    auto rowY = [&](int i) { return i == count - 1 ? rail.GetBottom() - itemH - 6 : rail.Y + 6 + i * itemH; };
    int open = 0;
    for (int i = 0; i < count; ++i) if (kNav[i].first == g.page || kNav[i].second == g.page) open = i;
    {   // the highlight glides to the open page
        const gp::RectF r(rail.X + 6, Animate(AnimKey(7, 0, 0, true), rowY(open), 340), rail.Width - 12, itemH - 4);
        FillRound(gr, r, 13, WithAlpha(pal::accentA, g.theme.light ? 40 : 30));
        FillRound(gr, gp::RectF(rail.X - 1.5f, r.Y + 14, 3, r.Height - 28), 1.5f, pal::accentA);
    }
    for (int i = 0; i < count; ++i) {
        const gp::RectF r(rail.X + 6, rowY(i), rail.Width - 12, itemH - 4);
        const int id = NextId();
        const float h = Hot(id, r, true), s = Animate(AnimKey(8, 0, (float)i, true), open == i ? 1.0f : 0.0f, 260);
        if (h * (1 - s) > 0.01f) FillRound(gr, r, 13, WithAlpha(pal::over, (int)(200 * h * (1 - s))));
        Ripple(gr, r, 13);
        const gp::Color c = Lerp(Lerp(pal::muted, pal::text, h), pal::text, s), ic = Lerp(c, pal::accentText, s);
        const float cx = r.X + r.Width / 2, cy = r.Y + 19 - 1.5f * h;
        if (kNav[i].icon) Text(gr, kNav[i].icon, g.fIcon.get(), ic, gp::RectF(cx - 20, cy - 14, 40, 28), 1);
        else if (gp::Bitmap* logo = kNav[i].first == P_RUST ? RustLogo() : nullptr) gr.DrawImage(logo, cx - 11, cy - 11, 22.0f, 22.0f);
        else if (kNav[i].first == P_RUST) HoloIcon(gr, cx, cy, ic);
        else CrosshairIcon(gr, cx, cy, ic);
        Text(gr, kNav[i].name, g.fNav.get(), c, gp::RectF(r.X - 4, r.Y + 33, r.Width + 8, 16), 1);
        AddHit(r, [i, open] { if (i != open) SetPage(kNav[i].first); });
    }
    gr.SetTransform(g.base.get());
}

// Power's state, minimize and close, in our own title bar.
void DrawCaption(gp::Graphics& gr) {
    {
        const gp::RectF r(kW - 92 - 74, -kTop + 5, 62, 24);
        const int id = NextId();
        const float h = Hot(id, r, true), lit = Animate(AnimKey(9, 0, 0, true), g.cfg.enabled ? 1.0f : 0.0f, 300);
        FillRound(gr, r, 12, Lerp(pal::card, pal::over, h));
        StrokeRound(gr, r, 12, Lerp(pal::cardLine, pal::on, lit * 0.75f));
        gp::SolidBrush dot(Lerp(pal::faint, pal::on, lit));
        gr.FillEllipse(&dot, r.X + 12, r.Y + 8.5f, 7.0f, 7.0f);
        Text(gr, g.cfg.enabled ? L"On" : L"Off", g.fSmall.get(), Lerp(pal::muted, pal::text, lit), gp::RectF(r.X + 23, r.Y, 36, r.Height));
        AddHit(r, [] { ToggleEnabled(); }, nullptr, -1, L"Power: turns your colors, crosshair and game configs on or off.");
    }
    for (int i = 0; i < 2; ++i) {
        const gp::RectF r(kW - 92 + i * 46, -kTop, 46, 34);
        const int id = NextId();
        const float h = Hot(id, r, true);
        const gp::Color over = i ? gp::Color(255, 216, 44, 60) : pal::over;
        gp::SolidBrush b(WithAlpha(over, (int)(255 * h)));
        gr.FillRectangle(&b, r);
        gp::Pen p(Lerp(pal::muted, i ? gp::Color(255, 255, 255, 255) : pal::text, h), 1.2f);
        const float cx = r.X + 23, cy = r.Y + 17;
        if (i) { gr.DrawLine(&p, cx - 4.5f, cy - 4.5f, cx + 4.5f, cy + 4.5f); gr.DrawLine(&p, cx - 4.5f, cy + 4.5f, cx + 4.5f, cy - 4.5f); }
        else gr.DrawLine(&p, cx - 5, cy, cx + 5, cy);
        AddHit(r, [i] { PostMessageW(g.hwnd, i ? WM_CLOSE : WM_SYSCOMMAND, i ? 0 : SC_MINIMIZE, 0); });
    }
}

// The line under the page stays empty until there is something to say: a problem, or what the thing under the mouse does.
void DrawFooter(gp::Graphics& gr, const std::wstring& problem = {}) {
    BeginBlock(gr, gp::RectF(kSide + 4, kH - 40, kW - kSide - 8, 28));
    const Hit* hot = (g.hotId >= 0 && g.hotId < (int)g.hits.size()) ? &g.hits[(size_t)g.hotId] : nullptr;
    const std::wstring& bad = problem.empty() ? g.message : problem;
    if (hot && hot->tip) Text(gr, hot->tip, g.fSmall.get(), pal::muted, gp::RectF(kX0, kH - 38, kX1 - kX0, 24));
    else if (!bad.empty()) Text(gr, bad, g.fSmall.get(), pal::warn, gp::RectF(kX0, kH - 38, kX1 - kX0, 24));
}

// The switch at the top right of a page.
void TopSwitch(gp::Graphics& gr, const wchar_t* label, bool on, std::function<void()> click, const wchar_t* tip = nullptr) {
    const gp::RectF r(kX1 - 250, 26, 250, 36);
    const int id = NextId();
    Text(gr, label, g.fLabel.get(), pal::soft, gp::RectF(r.X, r.Y, r.Width - 52, r.Height), 2);
    DrawToggle(gr, r.GetRight() - 40, r.Y + 7, on, IsHot(id));
    AddHit(r, std::move(click), nullptr, -1, tip);
}

// A row with a title, a short explanation and a switch.
void SwitchRow(gp::Graphics& gr, const gp::RectF& row, const std::wstring& title, const std::wstring& text, bool on, std::function<void()> click, const wchar_t* tip = nullptr) {
    const int id = NextId();
    RowHot(gr, row, id);
    const float y = row.Y + row.Height / 2 - (text.empty() ? 10 : 20);
    Text(gr, title, g.fLabel.get(), pal::text, gp::RectF(row.X + 10, y, row.Width - 70, 20));
    if (!text.empty()) Text(gr, text, g.fSmall.get(), pal::muted, gp::RectF(row.X + 10, y + 21, row.Width - 70, 18));
    DrawToggle(gr, row.GetRight() - 48, row.Y + row.Height / 2 - 11, on, IsHot(id));
    AddHit(row, std::move(click), nullptr, -1, tip);
}

// What is going on right now: a dot, a headline and a sentence.
void Status(gp::Graphics& gr, const gp::RectF& r, const gp::Color& dotColor, const std::wstring& head, const std::wstring& text) {
    gp::SolidBrush dot(dotColor);
    gr.FillEllipse(&dot, r.X + 19, r.Y + 22.0f, 9.0f, 9.0f);
    Text(gr, head, g.fCard.get(), pal::text, gp::RectF(r.X + 38, r.Y + 14, r.Width - 56, 25));
    Text(gr, text, g.fSmall.get(), pal::muted, gp::RectF(r.X + 18, r.Y + 46, r.Width - 36, r.Height - 54), 0, true);
}
// --------------------------------------------------------------- HOME ----

constexpr float kPowerX = (kX0 + kX1) / 2, kPowerY = 258, kPowerR = 116;

float AnimElapsed() { return g.animStart ? (float)(GetTickCount64() - g.animStart) : 1e9f; }

float PowerLevel() {
    const float e = AnimElapsed();
    if (!g.motion) return g.cfg.enabled ? 1.0f : 0.0f;
    if (g.animOn) return g.cfg.enabled ? EaseInOut(e / 900.0f) : 0.0f;
    return g.cfg.enabled ? 1.0f : 1 - EaseOut(e / 520.0f);
}

bool AnimRunning() { return g.motion && AnimElapsed() < 1500.0f; }

bool BreathingWanted() {
    return g.motion && g.page == P_HOME && g.cfg.enabled && IsWindowVisible(g.hwnd) && !IsIconic(g.hwnd) && GetForegroundWindow() == g.hwnd;
}

bool FramesWanted() {
    return (g.animating || AnimRunning() || Transitioning() || IntroRunning()) && IsWindowVisible(g.hwnd) && !IsIconic(g.hwnd);
}

// The message loop draws frames as fast as the screen shows them; the timer takes over inside menus and message boxes.
void EnsureAnimTimer() {
    if (!g.hwnd) return;
    const UINT ms = FramesWanted() ? 15 : BreathingWanted() ? 33 : 0;
    if (ms == g.animTimer) return;
    g.animTimer = ms;
    if (ms) SetTimer(g.hwnd, TIMER_ANIM, ms, nullptr);
    else KillTimer(g.hwnd, TIMER_ANIM);
}

void DrawPower(gp::Graphics& gr, float cx, float cy, float R0) {
    const float p = PowerLevel();
    const float now = (float)std::fmod(NowMs(), 360000.0);
    const float breathe = g.cfg.enabled && g.motion ? 0.5f + 0.5f * std::sin(now / 1000.0f * 2.2f) : 0.0f;
    if (!g.powerOnly) g.powerId = NextId();
    const float h = Hot(g.powerId, gp::RectF(cx, cy, 0, 0)), R = R0 + 3 * h;

    // soft glow
    if (p > 0.01f) {
        constexpr int n = 8;                                 // one gradient, fading outwards like light does
        const float out = R + 58 + breathe * 5;
        gp::Color colors[n + 1];
        gp::REAL at[n + 1];
        for (int k = 0; k < n; ++k) {
            const float u = k / (n - 1.0f);                  // 0 = outer edge, 1 = at the ring
            colors[k] = WithAlpha(Lerp(pal::accentB, pal::accentA, u), (int)(p * 118 * u * u * (0.75f + 0.25f * breathe)));
            at[k] = u * (1 - (R - 6) / out);
        }
        colors[n] = colors[n - 1];
        at[n] = 1;
        gp::GraphicsPath halo;
        halo.AddEllipse(cx - out, cy - out, 2 * out, 2 * out);
        gp::PathGradientBrush light(&halo);
        light.SetCenterPoint(gp::PointF(cx, cy));
        light.SetInterpolationColors(colors, at, n + 1);
        gr.FillPath(&light, &halo);
    }
    // ripples and sparks when turning on
    if (g.animOn && g.cfg.enabled && AnimRunning()) {
        const float e = AnimElapsed();
        for (int k = 0; k < 4; ++k) {
            const float rt = e / 1200.0f - k * 0.13f;
            if (rt <= 0 || rt >= 1) continue;
            const float rr = R + EaseOut(rt) * 96.0f;
            gp::Pen pen(WithAlpha(Lerp(pal::accentA, pal::accentB, rt), (int)((1 - rt) * (1 - rt) * 190)), 3.0f * (1 - rt) + 0.5f);
            gr.DrawEllipse(&pen, cx - rr, cy - rr, 2 * rr, 2 * rr);
        }
        for (int k = 0; k < 22; ++k) {
            const float st = Clamp01((e - 120 - (k * 37 % 170)) / 900.0);
            if (st <= 0 || st >= 1) continue;
            const float a = k * 0.2856f + (k % 3) * 0.1f, dist = R + 6 + EaseOut(st) * (44 + (k * 53 % 46)), sz = (2.2f + k % 3) * (1 - st);
            gp::SolidBrush b(WithAlpha(Lerp(pal::accentA, pal::accentB, (k % 5) / 4.0f), (int)(230 * (1 - st))));
            gr.FillEllipse(&b, cx + std::cos(a) * dist - sz, cy + std::sin(a) * dist - sz, 2 * sz, 2 * sz);
        }
    }

    // base disc
    gp::GraphicsPath disc;
    disc.AddEllipse(cx - R, cy - R, 2 * R, 2 * R);
    gp::PathGradientBrush pgb(&disc);
    pgb.SetCenterPoint(gp::PointF(cx, cy - R * 0.35f));
    pgb.SetCenterColor(Lerp(Lerp(pal::item, pal::over, h), Lerp(pal::over, pal::accentA, 0.22f), p));
    gp::Color surround[1] = { pal::side };
    INT cnt = 1;
    pgb.SetSurroundColors(surround, &cnt);
    gr.FillEllipse(&pgb, cx - R, cy - R, 2 * R, 2 * R);

    // ring track + progress arc, whose colors slowly travel around it
    const float rr = R - 9;
    gp::Pen trackPen(pal::track, 9.0f);
    gr.DrawEllipse(&trackPen, cx - rr, cy - rr, 2 * rr, 2 * rr);
    if (p > 0.002f) {
        const float turn = 0.785f + (g.motion ? now / 1000.0f * 0.5f : 0.0f), gx = std::cos(turn) * (R + 2), gy = std::sin(turn) * (R + 2);
        gp::LinearGradientBrush lgb(gp::PointF(cx - gx, cy - gy), gp::PointF(cx + gx, cy + gy), pal::accentA, pal::accentB);
        gp::Pen arc(&lgb, 9.0f);
        if (p >= 0.999f) gr.DrawEllipse(&arc, cx - rr, cy - rr, 2 * rr, 2 * rr);
        else {
            arc.SetStartCap(gp::LineCapRound);
            arc.SetEndCap(gp::LineCapRound);
            gr.DrawArc(&arc, cx - rr, cy - rr, 2 * rr, 2 * rr, -90.0f, 360.0f * p);
        }
    }
    gp::Pen inner(WithAlpha(pal::cardLine, 200), 1.0f);
    gr.DrawEllipse(&inner, cx - R + 20, cy - R + 20, 2 * R - 40, 2 * R - 40);

    // icon + label
    Text(gr, L"\uE7E8", g.fIconBig.get(), Lerp(Lerp(pal::muted, pal::soft, h), pal::text, p), gp::RectF(cx - 60, cy - 66, 120, 72), 1);
    Text(gr, L"P O W E R", g.fPower.get(), Lerp(pal::muted, pal::text, p), gp::RectF(cx - 90, cy + 10, 180, 24), 1);
    Text(gr, g.cfg.enabled ? L"ON" : L"OFF", g.fSmall.get(), Lerp(pal::faint, pal::on, p), gp::RectF(cx - 60, cy + 36, 120, 20), 1);
    if (!g.powerOnly) AddHit(gp::RectF(cx - R0, cy - R0, 2 * R0, 2 * R0), [] { ToggleEnabled(); });
}

void HomeTile(gp::Graphics& gr, const gp::RectF& r0, const wchar_t* icon, bool crossIcon, const std::wstring& title,
              const std::wstring& value, int toggle /*-1 none, 0 off, 1 on*/, std::function<void()> click) {
    const int id = NextId();
    const float h = Hot(id, r0);
    BeginBlock(gr, gp::RectF(r0.X - 4, r0.Y - 6, r0.Width + 8, r0.Height + 12));
    gp::RectF r = r0;
    r.Y -= 3 * h;                                            // lifts under the mouse
    if (h > 0.01f) for (int k = 3; k >= 1; --k) FillRound(gr, gp::RectF(r.X - k, r.Y + 2 * k, r.Width + 2 * k, r.Height), 16, gp::Color((BYTE)(18 * h), 0, 0, 0));
    FillRound(gr, r, 16, Lerp(pal::card, pal::itemHot, h));
    StrokeRound(gr, r, 16, Lerp(pal::cardLine, pal::accentA, h * 0.7f));
    Ripple(gr, r, 16);
    gp::RectF ic(r.X + 16, r.Y + 16, 36, 36);
    gp::LinearGradientBrush tint(gp::RectF(ic.X - 1, ic.Y - 1, 38, 38), WithAlpha(pal::accentA, 70), WithAlpha(pal::accentB, 34), gp::LinearGradientModeForwardDiagonal);
    FillRound(gr, ic, 11, tint);
    if (crossIcon) CrosshairIcon(gr, ic.X + 18, ic.Y + 18, pal::accentText);
    else Text(gr, icon, g.fIcon.get(), pal::accentText, ic, 1);
    Text(gr, title, g.fLabel.get(), pal::text, gp::RectF(r.X + 64, r.Y + 14, r.Width - 120, 20));
    Text(gr, value, g.fSmall.get(), pal::muted, gp::RectF(r.X + 64, r.Y + 34, r.Width - 120, 18));
    if (toggle >= 0) DrawToggle(gr, r0.GetRight() - 54, r0.Y + 23, toggle == 1, h > 0.5f);
    else Text(gr, L"\uE76C", g.fIconSm.get(), Lerp(pal::faint, pal::text, h), gp::RectF(r.GetRight() - 40 + 3 * h, r.Y, 20, r.Height), 1);
    AddHit(r0, std::move(click));
}

// What Windows says about the display. Asking takes too long to do it for every frame.
struct ScreenInfo {
    std::wstring dev;
    double read = -1e9;
    DisplayMode cur{};
    int scaling = 0;
    decltype(ListResolutions(std::wstring())) sizes;
    decltype(ListModes(std::wstring())) modes;
} screenInfo;

const ScreenInfo& Screen() {
    ScreenInfo& s = screenInfo;
    const std::wstring dev = TargetDevice(g.cfg.monitor);
    if (dev != s.dev || g.now - s.read > 60000) { s.sizes = ListResolutions(dev); s.modes = ListModes(dev); s.read = g.now; s.dev = dev; CurrentMode(dev, s.cur); s.scaling = CurrentScaling(dev); }
    return s;
}

void DrawHome(gp::Graphics& gr) {
    PageTitle(gr, L"Home", g.cfg.enabled ? L"Everything is on, even with this window closed." : L"Press Power to turn everything on.");

    const float cx = kPowerX;
    BeginBlock(gr, gp::RectF(kPowerX - 240, kPowerY - 165, 480, 345));
    DrawPower(gr, kPowerX, kPowerY, kPowerR);
    BeginBlock(gr, gp::RectF(cx - 160, 420, 320, 70));

    std::wstring prof = Sel().name;
    const int gi = ActiveGame();
    if (g.cfg.enabled && g.appliedProfile >= 0 && g.appliedProfile != g.cfg.selected && gi >= 0)
        prof += L"   (" + g.cfg.profiles[(size_t)g.appliedProfile].name + L" for " + g.cfg.games[(size_t)gi].exe + L")";
    Chip(gr, gp::RectF(cx - 130, 440, 260, 38), prof, [](const gp::RectF& r) { ShowProfilePickMenu(r); }, true);

    const float tw = (kX1 - kX0 - 32) / 3, ty = 520;
    const CrosshairSettings& c = g.cfg.crosshair;
    HomeTile(gr, gp::RectF(kX0, ty, tw, 68), nullptr, true, L"Crosshair", c.enabled ? L"Showing" : L"Hidden",
             c.enabled ? 1 : 0, [] { ToggleCrosshair(); });
    HomeTile(gr, gp::RectF(kX0 + tw + 16, ty, tw, 68), L"", false, L"Game configs",
             std::to_wstring(g.cfg.games.size()) + (g.cfg.games.size() == 1 ? L" game" : L" games") + (g.cfg.autoSwitch ? L" · auto" : L" · paused"),
             g.cfg.autoSwitch ? 1 : 0, [] { ToggleAutoSwitch(); });
    const DisplayMode cur = Screen().cur;
    HomeTile(gr, gp::RectF(kX0 + 2 * (tw + 16), ty, tw, 68), L"", false, L"Resolution",
             std::to_wstring(cur.w) + L"×" + std::to_wstring(cur.h) + L" · " + std::to_wstring(cur.hz) + L" Hz", -1, [] { SetPage(P_RES); });

    DrawFooter(gr);
}

// -------------------------------------------------------------- COLOR ----

void FitNameEdit() {
    float w = 360;
    if (GetFocus() != g.name) {
        if (HDC dc = GetDC(g.name)) {
            HGDIOBJ old = SelectObject(dc, g.nameFont);
            std::wstring t = WindowText(g.name);
            SIZE sz{};
            GetTextExtentPoint32W(dc, t.c_str(), (int)t.size(), &sz);
            SelectObject(dc, old);
            ReleaseDC(g.name, dc);
            w = std::min(sz.cx / g.sc + 6, 360.0f);
        }
    }
    SetWindowPos(g.name, nullptr, 0, 0, S(w), S(38), SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

void DrawSliderCard(gp::Graphics& gr, const gp::RectF& r, const wchar_t* title, std::vector<int> fields, int columns = 1) {
    CardFrame(gr, r, title);
    bool anyChanged = false;
    for (int i : fields) if (Sel().s.*kFields[i].member != kFields[i].def) anyChanged = true;
    if (anyChanged) {
        gp::RectF rr(r.GetRight() - 70, r.Y + 12, 54, 24);
        const int id = NextId();
        if (IsHot(id)) FillRound(gr, rr, 8, pal::item);
        Text(gr, L"Reset", g.fSmall.get(), IsHot(id) ? pal::text : pal::muted, rr, 1);
        AddHit(rr, [fields] {
            for (int i : fields) Sel().s.*kFields[i].member = kFields[i].def;
            ApplyCurrent();
            Redraw();
            ScheduleSave();
        });
    }
    const float gap = 28, w = (r.Width - 44 - (columns - 1) * gap) / columns;
    for (int k = 0; k < (int)fields.size(); ++k) {
        const float x = r.X + 22 + k % columns * (w + gap);
        ColorSlider(gr, x, x + w, r.Y + 50 + k / columns * 54, fields[(size_t)k]);
    }
}

void DrawProfilesCard(gp::Graphics& gr, const gp::RectF& r) {
    CardFrame(gr, r, L"Profiles");
    {
        gp::RectF nb(r.GetRight() - 84, r.Y + 12, 68, 24);
        const int id = NextId();
        if (IsHot(id)) FillRound(gr, nb, 8, pal::item);
        Text(gr, L"+  New", g.fSmall.get(), IsHot(id) ? pal::text : pal::accentText, nb, 1);
        AddHit(nb, [] { NewProfile(nullptr); });
    }
    const int n = (int)g.cfg.profiles.size(), visible = 5;
    g.profScroll = std::clamp(g.profScroll, 0, std::max(0, n - visible));
    ScrollView list(gr, 20, g.profScroll, n, visible, 40, gp::RectF(r.X + 8, r.Y + 50, r.Width - 16, 200));
    float y = list.y;
    for (int i = list.first; i < list.first + list.count; ++i, y += 40) {
        gp::RectF row(r.X + 12, y, r.Width - 24, 36);
        const int id = NextId();
        const bool sel = i == g.cfg.selected;
        const float lit = Animate(AnimKey(22, row.X, row.Y), sel ? 1.0f : 0.0f, 240);
        if (lit < 1) RowHot(gr, row, id);
        if (lit > 0.01f) { FillRound(gr, row, 10, WithAlpha(pal::sel, (int)(255 * lit))); StrokeRound(gr, row, 10, WithAlpha(pal::accentA, (int)(90 * lit))); }
        Text(gr, g.cfg.profiles[(size_t)i].name, g.fBody.get(), sel ? pal::text : pal::soft, gp::RectF(row.X + 12, row.Y, row.Width - 80, row.Height));
        if (g.cfg.enabled && i == g.appliedProfile) {
            gp::SolidBrush dot(pal::on);
            gr.FillEllipse(&dot, row.GetRight() - 50, row.Y + 14.5f, 7.0f, 7.0f);
        }
        if (i < 9) Text(gr, std::to_wstring(i + 1), g.fSmall.get(), pal::faint, gp::RectF(row.GetRight() - 34, row.Y, 22, row.Height), 1);
        AddHit(row, [i] { g.overrideProfile = -1; if (i != g.cfg.selected) SelectProfile(i); }, [i] { ShowProfileMenu(i); });
    }
    list.End();
    if (n > visible) {
        const float trackH = visible * 40.0f - 4, th = trackH * visible / n, ty = r.Y + 50 + (trackH - th) * Animate(AnimKey(21, r.X, r.Y), (float)g.profScroll, 240) / (n - visible);
        FillRound(gr, gp::RectF(r.GetRight() - 7, r.Y + 50, 3, trackH), 1.5f, pal::itemHot);
        FillRound(gr, gp::RectF(r.GetRight() - 7, ty, 3, th), 1.5f, pal::track);
    }
}

void DrawColor(gp::Graphics& gr) {
    // Profile name is a real EDIT control at (kX0, 22); draw hover / focus underline and pencil.
    BeginBlock(gr, gp::RectF(kSide + 4, 12, kW - kSide - 8, 78), true);
    if (g.editsPending) Text(gr, Sel().name, g.fTitle.get(), pal::text, gp::RectF(kX0 - 4, 22, 500, 38));
    const bool focused = GetFocus() == g.name;
    const bool editable = g.cfg.selected != 0;
    if (editable) {
        float nameW = 0;
        if (HDC dc = GetDC(g.name)) {
            HGDIOBJ old = SelectObject(dc, g.nameFont);
            std::wstring t = WindowText(g.name);
            SIZE sz{};
            GetTextExtentPoint32W(dc, t.c_str(), (int)t.size(), &sz);
            SelectObject(dc, old);
            ReleaseDC(g.name, dc);
            nameW = std::min(sz.cx / g.sc, 360.0f);
        }
        const int id = NextId();
        if (focused) {
            gp::Pen p(pal::accentA, 2.0f);
            gr.DrawLine(&p, kX0, 62.0f, kX0 + 360, 62.0f);
        } else {
            Text(gr, L"", g.fIconSm.get(), IsHot(id) ? pal::text : pal::faint, gp::RectF(kX0 + nameW + 12, 31, 20, 22));
        }
        AddHit(gp::RectF(kX0 + nameW + 4, 24, 36, 36), [] { SetFocus(g.name); SendMessageW(g.name, EM_SETSEL, 0, -1); });
    }
    std::wstring sub;
    gp::Color subColor = pal::muted;
    if (g.cfg.enabled && g.appliedProfile == g.cfg.selected) { sub = L"Active now"; subColor = pal::on; }
    else if (g.cfg.enabled && g.appliedProfile >= 0) sub = L"Selected · a game config is using " + g.cfg.profiles[(size_t)g.appliedProfile].name + L" right now";
    else sub = L"Power is off, so this isn't applied yet";
    if (subColor.GetValue() == pal::on.GetValue()) {
        gp::SolidBrush dot(pal::on);
        gr.FillEllipse(&dot, kX0 + 1, 72.5f, 7.0f, 7.0f);
        Text(gr, sub, g.fSmall.get(), subColor, gp::RectF(kX0 + 14, 67, 400, 18));
    } else {
        Text(gr, sub, g.fSmall.get(), subColor, gp::RectF(kX0, 67, 560, 18));
    }

    DrawSliderCard(gr, gp::RectF(kLX, 100, kCW, 272), L"Picture", { 8, 9, 0, 1 });
    DrawProfilesCard(gr, gp::RectF(kRX, 100, kCW, 272));
    if (g.colorMore) {
        DrawSliderCard(gr, gp::RectF(kX0, 388, kX1 - kX0, 218), L"Fine tuning", { 2, 3, 4, 10, 5, 6, 7 }, 3);
        const gp::RectF t(kX0 + 118, 399, 28, 28);
        Text(gr, L"\uE70E", g.fIconSm.get(), Lerp(pal::muted, pal::text, Hot(NextId(), t)), t, 1);
        AddHit(t, [] { g.colorMore = false; Redraw(); });
    } else {
        const gp::RectF r(kX0, 388, kX1 - kX0, 56);
        CardFrame(gr, r, nullptr);
        const int id = NextId();
        RowHot(gr, gp::RectF(r.X + 4, r.Y + 4, r.Width - 8, r.Height - 8), id);
        Text(gr, L"Fine tuning", g.fCard.get(), pal::text, gp::RectF(r.X + 18, r.Y, 200, r.Height));
        Text(gr, L"Gamma, shadows, temperature, hue and RGB", g.fSmall.get(), pal::muted, gp::RectF(r.X + 130, r.Y, 400, r.Height));
        Text(gr, L"\uE70D", g.fIconSm.get(), pal::muted, gp::RectF(r.GetRight() - 44, r.Y, 24, r.Height), 1);
        AddHit(r, [] { g.colorMore = true; Redraw(); });
    }
    DrawFooter(gr);
}

// ---------------------------------------------------------- CROSSHAIR ----

void DrawPreviewScene(gp::Graphics& gr, const gp::RectF& r) {
    gp::GraphicsPath clip;
    RoundPath(clip, r, 10);
    gr.SetClip(&clip);
    gp::LinearGradientBrush sky(gp::RectF(r.X, r.Y, r.Width, r.Height * 0.6f), gp::Color(255, 74, 96, 128), gp::Color(255, 160, 150, 140), gp::LinearGradientModeVertical);
    gr.FillRectangle(&sky, r.X, r.Y, r.Width, r.Height * 0.6f);
    gp::LinearGradientBrush ground(gp::RectF(r.X, r.Y + r.Height * 0.6f, r.Width, r.Height * 0.4f), gp::Color(255, 92, 80, 64), gp::Color(255, 52, 46, 40), gp::LinearGradientModeVertical);
    gr.FillRectangle(&ground, r.X, r.Y + r.Height * 0.6f - 1, r.Width, r.Height * 0.4f + 1);
    gp::SolidBrush wall(gp::Color(255, 120, 104, 84)), wall2(gp::Color(255, 96, 84, 70)), dark(gp::Color(255, 40, 36, 34));
    gr.FillRectangle(&wall, r.X + r.Width * 0.06f, r.Y + r.Height * 0.32f, r.Width * 0.26f, r.Height * 0.3f);
    gr.FillRectangle(&wall2, r.X + r.Width * 0.66f, r.Y + r.Height * 0.22f, r.Width * 0.3f, r.Height * 0.4f);
    gr.FillRectangle(&dark, r.X + r.Width * 0.74f, r.Y + r.Height * 0.4f, r.Width * 0.07f, r.Height * 0.22f);
    gr.ResetClip();
}

void DrawCrosshairPage(gp::Graphics& gr) {
    PageTitle(gr, L"Overlay", L"A crosshair on your screen, not in the game.");
    OverlayTabs(gr);
    CrosshairSettings& c = g.cfg.crosshair;
    TopSwitch(gr, L"Show crosshair", c.enabled, [] { ToggleCrosshair(); }, L"Ctrl+Alt+X does the same, anywhere.");

    // STYLE card
    gp::RectF sc(kLX, 100, kCW, 506);
    CardFrame(gr, sc, L"Style");
    static const wchar_t* styleNames[] = { L"Cross", L"With dot", L"Dot", L"Circle", L"T" };
    const float tx0 = sc.X + 20, tw = (sc.Width - 40 - 4 * 8) / 5;
    for (int s = 0; s < 5; ++s) {
        gp::RectF t(tx0 + s * (tw + 8), sc.Y + 44, tw, 66);
        const int id = NextId();
        const bool sel = c.style == s;
        FillRound(gr, t, 10, sel ? pal::sel : IsHot(id) ? pal::itemHot : pal::item);
        if (sel) StrokeRound(gr, t, 10, pal::accentA, 1.5f);
        CrosshairSettings mini = c;
        mini.style = s;
        mini.length = 6; mini.gap = 3; mini.thickness = 2; mini.dot = 3; mini.circle = 8; mini.outline = 1; mini.opacity = 100;
        DrawCrosshair(gr, t.X + t.Width / 2, t.Y + 26, mini, 1.0f);
        Text(gr, styleNames[s], g.fSmall.get(), sel ? pal::text : pal::muted, gp::RectF(t.X, t.Y + 44, t.Width, 18), 1);
        AddHit(t, [s] { g.cfg.crosshair.style = s; UpdateCrosshair(); Redraw(); ScheduleSave(); });
    }

    Text(gr, L"Color", g.fSection.get(), pal::soft, gp::RectF(sc.X + 20, sc.Y + 124, 200, 18));
    static const unsigned swatches[] = { 0x00FF78, 0x22D3EE, 0xFF3DF0, 0xFF3B3B, 0xFFE600, 0xFFFFFF, 0xFF8A00, 0x8B5CF6 };
    for (int k = 0; k < 8; ++k) {
        const float x = sc.X + 22 + k * 38, y = sc.Y + 150;
        const unsigned col = swatches[k];
        const int id = NextId();
        const bool sel = (c.color & 0xFFFFFF) == col;
        if (sel || IsHot(id)) {
            gp::Pen ring(sel ? pal::text : pal::muted, 2.0f);
            gr.DrawEllipse(&ring, x - 3, y - 3, 32.0f, 32.0f);
        }
        gp::SolidBrush b(gp::Color(255, (BYTE)(col >> 16), (BYTE)(col >> 8), (BYTE)col));
        gr.FillEllipse(&b, x, y, 26.0f, 26.0f);
        AddHit(gp::RectF(x - 4, y - 4, 34, 34), [col] { g.cfg.crosshair.color = col; UpdateCrosshair(); Redraw(); ScheduleSave(); });
    }

    // Shape sliders depend on the style
    const float x0 = sc.X + 22, x1 = sc.GetRight() - 22;
    float y = sc.Y + 200;
    auto px = [](int v) { return std::to_wstring(v) + L" px"; };
    const bool arms = c.style == 0 || c.style == 1 || c.style == 4;
    if (arms) {
        Slider(gr, x0, x1, y, L"Length", &c.length, 1, 40, 8, px(c.length), 1, L"How long each arm of the crosshair is."); y += 54;
        Slider(gr, x0, x1, y, L"Gap", &c.gap, 0, 20, 4, px(c.gap), 1, L"Space between the center and the arms."); y += 54;
    }
    if (c.style == 3) { Slider(gr, x0, x1, y, L"Circle size", &c.circle, 3, 40, 10, px(c.circle), 1, L"Radius of the circle."); y += 54; }
    if (arms || c.style == 3) { Slider(gr, x0, x1, y, L"Thickness", &c.thickness, 1, 10, 2, px(c.thickness), 1, L"Line thickness."); y += 54; }
    if (c.style == 1 || c.style == 2) { Slider(gr, x0, x1, y, L"Dot size", &c.dot, 1, 10, 2, px(c.dot), 1, L"Size of the center dot."); y += 54; }
    Slider(gr, x0, x1, y, L"Outline", &c.outline, 0, 3, 1, px(c.outline), 1, L"Black outline so the crosshair stays visible on bright backgrounds."); y += 54;
    Slider(gr, x0, x1, y, L"Opacity", &c.opacity, 10, 100, 100, std::to_wstring(c.opacity) + L"%", 1, L"How see-through the crosshair is.");

    // PREVIEW card
    gp::RectF pc(kRX, 100, kCW, 422);
    CardFrame(gr, pc, L"Preview");
    gp::RectF scene(pc.X + 16, pc.Y + 44, pc.Width - 32, pc.Height - 60);
    DrawPreviewScene(gr, scene);
    gr.SetPixelOffsetMode(gp::PixelOffsetModeNone);
    DrawCrosshair(gr, std::floor(scene.X + scene.Width / 2), std::floor(scene.Y + scene.Height / 2), c, 2.0f);
    gr.SetPixelOffsetMode(gp::PixelOffsetModeHalf);

    // OPTIONS card
    gp::RectF oc(kRX, 538, kCW, 68);
    CardFrame(gr, oc, nullptr);
    SwitchRow(gr, gp::RectF(oc.X + 8, oc.Y + 6, oc.Width - 16, oc.Height - 12), L"Only in games", L"Shows it only in games you added under Games", c.onlyInGames,
              [] { g.cfg.crosshair.onlyInGames = !g.cfg.crosshair.onlyInGames; UpdateCrosshair(); Redraw(); ScheduleSave(); });
    DrawFooter(gr, c.enabled && !g.cfg.enabled ? L"Power is off, so the crosshair is hidden." : L"");
}

// -------------------------------------------------------------- GAMES ----

void ShowGameProfileMenu(int gi, const gp::RectF& r) {
    HMENU m = CreatePopupMenu();
    const std::wstring cur = g.cfg.games[(size_t)gi].profile;
    AppendMenuW(m, MF_STRING | (cur.empty() ? MF_CHECKED : 0), 1, L"Keep the activated profile");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    for (size_t i = 0; i < g.cfg.profiles.size(); ++i)
        AppendMenuW(m, MF_STRING | (g.cfg.profiles[i].name == cur ? MF_CHECKED : 0), 100 + (UINT)i, g.cfg.profiles[i].name.c_str());
    int cmd = Popup(m, r);
    if (cmd <= 0) return;
    g.cfg.games[(size_t)gi].profile = cmd >= 100 ? g.cfg.profiles[(size_t)cmd - 100].name : std::wstring();
    Sync();
    Redraw();
    ScheduleSave();
}

void ShowGameCrosshairMenu(int gi, const gp::RectF& r) {
    HMENU m = CreatePopupMenu();
    const int cur = g.cfg.games[(size_t)gi].crosshair;
    AppendMenuW(m, MF_STRING | (cur == 0 ? MF_CHECKED : 0), 1, L"Use the Crosshair tab setting");
    AppendMenuW(m, MF_STRING | (cur == 1 ? MF_CHECKED : 0), 2, L"Always on in this game");
    AppendMenuW(m, MF_STRING | (cur == 2 ? MF_CHECKED : 0), 3, L"Always off in this game");
    int cmd = Popup(m, r);
    if (cmd <= 0) return;
    g.cfg.games[(size_t)gi].crosshair = cmd - 1;
    Sync();
    Redraw();
    ScheduleSave();
}

void ShowGameResolutionMenu(int gi, const gp::RectF& r) {
    GameConfig& gc = g.cfg.games[(size_t)gi];
    auto res = ListResolutions(TargetDevice(g.cfg.monitor));
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING | (gc.resW == 0 ? MF_CHECKED : 0), 1, L"Keep desktop resolution");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    for (size_t i = 0; i < res.size() && i < 60; ++i) {
        std::wstring t = ModeText(res[i].w, res[i].h) + L"\t" + std::to_wstring(res[i].hz) + L" Hz";
        const bool sel = gc.resW == res[i].w && gc.resH == res[i].h;
        AppendMenuW(m, MF_STRING | (sel ? MF_CHECKED : 0), 100 + (UINT)i, t.c_str());
    }
    int cmd = Popup(m, r);
    if (cmd <= 0) return;
    if (cmd == 1) { gc.resW = gc.resH = gc.resHz = 0; }
    else { gc.resW = res[(size_t)cmd - 100].w; gc.resH = res[(size_t)cmd - 100].h; gc.resHz = 0; }
    Sync();
    Redraw();
    ScheduleSave();
}

void DrawGames(gp::Graphics& gr) {
    PageTitle(gr, L"Games", L"Settings that switch on by themselves in a game.");
    GameTabs(gr);
    Button(gr, gp::RectF(kX1 - 140, 28, 140, 38), L"Add game", [] { ShowAddGameMenu(gp::RectF(kX1 - 140, 28, 140, 38)); }, 1, L"");
    {
        gp::RectF r(kX1 - 326, 28, 176, 38);
        const int id = NextId();
        Text(gr, L"Auto-switch", g.fLabel.get(), pal::soft, gp::RectF(r.X, r.Y, 116, r.Height), 2);
        DrawToggle(gr, r.GetRight() - 50, r.Y + 8, g.cfg.autoSwitch, IsHot(id));
        AddHit(r, [] { ToggleAutoSwitch(); });
    }

    BeginBlock(gr, gp::RectF(kX0, 92, kX1 - kX0, 26));
    const float colProfile = 270, colCross = 470, colRes = 590;
    Text(gr, L"Game", g.fSection.get(), pal::muted, gp::RectF(kX0 + 20, 96, 200, 18));
    Text(gr, L"Color profile", g.fSection.get(), pal::muted, gp::RectF(kX0 + colProfile, 96, 180, 18));
    Text(gr, L"Crosshair", g.fSection.get(), pal::muted, gp::RectF(kX0 + colCross, 96, 110, 18));
    Text(gr, L"Resolution", g.fSection.get(), pal::muted, gp::RectF(kX0 + colRes, 96, 130, 18));

    const int n = (int)g.cfg.games.size(), visible = 7;
    g.gameScroll = std::clamp(g.gameScroll, 0, std::max(0, n - visible));
    if (n == 0) {
        gp::RectF e(kX0, 122, kX1 - kX0, 160);
        CardFrame(gr, e, nullptr);
        Text(gr, L"", g.fIconBig.get(), pal::faint, gp::RectF(e.X, e.Y + 16, e.Width, 70), 1);
        Text(gr, L"No games yet. Press Add game and pick its .exe.",
             g.fBody.get(), pal::muted, gp::RectF(e.X + 80, e.Y + 96, e.Width - 160, 50), 1, true);
    }
    ScrollView list(gr, 20, g.gameScroll, n, visible, 68, gp::RectF(kX0 - 2, 122, kX1 - kX0 + 4, 476));
    float y = list.y;
    for (int i = list.first; i < list.first + list.count; ++i, y += 68) {
        const GameConfig& gc = g.cfg.games[(size_t)i];
        gp::RectF row(kX0, y, kX1 - kX0, 60);
        const bool active = g.cfg.enabled && i == ActiveGame();
        BeginBlock(gr, row);
        FillRound(gr, row, 14, WithAlpha(pal::card, 235));
        StrokeRound(gr, row, 14, active ? WithAlpha(pal::on, 150) : pal::cardLine);
        gp::RectF ic(row.X + 14, row.Y + 12, 36, 36);
        FillRound(gr, ic, 9, pal::item);
        Text(gr, L"", g.fIcon.get(), active ? pal::on : pal::accentText, ic, 1);
        std::wstring title = gc.exe;
        Text(gr, title, g.fItem.get(), pal::text, gp::RectF(row.X + 62, row.Y + 9, colProfile - 72, 22));
        Text(gr, active ? L"Running now" : L"Not focused", g.fSmall.get(), active ? pal::on : pal::faint, gp::RectF(row.X + 62, row.Y + 30, colProfile - 72, 18));

        const std::wstring prof = gc.profile.empty() ? L"Keep activated" : gc.profile;
        Chip(gr, gp::RectF(row.X + colProfile, row.Y + 13, 186, 34), prof, [i](const gp::RectF& r) { ShowGameProfileMenu(i, r); }, !gc.profile.empty());
        static const wchar_t* xh[] = { L"Default", L"On", L"Off" };
        Chip(gr, gp::RectF(row.X + colCross, row.Y + 13, 108, 34), xh[gc.crosshair], [i](const gp::RectF& r) { ShowGameCrosshairMenu(i, r); }, gc.crosshair != 0);
        const std::wstring res = gc.resW ? ModeText(gc.resW, gc.resH) : L"Desktop";
        Chip(gr, gp::RectF(row.X + colRes, row.Y + 13, 118, 34), res, [i](const gp::RectF& r) { ShowGameResolutionMenu(i, r); }, gc.resW != 0);

        gp::RectF del(row.GetRight() - 40, row.Y + 18, 24, 24);
        const int id = NextId();
        if (IsHot(id)) FillRound(gr, del, 12, Lerp(pal::card, pal::danger, 0.25f));
        Text(gr, L"", g.fIconSm.get(), IsHot(id) ? pal::danger : pal::faint, del, 1);
        AddHit(del, [i] {
            g.cfg.games.erase(g.cfg.games.begin() + i);
            Sync();
            Redraw();
            ScheduleSave();
        });
    }
    list.End();
    if (n > visible)
        Text(gr, L"Scroll to see all " + std::to_wstring(n) + L" games", g.fSmall.get(), pal::faint, gp::RectF(kX0, kH - 60, 300, 18));
    DrawFooter(gr);
}

// --------------------------------------------------------- RESOLUTION ----

void DrawResolution(gp::Graphics& gr) {
    PageTitle(gr, L"Games", L"Your screen's resolution, all the time.");
    GameTabs(gr);
    const ScreenInfo& screen = Screen();
    const std::wstring& dev = screen.dev;
    const DisplayMode& cur = screen.cur;

    for (HWND e : g.resEdit) {      // real edit controls would show through the keep/revert overlay
        const bool want = !g.pending.active && !g.editsPending;
        if ((IsWindowVisible(e) != FALSE) != want) ShowWindow(e, want ? SW_SHOWNA : SW_HIDE);
    }

    // Stretch toggle (top right)
    {
        gp::RectF r(kX1 - 250, 26, 250, 36);
        const int id = NextId();
        Text(gr, L"Stretch, no black bars", g.fLabel.get(), pal::soft, gp::RectF(r.X, r.Y, r.Width - 52, r.Height), 2);
        DrawToggle(gr, r.GetRight() - 40, r.Y + 7, g.cfg.stretchRes, IsHot(id));
        AddHit(r, [] {
            g.cfg.stretchRes = !g.cfg.stretchRes;
            SetStretch(g.cfg.stretchRes);
            Redraw();
            ScheduleSave();
        }, nullptr, -1, L"Lower resolutions are stretched by the GPU to fill the whole screen (stretched res). Off = the driver decides, which may add black bars.");
    }

    // CURRENT
    gp::RectF cc(kLX, 100, kCW, 170);
    CardFrame(gr, cc, L"Now");
    Text(gr, ModeText(cur.w, cur.h), g.fBig.get(), pal::text, gp::RectF(cc.X + 20, cc.Y + 42, cc.Width - 40, 40));
    static const wchar_t* scaleNames[] = { L"", L"native", L"centered", L"stretched", L"aspect", L"custom", L"" };
    const int scl = std::clamp(screen.scaling, 0, 6);
    Text(gr, std::to_wstring(cur.hz) + L" Hz  ·  " + ShortDevice(dev) + (scl > 1 && scl < 6 ? std::wstring(L"  ·  ") + scaleNames[scl] : L""), g.fBody.get(), pal::muted, gp::RectF(cc.X + 20, cc.Y + 84, cc.Width - 40, 20));
    Chip(gr, gp::RectF(cc.X + 20, cc.Y + 118, 220, 34), L"Display: " + (g.cfg.monitor.empty() ? std::wstring(L"Primary") : ShortDevice(g.cfg.monitor)),
         [](const gp::RectF& r) { ShowDisplayMenu(r); });

    // CUSTOM
    gp::RectF cu(kRX, 100, kCW, 170);
    CardFrame(gr, cu, L"Custom");
    static const wchar_t* labels[] = { L"Width", L"Height", L"Hz" };
    const float fw = 64;
    for (int i = 0; i < 3; ++i) {
        const float x = cu.X + 20 + i * (fw + 22);
        Text(gr, labels[i], g.fSmall.get(), pal::muted, gp::RectF(x, cu.Y + 40, fw, 16));
        FillRound(gr, gp::RectF(x, cu.Y + 58, fw, 34), 8, pal::item);
        if (g.editsPending) Text(gr, WindowText(g.resEdit[i]), g.fBody.get(), pal::text, gp::RectF(x, cu.Y + 58, fw, 34), 1);
        if (i < 2) Text(gr, i == 0 ? L"×" : L"@", g.fBody.get(), pal::faint, gp::RectF(x + fw, cu.Y + 58, 22, 34), 1);
    }
    Button(gr, gp::RectF(cu.GetRight() - 100, cu.Y + 58, 80, 34), L"Try it", [] { TryCustomResolution(); }, 1);
    Text(gr, L"Stretched", g.fSection.get(), pal::soft, gp::RectF(cu.X + 20, cu.Y + 108, 100, 18));
    static const int presets[][2] = { { 1440, 1080 }, { 1280, 960 }, { 1280, 1024 }, { 1024, 768 } };
    float px = cu.X + 20;
    for (const auto& p : presets) {
        const std::wstring t = std::to_wstring(p[0]) + L"×" + std::to_wstring(p[1]);
        const float w = TextWidth(gr, t, g.fSmall.get()) + 16;
        gp::RectF r(px, cu.Y + 128, w, 28);
        const int id = NextId();
        FillRound(gr, r, 14, IsHot(id) ? pal::over : pal::item);
        Text(gr, t, g.fSmall.get(), IsHot(id) ? pal::text : pal::soft, r, 1);
        const int pw = p[0], ph = p[1];
        AddHit(r, [pw, ph] {
            SetWindowTextW(g.resEdit[0], std::to_wstring(pw).c_str());
            SetWindowTextW(g.resEdit[1], std::to_wstring(ph).c_str());
        });
        px += w + 6;
    }

    // AVAILABLE MODES
    gp::RectF mc(kX0, 286, kX1 - kX0, 320);
    CardFrame(gr, mc, L"Available");
    const auto& res = screen.sizes;
    if (g.selRes.w == 0) g.selRes = { cur.w, cur.h, cur.hz };
    float x = mc.X + 20, y = mc.Y + 44;
    const float right = mc.GetRight() - 20;
    for (const auto& m : res) {
        const std::wstring t = ModeText(m.w, m.h);
        const float w = TextWidth(gr, t, g.fSmall.get()) + 28;
        if (x + w > right) { x = mc.X + 20; y += 36; }
        if (y > mc.Y + 170) break;
        gp::RectF r(x, y, w, 30);
        const int id = NextId();
        const bool sel = g.selRes.w == m.w && g.selRes.h == m.h;
        const bool isCur = cur.w == m.w && cur.h == m.h;
        if (sel) { auto ab = Accent(r); FillRound(gr, r, 15, ab); }
        else FillRound(gr, r, 15, IsHot(id) ? pal::over : pal::item);
        if (isCur && !sel) StrokeRound(gr, r, 15, WithAlpha(pal::on, 160));
        Text(gr, t, g.fSmall.get(), sel ? pal::onAccent : pal::soft, r, 1);
        const DisplayMode mm = m;
        AddHit(r, [mm] { g.selRes = mm; Redraw(); });
        x += w + 8;
    }

    // refresh rates for the selected resolution
    Text(gr, L"Refresh rate", g.fSection.get(), pal::soft, gp::RectF(mc.X + 20, mc.Y + 216, 200, 18));
    x = mc.X + 20;
    for (const auto& m : screen.modes) {
        if (m.w != g.selRes.w || m.h != g.selRes.h) continue;
        const std::wstring t = std::to_wstring(m.hz) + L" Hz";
        const float w = TextWidth(gr, t, g.fSmall.get()) + 26;
        if (x + w > mc.GetRight() - 140) break;
        gp::RectF r(x, mc.Y + 240, w, 30);
        const int id = NextId();
        const bool sel = g.selRes.hz == m.hz;
        if (sel) StrokeRound(gr, r, 15, pal::accentA, 1.5f);
        FillRound(gr, r, 15, sel ? pal::sel : IsHot(id) ? pal::over : pal::item);
        Text(gr, t, g.fSmall.get(), sel ? pal::text : pal::soft, r, 1);
        const int hz = m.hz;
        AddHit(r, [hz] { g.selRes.hz = hz; Redraw(); });
        x += w + 8;
    }
    Button(gr, gp::RectF(mc.GetRight() - 132, mc.Y + 238, 112, 34), L"Apply", [] { TryResolution(g.selRes); }, 1);

    if (!g.resNotice.empty())
        Text(gr, g.resNotice, g.fSmall.get(), g.resNoticeBad ? pal::warn : pal::on, gp::RectF(mc.X + 20, mc.Y + 280, mc.Width - 40, 36), 0, true);

    // keep / revert banner
    if (g.pending.active) {
        gp::RectF b(kX0, 100, kX1 - kX0, 72);
        gp::SolidBrush shade(WithAlpha(pal::bg, 215));
        gr.FillRectangle(&shade, kX0 - 8, 92.0f, kX1 - kX0 + 16, 520.0f);
        FillRound(gr, b, 14, pal::sel);
        StrokeRound(gr, b, 14, pal::accentA, 1.5f);
        const int left = (int)std::ceil(std::max(0.0, (double)(g.pending.deadline - GetTickCount64())) / 1000.0);
        Text(gr, L"Keep this resolution?", g.fItem.get(), pal::text, gp::RectF(b.X + 20, b.Y + 12, 400, 24));
        Text(gr, ModeText(g.pending.mode.w, g.pending.mode.h) + L" @ " + std::to_wstring(g.pending.mode.hz) + L" Hz  ·  reverting in " + std::to_wstring(left) + L" s",
             g.fSmall.get(), pal::muted, gp::RectF(b.X + 20, b.Y + 38, 420, 20));
        Button(gr, gp::RectF(b.GetRight() - 224, b.Y + 18, 96, 36), L"Revert", [] { RevertPendingResolution(); });
        Button(gr, gp::RectF(b.GetRight() - 116, b.Y + 18, 96, 36), L"Keep", [] { KeepPendingResolution(); }, 1);
    }
    DrawFooter(gr);
}

// ---------------------------------------------------------------- RGB ----

void RgbChanged() { UpdateRgb(); Redraw(); ScheduleSave(); }

void PickRgbColor() {
    static COLORREF custom[16] = {};
    const unsigned c = g.cfg.rgb.color;
    CHOOSECOLORW cc{};
    cc.lStructSize = sizeof(cc);
    cc.hwndOwner = g.hwnd;
    cc.rgbResult = RGB((c >> 16) & 255, (c >> 8) & 255, c & 255);
    cc.lpCustColors = custom;
    cc.Flags = CC_FULLOPEN | CC_RGBINIT;
    if (!ChooseColorW(&cc)) return;
    g.cfg.rgb.color = ((unsigned)GetRValue(cc.rgbResult) << 16) | ((unsigned)GetGValue(cc.rgbResult) << 8) | GetBValue(cc.rgbResult);
    RgbChanged();
}

void ShowRgbHelp() {
    MessageBoxW(g.hwnd,
        L"Fans or strips dark?\n"
        L"Each header they plug into needs to know how many LEDs it has. Set it next to the header under Devices. "
        L"Most fans have 8 to 20 LEDs. For fans chained on one header, add them up. If only part lights up, go higher.\n\n"
        L"RAM, graphics card or older motherboard missing?\n"
        L"Windows only lets a system driver reach those. Turn on Control my fans once (it installs the PawnIO driver), then run this app as administrator.\n\n"
        L"Flickering, or colors that keep changing back?\n"
        L"Close other RGB software (iCUE, Armoury Crate, Synapse, SignalRGB, L-Connect...). Two apps can't share the same lights.\n\n"
        L"Something else missing?\n"
        L"Press Rescan. If it still isn't listed, the lighting engine doesn't support it yet. "
        L"Fans on a plain 12 V RGB header, or with their own remote, only show one color or can't be controlled from the PC.\n\n"
        L"The built-in lighting engine is OpenRGB 1.1 (openrgb.org), free software under the GPL.",
        L"Lighting help", MB_OK | MB_ICONINFORMATION);
}

void ShowHeaderMenu(const std::wstring& device, const RgbHeaderInfo& h, const gp::RectF& anchor) {
    static const int sizes[] = { 0, 6, 8, 9, 10, 12, 15, 16, 18, 20, 24, 30, 32, 36, 40, 48, 54, 60, 72, 80, 90, 100, 120, 144, 160, 180, 200, 240 };
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING | MF_GRAYED, 0, L"How many LEDs are on this header?");
    for (int v : sizes)
        if (v <= h.max) AppendMenuW(m, MF_STRING | (v == h.leds ? MF_CHECKED : 0), 1000 + (UINT)v, v ? (std::to_wstring(v) + L" LEDs").c_str() : L"Nothing connected");
    const int cmd = Popup(m, anchor);
    if (cmd < 1000) return;
    auto& zones = g.cfg.rgb.zones;
    auto it = std::find_if(zones.begin(), zones.end(), [&](const auto& z) { return z.device == device && z.zone == h.zone; });
    if (it == zones.end()) zones.push_back({ device, h.zone, cmd - 1000 });
    else it->leds = cmd - 1000;
    RgbChanged();
}

void HardwareTitle(gp::Graphics& gr, const wchar_t* sub) {
    PageTitle(gr, L"Hardware", sub);
    Tabs(gr, kX0 + 138, { L"Lights", L"Fans" }, g.fanTab, [](int i) { g.fanTab = i == 1; });
}

void SetAllFans(int percent) {                            // -1 = automatic
    for (const FanInfo& f : g.fanStatus.fans) {
        FanSetting& s = g.cfg.fans[f.id];
        s.manual = percent >= 0;
        if (s.manual) s.percent = std::clamp(percent, f.min, 100);
    }
    SendFans();
    ScheduleSave();
    Redraw();
}

void DrawFans(gp::Graphics& gr) {
    HardwareTitle(gr, L"Set how fast your fans spin.");
    const FanStatus& st = g.fanStatus;
    const bool run = st.state == FanStatus::Running;
    const bool busy = st.state == FanStatus::Installing || st.state == FanStatus::Starting;
    TopSwitch(gr, L"Control my fans", run || busy, [] { ToggleFans(); }, L"Your fans go back to automatic when Rads closes. If something gets too hot, they go to 100%.");
    gp::RectF c(kX0, 100, kX1 - kX0, 506);
    CardFrame(gr, c, L"Fans");

    if (!run || st.fans.empty()) {
        std::wstring head, body;
        switch (st.state) {
        case FanStatus::Installing:
            head = L"Setting up…";
            body = L"Windows asks for permission twice the first time: once to install the PawnIO driver and once to start fan control.";
            break;
        case FanStatus::Starting:
            head = L"Starting…";
            body = L"Say Yes when Windows asks for permission. Finding your fans takes a few seconds.";
            break;
        case FanStatus::Declined:
            head = L"Fan control needs permission";
            body = L"Windows only lets administrators change fan speeds. Turn it on again and choose Yes.";
            break;
        case FanStatus::NeedsRestart:
            head = L"Restart your PC to finish";
            body = L"The driver is installed and works after a restart.";
            break;
        case FanStatus::Failed:
            head = L"Fan control stopped";
            body = L"Your fans are automatic again if it could still reach them; restarting the PC always resets them. "
                   L"Another fan program or your antivirus may be in the way. Close or allow it, then turn this on again.";
            break;
        case FanStatus::Running:
            head = L"No adjustable fans found";
            body = L"Your motherboard may not be supported yet, or the fans are plugged into a hub that runs at one speed.";
            break;
        default:
            head = L"Fan control is off";
            body = L"Your motherboard and graphics card decide the speeds.\n\n"
                   L"Turning this on installs a small system driver (PawnIO) the first time, and Windows asks for permission each time. "
                   L"Speeds you set are remembered for next time.\n\n"
                   L"Some anti-cheats object to drivers like this. If a game complains, turn fan control off and uninstall PawnIO in Windows Settings > Apps.";
        }
        Text(gr, head, g.fItem.get(), pal::text, gp::RectF(c.X + 20, c.Y + 46, 500, 24));
        Text(gr, body, g.fSmall.get(), pal::muted, gp::RectF(c.X + 20, c.Y + 78, 560, 190), 0, true);
        DrawFooter(gr);
        return;
    }

    std::wstring temps;
    if (st.cpu > 0) temps = L"CPU " + std::to_wstring(st.cpu) + L" °C";
    if (st.gpu > 0) temps += (temps.empty() ? L"GPU " : L"   ·   GPU ") + std::to_wstring(st.gpu) + L" °C";
    Text(gr, st.hot ? L"Too hot: fans you set are at 100%   ·   " + temps : temps, g.fSmall.get(), st.hot ? pal::warn : pal::muted,
         gp::RectF(c.GetRight() - 460, c.Y + 16, 440, 18), 2);

    const int visible = 6, n = (int)st.fans.size();
    g.fanScroll = std::clamp(g.fanScroll, 0, std::max(0, n - visible));
    ScrollView list(gr, 20, g.fanScroll, n, visible, 66, gp::RectF(c.X + 4, c.Y + 46, c.Width - 8, 396));
    float y = list.y;
    for (int i = list.first; i < list.first + list.count; ++i, y += 66) {
        const FanInfo& f = st.fans[(size_t)i];
        FanSetting& s = g.cfg.fans[f.id];
        Text(gr, f.name, g.fLabel.get(), pal::text, gp::RectF(c.X + 20, y + 8, 210, 20));
        Text(gr, f.rpm > 0 ? std::to_wstring(f.rpm) + L" RPM" : f.rpm == 0 ? L"Not spinning" : L"Speed unknown", g.fSmall.get(), pal::faint,
             gp::RectF(c.X + 20, y + 29, 210, 17));
        if (s.manual)
            Slider(gr, c.X + 250, c.GetRight() - 170, y + 2, L"Speed", &s.percent, f.min, 100, std::clamp(60, f.min, 100), std::to_wstring(s.percent) + L"%", 3,
                   L"Double-click for 60%. The lowest setting is limited so nothing overheats.");
        else
            Text(gr, f.percent > 0 ? L"Automatic, now " + std::to_wstring(f.percent) + L"%" : L"Automatic", g.fSmall.get(), pal::muted,
                 gp::RectF(c.X + 248, y + 8, 300, 38));
        gp::RectF t(c.GetRight() - 140, y + 12, 124, 30);
        const int id = NextId();
        Text(gr, L"Manual", g.fSmall.get(), s.manual ? pal::soft : pal::faint, gp::RectF(t.X, t.Y, 70, t.Height), 2);
        DrawToggle(gr, t.GetRight() - 42, t.Y + 4, s.manual, IsHot(id));
        const std::wstring fid = f.id;
        AddHit(t, [fid] {
            FanSetting& fs = g.cfg.fans[fid];
            fs.manual = !fs.manual;
            g.fanRefused.clear();
            SendFans();
            ScheduleSave();
            Redraw();
        });
        if (i + 1 < n && i + 1 < list.first + list.count) {
            gp::Pen line(pal::cardLine, 1.0f);
            gr.DrawLine(&line, c.X + 20, y + 59, c.GetRight() - 20, y + 59);
        }
    }

    list.End();
    const bool card = std::any_of(st.fans.begin(), st.fans.end(), [](const FanInfo& f) {
        return f.id.rfind(L"/adlx", 0) == 0 || f.id.rfind(L"/gpu", 0) == 0;
    });
    if (!card && n < visible)
        Text(gr, L"Your graphics card's fan isn't listed because its driver doesn't offer control of it. A newer graphics driver may add it.",
             g.fSmall.get(), pal::faint, gp::RectF(c.X + 20, y + 8, c.Width - 40, 36), 0, true);

    Text(gr, n > visible ? L"All fans (scroll for more)" : L"All fans", g.fSmall.get(), pal::muted, gp::RectF(c.X + 20, c.GetBottom() - 48, 200, 32));
    static const struct { const wchar_t* label; int percent; } presets[] = { { L"Automatic", -1 }, { L"Quiet 40%", 40 }, { L"Balanced 60%", 60 }, { L"Full 100%", 100 } };
    float x = c.X + 248;
    for (const auto& p : presets) {
        const int v = p.percent;
        Button(gr, gp::RectF(x, c.GetBottom() - 48, 112, 32), p.label, [v] { SetAllFans(v); });
        x += 120;
    }
    if (!g.fanRefused.empty()) DrawFooter(gr, g.fanRefused + L" didn't accept a speed, so it is automatic again.");
    else DrawFooter(gr);
}

void DrawRgb(gp::Graphics& gr) {
    HardwareTitle(gr, L"One look for all your lights.");
    RgbSettings& c = g.cfg.rgb;
    TopSwitch(gr, L"Control my lights", c.enabled, [] { g.cfg.rgb.enabled = !g.cfg.rgb.enabled; RgbChanged(); PollRgb(); }, L"Turning this or Power off switches the lights off.");

    // EFFECT card
    gp::RectF ec(kLX, 100, kCW, 506);
    CardFrame(gr, ec, L"Effect");
    static const wchar_t* names[] = { L"Solid", L"Breathing", L"Color cycle", L"Rainbow" };
    const gp::Color col(255, (BYTE)(c.color >> 16), (BYTE)(c.color >> 8), (BYTE)c.color);
    const float tw = (ec.Width - 40 - 3 * 8) / 4;
    for (int e = 0; e < 4; ++e) {
        gp::RectF t(ec.X + 20 + e * (tw + 8), ec.Y + 44, tw, 76);
        const int id = NextId();
        const bool sel = c.effect == e;
        FillRound(gr, t, 10, sel ? pal::sel : IsHot(id) ? pal::itemHot : pal::item);
        if (sel) StrokeRound(gr, t, 10, pal::accentA, 1.5f);
        for (int k = 0; k < 5; ++k) {
            const gp::Color dot = e == 0 ? col : e == 1 ? Lerp(pal::item, col, 1 - std::abs(k - 2) * 0.36f)
                                : e == 2 ? Hsv(265, 0.75f, 1.0f) : Hsv(k * 60.0f, 0.75f, 1.0f);
            gp::SolidBrush b(dot);
            gr.FillEllipse(&b, t.X + t.Width / 2 - 27 + k * 11, t.Y + 22, 9.0f, 9.0f);
        }
        Text(gr, names[e], g.fSmall.get(), sel ? pal::text : pal::muted, gp::RectF(t.X, t.Y + 48, t.Width, 18), 1);
        AddHit(t, [e] { g.cfg.rgb.effect = e; RgbChanged(); });
    }

    float y = ec.Y + 140;
    if (c.effect < 2) {
        Text(gr, L"Color", g.fSection.get(), pal::soft, gp::RectF(ec.X + 20, y, 200, 18));
        static const unsigned swatches[] = { 0x8B5CF6, 0x22D3EE, 0x00FF40, 0xFFD000, 0xFF6000, 0xFF0000, 0xFF20C0, 0xFFFFFF };
        bool preset = false;
        for (int k = 0; k < 9; ++k) {
            const float x = ec.X + 22 + k * 35, sy = y + 26;
            const int id = NextId();
            const bool custom = k == 8;
            const bool sel = custom ? !preset : c.color == swatches[k];
            preset |= sel;
            if (sel || IsHot(id)) {
                gp::Pen ring(sel ? pal::text : pal::muted, 2.0f);
                gr.DrawEllipse(&ring, x - 3, sy - 3, 30.0f, 30.0f);
            }
            if (custom) {
                DrawWheel(gr, x, sy, 24, sel ? col : pal::card);
                AddHit(gp::RectF(x - 4, sy - 4, 32, 32), [] { PickRgbColor(); }, nullptr, -1, L"Pick any color.");
            } else {
                const unsigned v = swatches[k];
                gp::SolidBrush b(gp::Color(255, (BYTE)(v >> 16), (BYTE)(v >> 8), (BYTE)v));
                gr.FillEllipse(&b, x, sy, 24.0f, 24.0f);
                AddHit(gp::RectF(x - 4, sy - 4, 32, 32), [v] { g.cfg.rgb.color = v; RgbChanged(); });
            }
        }
        y += 78;
    }
    const float x0 = ec.X + 22, x1 = ec.GetRight() - 22;
    Slider(gr, x0, x1, y, L"Brightness", &c.brightness, 0, 100, 100, std::to_wstring(c.brightness) + L"%", 2, L"How bright the lights are.");
    y += 54;
    if (c.effect != 0) {
        Slider(gr, x0, x1, y, L"Speed", &c.speed, 0, 100, 50, std::to_wstring(c.speed) + L"%", 2, L"How fast the effect runs.");
        y += 54;
    }
    Text(gr, L"Motherboard, RAM and graphics card lights use their own effects, so they can look a little different.",
         g.fSmall.get(), pal::muted, gp::RectF(ec.X + 20, ec.GetBottom() - 54, ec.Width - 40, 40), 0, true);

    // CONNECTION card
    gp::RectF cc(kRX, 100, kCW, 170);
    CardFrame(gr, cc, L"Connection");
    const bool conn = g.rgbStatus.connected;
    const RgbEngine::State engine = g.rgbEngine.Poll();
    const bool gaveUp = !conn && c.enabled && !g.rgbForeign && engine == RgbEngine::Failed && g.rgbStarts >= 3;
    const size_t n = g.rgbStatus.devices.size();
    std::wstring head, body;
    if (conn) {
        head = L"Connected";
        body = n ? std::to_wstring(n) + (n == 1 ? L" device found." : L" devices found.") + (g.cfg.enabled || !c.enabled ? L"" : L" Turn Power on (Home) to light them up.")
                 : L"No supported lights found yet. Close other RGB software, then press Rescan.";
    } else if (!c.enabled) {
        head = L"Light control is off";
        body = L"Turn on Control my lights to find them. Everything it needs is built in.";
    } else if (g.rgbForeign) {
        head = L"OpenRGB is already open";
        body = L"Close it and this app takes over, or press Start Server on its SDK Server tab to share it.";
    } else if (gaveUp) {
        head = L"The lighting engine couldn't start";
        body = L"Your antivirus may have blocked it. Allow it there, then try again.";
    } else {
        head = L"Finding your lights…";
        body = L"This takes a few seconds, a little longer the first time.";
    }
    if (!g.rgbConflict.empty() && conn)
        body = g.rgbConflict + L" is also running and can fight over the lights. Close it if they flicker or change back.";
    Button(gr, gp::RectF(cc.GetRight() - 84, cc.Y + 10, 68, 26), L"Help", [] { ShowRgbHelp(); });
    gp::SolidBrush dot(conn ? (g.rgbConflict.empty() ? pal::on : pal::warn) : pal::warn);
    gr.FillEllipse(&dot, cc.X + 21, cc.Y + 50.5f, 8.0f, 8.0f);
    Text(gr, head, g.fItem.get(), pal::text, gp::RectF(cc.X + 38, cc.Y + 43, cc.Width - 56, 22));
    Text(gr, body, g.fSmall.get(), pal::muted, gp::RectF(cc.X + 20, cc.Y + 70, cc.Width - 40, 44), 0, true);
    if (conn && engine == RgbEngine::Running)
        Button(gr, gp::RectF(cc.X + 20, cc.Y + 122, 110, 34), L"Rescan", [] { RestartRgbEngine(); });
    else if (gaveUp)
        Button(gr, gp::RectF(cc.X + 20, cc.Y + 122, 110, 34), L"Try again", [] { RestartRgbEngine(); }, 1);

    // DEVICES card
    gp::RectF dc(kRX, 286, kCW, 320);
    CardFrame(gr, dc, L"Devices");
    if (!conn || n == 0) {
        Text(gr, L"Your lights show up here once they are found.", g.fSmall.get(), pal::muted, gp::RectF(dc.X + 20, dc.Y + 46, dc.Width - 40, 40), 0, true);
    }
    const int visible = 5;
    std::vector<std::pair<int, int>> rows;                // device, header (-1 = the device itself)
    for (int i = 0; conn && i < (int)n; ++i) {
        rows.push_back({ i, -1 });
        for (int k = 0; k < (int)g.rgbStatus.devices[(size_t)i].headers.size(); ++k) rows.push_back({ i, k });
    }
    const int rn = (int)rows.size();
    g.rgbScroll = std::clamp(g.rgbScroll, 0, std::max(0, rn - visible));
    ScrollView list(gr, 20, g.rgbScroll, rn, visible, 52, gp::RectF(dc.X + 6, dc.Y + 42, dc.Width - 12, 260));
    float ry = list.y;
    for (int i = list.first; i < list.first + list.count; ++i, ry += 52) {
        const RgbDeviceInfo& d = g.rgbStatus.devices[(size_t)rows[(size_t)i].first];
        gp::RectF row(dc.X + 12, ry, dc.Width - 24, 48);
        if (rows[(size_t)i].second >= 0) {
            const RgbHeaderInfo h = d.headers[(size_t)rows[(size_t)i].second];
            gp::Pen tree(pal::track, 1.5f);
            gr.DrawLine(&tree, row.X + 14, row.Y, row.X + 14, row.Y + 24);
            gr.DrawLine(&tree, row.X + 14, row.Y + 24, row.X + 22, row.Y + 24);
            Text(gr, h.name, g.fSmall.get(), pal::soft, gp::RectF(row.X + 28, row.Y + 5, row.Width - 150, 18));
            Text(gr, h.leds ? L"Fan / strip header" : L"Set LEDs to light it", g.fSmall.get(), h.leds ? pal::faint : pal::warn,
                 gp::RectF(row.X + 28, row.Y + 23, row.Width - 150, 17));
            const std::wstring dev = d.name;
            Chip(gr, gp::RectF(row.GetRight() - 114, row.Y + 8, 106, 32), h.leds ? std::to_wstring(h.leds) + L" LEDs" : L"Not set",
                 [dev, h](const gp::RectF& r) { ShowHeaderMenu(dev, h, r); }, h.leds != 0);
            continue;
        }
        const int id = NextId();
        RowHot(gr, row, id);
        const bool on = std::find(c.skip.begin(), c.skip.end(), d.name) == c.skip.end();
        Text(gr, d.name, g.fLabel.get(), on ? pal::text : pal::muted, gp::RectF(row.X + 8, row.Y + 5, row.Width - 70, 20));
        Text(gr, std::to_wstring(d.leds) + (d.leds == 1 ? L" light" : L" lights") + (d.animated ? L" · live" : L" · built-in effects"),
             g.fSmall.get(), pal::faint, gp::RectF(row.X + 8, row.Y + 25, row.Width - 70, 17));
        DrawToggle(gr, row.GetRight() - 46, row.Y + 13, on, IsHot(id));
        const std::wstring name = d.name;
        AddHit(row, [name] {
            auto& skip = g.cfg.rgb.skip;
            auto it = std::find(skip.begin(), skip.end(), name);
            if (it == skip.end()) skip.push_back(name); else skip.erase(it);
            RgbChanged();
        });
    }
    if (rn > visible) Text(gr, L"Scroll for more", g.fSmall.get(), pal::faint, gp::RectF(dc.GetRight() - 140, dc.Y + 16, 120, 18), 2);
    DrawFooter(gr);
}

// ----------------------------------------------------------- OPTIMIZE ----

std::wstring WindhawkExe();
void RefreshOptimize() {
    g.tweaks = ReadTweaks();
    g.windhawkExe = WindhawkExe();
    g.optChecked = GetTickCount64();
}

// Runs something slow (or something that waits for Windows' administrator prompt) in the background.
// One at a time; its text is shown at the bottom of the page when it ends.
void StartJob(const std::wstring& label, std::function<std::wstring()> work) {
    if (!g.job.empty()) return;
    g.job = label;
    g.jobResult.clear();
    const HWND hwnd = g.hwnd;
    std::thread([hwnd, work = std::move(work)] {
        auto* text = new std::wstring;
        const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        try { *text = work(); } catch (const std::exception&) { *text = L"Something went wrong."; }
        if (SUCCEEDED(com)) CoUninitialize();
        if (!PostMessageW(hwnd, WM_APP_JOB, 0, (LPARAM)text)) delete text;
    }).detach();
    Redraw();
}

std::wstring TweakResult(int code, const std::wstring& done) {
    if (code == 0) return done;
    if (code == -1) return L"That needs administrator permission. The machine-wide part was not changed.";
    return L"Windows didn't accept every change. Security software or a company policy may block it.";
}

void SwitchTweaks(std::vector<std::wstring> ids, bool on, const std::wstring& label, const std::wstring& done) {
    if (ids.empty()) { g.jobResult = L"Nothing to change."; Redraw(); return; }
    const HWND hwnd = g.hwnd;
    StartJob(label, [=] { return TweakResult(SetTweaks(hwnd, ids, on), done); });
}

void CleanTempFiles() {
    StartJob(L"Looking for old temporary files…", [] {
        const TempFiles t = CleanTemp(TempFolder(), false);
        if (!t.files) return std::wstring(L"There are no old temporary files to remove.");
        wchar_t size[32], msg[300];
        StrFormatByteSizeW((LONGLONG)t.bytes, size, 32);
        swprintf_s(msg, L"Permanently delete %u temporary files (%s)?\n\nOnly files in your temp folder that nothing used for two days are removed. They don't go to the Recycle Bin.", t.files, size);
        if (MessageBoxW(g.hwnd, msg, L"Clean temporary files", MB_YESNO | MB_ICONQUESTION) != IDYES) return std::wstring(L"Nothing was deleted.");
        const TempFiles d = CleanTemp(TempFolder(), true);
        StrFormatByteSizeW((LONGLONG)d.bytes, size, 32);
        return L"Freed " + std::wstring(size) + L".";
    });
}

void MakeRestorePoint() {
    const HWND hwnd = g.hwnd;
    StartJob(L"Creating a restore point… this can take a minute", [hwnd] {
        switch (RunSelfElevated(hwnd, L"--restore-point", 200000)) {
        case 0: return std::wstring(L"Restore point created.");
        case -1: return std::wstring(L"Creating a restore point needs administrator permission.");
        case 5: return std::wstring(L"Windows already made a restore point in the last 24 hours, so it didn't make another.");
        default: return std::wstring(L"No restore point was made. System Protection is probably off: search Start for Create a restore point.");
        }
    });
}

void OptimizeTitle(gp::Graphics& gr, const wchar_t* sub) {
    PageTitle(gr, L"Optimize", sub);
    Tabs(gr, kX0 + 132, { L"Speed", L"Look", L"Windhawk" }, g.optTab, [](int i) {
        g.optTab = i;
        g.jobResult.clear();
        RefreshOptimize();
    });
}

void OptimizeFooter(gp::Graphics& gr) {
    const Hit* hot = (g.hotId >= 0 && g.hotId < (int)g.hits.size()) ? &g.hits[(size_t)g.hotId] : nullptr;
    if (hot && hot->tip && g.job.empty()) { DrawFooter(gr); return; }
    const std::wstring& s = !g.job.empty() ? g.job : g.jobResult;
    if (!s.empty()) BeginBlock(gr, gp::RectF(kSide + 4, kH - 40, kW - kSide - 8, 28));
    if (s.empty()) DrawFooter(gr);
    else Text(gr, s, g.fSmall.get(), g.job.empty() ? pal::soft : pal::accentText, gp::RectF(kX0, kH - 38, kX1 - kX0, 24));
}

void DrawTweakCard(gp::Graphics& gr, const gp::RectF& r, const wchar_t* title, TweakGroup group) {
    CardFrame(gr, r, title);
    float y = r.Y + 43;
    for (const TweakInfo& t : g.tweaks) {
        if (t.group != group) continue;
        gp::RectF row(r.X + 10, y, r.Width - 20, 54);
        const int id = NextId();
        RowHot(gr, row, id);
        Text(gr, t.title, g.fLabel.get(), t.on ? pal::text : pal::soft, gp::RectF(row.X + 10, row.Y + 7, row.Width - 70, 20));
        Text(gr, t.desc + std::wstring(t.admin ? L"  ·  admin" : L""), g.fSmall.get(), pal::faint, gp::RectF(row.X + 10, row.Y + 28, row.Width - 70, 17));
        DrawToggle(gr, row.GetRight() - 46, row.Y + 16, t.on, IsHot(id));
        const std::wstring tid = t.id, name = t.title;
        const bool on = t.on;
        AddHit(row, [tid, name, on] {
            SwitchTweaks({ tid }, !on, L"Changing " + name + L"…", name + (on ? L" is off. Your previous setting is back." : L" is on."));
        });
        g.hits.back().tip = t.tip;
        y += 57;
    }
}

void DrawPerformance(gp::Graphics& gr) {
    OptimizeTitle(gr, L"Off puts your old setting back.");
    DrawTweakCard(gr, gp::RectF(kLX, 100, kCW, 506), L"Gaming", TG_SPEED);
    DrawTweakCard(gr, gp::RectF(kRX, 100, kCW, 284), L"Privacy", TG_PRIVACY);
    gp::RectF c(kRX, 400, kCW, 206);
    CardFrame(gr, c, L"Tools");
    const float w = (kCW - 52) / 2, x2 = c.X + 20 + w + 12;
    Button(gr, gp::RectF(c.X + 20, c.Y + 44, w, 36), L"Use recommended", [] {
        std::vector<std::wstring> ids;
        std::wstring names;
        for (const TweakInfo& t : g.tweaks) if (t.recommended && !t.on) { ids.push_back(t.id); names += std::wstring(L"\n•  ") + t.title; }
        if (!ids.empty() && MessageBoxW(g.hwnd, (L"Turn these on?\n" + names + L"\n\nYou can switch each one off again at any time.").c_str(),
                                        L"Recommended tweaks", MB_YESNO | MB_ICONQUESTION) != IDYES) return;
        SwitchTweaks(ids, true, L"Turning on the recommended tweaks…", L"The recommended tweaks are on.");
    }, 1);
    Button(gr, gp::RectF(x2, c.Y + 44, w, 36), L"Undo everything", [] {
        std::vector<std::wstring> ids;
        for (const TweakInfo& t : g.tweaks) if (t.changed) ids.push_back(t.id);
        if (!ids.empty() && MessageBoxW(g.hwnd, L"Put back every Windows setting this app changed, under Speed and Look?", L"Undo everything", MB_YESNO | MB_ICONQUESTION) != IDYES) return;
        SwitchTweaks(ids, false, L"Putting your settings back…", L"Your previous Windows settings are back.");
    });
    Button(gr, gp::RectF(c.X + 20, c.Y + 92, w, 36), L"Clean temp files", [] { CleanTempFiles(); });
    Button(gr, gp::RectF(x2, c.Y + 92, w, 36), L"Restore point", [] { MakeRestorePoint(); });
    Text(gr, L"A restore point lets Windows go back if anything goes wrong. Tweaks marked admin ask for permission.", g.fSmall.get(), pal::faint,
         gp::RectF(c.X + 20, c.Y + 144, kCW - 40, 40), 0, true);
    OptimizeFooter(gr);
}

void DrawCustomize(gp::Graphics& gr) {
    OptimizeTitle(gr, L"Change how Windows looks.");
    DrawTweakCard(gr, gp::RectF(kLX, 100, kCW, 506), L"Taskbar and Start", TG_TASKBAR);
    DrawTweakCard(gr, gp::RectF(kRX, 100, kCW, 228), L"Windows", TG_WINDOWS);
    gp::RectF c(kRX, 344, kCW, 262);
    CardFrame(gr, c, L"Not showing yet?");
    Text(gr, L"Some changes only appear after Explorer restarts. Your taskbar disappears for a moment and open folder windows close. Other programs stay open.",
         g.fSmall.get(), pal::muted, gp::RectF(c.X + 20, c.Y + 42, kCW - 40, 56), 0, true);
    Button(gr, gp::RectF(c.X + 20, c.Y + 108, 160, 36), L"Restart Explorer", [] {
        StartJob(L"Restarting Explorer…", [] { return std::wstring(RestartExplorer() ? L"Explorer was restarted." : L"Explorer could not be restarted."); });
    });
    OptimizeFooter(gr);
}

// --------------------------------------------------- Optimize > Windhawk ----

// Windhawk is a separate program. This page explains it and opens the right places; it installs nothing itself.
std::wstring WindhawkExe() {
    wchar_t p[MAX_PATH];
    const DWORD n = ExpandEnvironmentStringsW(L"%ProgramFiles%\\Windhawk\\windhawk.exe", p, MAX_PATH);
    return n && n <= MAX_PATH && GetFileAttributesW(p) != INVALID_FILE_ATTRIBUTES ? p : L"";
}

void OpenLink(const std::wstring& target) {
    if ((INT_PTR)ShellExecuteW(g.hwnd, L"open", target.c_str(), nullptr, nullptr, SW_SHOWNORMAL) <= 32) g.jobResult = L"That could not be opened.";
    Redraw();
}

void DrawWindhawk(gp::Graphics& gr) {
    OptimizeTitle(gr, L"Themes for your taskbar and Start menu.");
    const bool have = !g.windhawkExe.empty();

    gp::RectF c(kX0, 100, kX1 - kX0, 84);
    CardFrame(gr, c, nullptr);
    gp::SolidBrush dot(have ? pal::on : pal::faint);
    gr.FillEllipse(&dot, c.X + 20, c.Y + 24, 8.0f, 8.0f);
    Text(gr, have ? L"Windhawk is installed" : L"Windhawk isn't installed yet", g.fItem.get(), pal::text, gp::RectF(c.X + 38, c.Y + 17, 400, 22));
    Text(gr, have ? L"Open it and continue with step 2." : L"Start with step 1. It is a separate program from windhawk.net.", g.fSmall.get(), pal::muted, gp::RectF(c.X + 20, c.Y + 46, 440, 18));
    Button(gr, gp::RectF(c.GetRight() - 296, c.Y + 24, 130, 36), L"Browse mods", [] { OpenLink(L"https://windhawk.net/mods"); });
    Button(gr, gp::RectF(c.GetRight() - 156, c.Y + 24, 140, 36), have ? L"Open Windhawk" : L"Get Windhawk",
           [] { OpenLink(g.windhawkExe.empty() ? L"https://windhawk.net" : g.windhawkExe); }, 1);

    gp::RectF s(kLX, 200, kCW, 406);
    CardFrame(gr, s, L"How to use it");
    static const struct { const wchar_t *title, *text; } steps[] = {
        { L"Install Windhawk", L"Press Get Windhawk, download the installer from windhawk.net and run it." },
        { L"Find a mod", L"In Windhawk, open Explore and search for what you want to change, like taskbar." },
        { L"Install the mod", L"Open its Details, press Install and accept the warning. It works right away." },
        { L"Make it yours", L"Open the mod's Settings tab, pick a theme or change the values, then save." },
        { L"Undo it", L"Press Disable to pause a mod or Remove to delete it. Windows goes back to normal." },
    };
    float y = s.Y + 48;
    int number = 0;
    for (const auto& st : steps) {
        const gp::RectF n(s.X + 20, y + 4, 30, 30);
        const bool done = have && number == 0;
        auto ab = Accent(n);
        FillRound(gr, n, 15, ab);
        Text(gr, done ? L"\uE73E" : std::to_wstring(number + 1), done ? g.fIconSm.get() : g.fSeg.get(), pal::onAccent, n, 1);
        Text(gr, st.title, g.fLabel.get(), pal::text, gp::RectF(s.X + 62, y, s.Width - 82, 20));
        Text(gr, done ? L"Done. You can also open it from the Start menu." : st.text, g.fSmall.get(), pal::muted, gp::RectF(s.X + 62, y + 21, s.Width - 82, 36), 0, true);
        y += 70;
        ++number;
    }

    gp::RectF m(kRX, 200, kCW, 244);
    CardFrame(gr, m, L"Good first mods");
    static const struct { const wchar_t *id, *name, *text; } first[] = {
        { L"windows-11-taskbar-styler", L"Windows 11 Taskbar Styler", L"Ready-made taskbar themes" },
        { L"windows-11-start-menu-styler", L"Windows 11 Start Menu Styler", L"Themes for the Start menu" },
        { L"taskbar-icon-size", L"Taskbar height and icon size", L"Bigger or smaller taskbar" },
        { L"windows-11-notification-center-styler", L"Windows 11 Notification Center Styler", L"Themes for notifications" },
    };
    y = m.Y + 40;
    for (const auto& f : first) {
        const gp::RectF row(m.X + 10, y, m.Width - 20, 46);
        const int id = NextId();
        RowHot(gr, row, id);
        Text(gr, f.name, g.fLabel.get(), pal::text, gp::RectF(row.X + 10, row.Y + 4, row.Width - 50, 20));
        Text(gr, f.text, g.fSmall.get(), pal::faint, gp::RectF(row.X + 10, row.Y + 24, row.Width - 50, 17));
        Text(gr, L"\uE8A7", g.fIconSm.get(), IsHot(id) ? pal::text : pal::faint, gp::RectF(row.GetRight() - 34, row.Y, 20, row.Height), 1);
        const std::wstring link = std::wstring(L"https://windhawk.net/mods/") + f.id;
        AddHit(row, [link] { OpenLink(link); });
        g.hits.back().tip = L"Opens the mod's page in your browser, with pictures and an explanation.";
        y += 49;
    }

    gp::RectF w(kRX, 460, kCW, 146);
    CardFrame(gr, w, L"Before you play");
    Text(gr, L"Windhawk works by loading into other programs. It skips known game folders, but some anti-cheats may still object. If a game complains, exit Windhawk first.\n\n"
             L"Mods are made by the community, not by this app.",
         g.fSmall.get(), pal::muted, gp::RectF(w.X + 20, w.Y + 40, w.Width - 40, 102), 0, true);
    OptimizeFooter(gr);
}

// ----------------------------------------------------------------- RUST ----

void RefreshGfx();
void RustTabs(gp::Graphics& gr) {
    Tabs(gr, kX0 + 90, { L"Holosight", L"Graphics" }, g.rustTab, [](int i) { g.rustTab = i == 1; g.jobResult.clear(); if (g.rustTab) RefreshGfx(); });
}

void HoloChanged() { UpdateCrosshair(); UpdateHolo(); Redraw(); ScheduleSave(); }

// Would the color remap change this color too?
bool HoloChanges(unsigned rgb) {
    static const float w[4][3] = { { 1, -0.5f, -0.5f }, { -0.5f, 1, -0.5f }, { -1, 0.5f, 0.5f }, { -0.7f, 0.05f, 0.65f } };
    const float* k = w[g.cfg.holo.color];
    return k[0] * ((rgb >> 16) & 255) + k[1] * ((rgb >> 8) & 255) + k[2] * (rgb & 255) > 70;
}

void DrawRust(gp::Graphics& gr) {
    HoloSettings& h = g.cfg.holo;
    PageTitle(gr, L"Rust", L"Gives your holosight another color.");
    RustTabs(gr);
    TopSwitch(gr, L"Change the holo", h.enabled, [] { g.cfg.holo.enabled = !g.cfg.holo.enabled; Sync(); Redraw(); ScheduleSave(); }, L"Paints over the reticle on your screen. Nothing goes into the game.");
    static const struct { const wchar_t* name; unsigned rgb; } reticles[] = { { L"Red", 0xEB2D37 }, { L"Green", 0x3BE25A }, { L"Cyan", 0x35D6DA }, { L"Blue", 0x3C9BF5 } };
    auto solid = [](unsigned v) { return gp::Color(255, (BYTE)(v >> 16), (BYTE)(v >> 8), (BYTE)v); };

    gp::RectF c(kLX, 100, kCW, 368);
    CardFrame(gr, c, L"Holosight");
    {
        const float pw = (c.Width - 40 - 10) / 2, py = c.Y + 44, ph = 130;
        auto scene = [&](const gp::RectF& p, bool black, const wchar_t* label, bool lit) {
            gp::LinearGradientBrush back(gp::RectF(p.X, p.Y - 1, p.Width, p.Height + 2), gp::Color(255, 142, 178, 206), gp::Color(255, 96, 104, 74), gp::LinearGradientModeVertical);
            FillRound(gr, p, 10, back);
            const float cx = p.X + p.Width / 2, cy = p.Y + 56, r = 22;
            gp::GraphicsPath frame;                                  // the sight's frame and glass
            RoundPath(frame, gp::RectF(cx - 54, cy - 40, 108, 80), 12);
            gp::Pen rim(gp::Color(255, 26, 26, 29), 7.0f);
            gr.DrawPath(&rim, &frame);
            const gp::Color ink = black ? solid(kHoloTargets[h.target].rgb) : solid(reticles[h.color].rgb);
            const float thin = black && !h.wholeScreen ? 3.2f + h.thick * (h.thick < 0 ? 0.4f : 0.7f) : 3.2f, d = std::max(1.2f, 1.8f + (thin - 3.2f) / 2);
            gp::Pen ring(ink, thin);
            gr.DrawEllipse(&ring, cx - r, cy - r, 2 * r, 2 * r);
            gp::SolidBrush dot(ink);
            gr.FillEllipse(&dot, cx - d, cy - d, 2 * d, 2 * d);
            StrokeRound(gr, p, 10, lit ? pal::accentA : pal::cardLine, lit ? 1.5f : 1.0f);
            Text(gr, label, g.fSeg.get(), gp::Color(255, 255, 255, 255), gp::RectF(p.X, p.GetBottom() - 25, p.Width, 20), 1);
        };
        scene(gp::RectF(c.X + 20, py, pw, ph), false, L"Rust", !h.enabled);
        scene(gp::RectF(c.X + 30 + pw, py, pw, ph), true, L"With this on", h.enabled);
    }
    Text(gr, L"Your color in Rust", g.fSection.get(), pal::soft, gp::RectF(c.X + 20, c.Y + 188, 280, 18));
    Text(gr, L"Turn it into", g.fSection.get(), pal::soft, gp::RectF(c.X + 20, c.Y + 256, 280, 18));
    const float sw = (c.Width - 40 - 3 * 8) / 4;
    for (int i = 0; i < 12; ++i) {
        const bool into = i > 3;
        const int k = into ? i - 4 : i;
        const gp::RectF t(c.X + 20 + i % 4 * (sw + 8), c.Y + (i < 4 ? 212 : i < 8 ? 278 : 316), sw, 32);
        const int id = NextId();
        const bool sel = (into ? h.target : h.color) == k;
        FillRound(gr, t, 10, sel ? pal::sel : Lerp(pal::item, pal::over, Hot(id, t)));
        if (sel) StrokeRound(gr, t, 10, pal::accentA, 1.5f);
        gp::SolidBrush b(solid(into ? kHoloTargets[k].rgb : reticles[k].rgb));
        gr.FillEllipse(&b, t.X + 10, t.Y + 10, 12.0f, 12.0f);
        gp::Pen edge(pal::cardLine, 1.0f);                       // black and white need an outline
        if (into) gr.DrawEllipse(&edge, t.X + 10, t.Y + 10, 12.0f, 12.0f);
        Text(gr, into ? kHoloTargets[k].name : reticles[k].name, g.fSmall.get(), sel ? pal::text : pal::soft, gp::RectF(t.X + 27, t.Y, t.Width - 28, t.Height));
        AddHit(t, [k, into] { (into ? g.cfg.holo.target : g.cfg.holo.color) = k; HoloChanged(); });
    }
    gp::RectF sc(kRX, 100, kCW, 144);
    CardFrame(gr, sc, nullptr);
    const int state = h.enabled && !h.wholeScreen ? g.holo.Now() : HoloRemap::Off;
    const bool bad = h.enabled && (h.wholeScreen ? g.holoFailed : state >= HoloRemap::NoCapture);
    const bool clash = h.enabled && ((g.cfg.crosshair.enabled && HoloChanges(g.cfg.crosshair.color)) || (h.wholeScreen && g.cfg.fps.enabled && HoloChanges(g.cfg.fps.color)));
    std::wstring head = L"Off", text = L"Turn it on with the switch at the top, then open Rust and aim with a holosight.";
    if (bad && h.wholeScreen) { head = L"Not possible on this Windows"; text = L"Windows' color filter isn't available."; }
    else if (state == HoloRemap::Hdr) { head = L"Paused, HDR is on"; text = L"Turn HDR off in Windows' display settings, or switch Only the holo off below."; }
    else if (state == HoloRemap::OldWindows) { head = L"Needs a newer Windows"; text = L"Changing only the holo needs Windows 10 version 2004 or newer. Switch Only the holo off below to use the whole screen."; }
    else if (bad) { head = L"Waiting for the picture"; text = L"Windows doesn't hand over the game's picture. Set Rust to borderless window, or switch Only the holo off below."; }
    else if (h.enabled && h.color == (h.target == 4 ? 0 : h.target == 7 ? 1 : h.target == 6 ? 2 : h.target == 5 ? 3 : -1)) { head = L"Same color twice"; text = L"The reticle already has the color you want to turn it into. Pick another one."; }
    else if (clash) { head = L"Your overlay colors clash"; text = h.wholeScreen ? L"Your crosshair or FPS counter here has the same color as the reticle, so it changes in Rust too. Give it another color, like white."
                                                                        : L"Your crosshair here has the same color as the reticle, so it changes in Rust too. Give it another color, like white."; }
    else if (h.enabled) { head = L"On, starts with Rust"; text = std::wstring(L"Set Holo Sight Colour to ") + reticles[h.color].name + L" in Rust, under Options, Accessibility. It works only while Rust is in front."; }
    Status(gr, sc, bad || clash ? pal::warn : h.enabled ? pal::on : pal::faint, head, text);

    const gp::RectF ac(kRX, 260, kCW, 208);
    CardFrame(gr, ac, L"Adjust");
    const float x0 = ac.X + 22, x1 = ac.GetRight() - 22;
    Slider(gr, x0, x1, ac.Y + 58, L"Strength", &h.strength, 10, 100, 75, std::to_wstring(h.strength) + L"%", 4,
           L"Raise it until none of the old color shows. Lower it if other things near the holo change too.");
    if (!h.wholeScreen)                                              // a color filter can't change shapes
        Slider(gr, x0, x1, ac.Y + 124, L"Thickness", &h.thick, -6, 12, 0, h.thick ? (h.thick > 0 ? L"+" : L"\u2212") + std::to_wstring(std::abs(h.thick)) : std::wstring(L"Normal"), 4,
               L"Thinner lines to the left, thicker to the right. Double-click for Rust's own.");

    const gp::RectF oc(kX0, 484, kX1 - kX0, 70);
    CardFrame(gr, oc, nullptr);
    const float half = (oc.Width - 24) / 2;
    SwitchRow(gr, gp::RectF(oc.X + 8, oc.Y + 7, half, 56), L"Only while aiming", L"While you hold right click", h.aimOnly,
              [] { g.cfg.holo.aimOnly = !g.cfg.holo.aimOnly; HoloChanged(); });
    SwitchRow(gr, gp::RectF(oc.X + 16 + half, oc.Y + 7, half, 56), L"Only the holo", L"Off changes that color everywhere", !h.wholeScreen,
              [] { g.cfg.holo.wholeScreen = !g.cfg.holo.wholeScreen; HoloChanged(); }, L"On is best. It needs borderless window and HDR off. Off uses Windows' color filter for the whole screen.");
    DrawFooter(gr);
}
// ----------------------------------------------------------------- FPS ----

// Shows the frame rate over the program in front, whatever it is.
void UpdateFps() {
    const FpsSettings& f = g.cfg.fps;
    if (!f.enabled || g.fps.Now() != FpsMeter::Running) { g.fpsOverlay.Hide(); return; }
    g.fps.Watch(g.fgPid);
    const int now = (int)std::lround(g.fps.Fps());
    RECT area{};
    POINT at{};
    if (now <= 0 || GetForegroundWindow() != g.fgWnd || IsIconic(g.fgWnd) || !GetClientRect(g.fgWnd, &area) || !ClientToScreen(g.fgWnd, &at)) { g.fpsOverlay.Hide(); return; }
    OffsetRect(&area, at.x, at.y);
    MONITORINFO mi{ sizeof(mi) };
    GetMonitorInfoW(MonitorFromWindow(g.fgWnd, MONITOR_DEFAULTTONEAREST), &mi);
    const bool full = area.left <= mi.rcMonitor.left && area.top <= mi.rcMonitor.top && area.right >= mi.rcMonitor.right && area.bottom >= mi.rcMonitor.bottom;
    if (f.fullscreenOnly && !full) { g.fpsOverlay.Hide(); return; }
    IntersectRect(&area, &area, &mi.rcMonitor);
    g.fpsOverlay.Show(f, area, now, (int)std::lround(g.fps.Low()));
}

// ask: Windows may show its permission prompt now.
void StartFps(bool ask) {
    if (g.cfg.fps.enabled) {
        g.fps.Start(g.hwnd, ask);
        SetTimer(g.hwnd, TIMER_FPS, 500, nullptr);
    } else {
        KillTimer(g.hwnd, TIMER_FPS);
        g.fps.Stop();
    }
    UpdateFps();
}

void ToggleFps() {
    g.cfg.fps.enabled = !g.cfg.fps.enabled;
    StartFps(true);
    Redraw();
    ScheduleSave();
}

void DrawFpsPage(gp::Graphics& gr) {
    FpsSettings& f = g.cfg.fps;
    PageTitle(gr, L"Overlay", L"Your frames per second, in any game.");
    OverlayTabs(gr);
    TopSwitch(gr, L"Show FPS", f.enabled, [] { ToggleFps(); }, L"Ctrl+Alt+F does the same, anywhere. Exclusive fullscreen hides the number, so play borderless.");    auto changed = [] { UpdateFps(); Redraw(); ScheduleSave(); };

    gp::RectF c(kLX, 100, kCW, 456);
    CardFrame(gr, c, L"Look");
    static const wchar_t* corners[] = { L"Top left", L"Top right", L"Bottom left", L"Bottom right" };
    const float tw = (c.Width - 40 - 8) / 2;
    for (int k = 0; k < 4; ++k) {
        const gp::RectF t(c.X + 20 + (k % 2) * (tw + 8), c.Y + 44 + (k / 2) * 44, tw, 36);
        const int id = NextId();
        const bool sel = f.corner == k;
        FillRound(gr, t, 10, sel ? pal::sel : Lerp(pal::item, pal::over, Hot(id, t)));
        if (sel) StrokeRound(gr, t, 10, pal::accentA, 1.5f);
        Text(gr, corners[k], g.fSeg.get(), sel ? pal::text : pal::soft, t, 1);
        AddHit(t, [k, changed] { g.cfg.fps.corner = k; changed(); });
    }
    Text(gr, L"Color", g.fSection.get(), pal::soft, gp::RectF(c.X + 20, c.Y + 142, 200, 18));
    static const unsigned swatches[] = { 0x00FF78, 0x22D3EE, 0xFF3DF0, 0xFF3B3B, 0xFFE600, 0xFFFFFF, 0xFF8A00, 0x8B5CF6 };
    for (int k = 0; k < 8; ++k) {
        const float x = c.X + 22 + k * 38, y = c.Y + 168;
        const unsigned col = swatches[k];
        const int id = NextId();
        const bool sel = (f.color & 0xFFFFFF) == col;
        if (sel || IsHot(id)) {
            gp::Pen ring(sel ? pal::text : pal::muted, 2.0f);
            gr.DrawEllipse(&ring, x - 3, y - 3, 32.0f, 32.0f);
        }
        gp::SolidBrush b(gp::Color(255, (BYTE)(col >> 16), (BYTE)(col >> 8), (BYTE)col));
        gr.FillEllipse(&b, x, y, 26.0f, 26.0f);
        AddHit(gp::RectF(x - 4, y - 4, 34, 34), [col, changed] { g.cfg.fps.color = col; changed(); });
    }
    Slider(gr, c.X + 22, c.GetRight() - 22, c.Y + 216, L"Size", &f.size, 14, 48, 22, std::to_wstring(f.size) + L" px", 7, L"How tall the numbers are.");
    auto row = [&](float y, const wchar_t* name, const wchar_t* text, bool FpsSettings::*v) {
        const gp::RectF rr(c.X + 10, y, c.Width - 20, 50);
        const int id = NextId();
        RowHot(gr, rr, id);
        Text(gr, name, g.fLabel.get(), pal::text, gp::RectF(rr.X + 12, rr.Y + 6, 260, 20));
        Text(gr, text, g.fSmall.get(), pal::faint, gp::RectF(rr.X + 12, rr.Y + 26, rr.Width - 80, 18));
        DrawToggle(gr, rr.GetRight() - 52, rr.Y + 14, f.*v, IsHot(id));
        AddHit(rr, [v, changed] { g.cfg.fps.*v = !(g.cfg.fps.*v); changed(); });
    };
    row(c.Y + 284, L"Show 1% low", L"Your slowest moments: low means stutter", &FpsSettings::low);
    row(c.Y + 338, L"Dark box", L"Easier to read on bright scenes", &FpsSettings::panel);
    row(c.Y + 392, L"Only in fullscreen", L"Hides it over browsers and other windows", &FpsSettings::fullscreenOnly);
    gp::RectF pc(kRX, 100, kCW, 270);
    CardFrame(gr, pc, L"Preview");
    {
        const gp::RectF scene(pc.X + 16, pc.Y + 46, pc.Width - 32, pc.Height - 62);
        DrawPreviewScene(gr, scene);
        const gp::GraphicsState st = gr.Save();
        const SIZE z = DrawFps(gr, 0, -2000, f, 144, 97);              // only to measure it
        DrawFps(gr, f.corner % 2 ? scene.GetRight() - z.cx - 10 : scene.X + 10, f.corner / 2 ? scene.GetBottom() - z.cy - 10 : scene.Y + 10, f, 144, 97);
        gr.Restore(st);
    }

    gp::RectF sc(kRX, 386, kCW, 170);
    CardFrame(gr, sc, nullptr);
    const FpsMeter::State now = g.fps.Now();
    const bool ask = f.enabled && now == FpsMeter::Denied, bad = f.enabled && now == FpsMeter::Failed;
    std::wstring head = L"Off", text = L"Turn it on at the top. Windows asks for permission first.";
    if (ask) { head = L"Windows needs your OK"; text = L"Only administrators may see frame times. Press Allow and choose Yes."; }
    else if (bad) { head = L"It couldn't start"; text = L"Windows' frame log isn't available. Turn the counter off and on again."; }
    else if (f.enabled && now == FpsMeter::Starting) { head = L"Starting"; text = L"Choose Yes if Windows asks for permission."; }
    else if (f.enabled) { head = L"On"; text = L"It shows up as soon as the program in front draws frames."; }
    Status(gr, sc, ask || bad ? pal::warn : f.enabled ? pal::on : pal::faint, head, text);
    if (ask) Button(gr, gp::RectF(sc.X + 20, sc.GetBottom() - 50, 90, 34), L"Allow", [] { StartFps(true); Redraw(); }, 1);
    if (ask || (f.enabled && g.fps.Elevated())) {
        Button(gr, gp::RectF(sc.X + (ask ? 120.0f : 20.0f), sc.GetBottom() - 50, 150, 34), L"Never ask again", [] {
            if (!g.job.empty() || MessageBoxW(g.hwnd, L"This adds your Windows account to the group \"Performance Log Users\". Every program you run may then "
                L"read performance logs, like how fast games draw, without asking.\n\nIt works after you sign out or restart. You can undo it in Windows' group settings.\n\nContinue?",
                kAppName, MB_YESNO | MB_ICONQUESTION) != IDYES) return;
            StartJob(L"Asking Windows…", [hwnd = g.hwnd] () -> std::wstring {
                const int c = RunSelfElevated(hwnd, L"--fps-allow " + std::to_wstring(GetCurrentProcessId()), 30000);
                return c == 0 ? L"Done. Restart the PC once and it won't ask again." : c == -1 ? L"Nothing was changed." : L"Windows didn't accept the change.";
            });
        });
        g.hits.back().tip = L"Without this, Windows asks each time the counter starts.";
    }

    OptimizeFooter(gr);
}

// ------------------------------------------------------- RUST GRAPHICS ----

const wchar_t* const kGfxNames[] = { L"My settings", L"Light", L"Potato", L"Ultra potato" };

void RefreshGfx() {
    g.gfxFound = !RustConfigPath().empty();
    g.gfxRunning = RustRunning();
    g.gfxNow = RustGraphicsCheck(g.cfg.gfx.level, g.cfg.gfx.scale);
    g.gfxChecked = GetTickCount64();
}

// Rust writes its settings when it closes, so while it is open the change waits.
void ApplyGfx() {
    const int code = RustGraphicsApply(g.cfg.gfx.level, g.cfg.gfx.scale);
    g.cfg.gfx.pending = code == GFX_RUNNING;
    if (code == GFX_OK) g.jobResult = g.cfg.gfx.level ? std::wstring(kGfxNames[g.cfg.gfx.level]) + L" is set. Start Rust to see it." : L"Your own graphics settings are back.";
    else if (code == GFX_NOT_FOUND) g.jobResult = L"Rust's settings were not found. Start Rust once first.";
    else if (code == GFX_FAILED) g.jobResult = L"Rust's settings file could not be changed. Is it read-only?";
    else g.jobResult.clear();
    RefreshGfx();
    ScheduleSave();
    if (g.page == P_RUST) Redraw();
}

void DrawRustGraphics(gp::Graphics& gr) {
    GfxSettings& x = g.cfg.gfx;
    PageTitle(gr, L"Rust", L"Potato graphics for more FPS, on any card.");
    RustTabs(gr);

    const gp::RectF c(kX0, 100, kX1 - kX0, 146);
    CardFrame(gr, c, L"Graphics");
    static const wchar_t* texts[] = { L"What you had before", L"Extras off, looks fine", L"Flat and simple", L"As low as Rust goes" };
    static const wchar_t* tips[] = { L"Puts back every value from before the first change.", L"Turns off extras but keeps far players and bases easy to see.",
                                     L"Lowers textures, shadows, trees, grass, water and view distance. What you already have lower stays lower.",
                                     L"The least Rust can draw. Far players and bases get harder to see." };
    const float tw = (c.Width - 40 - 3 * 10) / 4;
    for (int k = 0; k < 4; ++k) {
        const gp::RectF t(c.X + 20 + k * (tw + 10), c.Y + 50, tw, 76);
        const int id = NextId();
        const bool sel = x.level == k;
        FillRound(gr, t, 12, sel ? pal::sel : Lerp(pal::item, pal::over, Hot(id, t)));
        if (sel) StrokeRound(gr, t, 12, pal::accentA, 1.5f);
        Text(gr, kGfxNames[k], g.fSeg.get(), sel ? pal::text : pal::soft, gp::RectF(t.X, t.Y + 16, t.Width, 22), 1);
        Text(gr, texts[k], g.fSmall.get(), pal::muted, gp::RectF(t.X, t.Y + 40, t.Width, 18), 1);
        AddHit(t, [k] { g.cfg.gfx.level = k; ApplyGfx(); }, nullptr, -1, tips[k]);
    }

    const gp::RectF rc(kLX, 262, kCW, 146);
    CardFrame(gr, rc, L"Sharpness");
    Slider(gr, rc.X + 22, rc.GetRight() - 22, rc.Y + 58, L"Render resolution", &x.scale, 40, 100, 100, std::to_wstring(x.scale) + L"%", 6,
           L"Lower is blurrier but helps a weak graphics card the most. Needs a level other than My settings.");

    const gp::RectF sc(kRX, 262, kCW, 146);
    CardFrame(gr, sc, nullptr);
    const bool waiting = x.pending && g.gfxRunning;
    std::wstring head, text;
    if (!g.gfxFound) { head = L"Rust wasn't found"; text = L"Install it with Steam and start it once, so it makes its settings file."; }
    else if (waiting) { head = L"Close Rust to finish"; text = L"Rust overwrites its settings when it closes. Rads sets yours right after that, so keep it open in the tray."; }
    else if (x.level == 0) { head = L"Your own settings"; text = L"Pick a level above. Your settings are saved first."; }
    else { head = std::wstring(kGfxNames[x.level]) + L" is set"; text = std::to_wstring(g.gfxNow.same) + L" of " + std::to_wstring(g.gfxNow.total) + L" settings are in Rust's file. Fewer after playing means Rust changed some back."; }
    Status(gr, sc, !g.gfxFound || waiting ? pal::warn : x.level ? pal::on : pal::faint, head, text);
    OptimizeFooter(gr);
}

// --------------------------------------------------------------- SOUND ----

void RefreshBass() {
    const SoundSettings before = g.sound;
    g.output = ReadSound();
    g.sound = g.output.now;                                 // what isn't in use right now keeps its last value
    if (g.sound.mode != SOUND_BASS) { g.sound.gain = std::clamp(before.gain, 3, g.output.MaxGain()); g.sound.hz = before.hz; }
    if (g.sound.mode != SOUND_STEPS) g.sound.cut = before.cut;
    g.bassChecked = GetTickCount64();
}

// Sets the sound, which is heard at once. live: called while a slider moves.
void ApplyBass(bool live) {
    if (!g.output.Ready() || !g.job.empty()) return;
    if (live && (g.bassLocked || GetTickCount64() - g.bassApplied < 120)) return;
    g.bassApplied = g.bassChecked = GetTickCount64();
    const int code = ApplySound(g.output, g.sound);
    g.bassLocked = code == BASS_DENIED;
    if (live) return;
    auto say = [](int c) -> std::wstring {
        return c == BASS_OK ? L"" : c == BASS_NO_APO ? L"Equalizer APO was not found." : c == -1 ? L"That needs permission on this PC, because Equalizer APO's folder is locked."
             : L"Windows didn't accept that sound setting.";
    };
    if (code == BASS_DENIED) {
        StartJob(L"Setting the sound…", [hwnd = g.hwnd, args = BassArgs(g.sound), say] { return say(RunSelfElevated(hwnd, L"--bass " + args, 30000)); });
        return;
    }
    g.jobResult = say(code);
    Redraw();
}

// A round slider that looks like the face of a radiation meter: lights around it and a needle.
constexpr float kDialFrom = 150, kDialSweep = 240;
void Dial(gp::Graphics& gr, float cx, float cy, float R, int* v, int max, int step, bool usable, const wchar_t* tip) {
    const int sid = (int)g.sliders.size(), id = NextId();
    const bool drag = usable && g.dragSlider == sid;
    const float at = Animate(AnimKey(4, cx, cy), usable ? (float)*v / max : 0.0f, drag ? 90.0f : 420.0f);
    const float h = Animate(AnimKey(1, cx, cy), usable && (IsHot(id) || drag) ? 1.0f : 0.0f, 180);
    auto spot = [&](float t, float r) { const float a = (kDialFrom + kDialSweep * t) * 3.14159265f / 180; return gp::PointF(cx + std::cos(a) * r, cy + std::sin(a) * r); };
    const gp::Color low = pal::on, mid = g.theme.light ? gp::Color(255, 224, 160, 0) : gp::Color(255, 255, 214, 10), high(255, 255, 69, 58);
    auto zone = [&](float t) { return t < 0.55f ? Lerp(low, mid, t / 0.55f) : Lerp(mid, high, (t - 0.55f) / 0.45f); };

    constexpr int n = 49;
    for (int k = 0; k < n; ++k) {
        const float t = k / (n - 1.0f);
        const bool lit = at > 0.002f && t <= at + 0.001f;
        gp::Pen p(lit ? zone(t) : pal::track, 4.6f);
        p.SetStartCap(gp::LineCapRound);
        p.SetEndCap(gp::LineCapRound);
        gr.DrawLine(&p, spot(t, R - 13), spot(t, R));
    }
    for (int db = 0; db <= max; db += db == 18 && max == 21 ? 3 : 6) {
        const gp::PointF p = spot((float)db / max, R - 31);
        Text(gr, std::to_wstring(db), g.fSection.get(), usable ? pal::muted : pal::faint, gp::RectF(p.X - 16, p.Y - 10, 32, 20), 1);
    }
    const gp::PointF tip1 = spot(at, R - 46), l = spot(at + 0.375f, 5), r = spot(at - 0.375f, 5);      // 90 degrees to each side
    const gp::PointF needle[3] = { l, tip1, r };
    const gp::Color ink = usable ? pal::accentA : pal::track;
    gp::SolidBrush nb(ink), hub(pal::item);
    gr.FillPolygon(&nb, needle, 3);
    gr.FillEllipse(&nb, cx - 11 - h, cy - 11 - h, 22 + 2 * h, 22 + 2 * h);
    gr.FillEllipse(&hub, cx - 5, cy - 5, 10.0f, 10.0f);
    Text(gr, *v && usable ? L"+" + std::to_wstring(*v) + L" dB" : std::wstring(L"Off"), g.fBig.get(), usable ? pal::text : pal::faint, gp::RectF(cx - 90, cy + R * 0.36f, 180, 42), 1);
    if (!usable) { AddHit(gp::RectF(cx - R, cy - R, 2 * R, 1.6f * R), nullptr); return; }
    g.sliders.push_back({ v, 0, max, 0, cx, cx, 5, cy, step });
    AddHit(gp::RectF(cx - R - 6, cy - R - 6, 2 * R + 12, 1.62f * R + 6), nullptr, nullptr, sid, tip);
}

// Small buttons of which one is chosen.
void Choices(gp::Graphics& gr, float x, float y, float width, std::initializer_list<const wchar_t*> names, int sel, bool usable, std::function<void(int)> pick) {
    const float gap = 6, w = (width - gap * (names.size() - 1)) / names.size();
    int i = 0;
    for (const wchar_t* n : names) {
        const gp::RectF r(x + i * (w + gap), y, w, 32);
        const int id = NextId();
        const bool on = usable && i == sel;
        FillRound(gr, r, 10, on ? pal::accentA : Lerp(pal::item, pal::over, usable ? Hot(id, r) : 0));
        Text(gr, n, g.fSection.get(), on ? pal::onAccent : usable ? pal::soft : pal::faint, r, 1);
        if (usable) AddHit(r, [pick, i] { pick(i); });
        ++i;
    }
}

void DrawSoundCurve(gp::Graphics& gr, const gp::RectF& p, bool on) {
    FillRound(gr, p, 12, pal::item);
    const float left = p.X + 12, right = p.GetRight() - 12, zero = p.Y + 38, perDb = (p.Height - 38 - 26) / 22;
    auto xOf = [&](double hz) { return left + (float)(std::log10(hz / 20) / 3) * (right - left); };
    gp::Pen grid(pal::over, 1.0f);
    for (const auto& [hz, name] : { std::pair{ 50, L"50 Hz" }, { 200, L"200" }, { 1000, L"1k" }, { 5000, L"5k" } })
        Text(gr, name, g.fNav.get(), pal::muted, gp::RectF(xOf(hz) - 24, p.GetBottom() - 20, 48, 16), 1);
    gr.DrawLine(&grid, left, zero, right, zero);
    std::vector<gp::PointF> pts;
    for (int i = 0; i <= 110; ++i) {
        const float db = on ? (float)SoundLevel(g.output.path, g.sound, 20 * std::pow(10, 3 * i / 110.0)) : 0.0f;
        pts.push_back({ left + (right - left) * i / 110, std::clamp(zero - perDb * db, p.Y + 6, p.GetBottom() - 22) });
    }
    gp::Pen line(on ? pal::accentA : pal::faint, 2.6f);
    line.SetLineJoin(gp::LineJoinRound);
    gr.DrawLines(&line, pts.data(), (INT)pts.size());
}

void OpenOutputChooser() {                                  // Equalizer APO's own window
    const std::wstring dir = BassConfigDir(), exe = dir.substr(0, dir.find_last_of(L'\\')) + L"\\";
    for (const wchar_t* name : { L"DeviceSelector.exe", L"Configurator.exe" })       // its name before and after 1.4
        if (GetFileAttributesW((exe + name).c_str()) != INVALID_FILE_ATTRIBUTES) { OpenLink(exe + name); return; }
    g.jobResult = L"Equalizer APO's device window was not found.";
    Redraw();
}

// One kind of sound and how much louder or quieter it gets: bars to the right of the middle are louder.
void EffectBar(gp::Graphics& gr, float x, float y, float w, const wchar_t* name, double db, bool on, bool wanted) {
    const float at = Animate(AnimKey(4, x, y), on ? (float)std::clamp(db / 24, -1.0, 1.0) : 0.0f, 420);
    const int shown = on ? (int)std::lround(db) : 0;
    Text(gr, name, g.fLabel.get(), on ? pal::text : pal::muted, gp::RectF(x, y, w - 80, 20));
    Text(gr, (shown > 0 ? L"+" : shown < 0 ? L"\u2212" : L"") + std::to_wstring(std::abs(shown)) + L" dB", g.fSeg.get(),
         !on || !shown ? pal::faint : wanted ? pal::on : pal::muted, gp::RectF(x + w - 80, y, 80, 20), 2);
    const float mid = x + w * 0.42f, by = y + 26, len = at > 0 ? at * (x + w - mid) : -at * (mid - x);
    FillRound(gr, gp::RectF(x, by, w, 7), 3.5f, pal::track);
    if (len > 1) FillRound(gr, gp::RectF(at > 0 ? mid : mid - len, by, std::max(len, 7.0f), 7), 3.5f, wanted ? pal::on : pal::muted);
    gp::Pen tick(pal::muted, 1.5f);
    gr.DrawLine(&tick, mid, by - 3, mid, by + 10);
}

void SetSoundMode(int mode) {
    if (!g.output.Ready()) return;
    g.sound.mode = mode;
    ApplyBass(false);
    Redraw();
}

void DrawBass(gp::Graphics& gr) {
    SoundSettings& b = g.sound;
    const SoundOutput& o = g.output;
    const bool ready = o.Ready(), apo = o.path == SoundPath::Apo;
    const int max = o.MaxGain(), mode = ready ? b.mode : SOUND_OFF;
    PageTitle(gr, L"Sound", L"Hear footsteps and headshots better.");

    static const wchar_t* names[] = { L"Off", L"Footsteps & headshots", L"Bass boost" };
    static const wchar_t* texts[] = { L"Normal sound", L"For games", L"For music, hides footsteps" };
    static const wchar_t* tips[] = { L"Your sound as it was.", L"Everything quiet gets much louder and gunfire is held back. Start with your volume low.",
                                     L"More bass makes everything else quieter, so use it for music and not to hear steps." };
    const int order[] = { SOUND_STEPS, SOUND_BASS, SOUND_OFF };
    const float tw = (kX1 - kX0 - 2 * 12) / 3;
    for (int i = 0; i < 3; ++i) {
        const int m = order[i];
        const gp::RectF t(kX0 + i * (tw + 12), 100, tw, 78);
        const int id = NextId();
        const bool sel = ready && m == mode;
        FillRound(gr, t, 16, sel ? pal::sel : Lerp(pal::card, pal::over, ready ? Hot(id, t) : 0));
        StrokeRound(gr, t, 16, sel ? pal::accentA : pal::cardLine, sel ? 1.6f : 1.0f);
        Text(gr, names[m], g.fCard.get(), ready ? pal::text : pal::faint, gp::RectF(t.X, t.Y + 15, t.Width, 24), 1);
        Text(gr, texts[m], g.fSmall.get(), sel ? pal::soft : pal::muted, gp::RectF(t.X, t.Y + 42, t.Width, 18), 1);
        if (ready) AddHit(t, [m] { SetSoundMode(m); }, nullptr, -1, tips[m]);
    }

    const gp::RectF c(kLX, 194, kCW, 392);
    if (mode == SOUND_BASS) {
        CardFrame(gr, c, L"Bass");
        Dial(gr, c.X + c.Width / 2, c.Y + 190, 134, &b.gain, max, o.Step(), ready, L"Drag, or use the mouse wheel.");
        const int levels[] = { 6, 12, 18, max };
        int sel = -1;
        for (int i = 3; i >= 0; --i) if (b.gain == levels[i]) sel = i;
        Choices(gr, c.X + 18, c.GetBottom() - 50, c.Width - 36, { L"Light", L"Punch", L"Heavy", L"Max" }, sel, ready, [max](int i) {
            const int to[] = { 6, 12, 18, max };
            g.sound.gain = to[i];
            ApplyBass(false);
            Redraw();
        });
    } else {
        CardFrame(gr, c, L"What it does");
        const bool on = mode == SOUND_STEPS;
        const StepsEffect e = StepsLevels(o.path, b);
        const float x = c.X + 22, w = c.Width - 44;
        EffectBar(gr, x, c.Y + 58, w, L"Footsteps", e.steps, on, true);
        EffectBar(gr, x, c.Y + 122, w, L"Footsteps after gunfire", e.afterShots, on, true);
        EffectBar(gr, x, c.Y + 186, w, L"Headshots", e.headshots, on, true);
        EffectBar(gr, x, c.Y + 250, w, L"Gunfire", e.gunfire, on, false);
        EffectBar(gr, x, c.Y + 314, w, L"Wind and rumble", e.rumble, on, false);
    }

    const gp::RectF sc(kRX, 194, kCW, 144);
    CardFrame(gr, sc, nullptr);
    std::wstring head = o.name, text;
    switch (o.path) {
    case SoundPath::Windows: text = mode == SOUND_BASS ? L"Windows makes room for the bass by playing the rest quieter, so turn your volume up."
                                  : mode == SOUND_STEPS ? L"On. Can't hear a difference? Restart your game once." : L"Ready. Nothing to install."; break;
    case SoundPath::Apo: text = mode ? L"On, through Equalizer APO." : L"Ready, through Equalizer APO."; break;
    case SoundPath::EffectsOff: text = L"Audio enhancements are off for this output. Turn them on in Windows' sound settings."; break;
    case SoundPath::NotSupported: text = o.apoInstalled ? L"Its driver has no sound effects. Press Choose outputs, tick it and restart the PC." : L"Its driver has no sound effects. The free Equalizer APO adds them."; break;
    default: head = L"No sound output"; text = L"Connect your headset or speakers.";
    }
    Status(gr, sc, !ready ? pal::warn : mode ? pal::on : pal::faint, head, text);
    const gp::RectF b1(sc.X + 18, sc.GetBottom() - 48, 142, 32);
    if (o.path == SoundPath::NotSupported && !o.apoInstalled) Button(gr, b1, L"Get Equalizer APO", [] { OpenLink(L"https://sourceforge.net/projects/equalizerapo/"); }, 1);
    else if (apo || o.path == SoundPath::NotSupported) Button(gr, b1, L"Choose outputs", [] { OpenOutputChooser(); }, apo ? 0 : 1);
    else Button(gr, b1, L"Sound settings", [] { OpenLink(L"ms-settings:sound"); });

    if (mode) {
        const gp::RectF gc(kRX, 354, kCW, 232);
        const float x0 = gc.X + 22, x1 = gc.GetRight() - 22;
        CardFrame(gr, gc, mode == SOUND_BASS ? L"What it does" : L"Adjust");
        if (mode == SOUND_BASS) {
            DrawSoundCurve(gr, gp::RectF(gc.X + 18, gc.Y + 48, gc.Width - 36, 112), ready);
            Slider(gr, x0, x1, gc.Y + 172, L"Boost sounds below", &b.hz, 50, 300, 80, std::to_wstring(b.hz) + L" Hz", 5, L"Low is deep rumble, high is more warmth.");
        } else {
            Slider(gr, x0, x1, gc.Y + 56, L"Cut rumble below", &b.cut, 50, 300, 200, std::to_wstring(b.cut) + L" Hz", 5,
                   L"Higher removes more wind, engines and boom, so steps stand out. Lower keeps a fuller sound.");
            if (apo) SwitchRow(gr, gp::RectF(gc.X + 8, gc.Y + 116, gc.Width - 16, 56), L"Prevent distortion", L"Plays the rest quieter instead", b.protect,
                               [] { g.sound.protect = !g.sound.protect; ApplyBass(false); Redraw(); });
            else Text(gr, L"Turn it off for music and calls: it makes quiet noise louder too.", g.fSmall.get(), pal::muted, gp::RectF(gc.X + 20, gc.Y + 126, gc.Width - 40, 40), 0, true);
        }
    }
    OptimizeFooter(gr);
}
// Real edit controls can't move or fade, so they appear when the page has settled; until then the page draws their text.
void ShowEdits() {
    g.editsPending = Transitioning() || IntroRunning();
    auto show = [](HWND e, bool on) { if (((GetWindowLongW(e, GWL_STYLE) & WS_VISIBLE) != 0) != on) ShowWindow(e, on ? SW_SHOWNA : SW_HIDE); };
    const bool ready = !g.editsPending;
    show(g.name, ready && g.page == P_COLOR);
    for (HWND e : g.resEdit) show(e, ready && g.page == P_RES && !g.pending.active);
}

// ----------------------------------------------------------- SETTINGS ----

void SetMenuTheme(bool light);

// Gives the window the colors of a theme. `animate`: it spreads from the mouse across the old one.
void ApplyTheme(int index, bool animate) {
    if (animate && g.motion && g.back) {
        if (!g.snap) { g.snap = CreateCompatibleDC(g.back); g.snapBmp = CreateCompatibleBitmap(g.back, g.backW, g.backH); SelectObject(g.snap, g.snapBmp); }
        BitBlt(g.snap, 0, 0, g.backW, g.backH, g.back, 0, 0, SRCCOPY);
        GetCursorPos(&g.revealAt);
        ScreenToClient(g.hwnd, &g.revealAt);
        g.revealStart = NowMs();
    }
    g.theme = kThemes[index];
    pal::Use(Palette::From(g.theme));
    g.bgDirty = true;
    if (g.bgBrush) DeleteObject(g.bgBrush);
    if (g.fieldBrush) DeleteObject(g.fieldBrush);
    g.bgBrush = CreateSolidBrush(pal::bg.ToCOLORREF());
    g.fieldBrush = CreateSolidBrush(pal::item.ToCOLORREF());
    SetMenuTheme(g.theme.light);
    if (!g.hwnd) return;
    SetClassLongPtrW(g.hwnd, GCLP_HBRBACKGROUND, (LONG_PTR)g.bgBrush);
    const BOOL dark = !g.theme.light;
    const COLORREF cap = pal::side.ToCOLORREF(), txt = pal::soft.ToCOLORREF(), border = pal::cardLine.ToCOLORREF();
    DwmSetWindowAttribute(g.hwnd, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &dark, sizeof(dark));
    DwmSetWindowAttribute(g.hwnd, 35 /*DWMWA_CAPTION_COLOR*/, &cap, sizeof(cap));
    DwmSetWindowAttribute(g.hwnd, 36 /*DWMWA_TEXT_COLOR*/, &txt, sizeof(txt));
    DwmSetWindowAttribute(g.hwnd, 34 /*DWMWA_BORDER_COLOR*/, &border, sizeof(border));
    RedrawWindow(g.hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
}

void DrawThemes(gp::Graphics& gr) {
    static const std::vector<Palette> all = [] { std::vector<Palette> v; for (const Theme& t : kThemes) v.push_back(Palette::From(t)); return v; }();
    const float gap = 16, w = (kX1 - kX0 - (kThemeCount - 1) * gap) / kThemeCount, hgt = 214;
    const int current = FindTheme(g.cfg.theme);
    for (int i = 0; i < kThemeCount; ++i) {
        const Palette& p = all[(size_t)i];
        const gp::RectF r(kX0 + i * (w + gap), 100, w, hgt);
        CardFrame(gr, r, nullptr);
        const int id = NextId();
        const float h = Hot(id, r), s = Animate(AnimKey(12, r.X, r.Y), i == current ? 1.0f : 0.0f, 260);
        // a tiny version of the window
        const gp::RectF v(r.X + 14, r.Y + 14, r.Width - 28, 138);
        FillRound(gr, v, 11, p.bg);
        StrokeRound(gr, v, 11, p.cardLine);
        FillRound(gr, gp::RectF(v.X + 8, v.Y + 22, 20, v.Height - 30), 7, p.card);
        for (int k = 0; k < 4; ++k) FillRound(gr, gp::RectF(v.X + 14, v.Y + 31 + k * 17, 8, 8), 4, k == 1 ? p.accentA : p.track);
        const gp::RectF a1(v.X + 36, v.Y + 22, (v.Width - 52) / 2, v.Height - 30), a2(a1.GetRight() + 8, a1.Y, a1.Width, a1.Height);
        FillRound(gr, a1, 8, p.card);
        FillRound(gr, a2, 8, p.card);
        const float cx = a1.X + a1.Width / 2, cy = a1.Y + 48;
        gp::Pen ring(p.track, 6.0f), arc(p.accentA, 6.0f);
        gr.DrawArc(&ring, cx - 23, cy - 23, 46.0f, 46.0f, 150.0f, 240.0f);
        gr.DrawArc(&arc, cx - 23, cy - 23, 46.0f, 46.0f, 150.0f, 150.0f);
        for (int k = 0; k < 3; ++k) {
            FillRound(gr, gp::RectF(a2.X + 10, a2.Y + 14 + k * 21, a2.Width - 44, 5), 2.5f, p.soft);
            FillRound(gr, gp::RectF(a2.GetRight() - 27, a2.Y + 11 + k * 21, 18, 10), 5, k == 2 ? p.toggle : p.accentA);
        }
        FillRound(gr, gp::RectF(a2.X + 10, a2.Y + 80, a2.Width - 20, 15), 7.5f, p.accentA);
        Text(gr, kThemes[i].name, g.fCard.get(), pal::text, gp::RectF(r.X + 16, r.Y + 164, 120, 34));
        if (s > 0.01f) Text(gr, L"In use", g.fSection.get(), WithAlpha(pal::accentText, (int)(255 * s)), gp::RectF(r.GetRight() - 96, r.Y + 164, 80, 34), 2);
        if (h > 0.01f || s > 0.01f) StrokeRound(gr, r, 16, Lerp(WithAlpha(pal::tick, (int)(255 * h)), pal::accentA, s), 1 + 0.8f * s);
        AddHit(r, [i] {
            if (g.cfg.theme == kThemes[i].id) return;
            g.cfg.theme = kThemes[i].id;
            ApplyTheme(i, true);
            ScheduleSave();
        });
    }
    const gp::RectF c(kX0, 100 + hgt + 16, kX1 - kX0, 132);
    CardFrame(gr, c, nullptr);
    SwitchRow(gr, gp::RectF(c.X + 8, c.Y + 8, c.Width - 16, 56), L"Animations", L"Movement in the app and the opening", g.cfg.animations,
              [] { g.cfg.animations = !g.cfg.animations; UpdateMotion(); ScheduleSave(); Redraw(); });
    SwitchRow(gr, gp::RectF(c.X + 8, c.Y + 68, c.Width - 16, 56), L"Startup sound", L"The clicks when the app opens", g.cfg.startupSound,
              [] { g.cfg.startupSound = !g.cfg.startupSound; ScheduleSave(); Redraw(); });
    DrawFooter(gr);
}
void SettingRow(gp::Graphics& gr, float y, const std::wstring& title, const std::wstring& desc) {
    Text(gr, title, g.fLabel.get(), pal::text, gp::RectF(kX0 + 22, y + 9, 420, 20));
    Text(gr, desc, g.fSmall.get(), pal::muted, gp::RectF(kX0 + 22, y + 29, 560, 18));
}

void DrawSettings(gp::Graphics& gr) {
    PageTitle(gr, L"Settings", g.setTab ? std::wstring(L"How Rads looks and sounds.") : g.engine.VibranceBackendName());
    Tabs(gr, kX0 + 122, { L"General", L"Look" }, g.setTab, [](int i) { g.setTab = i; });
    if (g.setTab) { DrawThemes(gr); return; }
    gp::RectF c(kX0, 100, kX1 - kX0, 446);
    CardFrame(gr, c, nullptr);
    const float bx = kX1 - 22;
    float y = c.Y + 8;
    auto sep = [&](float yy) { gp::Pen p(pal::cardLine, 1.0f); gr.DrawLine(&p, kX0 + 20, yy, kX1 - 20, yy); };

    auto toggleRow = [&](const std::wstring& t, const std::wstring& d, bool on, std::function<void()> fn) {
        SettingRow(gr, y, t, d);
        gp::RectF r(kX0 + 10, y + 4, kX1 - kX0 - 20, 54);
        const int id = NextId();
        RowHot(gr, r, id);
        DrawToggle(gr, bx - 38, y + 19, on, IsHot(id));
        AddHit(r, std::move(fn));
        y += 62;
        sep(y - 4);
    };
    auto buttonRow = [&](const std::wstring& t, const std::wstring& d, const std::wstring& label, std::function<void()> fn, int style = 0) {
        SettingRow(gr, y, t, d);
        Button(gr, gp::RectF(bx - 120, y + 13, 120, 32), label, std::move(fn), style);
        y += 62;
        sep(y - 4);
    };

    toggleRow(L"Start with Windows", L"Starts hidden in the tray and turns your setup back on after a reboot.", g.startup,
              [] { SetStartupEnabled(!g.startup); g.startup = IsStartupEnabled(); Redraw(); });
    SettingRow(gr, y, L"Display", L"Which display colors, crosshair and resolution apply to.");
    Chip(gr, gp::RectF(bx - 220, y + 13, 220, 32), g.cfg.monitor.empty() ? std::wstring(L"All displays") : ShortDevice(g.cfg.monitor),
         [](const gp::RectF& r) { ShowDisplayMenu(r); });
    y += 62; sep(y - 4);
    buttonRow(L"Unlock full gamma range", L"Lets Windows accept strong brightness and contrast settings (admin).", L"Unlock…", [] { UnlockGammaRange(); });
    buttonRow(L"Reset displays to default colors", L"Use this if colors looked wrong before the app started.", L"Reset", [] {
        if (MessageBoxW(g.hwnd, L"Treat a plain linear ramp as each display's default?", kAppName, MB_YESNO | MB_ICONQUESTION) == IDYES) {
            g.engine.ResetToLinear();
            ApplyCurrent(true);
        }
    });
    buttonRow(L"Profiles folder", L"Your profiles and game configs are saved in profiles.ini.", L"Open",
              [] { ShellExecuteW(g.hwnd, L"open", ConfigDir().c_str(), nullptr, nullptr, SW_SHOWNORMAL); });
    buttonRow(L"Help & hotkeys", L"Ctrl+Alt+V power · Ctrl+Alt+X crosshair · Ctrl+Alt+1–9 profiles", L"View", [] { ShowAbout(); });
    SettingRow(gr, y, L"Exit Rads", L"Closing the window keeps it in the tray. Exit quits fully; colors stay on if Power is on.");
    Button(gr, gp::RectF(bx - 120, y + 13, 120, 32), L"Exit", [] { DestroyWindow(g.hwnd); }, 2);
    DrawFooter(gr);
}

// --------------------------------------------------------------- frame ----

void DrawAll(gp::Graphics& gr) {
    g.hits.clear();
    g.sliders.clear();
    g.veils.clear();
    g.blockIndex = 0;
    g.hitClip = {};
    gr.GetTransform(g.base.get());
    DrawSidebar(gr);
    {
        switch (g.page) {
        case P_HOME: DrawHome(gr); break;
        case P_COLOR: DrawColor(gr); break;
        case P_CROSS: DrawCrosshairPage(gr); break;
        case P_FPS: DrawFpsPage(gr); break;
        case P_GAMES: DrawGames(gr); break;
        case P_RES: DrawResolution(gr); break;
        case P_RGB: if (g.fanTab) DrawFans(gr); else DrawRgb(gr); break;
        case P_RUST: if (g.rustTab) DrawRustGraphics(gr); else DrawRust(gr); break;
        case P_BASS: DrawBass(gr); break;
        case P_OPTIMIZE:
            if (g.optTab == 0) DrawPerformance(gr);
            else if (g.optTab == 1) DrawCustomize(gr);
            else DrawWindhawk(gr);
            break;
        case P_SETTINGS: DrawSettings(gr); break;
        default: break;
        }
    }
    gr.SetTransform(g.base.get());
    DrawCaption(gr);
}

// The opening, drawn over the page itself: the page is blurred and darkened, and the meter picks up radiation. Its
// lights flash on the clicks that can be heard, the symbol turns faster and the reading climbs. Then it all fades away.
void DrawWelcome(HDC target) {
    const double t = g.now - g.introStart;
    const float fade = 1.0f - Clamp01((t - kWelcomeFill) / kWelcomeFade);
    const float prog = Clamp01(t / kWelcomeFill);
    const int W = g.backW, H = g.backH;
    if (W > 0 && H > 0 && g.introCached != g.introStart) {      // nothing on the page changes meanwhile, so once is enough
        g.introCached = g.introStart;
        // Blur by shrinking the frame to a tiny bitmap and stretching it back up.
        const int sw = std::max(1, W / 14), sh = std::max(1, H / 14);
        if (!g.blurDC || g.blurW != sw || g.blurH != sh) {
            if (g.blurDC) { DeleteDC(g.blurDC); DeleteObject(g.blurBmp); }
            g.blurDC = CreateCompatibleDC(target);
            BITMAPINFO bi{};
            bi.bmiHeader = { sizeof(BITMAPINFOHEADER), sw, -sh, 1, 32, BI_RGB, 0, 0, 0, 0, 0 };
            void* bits = nullptr;
            g.blurBmp = CreateDIBSection(g.blurDC, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
            SelectObject(g.blurDC, g.blurBmp);
            g.blurW = sw; g.blurH = sh;
        }
        if (!g.blurBig || g.blurBigW != W || g.blurBigH != H) {
            if (g.blurBig) { DeleteDC(g.blurBig); DeleteObject(g.blurBigBmp); }
            g.blurBig = CreateCompatibleDC(target);
            g.blurBigBmp = CreateCompatibleBitmap(target, W, H);
            SelectObject(g.blurBig, g.blurBigBmp);
            g.blurBigW = W; g.blurBigH = H;
            if (g.sharpDC) { DeleteDC(g.sharpDC); DeleteObject(g.sharpBmp); }
            g.sharpDC = CreateCompatibleDC(target);
            g.sharpBmp = CreateCompatibleBitmap(target, W, H);
            SelectObject(g.sharpDC, g.sharpBmp);
        }
        BitBlt(g.sharpDC, 0, 0, W, H, target, 0, 0, SRCCOPY);
        if (!g.veilDC) {
            g.veilDC = CreateCompatibleDC(target);
            BITMAPINFO bi{};
            bi.bmiHeader = { sizeof(BITMAPINFOHEADER), 1, 1, 1, 32, BI_RGB, 0, 0, 0, 0, 0 };
            void* bits = nullptr;
            g.veilBmp = CreateDIBSection(g.veilDC, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
            SelectObject(g.veilDC, g.veilBmp);
            g.veilBits = bits;
        }
        SetStretchBltMode(g.blurDC, HALFTONE);
        SetBrushOrgEx(g.blurDC, 0, 0, nullptr);
        StretchBlt(g.blurDC, 0, 0, sw, sh, target, 0, 0, W, H, SRCCOPY);
        SetStretchBltMode(g.blurBig, HALFTONE);
        SetBrushOrgEx(g.blurBig, 0, 0, nullptr);
        StretchBlt(g.blurBig, 0, 0, W, H, g.blurDC, 0, 0, sw, sh, SRCCOPY);
        // Dark veil over the blurred copy, then lay it over the sharp page, fading out at the end.
        if (g.veilBits) {
            *static_cast<uint32_t*>(g.veilBits) = 0xFF000000u | ((uint32_t)pal::bg.GetR() << 16) |
                                                 ((uint32_t)pal::bg.GetG() << 8) | (uint32_t)pal::bg.GetB();
            const BLENDFUNCTION veil{ AC_SRC_OVER, 0, 150, 0 };
            GdiAlphaBlend(g.blurBig, 0, 0, W, H, g.veilDC, 0, 0, 1, 1, veil);
        }
    }
    if (fade < 1) {
        BitBlt(target, 0, 0, W, H, g.sharpDC, 0, 0, SRCCOPY);
        const BLENDFUNCTION lay{ AC_SRC_OVER, 0, (BYTE)std::lround(255 * fade), 0 };
        GdiAlphaBlend(target, 0, 0, W, H, g.blurBig, 0, 0, W, H, lay);
    } else {
        BitBlt(target, 0, 0, W, H, g.blurBig, 0, 0, SRCCOPY);
    }
    gp::Graphics gr(target);
    gr.SetSmoothingMode(gp::SmoothingModeAntiAlias);
    gr.SetTextRenderingHint(gp::TextRenderingHintClearTypeGridFit);
    gr.SetPixelOffsetMode(gp::PixelOffsetModeHalf);
    gr.ScaleTransform(g.sc, g.sc);
    gr.TranslateTransform(0, kTop);
    const BYTE a = (BYTE)std::lround(255 * fade);
    {
        const float level = (float)Geiger::Level(t), cx = kW / 2, cy = kH / 2 - 62;
        MeterLook look;
        look.alpha = fade;
        for (float& l : look.lights) l = 0;
        const auto& clicks = GeigerTrack().clicks;
        float kick = 0;
        size_t n = 0;
        for (; n < clicks.size() && clicks[n] <= t; ++n) {
            const float left = (float)std::exp(-(t - clicks[n]) / 55);
            look.lights[n % 3] = std::max(look.lights[n % 3], left);
            kick = std::max(kick, left);
        }
        const double turn = 0.0011 * t + t * t * 0.0000022;                 // which part of the symbol is lit, faster and faster
        for (int i = 0; i < 3; ++i) {
            const double off = std::fabs(std::remainder(turn - i, 3.0));
            look.blades[i] = std::max(level * level * 0.75f, (float)std::max(0.0, 1 - off)) * (0.25f + 0.75f * level);
        }
        char reading[8];
        if (t < 260) strcpy_s(reading, "0.16");                             // like at rest, then it counts what comes in
        else sprintf_s(reading, "%d", (int)(500 * std::pow(Clamp01((t - 260) / (kWelcomeFill - 360)), 2.2f)) + (level > 0.05f && t < kWelcomeFill - 100 ? (int)(n * 7 % 9) : 0));
        look.reading = reading;

        const float gr0 = 230 + 40 * level + 14 * kick * level;             // the air around it glows
        if (const int size = S(2 * 284); g.haloSize != size) {
            if (g.haloDC) { DeleteDC(g.haloDC); DeleteObject(g.haloBmp); }
            g.haloDC = CreateCompatibleDC(target);
            g.haloSize = size;
            BITMAPINFO bi{};
            bi.bmiHeader = { sizeof(BITMAPINFOHEADER), size, -size, 1, 32, BI_RGB, 0, 0, 0, 0, 0 };
            void* bits = nullptr;
            g.haloBmp = CreateDIBSection(g.haloDC, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
            SelectObject(g.haloDC, g.haloBmp);
            if (auto* px = static_cast<uint32_t*>(bits)) for (int y = 0; y < size; ++y) for (int x = 0; x < size; ++x) {
                const float k = 1 - Clamp01(std::hypot(x + 0.5f - size / 2.0f, y + 0.5f - size / 2.0f) * 2 / size), v = k * k * (3 - 2 * k);
                *px++ = (uint32_t)(255 * v) << 24 | (uint32_t)(190 * v) << 16 | (uint32_t)(235 * v) << 8 | (uint32_t)(40 * v);
            }
        }
        const BLENDFUNCTION glow{ AC_SRC_OVER, 0, (BYTE)(fade * level * (85 + 40 * kick)), AC_SRC_ALPHA };
        GdiAlphaBlend(target, S(cx - gr0), S(cy - gr0 + kTop), S(2 * gr0), S(2 * gr0), g.haloDC, 0, 0, g.haloSize, g.haloSize, glow);

        const gp::GraphicsState was = gr.Save();
        const float in = EaseOut(t / 380), side = n % 2 ? 1.0f : -1.0f;     // it slides in and shakes a little with the clicks
        gr.TranslateTransform(cx + side * kick * level * 2.2f, cy + (1 - in) * 46);
        gr.RotateTransform(side * kick * level * 0.9f);
        look.alpha *= Clamp01(t / 260);
        DrawMeter(gr, 0, 0, 150, look);
        gr.Restore(was);
    }
    Text(gr, L"Rads", g.fBig.get(), WithAlpha(pal::text, a), gp::RectF(0, kH / 2 + 104, kW, 46), 1);
    const gp::RectF bar(kW / 2 - 150, kH / 2 + 164, 300, 6);
    FillRound(gr, bar, 3, WithAlpha(pal::text, (int)(46 * fade)));
    const float fw = bar.Width * std::max(0.03f, prog * prog * (3 - 2 * prog));
    gp::LinearGradientBrush ab(gp::RectF(bar.X - 1, bar.Y - 2, bar.Width + 2, bar.Height + 4),
                               gp::Color(a, 255, 214, 10), gp::Color(a, 190, 235, 40), gp::LinearGradientModeHorizontal);
    FillRound(gr, gp::RectF(bar.X, bar.Y, fw, bar.Height), 3, ab);
    DrawCaption(gr);
}

// The theme's background with a little light in two corners. Noise keeps the soft gradients from showing bands.
void MakeBackground() {
    BITMAPINFO bi{};
    bi.bmiHeader = { sizeof(BITMAPINFOHEADER), g.backW, -g.backH, 1, 32, BI_RGB, 0, 0, 0, 0, 0 };
    void* bits = nullptr;
    if (g.bg) { DeleteDC(g.bg); DeleteObject(g.bgBmp); }
    g.bg = CreateCompatibleDC(g.back);
    g.bgBmp = CreateDIBSection(g.bg, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    SelectObject(g.bg, g.bgBmp);
    g.bgDirty = false;
    if (!bits) return;
    auto* px = static_cast<uint32_t*>(bits);
    const gp::Color &b = pal::bg, &a1 = pal::accentA, &a2 = pal::accentB;
    unsigned seed = 1;
    for (int y = 0; y < g.backH; ++y) for (int x = 0; x < g.backW; ++x) {
        const float fx = x / g.sc, fy = y / g.sc;
        const float u = std::max(0.0f, 1 - std::hypot(fx - kW, fy) / 390), v = std::max(0.0f, 1 - std::hypot(fx - kSide, fy - kH - kTop) / 330);
        const float i = u * u * (3 - 2 * u) * 0.07f, j = v * v * (3 - 2 * v) * 0.04f;
        if (i + j <= 0) { *px++ = b.GetValue(); continue; }
        seed = seed * 1664525 + 1013904223;
        const float noise = (seed >> 16 & 1023) / 1023.0f;
        auto mix = [&](BYTE c, BYTE p, BYTE q) { return (uint32_t)std::clamp(c + (p - c) * i + (q - c) * j + noise, 0.0f, 255.0f); };
        *px++ = 0xFF000000u | mix(b.GetR(), a1.GetR(), a2.GetR()) << 16 | mix(b.GetG(), a1.GetG(), a2.GetG()) << 8 | mix(b.GetB(), a1.GetB(), a2.GetB());
    }
}

// A soft light that follows the mouse. It is part of the background: cards, buttons and texts are drawn on top of it.
constexpr float kLight = 190;                                // how far it reaches

RECT LightRect() { const int r = S(kLight); return { g.light.x - r, g.light.y - r, g.light.x + r, g.light.y + r }; }

void MoveLight(int x, int y) {
    if (!g.motion || IntroRunning() || (g.lightOn && g.light.x == x && g.light.y == y)) return;
    RECT was = LightRect();
    if (g.lightLevel > 0) InvalidateRect(g.hwnd, &was, FALSE);
    g.light = { x, y };
    if (!g.lightOn) { g.lightOn = true; g.lightAt = NowMs(); }
    was = LightRect();
    InvalidateRect(g.hwnd, &was, FALSE);
}

void LeaveLight() {                                          // the title bar and the text boxes also count as "left"
    POINT p;
    if (GetCursorPos(&p)) if (HWND w = WindowFromPoint(p); w == g.hwnd || IsChild(g.hwnd, w)) return;
    if (g.lightOn) { g.lightOn = false; g.lightAt = NowMs(); Redraw(); }
}

void DrawMouseLight(const RECT& dirty) {
    const float goal = g.lightOn && g.motion ? 1.0f : 0.0f;
    if (g.lightLevel != goal) {                              // fades in and out
        const float step = (float)std::clamp((g.now - g.lightAt) / 200, 0.02, 1.0);
        g.lightLevel = goal > g.lightLevel ? std::min(goal, g.lightLevel + step) : std::max(goal, g.lightLevel - step);
        g.lightAt = g.now;
        if (g.lightLevel != goal) g.animating = true;
    }
    if (g.lightLevel <= 0) return;
    const int size = 2 * S(kLight);
    if (g.lightSize != size || g.lightColor != pal::accentA.GetValue()) {
        if (g.lightDC) { DeleteDC(g.lightDC); DeleteObject(g.lightBmp); }
        g.lightDC = CreateCompatibleDC(g.back);
        BITMAPINFO bi{};
        bi.bmiHeader = { sizeof(BITMAPINFOHEADER), size, -size, 1, 32, BI_RGB, 0, 0, 0, 0, 0 };
        void* bits = nullptr;
        g.lightBmp = CreateDIBSection(g.lightDC, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        SelectObject(g.lightDC, g.lightBmp);
        g.lightSize = size;
        g.lightColor = pal::accentA.GetValue();
        unsigned seed = 7;
        const float top = g.theme.light ? 0.22f : 0.18f;
        if (auto* px = static_cast<uint32_t*>(bits)) for (int y = 0; y < size; ++y) for (int x = 0; x < size; ++x) {
            const float k = 1 - Clamp01(std::hypot(x + 0.5f - size / 2.0f, y + 0.5f - size / 2.0f) * 2 / size), v = k * k * (3 - 2 * k) * top;
            seed = seed * 1664525 + 1013904223;
            const float noise = v > 0 ? (seed >> 16 & 1023) / 1024.0f : 0;      // against bands
            auto c = [&](BYTE b) { return (uint32_t)(b * v + noise); };
            const uint32_t r = c(pal::accentA.GetR()), gn = c(pal::accentA.GetG()), b = c(pal::accentA.GetB());
            *px++ = std::max({ (uint32_t)(255 * v + noise), r, gn, b }) << 24 | r << 16 | gn << 8 | b;
        }
    }
    float level = g.lightLevel;
    if (g.page == P_COLOR && IsWindowVisible(g.name)) {      // the name's box has a plain background, so the light stays off it
        RECT e;
        GetWindowRect(g.name, &e);
        MapWindowPoints(nullptr, g.hwnd, (POINT*)&e, 2);
        const float dx = (float)std::max({ e.left - g.light.x, 0L, g.light.x - e.right }), dy = (float)std::max({ e.top - g.light.y, 0L, g.light.y - e.bottom });
        level *= Clamp01(std::hypot(dx, dy) / S(kLight));
    }
    const RECT r = LightRect();
    const int was = SaveDC(g.back);
    IntersectClipRect(g.back, dirty.left, dirty.top, dirty.right, dirty.bottom);
    const BLENDFUNCTION f{ AC_SRC_OVER, 0, (BYTE)std::lround(255 * level), AC_SRC_ALPHA };
    GdiAlphaBlend(g.back, r.left, r.top, size, size, g.lightDC, 0, 0, size, size, f);
    RestoreDC(g.back, was);
}

RECT PowerRect() { return { S(kPowerX - 184), S(83 + kTop), S(kPowerX + 184), S(423 + kTop) }; }      // between the texts above and below

void Paint(HDC hdc, const RECT& dirty) {
    const RECT power = PowerRect();
    g.powerOnly = g.powerOnly && g.back && !g.bgDirty && g.page == P_HOME && EqualRect(&dirty, &power);
    if (!g.back) {
        RECT rc;
        GetClientRect(g.hwnd, &rc);
        g.backW = std::max(1L, rc.right);
        g.backH = std::max(1L, rc.bottom);
        g.back = CreateCompatibleDC(hdc);
        g.backBmp = CreateCompatibleBitmap(hdc, g.backW, g.backH);
        SelectObject(g.back, g.backBmp);
        g.bgDirty = true;
    }
    if (g.bgDirty) { MakeBackground(); g.introCached = 0; }
    const int dw = dirty.right - dirty.left, dh = dirty.bottom - dirty.top;
    const bool intro = IntroRunning();                       // decided once, so a frame is all opening or all page
    if (intro) g.powerOnly = false;
    const bool cached = intro && g.introCached == g.introStart;
    if (intro && !cached) BitBlt(g.back, 0, 0, g.backW, g.backH, g.bg, 0, 0, SRCCOPY);
    else if (!intro) BitBlt(g.back, dirty.left, dirty.top, dw, dh, g.bg, dirty.left, dirty.top, SRCCOPY);

    if (!g.powerOnly) ++g.frame;
    g.now = NowMs();
    g.animating = false;
    if (!intro) DrawMouseLight(dirty);
    auto setUp = [&](gp::Graphics& gr) {
        gr.SetSmoothingMode(gp::SmoothingModeAntiAlias);
        gr.SetTextRenderingHint(gp::TextRenderingHintClearTypeGridFit);
        gr.SetPixelOffsetMode(gp::PixelOffsetModeHalf);
        if (!intro) gr.SetClip(gp::Rect(dirty.left, dirty.top, dw, dh));
        gr.ScaleTransform(g.sc, g.sc);
        gr.TranslateTransform(0, kTop);
    };
    if (cached) {
        g.hits.clear();
        g.veils.clear();
    } else {
        gp::Graphics gr(g.back);
        setUp(gr);
        if (g.powerOnly) DrawPower(gr, kPowerX, kPowerY, kPowerR);
        else DrawAll(gr);
    }
    if (!g.powerOnly) for (const Veil& v : g.veils) {
        const int x = std::max(S(kSide), S(v.r.X)), y = std::max(0, S(v.r.Y + kTop)), x2 = std::min(g.backW, S(v.r.GetRight())), y2 = std::min(g.backH, S(v.r.GetBottom() + kTop));
        if (x2 <= x || y2 <= y) continue;
        const BLENDFUNCTION f{ AC_SRC_OVER, 0, (BYTE)std::lround(255 * v.alpha), 0 };
        GdiAlphaBlend(g.back, x, y, x2 - x, y2 - y, g.bg, x, y, x2 - x, y2 - y, f);
    }
    if (intro) DrawWelcome(g.back);
    if (const double t = (g.now - g.revealStart) / 620; g.snap && g.revealStart > 0) {
        if (t < 1 && g.motion) {                             // a new theme opens like a circle
            const int r = (int)(EaseInOut(t) * std::hypot((float)std::max<LONG>(g.revealAt.x, g.backW - g.revealAt.x), (float)std::max<LONG>(g.revealAt.y, g.backH - g.revealAt.y)));
            HRGN old = CreateRectRgn(0, 0, g.backW, g.backH), hole = CreateEllipticRgn(g.revealAt.x - r, g.revealAt.y - r, g.revealAt.x + r, g.revealAt.y + r);
            CombineRgn(old, old, hole, RGN_DIFF);
            SelectClipRgn(g.back, old);
            BitBlt(g.back, 0, 0, g.backW, g.backH, g.snap, 0, 0, SRCCOPY);
            SelectClipRgn(g.back, nullptr);
            DeleteObject(old);
            DeleteObject(hole);
            g.animating = true;
        } else {
            g.revealStart = 0;
        }
    }
    BitBlt(hdc, dirty.left, dirty.top, dw, dh, g.back, dirty.left, dirty.top, SRCCOPY);

    if (g.anims.size() > 400) std::erase_if(g.anims, [](const auto& a) { return a.second.frame != g.frame; });
    if (g.editsPending && !Transitioning() && !IntroRunning()) { g.editsPending = false; PostMessageW(g.hwnd, WM_APP_EDITS, 0, 0); }
    g.powerOnly = false;
    EnsureAnimTimer();
}

// The breathing glow only needs the middle of the Home page redrawn.
void RedrawPower() {
    const RECT rc = PowerRect();
    if (!GetUpdateRect(g.hwnd, nullptr, FALSE)) g.powerOnly = true;
    InvalidateRect(g.hwnd, &rc, FALSE);
}

void SetPage(Page p) {
    g.page = p;
    g.startup = IsStartupEnabled();
    if (p == P_OPTIMIZE) { g.jobResult.clear(); RefreshOptimize(); }
    if (p == P_BASS) { g.jobResult.clear(); RefreshBass(); }
    if (p == P_FPS || p == P_RUST) g.jobResult.clear();
    if (p == P_RUST) RefreshGfx();
    g.hotId = -1;
    StartPage(false);
    ShowEdits();
    if (p == P_RES) {
        DisplayMode cur{};
        CurrentMode(TargetDevice(g.cfg.monitor), cur);
        g.selRes = cur;
        if (WindowText(g.resEdit[0]).empty()) {
            SetWindowTextW(g.resEdit[0], std::to_wstring(cur.w).c_str());
            SetWindowTextW(g.resEdit[1], std::to_wstring(cur.h).c_str());
            SetWindowTextW(g.resEdit[2], std::to_wstring(cur.hz).c_str());
        }
    }
    if (p == P_COLOR) RefreshEditor();
    UpdateRgb();
    PollRgb();
    SetFocus(g.hwnd);
    EnsureAnimTimer();
    Redraw();
}

// --------------------------------------------------------------- input ----

int HitIndexAt(float x, float y) {
    for (int i = (int)g.hits.size() - 1; i >= 0; --i)
        if (g.hits[(size_t)i].r.Contains(x, y)) return i;
    return -1;
}

void SetSliderFromX(int sid, float x, float y) {
    if (sid < 0 || sid >= (int)g.sliders.size()) return;
    const SliderReg& s = g.sliders[(size_t)sid];
    float t = (x - s.x0) / std::max(1.0f, s.x1 - s.x0);
    if (s.y > 0) {                                           // a dial: the angle counts, and its gap at the bottom belongs to the nearer end
        const float a = std::fmod(std::atan2(y - s.y, x - s.x0) * 180 / 3.14159265f - kDialFrom + 720, 360.0f);
        t = a > kDialSweep ? (a > (kDialSweep + 360) / 2 ? 0.0f : 1.0f) : a / kDialSweep;
    }
    t = std::clamp(t, 0.0f, 1.0f);
    int v = s.min + (int)std::lround(t * (s.max - s.min) / s.step) * s.step;
    if (s.max - s.min >= 50 && std::abs(v - s.def) <= (s.max - s.min) / 100) v = s.def;   // gentle snap to neutral
    if (*s.v == v) return;
    *s.v = v;
    SliderChangedKind(s.kind);
    Redraw();
}

void SetSliderValue(int sid, int v) {
    if (sid < 0 || sid >= (int)g.sliders.size()) return;
    const SliderReg& s = g.sliders[(size_t)sid];
    *s.v = std::clamp(v, s.min, s.max);
    SliderChangedKind(s.kind);
    Redraw();
}

void UpdateHover(float x, float y) {
    const int idx = HitIndexAt(x, y);
    if (idx != g.hotId) {
        g.hotId = idx;
        Redraw();
    }
}

void OnLButtonDown(float x, float y) {
    if (IntroRunning()) { StopIntro(); StartPage(false); ShowEdits(); Redraw(); return; }      // a click skips the opening
    SetFocus(g.hwnd);
    const int idx = HitIndexAt(x, y);
    g.rippleX = x;
    g.rippleY = y;
    g.rippleStart = NowMs();
    if (idx < 0) return;
    const Hit hit = g.hits[(size_t)idx];   // copy: a redraw rebuilds the hit list
    if (hit.slider >= 0) {
        g.dragSlider = hit.slider;
        SetCapture(g.hwnd);
        SetSliderFromX(hit.slider, x, y);
    } else if (hit.click) {
        hit.click();
    }
}

LRESULT CALLBACK EditProc(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR) {
    if (m == WM_KEYDOWN && (w == VK_RETURN || w == VK_ESCAPE)) {
        if (id == 2 && w == VK_RETURN) TryCustomResolution();
        SetFocus(g.hwnd);
        return 0;
    }
    if (m == WM_CHAR && (w == VK_RETURN || w == VK_ESCAPE)) return 0;
    return DefSubclassProc(h, m, w, l);
}

// ------------------------------------------------------------- window ----

bool HasFont(const wchar_t* family) { return gp::FontFamily(family).IsAvailable() != FALSE; }

void CreateUi() {
    g.nameFont = CreateFontW(-S(26), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                             CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, HasFont(L"Segoe UI Variable Display Semib") ? L"Segoe UI Variable Display Semib" : L"Segoe UI");
    g.fieldFont = CreateFontW(-S(15), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                              CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    g.name = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | ES_AUTOHSCROLL,
                             S(kX0), S(22 + kTop), S(360), S(38), g.hwnd, (HMENU)(INT_PTR)IDC_NAME, g.inst, nullptr);
    SendMessageW(g.name, WM_SETFONT, (WPARAM)g.nameFont, TRUE);
    SendMessageW(g.name, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, 0);
    SendMessageW(g.name, EM_LIMITTEXT, 40, 0);
    SetWindowSubclass(g.name, EditProc, 1, 0);

    // Custom resolution fields sit inside the rounded boxes drawn by DrawResolution.
    for (int i = 0; i < 3; ++i) {
        const float x = kRX + 20 + i * (64 + 22) + 6;
        g.resEdit[i] = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | ES_NUMBER | ES_CENTER | ES_AUTOHSCROLL,
                                       S(x), S(100 + 58 + 7 + kTop), S(52), S(20), g.hwnd, (HMENU)(INT_PTR)(IDC_RESW + i), g.inst, nullptr);
        SendMessageW(g.resEdit[i], WM_SETFONT, (WPARAM)g.fieldFont, TRUE);
        SendMessageW(g.resEdit[i], EM_LIMITTEXT, i == 2 ? 3 : 5, 0);
        SetWindowSubclass(g.resEdit[i], EditProc, 2, 0);
    }

    SetWindowPos(g.hwnd, nullptr, 0, 0, S(kW), S(kH + kTop), SWP_NOMOVE | SWP_NOZORDER | SWP_FRAMECHANGED);
    const MARGINS shadow{ 0, 0, 0, 1 };
    DwmExtendFrameIntoClientArea(g.hwnd, &shadow);
    ApplyTheme(FindTheme(g.cfg.theme), false);
}

void CALLBACK OnWinEvent(HWINEVENTHOOK, DWORD, HWND, LONG, LONG, DWORD, DWORD) {
    PostMessageW(g.hwnd, WM_APP_FG, 0, 0);
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (g.wmTaskbarCreated && msg == g.wmTaskbarCreated) { TrayAdd(); UpdateStatus(); return 0; }

    switch (msg) {
    case WM_CREATE:
        g.hwnd = hwnd;
        CreateUi();
        RefreshEditor();
        TrayAdd();
        RegisterHotKey(hwnd, HK_TOGGLE, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, 'V');
        RegisterHotKey(hwnd, HK_CROSS, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, 'X');
        RegisterHotKey(hwnd, HK_FPS, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, 'F');
        for (int i = 0; i < 9; ++i) RegisterHotKey(hwnd, HK_PROFILE1 + i, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, '1' + i);
        g.hook = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, OnWinEvent, 0, 0, WINEVENT_OUTOFCONTEXT);
        SetTimer(hwnd, TIMER_KEEPALIVE, 2000, nullptr);
        SetTimer(hwnd, TIMER_POLL, 1000, nullptr);
        g.rgb.Start([] { PostMessageW(g.hwnd, WM_APP_RGB, 0, 0); });
        SetPage(P_HOME);
        Sync(true);
        if (g.cfg.fps.enabled) StartFps(false);              // no permission prompt while Windows starts
        return 0;

    case WM_NCCALCSIZE:                                      // the page also covers the title bar
        if (wp) return 0;
        break;

    case WM_NCHITTEST: {
        POINT pt{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        ScreenToClient(hwnd, &pt);
        const float x = pt.x / g.sc, y = pt.y / g.sc - kTop;
        return y < 74 && y > -kTop - 1 && HitIndexAt(x, y) < 0 && !IntroRunning() ? HTCAPTION : HTCLIENT;
    }

    case WM_SETTINGCHANGE:
        UpdateMotion();
        break;

    case WM_APP_EDITS:
        ShowEdits();
        Redraw();
        return 0;

    case WM_ERASEBKGND:
        return 1;

    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        Paint(hdc, ps.rcPaint);
        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORSTATIC: {
        HDC dc = (HDC)wp;
        if ((HWND)lp == g.name) {
            SetTextColor(dc, pal::text.ToCOLORREF());
            SetBkColor(dc, pal::bg.ToCOLORREF());
            return (LRESULT)g.bgBrush;
        }
        for (HWND e : { g.resEdit[0], g.resEdit[1], g.resEdit[2] }) if ((HWND)lp == e) {
            SetTextColor(dc, pal::text.ToCOLORREF());
            SetBkColor(dc, pal::item.ToCOLORREF());
            return (LRESULT)g.fieldBrush;
        }
        break;
    }

    case WM_SETCURSOR:
        if ((HWND)wp == hwnd && LOWORD(lp) == HTCLIENT) {
            const bool hand = g.hotId >= 0 || g.dragSlider >= 0;
            SetCursor(LoadCursorW(nullptr, hand ? IDC_HAND : IDC_ARROW));
            return TRUE;
        }
        break;

    case WM_MOUSEMOVE: {
        const float x = GET_X_LPARAM(lp) / g.sc, y = GET_Y_LPARAM(lp) / g.sc - kTop;
        if (!g.trackingMouse) {
            TRACKMOUSEEVENT tme{ sizeof(tme), TME_LEAVE, hwnd, 0 };
            TrackMouseEvent(&tme);
            g.trackingMouse = true;
        }
        MoveLight(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        if (g.dragSlider >= 0) SetSliderFromX(g.dragSlider, x, y);
        else UpdateHover(x, y);
        return 0;
    }

    case WM_NCMOUSEMOVE: {                                   // our title bar
        TRACKMOUSEEVENT tme{ sizeof(tme), TME_LEAVE | TME_NONCLIENT, hwnd, 0 };
        TrackMouseEvent(&tme);
        POINT p{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        ScreenToClient(hwnd, &p);
        MoveLight(p.x, p.y);
        break;
    }

    case WM_NCMOUSELEAVE:
        LeaveLight();
        break;

    case WM_MOUSELEAVE:
        g.trackingMouse = false;
        LeaveLight();
        if (g.dragSlider < 0 && g.hotId >= 0) { g.hotId = -1; Redraw(); }
        return 0;

    case WM_LBUTTONDOWN:
        OnLButtonDown(GET_X_LPARAM(lp) / g.sc, GET_Y_LPARAM(lp) / g.sc - kTop);
        return 0;

    case WM_LBUTTONUP:
        if (g.dragSlider >= 0) {
            g.dragSlider = -1;
            ReleaseCapture();
            ScheduleSave();
            if (g.page == P_BASS) ApplyBass(false);
            UpdateHover(GET_X_LPARAM(lp) / g.sc, GET_Y_LPARAM(lp) / g.sc - kTop);
            Redraw();
        }
        return 0;

    case WM_CAPTURECHANGED:
        if (g.dragSlider >= 0) { g.dragSlider = -1; ScheduleSave(); Redraw(); }
        return 0;

    case WM_LBUTTONDBLCLK:
    case WM_RBUTTONUP: {
        const float x = GET_X_LPARAM(lp) / g.sc, y = GET_Y_LPARAM(lp) / g.sc - kTop;
        const int idx = HitIndexAt(x, y);
        if (idx < 0) return 0;
        const Hit hit = g.hits[(size_t)idx];
        if (hit.slider >= 0) {
            if (g.dragSlider >= 0) { g.dragSlider = -1; ReleaseCapture(); }
            SetSliderValue(hit.slider, g.sliders[(size_t)hit.slider].def);
            if (g.page == P_BASS) ApplyBass(false);
        } else if (msg == WM_RBUTTONUP && hit.rclick) {
            hit.rclick();
        } else if (msg == WM_LBUTTONDBLCLK && hit.click) {
            hit.click();
        }
        return 0;
    }

    case WM_MOUSEWHEEL: {
        POINT pt{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        ScreenToClient(hwnd, &pt);
        const float x = pt.x / g.sc, y = pt.y / g.sc - kTop;
        const int idx = HitIndexAt(x, y);
        const int dir = GET_WHEEL_DELTA_WPARAM(wp) > 0 ? 1 : -1;
        if (idx >= 0 && g.hits[(size_t)idx].slider >= 0) {
            const int sid = g.hits[(size_t)idx].slider;
            const SliderReg& s = g.sliders[(size_t)sid];
            SetSliderValue(sid, *s.v + dir * std::max(s.step, (s.max - s.min) / 100));
            if (g.page == P_BASS && !g.bassLocked) ApplyBass(false);
        } else if (g.page == P_COLOR && x > kRX && y > 100 && y < 372) {
            g.profScroll -= dir;
            Redraw();
        } else if (g.page == P_RGB && g.fanTab) {
            g.fanScroll -= dir;
            Redraw();
        } else if (g.page == P_RGB && x > kRX && y > 286) {
            g.rgbScroll -= dir;
            Redraw();
        } else if (g.page == P_GAMES) {
            g.gameScroll -= dir;
            Redraw();
        }
        return 0;
    }

    case WM_COMMAND: {
        const int id = LOWORD(wp), code = HIWORD(wp);
        if (id == IDC_NAME) {
            if (code == EN_CHANGE && !g.suppress && g.cfg.selected != 0) {
                std::wstring t = WindowText(g.name);
                if (!t.empty() && ProfileIndexByName(g.cfg, t) < 0) {
                    for (auto& gc : g.cfg.games) if (gc.profile == Sel().name) gc.profile = t;   // keep game links
                    Sel().name = t;
                    UpdateStatus();
                    ScheduleSave();
                }
            } else if (code == EN_SETFOCUS || code == EN_KILLFOCUS) {
                if (code == EN_KILLFOCUS && WindowText(g.name) != Sel().name) RefreshEditor();
                FitNameEdit();
                Redraw();
            }
            return 0;
        }
        if (id >= IDC_RESW && id <= IDC_RESHZ) return 0;
        HandleCommand(id);
        return 0;
    }

    case WM_HOTKEY:
        if (wp == HK_TOGGLE) ToggleEnabled();
        else if (wp == HK_CROSS) ToggleCrosshair();
        else if (wp == HK_FPS) ToggleFps();
        else if (wp >= HK_PROFILE1 && wp < HK_PROFILE1 + 9) SetOverride((int)wp - HK_PROFILE1);
        return 0;

    case WM_APP_FG:
        OnForeground();
        EnsureAnimTimer();
        return 0;

    case WM_APP_RGB:
        g.rgbStatus = g.rgb.Status();
        if (g.page == P_RGB) Redraw();
        return 0;

    case WM_APP_JOB: {
        const std::unique_ptr<std::wstring> text(reinterpret_cast<std::wstring*>(lp));
        g.job.clear();
        g.jobResult = *text;
        RefreshOptimize();
        Redraw();
        return 0;
    }

    case WM_APP_FANS:
        OnFanStatus();
        return 0;

    case WM_APP_SHOW:
        ShowMain();
        return 0;

    case WM_APP_TRAY:
        switch (LOWORD(lp)) {
        case WM_LBUTTONUP:
        case WM_LBUTTONDBLCLK: ShowMain(); break;
        case WM_RBUTTONUP:
        case WM_CONTEXTMENU: ShowTrayMenu(); break;
        }
        return 0;

    case WM_TIMER:
        if (wp == TIMER_SAVE) { KillTimer(hwnd, TIMER_SAVE); SaveConfig(g.cfg); }
        else if (wp == TIMER_KEEPALIVE) {
            if (g.cfg.enabled) g.engine.Reassert();
            g.overlay.KeepOnTop();
        }
        else if (wp == TIMER_POLL) {
            OnForeground();
            PollRgb();
            if (g.page == P_OPTIMIZE && g.job.empty() && IsWindowVisible(hwnd) && GetTickCount64() - g.optChecked > 4000) { RefreshOptimize(); Redraw(); }
            if (g.page == P_BASS && g.dragSlider < 0 && IsWindowVisible(hwnd) && GetTickCount64() - g.bassChecked > 4000) { RefreshBass(); Redraw(); }
            if (const int now = g.fps.Now(); g.page == P_FPS && now != g.fpsShown) { g.fpsShown = now; Redraw(); }
            if (const int now = g.holo.Now(); g.page == P_RUST && !g.rustTab && now != g.holoShown) { g.holoShown = now; Redraw(); }
            if (g.cfg.gfx.pending && g.dragSlider < 0 && !RustRunning()) ApplyGfx();
            else if (g.page == P_RUST && g.rustTab && g.dragSlider < 0 && IsWindowVisible(hwnd) && GetTickCount64() - g.gfxChecked > 3000) { RefreshGfx(); Redraw(); }
        }
        else if (wp == TIMER_FPS) UpdateFps();
        else if (wp == TIMER_AIM) UpdateHolo();
        else if (wp == TIMER_ANIM) {
            if (FramesWanted()) Redraw();
            else if (BreathingWanted()) RedrawPower();
            else EnsureAnimTimer();
        }
        else if (wp == TIMER_RES) {
            if (g.pending.active && GetTickCount64() >= g.pending.deadline) RevertPendingResolution();
            else Redraw();
        }
        return 0;

    case WM_ACTIVATE:
        PostMessageW(hwnd, WM_APP_FG, 0, 0);
        break;

    case WM_DISPLAYCHANGE:
        screenInfo.read = -1e9;
        g.engine.RefreshMonitors();
        ApplyCurrent(true);
        UpdateCrosshair();
        Redraw();
        return 0;

    case WM_POWERBROADCAST:
        if (wp == PBT_APMRESUMEAUTOMATIC || wp == PBT_APMRESUMESUSPEND) { Sync(true); g.rgb.ReapplySoon(); g.fans.Reapply(); }
        return TRUE;

    case WM_CLOSE:
        if (IntroRunning()) StopIntro();
        ShowWindow(hwnd, SW_HIDE);
        g.lightOn = false;
        g.lightLevel = 0;
        EnsureAnimTimer();
        if (!g.trayHintShown) {
            g.trayHintShown = true;
            TrayBalloon(kAppName, L"Still running in the tray. Everything stays on until you press Power.");
        }
        return 0;

    case WM_ENDSESSION:
        if (wp) ShutdownEngine();
        return 0;

    case WM_DESTROY:
        StopIntro();
        KillTimer(hwnd, TIMER_SAVE);
        if (g.hook) UnhookWinEvent(g.hook);
        UnregisterHotKey(hwnd, HK_TOGGLE);
        UnregisterHotKey(hwnd, HK_CROSS);
        UnregisterHotKey(hwnd, HK_FPS);
        for (int i = 0; i < 9; ++i) UnregisterHotKey(hwnd, HK_PROFILE1 + i);
        ShutdownEngine();
        Shell_NotifyIconW(NIM_DELETE, &g.nid);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

std::unique_ptr<gp::Font> MakeFont(const wchar_t* family, float px, int style) {
    auto f = std::make_unique<gp::Font>(family, px, style, gp::UnitPixel);
    if (f->GetLastStatus() != gp::Ok) f = std::make_unique<gp::Font>(wcsstr(family, L"Icons") ? L"Segoe MDL2 Assets" : wcsstr(family, L"Semib") ? L"Segoe UI Semibold" : L"Segoe UI", px, style, gp::UnitPixel);    // Windows 10
    return f;
}

void SetMenuTheme(bool light) {
    // Undocumented but long-stable uxtheme ordinals used by many apps to get dark popup menus.
    static const HMODULE ux = LoadLibraryExW(L"uxtheme.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!ux) return;
    using SetPreferredAppModeFn = int(WINAPI*)(int);
    using FlushMenuThemesFn = void(WINAPI*)();
    auto setMode = reinterpret_cast<SetPreferredAppModeFn>(GetProcAddress(ux, MAKEINTRESOURCEA(135)));
    auto flush = reinterpret_cast<FlushMenuThemesFn>(GetProcAddress(ux, MAKEINTRESOURCEA(136)));
    if (setMode) setMode(light ? 3 /*ForceLight*/ : 2 /*ForceDark*/);
    if (flush) flush();
}

} // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR cmdLine, int) {
    if (cmdLine && wcscmp(cmdLine, L"--install-fans") == 0) return FanController::Install();   // elevated copies, no window
    if (cmdLine && wcscmp(cmdLine, L"--restore-point") == 0) return CreateRestorePoint();
    if (cmdLine && wcsncmp(cmdLine, L"--tweaks ", 9) == 0) return TweaksElevated(cmdLine + 9);
    if (cmdLine && wcsncmp(cmdLine, L"--bass ", 7) == 0) return BassApplyArgs(cmdLine + 7);
    if (cmdLine && wcsncmp(cmdLine, L"--fps ", 6) == 0) return FpsHelper(cmdLine + 6);
    if (cmdLine && wcsncmp(cmdLine, L"--fps-allow ", 12) == 0) return FpsAllow(cmdLine + 12);

    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_SYSTEM_AWARE);

    HANDLE mutex = CreateMutexW(nullptr, TRUE, L"Local\\SerbiaWareVibrance.Singleton");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND w = FindWindowW(kClass, nullptr);
        // An older version is still running: close it the way its own Exit does and take over.
        bool mine = false;
        if (w && GetPropW(w, kStampProp) != BuildStamp() && !(cmdLine && wcsstr(cmdLine, L"--tray"))) {
            PostMessageW(w, WM_COMMAND, IDM_EXIT, 0);
            const DWORD r = WaitForSingleObject(mutex, 12000);
            mine = r == WAIT_OBJECT_0 || r == WAIT_ABANDONED;
        }
        if (!mine) {
            if (w) PostMessageW(w, WM_APP_SHOW, 0, 0);
            return 0;
        }
    }

    g.inst = inst;
    g.dpi = GetDpiForSystem();
    g.sc = g.dpi / 96.0f;
    g.startHidden = cmdLine && wcsstr(cmdLine, L"--tray") != nullptr;

    INITCOMMONCONTROLSEX icc{ sizeof(icc), ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&icc);
    gp::GdiplusStartupInput gsi;
    gp::GdiplusStartup(&g.gdipToken, &gsi, nullptr);

    g.fTitle   = MakeFont(L"Segoe UI Variable Display Semib", 26.0f, gp::FontStyleRegular);
    g.fBrand   = MakeFont(L"Segoe UI Semibold", 16.5f, gp::FontStyleRegular);
    g.fSmall   = MakeFont(L"Segoe UI", 12.5f, gp::FontStyleRegular);
    g.fBody    = MakeFont(L"Segoe UI", 13.5f, gp::FontStyleRegular);
    g.fLabel   = MakeFont(L"Segoe UI", 13.5f, gp::FontStyleRegular);
    g.fValue   = MakeFont(L"Segoe UI Semibold", 13.0f, gp::FontStyleRegular);
    g.fSection = MakeFont(L"Segoe UI Semibold", 12.5f, gp::FontStyleRegular);
    g.fCard    = MakeFont(L"Segoe UI Variable Display Semib", 16.0f, gp::FontStyleRegular);
    g.fNav     = MakeFont(L"Segoe UI", 11.5f, gp::FontStyleRegular);
    g.fHuge    = MakeFont(L"Segoe UI Variable Display Semib", 46.0f, gp::FontStyleRegular);
    g.fItem    = MakeFont(L"Segoe UI", 14.0f, gp::FontStyleRegular);
    g.fSeg     = MakeFont(L"Segoe UI Semibold", 13.5f, gp::FontStyleRegular);
    g.fBig     = MakeFont(L"Segoe UI Variable Display Semib", 32.0f, gp::FontStyleRegular);
    g.fPower   = MakeFont(L"Segoe UI Semibold", 15.0f, gp::FontStyleRegular);
    g.fIcon    = MakeFont(L"Segoe Fluent Icons", 17.0f, gp::FontStyleRegular);
    g.fIconSm  = MakeFont(L"Segoe Fluent Icons", 12.0f, gp::FontStyleRegular);
    g.fIconBig = MakeFont(L"Segoe Fluent Icons", 50.0f, gp::FontStyleRegular);

    if (!LoadConfig(g.cfg) || g.cfg.profiles.empty()) {
        SeedDefaults(g.cfg);
        SaveConfig(g.cfg);
    }
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);     // the sound settings need it
    UpdateOldBass();
    g.base = std::make_unique<gp::Matrix>();
    UpdateMotion();
    ApplyTheme(FindTheme(g.cfg.theme), false);
    // If it was ON last time (clean exit or crash), the screen still shows our colors, so the
    // "original" state to restore on Off is the plain driver default, not what is on screen now.
    g.engine.Init(g.cfg.enabled || g.cfg.leftApplied);
    SetStretch(g.cfg.stretchRes);

    g.iconBig = MakeIcon(GetSystemMetrics(SM_CXICON));
    g.iconSmall = MakeIcon(GetSystemMetrics(SM_CXSMICON));
    g.wmTaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = inst;
    wc.hIcon = g.iconBig;
    wc.hIconSm = g.iconSmall;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = g.bgBrush;
    wc.lpszClassName = kClass;
    RegisterClassExW(&wc);

    HWND hwnd = CreateWindowExW(0, kClass, kAppName, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN,       // the caption is hidden, see WM_NCCALCSIZE
                                CW_USEDEFAULT, CW_USEDEFAULT, 1060, 720, nullptr, nullptr, inst, nullptr);
    if (!hwnd) return 1;
    SetPropW(hwnd, kStampProp, BuildStamp());
    if (IsStartupEnabled()) SetStartupEnabled(true);        // the exe may have a new name or place

    if (!g.startHidden) ShowMain();
    PostMessageW(hwnd, WM_APP_FG, 0, 0);

    for (MSG m{}; m.message != WM_QUIT;) {
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE) && m.message != WM_QUIT) {
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
        if (m.message == WM_QUIT) break;
        if (FramesWanted()) {                                // one frame per screen refresh while something moves
            const double start = NowMs();
            Redraw();
            UpdateWindow(hwnd);
            DwmFlush();
            if (NowMs() - start < 3) Sleep(5);
        } else {
            WaitMessage();
        }
    }

    g.fTitle.reset(); g.fBrand.reset(); g.fSmall.reset(); g.fBody.reset(); g.fLabel.reset(); g.fValue.reset();
    g.fSection.reset(); g.fItem.reset(); g.fSeg.reset(); g.fBig.reset(); g.fPower.reset();
    g.fIcon.reset(); g.fIconSm.reset(); g.fIconBig.reset(); g.fCard.reset(); g.fNav.reset(); g.fHuge.reset();
    g.base.reset(); g.rustLogo.reset();
    gp::GdiplusShutdown(g.gdipToken);
    DeleteObject(g.nameFont);
    DeleteObject(g.fieldFont);
    DeleteObject(g.bgBrush);
    DeleteObject(g.fieldBrush);
    if (mutex) { ReleaseMutex(mutex); CloseHandle(mutex); }
    return 0;
}
