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
#include "Quiet.h"
#include "Fps.h"
#include "Holo.h"
#include "Meter.h"
#include "Zoom.h"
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
enum : UINT { WM_APP_TRAY = WM_APP + 1, WM_APP_FG, WM_APP_SHOW, WM_APP_RGB, WM_APP_FANS, WM_APP_JOB, WM_APP_EDITS, WM_APP_SOUND };
enum : UINT_PTR { TIMER_SAVE = 1, TIMER_KEEPALIVE, TIMER_POLL, TIMER_ANIM, TIMER_RES, TIMER_FPS, TIMER_AIM, TIMER_TIP, TIMER_CROSS, TIMER_BASS, TIMER_ZOOM };
enum : int { HK_TOGGLE = 1, HK_CROSS = 2, HK_FPS = 3, HK_PROFILE1 = 11 };

// The colors of the current theme, see Themes.h
namespace pal {
gp::Color bg, side, card, cardLine, item, itemHot, over, sel, track, toggle, tick, tip;
gp::Color text, soft, muted, faint, accentA, accentB, accentText, onAccent, on, warn, danger;
void Use(const Palette& p) {
    bg = p.bg; side = p.side; card = p.card; cardLine = p.cardLine; item = p.item; itemHot = p.itemHot; over = p.over; sel = p.sel;
    track = p.track; toggle = p.toggle; tick = p.tick; tip = p.tip; text = p.text; soft = p.soft; muted = p.muted; faint = p.faint;
    accentA = p.accentA; accentB = p.accentB; accentText = p.accentText; onAccent = p.onAccent; on = p.on; warn = p.warn; danger = p.danger;
}
}

struct Anim { float from = 0, to = 0; double start = 0; unsigned frame = 0; };
struct Veil { gp::RectF r; float alpha; };
constexpr uint64_t kNone = ~0ull;
// Something that reacts to the mouse and the keyboard. Its id comes from its name (see Id), so it is the same in every frame.
struct Hit {
    uint64_t id = 0, group = 0;     // group: the list row it is in
    gp::RectF r, area;              // where it is, and what changes its look when the mouse is on it
    std::function<void()> click, rclick;
    const wchar_t* tip = nullptr;
    int slider = -1, list = -1;     // list: index in g.lists
    float round = 10;
    bool focus = true;              // Tab stops here
    HWND edit = nullptr;            // a real text box
};
struct ListReg { gp::RectF area; int* scroll; int max; };
struct Dialog { std::wstring title, text, ok, cancel; std::function<void()> fn; bool danger = false; };      // no cancel: only something to read

struct SliderReg { int* v; int min, max, def; float x0, x1; int kind; float y = 0; int step = 1; };   // kind: see SliderChangedKind; y: the middle of a dial (x0 = x1 then)

struct Globals {
    HINSTANCE inst{};
    HWND hwnd{}, name{}, resEdit[3]{};
    UINT dpi = 96;
    float sc = 1.0f;
    ULONG_PTR gdipToken = 0;
    std::unique_ptr<gp::Font> fTitle, fCard, fBody, fSeg, fSmall, fSection, fBig, fIcon, fIconSm, fIconBig;     // 28, 18, 14, 14 bold, 12, 12 bold, 32, icons
    HFONT nameFont{}, fieldFont{};
    HBRUSH bgBrush{}, fieldBrush{};

    AppConfig cfg;
    ColorEngine engine;
    CrosshairOverlay overlay;
    FpsMeter fps;
    FpsOverlay fpsOverlay;
    int fpsShown = 0;                                 // the state the FPS page shows
    int rustTab = 0;                                  // Rust page: 0 = Holosight, 1 = Graphics, 2 = Super zoom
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
    std::optional<SoundSettings> bassLater;           // waits for the running job, because it needs an administrator too
    bool closing = false;                             // the screen has been handed over: from here on nothing touches it or its record
    bool eatSpace = false;                            // Alt+Space was a new hotkey, so it doesn't open the window's menu
    bool colorMore = false;                           // Color page: the fine tuning is open
    ULONGLONG bassChecked = 0, bassApplied = 0;
    DWORD fgPid = 0;
    HWND fgWnd = nullptr;                             // the window fgExe belongs to
    HoloRemap holo;
    int holoShown = 0;                                // the state the Rust page shows
    bool holoFailed = false;                          // Windows refused the color filter
    ZoomCircle zoom;
    bool zoomOn = false, zoomKey = false;             // it is wanted right now; its key was down the last time
    bool zoomFailed = false;                          // Windows refused it
    std::wstring windhawkExe;      // empty: not installed
    int optTab = 0;
    ULONGLONG optChecked = 0;
    std::wstring job, jobResult;    // what runs in the background, and how the last one ended
    bool suppress = false;
    Page page = P_HOME;

    std::vector<Hit> hits;
    std::vector<SliderReg> sliders;
    std::vector<ListReg> lists;
    uint64_t hotId = kNone, hotGroup = 0;             // under the mouse
    bool hotHand = false;                             // and it can be clicked
    uint64_t focusId = kNone, focusBefore = kNone;    // for the keyboard; before: when a dialog opened
    bool focusRing = false, ringBefore = false, keySlide = false;
    uint64_t scope = 0, group = 0;                    // while drawing: what ids are made from, and the open list row
    gp::RectF groupArea;
    int list = -1;
    int dragSlider = -1;
    bool resetOnUp = false;             // second press of a double click on a slider: it resets, unless the mouse drags it
    POINT pressAt{};

    const wchar_t* tip = nullptr;                     // the tooltip that is showing, and its place
    gp::RectF tipBox;
    std::vector<Dialog> dialogs;                      // the first one is open
    bool dialogNew = false;
    bool search = false;                              // Ctrl+K
    std::wstring query;
    int searchSel = 0;
    double overlayStart = 0;
    std::function<void()> jobNext;                    // what a background job wants to do in the window when it ends
    bool crossMore = false, fpsMore = false, optMore = false;    // the rarely used options are open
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
    uint64_t powerId = kNone;
    bool hidePower = false;         // for the picture behind the opening
    std::vector<RECT> moving;       // what the next frame has to redraw, in pixels
    bool moveAll = false;           // or all of it
    bool snapScroll = false;        // the next scroll doesn't glide
    gp::RectF clip;                 // the part of the page being redrawn; empty: all of it
    std::unordered_map<uint64_t, Anim> anims;
    double introStart = 0, pageStart = 0, revealStart = 0;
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
    int setTab = 0;
    POINT home{};                   // where the user put the window
    bool haveHome = false;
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
    std::wstring gameResDev, gameResTried;            // tried: the game and mode of the last attempt, so a refused one isn't repeated
    ULONGLONG gameResRetry = 0;                       // when to try again to put the old resolution back

    std::wstring fgExe, lastExternalExe, overrideExe;
    int overrideProfile = -1;

    int appliedProfile = -2;
    ColorSettings appliedSettings;
    std::wstring appliedMonitor;
    std::wstring message;
    std::wstring saveError, notice;                   // the settings couldn't be saved; something to say when the window opens
    std::wstring jobProblem;                          // the last jobResult that was bad news
    bool hdr = false;                                 // of the display the colors are for
    bool crossAim = false;                            // the crosshair is hidden because the right mouse button is down
    int hotkeyEdit = -1;                              // the hotkey that waits for its new keys, see kHotkeys and kEditZoom
    unsigned hotkeysTaken = 0;                        // one bit for each that another program has
    std::wstring hotkeyHint;
    bool trayMissing = false;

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
bool UiVisible() { return g.hwnd && IsWindowVisible(g.hwnd) && !IsIconic(g.hwnd); }

// Questions and messages are part of the window. A message box only takes over when the window isn't on screen.
void OpenOverlay();
void Ask(const std::wstring& title, const std::wstring& text, const std::wstring& ok, std::function<void()> fn, bool danger = false) {
    if (!UiVisible()) {
        if (MessageBoxW(g.hwnd, text.c_str(), title.c_str(), MB_YESNO | MB_ICONQUESTION | (danger ? MB_DEFBUTTON2 : 0)) == IDYES) fn();
        return;
    }
    g.dialogs.push_back({ title, text, ok, L"Cancel", std::move(fn), danger });
    if (g.dialogs.size() == 1) OpenOverlay();
}
void Tell(const std::wstring& title, const std::wstring& text) {
    if (!UiVisible()) { MessageBoxW(g.hwnd, text.c_str(), title.c_str(), MB_OK | MB_ICONINFORMATION); return; }
    g.dialogs.push_back({ title, text, L"Close", L"", nullptr });
    if (g.dialogs.size() == 1) OpenOverlay();
}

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
    g.trayMissing = !Shell_NotifyIconW(NIM_ADD, &g.nid) && !Shell_NotifyIconW(NIM_MODIFY, &g.nid);      // Windows may still be starting: the timer tries again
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
        if (opening && g.cfg.animations && g.notice.empty()) PlayIntro();
        StartPage(false);
        ShowEdits();
        Redraw();
    }
    ShowWindow(g.hwnd, IsIconic(g.hwnd) ? SW_RESTORE : SW_SHOW);
    SetForegroundWindow(g.hwnd);
    if (!g.notice.empty()) { Tell(L"About your settings", g.notice); g.notice.clear(); }
}

// ------------------------------------------------------------- saving ----

// A problem shows up at the bottom of the page until saving works again.
void SaveNow() {
    if (g.closing) return;
    std::wstring error;
    if (SaveConfig(g.cfg, &error)) error.clear();
    else if (error.empty()) error = L"Your settings could not be saved.";
    if (error == g.saveError) return;
    g.saveError = error;
    Redraw();
}

// Keeps a note of what the screen was like before Rads, so it can also be put back after a crash.
void NoteOriginals() {
    std::map<std::wstring, std::wstring> r;
    int i = 0;
    for (const auto& s : g.engine.SaveOriginals()) r[L"Original" + std::to_wstring(i++)] = s;       // the first line alone means: nothing is changed
    i = 0;
    for (const auto& s : SaveOriginalModes()) r[L"Mode" + std::to_wstring(i++)] = s;
    g.cfg.recovery = std::move(r);
}
void KeepOriginals() {
    if (g.closing) return;
    const auto before = g.cfg.recovery;
    NoteOriginals();
    if (g.cfg.recovery != before || !g.saveError.empty()) SaveNow();      // also tries again after a failed save
}
std::vector<std::wstring> KeptOriginals(const std::wstring& kind) {
    std::vector<std::wstring> v;
    for (int i = 0;; ++i) {
        const auto it = g.cfg.recovery.find(kind + std::to_wstring(i));
        if (it == g.cfg.recovery.end()) return v;
        v.push_back(it->second);
    }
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
    if (g.closing) return;
    const int p = g.cfg.enabled ? DesiredProfile() : -1;
    const ColorSettings neutral{};
    const ColorSettings& s = p >= 0 ? g.cfg.profiles[(size_t)p].s : neutral;
    if (!force && p == g.appliedProfile && s == g.appliedSettings && g.cfg.monitor == g.appliedMonitor) return;

    if (force) { g.engine.Invalidate(); g.hdr = IsHdrOn(TargetDevice(g.cfg.monitor)); }
    if (p < 0) {
        g.engine.Restore();
        g.message.clear();
    } else {
        ColorEngine::Result r = g.engine.Apply(s, g.cfg.monitor);
        if (g.hdr)            g.message = L"HDR is on, so Windows may ignore some of these colors. Turn HDR off to get all of them.";
        else if (!r.gammaOk)  g.message = L"Windows limits how strong these colors can be. Settings, Fix colors lifts the limit.";
        else if (!r.filterOk) g.message = L"Saturation and hue filter unavailable on this system";
        else                  g.message.clear();
    }
    g.appliedProfile = p;
    g.appliedSettings = s;
    g.appliedMonitor = g.cfg.monitor;
    UpdateStatus();
    KeepOriginals();
}

bool CrosshairWanted() {
    if (!g.cfg.enabled) return false;
    const int gi = ActiveGame();
    if (gi >= 0 && g.cfg.games[(size_t)gi].crosshair == 1) return true;
    if (gi >= 0 && g.cfg.games[(size_t)gi].crosshair == 2) return false;
    if (!g.cfg.crosshair.enabled) return false;
    if (g.cfg.crosshair.onlyInGames && FindGame(g.cfg, g.fgExe) < 0) return false;       // also while game configs are paused
    return true;
}

bool RustFocused() { return g.fgExe == L"rustclient.exe" || g.fgExe == L"rust.exe"; }

bool AimHeld() { return (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0; }

void UpdateCrosshair() {
    const bool want = CrosshairWanted(), front = GetForegroundWindow() == g.fgWnd;
    const bool aim = want && front && g.cfg.crosshair.hideOnAim;       // over Rads itself it stays, to see what you change
    if (aim) SetTimer(g.hwnd, TIMER_CROSS, USER_TIMER_MINIMUM, nullptr); else KillTimer(g.hwnd, TIMER_CROSS);
    g.crossAim = aim && AimHeld();
    RECT area{};
    if (want && !g.crossAim && OverlayArea(front && FindGame(g.cfg, g.fgExe) >= 0 ? g.fgWnd : nullptr, g.cfg.monitor, area)) g.overlay.Show(g.cfg.crosshair, area);
    else g.overlay.Hide();
}

const struct { const wchar_t* name; unsigned rgb; } kHoloTargets[] = { { L"Black", 0x000000 }, { L"White", 0xFFFFFF }, { L"Pink", 0xFF3CF0 }, { L"Yellow", 0xFFE81E },
    { L"Red", 0xFF2828 }, { L"Blue", 0x3C6CFF }, { L"Cyan", 0x28E6FF }, { L"Green", 0x32FF46 } };

// The holo's color remap: only while Rust is in front, so this app and other windows keep their normal colors.
// Usually only the holo changes (HoloRemap); "whole screen" is Windows' own color filter.
void UpdateHolo() {
    const HoloSettings& h = g.cfg.holo;
    const bool on = g.cfg.enabled && h.enabled && RustFocused() && GetForegroundWindow() == g.fgWnd;
    if (on && h.aimOnly && h.wholeScreen) SetTimer(g.hwnd, TIMER_AIM, USER_TIMER_MINIMUM, nullptr); else KillTimer(g.hwnd, TIMER_AIM);
    const bool use = on && h.wholeScreen && (!h.aimOnly || AimHeld());
    g.holoFailed = !g.engine.SetHolo(use ? h.color : -1, h.target, h.strength);
    if (g.cfg.enabled && h.enabled && !h.wholeScreen && RustFocused() && IsWindow(g.fgWnd)) {
        HoloLook look;
        look.color = h.color;
        look.rgb = kHoloTargets[h.target].rgb;
        look.strength = h.strength;
        look.thick = h.thick;
        g.engine.FilterMatrix(look.filter);
        g.holo.Update(g.fgWnd, look, h.aimOnly);
    } else {
        g.holo.End();
    }
}

// Super zoom: looks at its key while Rust is in front. The game still gets the key too.
void UpdateZoom() {
    if (g.closing) return;
    const ZoomSettings& z = g.cfg.zoom;
    const bool on = g.cfg.enabled && z.enabled && RustFocused() && GetForegroundWindow() == g.fgWnd;
    if (on) SetTimer(g.hwnd, TIMER_ZOOM, USER_TIMER_MINIMUM, nullptr); else KillTimer(g.hwnd, TIMER_ZOOM);
    const bool down = on && (GetAsyncKeyState((int)z.key) & 0x8000) != 0;
    g.zoomOn = on && (z.hold ? down : down && !g.zoomKey ? !g.zoomOn : g.zoomOn);
    g.zoomKey = down;
    const ULONGLONG raised = g.zoom.Raised();
    if (g.zoomOn) g.zoomFailed = !g.zoom.Show(g.fgWnd, z.size, z.zoom); else g.zoom.Hide();
    g.holo.covered = g.zoom.Visible();
    if (g.zoom.Raised() != raised) g.overlay.KeepOnTop();    // the crosshair goes over it
}

// What the Rust page says about it. It is looked at when Rust isn't in front, so the last problem counts too.
int HoloState() {
    const HoloSettings& h = g.cfg.holo;
    if (!h.enabled || h.wholeScreen) return HoloRemap::Off;
    const int now = g.holo.Now();
    return now <= HoloRemap::Waiting && g.holo.Problem() != HoloRemap::Off ? g.holo.Problem() : now;
}

const wchar_t* const kStuckRes = L"Windows didn't go back to your own resolution yet. Rads keeps trying.";

// The resolution of the game in front. Each one is tried once, so a screen that refuses it doesn't flicker every second.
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
    if (g.gameResActive && (!has || dev != g.gameResDev)) {
        if (GetTickCount64() < g.gameResRetry) return;
        // An unplugged screen can't be set back, and it comes back with its own resolution anyway.
        g.gameResActive = !RestoreSavedMode(g.gameResDev) && TargetDevice(g.gameResDev) == g.gameResDev;
        KeepOriginals();
        if (g.gameResActive) {
            g.gameResRetry = GetTickCount64() + 10000;
            g.resNotice = kStuckRes;
            g.resNoticeBad = true;
            return;
        }
        if (g.resNotice == kStuckRes) { g.resNotice.clear(); Redraw(); }
    }
    if (!has) { g.gameResTried.clear(); return; }
    const std::wstring key = g.fgExe + L"|" + dev + L"|" + std::to_wstring(want.w) + L"|" + std::to_wstring(want.h) + L"|" + std::to_wstring(want.hz);
    if (key == g.gameResTried) return;
    g.gameResTried = key;
    DisplayMode cur{};
    CurrentMode(dev, cur);
    const bool same = cur.w == want.w && cur.h == want.h && (want.hz == 0 || cur.hz == want.hz);
    if (!same && SetModeTemporary(dev, want)) {
        g.gameResActive = true;
        g.gameResDev = dev;
    }
    KeepOriginals();
}

// ---------------------------------------------------------------- RGB ----

void UpdateRgb() {
    g.rgb.Set(g.cfg.rgb, g.cfg.enabled && g.cfg.rgb.enabled, g.page == P_RGB && UiVisible());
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
    const bool open = g.page == P_RGB && UiVisible();
    if (!active && !open) return;
    if (g.rgbStatus.connected && (!open || GetTickCount64() - g.rgbChecked < 4500)) return;
    const RgbEngine::State engine = g.rgbEngine.Poll();
    RefreshRgbPrograms();
    if (g.cfg.rgb.enabled && g.rgbStatus.tried && !g.rgbStatus.connected && !g.rgbForeign && g.rgbStarts < 3 &&
        (engine == RgbEngine::Idle || engine == RgbEngine::Failed)) {
        ++g.rgbStarts;
        g.rgbEngine.Start();
    }
    if (open) InvalidateRect(g.hwnd, nullptr, FALSE);
}

// Starts the engine again, which makes it look for lights from scratch.
void RestartRgbEngine() {
    g.rgbEngine.StopAsync();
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
        g.fans.StopAsync();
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

// Other programs are only turned down while the footsteps are on and a game is in front: Rust, or one with a config.
void UpdateQuiet() {
    if (g.closing) return;
    bool want = g.cfg.quietOthers && (RustFocused() || FindGame(g.cfg, g.fgExe) >= 0);
    if (want && g.output.id.empty()) g.output = ReadSound();
    want = want && g.output.now.mode == SOUND_STEPS;
    if (want) QuietOthers(g.fgPid); else LoudAgain();
}

// Re-evaluate everything that depends on power state and the focused program.
void Sync(bool force = false) {
    if (g.closing) return;
    ApplyCurrent(force);
    UpdateCrosshair();
    UpdateGameResolution();
    UpdateRgb();
    UpdateHolo();
    UpdateZoom();
    UpdateQuiet();
}

void ScheduleSave() { SetTimer(g.hwnd, TIMER_SAVE, 700, nullptr); }

// ------------------------------------------------------------ hotkeys ----

const struct { const wchar_t *name, *text; Hotkey HotkeySettings::*key; int id, count; } kHotkeys[] = {
    { L"Power", L"Turns everything on or off", &HotkeySettings::power, HK_TOGGLE, 1 },
    { L"Crosshair", L"Shows or hides it", &HotkeySettings::crosshair, HK_CROSS, 1 },
    { L"FPS counter", L"Shows or hides it", &HotkeySettings::fps, HK_FPS, 1 },
    { L"Color profiles", L"Each number picks one of the first nine", &HotkeySettings::profiles, HK_PROFILE1, 9 },
};
constexpr int kHotkeyCount = (int)std::size(kHotkeys);
constexpr int kEditZoom = 100;                               // g.hotkeyEdit: the key of Super zoom, which isn't one of these

std::wstring KeyName(unsigned vk) {
    if ((vk >= '0' && vk <= '9') || (vk >= 'A' && vk <= 'Z')) return std::wstring(1, (wchar_t)vk);
    if (vk >= VK_F1 && vk <= VK_F24) return L"F" + std::to_wstring(vk - VK_F1 + 1);
    if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) return L"Num " + std::to_wstring(vk - VK_NUMPAD0);
    if (vk == VK_PAUSE) return L"Pause";
    if (vk == VK_RBUTTON) return L"Right click";
    if (vk == VK_MBUTTON) return L"Wheel click";
    if (vk == VK_XBUTTON1 || vk == VK_XBUTTON2) return vk == VK_XBUTTON1 ? L"Mouse button 4" : L"Mouse button 5";
    const bool extended = (vk >= VK_PRIOR && vk <= VK_DELETE) || vk == VK_DIVIDE;          // these share their number with the number pad
    wchar_t b[64] = L"";
    GetKeyNameTextW((LONG)(MapVirtualKeyW(vk, MAPVK_VK_TO_VSC) << 16 | (extended ? 1u << 24 : 0u)), b, 64);
    return *b ? std::wstring(b) : L"Key " + std::to_wstring(vk);
}

std::wstring HotkeyText(const Hotkey& k, int count = 1) {
    if (!k.key) return L"Off";
    std::wstring s;
    if (k.mods & MOD_CONTROL) s += L"Ctrl+";
    if (k.mods & MOD_ALT) s += L"Alt+";
    if (k.mods & MOD_SHIFT) s += L"Shift+";
    if (k.mods & MOD_WIN) s += L"Win+";
    s += KeyName(k.key);
    return count > 1 ? s + L" to " + KeyName(k.key + count - 1) : s;
}
std::wstring HotkeyText(int i) { return HotkeyText(g.cfg.hotkeys.*kHotkeys[i].key, kHotkeys[i].count); }

// A tooltip that names a hotkey. The text stays at its place in memory until the hotkey changes.
const wchar_t* HotkeyTip(int i, const wchar_t* does, const wchar_t* rest = L"") {
    static std::wstring tips[kHotkeyCount];
    const std::wstring t = (g.cfg.hotkeys.*kHotkeys[i].key).key ? HotkeyText(i) + does + rest : rest;
    if (tips[i] != t) tips[i] = t;
    return tips[i].empty() ? nullptr : tips[i].c_str();
}

void ReleaseHotkeys() {
    for (const auto& h : kHotkeys) for (int n = 0; n < h.count; ++n) UnregisterHotKey(g.hwnd, h.id + n);
}
void RegisterHotkeys() {
    ReleaseHotkeys();
    g.hotkeysTaken = 0;
    for (int i = 0; i < kHotkeyCount; ++i) {
        const Hotkey& k = g.cfg.hotkeys.*kHotkeys[i].key;
        for (int n = 0; k.key && n < kHotkeys[i].count; ++n)
            if (!RegisterHotKey(g.hwnd, kHotkeys[i].id + n, k.mods | MOD_NOREPEAT, k.key + n)) g.hotkeysTaken |= 1u << i;
    }
}

void StopHotkeyEdit() {
    if (g.hotkeyEdit < 0) return;
    g.hotkeyEdit = -1;
    g.hotkeyHint.clear();
    RegisterHotkeys();
    Redraw();
}
void EditHotkey(int i) {
    g.hotkeyEdit = i;
    g.hotkeyHint.clear();
    g.jobResult.clear();
    ReleaseHotkeys();                                        // so Rads' own ones reach the window
    Redraw();
}

// A key while a hotkey waits for its new keys. Nothing else reacts to it.
void CaptureHotkey(unsigned vk) {
    if (g.hotkeyEdit == kEditZoom) {                         // any one key or mouse button
        if (vk != VK_ESCAPE && !ValidZoomKey(vk)) return;
        if (vk != VK_ESCAPE) { g.cfg.zoom.key = vk; ScheduleSave(); }
        StopHotkeyEdit();
        return;
    }
    if (vk == VK_CONTROL || vk == VK_MENU || vk == VK_SHIFT || vk == VK_LWIN || vk == VK_RWIN || vk == VK_CAPITAL || vk == VK_NUMLOCK) return;
    if (vk == VK_ESCAPE) { StopHotkeyEdit(); return; }
    const int at = g.hotkeyEdit;
    Hotkey k;
    if (vk != VK_BACK && vk != VK_DELETE) {
        auto down = [](int key) { return GetKeyState(key) < 0; };
        k.key = vk;
        k.mods = (down(VK_CONTROL) ? MOD_CONTROL : 0) | (down(VK_MENU) ? MOD_ALT : 0) | (down(VK_SHIFT) ? MOD_SHIFT : 0) | (down(VK_LWIN) || down(VK_RWIN) ? MOD_WIN : 0);
        std::wstring no;
        if (kHotkeys[at].count > 1) {
            k.key = vk >= '1' && vk <= '9' ? '1' : vk >= VK_NUMPAD1 && vk <= VK_NUMPAD9 ? VK_NUMPAD1 : vk >= VK_F1 && vk <= VK_F9 ? VK_F1 : 0;
            if (!k.key) no = L"Profiles need a row of nine keys: press 1, F1 or 1 on the number pad, with Ctrl, Alt or both.";
        }
        if (no.empty() && !ValidHotkey(k)) no = L"Add Ctrl or Alt, so it doesn't get in the way when you type or play.";
        for (int i = 0; no.empty() && i < kHotkeyCount; ++i) {
            const Hotkey& o = g.cfg.hotkeys.*kHotkeys[i].key;
            if (i != at && o.key && o.mods == k.mods && o.key < k.key + kHotkeys[at].count && k.key < o.key + kHotkeys[i].count)
                no = L"That is already used for " + std::wstring(kHotkeys[i].name) + L". Pick another one.";
        }
        if (!no.empty()) { g.hotkeyHint = no; Redraw(); return; }
    }
    g.cfg.hotkeys.*kHotkeys[at].key = k;
    StopHotkeyEdit();
    ScheduleSave();
}

void OnForeground() {
    HWND fg = GetForegroundWindow();
    if (!fg) return;
    DWORD pid = 0;
    std::wstring exe = ExeOfWindow(fg, &pid);
    if (pid == GetCurrentProcessId()) { UpdateHolo(); UpdateZoom(); return; }     // our own window or menu: keep the profile that is applied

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
    SaveNow();                      // save right away so the state survives a crash or power loss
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
    SaveNow();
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
    g.overlay.Hide();
    g.fpsOverlay.Hide();
    g.zoom.Close();
    g.holo.Stop();
    LoudAgain(true);
    // The screen and the settings come first: when Windows shuts down, it gives a program only a few seconds.
    if (g.gameResActive) RestoreSavedMode(g.gameResDev);
    if (g.pending.active) RestoreSavedMode(g.pending.dev);
    if (!g.cfg.enabled) g.engine.Restore();
    NoteOriginals();                // before the engine forgets them
    g.cfg.leftApplied = g.cfg.enabled;
    SaveConfig(g.cfg);
    g.closing = true;               // Windows may still send messages for a while
    if (g.cfg.enabled) g.engine.Detach(); else g.engine.Shutdown();
    g.fps.Stop();
    g.fans.Stop();                  // fans go back to automatic
    g.rgb.Stop();                   // lights stay as they are when Power is on
    if (g.rgbEngine.Poll() == RgbEngine::Running) Sleep(300);   // let it pass on the last command
    g.rgbEngine.Stop();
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

void DeleteProfile(int at) {
    if (at <= 0 || at >= (int)g.cfg.profiles.size()) return;
    const std::wstring nm = g.cfg.profiles[(size_t)at].name;
    Ask(L"Delete " + nm + L"?", L"Games that use it go back to the profile you picked.", L"Delete", [nm] {
        const int idx = ProfileIndexByName(g.cfg, nm);
        if (idx <= 0) return;
        for (auto& gc : g.cfg.games) if (gc.profile == nm) gc.profile.clear();
        g.cfg.profiles.erase(g.cfg.profiles.begin() + idx);
        if (g.overrideProfile == idx) g.overrideProfile = -1;
        else if (g.overrideProfile > idx) --g.overrideProfile;
        g.appliedProfile = -2;
        int sel = g.cfg.selected;
        if (sel == idx) sel = idx - 1; else if (sel > idx) --sel;
        g.profScroll = 0;
        SelectProfile(sel);
    }, true);
}

void AddGame(std::wstring exe) {
    exe = Lower(exe);
    if (exe.empty()) return;
    if (FindGame(g.cfg, exe) >= 0) { g.jobResult = exe + L" is already in the list."; Redraw(); return; }
    GameConfig gc;
    gc.exe = exe;
    g.cfg.games.push_back(gc);
    g.gameScroll = std::max(0, (int)g.cfg.games.size() - 9);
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

void ShowProfileMenu(int idx, const gp::RectF& anchor) {
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING, 1, L"Use this profile");
    AppendMenuW(m, MF_STRING, 2, L"Duplicate");
    AppendMenuW(m, MF_STRING | (idx == 0 ? MF_GRAYED : 0), 3, L"Delete");
    const int cmd = g.focusRing ? Popup(m, anchor) : PopupAtCursor(m);
    if (cmd == 1) { g.overrideProfile = -1; SelectProfile(idx); if (!g.cfg.enabled) SetOn(true); }
    else if (cmd == 2) NewProfile(&g.cfg.profiles[(size_t)idx]);
    else if (cmd == 3) DeleteProfile(idx);
}

void UnlockGammaRange() {
    Ask(L"Allow stronger colors?", L"Windows normally refuses strong brightness, contrast and temperature changes. This lifts that limit for the whole PC.\n\n"
        L"It needs administrator permission, and you may have to sign out or restart before it works.\n\n"
        L"It sets GdiIcmGammaRange to 256 in the registry, under HKLM\\SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\ICM.", L"Continue", [] {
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
            g.jobResult = code == 0 ? L"Done. Sign out or restart Windows, then strong settings work." : L"Windows didn't accept the change.";
            ApplyCurrent(true);
        } else {
            g.jobResult = L"Nothing was changed.";
        }
        Redraw();
    });
}

