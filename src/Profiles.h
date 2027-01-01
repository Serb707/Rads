#pragma once
#include <map>
#include <string>
#include <vector>

// All values are stored as integers so they map 1:1 onto slider positions.
struct ColorSettings {
    int brightness  = 0;    // -50..50
    int contrast    = 0;    // -50..50
    int gamma       = 100;  // 50..250  (gamma = value / 100)
    int shadows     = 0;    // 0..100   shadow lift
    int temperature = 0;    // -100 (warm) .. 100 (cool)
    int red         = 100;  // 50..150 %
    int green       = 100;  // 50..150 %
    int blue        = 100;  // 50..150 %
    int vibrance    = 50;   // 0..100, 50 = neutral (GPU driver vibrance / saturation)
    int saturation  = 100;  // 0..200 % (software color filter)
    int hue         = 0;    // -180..180 degrees

    bool operator==(const ColorSettings&) const = default;
};

struct FieldDef {
    const wchar_t* key;      // INI key
    const wchar_t* label;    // UI label
    int min, max, def;
    int ColorSettings::*member;
    const wchar_t* tip;
};

extern const FieldDef kFields[];
extern const int kFieldCount;
constexpr int kMaxFields = 16;

struct Profile {
    std::wstring name;
    std::vector<std::wstring> exes;   // lower-case file names, e.g. L"cs2.exe"
    ColorSettings s;
};

struct CrosshairSettings {
    bool enabled = false;
    bool onlyInGames = false;   // only while a game with a game config is focused
    int style = 0;              // 0 cross, 1 cross + dot, 2 dot, 3 circle, 4 T
    unsigned color = 0x00FF78;  // 0xRRGGBB
    int length = 8;             // arm length, px
    int thickness = 2;          // px
    int gap = 4;                // px from center
    int dot = 2;                // dot size, px
    int circle = 10;            // circle radius, px
    int outline = 1;            // black outline, px
    int opacity = 100;          // %
    bool hideOnAim = false;     // hidden while the right mouse button is held
    bool operator==(const CrosshairSettings&) const = default;
};

// Settings applied automatically while a game is focused.
struct GameConfig {
    std::wstring exe;           // lower-case, e.g. L"cs2.exe"
    std::wstring profile;       // color profile name; empty = keep the activated profile
    int crosshair = 0;          // 0 = use global setting, 1 = always on, 2 = always off
    int resW = 0, resH = 0;     // 0 = keep the desktop resolution
    int resHz = 0;              // 0 = highest refresh rate available for that resolution
};

// PC lighting (through OpenRGB). Off by default: nothing is touched until the user turns it on.
struct RgbSettings {
    bool enabled = false;
    int effect = 0;                   // 0 solid, 1 breathing, 2 color cycle, 3 rainbow
    unsigned color = 0x8B5CF6;        // 0xRRGGBB
    int brightness = 100;             // %
    int speed = 50;                   // %
    std::vector<std::wstring> skip;   // device names to leave alone
    struct ZoneSize {                 // LEDs on a fan / strip header, chosen by the user
        std::wstring device;
        int zone = 0, leds = 0;
        bool operator==(const ZoneSize&) const = default;
    };
    std::vector<ZoneSize> zones;
    bool operator==(const RgbSettings&) const = default;
};

struct FanSetting {
    bool manual = false;              // false = automatic (BIOS / driver)
    int percent = 60;
    bool operator==(const FanSetting&) const = default;
};

// Rust page: gives the holosight's reticle another color, see HoloRemap and, for the whole screen, ColorEngine::SetHolo.
struct HoloSettings {
    bool enabled = false;
    int color = 1;                    // the reticle's color in Rust: 0 red, 1 green, 2 cyan, 3 blue
    int target = 0;                   // what it turns into: 0 black, 1 white, 2 pink, 3 yellow, 4 red, 5 blue, 6 cyan, 7 green
    int strength = 75;                // 0..100
    int thick = 0;                    // px thicker, or below 0 thinner down to a hairline at -6
    bool aimOnly = true;              // only while the right mouse button is down
    bool wholeScreen = false;         // change that color everywhere with Windows' color filter, not only on the holo
};