void ResetColors() {
    Ask(L"Reset your screen's colors?", L"Use this if colors already looked wrong before Rads started. Rads then takes plain, unchanged colors as your screen's normal look.", L"Reset", [] {
        g.engine.ResetToLinear();
        ApplyCurrent(true);
        g.jobResult = L"Your screen's normal colors were reset.";
        Redraw();
    });
}

void ShowFixColorsMenu(const gp::RectF& anchor) {
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING, 1, L"Colors look wrong: reset them…");
    AppendMenuW(m, MF_STRING, 2, L"Strong settings don't work: allow stronger colors…");
    const int cmd = Popup(m, anchor);
    if (cmd == 1) ResetColors();
    else if (cmd == 2) UnlockGammaRange();
}

void ShowAbout() {
    Tell(L"Help and hotkeys",
        L"These work everywhere, also in games:\n"
        L"Power: " + HotkeyText(0) + L"\n"
        L"Crosshair: " + HotkeyText(1) + L"\n"
        L"FPS counter: " + HotkeyText(2) + L"\n"
        L"Color profile 1 to 9: " + HotkeyText(3) + L"\n"
        L"Super zoom, only in Rust: " + (g.cfg.zoom.enabled ? KeyName(g.cfg.zoom.key) : std::wstring(L"Off")) + L"\n\n"
        L"In this window:\n"
        L"Ctrl+K: search\n"
        L"Tab, arrows and Enter: use Rads without a mouse\n"
        L"Double-click a slider to reset it. The mouse wheel fine-tunes it.\n\n"
        L"Nothing is put into your games. The crosshair is a separate window on top, so it shows in borderless and windowed games, but not in exclusive fullscreen.");
}

void ShowTrayMenu() {
    HMENU m = CreatePopupMenu();
    HMENU prof = CreatePopupMenu();
    const HotkeySettings& hk = g.cfg.hotkeys;
    auto with = [](const wchar_t* name, const Hotkey& k) { return k.key ? name + (L"\t" + HotkeyText(k)) : std::wstring(name); };
    for (size_t i = 0; i < g.cfg.profiles.size() && i < 200; ++i) {
        const std::wstring text = with(g.cfg.profiles[i].name.c_str(), i < 9 && hk.profiles.key ? Hotkey{ hk.profiles.mods, hk.profiles.key + (unsigned)i } : Hotkey{});
        UINT flags = MF_STRING | ((int)i == g.cfg.selected ? MF_CHECKED : 0);
        AppendMenuW(prof, flags, IDM_TRAY_PROFILE0 + (UINT)i, text.c_str());
    }
    AppendMenuW(m, MF_STRING, IDM_TRAY_OPEN, L"Open Rads");
    SetMenuDefaultItem(m, IDM_TRAY_OPEN, FALSE);
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING | (g.cfg.enabled ? MF_CHECKED : 0), IDM_TRAY_ENABLED, with(L"Power", hk.power).c_str());
    AppendMenuW(m, MF_STRING | (g.cfg.crosshair.enabled ? MF_CHECKED : 0), IDM_CROSSHAIR, with(L"Crosshair", hk.crosshair).c_str());
    AppendMenuW(m, MF_STRING | (g.cfg.fps.enabled ? MF_CHECKED : 0), IDM_FPS, with(L"FPS counter", hk.fps).c_str());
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

void CloseOverlay();
void RevertPendingResolution() {
    if (!g.pending.active) return;
    g.pending.active = false;
    KillTimer(g.hwnd, TIMER_RES);
    CloseOverlay();
    const bool back = RestoreSavedMode(g.pending.dev);
    KeepOriginals();
    g.resNotice = back ? L"Your previous resolution is back." : L"Windows didn't switch back. Pick your resolution below and press Apply.";
    g.resNoticeBad = !back;
    Redraw();
}

void KeepPendingResolution() {
    if (!g.pending.active) return;
    g.pending.active = false;
    KillTimer(g.hwnd, TIMER_RES);
    CloseOverlay();
    if (SetModePermanent(g.pending.dev, g.pending.mode)) {
        g.resNotice = L"Saved " + ModeText(g.pending.mode.w, g.pending.mode.h) + L" @ " + std::to_wstring(g.pending.mode.hz) + L" Hz.";
        g.resNoticeBad = false;
    } else {
        RestoreSavedMode(g.pending.dev);
        g.resNotice = L"Windows could not save that resolution.";
        g.resNoticeBad = true;
    }
    KeepOriginals();
    Redraw();
}

void TryResolution(DisplayMode m) {
    const std::wstring dev = TargetDevice(g.cfg.monitor);
    if (m.w < 640 || m.h < 480) { g.resNotice = L"Enter a width of at least 640 and a height of at least 480."; g.resNoticeBad = true; Redraw(); return; }
    if (g.gameResActive) { g.gameResActive = !RestoreSavedMode(g.gameResDev); KeepOriginals(); }
    g.gameResTried.clear();
    if (!TestMode(dev, m)) {
        g.resNotice = L"Your graphics driver doesn't offer " + ModeText(m.w, m.h) + (m.hz ? L" at " + std::to_wstring(m.hz) + L" Hz" : L"") +
            L". Add it first in AMD Software (Display, Custom Resolutions) or the NVIDIA Control Panel (Change resolution, Customize). "
            L"For a stretched picture, turn on GPU scaling there too.";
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
    KeepOriginals();
    CurrentMode(dev, m);
    g.pending.active = true;
    g.pending.dev = dev;
    g.pending.mode = m;
    g.pending.deadline = GetTickCount64() + 15000;
    g.resNotice.clear();
    SetTimer(g.hwnd, TIMER_RES, 250, nullptr);
    ShowMain(false);                                         // Keep has to be reachable at once
    OpenOverlay();
}

void TryCustomResolution() {
    int v[3];
    for (int i = 0; i < 3; ++i) v[i] = _wtoi(WindowText(g.resEdit[i]).c_str());
    TryResolution({ v[0], v[1], v[2] });
}

// ------------------------------------------------------------- drawing ----
// One look for the whole app. Sizes: text 28, 18, 14, 12 and 32 for numbers; space 4 8 12 16 24 32; corners 6 small, 10 controls, 16 cards.
// The accent color only marks what is chosen or on, the main button of a page and how far a slider is.

constexpr float kPad = 20, kGap = 16, kRow = 52, kControl = 36;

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

uint64_t MixId(uint64_t h, uint64_t v) { return h ^ (v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2)); }
uint64_t NameId(uint64_t h, const std::wstring& s) { for (wchar_t c : s) h = (h ^ c) * 1099511628211ull; return h; }

// The id of a control: its name, inside the page and the scopes that are open. A second one with the same name gets another.
uint64_t Id(const std::wstring& name) {
    uint64_t id = NameId(g.scope ^ 14695981039346656037ull, name);
    while (std::any_of(g.hits.begin(), g.hits.end(), [id](const Hit& h) { return h.id == id; })) ++id;
    return id;
}
struct Scope {                                               // for lists: the name of the row's thing
    uint64_t was = g.scope;
    explicit Scope(const std::wstring& name) { g.scope = NameId(MixId(g.scope, 7), name); }
    ~Scope() { g.scope = was; }
};
struct Group {                                               // everything in a list row counts as the row for the mouse
    Group(uint64_t id, const gp::RectF& area) { g.group = id; g.groupArea = area; }
    ~Group() { g.group = 0; g.groupArea = {}; }
};

RECT Pixels(const gp::RectF& r, float more = 0) { return { S(r.X - more), S(r.Y - more + kTop), S(r.GetRight() + more), S(r.GetBottom() + more + kTop) }; }
void RedrawArea(const gp::RectF& r) { const RECT rc = Pixels(r, 8); g.powerOnly = false; InvalidateRect(g.hwnd, &rc, FALSE); }

// The next frame has to draw this again. Without an area: everything.
void Moving(const gp::RectF* area) {
    g.animating = true;
    if (area) g.moving.push_back(Pixels(*area, 8));
    else g.moveAll = true;
}

// A value that glides to `target`. What wasn't there in the last frame starts in its final state.
float Animate(uint64_t key, float target, float ms, const gp::RectF* area = nullptr) {
    Anim& a = g.anims[key];
    const bool fresh = a.frame + 1 < g.frame || a.frame == 0;
    a.frame = g.frame;
    if (fresh || !g.motion) { a.from = a.to = target; a.start = 0; return target; }
    auto at = [&] { return a.from + (a.to - a.from) * EaseOut((g.now - a.start) / ms); };
    if (a.to != target) { a.from = at(); a.to = target; a.start = g.now; }
    if (g.now - a.start < ms) Moving(area);
    return at();
}

bool IsHot(uint64_t id) { return g.hotId == id || (g.hotGroup && g.hotGroup == id); }
bool IsFocus(uint64_t id) { return g.focusRing && g.focusId == id; }
float Hot(uint64_t id, const gp::RectF& r) { return Animate(MixId(id, 1), IsHot(id) ? 1.0f : 0.0f, 120, &r); }
float Lit(uint64_t id, bool on, const gp::RectF& r) { return Animate(MixId(id, 2), on ? 1.0f : 0.0f, 160, &r); }

constexpr double kIntroMs = Geiger::kMs, kWelcomeFade = 450, kWelcomeFill = kIntroMs - kWelcomeFade, kPageMs = 220, kMenuMs = 200;

bool IntroRunning() { return g.introStart > 0 && NowMs() - g.introStart < kIntroMs; }
bool Transitioning() { return g.motion && NowMs() - g.pageStart < kPageMs; }
bool OverlayOpen() { return g.pending.active || !g.dialogs.empty() || g.search; }
bool EditsLive() { return !g.editsPending && !OverlayOpen(); }       // the real text boxes are showing, so the page doesn't draw their text

// A new page fades in and rises a little. A tab keeps the title where it is.
void StartPage(bool keepTitle) {
    g.pageStart = NowMs();
    g.keepTitle = keepTitle;
}

// Everything drawn until the next block moves and fades together.
void BeginBlock(gp::Graphics& gr, const gp::RectF& r, bool title = false) {
    if (!Transitioning() || IntroRunning()) return;          // the opening shows the page as it is
    const float e = title && g.keepTitle ? 1.0f : EaseOut((g.now - g.pageStart) / kPageMs), dy = (1 - e) * 8;
    gr.SetTransform(g.base.get());
    gr.TranslateTransform(0, dy);
    if (e < 0.999f) g.veils.push_back({ gp::RectF(r.X - 2, r.Y + dy - 2, r.Width + 4, r.Height + 4), 1 - e });
}

// ------------------------------------------------------------- shapes ----

void RoundPath(gp::GraphicsPath& p, const gp::RectF& r, float rad) {
    float d = std::min({ rad * 2, r.Width, r.Height });
    if (d <= 0.5f) { p.AddRectangle(r); return; }
    p.AddArc(r.X, r.Y, d, d, 180, 90);
    p.AddArc(r.GetRight() - d, r.Y, d, d, 270, 90);
    p.AddArc(r.GetRight() - d, r.GetBottom() - d, d, d, 0, 90);
    p.AddArc(r.X, r.GetBottom() - d, d, d, 90, 90);
    p.CloseFigure();
}

// Is this in the part of the page that is being redrawn?
bool Seen(const gp::RectF& r) { return g.clip.Width <= 0 || g.clip.IntersectsWith(r); }

void FillRound(gp::Graphics& gr, const gp::RectF& r, float rad, const gp::Brush& b) {
    if (!Seen(r)) return;
    gp::GraphicsPath p;
    RoundPath(p, r, rad);
    gr.FillPath(&b, &p);
}

void FillRound(gp::Graphics& gr, const gp::RectF& r, float rad, const gp::Color& c) {
    gp::SolidBrush b(c);
    FillRound(gr, r, rad, b);
}

void StrokeRound(gp::Graphics& gr, const gp::RectF& r, float rad, const gp::Color& c, float w = 1.0f) {
    if (!Seen(r)) return;
    gp::GraphicsPath p;
    RoundPath(p, r, rad);
    gp::Pen pen(c, w);
    gr.DrawPath(&pen, &p);
}

void Text(gp::Graphics& gr, const std::wstring& s, gp::Font* f, const gp::Color& c, const gp::RectF& r,
          int align = 0, bool wrap = false) {
    if (!Seen(r)) return;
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

float TextHeight(gp::Graphics& gr, const std::wstring& s, gp::Font* f, float width) {
    gp::RectF out;
    gr.MeasureString(s.c_str(), -1, f, gp::RectF(0, 0, width, 10000), &out);
    return std::ceil(out.Height);
}

void Dot(gp::Graphics& gr, float cx, float cy, float r, const gp::Color& c) {
    gp::SolidBrush b(c);
    gr.FillEllipse(&b, cx - r, cy - r, 2 * r, 2 * r);
}

void Divider(gp::Graphics& gr, float x0, float x1, float y) {
    gp::SolidBrush b(pal::cardLine);
    gr.FillRectangle(&b, x0, y - 0.5f, x1 - x0, 1.0f);
}

// The one look of a chosen thing, in menus, tabs, lists and tiles alike.
void Selected(gp::Graphics& gr, const gp::RectF& r, float rad, float t = 1) {
    if (t < 0.01f) return;
    FillRound(gr, r, rad, WithAlpha(pal::sel, (int)(255 * t)));
    StrokeRound(gr, gp::RectF(r.X + 0.75f, r.Y + 0.75f, r.Width - 1.5f, r.Height - 1.5f), rad - 0.75f, WithAlpha(pal::accentA, (int)(255 * t)), 1.5f);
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

// Cards are opaque, so the light around the mouse stays behind them.
void CardFrame(gp::Graphics& gr, const gp::RectF& r, const wchar_t* title) {
    BeginBlock(gr, r);
    FillRound(gr, r, 16, pal::card);
    if (g.theme.light) StrokeRound(gr, gp::RectF(r.X + 0.5f, r.Y + 0.5f, r.Width - 1, r.Height - 1), 15.5f, pal::cardLine);
    if (title && *title) Text(gr, title, g.fCard.get(), pal::text, gp::RectF(r.X + kPad - 3, r.Y + 14, r.Width - 2 * kPad, 28));
}

// Returns where the title ends, for the tabs next to it.
float PageTitle(gp::Graphics& gr, const std::wstring& title, const std::wstring& sub) {
    BeginBlock(gr, gp::RectF(kSide + 4, 12, kW - kSide - 8, 78), true);
    Text(gr, title, g.fTitle.get(), pal::text, gp::RectF(kX0 - 5, 20, 400, 42));
    if (!sub.empty()) Text(gr, sub, g.fSmall.get(), pal::muted, gp::RectF(kX0 - 2, 63, kX1 - kX0, 20));
    return kX0 + TextWidth(gr, title, g.fTitle.get()) + 24;
}

// ----------------------------------------------------------- controls ----

// Makes something clickable. Returns it for the rare extras.
Hit& AddHit(uint64_t id, const gp::RectF& r, std::function<void()> click, const wchar_t* tip = nullptr, float round = 10) {
    Hit h;
    h.id = id;
    h.group = g.group;
    h.r = r;
    h.area = g.group ? g.groupArea : r;
    if (g.hitClip.Width > 0) gp::RectF::Intersect(h.r, r, g.hitClip);         // only the visible part of a list row
    h.click = std::move(click);
    h.tip = tip;
    h.round = round;
    h.list = g.list;
    if (h.r.Width < 2 || h.r.Height < 2) h.focus = false;
    g.hits.push_back(std::move(h));
    return g.hits.back();
}

// A list that glides when it scrolls. Draws its rows clipped to `area`, starting at y, and its own scroll bar.
struct ScrollView {
    gp::Graphics& gr;
    gp::GraphicsState state;
    bool open = true;
    int first = 0, count = 0, n, visible;
    float y = 0, p = 0;
    gp::RectF area;
    ScrollView(gp::Graphics& graphics, const wchar_t* name, int& scroll, int rows, int show, float rowH, const gp::RectF& at) : gr(graphics), n(rows), visible(show), area(at) {
        scroll = std::clamp(scroll, 0, std::max(0, n - visible));
        const uint64_t key = MixId(NameId(g.scope, name), 20);
        p = Animate(key, (float)scroll, 200, &area);
        if (g.snapScroll || std::fabs(p - scroll) > 12) { Anim& a = g.anims[key]; a.from = a.to = (float)scroll; a.start = 0; p = (float)scroll; }
        p = std::clamp(p, 0.0f, (float)std::max(0, n - visible));
        first = (int)p;
        y = area.Y - (p - first) * rowH;
        count = std::min(n - first, visible + (p > first ? 1 : 0));
        g.lists.push_back({ area, &scroll, std::max(0, n - visible) });
        g.list = (int)g.lists.size() - 1;
        state = gr.Save();
        gr.SetClip(area, gp::CombineModeIntersect);
        g.hitClip = area;
    }
    void End() {
        if (!open) return;
        open = false;
        gr.Restore(state);
        g.hitClip = {};
        g.list = -1;
        if (n <= visible) return;
        const float h = area.Height - 8, bar = h * visible / n;
        FillRound(gr, gp::RectF(area.GetRight() - 5, area.Y + 4 + (h - bar) * p / (n - visible), 3, bar), 1.5f, pal::tick);
    }
    ~ScrollView() { End(); }
};

// Hover background of a row.
void RowHot(gp::Graphics& gr, const gp::RectF& r, uint64_t id) {
    const float h = Hot(id, r);
    if (h > 0.01f) FillRound(gr, r, 10, WithAlpha(pal::itemHot, (int)(255 * h)));
}

constexpr float kSwitchW = 40, kSwitchH = 22;
void DrawToggle(gp::Graphics& gr, float x, float y, bool on, uint64_t id) {
    const gp::RectF tr(x, y, kSwitchW, kSwitchH);
    const float t = Lit(id, on, tr), h = Hot(id, tr);
    FillRound(gr, tr, 11, Lerp(pal::toggle, pal::over, h));
    if (t < 0.99f) StrokeRound(gr, gp::RectF(x + 0.75f, y + 0.75f, kSwitchW - 1.5f, kSwitchH - 1.5f), 10.25f, Lerp(pal::tick, pal::muted, h), 1.5f);
    if (t > 0.01f) FillRound(gr, tr, 11, WithAlpha(pal::accentA, (int)(255 * t)));
    const float r = 6 + 2 * t;                               // the knob grows when it is on
    Dot(gr, x + 11 + (kSwitchW - 22) * t, y + 11, r, Lerp(pal::muted, pal::onAccent, t));
}

// style 0 = quiet, 1 = the main button of a page, 2 = careful
void Button(gp::Graphics& gr, const gp::RectF& r, const std::wstring& label, std::function<void()> click, int style = 0, const wchar_t* icon = nullptr, const wchar_t* tip = nullptr) {
    const uint64_t id = Id(label);
    const float h = Hot(id, r);
    FillRound(gr, r, 10, style == 1 ? Lerp(pal::accentA, g.theme.light ? pal::text : gp::Color(255, 255, 255, 255), 0.14f * h) : Lerp(pal::item, pal::over, h));
    const gp::Color tc = style == 1 ? pal::onAccent : style == 2 ? pal::danger : Lerp(pal::soft, pal::text, h);
    if (icon) {
        const float tw = TextWidth(gr, label, g.fSeg.get()), sx = r.X + (r.Width - tw - 22) / 2;
        Text(gr, icon, g.fIconSm.get(), tc, gp::RectF(sx - 2, r.Y, 20, r.Height));
        Text(gr, label, g.fSeg.get(), tc, gp::RectF(sx + 19, r.Y, tw + 12, r.Height));
    } else {
        Text(gr, label, g.fSeg.get(), tc, r, 1);
    }
    AddHit(id, r, std::move(click), tip);
}

// A small button that is only a word, for the corner of a card.
void WordButton(gp::Graphics& gr, float right, float y, const std::wstring& label, std::function<void()> click, bool accent = false) {
    const float w = TextWidth(gr, label, g.fSection.get()) + 20;
    const gp::RectF r(right - w, y, w, 28);
    const uint64_t id = Id(label);
    const float h = Hot(id, r);
    if (h > 0.01f) FillRound(gr, r, 6, WithAlpha(pal::item, (int)(255 * h)));
    Text(gr, label, g.fSection.get(), accent ? pal::accentText : Lerp(pal::muted, pal::text, h), r, 1);
    AddHit(id, r, std::move(click), nullptr, 6);
}

// Switch between the parts of a page: the highlight slides to the chosen one.
void Tabs(gp::Graphics& gr, float x, std::initializer_list<const wchar_t*> names, int sel, std::function<void(int)> pick) {
    constexpr float hgt = 32, y = 27;
    float w = 0;
    for (const wchar_t* n : names) w = std::max(w, std::ceil(TextWidth(gr, n, g.fSeg.get())) + 32);
    const uint64_t scope = g.scope;                          // the same tabs on both of their pages
    g.scope = NameId(5, *names.begin());
    const gp::RectF all(x, y, w * names.size(), hgt);
    FillRound(gr, all, hgt / 2, pal::card);
    if (g.theme.light) StrokeRound(gr, all, hgt / 2, pal::cardLine);
    const float at = Animate(g.scope, (float)sel, 200, &all);
    Selected(gr, gp::RectF(x + at * w, y, w, hgt), hgt / 2);
    int i = 0;
    for (const wchar_t* n : names) {
        const gp::RectF r(x + i * w, y, w, hgt);
        const uint64_t id = Id(n);
        Text(gr, n, g.fSeg.get(), Lerp(Lerp(pal::muted, pal::text, Hot(id, r)), pal::text, 1 - std::fabs(at - i)), r, 1);
        AddHit(id, r, [pick, i, sel] { if (i != sel) { pick(i); StartPage(true); Redraw(); } }, nullptr, hgt / 2);
        ++i;
    }
    g.scope = scope;
}

// Opens a menu. quiet: no background until the mouse is on it, for lists.
void Chip(gp::Graphics& gr, const gp::RectF& r, const std::wstring& name, const std::wstring& value, std::function<void(const gp::RectF&)> open, bool quiet = false, const wchar_t* tip = nullptr) {
    const uint64_t id = Id(name);
    const float h = Hot(id, r);
    FillRound(gr, r, 10, quiet ? WithAlpha(pal::over, (int)(255 * h)) : Lerp(pal::item, pal::over, h));
    Text(gr, value, g.fBody.get(), Lerp(pal::soft, pal::text, h), gp::RectF(r.X + 8, r.Y, r.Width - 32, r.Height));
    Text(gr, L"\uE70D", g.fIconSm.get(), Lerp(pal::faint, pal::text, h), gp::RectF(r.GetRight() - 26, r.Y + 1, 18, r.Height), 1);
    AddHit(id, r, [open, r] { open(r); }, tip);
}

// One line of a list or a card: a name, a few words about it and something at the right.
enum RowKind { ROW_SWITCH, ROW_CLOSED, ROW_OPEN, ROW_LINK, ROW_PLAIN };
void RowText(gp::Graphics& gr, const gp::RectF& r, const std::wstring& title, const std::wstring& sub, float right) {
    const float w = r.Width - 12 - right, y = r.Y + (r.Height - (sub.empty() ? 20 : 37)) / 2;
    Text(gr, title, g.fBody.get(), pal::text, gp::RectF(r.X + 9, y, w, 20));
    if (!sub.empty()) Text(gr, sub, g.fSmall.get(), pal::muted, gp::RectF(r.X + 9, y + 20, w, 17));
}
void Row(gp::Graphics& gr, const gp::RectF& r, const std::wstring& title, const std::wstring& sub, RowKind kind, bool on, std::function<void()> click, const wchar_t* tip = nullptr, const wchar_t* key = nullptr) {
    if (kind == ROW_PLAIN) { RowText(gr, r, title, sub, 12); return; }
    const uint64_t id = Id(key ? key : title);
    RowHot(gr, r, id);
    RowText(gr, r, title, sub, kind == ROW_SWITCH ? 64.0f : 44.0f);
    if (kind == ROW_SWITCH) DrawToggle(gr, r.GetRight() - 12 - kSwitchW, r.Y + (r.Height - kSwitchH) / 2, on, id);
    else Text(gr, kind == ROW_LINK ? L"\uE8A7" : kind == ROW_OPEN ? L"\uE70E" : L"\uE70D", g.fIconSm.get(), Lerp(pal::faint, pal::text, Hot(id, r)), gp::RectF(r.GetRight() - 34, r.Y, 22, r.Height), 1);
    AddHit(id, r, std::move(click), tip);
}

// The box that shows a hotkey and waits for a new one.
void KeyBox(gp::Graphics& gr, const gp::RectF& b, const std::wstring& keys, bool edit, const wchar_t* ask, bool warn, std::function<void()> click, const wchar_t* tip) {
    const uint64_t id = Id(L"keys");
    const float h = Hot(id, b);
    FillRound(gr, b, 10, Lerp(pal::item, pal::over, h));
    if (edit) Selected(gr, b, 10);
    Text(gr, edit ? std::wstring(ask) : keys, g.fSeg.get(), warn ? pal::warn : edit ? pal::text : Lerp(pal::soft, pal::text, h), b, 1);
    AddHit(id, b, std::move(click), tip);
}

// Two states of one card: "More" opens the options that are rarely needed.
void MoreRow(gp::Graphics& gr, const gp::RectF& r, const wchar_t* sub, bool& open) {
    Row(gr, r, L"More options", sub, open ? ROW_OPEN : ROW_CLOSED, false, [&open] { open = !open; Redraw(); });
}

// One of a few big choices. art: draws a picture above the name.
void OptionTile(gp::Graphics& gr, const gp::RectF& r, const std::wstring& name, const std::wstring& sub, bool sel, std::function<void()> click,
                const wchar_t* tip = nullptr, const std::function<void(const gp::RectF&)>& art = nullptr, bool card = false, bool usable = true) {
    const uint64_t id = Id(name);
    const float h = usable ? Hot(id, r) : 0, s = Lit(id, sel, r), rad = card ? 16.0f : 10.0f;
    FillRound(gr, r, rad, Lerp(card ? pal::card : pal::item, pal::over, h));
    if (card && g.theme.light) StrokeRound(gr, gp::RectF(r.X + 0.5f, r.Y + 0.5f, r.Width - 1, r.Height - 1), rad - 0.5f, pal::cardLine);
    Selected(gr, r, rad, s);
    const gp::Color tc = usable ? Lerp(Lerp(pal::soft, pal::text, h), pal::text, s) : pal::faint;
    if (art) {
        art(r);
        Text(gr, name, g.fSmall.get(), tc, gp::RectF(r.X - 4, r.GetBottom() - 27, r.Width + 8, 20), 1);
    } else if (!sub.empty()) {
        const float y = r.Y + (r.Height - 42) / 2;
        Text(gr, name, g.fSeg.get(), tc, gp::RectF(r.X, y, r.Width, 22), 1);
        Text(gr, sub, g.fSmall.get(), usable ? pal::muted : pal::faint, gp::RectF(r.X, y + 23, r.Width, 18), 1);
    } else {
        Text(gr, name, g.fSeg.get(), tc, r, 1);
    }
    if (usable) AddHit(id, r, std::move(click), tip, rad);
}

gp::Color Solid(unsigned v) { return gp::Color(255, (BYTE)(v >> 16), (BYTE)(v >> 8), (BYTE)v); }

// Round colors to pick from. custom: also a color wheel for any other color.
void Swatches(gp::Graphics& gr, float x, float y, float step, const unsigned* colors, int n, unsigned current, std::function<void(unsigned)> pick, std::function<void()> custom = nullptr) {
    bool known = false;
    for (int k = 0; k < n + (custom ? 1 : 0); ++k) {
        const bool wheel = k == n, sel = wheel ? !known : (current & 0xFFFFFF) == colors[k];
        known |= sel;
        const float cx = x + 13 + k * step, cy = y + 13;
        const gp::RectF r(cx - 16, cy - 16, 32, 32);
        const uint64_t id = Id(wheel ? L"any color" : L"color " + std::to_wstring(k));
        const float ring = std::max(Lit(id, sel, r), 0.6f * Hot(id, r));
        if (ring > 0.01f) { gp::Pen p(WithAlpha(sel ? pal::accentA : pal::tick, (int)(255 * ring)), 2.0f); gr.DrawEllipse(&p, cx - 15, cy - 15, 30.0f, 30.0f); }
        if (wheel) DrawWheel(gr, cx - 11, cy - 11, 22, sel ? Solid(current) : pal::card);
        else {
            Dot(gr, cx, cy, 11, Solid(colors[k]));
            gp::Pen edge(WithAlpha(pal::text, 60), 1.0f);    // black and white need an outline
            gr.DrawEllipse(&edge, cx - 10.5f, cy - 10.5f, 21.0f, 21.0f);
        }
        const unsigned v = wheel ? 0 : colors[k];
        AddHit(id, r, wheel ? custom : std::function<void()>([pick, v] { pick(v); }), wheel ? L"Pick any color." : nullptr, 16);
    }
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
    else if (kind == 8) UpdateZoom();
    ScheduleSave();
    return 0;
}

constexpr float kSliderH = 52;                               // from one slider to the next
void Slider(gp::Graphics& gr, float x0, float x1, float y, const std::wstring& label, int* v, int mn, int mx, int def,
            const std::wstring& valueText, int kind, const wchar_t* tip) {
    const int sid = (int)g.sliders.size();
    g.sliders.push_back({ v, mn, mx, def, x0, x1, kind });
    const uint64_t id = Id(label);
    const gp::RectF area(x0 - 10, y - 2, x1 - x0 + 20, 48);
    const bool drag = g.dragSlider == sid, changed = *v != def;
    const float h = Animate(MixId(id, 1), IsHot(id) || drag ? 1.0f : 0.0f, 120, &area);

    Text(gr, label, g.fBody.get(), Lerp(pal::soft, pal::text, h), gp::RectF(x0 - 3, y, x1 - x0 - 90, 20));
    Text(gr, valueText, g.fSeg.get(), changed ? pal::text : pal::muted, gp::RectF(x1 - 107, y, 110, 20), 2);

    const float ty = y + 32, t = Animate(MixId(id, 4), (float)(*v - mn) / (float)(mx - mn), drag ? 50.0f : 160.0f, &area);
    const float vx = x0 + t * (x1 - x0), dx = x0 + (float)(def - mn) / (float)(mx - mn) * (x1 - x0);
    FillRound(gr, gp::RectF(x0, ty - 2, x1 - x0, 4), 2, pal::track);
    if (std::fabs(vx - dx) > 0.5f) FillRound(gr, gp::RectF(std::min(vx, dx), ty - 2, std::fabs(vx - dx), 4), 2, pal::accentA);
    if (def != mn && def != mx) FillRound(gr, gp::RectF(dx - 1, ty - 5, 2, 10), 1, pal::tick);
    Dot(gr, vx, ty, 10, pal::card);                          // the line stops just before the knob
    Dot(gr, vx, ty, 7 + h, changed ? pal::accentA : g.theme.light ? pal::soft : pal::text);
    AddHit(id, area, nullptr, tip).slider = sid;
}

void ColorSlider(gp::Graphics& gr, float x0, float x1, float y, int field) {
    const FieldDef& f = kFields[field];
    int* v = &(Sel().s.*f.member);
    Slider(gr, x0, x1, y, f.label, v, f.min, f.max, f.def, FormatValue(field, *v), 0, f.tip);
}

// ----------------------------------------------------------- sidebar ----

void SetPage(Page p);
void OpenSearch();

// The menu. Some entries hold two pages, which their tabs switch between.
struct NavItem { Page first, second; const wchar_t *name, *icon; };
const NavItem kNav[] = {
    { P_HOME, P_HOME, L"Home", L"\uE80F" },       { P_COLOR, P_COLOR, L"Color", L"\uE790" }, { P_CROSS, P_FPS, L"Overlay", nullptr },
    { P_GAMES, P_RES, L"Games", L"\uE7FC" },      { P_RUST, P_RUST, L"Rust", nullptr },      { P_BASS, P_BASS, L"Sound", L"\uE767" },
    { P_RGB, P_RGB, L"Hardware", L"\uE950" },     { P_OPTIMIZE, P_OPTIMIZE, L"Optimize", L"\uEC4A" }, { P_SETTINGS, P_SETTINGS, L"Settings", L"\uE713" },
};

void OverlayTabs(gp::Graphics& gr, float x) { Tabs(gr, x, { L"Crosshair", L"FPS" }, g.page == P_FPS, [](int i) { SetPage(i ? P_FPS : P_CROSS); }); }
void GameTabs(gp::Graphics& gr, float x) { Tabs(gr, x, { L"Configs", L"Resolution" }, g.page == P_RES, [](int i) { SetPage(i ? P_RES : P_GAMES); }); }

// A holosight's ring and dot, in the menu when Rust isn't installed.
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
        const uint64_t id = Id(L"logo");
        const float hot = Hot(id, r);
        MeterLook look;
        for (float& b : look.blades) b = hot;
        for (float& l : look.lights) l = std::max(l, hot);
        DrawMeter(gr, 50, 13, 22, look);
        AddHit(id, r, [] { PlayIntro(); StartPage(false); ShowEdits(); Redraw(); }).focus = false;
    }
    const gp::RectF rail(12, 46, 76, kH - 60);
    FillRound(gr, rail, 16, pal::card);
    if (g.theme.light) StrokeRound(gr, gp::RectF(rail.X + 0.5f, rail.Y + 0.5f, rail.Width - 1, rail.Height - 1), 15.5f, pal::cardLine);

    constexpr float itemH = 58;
    const int count = (int)std::size(kNav);
    auto rowY = [&](int i) { return i == count - 1 ? rail.GetBottom() - itemH - 2 : rail.Y + 6 + i * itemH; };
    int open = 0;
    for (int i = 0; i < count; ++i) if (kNav[i].first == g.page || kNav[i].second == g.page) open = i;
    Selected(gr, gp::RectF(rail.X + 6, Animate(MixId(g.scope, 7), rowY(open), 200, &rail), rail.Width - 12, itemH - 4), 10);       // glides to the open page
    for (int i = 0; i < count; ++i) {
        const gp::RectF r(rail.X + 6, rowY(i), rail.Width - 12, itemH - 4);
        const uint64_t id = Id(kNav[i].name);
        const float h = Hot(id, r), s = Lit(id, open == i, r);
        if (h * (1 - s) > 0.01f) FillRound(gr, r, 10, WithAlpha(pal::itemHot, (int)(255 * h * (1 - s))));
        const gp::Color c = Lerp(Lerp(pal::muted, pal::text, h), pal::text, s), ic = Lerp(c, pal::accentText, s);
        const float cx = r.X + r.Width / 2, cy = r.Y + 19;
        if (kNav[i].icon) Text(gr, kNav[i].icon, g.fIcon.get(), ic, gp::RectF(cx - 20, cy - 14, 40, 28), 1);
        else if (gp::Bitmap* logo = kNav[i].first == P_RUST ? RustLogo() : nullptr) gr.DrawImage(logo, cx - 11, cy - 11, 22.0f, 22.0f);
        else if (kNav[i].first == P_RUST) HoloIcon(gr, cx, cy, ic);
        else CrosshairIcon(gr, cx, cy, ic);
        Text(gr, kNav[i].name, g.fSmall.get(), c, gp::RectF(r.X - 4, r.Y + 32, r.Width + 8, 18), 1);
        AddHit(id, r, [i, open] { if (i != open) SetPage(kNav[i].first); });
    }
    gr.SetTransform(g.base.get());
}

void DrawWindowButtons(gp::Graphics& gr) {
    for (int i = 0; i < 2; ++i) {
        const gp::RectF r(kW - 92 + i * 46, -kTop, 46, 34);
        const uint64_t id = Id(i ? L"close" : L"minimize");
        const float h = Hot(id, r);
        gp::SolidBrush b(WithAlpha(i ? gp::Color(255, 216, 44, 60) : pal::over, (int)(255 * h)));
        gr.FillRectangle(&b, r);
        const gp::Color rest = OverlayOpen() ? gp::Color(255, 190, 190, 190) : pal::muted;      // it is dark behind them then
        gp::Pen p(Lerp(rest, i || OverlayOpen() ? gp::Color(255, 255, 255, 255) : pal::text, h), 1.2f);
        const float cx = r.X + 23, cy = r.Y + 17;
        if (i) { gr.DrawLine(&p, cx - 4.5f, cy - 4.5f, cx + 4.5f, cy + 4.5f); gr.DrawLine(&p, cx - 4.5f, cy + 4.5f, cx + 4.5f, cy - 4.5f); }
        else gr.DrawLine(&p, cx - 5, cy, cx + 5, cy);
        AddHit(id, r, [i] { PostMessageW(g.hwnd, i ? WM_CLOSE : WM_SYSCOMMAND, i ? 0 : SC_MINIMIZE, 0); }, nullptr, 6).focus = false;      // Alt+F4 and Win+Down do these
    }
}

// Search, Power's state, minimize and close, in our own title bar.
void DrawCaption(gp::Graphics& gr) {
    {
        const gp::RectF r(kW - 92 - 74 - 38, -kTop + 5, 30, 24);
        const uint64_t id = Id(L"search");
        const float h = Hot(id, r);
        FillRound(gr, r, 6, WithAlpha(pal::over, (int)(255 * h)));
        Text(gr, L"\uE721", g.fIconSm.get(), Lerp(pal::muted, pal::text, h), r, 1);
        AddHit(id, r, [] { OpenSearch(); }, L"Search pages, switches and profiles. Ctrl+K", 6);
    }
    {
        const gp::RectF r(kW - 92 - 74, -kTop + 5, 62, 24);
        const uint64_t id = Id(L"power");
        const float h = Hot(id, r), lit = Lit(id, g.cfg.enabled, r);
        FillRound(gr, r, 12, Lerp(pal::card, pal::over, h));
        if (g.theme.light) StrokeRound(gr, r, 12, pal::cardLine);
        Dot(gr, r.X + 16, r.Y + 12, 3.5f, Lerp(pal::faint, pal::on, lit));
        Text(gr, g.cfg.enabled ? L"On" : L"Off", g.fSmall.get(), Lerp(pal::muted, pal::text, lit), gp::RectF(r.X + 23, r.Y, 36, r.Height));
        AddHit(id, r, [] { ToggleEnabled(); }, L"Power: turns your colors, crosshair and game configs on or off.", 12);
    }
    DrawWindowButtons(gr);
}

// The line under the page stays empty until something happened: work that is running, its result or a problem.
void Footer(gp::Graphics& gr, const std::wstring& pageProblem = {}) {
    const std::wstring& problem = g.saveError.empty() ? pageProblem : g.saveError;
    const bool busy = !g.job.empty(), warn = !busy && (!problem.empty() || g.jobResult.empty() || g.jobResult == g.jobProblem);
    const std::wstring& s = busy ? g.job : !problem.empty() ? problem : !g.jobResult.empty() ? g.jobResult : g.message;
    if (s.empty()) return;
    BeginBlock(gr, gp::RectF(kSide + 4, kH - 44, kW - kSide - 8, 28));
    Dot(gr, kX0 + 6, kH - 30, 3.5f, busy ? pal::accentA : warn ? pal::warn : pal::on);
    Text(gr, s, g.fSmall.get(), warn ? pal::warn : pal::soft, gp::RectF(kX0 + 16, kH - 42, kX1 - kX0 - 16, 24));
}

// The switch at the top right of a page.
void TopSwitch(gp::Graphics& gr, const wchar_t* label, bool on, std::function<void()> click, const wchar_t* tip = nullptr, float right = kX1) {
    const float w = TextWidth(gr, label, g.fBody.get()) + 20 + kSwitchW;
    const gp::RectF r(right - w - 8, 25, w + 8, kControl);
    const uint64_t id = Id(label);
    Text(gr, label, g.fBody.get(), Lerp(pal::soft, pal::text, Hot(id, r)), gp::RectF(r.X, r.Y, r.Width - kSwitchW - 8, r.Height), 2);
    DrawToggle(gr, r.GetRight() - kSwitchW, r.Y + 7, on, id);
    AddHit(id, r, std::move(click), tip);
}

// What is going on right now: a dot, a headline and a sentence. room: what a button at the right needs.
void Status(gp::Graphics& gr, const gp::RectF& r, const gp::Color& dotColor, const std::wstring& head, const std::wstring& text, float room = 0) {
    Dot(gr, r.X + kPad + 4, r.Y + 29, 4, dotColor);
    Text(gr, head, g.fCard.get(), pal::text, gp::RectF(r.X + kPad + 14, r.Y + 15, r.Width - 2 * kPad - 14 - room, 28));
    Text(gr, text, g.fSmall.get(), pal::muted, gp::RectF(r.X + kPad - 2, r.Y + 47, r.Width - 2 * kPad + 4 - room, r.Height - 50), 0, true);
}

// ----------------------------------------------------------- tooltips ----
// They appear next to the mouse after a short wait, or under the control the keyboard is on.

void HideTip() {
    KillTimer(g.hwnd, TIMER_TIP);
    if (!g.tip) return;
    g.tip = nullptr;
    RedrawArea(g.tipBox);
}

bool tipAtFocus = false;                                   // for the control the keyboard is on
void WaitForTip(bool focus) { tipAtFocus = focus; SetTimer(g.hwnd, TIMER_TIP, 500, nullptr); }

void PlaceTip(gp::Graphics& gr, const wchar_t* text, float x, float y, float above) {
    constexpr float most = 264;
    const float tw = std::min(most, TextWidth(gr, text, g.fSmall.get()) + 8), w = std::ceil(tw) + 20, h = TextHeight(gr, text, g.fSmall.get(), std::ceil(tw)) + 14;
    x = std::clamp(x, 8.0f, kW - 8 - w);
    if (y + h > kH - 8) y = above - h;
    g.tipBox = { x, y, w, h };
    if (EditsLive()) for (HWND e : { g.name, g.resEdit[0], g.resEdit[1], g.resEdit[2] }) {       // real text boxes would cover it
        RECT rc;
        if (!IsWindowVisible(e) || !GetWindowRect(e, &rc)) continue;
        MapWindowPoints(nullptr, g.hwnd, (POINT*)&rc, 2);
        if (g.tipBox.IntersectsWith(gp::RectF(rc.left / g.sc, rc.top / g.sc - kTop, (rc.right - rc.left) / g.sc, (rc.bottom - rc.top) / g.sc))) g.tipBox.Y = rc.bottom / g.sc - kTop + 10;
    }
    g.tip = text;
}

void ShowTip() {
    KillTimer(g.hwnd, TIMER_TIP);
    if (!UiVisible() || !g.back || g.dragSlider >= 0) return;
    const uint64_t id = tipAtFocus ? g.focusId : g.hotId;
    for (const Hit& h : g.hits) if (h.id == id && h.tip) {
        POINT p{};
        GetCursorPos(&p);
        ScreenToClient(g.hwnd, &p);
        gp::Graphics gr(g.back);
        gr.ScaleTransform(g.sc, g.sc);
        const float mx = p.x / g.sc, my = p.y / g.sc - kTop;
        if (tipAtFocus) PlaceTip(gr, h.tip, h.r.X, h.r.GetBottom() + 8, h.r.Y - 8);
        else PlaceTip(gr, h.tip, mx + 12, my + 20, my - 8);
        RedrawArea(g.tipBox);
        return;
    }
}

void DrawTip(gp::Graphics& gr) {
    if (!g.tip) return;
    const gp::RectF& r = g.tipBox;
    for (int k = 3; k >= 1; --k) FillRound(gr, gp::RectF(r.X - k, r.Y - k + 2, r.Width + 2 * k, r.Height + 2 * k), 6.0f + k, gp::Color(22, 0, 0, 0));
    FillRound(gr, r, 6, pal::tip);
    if (g.theme.light) StrokeRound(gr, gp::RectF(r.X + 0.5f, r.Y + 0.5f, r.Width - 1, r.Height - 1), 5.5f, pal::cardLine);
    Text(gr, g.tip, g.fSmall.get(), pal::text, gp::RectF(r.X + 10, r.Y + 7, r.Width - 19, r.Height - 6), 0, true);
}

// --------------------------------------------------------------- HOME ----

constexpr float kPowerX = (kX0 + kX1) / 2, kPowerY = 244, kPowerR = 88, kPowerReach = 146;     // reach: how far its glow goes

float AnimElapsed() { return g.animStart ? (float)(GetTickCount64() - g.animStart) : 1e9f; }

float PowerLevel() {
    const float e = AnimElapsed();
    if (!g.motion) return g.cfg.enabled ? 1.0f : 0.0f;
    if (g.animOn) return g.cfg.enabled ? EaseInOut(e / 700.0f) : 0.0f;
    return g.cfg.enabled ? 1.0f : 1 - EaseOut(e / 420.0f);
}

bool AnimRunning() { return g.motion && g.page == P_HOME && AnimElapsed() < 900.0f; }

bool BreathingWanted() {
    return g.motion && g.page == P_HOME && g.cfg.enabled && UiVisible() && !OverlayOpen() && !g.tip && GetForegroundWindow() == g.hwnd;
}

bool FramesWanted() { return (g.animating || AnimRunning() || Transitioning() || IntroRunning()) && UiVisible(); }

// The message loop draws frames as fast as the screen shows them; the timer takes over inside menus and message boxes.
// Neither runs while the window is hidden or minimized.
void EnsureAnimTimer() {
    if (!g.hwnd) return;
    const UINT ms = FramesWanted() ? 15 : BreathingWanted() ? 33 : 0;
    if (ms == g.animTimer) return;
    g.animTimer = ms;
    if (ms) SetTimer(g.hwnd, TIMER_ANIM, ms, nullptr);
    else KillTimer(g.hwnd, TIMER_ANIM);
}

void FocusRing(gp::Graphics& gr, const gp::RectF& r, float rad) {
    StrokeRound(gr, gp::RectF(r.X - 2.5f, r.Y - 2.5f, r.Width + 5, r.Height + 5), rad + 2.5f, pal::text, 2);
}