// Rust page: a circle in the middle of the game that shows it bigger, see Zoom.h.
struct ZoomSettings {
    bool enabled = false;
    int zoom = 30;                    // 15..120, in tenths: 30 = 3x
    int size = 35;                    // 10..95, % of the game's height
    unsigned key = 5;                 // virtual key or mouse button: VK_XBUTTON1, a button at the side of the mouse
    bool hold = true;                 // only while the key is down; otherwise it switches
    bool operator==(const ZoomSettings&) const = default;
};

// The frame rate shown over the program in front, see Fps.h.
struct FpsSettings {
    bool enabled = false;
    int corner = 0;                   // 0 top left, 1 top right, 2 bottom left, 3 bottom right
    int size = 22;                    // 14..48 px
    unsigned color = 0x00FF78;        // 0xRRGGBB
    bool low = false;                 // also the 1% low
    bool panel = true;                // dark box behind it
    bool fullscreenOnly = false;
    bool frameTimes = false;          // also a line with the time of each frame
    bool operator==(const FpsSettings&) const = default;
};

// Rust's own graphics settings, see RustGfx.h.
struct GfxSettings {
    int level = 0;                    // 0 the player's own, 1 light, 2 potato, 3 ultra potato
    int scale = 100;                  // render resolution, 40..100 %
    bool pending = false;             // waits for Rust to close
};

// A keyboard shortcut, in the numbers RegisterHotKey takes.
struct Hotkey {
    unsigned mods = 0;                // MOD_ALT 1, MOD_CONTROL 2, MOD_SHIFT 4, MOD_WIN 8
    unsigned key = 0;                 // virtual key; 0 = disabled
    bool operator==(const Hotkey&) const = default;
};
struct HotkeySettings {
    Hotkey power{ 3, 'V' }, crosshair{ 3, 'X' }, fps{ 3, 'F' };
    Hotkey profiles{ 3, '1' };        // the first of nine keys in a row: '1', VK_NUMPAD1 or VK_F1
    bool operator==(const HotkeySettings&) const = default;
};

struct AppConfig {
    std::wstring theme;                        // see Themes.h
    bool startupSound = true;                 // the Geiger crackle of the opening
    bool animations = true;
    std::map<std::wstring, FanSetting> fans;   // by fan id; entries are never removed while running
    std::vector<Profile> profiles;    // profiles[0] is the "Desktop (default)" fallback
    std::vector<GameConfig> games;
    CrosshairSettings crosshair;
    RgbSettings rgb;
    HoloSettings holo;
    ZoomSettings zoom;
    FpsSettings fps;
    GfxSettings gfx;
    int selected = 0;
    bool autoSwitch = true;
    bool enabled = true;
    bool stretchRes = true;            // lower resolutions fill the screen (GPU scaling), no black bars
    bool leftApplied = false;          // colors were still applied when the app last exited
    HotkeySettings hotkeys;
    int footsteps = 100;               // Sound page: strength of "Footsteps & headshots", 0..100. 100 = the full effect
    bool quietOthers = false;          // Sound page: turn other programs down while a game is in front, see Quiet.h
    int lastPage = 0;                  // the page that was open; check it against P_COUNT
    std::map<std::wstring, std::wstring> recovery;   // what to put back after a crash (ramp, vibrance, resolution); empty = nothing
    std::wstring monitor;             // empty = all displays, else e.g. L"\\\\.\\DISPLAY1"
};

std::wstring ConfigDir();
std::wstring ConfigPath();
// False: nothing could be loaded and cfg is unchanged. note: a sentence for the user if the settings were damaged or came from profiles.bak.
bool LoadConfig(AppConfig& cfg, std::wstring* note = nullptr);
bool SaveConfig(const AppConfig& cfg, std::wstring* error = nullptr);       // error: a sentence for the user
bool ExportConfig(const AppConfig& cfg, const std::wstring& file, std::wstring* error = nullptr);
bool ImportConfig(AppConfig& cfg, const std::wstring& file, std::wstring* error = nullptr);   // cfg only changes if the whole file is valid
bool ValidHotkey(const Hotkey& k);                                          // false for keys that would get in the way of typing
bool ValidZoomKey(unsigned vk);                                             // false for the left button, Esc and the Windows keys
void SeedDefaults(AppConfig& cfg);
int  FindGame(const AppConfig& cfg, const std::wstring& exeLower);           // -1 if none
int  ProfileIndexByName(const AppConfig& cfg, const std::wstring& name);    // -1 if none
bool IsToneNeutral(const ColorSettings& s);