void DrawPower(gp::Graphics& gr, float cx, float cy, float R) {
    const gp::RectF area(cx - R, cy - R, 2 * R, 2 * R);
    if (!g.powerOnly) g.powerId = Id(L"big power");
    if (!g.hidePower) {
        const float p = PowerLevel(), now = (float)std::fmod(NowMs(), 360000.0), h = Hot(g.powerId, area);
        const float breathe = g.cfg.enabled && g.motion ? 0.5f + 0.5f * std::sin(now / 1000.0f * 1.8f) : 0.0f;
        if (p > 0.01f) {                                     // a soft glow, fading outwards like light does
            constexpr int n = 8;
            const float out = R + 48 + breathe * 5;
            gp::Color colors[n + 1];
            gp::REAL at[n + 1];
            for (int k = 0; k < n; ++k) {
                const float u = k / (n - 1.0f);              // 0 = outer edge, 1 = at the ring
                colors[k] = WithAlpha(pal::accentA, (int)(p * 78 * u * u * (0.65f + 0.35f * breathe)));
                at[k] = u * (1 - (R - 4) / out);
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
        if (g.animOn && g.cfg.enabled && AnimRunning()) {    // one calm wave when it turns on
            const float u = Clamp01(AnimElapsed() / 900.0f), rr = R + EaseOut(u) * 52;
            gp::Pen wave(WithAlpha(pal::accentA, (int)((1 - u) * (1 - u) * 150)), 2.0f);
            gr.DrawEllipse(&wave, cx - rr, cy - rr, 2 * rr, 2 * rr);
        }
        Dot(gr, cx, cy, R, Lerp(Lerp(pal::card, pal::over, h), pal::accentA, 0.10f * p));
        const float rr = R - 3;
        gp::Pen track(Lerp(pal::track, pal::tick, h), 6.0f);
        gr.DrawEllipse(&track, cx - rr, cy - rr, 2 * rr, 2 * rr);
        if (p > 0.002f) {
            gp::Pen arc(pal::accentA, 6.0f);
            if (p >= 0.999f) gr.DrawEllipse(&arc, cx - rr, cy - rr, 2 * rr, 2 * rr);
            else {
                arc.SetStartCap(gp::LineCapRound);
                arc.SetEndCap(gp::LineCapRound);
                gr.DrawArc(&arc, cx - rr, cy - rr, 2 * rr, 2 * rr, -90.0f, 360.0f * p);
            }
        }
        Text(gr, L"\uE7E8", g.fIconBig.get(), Lerp(Lerp(pal::muted, pal::soft, h), pal::text, p), gp::RectF(cx - 40, cy - 42, 80, 60), 1);
        Text(gr, g.cfg.enabled ? L"On" : L"Off", g.fSeg.get(), Lerp(pal::muted, pal::text, p), gp::RectF(cx - 60, cy + 24, 120, 22), 1);
    }
    if (g.powerOnly) { if (IsFocus(g.powerId)) FocusRing(gr, area, R); }
    else AddHit(g.powerId, area, [] { ToggleEnabled(); }, nullptr, R);
}

// A part of the strip under Power.
void HomeCell(gp::Graphics& gr, const gp::RectF& r, const wchar_t* icon, const wchar_t* title, const std::wstring& value, int toggle /*-1 none*/, std::function<void()> click) {
    const uint64_t id = Id(title);
    RowHot(gr, r, id);
    if (icon) Text(gr, icon, g.fIcon.get(), pal::muted, gp::RectF(r.X + 8, r.Y, 32, r.Height), 1);
    else CrosshairIcon(gr, r.X + 24, r.Y + r.Height / 2, pal::muted);
    RowText(gr, gp::RectF(r.X + 40, r.Y, r.Width - 40, r.Height), title, value, 60);
    if (toggle >= 0) DrawToggle(gr, r.GetRight() - 12 - kSwitchW, r.Y + (r.Height - kSwitchH) / 2, toggle == 1, id);
    else Text(gr, L"\uE76C", g.fIconSm.get(), Lerp(pal::faint, pal::text, Hot(id, r)), gp::RectF(r.GetRight() - 34, r.Y, 22, r.Height), 1);
    AddHit(id, r, std::move(click));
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
    PageTitle(gr, L"Home", L"");
    BeginBlock(gr, gp::RectF(kPowerX - kPowerReach, kPowerY - kPowerReach, 2 * kPowerReach, 2 * kPowerReach + 80));
    DrawPower(gr, kPowerX, kPowerY, kPowerR);

    const int gi = ActiveGame();
    std::wstring line = L"Press Power to turn everything on.";
    if (g.cfg.enabled) line = L"Everything is on, even with this window closed.";
    if (g.cfg.enabled && gi >= 0 && g.appliedProfile >= 0 && g.appliedProfile != g.cfg.selected)
        line = g.cfg.profiles[(size_t)g.appliedProfile].name + L" is on for " + g.cfg.games[(size_t)gi].exe + L" right now.";
    if (!g.message.empty()) line = g.message;
    Text(gr, line, g.fBody.get(), g.message.empty() ? pal::muted : pal::warn, gp::RectF(kX0, 396, kX1 - kX0, 22), 1);
    const gp::RectF pick(kPowerX - 130, 430, 260, kControl);
    FillRound(gr, pick, 10, pal::card);
    if (g.theme.light) StrokeRound(gr, gp::RectF(pick.X + 0.5f, pick.Y + 0.5f, pick.Width - 1, pick.Height - 1), 9.5f, pal::cardLine);
    Chip(gr, pick, L"profile", Sel().name, [](const gp::RectF& r) { ShowProfilePickMenu(r); }, true, L"The color profile for everything that has no config of its own.");

    const gp::RectF c(kX0, 512, kX1 - kX0, 76);
    CardFrame(gr, c, nullptr);
    const float w = (c.Width - 16) / 3;
    const CrosshairSettings& x = g.cfg.crosshair;
    const DisplayMode cur = Screen().cur;
    auto cell = [&](int i) { return gp::RectF(c.X + 8 + i * w + (i ? 4 : 0), c.Y + 8, w - (i == 1 ? 8 : 4), c.Height - 16); };
    HomeCell(gr, cell(0), nullptr, L"Crosshair", x.enabled ? L"Showing" : L"Hidden", x.enabled, [] { ToggleCrosshair(); });
    HomeCell(gr, cell(1), L"\uE7FC", L"Game configs", std::to_wstring(g.cfg.games.size()) + (g.cfg.games.size() == 1 ? L" game" : L" games"), g.cfg.autoSwitch, [] { ToggleAutoSwitch(); });
    HomeCell(gr, cell(2), L"\uE7F4", L"Resolution", ModeText(cur.w, cur.h) + L", " + std::to_wstring(cur.hz) + L" Hz", -1, [] { SetPage(P_RES); });
    if (!g.saveError.empty()) Footer(gr);                    // other problems are in the line under Power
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

void DrawSliderCard(gp::Graphics& gr, const gp::RectF& r, const wchar_t* title, std::vector<int> fields, int columns = 1, float resetAt = 12) {
    CardFrame(gr, r, title);
    if (std::any_of(fields.begin(), fields.end(), [](int i) { return Sel().s.*kFields[i].member != kFields[i].def; })) {
        const Scope s(title);
        WordButton(gr, r.GetRight() - resetAt, r.Y + 14, L"Reset", [fields] {
            for (int i : fields) Sel().s.*kFields[i].member = kFields[i].def;
            ApplyCurrent();
            Redraw();
            ScheduleSave();
        });
    }
    const float gap = 32, w = (r.Width - 2 * kPad - (columns - 1) * gap) / columns;
    for (int k = 0; k < (int)fields.size(); ++k) {
        const float x = r.X + kPad + k % columns * (w + gap);
        ColorSlider(gr, x, x + w, r.Y + 54 + k / columns * kSliderH, fields[(size_t)k]);
    }
}

void DrawProfilesCard(gp::Graphics& gr, const gp::RectF& r) {
    CardFrame(gr, r, L"Profiles");
    WordButton(gr, r.GetRight() - 12, r.Y + 14, L"New", [] { NewProfile(nullptr); }, true);
    const int n = (int)g.cfg.profiles.size();
    ScrollView list(gr, L"profiles", g.profScroll, n, 5, 42, gp::RectF(r.X + 8, r.Y + 50, r.Width - 16, 210));
    float y = list.y;
    for (int i = list.first; i < list.first + list.count; ++i, y += 42) {
        const gp::RectF row(r.X + 8, y + 1, r.Width - 16 - (n > 5 ? 8 : 0), 40);
        const std::wstring& name = g.cfg.profiles[(size_t)i].name;
        const uint64_t id = Id(L"profile " + name);
        const bool sel = i == g.cfg.selected;
        RowHot(gr, row, id);
        Selected(gr, row, 10, Lit(id, sel, row));
        Text(gr, name, g.fBody.get(), sel ? pal::text : pal::soft, gp::RectF(row.X + 9, row.Y, row.Width - 74, row.Height));
        if (g.cfg.enabled && i == g.appliedProfile) Dot(gr, row.GetRight() - 46, row.Y + row.Height / 2, 3.5f, pal::on);
        if (i < 9) Text(gr, std::to_wstring(i + 1), g.fSmall.get(), pal::faint, gp::RectF(row.GetRight() - 34, row.Y, 24, row.Height), 1);
        AddHit(id, row, [i] { g.overrideProfile = -1; if (i != g.cfg.selected) SelectProfile(i); }, i < 9 ? HotkeyTip(3, L" switch between the first nine, also in games. ", L"Right-click to duplicate or delete.") : L"Right-click to duplicate or delete.")
            .rclick = [i, row] { ShowProfileMenu(i, row); };
    }
}

void DrawColor(gp::Graphics& gr) {
    // The profile's name is a real EDIT control at (kX0, 22).
    BeginBlock(gr, gp::RectF(kSide + 4, 12, kW - kSide - 8, 78), true);
    if (!EditsLive()) Text(gr, Sel().name, g.fTitle.get(), pal::text, gp::RectF(kX0 - 5, 20, 400, 42));
    if (g.cfg.selected != 0) {
        const bool focused = GetFocus() == g.name;
        const float nameW = std::min(TextWidth(gr, Sel().name, g.fTitle.get()), 360.0f);
        const gp::RectF r(kX0 + nameW + 8, 24, 32, 32);
        const uint64_t id = Id(L"name");
        if (focused) FillRound(gr, gp::RectF(kX0, 61, 360, 2), 1, pal::accentA);
        else Text(gr, L"\uE70F", g.fIconSm.get(), Lerp(pal::faint, pal::text, Hot(id, r)), r, 1);
        AddHit(id, r, [] { SetFocus(g.name); SendMessageW(g.name, EM_SETSEL, 0, -1); }, L"Rename this profile.").edit = g.name;
    }
    const bool now = g.cfg.enabled && g.appliedProfile == g.cfg.selected;
    std::wstring sub = L"Power is off, so this isn't showing yet.";
    if (now) sub = L"On now";
    else if (g.cfg.enabled && g.appliedProfile >= 0) sub = L"A game is using " + g.cfg.profiles[(size_t)g.appliedProfile].name + L" right now.";
    if (now) Dot(gr, kX0 + 5, 73, 3.5f, pal::on);
    Text(gr, sub, g.fSmall.get(), pal::muted, gp::RectF(kX0 + (now ? 14 : -2), 63, 560, 20));

    DrawSliderCard(gr, gp::RectF(kLX, 100, kCW, 272), L"Picture", { 8, 9, 0, 1 });
    DrawProfilesCard(gr, gp::RectF(kRX, 100, kCW, 272));
    const gp::RectF f(kX0, 388, kX1 - kX0, g.colorMore ? 224.0f : 56.0f);
    if (g.colorMore) DrawSliderCard(gr, f, L"Fine tuning", { 2, 3, 4, 10, 5, 6, 7 }, 3, 52);
    else CardFrame(gr, f, nullptr);
    const gp::RectF bar = g.colorMore ? gp::RectF(f.GetRight() - 44, f.Y + 12, 32, 32) : gp::RectF(f.X + 4, f.Y + 4, f.Width - 8, 48);      // open: only the arrow, so Reset has room
    const uint64_t id = Id(L"Fine tuning");
    RowHot(gr, bar, id);
    if (!g.colorMore) Text(gr, L"Fine tuning", g.fCard.get(), pal::text, gp::RectF(f.X + kPad - 3, f.Y + 14, 300, 28));
    Text(gr, g.colorMore ? L"\uE70E" : L"\uE70D", g.fIconSm.get(), Lerp(pal::muted, pal::text, Hot(id, bar)), gp::RectF(f.GetRight() - 44, f.Y + 12, 32, 32), 1);
    AddHit(id, bar, [] { g.colorMore = !g.colorMore; Redraw(); }, g.colorMore ? nullptr : L"Gamma, shadows, temperature, hue, and red, green and blue.");    Footer(gr);
}

// ---------------------------------------------------------- CROSSHAIR ----

// A made-up landscape to try things on.
void DrawPreviewScene(gp::Graphics& gr, const gp::RectF& r, float rad = 16) {
    const gp::GraphicsState st = gr.Save();
    gp::GraphicsPath clip;
    RoundPath(clip, r, rad);
    gr.SetClip(&clip, gp::CombineModeIntersect);
    gp::LinearGradientBrush sky(gp::RectF(r.X, r.Y - 1, r.Width, r.Height * 0.6f + 2), gp::Color(255, 74, 96, 128), gp::Color(255, 160, 150, 140), gp::LinearGradientModeVertical);
    gr.FillRectangle(&sky, r.X, r.Y, r.Width, r.Height * 0.6f);
    gp::LinearGradientBrush ground(gp::RectF(r.X, r.Y + r.Height * 0.6f - 2, r.Width, r.Height * 0.4f + 4), gp::Color(255, 92, 80, 64), gp::Color(255, 52, 46, 40), gp::LinearGradientModeVertical);
    gr.FillRectangle(&ground, r.X, r.Y + r.Height * 0.6f - 1, r.Width, r.Height * 0.4f + 1);
    gp::SolidBrush wall(gp::Color(255, 120, 104, 84)), wall2(gp::Color(255, 96, 84, 70)), dark(gp::Color(255, 40, 36, 34));
    gr.FillRectangle(&wall, r.X + r.Width * 0.06f, r.Y + r.Height * 0.32f, r.Width * 0.26f, r.Height * 0.3f);
    gr.FillRectangle(&wall2, r.X + r.Width * 0.66f, r.Y + r.Height * 0.22f, r.Width * 0.3f, r.Height * 0.4f);
    gr.FillRectangle(&dark, r.X + r.Width * 0.74f, r.Y + r.Height * 0.4f, r.Width * 0.07f, r.Height * 0.22f);
    gr.Restore(st);
}

bool CopyText(const std::wstring& s) {
    if (!OpenClipboard(g.hwnd)) return false;
    bool ok = false;
    if (EmptyClipboard()) if (HGLOBAL m = GlobalAlloc(GMEM_MOVEABLE, (s.size() + 1) * sizeof(wchar_t))) {
        if (void* p = GlobalLock(m)) { std::copy_n(s.c_str(), s.size() + 1, static_cast<wchar_t*>(p)); GlobalUnlock(m); ok = SetClipboardData(CF_UNICODETEXT, m) != nullptr; }
        if (!ok) GlobalFree(m);                              // otherwise it belongs to Windows now
    }
    CloseClipboard();
    return ok;
}
std::wstring PasteText() {
    std::wstring s;
    if (!OpenClipboard(g.hwnd)) return s;
    if (HANDLE m = GetClipboardData(CF_UNICODETEXT)) if (const void* p = GlobalLock(m)) {
        const wchar_t* t = static_cast<const wchar_t*>(p);
        s.assign(t, wcsnlen(t, std::min<size_t>(GlobalSize(m) / sizeof(wchar_t), 200)));       // a code is much shorter
        GlobalUnlock(m);
    }
    CloseClipboard();
    return s;
}

void CopyCrosshair() {
    g.jobResult = CopyText(EncodeCrosshair(g.cfg.crosshair)) ? L"Copied. Paste the code in a chat to share your crosshair." : L"Another program is using the clipboard. Try again.";
    Redraw();
}
void PasteCrosshair() {
    CrosshairSettings look;
    if (DecodeCrosshair(PasteText(), look)) {
        ApplyCrosshairLook(g.cfg.crosshair, look);
        g.jobResult = L"The crosshair from the code is yours now.";
        UpdateCrosshair();
        ScheduleSave();
    } else {
        g.jobResult = g.jobProblem = L"No crosshair code found. Copy one first, it starts with RADS1.";
    }
    Redraw();
}

const unsigned kOverlayColors[] = { 0x00FF78, 0x22D3EE, 0xFF3DF0, 0xFF3B3B, 0xFFE600, 0xFFFFFF, 0xFF8A00, 0x8B5CF6 };

void DrawCrosshairPage(gp::Graphics& gr) {
    OverlayTabs(gr, PageTitle(gr, L"Overlay", L"A crosshair on your screen, not in the game."));
    CrosshairSettings& c = g.cfg.crosshair;
    TopSwitch(gr, L"Show crosshair", c.enabled, [] { ToggleCrosshair(); }, HotkeyTip(1, L" does the same, anywhere."));
    auto changed = [] { UpdateCrosshair(); Redraw(); ScheduleSave(); };

    const gp::RectF scene(kLX, 100, kCW, 236);
    BeginBlock(gr, scene);
    DrawPreviewScene(gr, scene);
    DrawCrosshair(gr, std::floor(scene.X + scene.Width / 2), std::floor(scene.Y + scene.Height / 2), c, 2.0f);

    const gp::RectF lc(kLX, scene.GetBottom() + kGap, kCW, 2 * kPad + 2 * kControl + 8);
    CardFrame(gr, lc, nullptr);
    const float pw = (lc.Width - 2 * kPad - 3 * 8) / 4, cw = (lc.Width - 2 * kPad - 8) / 2;
    const std::wstring code = EncodeCrosshair(c);
    for (int i = 0; i < 4; ++i)
        OptionTile(gr, gp::RectF(lc.X + kPad + i * (pw + 8), lc.Y + kPad, pw, kControl), kCrosshairPresets[i].name, L"", code == EncodeCrosshair(kCrosshairPresets[i].look),
                   [i, changed] { ApplyCrosshairLook(g.cfg.crosshair, kCrosshairPresets[i].look); changed(); }, L"A ready-made crosshair. It replaces the one you have.");
    Button(gr, gp::RectF(lc.X + kPad, lc.GetBottom() - kPad - kControl, cw, kControl), L"Copy code", [] { CopyCrosshair(); }, 0, L"\uE8C8", L"Copies your crosshair as a short text to share.");
    Button(gr, gp::RectF(lc.X + kPad + cw + 8, lc.GetBottom() - kPad - kControl, cw, kControl), L"Paste code", [] { PasteCrosshair(); }, 0, L"\uE77F", L"Uses a crosshair code you copied. It replaces the one you have.");

    const gp::RectF oc(kLX, lc.GetBottom() + kGap, kCW, 16 + 2 * kRow);
    CardFrame(gr, oc, nullptr);
    Row(gr, gp::RectF(oc.X + 8, oc.Y + 8, oc.Width - 16, kRow), L"Only in games", L"The games you added under Games", ROW_SWITCH, c.onlyInGames,
        [changed] { g.cfg.crosshair.onlyInGames = !g.cfg.crosshair.onlyInGames; changed(); });
    Row(gr, gp::RectF(oc.X + 8, oc.Y + 8 + kRow, oc.Width - 16, kRow), L"Hide while aiming", L"While you hold right click", ROW_SWITCH, c.hideOnAim,
        [changed] { g.cfg.crosshair.hideOnAim = !g.cfg.crosshair.hideOnAim; changed(); });

    const bool arms = c.style == 0 || c.style == 1 || c.style == 4;
    const int extra = g.crossMore ? (c.style == 1 ? 3 : 2) : 0;                        // options under More
    const int basic = arms ? 3 : c.style == 3 ? 2 : 1;
    const gp::RectF sc(kRX, 100, kCW, 148 + basic * kSliderH + 8 + kRow + (extra ? extra * kSliderH + 8 : 0) + 4);
    CardFrame(gr, sc, nullptr);
    static const wchar_t* styleNames[] = { L"Cross", L"Cross, dot", L"Dot", L"Circle", L"T" };
    const float tw = (sc.Width - 2 * kPad - 4 * 8) / 5;
    for (int s = 0; s < 5; ++s) {
        CrosshairSettings mini = c;
        mini.style = s;
        mini.length = 6; mini.gap = 3; mini.thickness = 2; mini.dot = 3; mini.circle = 8; mini.outline = 1; mini.opacity = 100;
        OptionTile(gr, gp::RectF(sc.X + kPad + s * (tw + 8), sc.Y + kPad, tw, 70), styleNames[s], L"", c.style == s, [s, changed] { g.cfg.crosshair.style = s; changed(); }, nullptr,
                   [&](const gp::RectF& t) { DrawCrosshair(gr, t.X + t.Width / 2, t.Y + 26, mini, 1.0f); });
    }
    Swatches(gr, sc.X + kPad, sc.Y + 106, 43, kOverlayColors, 8, c.color, [changed](unsigned v) { g.cfg.crosshair.color = v; changed(); });

    const float x0 = sc.X + kPad, x1 = sc.GetRight() - kPad;
    float y = sc.Y + 148;
    auto slide = [&](const wchar_t* name, int& v, int mn, int mx, int def, const wchar_t* unit, const wchar_t* tip) { Slider(gr, x0, x1, y, name, &v, mn, mx, def, std::to_wstring(v) + unit, 1, tip); y += kSliderH; };
    if (arms) {
        slide(L"Length", c.length, 1, 40, 8, L" px", L"How long each arm is.");
        slide(L"Gap", c.gap, 0, 20, 4, L" px", L"The space in the middle.");
    }
    if (c.style == 3) slide(L"Circle size", c.circle, 3, 40, 10, L" px", L"How big the circle is.");
    if (arms || c.style == 3) slide(L"Thickness", c.thickness, 1, 10, 2, L" px", L"How thick the lines are.");
    if (c.style == 2) slide(L"Dot size", c.dot, 1, 10, 2, L" px", L"How big the dot in the middle is.");
    y += 4;
    MoreRow(gr, gp::RectF(sc.X + 8, y, sc.Width - 16, kRow), L"Outline and opacity", g.crossMore);
    y += kRow + 4;
    if (g.crossMore) {
        if (c.style == 1) slide(L"Dot size", c.dot, 1, 10, 2, L" px", L"How big the dot in the middle is.");
        slide(L"Outline", c.outline, 0, 3, 1, L" px", L"A black edge, so you also see it on bright backgrounds.");
        slide(L"Opacity", c.opacity, 10, 100, 100, L"%", L"Lower lets more of the game show through.");
    }
    Footer(gr, c.enabled && !g.cfg.enabled ? L"Power is off, so the crosshair is hidden." : L"");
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

void RemoveGame(const std::wstring& exe) {
    Ask(L"Remove " + exe + L"?", L"Only its settings here are removed, not the game.", L"Remove", [exe] {
        const int i = FindGame(g.cfg, exe);
        if (i < 0) return;
        g.cfg.games.erase(g.cfg.games.begin() + i);
        Sync();
        Redraw();
        ScheduleSave();
    }, true);
}

void DrawGames(gp::Graphics& gr) {
    GameTabs(gr, PageTitle(gr, L"Games", L"Settings that switch on by themselves in a game."));
    const gp::RectF add(kX1 - 126, 25, 126, kControl);
    TopSwitch(gr, L"Auto-switch", g.cfg.autoSwitch, [] { ToggleAutoSwitch(); }, L"Off pauses every game's settings.", add.X - 16);
    Button(gr, add, L"Add game", [add] { ShowAddGameMenu(add); }, 1, L"\uE710");

    const int n = (int)g.cfg.games.size(), visible = 8;
    if (n == 0) {
        const gp::RectF e(kX0, 100, kX1 - kX0, 172);
        CardFrame(gr, e, nullptr);
        Text(gr, L"\uE7FC", g.fIconBig.get(), pal::faint, gp::RectF(e.X, e.Y + 24, e.Width, 52), 1);
        Text(gr, L"No games yet", g.fCard.get(), pal::text, gp::RectF(e.X, e.Y + 86, e.Width, 28), 1);
        Text(gr, L"Press Add game and pick its .exe.", g.fBody.get(), pal::muted, gp::RectF(e.X, e.Y + 116, e.Width, 22), 1);
        Footer(gr);
        return;
    }
    const gp::RectF c(kX0, 100, kX1 - kX0, 40 + std::min(n, visible) * kRow + 8);
    CardFrame(gr, c, nullptr);
    const float colProfile = 282, colCross = 458, colRes = 562;
    const struct { float x; const wchar_t* name; } heads[] = { { 9 + 8, L"Game" }, { colProfile + 8, L"Color profile" }, { colCross + 8, L"Crosshair" }, { colRes + 8, L"Resolution" } };
    for (const auto& h : heads) Text(gr, h.name, g.fSection.get(), pal::muted, gp::RectF(c.X + h.x, c.Y + 12, 160, 20));
    ScrollView list(gr, L"games", g.gameScroll, n, visible, kRow, gp::RectF(c.X + 4, c.Y + 40, c.Width - 8, std::min(n, visible) * kRow));
    float y = list.y;
    for (int i = list.first; i < list.first + list.count; ++i, y += kRow) {
        const GameConfig& gc = g.cfg.games[(size_t)i];
        const Scope scope(gc.exe);
        const bool active = g.cfg.enabled && i == ActiveGame();
        const gp::RectF row(c.X + 8, y + 2, c.Width - 16, kRow - 4);
        const uint64_t rowId = Id(L"row");
        const Group group(rowId, row);
        AddHit(rowId, row, nullptr).focus = false;
        Divider(gr, c.X + kPad, c.GetRight() - kPad, y);
        RowHot(gr, row, rowId);
        std::wstring name = gc.exe;
        if (name.size() > 4 && name.ends_with(L".exe")) name.resize(name.size() - 4);
        RowText(gr, row, name, active ? L"Running now" : L"", row.Width - 262);
        if (active) Dot(gr, row.X + 88, row.Y + 33, 3, pal::on);
        const float cy = row.Y + (row.Height - kControl) / 2;
        static const wchar_t* xh[] = { L"Default", L"On", L"Off" };
        Chip(gr, gp::RectF(c.X + colProfile, cy, 168, kControl), L"profile", gc.profile.empty() ? L"Default" : gc.profile, [i](const gp::RectF& r) { ShowGameProfileMenu(i, r); }, true);
        Chip(gr, gp::RectF(c.X + colCross, cy, 96, kControl), L"crosshair", xh[gc.crosshair], [i](const gp::RectF& r) { ShowGameCrosshairMenu(i, r); }, true);
        Chip(gr, gp::RectF(c.X + colRes, cy, 128, kControl), L"resolution", gc.resW ? ModeText(gc.resW, gc.resH) : L"Default", [i](const gp::RectF& r) { ShowGameResolutionMenu(i, r); }, true);
        const gp::RectF del(row.GetRight() - 40, row.Y + (row.Height - 32) / 2, 32, 32);
        const uint64_t id = Id(L"remove");
        const float h = Hot(id, del), show = std::max(Hot(rowId, row), IsFocus(id) ? 1.0f : 0.0f);         // only while the row is used
        FillRound(gr, del, 6, WithAlpha(Lerp(pal::card, pal::danger, 0.22f), (int)(255 * h)));
        Text(gr, L"\uE74D", g.fIconSm.get(), WithAlpha(Lerp(pal::muted, pal::danger, h), (int)(255 * show)), del, 1);
        AddHit(id, del, [exe = gc.exe] { RemoveGame(exe); }, L"Remove", 6);
    }
    list.End();
    Footer(gr);
}

// --------------------------------------------------------- RESOLUTION ----

constexpr float kFieldX = kX0 + 400, kFieldY = 148, kFieldW = 64, kFieldStep = 86;         // the three boxes, see PlaceEdits

// The sizes people actually pick; everything else is in the menu.
std::vector<DisplayMode> ShortList(const std::vector<DisplayMode>& all, const DisplayMode& cur) {
    std::vector<DisplayMode> v;
    auto add = [&](int w, int h) {
        if (v.size() >= 7 || std::any_of(v.begin(), v.end(), [&](const DisplayMode& m) { return m.w == w && m.h == h; })) return;
        for (const DisplayMode& m : all) if (m.w == w && m.h == h) { v.push_back(m); return; }
    };
    if (!all.empty()) add(all[0].w, all[0].h);
    add(cur.w, cur.h);
    if (g.selRes.w) add(g.selRes.w, g.selRes.h);
    static const int usual[][2] = { { 2560, 1440 }, { 1920, 1080 }, { 1600, 900 }, { 1440, 1080 }, { 1280, 960 }, { 1280, 1024 }, { 1024, 768 }, { 1920, 1200 }, { 1680, 1050 }, { 1366, 768 }, { 1280, 720 } };
    for (const auto& u : usual) add(u[0], u[1]);
    std::sort(v.begin(), v.end(), [](const DisplayMode& a, const DisplayMode& b) { return a.w * a.h > b.w * b.h; });
    return v;
}

void ShowSizesMenu(const gp::RectF& anchor) {
    const auto all = Screen().sizes;
    HMENU m = CreatePopupMenu();
    for (size_t i = 0; i < all.size() && i < 60; ++i)
        AppendMenuW(m, MF_STRING | (g.selRes.w == all[i].w && g.selRes.h == all[i].h ? MF_CHECKED : 0), 1 + (UINT)i, ModeText(all[i].w, all[i].h).c_str());
    const int cmd = Popup(m, anchor);
    if (cmd < 1) return;
    g.selRes = all[(size_t)cmd - 1];
    Redraw();
}

void DrawResolution(gp::Graphics& gr) {
    GameTabs(gr, PageTitle(gr, L"Games", L"Your screen's resolution, all the time."));
    const ScreenInfo& screen = Screen();
    const DisplayMode& cur = screen.cur;
    TopSwitch(gr, L"Stretch", g.cfg.stretchRes, [] {
        g.cfg.stretchRes = !g.cfg.stretchRes;
        SetStretch(g.cfg.stretchRes);
        Redraw();
        ScheduleSave();
    }, L"Lower resolutions fill the whole screen. Off lets the driver decide, which may add black bars.");

    const gp::RectF c(kX0, 100, kX1 - kX0, 144);
    CardFrame(gr, c, nullptr);
    static const wchar_t* scaleNames[] = { L"", L"", L", centered", L", stretched", L", keeps its shape", L", custom scaling", L"" };
    Text(gr, L"Now", g.fSection.get(), pal::muted, gp::RectF(c.X + kPad - 2, c.Y + 16, 200, 20));
    Text(gr, ModeText(cur.w, cur.h), g.fBig.get(), pal::text, gp::RectF(c.X + kPad - 5, c.Y + 36, 340, 44));
    Text(gr, std::to_wstring(cur.hz) + L" Hz" + scaleNames[std::clamp(screen.scaling, 0, 6)], g.fBody.get(), pal::muted, gp::RectF(c.X + kPad - 3, c.Y + 78, 160, 22));
    Chip(gr, gp::RectF(c.X + kPad - 8, c.Y + 102, 190, 32), L"display", L"On " + (g.cfg.monitor.empty() ? std::wstring(L"your main display") : ShortDevice(g.cfg.monitor)), [](const gp::RectF& r) { ShowDisplayMenu(r); }, true);

    static const wchar_t* labels[] = { L"Width", L"Height", L"Hz" };
    for (int i = 0; i < 3; ++i) {
        const gp::RectF f(kFieldX + i * kFieldStep, kFieldY, kFieldW, kControl);
        const uint64_t id = Id(labels[i]);
        Text(gr, labels[i], g.fSection.get(), pal::muted, gp::RectF(f.X - 2, c.Y + 16, 80, 20));
        FillRound(gr, f, 10, Lerp(pal::item, pal::over, Hot(id, f)));
        if (GetFocus() == g.resEdit[i]) StrokeRound(gr, gp::RectF(f.X + 0.75f, f.Y + 0.75f, f.Width - 1.5f, f.Height - 1.5f), 9.25f, pal::accentA, 1.5f);
        if (!EditsLive()) Text(gr, WindowText(g.resEdit[i]), g.fBody.get(), pal::text, f, 1);
        if (i < 2) Text(gr, i == 0 ? L"×" : L"@", g.fBody.get(), pal::muted, gp::RectF(f.GetRight(), f.Y, kFieldStep - kFieldW, f.Height), 1);
        AddHit(id, f, [e = g.resEdit[i]] { SetFocus(e); SendMessageW(e, EM_SETSEL, 0, -1); }).edit = g.resEdit[i];
    }
    Button(gr, gp::RectF(c.GetRight() - kPad - 76, kFieldY, 76, kControl), L"Try it", [] { TryCustomResolution(); }, 0, nullptr, L"Your screen goes back by itself after 15 seconds unless you keep it.");
    static const int presets[][2] = { { 1440, 1080 }, { 1280, 960 }, { 1280, 1024 }, { 1024, 768 } };
    float px = kFieldX - 8;
    for (const auto& p : presets) {
        const std::wstring t = std::to_wstring(p[0]) + L"×" + std::to_wstring(p[1]);
        const gp::RectF r(px, c.Y + 98, TextWidth(gr, t, g.fSmall.get()) + 18, 28);
        const uint64_t id = Id(t);
        const float h = Hot(id, r);
        FillRound(gr, r, 6, WithAlpha(pal::over, (int)(255 * h)));
        Text(gr, t, g.fSmall.get(), Lerp(pal::muted, pal::text, h), r, 1);
        AddHit(id, r, [pw = p[0], ph = p[1]] {
            SetWindowTextW(g.resEdit[0], std::to_wstring(pw).c_str());
            SetWindowTextW(g.resEdit[1], std::to_wstring(ph).c_str());
            Redraw();
        }, L"A common stretched size. Press Try it after this.", 6);
        px += r.Width + 2;
    }

    if (g.selRes.w == 0) g.selRes = { cur.w, cur.h, cur.hz };
    const gp::RectF mc(kX0, 260, kX1 - kX0, g.resNotice.empty() ? 246.0f : 302.0f);
    CardFrame(gr, mc, L"Change to");
    const auto sizes = ShortList(screen.sizes, cur);
    const float tw = (mc.Width - 2 * kPad - 3 * 8) / 4;
    auto cell = [&](int i) { return gp::RectF(mc.X + kPad + i % 4 * (tw + 8), mc.Y + 54 + i / 4 * 44, tw, kControl); };
    int i = 0;
    for (const DisplayMode& m : sizes)
        OptionTile(gr, cell(i++), ModeText(m.w, m.h), L"", g.selRes.w == m.w && g.selRes.h == m.h, [m] { g.selRes = m; Redraw(); }, cur.w == m.w && cur.h == m.h ? L"What your screen uses now." : nullptr);
    Button(gr, cell(i), L"All sizes", [r = cell(i)] { ShowSizesMenu(r); }, 0, L"\uE712");

    Text(gr, L"Refresh rate", g.fSection.get(), pal::muted, gp::RectF(mc.X + kPad - 2, mc.Y + 152, 200, 20));
    float x = mc.X + kPad;
    const gp::RectF apply(mc.GetRight() - kPad - 112, mc.Y + 178, 112, kControl);
    for (const auto& m : screen.modes) {
        if (m.w != g.selRes.w || m.h != g.selRes.h) continue;
        const std::wstring t = std::to_wstring(m.hz) + L" Hz";
        const float w = std::ceil(TextWidth(gr, t, g.fSeg.get())) + 26;
        if (x + w > apply.X - 12) break;
        OptionTile(gr, gp::RectF(x, apply.Y, w, kControl), t, L"", g.selRes.hz == m.hz, [hz = m.hz] { g.selRes.hz = hz; Redraw(); });
        x += w + 8;
    }
    Button(gr, apply, L"Apply", [] { TryResolution(g.selRes); }, 1);
    if (!g.resNotice.empty()) Text(gr, g.resNotice, g.fSmall.get(), g.resNoticeBad ? pal::warn : pal::on, gp::RectF(mc.X + kPad - 2, mc.Y + 230, mc.Width - 2 * kPad, 56), 0, true);
    Footer(gr);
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
    Tell(L"Lighting help",
        L"Fans or strips dark?\n"
        L"Tell Rads how many LEDs they have, in the list on the Lights page. Most fans have 8 to 20. Add up fans that are chained. If only a part lights up, go higher.\n\n"
        L"RAM, graphics card or an older motherboard missing?\n"
        L"Windows only lets a driver reach those. Turn on Control my fans once, which installs it, then run Rads as administrator.\n\n"
        L"Flickering, or colors that change back?\n"
        L"Close other lighting programs like iCUE, Armoury Crate, Synapse or SignalRGB. Two can't share the same lights.\n\n"
        L"Something else missing?\n"
        L"Press Rescan. Fans on a plain 12 V header, or with their own remote, can't be controlled from the PC.\n\n"
        L"The lighting engine is OpenRGB 1.1 (openrgb.org), free software under the GPL.");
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
    Tabs(gr, PageTitle(gr, L"Hardware", sub), { L"Lights", L"Fans" }, g.fanTab, [](int i) { g.fanTab = i == 1; });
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

    if (!run || st.fans.empty()) {
        std::wstring head, body;
        gp::Color dot = pal::warn;
        switch (st.state) {
        case FanStatus::Stopping: head = L"Stopping"; body = L"Giving your fans back to automatic."; break;
        case FanStatus::Installing:
            head = L"Setting up"; body = L"Windows asks for permission twice the first time: once to install the PawnIO driver and once to start fan control.";
            break;
        case FanStatus::Starting: head = L"Starting"; body = L"Say Yes when Windows asks. Finding your fans takes a few seconds."; break;
        case FanStatus::Declined: head = L"Fan control needs permission"; body = L"Windows only lets administrators change fan speeds. Turn it on again and choose Yes."; break;
        case FanStatus::NeedsRestart: head = L"Restart your PC to finish"; body = L"The driver is installed and works after a restart."; break;
        case FanStatus::Failed:
            head = L"Fan control stopped";
            body = L"Another fan program or your antivirus may be in the way. Close or allow it, then turn this on again. Your fans are automatic if Rads could still reach them; restarting the PC always resets them.";
            break;
        case FanStatus::Running: head = L"No adjustable fans found"; body = L"Your motherboard may not be supported yet, or the fans are on a hub that runs at one speed."; break;
        default: head = L"Fan control is off"; body = L"Your PC decides the speeds. Turn it on with the switch at the top; Windows asks for permission each time."; dot = pal::faint;
        }
        if (const wchar_t* w = st.Warning()) { body = w; dot = pal::warn; }
        const gp::RectF c(kX0, 100, kX1 - kX0, 92);
        CardFrame(gr, c, nullptr);
        Status(gr, c, dot, head, body);
        if (st.state == FanStatus::Off || st.state == FanStatus::Declined) {
            const gp::RectF w(kX0, 208, kX1 - kX0, 92);
            CardFrame(gr, w, nullptr);
            Status(gr, w, pal::warn, L"Before you turn it on", L"It installs a small system driver, PawnIO. Some anti-cheats object to drivers like this. If a game complains, turn fan control off and remove PawnIO in Windows Settings, Apps.");
        }
        Footer(gr);
        return;
    }

    const int n = (int)st.fans.size(), visible = 6;
    const float rowH = 60;
    const gp::RectF c(kX0, 100, kX1 - kX0, 56 + std::min(n, visible) * rowH + 60);
    CardFrame(gr, c, L"Fans");
    std::wstring temps;
    if (st.cpu > 0) temps = L"CPU " + std::to_wstring(st.cpu) + L" °C";
    if (st.gpu > 0) temps += (temps.empty() ? L"GPU " : L"    GPU ") + std::to_wstring(st.gpu) + L" °C";
    const wchar_t* warning = st.Warning();
    Text(gr, st.hot ? L"Too hot, so fans you set are at 100%    " + temps : warning ? std::wstring(warning) : temps, g.fSmall.get(), st.hot || warning ? pal::warn : pal::muted, gp::RectF(c.X + 90, c.Y + 18, c.Width - 108, 20), 2);

    ScrollView list(gr, L"fans", g.fanScroll, n, visible, rowH, gp::RectF(c.X + 4, c.Y + 52, c.Width - 8, std::min(n, visible) * rowH));
    float y = list.y;
    for (int i = list.first; i < list.first + list.count; ++i, y += rowH) {
        const FanInfo& f = st.fans[(size_t)i];
        FanSetting& s = g.cfg.fans[f.id];
        const Scope scope(f.id);
        if (i) Divider(gr, c.X + kPad, c.GetRight() - kPad, y);
        RowText(gr, gp::RectF(c.X + 8, y, 240, rowH), f.name, f.rpm > 0 ? std::to_wstring(f.rpm) + L" RPM" : f.rpm == 0 ? L"Not spinning" : L"Speed unknown", 12);
        if (s.manual)
            Slider(gr, c.X + 270, c.GetRight() - 170, y + 7, L"Speed", &s.percent, f.min, 100, std::clamp(60, f.min, 100), std::to_wstring(s.percent) + L"%", 3,
                   L"Double-click for 60%. It can't go so low that something overheats.");
        else
            Text(gr, f.percent > 0 ? L"Automatic, now " + std::to_wstring(f.percent) + L"%" : L"Automatic", g.fBody.get(), pal::muted, gp::RectF(c.X + 267, y, 300, rowH));
        const gp::RectF t(c.GetRight() - 142, y + 12, 130, 36);
        const uint64_t id = Id(L"manual");
        Text(gr, L"Manual", g.fSmall.get(), Lerp(pal::muted, pal::text, Hot(id, t)), gp::RectF(t.X, t.Y, 74, t.Height), 2);
        DrawToggle(gr, t.GetRight() - 8 - kSwitchW, t.Y + 7, s.manual, id);
        AddHit(id, t, [fid = f.id] {
            FanSetting& fs = g.cfg.fans[fid];
            fs.manual = !fs.manual;
            g.fanRefused.clear();
            SendFans();
            ScheduleSave();
            Redraw();
        });
    }
    list.End();

    static const struct { const wchar_t* label; int percent; } presets[] = { { L"Automatic", -1 }, { L"Quiet", 40 }, { L"Balanced", 60 }, { L"Full", 100 } };
    const float by = c.GetBottom() - 52;
    Text(gr, L"All fans", g.fBody.get(), pal::muted, gp::RectF(c.X + kPad - 3, by, 200, kControl));
    float x = c.GetRight() - kPad - 4 * 100 - 3 * 8;
    for (const auto& p : presets) {
        Button(gr, gp::RectF(x, by, 100, kControl), p.label, [v = p.percent] { SetAllFans(v); }, 0, nullptr, p.percent < 0 ? L"Your PC decides the speeds." : p.percent == 40 ? L"40%" : p.percent == 60 ? L"60%" : L"100%");
        x += 108;
    }
    const bool card = std::any_of(st.fans.begin(), st.fans.end(), [](const FanInfo& f) { return f.id.rfind(L"/adlx", 0) == 0 || f.id.rfind(L"/gpu", 0) == 0; });
    if (!card) Text(gr, L"Your graphics card's fan is missing because its driver doesn't let programs control it.", g.fSmall.get(), pal::muted, gp::RectF(c.X + kPad - 2, c.GetBottom() + 6, c.Width - 40, 20));
    Footer(gr, g.fanRefused.empty() ? L"" : g.fanRefused + L" didn't accept a speed, so it is automatic again.");
}

void DrawRgb(gp::Graphics& gr) {
    HardwareTitle(gr, L"One look for all your lights.");
    RgbSettings& c = g.cfg.rgb;
    TopSwitch(gr, L"Control my lights", c.enabled, [] { g.cfg.rgb.enabled = !g.cfg.rgb.enabled; RgbChanged(); PollRgb(); }, L"Turning this or Power off switches the lights off.");

    const gp::RectF ec(kLX, 100, kCW, 124 + (c.effect < 2 ? 48 : 0) + kSliderH * (c.effect ? 2 : 1));
    CardFrame(gr, ec, nullptr);
    static const wchar_t* names[] = { L"Solid", L"Breathing", L"Color cycle", L"Rainbow" };
    const gp::Color col = Solid(c.color);
    const float tw = (ec.Width - 2 * kPad - 3 * 8) / 4;
    for (int e = 0; e < 4; ++e)
        OptionTile(gr, gp::RectF(ec.X + kPad + e * (tw + 8), ec.Y + kPad, tw, 76), names[e], L"", c.effect == e, [e] { g.cfg.rgb.effect = e; RgbChanged(); },
                   L"Your motherboard, RAM and graphics card use their own version of it, so they can look a little different.", [&](const gp::RectF& t) {
            for (int k = 0; k < 5; ++k)
                Dot(gr, t.X + t.Width / 2 - 24 + k * 12, t.Y + 28, 4.5f, e == 0 ? col : e == 1 ? Lerp(pal::item, col, 1 - std::abs(k - 2) * 0.36f) : e == 2 ? Hsv(190 + k * 32.0f, 0.65f, 1.0f) : Hsv(k * 60.0f, 0.75f, 1.0f));
        });
    float y = ec.Y + 112;
    if (c.effect < 2) {
        static const unsigned swatches[] = { 0x8B5CF6, 0x22D3EE, 0x00FF40, 0xFFD000, 0xFF6000, 0xFF0000, 0xFF20C0, 0xFFFFFF };
        Swatches(gr, ec.X + kPad, y, 37.5f, swatches, 8, c.color, [](unsigned v) { g.cfg.rgb.color = v; RgbChanged(); }, [] { PickRgbColor(); });
        y += 48;
    }
    Slider(gr, ec.X + kPad, ec.GetRight() - kPad, y, L"Brightness", &c.brightness, 0, 100, 100, std::to_wstring(c.brightness) + L"%", 2, L"How bright the lights are.");
    if (c.effect) Slider(gr, ec.X + kPad, ec.GetRight() - kPad, y + kSliderH, L"Speed", &c.speed, 0, 100, 50, std::to_wstring(c.speed) + L"%", 2, L"How fast the effect runs.");

    const bool conn = g.rgbStatus.connected;
    const RgbEngine::State engine = g.rgbEngine.Poll();
    const bool gaveUp = !conn && c.enabled && !g.rgbForeign && engine == RgbEngine::Failed && g.rgbStarts >= 3;
    const int n = (int)g.rgbStatus.devices.size();
    std::wstring head, body;
    if (conn) {
        head = std::to_wstring(n) + (n == 1 ? L" device" : L" devices");
        body = !n ? L"No supported lights found yet. Close other lighting programs, then press Rescan." : g.cfg.enabled || !c.enabled ? L"Connected." : L"Turn Power on to light them up.";
    } else if (!c.enabled) { head = L"Off"; body = L"Turn it on with the switch at the top. Everything it needs is built in."; }
    else if (g.rgbForeign) { head = L"OpenRGB is already open"; body = L"Close it and Rads takes over, or press Start Server on its SDK Server tab to share it."; }
    else if (gaveUp) { head = L"The lighting engine couldn't start"; body = L"Your antivirus may have blocked it. Allow it there, then try again."; }
    else { head = L"Finding your lights"; body = L"This takes a few seconds, a little longer the first time."; }
    if (conn && !g.rgbConflict.empty()) body = g.rgbConflict + L" is also running and can fight over the lights. Close it if they flicker or change back.";

    const bool scan = conn && engine == RgbEngine::Running;
    const gp::RectF cc(kRX, 100, kCW, scan || gaveUp ? 140.0f : 96.0f);
    CardFrame(gr, cc, nullptr);
    Status(gr, cc, conn ? (g.rgbConflict.empty() ? pal::on : pal::warn) : c.enabled ? pal::warn : pal::faint, head, body);
    WordButton(gr, cc.GetRight() - 12, cc.Y + 14, L"Help", [] { ShowRgbHelp(); });
    if (scan) Button(gr, gp::RectF(cc.X + kPad, cc.GetBottom() - 52, 96, kControl), L"Rescan", [] { RestartRgbEngine(); });
    else if (gaveUp) Button(gr, gp::RectF(cc.X + kPad, cc.GetBottom() - 52, 96, kControl), L"Try again", [] { RestartRgbEngine(); }, 1);

    std::vector<std::pair<int, int>> rows;                   // device, header (-1 = the device itself)
    for (int i = 0; conn && i < n; ++i) {
        rows.push_back({ i, -1 });
        for (int k = 0; k < (int)g.rgbStatus.devices[(size_t)i].headers.size(); ++k) rows.push_back({ i, k });
    }
    const int rn = (int)rows.size(), visible = std::min(rn, 6);
    if (rn) {
        const gp::RectF dc(kRX, cc.GetBottom() + kGap, kCW, 16 + visible * kRow);
        CardFrame(gr, dc, nullptr);
        ScrollView list(gr, L"devices", g.rgbScroll, rn, visible, kRow, gp::RectF(dc.X + 4, dc.Y + 8, dc.Width - 8, visible * kRow));
        float ry = list.y;
        for (int i = list.first; i < list.first + list.count; ++i, ry += kRow) {
            const RgbDeviceInfo& d = g.rgbStatus.devices[(size_t)rows[(size_t)i].first];
            const gp::RectF row(dc.X + 8, ry, dc.Width - 16, kRow);
            const Scope scope(d.name);
            if (rows[(size_t)i].second >= 0) {
                const RgbHeaderInfo h = d.headers[(size_t)rows[(size_t)i].second];
                RowText(gr, gp::RectF(row.X + 16, row.Y, row.Width - 16, row.Height), h.name, h.leds ? L"" : L"Set its LEDs to light it", 130);
                Chip(gr, gp::RectF(row.GetRight() - 116, row.Y + 8, 108, kControl), h.name, h.leds ? std::to_wstring(h.leds) + L" LEDs" : L"Not set", [dev = d.name, h](const gp::RectF& r) { ShowHeaderMenu(dev, h, r); });
                continue;
            }
            const bool on = std::find(c.skip.begin(), c.skip.end(), d.name) == c.skip.end();
            Row(gr, row, d.name, std::to_wstring(d.leds) + (d.leds == 1 ? L" light" : L" lights"), ROW_SWITCH, on, [name = d.name] {
                auto& skip = g.cfg.rgb.skip;
                auto it = std::find(skip.begin(), skip.end(), name);
                if (it == skip.end()) skip.push_back(name); else skip.erase(it);
                RgbChanged();
            });
        }
    }
    Footer(gr);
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

std::wstring FileSize(unsigned long long bytes) {
    wchar_t size[32];
    StrFormatByteSizeW((LONGLONG)bytes, size, 32);
    return size;
}

void CleanTempFiles() {
    StartJob(L"Looking for old temporary files", [] {
        const TempFiles t = CleanTemp(TempFolder(), false);
        if (!t.files) return std::wstring(L"There are no old temporary files to remove.");
        g.jobNext = [t] {                                    // read by the window after this thread has posted its result
            Ask(L"Delete " + std::to_wstring(t.files) + L" temporary files?", L"This frees up to " + FileSize(t.bytes) + L". Only files in your temp folder whose dates are all more than two days old are removed. Files in use stay.\n\nThey don't go to the Recycle Bin.", L"Delete", [] {
                StartJob(L"Deleting old temporary files", [] { return L"Freed " + FileSize(CleanTemp(TempFolder(), true).bytes) + L"."; });
            }, true);
        };
        return std::wstring();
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
    Tabs(gr, PageTitle(gr, L"Optimize", sub), { L"Speed", L"Look", L"Windhawk" }, g.optTab, [](int i) {
        g.optTab = i;
        g.jobResult.clear();
        RefreshOptimize();
    });
}

void TweakRow(gp::Graphics& gr, const gp::RectF& row, const TweakInfo& t) {
    const std::wstring tid = t.id, name = t.title;
    Row(gr, row, name, t.desc, ROW_SWITCH, t.on, [tid, name, on = t.on, was = t.wasOn] {
        SwitchTweaks({ tid }, !on, L"Changing " + name, name + (!on ? L" is on." : was ? L" is off. It was on before Rads; Undo turns it back on." : L" is off. Your previous setting is back."));
    }, t.tip);
    if (t.after != TA_NOTHING) {
        const float x = row.X + 9 + TextWidth(gr, name, g.fBody.get()) + 12;
        Text(gr, t.after == TA_RESTART ? L"after a restart" : L"after signing in again", g.fSmall.get(), pal::faint, gp::RectF(x, row.Y + (row.Height - 37) / 2 + 1, row.GetRight() - (t.admin ? 84 : 62) - x, 20));
    }
    if (t.admin) Text(gr, L"\uEA18", g.fIconSm.get(), pal::faint, gp::RectF(row.GetRight() - 82, row.Y, 22, row.Height), 1);      // a shield: asks for permission
}

// Two columns of tweaks. Returns how high they are.
float TweakGrid(gp::Graphics& gr, const gp::RectF& c, float y, bool (*want)(const TweakInfo&)) {
    int i = 0;
    const float w = (c.Width - 24) / 2;
    for (const TweakInfo& t : g.tweaks) if (want(t)) { TweakRow(gr, gp::RectF(c.X + 8 + (i % 2) * (w + 8), y + i / 2 * kRow, w, kRow), t); ++i; }
    return (i + 1) / 2 * kRow;
}
int CountTweaks(bool (*want)(const TweakInfo&)) { return (int)std::count_if(g.tweaks.begin(), g.tweaks.end(), want); }

bool TweakFirst(const TweakInfo& t) { return (t.group == TG_SPEED || t.group == TG_PRIVACY) && t.recommended; }
bool TweakRest(const TweakInfo& t) { return (t.group == TG_SPEED || t.group == TG_PRIVACY) && !t.recommended; }

void UseRecommended() {
    std::vector<std::wstring> ids;
    std::wstring names;
    for (const TweakInfo& t : g.tweaks) if (t.recommended && !t.on) { ids.push_back(t.id); names += (names.empty() ? L"" : L"\n") + std::wstring(t.title); }
    if (ids.empty()) { g.jobResult = L"They are all on already."; Redraw(); return; }
    Ask(L"Turn these on?", names + L"\n\nYou can switch each one off again at any time.", L"Turn on", [ids] { SwitchTweaks(ids, true, L"Turning on the recommended tweaks", L"The recommended tweaks are on."); });
}

void UndoAllTweaks() {
    Ask(L"Undo everything?", L"This puts back every Windows setting Rads changed, under Speed and Look.", L"Undo", [hwnd = g.hwnd] {
        StartJob(L"Putting your settings back", [hwnd] { return TweakResult(UndoTweaks(hwnd), L"Your previous settings are back. Anything changed outside Rads was left alone."); });
    });
}

void DrawPerformance(gp::Graphics& gr) {
    OptimizeTitle(gr, L"Turning one off puts your old setting back.");
    const int first = CountTweaks(TweakFirst), rest = CountTweaks(TweakRest), changed = CountChanged(g.tweaks);
    const gp::RectF c(kX0, 100, kX1 - kX0, 52 + (first + 1) / 2 * kRow + 6);
    CardFrame(gr, c, L"Recommended");
    const bool all = CountTweaks([](const TweakInfo& t) { return t.recommended && !t.on; }) == 0;
    if (!all) Button(gr, gp::RectF(c.GetRight() - kPad - 116, c.Y + 10, 116, kControl), L"Turn all on", [] { UseRecommended(); }, 1);
    TweakGrid(gr, c, c.Y + 50, TweakFirst);

    const gp::RectF t(kX0, c.GetBottom() + kGap, kX1 - kX0, 60);
    CardFrame(gr, t, nullptr);
    const float w = (t.Width - 2 * kPad - 2 * 12) / 3;
    auto place = [&](int i) { return gp::RectF(t.X + kPad + i * (w + 12), t.Y + 12, w, kControl); };
    if (changed) Button(gr, place(0), L"Undo (" + std::to_wstring(changed) + L")", [] { UndoAllTweaks(); }, 0, L"\uE7A7", L"Puts back every Windows setting Rads changed.");
    else Text(gr, L"Nothing to undo", g.fBody.get(), pal::muted, place(0), 1);
    Button(gr, place(1), L"Restore point", [] { MakeRestorePoint(); }, 0, L"\uE777", L"Lets Windows go back if anything goes wrong. It asks for permission and can take a minute.");
    Button(gr, place(2), L"Clean temp files", [] { CleanTempFiles(); }, 0, L"\uE74D", L"Looks for old temporary files and asks before it deletes them.");

    if (rest) {
        const gp::RectF m(kX0, t.GetBottom() + kGap, kX1 - kX0, 4 + kRow + (g.optMore ? (rest + 1) / 2 * kRow : 0) + 4);
        CardFrame(gr, m, nullptr);
        MoreRow(gr, gp::RectF(m.X + 8, m.Y + 4, m.Width - 16, kRow), L"These have a downside, so read their tips first", g.optMore);
        if (g.optMore) TweakGrid(gr, m, m.Y + 4 + kRow, TweakRest);
    }
    Footer(gr);
}

void DrawCustomize(gp::Graphics& gr) {
    OptimizeTitle(gr, L"Change how Windows looks.");
    auto card = [&](float x, float y, const wchar_t* title, TweakGroup group) {
        const int n = (int)std::count_if(g.tweaks.begin(), g.tweaks.end(), [&](const TweakInfo& t) { return t.group == group; });
        const gp::RectF c(x, y, kCW, 52 + n * kRow + 8);
        CardFrame(gr, c, title);
        float ry = c.Y + 52;
        for (const TweakInfo& t : g.tweaks) if (t.group == group) { TweakRow(gr, gp::RectF(c.X + 8, ry, c.Width - 16, kRow), t); ry += kRow; }
        return c.GetBottom();
    };
    card(kLX, 100, L"Taskbar and Start", TG_TASKBAR);
    const float y = card(kRX, 100, L"Windows", TG_WINDOWS) + kGap;
    const gp::RectF c(kRX, y, kCW, 148);
    CardFrame(gr, c, nullptr);
    Status(gr, c, pal::faint, L"Not showing yet?", L"Some changes need Explorer to restart. Your taskbar disappears for a moment and open folders close.");
    Button(gr, gp::RectF(c.X + kPad, c.GetBottom() - 52, 146, kControl), L"Restart Explorer", [] {
        StartJob(L"Restarting Explorer", [] { return std::wstring(RestartExplorer() ? L"Explorer was restarted." : L"Explorer could not be restarted."); });
    });
    Footer(gr);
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
    static const struct { const wchar_t *title, *text; } steps[] = {
        { L"Get Windhawk", L"A free, separate program. Download it from windhawk.net and run it." },
        { L"Pick a mod", L"Start with one below, or look through all of them." },
        { L"Install it in Windhawk", L"Open the mod there, press Install, then change it under Settings. Disable or Remove undoes it." },
    };
    const gp::RectF c(kX0, 100, kX1 - kX0, 16 + 3 * 60);
    CardFrame(gr, c, nullptr);
    for (int i = 0; i < 3; ++i) {
        const float y = c.Y + 8 + i * 60;
        const bool done = have && i == 0;
        if (i) Divider(gr, c.X + kPad, c.GetRight() - kPad, y);
        Dot(gr, c.X + kPad + 14, y + 30, 14, done ? pal::sel : pal::item);
        Text(gr, done ? L"\uE73E" : std::to_wstring(i + 1), done ? g.fIconSm.get() : g.fSeg.get(), done ? pal::accentText : pal::soft, gp::RectF(c.X + kPad, y + 16, 28, 28), 1);
        RowText(gr, gp::RectF(c.X + 56, y, c.Width - 56, 60), done ? L"Windhawk is installed" : steps[i].title, done ? L"You can also open it from the Start menu." : steps[i].text, i == 2 && !have ? 12.0f : 170.0f);
        const gp::RectF b(c.GetRight() - kPad - 136, y + 12, 136, kControl);
        if (i == 0 && !have) Button(gr, b, L"Get Windhawk", [] { OpenLink(L"https://windhawk.net"); }, 1);
        if (i == 1) Button(gr, b, L"All mods", [] { OpenLink(L"https://windhawk.net/mods"); });
        if (i == 2 && have) Button(gr, b, L"Open Windhawk", [] { OpenLink(g.windhawkExe); }, 1);
    }

    const float top = c.GetBottom() + kGap;
    const gp::RectF m(kLX, top, kCW, 52 + 4 * 44 + 10);
    CardFrame(gr, m, L"Good first mods");
    static const struct { const wchar_t *id, *name, *tip; } first[] = {
        { L"windows-11-taskbar-styler", L"Taskbar themes", L"Windows 11 Taskbar Styler. Opens its page in your browser, with pictures." },
        { L"windows-11-start-menu-styler", L"Start menu themes", L"Windows 11 Start Menu Styler. Opens its page in your browser, with pictures." },
        { L"taskbar-icon-size", L"Bigger or smaller taskbar", L"Taskbar height and icon size. Opens its page in your browser, with pictures." },
        { L"windows-11-notification-center-styler", L"Notification themes", L"Windows 11 Notification Center Styler. Opens its page in your browser, with pictures." },
    };
    float y = m.Y + 50;
    for (const auto& f : first) {
        Row(gr, gp::RectF(m.X + 8, y, m.Width - 16, 44), f.name, L"", ROW_LINK, false, [link = std::wstring(L"https://windhawk.net/mods/") + f.id] { OpenLink(link); }, f.tip);
        y += 44;
    }
    const gp::RectF w(kRX, top, kCW, 122);
    CardFrame(gr, w, nullptr);
    Status(gr, w, pal::warn, L"Before you play", L"Windhawk loads into other programs. It skips known game folders, but some anti-cheats may still object. If a game complains, exit Windhawk first. Its mods are made by the community, not by Rads.");
    Footer(gr);
}

// ----------------------------------------------------------------- RUST ----

void RefreshGfx();
void RustTabs(gp::Graphics& gr, float x) {
    Tabs(gr, x, { L"Holosight", L"Graphics", L"Super zoom" }, g.rustTab, [](int i) { StopHotkeyEdit(); g.rustTab = i; g.jobResult.clear(); if (i == 1) RefreshGfx(); });
}

void HoloChanged() { g.holo.ClearProblem(); UpdateCrosshair(); UpdateHolo(); Redraw(); ScheduleSave(); }
void WarmHolo() { if (g.cfg.holo.enabled && !g.cfg.holo.wholeScreen) HoloRemap::Warm(); }        // so it starts at once in the game
void ToggleHolo() { g.cfg.holo.enabled = !g.cfg.holo.enabled; WarmHolo(); Sync(); HoloChanged(); }

// Would the color remap change this color too?
bool HoloChanges(unsigned rgb) {
    static const float w[4][3] = { { 1, -0.5f, -0.5f }, { -0.5f, 1, -0.5f }, { -1, 0.5f, 0.5f }, { -0.7f, 0.05f, 0.65f } };
    const float* k = w[g.cfg.holo.color];
    return k[0] * ((rgb >> 16) & 255) + k[1] * ((rgb >> 8) & 255) + k[2] * (rgb & 255) > 70;
}

// A holosight against the sky, small enough for a tile.
void HoloPicture(gp::Graphics& gr, const gp::RectF& p, const gp::Color& ink, float thick) {
    gp::LinearGradientBrush back(gp::RectF(p.X, p.Y - 1, p.Width, p.Height + 2), gp::Color(255, 142, 178, 206), gp::Color(255, 104, 112, 84), gp::LinearGradientModeVertical);
    FillRound(gr, p, 6, back);
    const float cx = p.X + p.Width / 2, cy = p.Y + p.Height / 2, r = p.Height * 0.27f;
    const float fw = p.Height * 1.02f, fh = p.Height * 0.80f;
    StrokeRound(gr, gp::RectF(cx - fw / 2, cy - fh / 2, fw, fh), 7, gp::Color(255, 28, 28, 31), 4);
    gp::Pen ring(ink, thick);
    gr.DrawEllipse(&ring, cx - r, cy - r, 2 * r, 2 * r);
    Dot(gr, cx, cy, std::max(1.1f, thick * 0.7f), ink);
}

void DrawRust(gp::Graphics& gr) {
    HoloSettings& h = g.cfg.holo;
    RustTabs(gr, PageTitle(gr, L"Rust", L"Gives your holosight another color."));
    TopSwitch(gr, L"Change the holo", h.enabled, [] { ToggleHolo(); }, L"Paints over the reticle on your screen. Nothing goes into the game.");
    static const struct { const wchar_t* name; unsigned rgb; } reticles[] = { { L"Red", 0xEB2D37 }, { L"Green", 0x3BE25A }, { L"Cyan", 0x35D6DA }, { L"Blue", 0x3C9BF5 } };
    const float sw = (kCW - 2 * kPad - 3 * 8) / 4, th = 92;
    auto tile = [&](const gp::RectF& c, int i, const wchar_t* name, unsigned rgb, bool sel, float thick, std::function<void()> pick) {
        OptionTile(gr, gp::RectF(c.X + kPad + i % 4 * (sw + 8), c.Y + 54 + i / 4 * (th + 8), sw, th), name, L"", sel, std::move(pick), nullptr,
                   [&](const gp::RectF& t) { HoloPicture(gr, gp::RectF(t.X + 6, t.Y + 6, t.Width - 12, t.Height - 36), Solid(rgb), thick); });
    };

    const gp::RectF c(kLX, 100, kCW, 54 + th + kPad);
    CardFrame(gr, c, L"Color you have");
    {
        const Scope s(L"have");
        for (int k = 0; k < 4; ++k) tile(c, k, reticles[k].name, reticles[k].rgb, h.color == k, 2.2f, [k] { g.cfg.holo.color = k; HoloChanged(); });
    }
    const gp::RectF w(kRX, 100, kCW, 54 + 2 * th + 8 + kPad);
    CardFrame(gr, w, L"Color you want");
    {
        const Scope s(L"want");
        const float thick = h.wholeScreen ? 2.2f : std::max(0.8f, 2.2f + h.thick * (h.thick < 0 ? 0.24f : 0.42f));
        for (int k = 0; k < 8; ++k) tile(w, k, kHoloTargets[k].name, kHoloTargets[k].rgb, h.target == k, thick, [k] { g.cfg.holo.target = k; HoloChanged(); });
    }

    const gp::RectF ac(kLX, c.GetBottom() + kGap, kCW, 16 + (h.wholeScreen ? 1 : 2) * kSliderH + 4);
    CardFrame(gr, ac, nullptr);
    Slider(gr, ac.X + kPad, ac.GetRight() - kPad, ac.Y + 16, L"Strength", &h.strength, 10, 100, 75, std::to_wstring(h.strength) + L"%", 4,
           L"Raise it until none of the old color shows. Lower it if other things near the holo change too.");
    if (!h.wholeScreen)                                      // a color filter can't change shapes
        Slider(gr, ac.X + kPad, ac.GetRight() - kPad, ac.Y + 16 + kSliderH, L"Thickness", &h.thick, -6, 12, 0, h.thick ? (h.thick > 0 ? L"+" : L"\u2212") + std::to_wstring(std::abs(h.thick)) : std::wstring(L"Normal"), 4,
               L"Thinner lines to the left, thicker to the right. Double-click for Rust's own.");
    const gp::RectF oc(kLX, ac.GetBottom() + kGap, kCW, 16 + 2 * kRow);
    CardFrame(gr, oc, nullptr);
    Row(gr, gp::RectF(oc.X + 8, oc.Y + 8, oc.Width - 16, kRow), L"Only while aiming", L"While you hold right click", ROW_SWITCH, h.aimOnly, [] { g.cfg.holo.aimOnly = !g.cfg.holo.aimOnly; HoloChanged(); });
    Row(gr, gp::RectF(oc.X + 8, oc.Y + 8 + kRow, oc.Width - 16, kRow), L"Only the holo", L"Off changes that color everywhere", ROW_SWITCH, !h.wholeScreen, [] { g.cfg.holo.wholeScreen = !g.cfg.holo.wholeScreen; WarmHolo(); HoloChanged(); },
        L"On is best. It needs borderless window and HDR off. Off uses Windows' color filter for the whole screen.");

    const gp::RectF sc(kRX, w.GetBottom() + kGap, kCW, oc.GetBottom() - w.GetBottom() - kGap);
    CardFrame(gr, sc, nullptr);
    const int state = HoloState();
    const bool off = h.enabled && !g.cfg.enabled;
    const bool bad = h.enabled && (h.wholeScreen ? g.holoFailed : state >= HoloRemap::NoCapture);
    const bool clash = h.enabled && ((g.cfg.crosshair.enabled && HoloChanges(g.cfg.crosshair.color)) || (h.wholeScreen && g.cfg.fps.enabled && HoloChanges(g.cfg.fps.color)));
    std::wstring head = L"Off", text = L"Turn it on with the switch at the top, then open Rust and aim with a holosight.";
    if (off) { head = L"Power is off"; text = L"Turn Power on with the button at the top right, then the holo changes too."; }
    else if (bad && h.wholeScreen) { head = L"Not possible on this Windows"; text = L"Windows' color filter isn't available."; }
    else if (state == HoloRemap::Hdr) { head = L"Paused, HDR is on"; text = L"Turn HDR off in Windows' display settings, or switch Only the holo off."; }
    else if (state == HoloRemap::OldWindows) { head = L"Needs a newer Windows"; text = L"Changing only the holo needs Windows 10 version 2004 or newer. Switch Only the holo off to use the whole screen."; }
    else if (state == HoloRemap::Rotated) { head = L"Your screen is turned"; text = L"This needs Landscape in Windows' display settings. Or switch Only the holo off."; }
    else if (bad) { head = L"Waiting for the picture"; text = L"Windows doesn't hand over the game's picture. Set Rust to borderless window, or switch Only the holo off."; }
    else if (h.enabled && h.color == (h.target == 4 ? 0 : h.target == 7 ? 1 : h.target == 6 ? 2 : h.target == 5 ? 3 : -1)) { head = L"Same color twice"; text = L"Your reticle already has the color you want. Pick another one."; }
    else if (clash) { head = L"Your overlay has the same color"; text = std::wstring(h.wholeScreen ? L"Your crosshair or FPS counter" : L"Your crosshair") + L" is as " + (h.color == 1 ? L"green" : h.color == 2 ? L"cyan" : h.color == 3 ? L"blue" : L"red") + L" as the reticle, so it changes in Rust too. Give it another color, like white."; }
    else if (h.enabled) { head = L"On, starts with Rust"; text = std::wstring(L"In Rust, set Holo Sight Colour to ") + reticles[h.color].name + L" under Options, Accessibility. It works only while Rust is in front."; }
    if (h.enabled && !off && !bad && !clash && !h.wholeScreen) if (const HoloRemap::Cost cost = g.holo.Measured(); cost.frames >= 60) {
        wchar_t b[96];
        const double ms = cost.gpuFrames ? cost.gpuAverageMs : cost.cpuAverageMs;
        swprintf_s(b, L"\n\nMeasured on this PC: %.2f ms per frame on your %s.", ms, cost.gpuFrames ? L"graphics card" : L"processor");
        text += b;
    }
    Status(gr, sc, off || bad || clash ? pal::warn : h.enabled ? pal::on : pal::faint, head, text);
    Footer(gr);
}

void ToggleZoom() { g.cfg.zoom.enabled = !g.cfg.zoom.enabled; g.zoomFailed = false; UpdateZoom(); Redraw(); ScheduleSave(); }

void DrawZoom(gp::Graphics& gr) {
    ZoomSettings& z = g.cfg.zoom;
    RustTabs(gr, PageTitle(gr, L"Rust", L"Zooms in on the middle of your screen."));
    TopSwitch(gr, L"Zoom", z.enabled, [] { ToggleZoom(); }, L"Shows the middle of Rust bigger, in a circle on top. Nothing goes into the game.");

    const gp::RectF p(kLX, 100, kCW, std::round(kCW * 9 / 16));
    BeginBlock(gr, p);
    if (Seen(p)) {                                           // the circle and the zoom as they will be, on a small screen
        auto scene = [&](float k) {
            const float cx = p.X + p.Width / 2, cy = p.Y + p.Height / 2;
            DrawPreviewScene(gr, gp::RectF(cx - p.Width * k / 2, cy - p.Height * k / 2, p.Width * k, p.Height * k), k > 1 ? 0.0f : 16.0f);
            const gp::SolidBrush trunk(gp::Color(255, 74, 54, 40));
            gr.FillRectangle(&trunk, cx - 0.8f * k, cy, 1.6f * k, 11 * k);
            Dot(gr, cx, cy - 2 * k, 6 * k, gp::Color(255, 70, 104, 62));
            Dot(gr, cx, cy - k, 1.3f * k, gp::Color(255, 196, 64, 52));
        };
        const gp::GraphicsState st = gr.Save();
        gp::GraphicsPath edge, circle;
        RoundPath(edge, p, 16);
        gr.SetClip(&edge, gp::CombineModeIntersect);
        scene(1);
        const float d = p.Height * z.size / 100;
        const gp::RectF c(p.X + (p.Width - d) / 2, p.Y + (p.Height - d) / 2, d, d);
        const gp::GraphicsState in = gr.Save();
        circle.AddEllipse(c);
        gr.SetClip(&circle, gp::CombineModeIntersect);
        scene(z.zoom / 10.0f);
        gr.Restore(in);
        gp::Pen rim(gp::Color(230, 0, 0, 0), 2);
        gr.DrawEllipse(&rim, c);
        gr.Restore(st);
    }

    const gp::RectF sc(kLX, p.GetBottom() + kGap, kCW, 16 + 2 * kSliderH + 4);
    CardFrame(gr, sc, nullptr);
    Slider(gr, sc.X + kPad, sc.GetRight() - kPad, sc.Y + 16, L"Zoom strength", &z.zoom, 15, 120, ZoomSettings{}.zoom,
           std::to_wstring(z.zoom / 10) + (z.zoom % 10 ? L"." + std::to_wstring(z.zoom % 10) : L"") + L"\u00D7", 8, L"The more it zooms, the blurrier it gets, because Rust doesn't draw more detail for it.");
    Slider(gr, sc.X + kPad, sc.GetRight() - kPad, sc.Y + 16 + kSliderH, L"Circle size", &z.size, 10, 95, ZoomSettings{}.size, std::to_wstring(z.size) + L"%", 8,
           L"How much of your screen's height the circle fills.");

    const gp::RectF kc(kRX, 100, kCW, 16 + 2 * kRow);
    CardFrame(gr, kc, nullptr);
    const gp::RectF kr(kc.X + 8, kc.Y + 8, kc.Width - 16, kRow);
    RowText(gr, kr, L"Zoom key", L"Any key or mouse button", 172);
    KeyBox(gr, gp::RectF(kr.GetRight() - 160, kr.Y + 8, 148, kControl), KeyName(z.key), g.hotkeyEdit == kEditZoom, L"Press it now", false, [] { EditHotkey(kEditZoom); },
           L"Click it, then press a key or a mouse button. Esc keeps the old one. Rust gets the key too, so pick one you don't use there.");
    Row(gr, gp::RectF(kr.X, kr.GetBottom(), kr.Width, kRow), L"Hold to zoom", L"Off: press once to zoom, again to stop", ROW_SWITCH, z.hold,
        [] { g.cfg.zoom.hold = !g.cfg.zoom.hold; UpdateZoom(); Redraw(); ScheduleSave(); });

    const gp::RectF st(kRX, kc.GetBottom() + kGap, kCW, sc.GetBottom() - kc.GetBottom() - kGap);
    CardFrame(gr, st, nullptr);
    const bool off = z.enabled && !g.cfg.enabled, bad = z.enabled && g.zoomFailed;
    std::wstring head = L"Off", text = L"Turn it on with the switch at the top. It only works while Rust is in front.";
    if (off) { head = L"Power is off"; text = L"Turn Power on with the button at the top right, then the zoom works too."; }
    else if (bad) { head = L"Windows refused it"; text = L"Set Rust to borderless window and try again. If that doesn't help, update Windows."; }
    else if (z.enabled) {
        head = L"On, starts with Rust";
        text = (z.hold ? L"Hold " + KeyName(z.key) + L" in Rust to zoom in." : L"Press " + KeyName(z.key) + L" in Rust to zoom in, and again to stop.") + L" Rust has to be in borderless window.";
        if (g.cfg.holo.enabled && !g.cfg.holo.wholeScreen) text += L"\n\nInside the circle, the holo keeps the color it has in Rust.";
    }
    Status(gr, st, off || bad ? pal::warn : z.enabled ? pal::on : pal::faint, head, text);
    Footer(gr);
}

// ----------------------------------------------------------------- FPS ----

// Shows the frame rate over the program in front, whatever it is.
void UpdateFps() {
    const PhysicalPixels px;                                 // the game's window in real pixels, also on a second monitor with other scaling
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
    const std::vector<float> times = f.frameTimes ? g.fps.Times() : std::vector<float>();
    g.fpsOverlay.Show(f, area, now, (int)std::lround(g.fps.Low()), f.frameTimes ? &times : nullptr);
}

// ask: Windows may show its permission prompt now.
void StartFps(bool ask) {
    if (g.cfg.fps.enabled) {
        g.fps.Start(g.hwnd, ask);
        SetTimer(g.hwnd, TIMER_FPS, 500, nullptr);
    } else {
        KillTimer(g.hwnd, TIMER_FPS);
        g.fps.StopAsync();
    }
    UpdateFps();
}

void ToggleFps() {
    g.cfg.fps.enabled = !g.cfg.fps.enabled;
    StartFps(true);
    Redraw();
    ScheduleSave();
}

void AllowFpsForever() {
    if (!g.job.empty()) return;
    Ask(L"Stop asking for permission?", L"This adds your Windows account to the group Performance Log Users. Every program you run may then read performance logs, like how fast games draw, without asking.\n\n"
        L"It works after you sign out or restart. You can undo it in Windows' group settings.", L"Continue", [] {
        StartJob(L"Asking Windows", [hwnd = g.hwnd]() -> std::wstring {
            const int c = RunSelfElevated(hwnd, L"--fps-allow " + std::to_wstring(GetCurrentProcessId()), 30000);
            return c == 0 ? L"Done. Restart the PC once and it won't ask again." : c == -1 ? L"Nothing was changed." : L"Windows didn't accept the change.";
        });
    });
}

void DrawFpsPage(gp::Graphics& gr) {
    FpsSettings& f = g.cfg.fps;
    OverlayTabs(gr, PageTitle(gr, L"Overlay", L"Your frames per second, in any game."));
    TopSwitch(gr, L"Show FPS", f.enabled, [] { ToggleFps(); }, HotkeyTip(2, L" does the same, anywhere. ", L"Exclusive fullscreen hides the number, so play borderless."));
    auto changed = [] { UpdateFps(); Redraw(); ScheduleSave(); };

    const gp::RectF scene(kLX, 100, kCW, 250);
    BeginBlock(gr, scene);
    DrawPreviewScene(gr, scene);
    {
        const gp::GraphicsState st = gr.Save();
        static const std::vector<float> sample = [] {        // steady, with two stutters
            std::vector<float> v;
            for (int i = 0; i < 240; ++i) v.push_back(6.9f + 0.5f * std::sin(i * 0.7f) + 0.3f * std::sin(i * 2.3f) + (i == 90 || i == 181 ? 9.0f : i == 91 || i == 182 ? 4.0f : 0.0f));
            return v;
        }();
        const std::vector<float>* times = f.frameTimes ? &sample : nullptr;
        const SIZE z = DrawFps(gr, 0, -2000, f, 144, 97, times);       // only to measure it
        DrawFps(gr, f.corner % 2 ? scene.GetRight() - z.cx - 14 : scene.X + 14, f.corner / 2 ? scene.GetBottom() - z.cy - 14 : scene.Y + 14, f, 144, 97, times);
        gr.Restore(st);
    }

    const FpsMeter::State now = g.fps.Now();
    const bool ask = f.enabled && now == FpsMeter::Denied, bad = f.enabled && now == FpsMeter::Failed, buttons = ask || (f.enabled && g.fps.Elevated());
    std::wstring head = L"Off", text = L"Turn it on at the top. Windows asks for permission first.";
    if (ask) { head = L"Windows needs your OK"; text = L"Only administrators may see frame times. Press Allow and choose Yes."; }
    else if (bad) { head = L"It couldn't start"; text = L"Windows' frame log isn't available. Turn the counter off and on again."; }
    else if (f.enabled && now == FpsMeter::Starting) { head = L"Starting"; text = L"Choose Yes if Windows asks for permission."; }
    else if (f.enabled) { head = L"On"; text = L"It shows up as soon as the program in front draws frames."; }
    const gp::RectF sc(kLX, scene.GetBottom() + kGap, kCW, buttons ? 132.0f : 84.0f);
    CardFrame(gr, sc, nullptr);
    Status(gr, sc, ask || bad ? pal::warn : f.enabled ? pal::on : pal::faint, head, text);
    if (ask) Button(gr, gp::RectF(sc.X + kPad, sc.GetBottom() - 52, 90, kControl), L"Allow", [] { StartFps(true); Redraw(); }, 1);
    if (buttons) Button(gr, gp::RectF(sc.X + kPad + (ask ? 98 : 0), sc.GetBottom() - 52, 146, kControl), L"Never ask again", [] { AllowFpsForever(); }, 0, nullptr, L"Without this, Windows asks each time the counter starts.");

    const gp::RectF c(kRX, 100, kCW, 212 + kRow * (g.fpsMore ? 5 : 1) + 8);
    CardFrame(gr, c, nullptr);
    static const wchar_t* corners[] = { L"Top left", L"Top right", L"Bottom left", L"Bottom right" };
    const float tw = (c.Width - 2 * kPad - 8) / 2;
    for (int k = 0; k < 4; ++k)
        OptionTile(gr, gp::RectF(c.X + kPad + k % 2 * (tw + 8), c.Y + kPad + k / 2 * 44, tw, kControl), corners[k], L"", f.corner == k, [k, changed] { g.cfg.fps.corner = k; changed(); });
    Swatches(gr, c.X + kPad, c.Y + 116, 43, kOverlayColors, 8, f.color, [changed](unsigned v) { g.cfg.fps.color = v; changed(); });
    Slider(gr, c.X + kPad, c.GetRight() - kPad, c.Y + 158, L"Size", &f.size, 14, 48, 22, std::to_wstring(f.size) + L" px", 7, L"How tall the numbers are.");
    float y = c.Y + 212;
    MoreRow(gr, gp::RectF(c.X + 8, y, c.Width - 16, kRow), L"1% low, frame times, dark box, fullscreen", g.fpsMore);
    if (g.fpsMore) {
        auto row = [&](const wchar_t* name, const wchar_t* sub, bool FpsSettings::*v) {
            y += kRow;
            Row(gr, gp::RectF(c.X + 8, y, c.Width - 16, kRow), name, sub, ROW_SWITCH, f.*v, [v, changed] { g.cfg.fps.*v = !(g.cfg.fps.*v); changed(); });
        };
        row(L"1% low", L"Your slowest moments: low means stutter", &FpsSettings::low);
        row(L"Frame times", L"A line that jumps when the game stutters", &FpsSettings::frameTimes);
        row(L"Dark box", L"Easier to read on bright scenes", &FpsSettings::panel);
        row(L"Only in fullscreen", L"Hides it over browsers and other windows", &FpsSettings::fullscreenOnly);
    }
    Footer(gr);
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
    RustTabs(gr, PageTitle(gr, L"Rust", L"Potato graphics for more FPS, on any card."));

    static const wchar_t* texts[] = { L"What you had before", L"Extras off, looks fine", L"Flat and simple", L"Players get harder to see" };
    static const wchar_t* tips[] = { L"Puts back every value from before the first change.", L"Turns off extras but keeps far players and bases easy to see.",
                                     L"Lowers textures, shadows, trees, grass, water and view distance. What you already have lower stays lower.",
                                     L"The least Rust can draw. Far players and bases get harder to see." };
    const float tw = (kX1 - kX0 - 3 * 12) / 4;
    BeginBlock(gr, gp::RectF(kX0, 100, kX1 - kX0, 84));
    for (int k = 0; k < 4; ++k)
        OptionTile(gr, gp::RectF(kX0 + k * (tw + 12), 100, tw, 84), kGfxNames[k], texts[k], x.level == k, [k] { g.cfg.gfx.level = k; ApplyGfx(); }, tips[k], nullptr, true);

    const gp::RectF rc(kLX, 200, kCW, 108);
    CardFrame(gr, rc, nullptr);
    Slider(gr, rc.X + kPad, rc.GetRight() - kPad, rc.Y + 28, L"Render resolution", &x.scale, 40, 100, 100, std::to_wstring(x.scale) + L"%", 6,
           L"Lower is blurrier but helps a weak graphics card the most. It needs a level other than My settings.");

    const gp::RectF sc(kRX, 200, kCW, 108);
    CardFrame(gr, sc, nullptr);
    const bool waiting = x.pending && g.gfxRunning;
    std::wstring head, text;
    if (!g.gfxFound) { head = L"Rust wasn't found"; text = L"Install it with Steam and start it once, so it makes its settings file."; }
    else if (waiting) { head = L"Close Rust to finish"; text = L"Rust overwrites its settings when it closes. Rads sets yours right after that, so keep it open in the tray."; }
    else if (x.level == 0) { head = L"Your own settings"; text = L"Pick a level above. Your settings are saved first."; }
    else { head = std::wstring(kGfxNames[x.level]) + L" is set"; text = std::to_wstring(g.gfxNow.same) + L" of " + std::to_wstring(g.gfxNow.total) + L" settings are in Rust's file. Fewer after playing means Rust changed some back."; }
    Status(gr, sc, !g.gfxFound || waiting ? pal::warn : x.level ? pal::on : pal::faint, head, text);
    Footer(gr);
}

// --------------------------------------------------------------- SOUND ----

void RefreshBass() {
    const SoundSettings before = g.sound;
    const std::wstring id = g.output.id;
    const SoundPath path = g.output.path;
    g.output = ReadSound();
    if (g.output.id != id || g.output.path != path) g.bassLocked = false;
    g.sound = g.output.now;                                 // what isn't in use right now keeps its last value
    if (g.sound.mode != SOUND_BASS) { g.sound.gain = std::clamp(before.gain, 3, g.output.MaxGain()); g.sound.hz = before.hz; }
    if (g.sound.mode != SOUND_STEPS) { g.sound.cut = before.cut; g.sound.strength = g.cfg.footsteps; }
    g.bassChecked = GetTickCount64();
}

std::wstring SoundProblem(int c) {
    return c == BASS_OK ? L"" : c == BASS_NO_APO ? L"Equalizer APO was not found." : c == -1 ? L"That needs permission on this PC, because Equalizer APO's folder is locked."
         : c == BASS_FX_DENIED ? L"Windows doesn't let Rads change the effects of this output." : c == BASS_UNSUPPORTED ? L"This output's driver doesn't have these effects."
         : c == BASS_NO_BACKUP ? L"Your own sound settings couldn't be saved first, so nothing was changed." : c == BASS_EFFECTS_OFF ? L"Audio enhancements are off for this output."
         : c == BASS_NO_OUTPUT ? L"There is no sound output right now." : L"Windows didn't accept that sound setting.";
}

// Equalizer APO's folder is locked: Windows asks for permission. One job at a time, so the last wish waits for a running one.
void AskForSound(const SoundSettings& s) {
    if (!g.job.empty()) { g.bassLater = s; return; }
    StartJob(L"Setting the sound…", [hwnd = g.hwnd, args = BassArgs(s, g.output.id)] { return SoundProblem(RunSelfElevated(hwnd, L"--bass " + args, 30000)); });
}

// Sets the sound, which is heard at once. live: called while a slider moves.
void ApplyBass(bool live) {
    if (!live) KillTimer(g.hwnd, TIMER_BASS);
    if (!g.output.Ready()) return;
    if (live && (g.bassLocked || GetTickCount64() - g.bassApplied < 120)) return;
    g.bassApplied = g.bassChecked = GetTickCount64();
    const int code = ApplySound(g.output, g.sound);
    g.bassLocked = code == BASS_DENIED;
    if (live) return;
    g.bassLater.reset();
    if (code == BASS_DENIED) { AskForSound(g.sound); return; }
    g.jobResult = g.jobProblem = SoundProblem(code);
    if (g.dragSlider < 0 && !g.keySlide) RefreshBass();      // show what is really set now
    UpdateQuiet();
    Redraw();
}

// A round slider that looks like the face of a radiation meter: marks around it and a needle.
constexpr float kDialFrom = 150, kDialSweep = 240;
void Dial(gp::Graphics& gr, float cx, float cy, float R, const wchar_t* name, int* v, int max, int step, const wchar_t* tip) {
    const int sid = (int)g.sliders.size();
    const uint64_t id = Id(name);
    const gp::RectF area(cx - R - 6, cy - R - 6, 2 * R + 12, 1.62f * R + 6);
    const bool drag = g.dragSlider == sid;
    const float at = Animate(MixId(id, 4), (float)*v / max, drag ? 60.0f : 200.0f, &area);
    const float h = Animate(MixId(id, 1), IsHot(id) || drag ? 1.0f : 0.0f, 120, &area);
    auto spot = [&](float t, float r) { const float a = (kDialFrom + kDialSweep * t) * 3.14159265f / 180; return gp::PointF(cx + std::cos(a) * r, cy + std::sin(a) * r); };
    constexpr int n = 41;
    for (int k = 0; k < n; ++k) {
        const float t = k / (n - 1.0f);
        gp::Pen p(at > 0.002f && t <= at + 0.001f ? pal::accentA : pal::track, 4);
        p.SetStartCap(gp::LineCapRound);
        p.SetEndCap(gp::LineCapRound);
        gr.DrawLine(&p, spot(t, R - 11), spot(t, R));
    }
    for (int db = 0; db <= max; db += db == 18 && max == 21 ? 3 : 6) {
        const gp::PointF p = spot((float)db / max, R - 27);
        Text(gr, std::to_wstring(db), g.fSmall.get(), pal::muted, gp::RectF(p.X - 16, p.Y - 10, 32, 20), 1);
    }
    const gp::PointF needle[3] = { spot(at + 0.375f, 4), spot(at, R - 42), spot(at - 0.375f, 4) };      // 90 degrees to each side
    gp::SolidBrush nb(pal::accentA);
    gr.FillPolygon(&nb, needle, 3);
    Dot(gr, cx, cy, 9 + h, pal::accentA);
    Dot(gr, cx, cy, 4, pal::card);
    Text(gr, *v ? L"+" + std::to_wstring(*v) + L" dB" : std::wstring(L"Off"), g.fBig.get(), pal::text, gp::RectF(cx - 90, cy + R * 0.30f, 180, 44), 1);
    g.sliders.push_back({ v, 0, max, 0, cx, cx, 5, cy, step });
    AddHit(id, area, nullptr, tip).slider = sid;
}

void DrawSoundCurve(gp::Graphics& gr, const gp::RectF& p, bool on) {
    FillRound(gr, p, 12, pal::item);
    const float left = p.X + 12, right = p.GetRight() - 12, zero = p.Y + 38, perDb = (p.Height - 38 - 26) / 22;
    auto xOf = [&](double hz) { return left + (float)(std::log10(hz / 20) / 3) * (right - left); };
    gp::Pen grid(pal::over, 1.0f);
    for (const auto& [hz, name] : { std::pair{ 50, L"50 Hz" }, { 200, L"200" }, { 1000, L"1k" }, { 5000, L"5k" } })
        Text(gr, name, g.fSmall.get(), pal::muted, gp::RectF(xOf(hz) - 24, p.GetBottom() - 20, 48, 16), 1);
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
void EffectBar(gp::Graphics& gr, float x, float y, float w, const wchar_t* name, double db, bool wanted) {
    const gp::RectF area(x, y, w, 36);
    const float at = Animate(NameId(MixId(g.scope, 4), name), (float)std::clamp(db / 24, -1.0, 1.0), 200, &area);
    const int shown = (int)std::lround(db);
    Text(gr, name, g.fBody.get(), pal::text, gp::RectF(x - 3, y, w - 80, 20));
    Text(gr, (shown > 0 ? L"+" : shown < 0 ? L"\u2212" : L"") + std::to_wstring(std::abs(shown)) + L" dB", g.fSeg.get(), wanted && shown > 0 ? pal::on : pal::muted, gp::RectF(x + w - 77, y, 80, 20), 2);
    const float mid = x + w * 0.36f, by = y + 25, len = at > 0 ? at * (x + w - mid) : -at * (mid - x);
    FillRound(gr, gp::RectF(x, by, w, 6), 3, pal::track);
    if (len > 1) FillRound(gr, gp::RectF(at > 0 ? mid : mid - len, by, std::max(len, 6.0f), 6), 3, wanted ? pal::on : pal::muted);
    FillRound(gr, gp::RectF(mid - 1, by - 3, 2, 12), 1, pal::muted);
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

    static const struct { int mode; const wchar_t *name, *text, *tip; } options[] = {
        { SOUND_STEPS, L"Footsteps & headshots", L"For games", L"Everything quiet gets much louder and gunfire is held back." },
        { SOUND_BASS, L"Bass boost", L"For music, hides footsteps", L"More bass makes everything else quieter, so use it for music and not to hear steps." },
        { SOUND_OFF, L"Off", L"Normal sound", L"Your sound from before Rads. If you turned these effects on in Windows yourself, this turns them off." } };
    const float tw = (kX1 - kX0 - 2 * 12) / 3;
    BeginBlock(gr, gp::RectF(kX0, 100, kX1 - kX0, 84));
    for (int i = 0; i < 3; ++i)
        OptionTile(gr, gp::RectF(kX0 + i * (tw + 12), 100, tw, 84), options[i].name, options[i].text, ready && options[i].mode == mode, [m = options[i].mode] { SetSoundMode(m); }, options[i].tip, nullptr, true, ready);

    // everything else is one card: the output, and what the chosen option does
    const StepsEffect e = StepsLevels(o.path, b);
    const float body = mode == SOUND_STEPS ? 5 * 44.0f + 28 : mode == SOUND_BASS ? 272.0f : 0.0f;
    const gp::RectF c(kX0, 200, kX1 - kX0, 84 + body);
    CardFrame(gr, c, nullptr);
    std::wstring head = o.name, text;
    switch (o.path) {
    case SoundPath::Windows: text = o.state == SoundState::PartlyOn ? L"Only partly on. Press Footsteps & headshots again to set all of it." : mode == SOUND_BASS ? L"On. Windows plays the rest quieter to make room for the bass, so turn your volume up."
                                  : mode == SOUND_STEPS ? L"On. Can't hear a difference? Restart your game once." : L"Ready. Nothing to install."; break;
    case SoundPath::Apo: text = mode == SOUND_STEPS ? L"On, but Equalizer APO only changes the tone: turn your volume up." : mode ? L"On, through Equalizer APO." : L"Ready, through Equalizer APO."; break;
    case SoundPath::EffectsOff: text = L"Audio enhancements are off for this output. Turn them on in Windows' sound settings."; break;
    case SoundPath::NotSupported: text = o.error == BASS_FX_DENIED ? L"Windows doesn't let Rads change this output. The free Equalizer APO is another way." : o.apoInstalled ? L"Its driver has no sound effects. Press Choose outputs, tick it and restart the PC." : L"Its driver has no sound effects. The free Equalizer APO adds them."; break;
    default: head = L"No sound output"; text = L"Connect your headset or speakers.";
    }
    Status(gr, gp::RectF(c.X, c.Y, c.Width, 84), !ready ? pal::warn : mode ? pal::on : pal::faint, head, text, 170);
    const gp::RectF b1(c.GetRight() - kPad - 150, c.Y + 24, 150, kControl);
    if (o.path == SoundPath::NotSupported && !o.apoInstalled) Button(gr, b1, L"Get Equalizer APO", [] { OpenLink(L"https://sourceforge.net/projects/equalizerapo/"); }, 1);
    else if (apo || o.path == SoundPath::NotSupported) Button(gr, b1, L"Choose outputs", [] { OpenOutputChooser(); }, apo ? 0 : 1);
    else Button(gr, b1, L"Sound settings", [] { OpenLink(L"ms-settings:sound"); });
    if (!mode) { Footer(gr); return; }

    const float top = c.Y + 84, x0 = kRX + kPad, x1 = c.GetRight() - kPad, lw = kCW - kPad - 8;
    Divider(gr, c.X + kPad, x1, top);
    if (mode == SOUND_STEPS) {
        const struct { const wchar_t* name; double db; bool wanted; } bars[] = { { L"Footsteps", e.steps, true }, { L"Footsteps after gunfire", e.afterShots, true }, { L"Headshots", e.headshots, true },
                                                                                { L"Gunfire", e.gunfire, false }, { L"Wind and rumble", e.rumble, false } };
        float y = top + 18;
        for (const auto& s : bars) if (&s != &bars[1] || e.recovers) { EffectBar(gr, c.X + kPad, y, lw, s.name, s.db, s.wanted); y += 44; }
        y = top + 18;
        Text(gr, L"Strength", g.fBody.get(), pal::text, gp::RectF(x0 - 3, y, 200, 20));
        static const struct { const wchar_t *name, *tip; int v; } levels[] = { { L"Light", L"Easier on your ears. Quiet sounds stay quieter for longer after gunfire.", 0 },
            { L"Normal", L"In between.", 50 }, { L"Strong", L"The loudest footsteps, also right after gunfire.", 100 } };
        const int level = b.strength < 25 ? 0 : b.strength < 75 ? 50 : 100;
        const float w = (x1 - x0 - 2 * 8) / 3;
        for (int i = 0; i < 3; ++i)
            OptionTile(gr, gp::RectF(x0 + i * (w + 8), y + 28, w, kControl), levels[i].name, L"", level == levels[i].v, [v = levels[i].v] { g.sound.strength = g.cfg.footsteps = v; ScheduleSave(); ApplyBass(false); Redraw(); }, levels[i].tip);
        y += 28 + kControl + 18;
        Slider(gr, x0, x1, y, L"Cut rumble below", &b.cut, 50, 300, 200, std::to_wstring(b.cut) + L" Hz", 5, L"Higher removes more wind, engines and boom, so steps stand out. Lower keeps a fuller sound.");
        Text(gr, L"Start with your volume low, and turn this off for music and calls. The bars are estimates, your game may differ.", g.fSmall.get(), pal::muted, gp::RectF(x0 - 2, c.GetBottom() - 56, x1 - x0 + 4, 40), 0, true);
        const gp::RectF q(kX0, c.GetBottom() + kGap, kX1 - kX0, 16 + kRow);
        CardFrame(gr, q, nullptr);
        Row(gr, gp::RectF(q.X + 8, q.Y + 8, q.Width - 16, kRow), L"Turn music and other programs down", L"While you play. Voice chat like Discord stays as it is", ROW_SWITCH, g.cfg.quietOthers,
            [] { g.cfg.quietOthers = !g.cfg.quietOthers; UpdateQuiet(); Redraw(); ScheduleSave(); }, L"This sound makes music louder too, and that covers footsteps. The volumes come back when you leave the game.");
    } else {
        Dial(gr, c.X + kPad + lw / 2, top + 126, 104, L"Bass", &b.gain, max, o.Step(), L"Drag it, or use the mouse wheel.");
        static const wchar_t* names[] = { L"Light", L"Punch", L"Heavy", L"Max" };
        const int levels[] = { 6, 12, 18, max };
        const float w = (lw - 3 * 8) / 4;
        for (int i = 0; i < 4; ++i)
            OptionTile(gr, gp::RectF(c.X + kPad + i * (w + 8), c.GetBottom() - kPad - kControl, w, kControl), names[i], L"", b.gain == levels[i], [to = levels[i]] { g.sound.gain = to; ApplyBass(false); Redraw(); });
        DrawSoundCurve(gr, gp::RectF(x0, top + 20, x1 - x0, 140), ready);
        Slider(gr, x0, x1, top + 184, L"Boost sounds below", &b.hz, 50, 300, 80, std::to_wstring(b.hz) + L" Hz", 5, L"Low is deep rumble, high is more warmth.");
    }
    Footer(gr);
}

// Real edit controls can't move or fade, so they appear when the page has settled; until then the page draws their text.
void ShowEdits() {
    g.editsPending = Transitioning() || IntroRunning();
    auto show = [](HWND e, bool on) { if (((GetWindowLongW(e, GWL_STYLE) & WS_VISIBLE) != 0) != on) ShowWindow(e, on ? SW_SHOWNA : SW_HIDE); };
    show(g.name, EditsLive() && g.page == P_COLOR);
    for (HWND e : g.resEdit) show(e, EditsLive() && g.page == P_RES);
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
    const float w = (kX1 - kX0 - (kThemeCount - 1) * kGap) / kThemeCount, hgt = 192;
    const int current = FindTheme(g.cfg.theme);
    BeginBlock(gr, gp::RectF(kX0, 100, kX1 - kX0, hgt));
    for (int i = 0; i < kThemeCount; ++i) {
        const Palette& p = all[(size_t)i];
        const gp::RectF r(kX0 + i * (w + kGap), 100, w, hgt);
        const uint64_t id = Id(kThemes[i].name);
        const float h = Hot(id, r);
        FillRound(gr, r, 16, Lerp(pal::card, pal::over, h));
        if (g.theme.light) StrokeRound(gr, gp::RectF(r.X + 0.5f, r.Y + 0.5f, r.Width - 1, r.Height - 1), 15.5f, pal::cardLine);
        Selected(gr, r, 16, Lit(id, i == current, r));
        // a tiny version of the window
        const gp::RectF v(r.X + 12, r.Y + 12, r.Width - 24, 134);
        FillRound(gr, v, 10, p.bg);
        FillRound(gr, gp::RectF(v.X + 8, v.Y + 8, 18, v.Height - 16), 6, p.card);
        for (int k = 0; k < 4; ++k) Dot(gr, v.X + 17, v.Y + 22 + k * 17, 3.5f, k == 1 ? p.accentA : p.track);
        const gp::RectF a1(v.X + 34, v.Y + 8, (v.Width - 50) / 2, v.Height - 16), a2(a1.GetRight() + 8, a1.Y, a1.Width, a1.Height);
        FillRound(gr, a1, 8, p.card);
        FillRound(gr, a2, 8, p.card);
        const float cx = a1.X + a1.Width / 2, cy = a1.Y + a1.Height / 2;
        gp::Pen ring(p.accentA, 5.0f);
        gr.DrawEllipse(&ring, cx - 22, cy - 22, 44.0f, 44.0f);
        for (int k = 0; k < 3; ++k) {
            FillRound(gr, gp::RectF(a2.X + 10, a2.Y + 17 + k * 22, a2.Width - 46, 5), 2.5f, p.soft);
            FillRound(gr, gp::RectF(a2.GetRight() - 28, a2.Y + 14 + k * 22, 18, 10), 5, k == 2 ? p.tick : p.accentA);
        }
        FillRound(gr, gp::RectF(a2.X + 10, a2.GetBottom() - 28, a2.Width - 20, 16), 5, p.accentA);
        Text(gr, kThemes[i].name, g.fSeg.get(), pal::text, gp::RectF(r.X, r.Y + 156, r.Width, 24), 1);
        AddHit(id, r, [i] {
            if (g.cfg.theme == kThemes[i].id) return;
            g.cfg.theme = kThemes[i].id;
            ApplyTheme(i, true);
            ScheduleSave();
        }, nullptr, 16);
    }
    const gp::RectF c(kX0, 100 + hgt + kGap, kX1 - kX0, 16 + 2 * kRow);
    CardFrame(gr, c, nullptr);
    Row(gr, gp::RectF(c.X + 8, c.Y + 8, c.Width - 16, kRow), L"Animations", L"Movement, the opening and the light around the mouse", ROW_SWITCH, g.cfg.animations, [] { g.cfg.animations = !g.cfg.animations; UpdateMotion(); ScheduleSave(); Redraw(); });
    Row(gr, gp::RectF(c.X + 8, c.Y + 8 + kRow, c.Width - 16, kRow), L"Startup sound", L"The clicks when Rads opens", ROW_SWITCH, g.cfg.startupSound, [] { g.cfg.startupSound = !g.cfg.startupSound; ScheduleSave(); Redraw(); });
    Footer(gr);
}

void ToggleStartup() { SetStartupEnabled(!g.startup); g.startup = IsStartupEnabled(); Redraw(); }

std::wstring PickSettingsFile(bool save) {
    wchar_t file[1024] = L"";
    if (save) wcscpy_s(file, L"Rads settings.ini");
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g.hwnd;
    ofn.lpstrFilter = L"Rads settings (*.ini)\0*.ini\0All files\0*.*\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = (DWORD)std::size(file);
    ofn.lpstrDefExt = L"ini";
    ofn.lpstrTitle = save ? L"Save your Rads settings" : L"Choose a Rads settings file";
    ofn.Flags = OFN_NOCHANGEDIR | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY | (save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
    return (save ? GetSaveFileNameW(&ofn) : GetOpenFileNameW(&ofn)) ? std::wstring(file) : std::wstring();
}

void ExportSettings() {
    const std::wstring file = PickSettingsFile(true);
    if (file.empty()) return;
    std::wstring error;
    if (ExportConfig(g.cfg, file, &error)) g.jobResult = L"Your settings are saved in that file.";
    else Tell(L"The file could not be saved", error);
    Redraw();
}

void ImportSettings() {
    const std::wstring file = PickSettingsFile(false);
    if (file.empty()) return;
    std::wstring error;
    if (AppConfig probe = g.cfg; !ImportConfig(probe, file, &error)) { Tell(L"That file can't be used", error); return; }
    Ask(L"Use these settings?", L"They replace your profiles, games and options. Rust's graphics, Windows' tweaks and your sound stay as they are.", L"Use them", [file] {
        const GfxSettings gfx = g.cfg.gfx;
        const int page = g.cfg.lastPage;
        std::wstring why;
        if (!ImportConfig(g.cfg, file, &why)) { Tell(L"That file can't be used", why); return; }
        g.cfg.gfx = gfx;                                     // these are already in Rust's own file
        g.cfg.lastPage = page;
        g.dragSlider = -1;
        g.overrideProfile = -1;
        g.appliedProfile = -2;
        g.profScroll = g.gameScroll = 0;
        ApplyTheme(FindTheme(g.cfg.theme), true);
        UpdateMotion();
        SetStretch(g.cfg.stretchRes);
        RefreshEditor();
        RegisterHotkeys();
        SendFans();
        g.holo.ClearProblem();
        WarmHolo();
        StartFps(false);
        Sync(true);
        SaveNow();
        g.jobResult = L"The settings from the file are in use.";
        Redraw();
    }, true);
}

void DrawHotkeys(gp::Graphics& gr) {
    const gp::RectF c(kX0, 100, kX1 - kX0, 16 + kHotkeyCount * kRow);
    CardFrame(gr, c, nullptr);
    for (int i = 0; i < kHotkeyCount; ++i) {
        const gp::RectF r(c.X + 8, c.Y + 8 + i * kRow, c.Width - 16, kRow), b(r.GetRight() - 212, r.Y + 8, 200, kControl);
        const Scope s(kHotkeys[i].name);
        const bool edit = g.hotkeyEdit == i, taken = !edit && (g.hotkeysTaken >> i & 1);
        if (i) Divider(gr, c.X + kPad, c.GetRight() - kPad, r.Y);
        RowText(gr, r, kHotkeys[i].name, taken ? L"Another program has these keys, so pick others" : kHotkeys[i].text, 224);
        KeyBox(gr, b, HotkeyText(i), edit, L"Press the new keys", taken, [i] { EditHotkey(i); }, L"Click it, then press the new keys. Backspace turns it off, Esc keeps it.");
    }
    if (!(g.cfg.hotkeys == HotkeySettings{}))
        Button(gr, gp::RectF(kX1 - 200, c.GetBottom() + kGap, 200, kControl), L"Use the usual ones", [] { g.cfg.hotkeys = HotkeySettings{}; RegisterHotkeys(); ScheduleSave(); Redraw(); });
    Footer(gr, g.hotkeyHint);
}

void DrawSettings(gp::Graphics& gr) {
    Tabs(gr, PageTitle(gr, L"Settings", g.setTab == 1 ? L"How Rads looks and sounds." : g.setTab ? L"These work everywhere, also in games." : L"How Rads starts and what it saves."),
         { L"General", L"Look", L"Hotkeys" }, g.setTab, [](int i) { g.setTab = i; });
    if (g.setTab == 1) { DrawThemes(gr); return; }
    if (g.setTab == 2) { DrawHotkeys(gr); return; }
    constexpr int rows = 6;
    const gp::RectF c(kX0, 100, kX1 - kX0, 16 + rows * kRow);
    CardFrame(gr, c, nullptr);
    float y = c.Y + 8;
    // a row with something at its right; `place` is where that goes
    auto next = [&](const wchar_t* title, const wchar_t* sub, float w) {
        const gp::RectF r(c.X + 8, y, c.Width - 16, kRow);
        if (y > c.Y + 10) Divider(gr, c.X + kPad, c.GetRight() - kPad, y);
        if (w > 0) RowText(gr, r, title, sub, w + 24);
        y += kRow;
        return w > 0 ? gp::RectF(r.GetRight() - 12 - w, r.Y + 8, w, kControl) : r;
    };
    static std::wstring backend;
    if (const std::wstring name = g.engine.VibranceBackendName() + (g.engine.VibranceMatches(g.cfg.monitor) ? L"" : L", but not on this display: Rads uses Windows' color filter there"); name != backend) backend = name;      // a tooltip may still show the old text
    Row(gr, next(L"", L"", 0), L"Start with Windows", L"Hidden in the tray, with everything as you left it", ROW_SWITCH, g.startup, [] { ToggleStartup(); });
    Chip(gr, next(L"Display", L"For colors, crosshair and resolution", 200), L"display", g.cfg.monitor.empty() ? std::wstring(L"All displays") : ShortDevice(g.cfg.monitor), [](const gp::RectF& r) { ShowDisplayMenu(r); }, false, backend.c_str());
    Chip(gr, next(L"Fix colors", L"If they look wrong, or strong settings don't work", 120), L"fix", L"Fix", [](const gp::RectF& r) { ShowFixColorsMenu(r); });
    {
        const gp::RectF p = next(L"Your settings", L"Keep a copy, or use one from another PC", 3 * 88 + 2 * 8);
        Button(gr, gp::RectF(p.X, p.Y, 88, kControl), L"Folder", [] { ShellExecuteW(g.hwnd, L"open", ConfigDir().c_str(), nullptr, nullptr, SW_SHOWNORMAL); }, 0, nullptr, L"Opens the folder Rads saves them in.");
        Button(gr, gp::RectF(p.X + 96, p.Y, 88, kControl), L"Export", [] { ExportSettings(); }, 0, nullptr, L"Saves everything in one file.");
        Button(gr, gp::RectF(p.X + 192, p.Y, 88, kControl), L"Import", [] { ImportSettings(); }, 0, nullptr, L"Uses the settings from such a file. It asks first.");
    }
    Button(gr, next(L"Help and hotkeys", L"Ctrl+K searches everything", 120), L"Show", [] { ShowAbout(); });
    Button(gr, next(L"Exit Rads", L"Closing the window only hides it. Colors stay on if Power is on", 120), L"Exit", [] { DestroyWindow(g.hwnd); }, 2);
    Footer(gr);
}

// ----------------------------------------------------------- overlays ----
// Questions, messages and the search lie over the page. Only what is on top reacts.

RECT PowerRect() {
    return { S(kPowerX - kPowerReach), S(kPowerY - kPowerReach + kTop), S(kPowerX + kPowerReach), S(kPowerY + kPowerReach + kTop) };      // clear of the texts above and below
}

void OpenOverlay() {
    HideTip();
    if (g.dragSlider >= 0) { g.dragSlider = -1; ReleaseCapture(); ScheduleSave(); if (g.page == P_BASS) ApplyBass(false); }
    g.focusBefore = g.focusId;
    g.ringBefore = g.focusRing;
    g.focusId = kNone;
    g.hotId = kNone;
    g.hotGroup = 0;
    g.dialogNew = true;
    g.overlayStart = NowMs();
    ShowEdits();
    SetFocus(g.hwnd);
    Redraw();
}

void CloseOverlay() {                                        // call it when the thing itself is gone
    HideTip();
    g.hotId = kNone;
    g.hotGroup = 0;
    if (OverlayOpen()) {                                     // the next one
        g.focusId = kNone;
        g.dialogNew = true;
    } else {
        g.focusId = g.focusBefore;
        g.focusRing = g.ringBefore;
        g.editsPending = false;
    }
    ShowEdits();
    Redraw();
}

void EndDialog(bool yes) {
    if (g.dialogs.empty()) return;
    const Dialog d = std::move(g.dialogs.front());
    g.dialogs.erase(g.dialogs.begin());
    CloseOverlay();
    if (yes && d.fn) d.fn();
}

// ------------------------------------------------------------- search ----

struct Found { std::wstring name, where, words; int on; std::function<void()> run; };        // on: -1 = no switch

void GoTo(Page p, int* tab = nullptr, int value = 0) {
    if (tab) *tab = value;
    SetPage(p);
}
void GoTo(Page p, bool* tab, bool value) { *tab = value; SetPage(p); }

std::vector<Found> SearchResults() {
    std::vector<Found> all = {
        { L"Home", L"Page", L"power", -1, [] { GoTo(P_HOME); } },
        { L"Color", L"Page", L"profiles brightness contrast vibrance saturation gamma temperature hue shadows", -1, [] { GoTo(P_COLOR); } },
        { L"Crosshair", L"Page", L"overlay style dot circle outline", -1, [] { GoTo(P_CROSS); } },
        { L"FPS counter", L"Page", L"overlay frames 1% low", -1, [] { GoTo(P_FPS); } },
        { L"Game configs", L"Page", L"games auto-switch exe", -1, [] { GoTo(P_GAMES); } },
        { L"Resolution", L"Page", L"display stretched hz refresh rate custom", -1, [] { GoTo(P_RES); } },
        { L"Holosight", L"Page", L"rust reticle color holo thickness", -1, [] { GoTo(P_RUST, &g.rustTab, 0); } },
        { L"Rust graphics", L"Page", L"potato fps settings render resolution", -1, [] { GoTo(P_RUST, &g.rustTab, 1); } },
        { L"Super zoom", L"Page", L"rust magnifier scope circle key", -1, [] { GoTo(P_RUST, &g.rustTab, 2); } },
        { L"Sound", L"Page", L"footsteps headshots bass boost headset", -1, [] { GoTo(P_BASS); } },
        { L"Lights", L"Page", L"hardware rgb led", -1, [] { GoTo(P_RGB, &g.fanTab, false); } },
        { L"Fans", L"Page", L"hardware cooling speed temperature", -1, [] { GoTo(P_RGB, &g.fanTab, true); } },
        { L"Speed tweaks", L"Page", L"optimize windows privacy performance", -1, [] { GoTo(P_OPTIMIZE, &g.optTab, 0); } },
        { L"Windows look", L"Page", L"optimize taskbar start menu customize", -1, [] { GoTo(P_OPTIMIZE, &g.optTab, 1); } },
        { L"Windhawk", L"Page", L"optimize mods taskbar themes", -1, [] { GoTo(P_OPTIMIZE, &g.optTab, 2); } },
        { L"Settings", L"Page", L"display folder exit", -1, [] { GoTo(P_SETTINGS, &g.setTab, 0); } },
        { L"Themes", L"Page", L"look rads reactor hazmat", -1, [] { GoTo(P_SETTINGS, &g.setTab, 1); } },
        { L"Hotkeys", L"Page", L"settings keys shortcuts rebind", -1, [] { GoTo(P_SETTINGS, &g.setTab, 2); } },
        { L"Power", L"Switch", L"on off", g.cfg.enabled, [] { ToggleEnabled(); } },
        { L"Show crosshair", L"Switch", L"overlay", g.cfg.crosshair.enabled, [] { ToggleCrosshair(); } },
        { L"Show FPS", L"Switch", L"overlay counter", g.cfg.fps.enabled, [] { ToggleFps(); } },
        { L"Hide crosshair while aiming", L"Switch", L"overlay right click ads", g.cfg.crosshair.hideOnAim, [] { g.cfg.crosshair.hideOnAim = !g.cfg.crosshair.hideOnAim; UpdateCrosshair(); ScheduleSave(); } },
        { L"Frame times", L"Switch", L"overlay fps graph stutter", g.cfg.fps.frameTimes, [] { g.cfg.fps.frameTimes = !g.cfg.fps.frameTimes; UpdateFps(); ScheduleSave(); } },
        { L"Auto-switch game configs", L"Switch", L"", g.cfg.autoSwitch, [] { ToggleAutoSwitch(); } },
        { L"Change the holo", L"Switch", L"holosight rust color", g.cfg.holo.enabled, [] { ToggleHolo(); } },
        { L"Use super zoom", L"Switch", L"rust magnifier", g.cfg.zoom.enabled, [] { ToggleZoom(); } },
        { L"Control my lights", L"Switch", L"rgb led", g.cfg.rgb.enabled, [] { g.cfg.rgb.enabled = !g.cfg.rgb.enabled; RgbChanged(); PollRgb(); } },
        { L"Start with Windows", L"Switch", L"startup", g.startup, [] { ToggleStartup(); } },
        { L"Animations", L"Switch", L"motion", g.cfg.animations, [] { g.cfg.animations = !g.cfg.animations; UpdateMotion(); ScheduleSave(); } },
        { L"Startup sound", L"Switch", L"", g.cfg.startupSound, [] { g.cfg.startupSound = !g.cfg.startupSound; ScheduleSave(); } },
        { L"New color profile", L"Action", L"add", -1, [] { GoTo(P_COLOR); NewProfile(nullptr); } },
        { L"Reset your screen's colors", L"Action", L"fix wrong", -1, [] { ResetColors(); } },
        { L"Allow stronger colors", L"Action", L"fix gamma unlock", -1, [] { UnlockGammaRange(); } },
        { L"Make a restore point", L"Action", L"backup undo", -1, [] { GoTo(P_OPTIMIZE, &g.optTab, 0); MakeRestorePoint(); } },
        { L"Clean temp files", L"Action", L"disk space delete", -1, [] { GoTo(P_OPTIMIZE, &g.optTab, 0); CleanTempFiles(); } },
        { L"Copy crosshair code", L"Action", L"share", -1, [] { GoTo(P_CROSS); CopyCrosshair(); } },
        { L"Paste crosshair code", L"Action", L"share import", -1, [] { GoTo(P_CROSS); PasteCrosshair(); } },
        { L"Export your settings", L"Action", L"backup save file", -1, [] { GoTo(P_SETTINGS, &g.setTab, 0); ExportSettings(); } },
        { L"Import settings", L"Action", L"backup load file", -1, [] { GoTo(P_SETTINGS, &g.setTab, 0); ImportSettings(); } },
        { L"Help and hotkeys", L"Action", L"keys shortcuts about", -1, [] { ShowAbout(); } },
    };
    for (int i = 0; i < (int)g.cfg.profiles.size(); ++i)
        all.push_back({ g.cfg.profiles[(size_t)i].name, L"Color profile", L"", -1, [i] { g.overrideProfile = -1; SelectProfile(i); } });

    auto lower = [](std::wstring s) { CharLowerBuffW(s.data(), (DWORD)s.size()); return s; };
    std::vector<std::wstring> words;                         // every word has to be there somewhere
    for (size_t i = 0; i < g.query.size();) {
        const size_t e = std::min(g.query.find(L' ', i), g.query.size());
        if (e > i) words.push_back(lower(g.query.substr(i, e - i)));
        i = e + 1;
    }
    std::vector<std::pair<int, Found>> hits;
    for (Found& f : all) {
        const std::wstring name = lower(f.name), text = name + L" " + lower(f.where) + L" " + lower(f.words);
        int rank = 0;
        for (const auto& w : words) {
            const size_t in = name.find(w);
            if (text.find(w) == std::wstring::npos) { rank = -1; break; }
            rank += in == 0 ? 0 : in != std::wstring::npos ? 1 : 2;
        }
        if (rank >= 0) hits.push_back({ rank, std::move(f) });
    }
    std::stable_sort(hits.begin(), hits.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<Found> out;
    for (auto& h : hits) if (out.size() < 8) out.push_back(std::move(h.second));
    return out;
}

void CloseSearch() {
    if (!g.search) return;
    g.search = false;
    CloseOverlay();
}

void OpenSearch() {
    if (g.search) { CloseSearch(); return; }
    if (OverlayOpen() || IntroRunning()) return;
    g.search = true;
    g.query.clear();
    g.searchSel = 0;
    OpenOverlay();
}

void RunFound(int i) {
    const auto found = SearchResults();
    if (i < 0 || i >= (int)found.size()) return;
    const Found f = found[(size_t)i];
    if (f.on < 0) CloseSearch();                             // a switch shows its new state right here
    f.run();
    Redraw();
}

void OverlayCard(gp::Graphics& gr, const gp::RectF& r) {
    for (int k = 4; k >= 1; --k) FillRound(gr, gp::RectF(r.X - 2.0f * k, r.Y - 2.0f * k + 4, r.Width + 4.0f * k, r.Height + 4.0f * k), 16 + 2.0f * k, gp::Color(20, 0, 0, 0));
    FillRound(gr, r, 16, pal::card);
    if (g.theme.light) StrokeRound(gr, gp::RectF(r.X + 0.5f, r.Y + 0.5f, r.Width - 1, r.Height - 1), 15.5f, pal::cardLine);
}

void DrawSearch(gp::Graphics& gr) {
    const auto found = SearchResults();
    g.searchSel = std::clamp(g.searchSel, 0, std::max(0, (int)found.size() - 1));
    constexpr float w = 520, rowH = 44;
    const gp::RectF c((kW - w) / 2, 84, w, 64 + std::max(1.0f, (float)found.size()) * rowH + 12);
    OverlayCard(gr, c);
    Text(gr, L"\uE721", g.fIcon.get(), pal::muted, gp::RectF(c.X + 14, c.Y + 6, 36, 48), 1);
    const float qw = g.query.empty() ? 0 : TextWidth(gr, g.query, g.fCard.get());
    Text(gr, g.query.empty() ? L"Search pages, switches and profiles" : g.query, g.fCard.get(), g.query.empty() ? pal::muted : pal::text, gp::RectF(c.X + 52, c.Y + 6, w - 76, 48));
    FillRound(gr, gp::RectF(std::min(c.X + (qw > 0 ? 56 : 52) + qw, c.GetRight() - 20), c.Y + 19, 2, 22), 1, pal::accentA);
    Divider(gr, c.X + kPad, c.GetRight() - kPad, c.Y + 58);
    if (found.empty()) Text(gr, L"Nothing found", g.fBody.get(), pal::muted, gp::RectF(c.X + kPad - 2, c.Y + 66, 300, rowH));
    float y = c.Y + 66;
    for (int i = 0; i < (int)found.size(); ++i, y += rowH) {
        const Found& f = found[(size_t)i];
        const gp::RectF row(c.X + 8, y, w - 16, rowH - 2);
        const Scope s(f.where);
        const uint64_t id = Id(f.name);
        RowHot(gr, row, id);
        if (i == g.searchSel) Selected(gr, row, 10);
        Text(gr, f.name, g.fBody.get(), pal::text, gp::RectF(row.X + 9, row.Y, row.Width - 150, row.Height));
        Text(gr, f.where, g.fSmall.get(), pal::muted, gp::RectF(row.GetRight() - 212, row.Y, f.on < 0 ? 200.0f : 148.0f, row.Height), 2);
        if (f.on >= 0) DrawToggle(gr, row.GetRight() - 12 - kSwitchW, row.Y + (row.Height - kSwitchH) / 2, f.on == 1, id);
        AddHit(id, row, [i] { g.searchSel = i; RunFound(i); }).focus = false;                      // the arrows move between them
    }
}

void DrawDialog(gp::Graphics& gr, const std::wstring& title, const std::wstring& text, const std::wstring& ok, const std::wstring& cancel, bool danger,
                bool safeFirst, std::function<void()> yes, std::function<void()> no) {
    const float w = text.size() > 300 ? 540.0f : 420.0f, tw = w - 2 * kPad + 4;
    const float th = std::min(TextHeight(gr, text, g.fBody.get(), tw), kH - 180), h = 56 + th + 24 + kControl + kPad;
    const gp::RectF c((kW - w) / 2, std::max(24.0f, (kH - kTop - h) / 2), w, h);
    OverlayCard(gr, c);
    Text(gr, title, g.fCard.get(), pal::text, gp::RectF(c.X + kPad - 3, c.Y + 16, w - 2 * kPad, 28));
    Text(gr, text, g.fBody.get(), pal::soft, gp::RectF(c.X + kPad - 2, c.Y + 52, tw, th + 4), 0, true);
    const float okW = std::max(96.0f, TextWidth(gr, ok, g.fSeg.get()) + 36), cancelW = cancel.empty() ? 0 : std::max(96.0f, TextWidth(gr, cancel, g.fSeg.get()) + 36);
    const float by = c.GetBottom() - kPad - kControl;
    uint64_t first = kNone;
    if (!cancel.empty()) {
        Button(gr, gp::RectF(c.GetRight() - kPad - okW - 8 - cancelW, by, cancelW, kControl), cancel, std::move(no));
        first = g.hits.back().id;
    }
    Button(gr, gp::RectF(c.GetRight() - kPad - okW, by, okW, kControl), ok, std::move(yes), danger ? 2 : 1);
    if (!safeFirst || first == kNone) first = g.hits.back().id;
    if (g.dialogNew) {                                       // Enter presses this one
        g.dialogNew = false;
        g.focusId = first;
        g.focusRing = safeFirst || g.ringBefore;
    }
}

void DrawOverlay(gp::Graphics& gr) {
    g.hits.clear();
    g.sliders.clear();
    g.lists.clear();
    g.scope = 3;
    const float in = g.motion ? EaseOut((g.now - g.overlayStart) / 160) : 1.0f;
    if (in < 0.999f) Moving(nullptr);
    gp::SolidBrush dim(gp::Color((BYTE)(150 * in), 0, 0, 0));
    gr.FillRectangle(&dim, gp::RectF(-1, -kTop - 1, kW + 2, kH + kTop + 2));
    gr.TranslateTransform(0, (1 - in) * 8);
    if (g.pending.active) {
        const ULONGLONG now = GetTickCount64();
        const int left = g.pending.deadline > now ? (int)((g.pending.deadline - now + 999) / 1000) : 0;
        DrawDialog(gr, L"Keep this resolution?", ModeText(g.pending.mode.w, g.pending.mode.h) + L" at " + std::to_wstring(g.pending.mode.hz) + L" Hz. Your screen goes back by itself in " + std::to_wstring(left) + (left == 1 ? L" second." : L" seconds."),
                   L"Keep", L"Go back", false, true, [] { KeepPendingResolution(); }, [] { RevertPendingResolution(); });
    } else if (!g.dialogs.empty()) {
        const Dialog d = g.dialogs.front();
        DrawDialog(gr, d.title, d.text, d.ok, d.cancel, d.danger, d.danger, [] { EndDialog(true); }, [] { EndDialog(false); });
    } else {
        DrawSearch(gr);
    }
    gr.SetTransform(g.base.get());
}

// --------------------------------------------------------------- frame ----

int PageTab() { return g.page == P_RGB ? g.fanTab : g.page == P_RUST ? g.rustTab : g.page == P_OPTIMIZE ? g.optTab : g.page == P_SETTINGS ? g.setTab : 0; }

void DrawAll(gp::Graphics& gr) {
    g.hits.clear();
    g.sliders.clear();
    g.lists.clear();
    g.veils.clear();
    g.hitClip = {};
    g.list = -1;
    g.group = 0;
    gr.GetTransform(g.base.get());
    g.scope = 1;
    DrawSidebar(gr);
    g.scope = 16 + (uint64_t)g.page * 8 + (uint64_t)PageTab();
    switch (g.page) {
    case P_HOME: DrawHome(gr); break;
    case P_COLOR: DrawColor(gr); break;
    case P_CROSS: DrawCrosshairPage(gr); break;
    case P_FPS: DrawFpsPage(gr); break;
    case P_GAMES: DrawGames(gr); break;
    case P_RES: DrawResolution(gr); break;
    case P_RGB: if (g.fanTab) DrawFans(gr); else DrawRgb(gr); break;
    case P_RUST: if (g.rustTab == 1) DrawRustGraphics(gr); else if (g.rustTab == 2) DrawZoom(gr); else DrawRust(gr); break;
    case P_BASS: DrawBass(gr); break;
    case P_OPTIMIZE:
        if (g.optTab == 0) DrawPerformance(gr);
        else if (g.optTab == 1) DrawCustomize(gr);
        else DrawWindhawk(gr);
        break;
    case P_SETTINGS: DrawSettings(gr); break;
    default: break;
    }
    gr.SetTransform(g.base.get());
    g.snapScroll = false;
    g.scope = 2;
    DrawCaption(gr);
}

// What lies over the page: a question or the search, the ring around what the keyboard is on, and the tooltip.
void DrawTop(gp::Graphics& gr) {
    if (OverlayOpen()) {
        g.clip = {};
        DrawOverlay(gr);
        g.scope = 2;
        DrawWindowButtons(gr);
    }
    if (g.focusRing) for (const Hit& h : g.hits) if (h.id == g.focusId) { FocusRing(gr, h.r, h.round); break; }
    DrawTip(gr);
}

void SetUpGraphics(gp::Graphics& gr) {
    gr.SetSmoothingMode(gp::SmoothingModeAntiAlias);
    gr.SetTextRenderingHint(gp::TextRenderingHintClearTypeGridFit);
    gr.SetPixelOffsetMode(gp::PixelOffsetModeHalf);
    gr.ScaleTransform(g.sc, g.sc);
    gr.TranslateTransform(0, kTop);
}

// The page behind the opening. power: with the Power button, which would stick out from behind the meter while it is blurred.
void DrawOpeningPage(bool power) {
    BitBlt(g.back, 0, 0, g.backW, g.backH, g.bg, 0, 0, SRCCOPY);
    g.clip = {};
    g.hidePower = !power;
    gp::Graphics gr(g.back);
    SetUpGraphics(gr);
    DrawAll(gr);
    g.hidePower = false;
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
        if (DIBSECTION d{}; GetObjectW(g.blurBmp, sizeof(d), &d) == sizeof(d)) {      // GDI+ makes it smooth, without squares
            GdiFlush();
            gp::Bitmap little(sw, sh, sw * 4, PixelFormat32bppRGB, static_cast<BYTE*>(d.dsBm.bmBits));
            gp::ImageAttributes edge;
            edge.SetWrapMode(gp::WrapModeTileFlipXY);
            gp::Graphics up(g.blurBig);
            up.SetInterpolationMode(gp::InterpolationModeHighQualityBilinear);
            up.SetPixelOffsetMode(gp::PixelOffsetModeHalf);
            up.DrawImage(&little, gp::Rect(0, 0, W, H), 0, 0, sw, sh, gp::UnitPixel, &edge);
        }
        // Dark veil over the blurred copy, then lay it over the sharp page, fading out at the end.
        if (g.veilBits) {
            *static_cast<uint32_t*>(g.veilBits) = 0xFF000000u | ((uint32_t)pal::bg.GetR() << 16) |
                                                 ((uint32_t)pal::bg.GetG() << 8) | (uint32_t)pal::bg.GetB();
            const BLENDFUNCTION veil{ AC_SRC_OVER, 0, 150, 0 };
            GdiAlphaBlend(g.blurBig, 0, 0, W, H, g.veilDC, 0, 0, 1, 1, veil);
        }
        DrawOpeningPage(true);                               // and the page as it is, for when all this fades away
        BitBlt(g.sharpDC, 0, 0, W, H, target, 0, 0, SRCCOPY);
        g.hits.clear();
        g.scope = 2;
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
    if (g.lightOn) { g.lightOn = false; g.lightAt = NowMs(); const RECT r = LightRect(); g.powerOnly = false; InvalidateRect(g.hwnd, &r, FALSE); }
}

void DrawMouseLight(const RECT& dirty) {
    const float goal = g.lightOn && g.motion ? 1.0f : 0.0f;
    if (g.lightLevel != goal) {                              // fades in and out
        const float step = (float)std::clamp((g.now - g.lightAt) / 200, 0.02, 1.0);
        g.lightLevel = goal > g.lightLevel ? std::min(goal, g.lightLevel + step) : std::max(goal, g.lightLevel - step);
        g.lightAt = g.now;
        if (g.lightLevel != goal) { g.animating = true; g.moving.push_back(LightRect()); }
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

void Paint(HDC hdc, const RECT& dirty) {
    const RECT power = PowerRect();
    g.powerOnly = g.powerOnly && g.back && !g.bgDirty && g.page == P_HOME && !OverlayOpen() && !g.tip && EqualRect(&dirty, &power);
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
    const bool whole = dirty.left <= 0 && dirty.top <= 0 && dirty.right >= g.backW && dirty.bottom >= g.backH;
    const bool intro = IntroRunning();                       // decided once, so a frame is all opening or all page
    if (intro) g.powerOnly = false;

    if (!g.powerOnly) ++g.frame;
    g.now = NowMs();
    // What was moving outside of the part that is drawn now still has to get its last frame.
    std::vector<RECT> left;
    for (const RECT& r : g.moving) {
        RECT in{ std::max(0L, r.left), std::max(0L, r.top), std::min((LONG)g.backW, r.right), std::min((LONG)g.backH, r.bottom) };
        if (in.left < in.right && in.top < in.bottom && (in.left < dirty.left || in.top < dirty.top || in.right > dirty.right || in.bottom > dirty.bottom)) left.push_back(in);
    }
    g.moving = std::move(left);
    g.moveAll = g.moveAll && !whole;
    g.animating = g.moveAll || !g.moving.empty();
    if (intro || Transitioning()) Moving(nullptr);           // one more frame after it, for the final state

    if (intro) {
        if (g.introCached != g.introStart) DrawOpeningPage(false);       // DrawWelcome keeps it, blurred
        g.hits.clear();
        g.scope = 2;
        DrawWelcome(g.back);
    } else {
        BitBlt(g.back, dirty.left, dirty.top, dw, dh, g.bg, dirty.left, dirty.top, SRCCOPY);
        DrawMouseLight(dirty);
        g.clip = whole || Transitioning() ? gp::RectF() : gp::RectF(dirty.left / g.sc - 1, dirty.top / g.sc - kTop - 1, dw / g.sc + 2, dh / g.sc + 2);
        {
            gp::Graphics gr(g.back);
            gr.SetClip(gp::Rect(dirty.left, dirty.top, dw, dh));
            SetUpGraphics(gr);
            if (g.powerOnly) DrawPower(gr, kPowerX, kPowerY, kPowerR);
            else DrawAll(gr);
        }
        if (!g.powerOnly) {
            const int was = SaveDC(g.back);
            IntersectClipRect(g.back, dirty.left, dirty.top, dirty.right, dirty.bottom);
            for (const Veil& v : g.veils) {
                const int x = std::max(S(kSide), S(v.r.X)), y = std::max(0, S(v.r.Y + kTop)), x2 = std::min(g.backW, S(v.r.GetRight())), y2 = std::min(g.backH, S(v.r.GetBottom() + kTop));
                if (x2 <= x || y2 <= y) continue;
                const BLENDFUNCTION f{ AC_SRC_OVER, 0, (BYTE)std::lround(255 * v.alpha), 0 };
                GdiAlphaBlend(g.back, x, y, x2 - x, y2 - y, g.bg, x, y, x2 - x, y2 - y, f);
            }
            RestoreDC(g.back, was);
            gp::Graphics gr(g.back);
            gr.SetClip(gp::Rect(dirty.left, dirty.top, dw, dh));
            SetUpGraphics(gr);
            gr.GetTransform(g.base.get());
            DrawTop(gr);
        }
    }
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
            Moving(nullptr);
        } else {
            g.revealStart = 0;
        }
    }
    BitBlt(hdc, dirty.left, dirty.top, dw, dh, g.back, dirty.left, dirty.top, SRCCOPY);
    g.clip = {};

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

// The next frame: only what moves.
void RedrawMoving() {
    if (g.animating) {
        if (g.moveAll || g.moving.empty()) { Redraw(); return; }
        g.powerOnly = false;
        for (const RECT& r : g.moving) InvalidateRect(g.hwnd, &r, FALSE);
        if (AnimRunning() || BreathingWanted()) { const RECT rc = PowerRect(); InvalidateRect(g.hwnd, &rc, FALSE); }
    } else if (Transitioning() || IntroRunning()) {
        Redraw();
    } else if (AnimRunning() || BreathingWanted()) {
        RedrawPower();
    }
}

void SetPage(Page p) {
    HideTip();
    StopHotkeyEdit();
    g.page = p;
    if (g.cfg.lastPage != p) { g.cfg.lastPage = p; ScheduleSave(); }        // the next start opens it again
    g.startup = IsStartupEnabled();
    g.jobResult.clear();
    if (p == P_OPTIMIZE) RefreshOptimize();
    if (p == P_BASS) RefreshBass();
    if (p == P_RUST) RefreshGfx();
    g.hotId = kNone;
    g.hotGroup = 0;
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

const Hit* FindHit(uint64_t id) {
    for (const Hit& h : g.hits) if (h.id == id) return &h;
    return nullptr;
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

// Redraws only what looks different now: what the mouse left and what it is on.
void UpdateHover(float x, float y) {
    const int idx = HitIndexAt(x, y);
    const uint64_t id = idx < 0 ? kNone : g.hits[(size_t)idx].id;
    if (id == g.hotId) return;
    HideTip();
    if (const Hit* h = FindHit(g.hotId)) RedrawArea(h->area);
    g.hotId = id;
    g.hotGroup = 0;
    g.hotHand = false;
    if (idx < 0) return;
    const Hit& h = g.hits[(size_t)idx];
    g.hotGroup = h.group;
    g.hotHand = h.click || h.slider >= 0;
    RedrawArea(h.area);
    if (h.tip) WaitForTip(false);
}

void SetRing(uint64_t id, bool ring) {
    if (id == g.focusId && ring == g.focusRing) return;
    if (const Hit* h = FindHit(g.focusId); h && g.focusRing) RedrawArea(h->area);
    g.focusId = id;
    g.focusRing = ring;
    if (const Hit* h = FindHit(id); h && ring) RedrawArea(h->area);
}

// Moves the keyboard to a control.
void FocusOn(const Hit& target) {
    const Hit h = target;
    HideTip();
    SetRing(h.id, true);
    SetFocus(h.edit ? h.edit : g.hwnd);
    if (h.edit) SendMessageW(h.edit, EM_SETSEL, 0, -1);
    if (h.tip) WaitForTip(true);
}

// Scrolls the list a control is in by one row. False: it is at its end.
bool ScrollList(int list, int dir) {
    if (list < 0 || list >= (int)g.lists.size()) return false;
    const ListReg l = g.lists[(size_t)list];
    const int to = std::clamp(*l.scroll + dir, 0, l.max);
    if (to == *l.scroll) return false;
    *l.scroll = to;
    g.snapScroll = true;
    Redraw();
    UpdateWindow(g.hwnd);
    return true;
}

// Tab and Shift+Tab: the next control, in the order they were drawn.
void MoveFocus(int dir) {
    for (int tries = 0; tries < 2; ++tries) {
        const int n = (int)g.hits.size();
        int at = dir > 0 ? -1 : n;
        for (int i = 0; i < n; ++i) if (g.hits[(size_t)i].id == g.focusId) at = i;
        const int list = at >= 0 && at < n ? g.hits[(size_t)at].list : -1;
        for (int k = 1; k <= n; ++k) {
            const Hit& h = g.hits[(size_t)(((at + dir * k) % n + n) % n)];
            if (!h.focus) continue;
            if (!tries && list >= 0 && h.list != list && ScrollList(list, dir)) break;      // the rows that are out of sight come first
            FocusOn(h);
            return;
        }
    }
}

// The arrow keys: the nearest control in that direction.
void MoveArrow(int dx, int dy) {
    for (int tries = 0; tries < 2; ++tries) {
        const Hit* cur = FindHit(g.focusId);
        if (!cur) { MoveFocus(1); return; }
        const gp::RectF c = cur->r;
        const Hit* best = nullptr;
        float least = 1e9f;
        for (const Hit& h : g.hits) {
            if (!h.focus || h.id == cur->id) continue;
            const float mx = h.r.X + h.r.Width / 2 - c.X - c.Width / 2, my = h.r.Y + h.r.Height / 2 - c.Y - c.Height / 2, ahead = dx * mx + dy * my;
            if (ahead < 4) continue;
            const float aside = dx ? std::max({ 0.0f, h.r.Y - c.GetBottom(), c.Y - h.r.GetBottom() }) : std::max({ 0.0f, h.r.X - c.GetRight(), c.X - h.r.GetRight() });
            const float d = ahead + 4 * aside + 0.3f * std::fabs(dx ? my : mx);
            if (d < least) { least = d; best = &h; }
        }
        if (!tries && dy && cur->list >= 0 && (!best || best->list != cur->list) && ScrollList(cur->list, dy)) continue;
        if (best) FocusOn(*best);
        return;
    }
}

bool KeySlider(const Hit& h, WPARAM vk) {
    if (h.slider < 0 || h.slider >= (int)g.sliders.size()) return false;
    const SliderReg s = g.sliders[(size_t)h.slider];
    const int big = std::max(s.step, (s.max - s.min) / 10);
    int v = *s.v;
    if (vk == VK_LEFT) v -= s.step;
    else if (vk == VK_RIGHT) v += s.step;
    else if (vk == VK_PRIOR) v += big;
    else if (vk == VK_NEXT) v -= big;
    else if (vk == VK_HOME) v = s.min;
    else if (vk == VK_END) v = s.max;
    else return false;
    g.keySlide = true;                                       // the sound page writes its settings when the key is let go
    SetSliderValue(h.slider, v);
    return true;
}

// Returns false for keys that mean nothing here.
bool OnKey(WPARAM vk, bool repeat) {
    const bool ctrl = GetKeyState(VK_CONTROL) < 0, shift = GetKeyState(VK_SHIFT) < 0;
    if (IntroRunning()) {
        if (vk != VK_ESCAPE && vk != VK_RETURN && vk != VK_SPACE) return false;
        StopIntro();
        StartPage(false);
        ShowEdits();
        Redraw();
        return true;
    }
    if (g.hotkeyEdit >= 0) { if (!repeat) CaptureHotkey((unsigned)vk); return true; }
    if (ctrl && vk == 'K') { if (!repeat) OpenSearch(); return true; }
    if (g.search && !g.pending.active && g.dialogs.empty()) {
        if (vk == VK_ESCAPE) CloseSearch();
        else if (vk == VK_UP || vk == VK_DOWN) { g.searchSel = std::max(0, g.searchSel + (vk == VK_UP ? -1 : 1)); Redraw(); }
        else if (vk == VK_RETURN) { if (!repeat) RunFound(g.searchSel); }
        else return false;
        return true;
    }
    if (vk == VK_ESCAPE) {
        if (g.pending.active) RevertPendingResolution();
        else if (!g.dialogs.empty()) EndDialog(false);
        else { HideTip(); SetRing(g.focusId, false); }
        return true;
    }
    if (vk == VK_TAB) { MoveFocus(shift ? -1 : 1); return true; }
    const Hit* cur = g.focusRing || OverlayOpen() ? FindHit(g.focusId) : nullptr;
    if (cur && KeySlider(*cur, vk)) return true;
    if (vk == VK_LEFT || vk == VK_RIGHT) { MoveArrow(vk == VK_LEFT ? -1 : 1, 0); return true; }
    if (vk == VK_UP || vk == VK_DOWN) { MoveArrow(0, vk == VK_UP ? -1 : 1); return true; }
    if ((vk == VK_RETURN || vk == VK_SPACE) && cur && cur->click) {
        if (repeat) return true;
        const Hit h = *cur;                                  // copy: a redraw rebuilds the list
        HideTip();
        h.click();
        return true;
    }
    return false;
}

void OnLButtonDown(float x, float y, bool twice = false) {
    if (IntroRunning()) {                                    // a click skips the opening
        const bool page = NowMs() - g.introStart > kWelcomeFill;      // the page shows already, so the click is meant for it
        StopIntro();
        StartPage(false);
        ShowEdits();
        Redraw();
        if (!page) return;
    }
    UpdateWindow(g.hwnd);                                    // what can be clicked is known once it is drawn, and a quick click can come before that
    HideTip();
    StopHotkeyEdit();
    SetFocus(g.hwnd);
    const int idx = HitIndexAt(x, y);
    SetRing(idx < 0 ? g.focusId : g.hits[(size_t)idx].id, false);
    if (idx < 0) {
        if (g.search) CloseSearch();
        return;
    }
    const Hit hit = g.hits[(size_t)idx];   // copy: a redraw rebuilds the hit list
    if (hit.slider >= 0) {
        g.dragSlider = hit.slider;
        g.resetOnUp = twice;
        SetCapture(g.hwnd);
        if (!twice) SetSliderFromX(hit.slider, x, y);
    } else if (hit.click) {
        hit.click();
    }
}

void PressTab(HWND from) {                                   // out of a text box
    for (const Hit& h : g.hits) if (h.edit == from) { g.focusId = h.id; break; }
    SetFocus(g.hwnd);
    MoveFocus(GetKeyState(VK_SHIFT) < 0 ? -1 : 1);
}

LRESULT CALLBACK EditProc(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR) {
    if (m == WM_KEYDOWN && (w == VK_RETURN || w == VK_ESCAPE)) {
        if (id == 2 && w == VK_RETURN) TryCustomResolution();
        SetFocus(g.hwnd);
        return 0;
    }
    if (m == WM_KEYDOWN && w == VK_TAB) { PressTab(h); return 0; }
    if (m == WM_KEYDOWN && w == 'K' && GetKeyState(VK_CONTROL) < 0) { OpenSearch(); return 0; }
    if (m == WM_CHAR && (w == VK_RETURN || w == VK_ESCAPE || w == VK_TAB || w == 11 /*Ctrl+K*/)) return 0;
    return DefSubclassProc(h, m, w, l);
}

// ------------------------------------------------------------- window ----

bool HasFont(const wchar_t* family) { return gp::FontFamily(family).IsAvailable() != FALSE; }

// The fonts of the real text boxes and their places, which belong to what DrawColor and DrawResolution draw around them.
void PlaceEdits() {
    if (g.nameFont) DeleteObject(g.nameFont);
    if (g.fieldFont) DeleteObject(g.fieldFont);
    g.nameFont = CreateFontW(-S(28), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                             CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, HasFont(L"Segoe UI Variable Display Semib") ? L"Segoe UI Variable Display Semib" : L"Segoe UI");
    g.fieldFont = CreateFontW(-S(14), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                              CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, HasFont(L"Segoe UI Variable Text") ? L"Segoe UI Variable Text" : L"Segoe UI");
    SendMessageW(g.name, WM_SETFONT, (WPARAM)g.nameFont, TRUE);
    SendMessageW(g.name, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, 0);
    SetWindowPos(g.name, nullptr, S(kX0), S(20 + kTop), S(360), S(38), SWP_NOZORDER | SWP_NOACTIVATE);
    FitNameEdit();
    for (int i = 0; i < 3; ++i) {
        SendMessageW(g.resEdit[i], WM_SETFONT, (WPARAM)g.fieldFont, TRUE);
        SetWindowPos(g.resEdit[i], nullptr, S(kFieldX + i * kFieldStep + 6), S(kFieldY + 8 + kTop), S(kFieldW - 12), S(20), SWP_NOZORDER | SWP_NOACTIVATE);
    }
}

// As big as Windows' scaling asks for, but never bigger than the screen.
float BestScale(const RECT& work) {
    return std::max(0.5f, std::min({ g.dpi / 96.0f, (work.right - work.left) / kW, (work.bottom - work.top) / (kH + kTop) }));
}

void Rescale(float sc) {
    if (std::fabs(sc - g.sc) < 0.001f) return;
    g.sc = sc;
    if (g.back) { DeleteDC(g.back); DeleteObject(g.backBmp); g.back = nullptr; }      // Paint makes a new one
    if (g.snap) { DeleteDC(g.snap); DeleteObject(g.snapBmp); g.snap = nullptr; }
    g.revealStart = 0;
    g.lightOn = false;
    g.lightLevel = 0;
    g.moving.clear();
    g.rustLogo.reset();
    g.rustLogoTried = false;
    g.tip = nullptr;
    PlaceEdits();
}

// Keeps the whole window on a screen, also when a game or the user changes the resolution.
void FitWindow(bool first = false) {
    if (!g.name || IsIconic(g.hwnd)) return;
    RECT now;
    GetWindowRect(g.hwnd, &now);
    POINT at{ now.left, now.top };
    if (g.haveHome && MonitorFromPoint({ g.home.x + 40, g.home.y + 10 }, MONITOR_DEFAULTTONULL)) at = g.home;      // back to where the user put it
    MONITORINFO mi{ sizeof(mi) };
    if (!GetMonitorInfoW(first ? MonitorFromWindow(g.hwnd, MONITOR_DEFAULTTOPRIMARY) : MonitorFromPoint({ at.x + 40, at.y + 10 }, MONITOR_DEFAULTTONEAREST), &mi)) return;
    const RECT& w = mi.rcWork;
    Rescale(BestScale(w));
    const int cx = S(kW), cy = S(kH + kTop);
    if (first) { g.home = at = { (w.left + w.right - cx) / 2, (w.top + w.bottom - cy) / 2 }; g.haveHome = true; }
    at.x = std::max(w.left, std::min(at.x, w.right - cx));
    at.y = std::max(w.top, std::min(at.y, w.bottom - cy));
    if (first || at.x != now.left || at.y != now.top || cx != now.right - now.left || cy != now.bottom - now.top)
        SetWindowPos(g.hwnd, nullptr, at.x, at.y, cx, cy, SWP_NOZORDER | SWP_NOACTIVATE | (first ? SWP_FRAMECHANGED : 0));
    Redraw();
}

void CreateUi() {
    g.name = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | ES_AUTOHSCROLL, 0, 0, 10, 10, g.hwnd, (HMENU)(INT_PTR)IDC_NAME, g.inst, nullptr);
    SendMessageW(g.name, EM_LIMITTEXT, 40, 0);
    SetWindowSubclass(g.name, EditProc, 1, 0);
    for (int i = 0; i < 3; ++i) {                            // they sit inside the rounded boxes that DrawResolution draws
        g.resEdit[i] = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | ES_NUMBER | ES_CENTER | ES_AUTOHSCROLL, 0, 0, 10, 10, g.hwnd, (HMENU)(INT_PTR)(IDC_RESW + i), g.inst, nullptr);
        SendMessageW(g.resEdit[i], EM_LIMITTEXT, i == 2 ? 3 : 5, 0);
        SetWindowSubclass(g.resEdit[i], EditProc, 2, 0);
    }
    PlaceEdits();
    FitWindow(true);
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
        RegisterHotkeys();
        g.hook = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, OnWinEvent, 0, 0, WINEVENT_OUTOFCONTEXT);
        SetTimer(hwnd, TIMER_KEEPALIVE, 2000, nullptr);
        SetTimer(hwnd, TIMER_POLL, 1000, nullptr);
        g.rgb.Start([] { PostMessageW(g.hwnd, WM_APP_RGB, 0, 0); });
        SetPage(g.cfg.lastPage > 0 && g.cfg.lastPage < P_COUNT ? (Page)g.cfg.lastPage : P_HOME);
        Sync(true);
        WarmHolo();
        if (g.cfg.fps.enabled) StartFps(false);              // no permission prompt while Windows starts
        return 0;

    case WM_NCCALCSIZE:                                      // the page also covers the title bar
        if (wp) return 0;
        break;

    case WM_NCHITTEST: {
        POINT pt{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        ScreenToClient(hwnd, &pt);
        const float x = pt.x / g.sc, y = pt.y / g.sc - kTop;
        if (g.hits.empty() && !IntroRunning()) UpdateWindow(hwnd);        // right after the opening, or the buttons up here would move the window
        return y < 74 && y > -kTop - 1 && HitIndexAt(x, y) < 0 && !IntroRunning() ? HTCAPTION : HTCLIENT;
    }

    case WM_SETTINGCHANGE:
        UpdateMotion();
        if (wp == SPI_SETWORKAREA) FitWindow();
        break;

    case WM_EXITSIZEMOVE: {
        RECT r;
        GetWindowRect(hwnd, &r);
        g.home = { r.left, r.top };
        g.haveHome = true;
        break;
    }

    case WM_SIZE:
        if (static bool away = false; (wp == SIZE_MINIMIZED) != away && g.name) {
            away = !away;
            if (away) { HideTip(); g.lightOn = false; g.lightLevel = 0; EnsureAnimTimer(); }
            else FitWindow();
            UpdateRgb();                                     // the lights page asks for its devices only while it can be seen
        }
        return 0;

    case WM_SHOWWINDOW:
        PostMessageW(hwnd, WM_APP_EDITS, 0, 0);
        break;

    case WM_APP_EDITS:
        ShowEdits();
        UpdateRgb();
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
            const bool hand = (g.hotId != kNone && g.hotHand) || g.dragSlider >= 0;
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
        if (g.dragSlider >= 0) {
            if (g.resetOnUp && std::abs(GET_X_LPARAM(lp) - g.pressAt.x) + std::abs(GET_Y_LPARAM(lp) - g.pressAt.y) > S(3)) g.resetOnUp = false;
            if (!g.resetOnUp) SetSliderFromX(g.dragSlider, x, y);
        }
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
        if (g.dragSlider < 0) UpdateHover(-1e6f, -1e6f);
        return 0;

    case WM_KEYDOWN:
        if (OnKey(wp, (lp & 0x40000000) != 0)) return 0;
        break;

    case WM_SYSKEYDOWN:                                      // keys with Alt, and F10
        if (g.hotkeyEdit < 0) break;
        g.eatSpace = wp == VK_SPACE;
        if (!(lp & 0x40000000)) CaptureHotkey((unsigned)wp);
        return 0;

    case WM_SYSCHAR:
        if (wp != VK_SPACE || g.eatSpace) return 0;          // there is no menu, so Windows would only beep
        break;

    case WM_SYSKEYUP:
    case WM_KEYUP:
        g.eatSpace = false;
        if (g.keySlide) {
            g.keySlide = false;
            ScheduleSave();
            if (g.page == P_BASS) ApplyBass(false);
        }
        break;

    case WM_CHAR:
        if (!g.search || !g.dialogs.empty() || g.pending.active) return 0;
        if (wp == 8) { if (!g.query.empty()) g.query.pop_back(); }
        else if (wp < 32 || wp == 127 || g.query.size() >= 40) return 0;
        else g.query += (wchar_t)wp;
        g.searchSel = 0;
        Redraw();
        return 0;

    case WM_CONTEXTMENU:                                     // Shift+F10 or the menu key; the mouse uses WM_RBUTTONUP
        if (lp == -1) if (const Hit* h = FindHit(g.focusId); h && g.focusRing && h->rclick) { const auto menu = h->rclick; menu(); }
        return 0;

    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK:                                   // the second of two quick clicks is a click like any other
        g.pressAt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        OnLButtonDown(GET_X_LPARAM(lp) / g.sc, GET_Y_LPARAM(lp) / g.sc - kTop, msg == WM_LBUTTONDBLCLK);
        return 0;

    case WM_LBUTTONUP:
        if (g.dragSlider >= 0) {
            const int sid = std::exchange(g.dragSlider, -1);
            ReleaseCapture();
            if (std::exchange(g.resetOnUp, false) && sid < (int)g.sliders.size()) SetSliderValue(sid, g.sliders[(size_t)sid].def);
            ScheduleSave();
            if (g.page == P_BASS) ApplyBass(false);
            UpdateHover(GET_X_LPARAM(lp) / g.sc, GET_Y_LPARAM(lp) / g.sc - kTop);
            Redraw();
        }
        return 0;

    case WM_CAPTURECHANGED:
        if (g.dragSlider >= 0) { g.dragSlider = -1; ScheduleSave(); if (g.page == P_BASS) ApplyBass(false); Redraw(); }
        return 0;

    case WM_MBUTTONUP:
        if (g.hotkeyEdit == kEditZoom) CaptureHotkey(VK_MBUTTON);
        return 0;

    case WM_XBUTTONUP:
        if (g.hotkeyEdit == kEditZoom) CaptureHotkey(GET_XBUTTON_WPARAM(wp) == XBUTTON1 ? VK_XBUTTON1 : VK_XBUTTON2);
        return TRUE;

    case WM_RBUTTONUP: {
        if (g.hotkeyEdit == kEditZoom) { CaptureHotkey(VK_RBUTTON); return 0; }
        if (IntroRunning()) return 0;
        HideTip();
        const float x = GET_X_LPARAM(lp) / g.sc, y = GET_Y_LPARAM(lp) / g.sc - kTop;
        const int idx = HitIndexAt(x, y);
        if (idx < 0) return 0;
        const Hit hit = g.hits[(size_t)idx];
        if (hit.slider >= 0) {
            if (g.dragSlider >= 0) { g.dragSlider = -1; ReleaseCapture(); }
            SetSliderValue(hit.slider, g.sliders[(size_t)hit.slider].def);
            if (g.page == P_BASS) ApplyBass(false);
        } else if (hit.rclick) {
            hit.rclick();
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
            if (g.page == P_BASS) { if (g.bassLocked) SetTimer(hwnd, TIMER_BASS, 700, nullptr); else ApplyBass(false); }       // one question, not one per notch
        } else {
            for (const ListReg& l : g.lists) if (l.area.Contains(x, y)) {
                const int to = std::clamp(*l.scroll - dir, 0, l.max);
                if (to == *l.scroll) break;
                *l.scroll = to;
                HideTip();
                Redraw();
                break;
            }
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
        if (id >= IDC_RESW && id <= IDC_RESHZ) {             // the box around it shows which one is being typed in
            if (code == EN_SETFOCUS || code == EN_KILLFOCUS) Redraw();
            return 0;
        }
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
        if (g.page == P_RGB && UiVisible()) Redraw();
        return 0;

    case WM_APP_JOB: {
        const std::unique_ptr<std::wstring> text(reinterpret_cast<std::wstring*>(lp));
        g.job.clear();
        g.jobResult = *text;
        RefreshOptimize();
        if (g.jobNext) { const auto next = std::move(g.jobNext); g.jobNext = nullptr; next(); }
        if (g.bassLater) { const SoundSettings s = *g.bassLater; g.bassLater.reset(); AskForSound(s); }
        else if (g.page == P_BASS && g.dragSlider < 0 && !g.keySlide) RefreshBass();
        Redraw();
        return 0;
    }

    case WM_APP_FANS:
        OnFanStatus();
        return 0;

    case WM_APP_SOUND: {                                     // Windows plays on another output now, like a headset that was plugged in
        SoundSettings wanted = g.sound;
        const int moved = MoveSound(g.output.id, g.sound, &wanted);
        RefreshBass();
        if (moved == BASS_DENIED) AskForSound(wanted);
        if (g.page == P_BASS) Redraw();
        return 0;
    }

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
        if (g.closing) return 0;
        if (wp == TIMER_SAVE) { KillTimer(hwnd, TIMER_SAVE); SaveNow(); }
        else if (wp == TIMER_KEEPALIVE) {
            g.engine.Reassert();                             // also with Power off: the driver may still owe the old values
            KeepOriginals();
            UpdateCrosshair();                               // the game's window may have moved
            g.overlay.KeepOnTop();
            if (g.trayMissing) { TrayAdd(); UpdateStatus(); }
        }
        else if (wp == TIMER_POLL) {
            OnForeground();
            static unsigned polls = 0;
            if (++polls % 2 == 0) UpdateQuiet();             // programs that started meanwhile
            PollRgb();
            if (g.page == P_OPTIMIZE && g.job.empty() && UiVisible() && GetTickCount64() - g.optChecked > 4000) { RefreshOptimize(); Redraw(); }
            if (g.page == P_BASS && g.dragSlider < 0 && !g.keySlide && !g.bassLater && UiVisible() && GetTickCount64() - g.bassChecked > 4000) { RefreshBass(); Redraw(); }
            if (const int now = g.fps.Now(); g.page == P_FPS && now != g.fpsShown) { g.fpsShown = now; Redraw(); }
            if (const int now = HoloState(); g.page == P_RUST && !g.rustTab && now != g.holoShown) { g.holoShown = now; Redraw(); }
            if (g.cfg.gfx.pending && g.dragSlider < 0 && !RustRunning()) ApplyGfx();
            else if (g.page == P_RUST && g.rustTab == 1 && g.dragSlider < 0 && UiVisible() && GetTickCount64() - g.gfxChecked > 3000) { RefreshGfx(); Redraw(); }
        }
        else if (wp == TIMER_FPS) UpdateFps();
        else if (wp == TIMER_AIM) UpdateHolo();
        else if (wp == TIMER_ZOOM) UpdateZoom();
        else if (wp == TIMER_CROSS) { if (AimHeld() != g.crossAim) UpdateCrosshair(); }
        else if (wp == TIMER_TIP) ShowTip();
        else if (wp == TIMER_BASS) { if (g.page == P_BASS) ApplyBass(false); else KillTimer(hwnd, TIMER_BASS); }
        else if (wp == TIMER_ANIM) {
            if (FramesWanted() || BreathingWanted()) RedrawMoving();
            else EnsureAnimTimer();
        }
        else if (wp == TIMER_RES) {
            if (g.pending.active && GetTickCount64() >= g.pending.deadline) RevertPendingResolution();
            else Redraw();
        }
        return 0;

    case WM_ACTIVATE:
        HideTip();
        if (LOWORD(wp) == WA_INACTIVE) StopHotkeyEdit();
        PostMessageW(hwnd, WM_APP_FG, 0, 0);
        break;

    case WM_DISPLAYCHANGE:
        if (g.closing) return 0;
        screenInfo.read = -1e9;
        g.engine.RefreshMonitors();
        ApplyCurrent(true);
        UpdateCrosshair();
        FitWindow();
        Redraw();
        return 0;

    case WM_POWERBROADCAST:
        if (!g.closing && (wp == PBT_APMRESUMEAUTOMATIC || wp == PBT_APMRESUMESUSPEND)) { g.engine.RefreshHardware(); g.gameResTried.clear(); Sync(true); g.rgb.ReapplySoon(); g.fans.Reapply(); }
        return TRUE;

    case WM_CLOSE:
        if (IntroRunning()) StopIntro();
        HideTip();
        if (g.search) CloseSearch();
        ShowWindow(hwnd, SW_HIDE);
        g.lightOn = false;
        g.lightLevel = 0;
        EnsureAnimTimer();
        UpdateRgb();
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
        ReleaseHotkeys();
        StopWatchingSound();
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

    FpsCleanUp();                                            // what a crashed copy left behind

    g.inst = inst;
    g.dpi = GetDpiForSystem();
    g.sc = g.dpi / 96.0f;
    g.startHidden = cmdLine && wcsstr(cmdLine, L"--tray") != nullptr;

    INITCOMMONCONTROLSEX icc{ sizeof(icc), ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&icc);
    gp::GdiplusStartupInput gsi;
    gp::GdiplusStartup(&g.gdipToken, &gsi, nullptr);

    g.fTitle   = MakeFont(L"Segoe UI Variable Display Semib", 28.0f, gp::FontStyleRegular);
    g.fCard    = MakeFont(L"Segoe UI Variable Display Semib", 18.0f, gp::FontStyleRegular);
    g.fBig     = MakeFont(L"Segoe UI Variable Display Semib", 32.0f, gp::FontStyleRegular);
    g.fBody    = MakeFont(L"Segoe UI Variable Text", 14.0f, gp::FontStyleRegular);
    g.fSeg     = MakeFont(L"Segoe UI Variable Text Semibold", 14.0f, gp::FontStyleRegular);
    g.fSmall   = MakeFont(L"Segoe UI Variable Small", 12.0f, gp::FontStyleRegular);
    g.fSection = MakeFont(L"Segoe UI Variable Small Semibol", 12.0f, gp::FontStyleRegular);
    g.fIcon    = MakeFont(L"Segoe Fluent Icons", 18.0f, gp::FontStyleRegular);
    g.fIconSm  = MakeFont(L"Segoe Fluent Icons", 12.0f, gp::FontStyleRegular);
    g.fIconBig = MakeFont(L"Segoe Fluent Icons", 44.0f, gp::FontStyleRegular);

    if (!LoadConfig(g.cfg, &g.notice) || g.cfg.profiles.empty()) {
        SeedDefaults(g.cfg);
        if (g.notice.empty()) g.cfg.recovery[L"Original0"] = L"1";      // the first start ever: the screen is still the user's own
        SaveNow();
    }
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);     // the sound settings need it
    SetQuietDir(ConfigDir());
    SetSoundDir(ConfigDir());                                // the user's own sound values are kept there until they are put back
    UpdateOldBass();
    g.sound.strength = g.cfg.footsteps;
    g.base = std::make_unique<gp::Matrix>();
    UpdateMotion();
    ApplyTheme(FindTheme(g.cfg.theme), false);
    // If it was ON last time (clean exit or crash), the screen still shows our colors, so the
    // "original" state to restore on Off is what was noted then, or else the plain driver default, not what is on screen now.
    RecoverModes(KeptOriginals(L"Mode"));                    // a game's resolution that a crash left behind
    const bool noted = g.engine.LoadOriginals(KeptOriginals(L"Original"));
    g.engine.Init(noted || g.cfg.enabled || g.cfg.leftApplied);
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
    RefreshBass();
    WatchSoundOutput(hwnd, WM_APP_SOUND);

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
            RedrawMoving();
            UpdateWindow(hwnd);
            DwmFlush();
            if (NowMs() - start < 3) Sleep(5);
        } else {
            WaitMessage();
        }
    }

    for (auto* f : { &g.fTitle, &g.fCard, &g.fBig, &g.fBody, &g.fSeg, &g.fSmall, &g.fSection, &g.fIcon, &g.fIconSm, &g.fIconBig }) f->reset();
    g.base.reset(); g.rustLogo.reset();
    gp::GdiplusShutdown(g.gdipToken);
    DeleteObject(g.nameFont);
    DeleteObject(g.fieldFont);
    DeleteObject(g.bgBrush);
    DeleteObject(g.fieldBrush);
    if (mutex) { ReleaseMutex(mutex); CloseHandle(mutex); }
    return 0;
}
