#define NOMINMAX
#include "Profiles.h"
#include <windows.h>
#include <shlobj.h>
#include <algorithm>
#include <cwctype>
#include <iterator>

const FieldDef kFields[] = {
    { L"Brightness",  L"Brightness",       -50,  50,   0, &ColorSettings::brightness,
      L"Raises or lowers the overall image level. Uses the GPU gamma ramp, so it also works in exclusive fullscreen." },
    { L"Contrast",    L"Contrast",         -50,  50,   0, &ColorSettings::contrast,
      L"Expands (+) or compresses (-) the difference between darks and lights." },
    { L"Gamma",       L"Gamma",             50, 250, 100, &ColorSettings::gamma,
      L"Midtone brightness. Higher values brighten midtones without washing out pure black." },
    { L"Shadows",     L"Shadow boost",       0, 100,   0, &ColorSettings::shadows,
      L"Lifts only the dark areas so enemies hiding in shadows are easier to spot." },
    { L"Temperature", L"Color temperature", -100, 100, 0, &ColorSettings::temperature,
      L"Warm (less blue, easier on the eyes at night) to cool (crisper, bluer)." },
    { L"Red",         L"Red gain",          50, 150, 100, &ColorSettings::red,
      L"Strength of the red channel." },
    { L"Green",       L"Green gain",        50, 150, 100, &ColorSettings::green,
      L"Strength of the green channel." },
    { L"Blue",        L"Blue gain",         50, 150, 100, &ColorSettings::blue,
      L"Strength of the blue channel." },
    { L"Vibrance",    L"Digital vibrance",   0, 100,  50, &ColorSettings::vibrance,
      L"Color intensity set in the GPU driver (NVIDIA Digital Vibrance / AMD Saturation). Works in exclusive fullscreen. 50% = neutral." },
    { L"Saturation",  L"Saturation",         0, 200, 100, &ColorSettings::saturation,
      L"Software color filter (Windows color matrix). Works in windowed and borderless games, applies to all displays." },
    { L"Hue",         L"Hue shift",       -180, 180,   0, &ColorSettings::hue,
      L"Rotates every color around the color wheel. Software filter, applies to all displays." },
};
const int kFieldCount = (int)std::size(kFields);

static_assert(std::size(kFields) <= kMaxFields);

std::wstring ConfigDir() {
    std::wstring dir;
    PWSTR p = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &p))) {
        dir = p;
        CoTaskMemFree(p);
    } else {
        dir = L".";
    }
    dir += L"\\SerbiaWare";
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir;
}

std::wstring ConfigPath() { return ConfigDir() + L"\\profiles.ini"; }

static std::wstring ReadStr(const std::wstring& file, const std::wstring& sec, const wchar_t* key, const wchar_t* def) {
    std::wstring buf(8192, L'\0');
    DWORD n = GetPrivateProfileStringW(sec.c_str(), key, def, buf.data(), (DWORD)buf.size(), file.c_str());
    buf.resize(n);
    return buf;
}

static int ReadInt(const std::wstring& file, const std::wstring& sec, const wchar_t* key, int def) {
    std::wstring s = ReadStr(file, sec, key, L"");
    return s.empty() ? def : _wtoi(s.c_str());
}

static std::vector<std::wstring> SplitExes(const std::wstring& s) {
    std::vector<std::wstring> out;
    size_t start = 0;
    while (start <= s.size()) {
        size_t end = s.find(L';', start);
        if (end == std::wstring::npos) end = s.size();
        std::wstring item = s.substr(start, end - start);
        while (!item.empty() && iswspace(item.front())) item.erase(item.begin());
        while (!item.empty() && iswspace(item.back())) item.pop_back();
        if (!item.empty()) {
            CharLowerBuffW(item.data(), (DWORD)item.size());
            out.push_back(item);
        }
        start = end + 1;
    }
    return out;
}

bool LoadConfig(AppConfig& cfg) {
    const std::wstring f = ConfigPath();
    if (GetFileAttributesW(f.c_str()) == INVALID_FILE_ATTRIBUTES) return false;
    const int n = ReadInt(f, L"General", L"Count", 0);
    if (n <= 0) return false;

    cfg.profiles.clear();
    for (int i = 0; i < n; ++i) {
        const std::wstring sec = L"Profile" + std::to_wstring(i);
        Profile p;
        p.name = ReadStr(f, sec, L"Name", L"Profile");
        if (p.name.empty()) p.name = L"Profile";
        if (i > 0) p.exes = SplitExes(ReadStr(f, sec, L"Programs", L""));
        for (int k = 0; k < kFieldCount; ++k) {
            const FieldDef& fd = kFields[k];
            p.s.*fd.member = std::clamp(ReadInt(f, sec, fd.key, fd.def), fd.min, fd.max);
        }
        cfg.profiles.push_back(std::move(p));
    }
    cfg.selected   = std::clamp(ReadInt(f, L"General", L"Selected", 0), 0, n - 1);
    cfg.autoSwitch = ReadInt(f, L"General", L"AutoSwitch", 1) != 0;
    cfg.enabled    = ReadInt(f, L"General", L"Enabled", 1) != 0;
    cfg.monitor    = ReadStr(f, L"General", L"Monitor", L"");
    cfg.leftApplied = ReadInt(f, L"General", L"LeftApplied", 0) != 0;
    cfg.theme = ReadStr(f, L"General", L"Theme", L"midnight");
    cfg.animations = ReadInt(f, L"General", L"Animations", 1) != 0;
    cfg.startupSound = ReadInt(f, L"General", L"StartupSound", 1) != 0;
    cfg.stretchRes = ReadInt(f, L"General", L"StretchRes", 1) != 0;

    CrosshairSettings& c = cfg.crosshair;
    const CrosshairSettings d{};
    c.enabled     = ReadInt(f, L"Crosshair", L"Enabled", 0) != 0;
    c.onlyInGames = ReadInt(f, L"Crosshair", L"OnlyInGames", 0) != 0;
    c.style       = std::clamp(ReadInt(f, L"Crosshair", L"Style", d.style), 0, 4);
    c.color       = (unsigned)wcstoul(ReadStr(f, L"Crosshair", L"Color", L"00FF78").c_str(), nullptr, 16) & 0xFFFFFF;
    c.length      = std::clamp(ReadInt(f, L"Crosshair", L"Length", d.length), 1, 40);
    c.thickness   = std::clamp(ReadInt(f, L"Crosshair", L"Thickness", d.thickness), 1, 10);
    c.gap         = std::clamp(ReadInt(f, L"Crosshair", L"Gap", d.gap), 0, 20);
    c.dot         = std::clamp(ReadInt(f, L"Crosshair", L"Dot", d.dot), 1, 10);
    c.circle      = std::clamp(ReadInt(f, L"Crosshair", L"Circle", d.circle), 3, 40);
    c.outline     = std::clamp(ReadInt(f, L"Crosshair", L"Outline", d.outline), 0, 3);
    c.opacity     = std::clamp(ReadInt(f, L"Crosshair", L"Opacity", d.opacity), 10, 100);

    RgbSettings& r = cfg.rgb;
    r.enabled    = ReadInt(f, L"RGB", L"Enabled", 0) != 0;
    r.effect     = std::clamp(ReadInt(f, L"RGB", L"Effect", 0), 0, 3);
    r.color      = (unsigned)wcstoul(ReadStr(f, L"RGB", L"Color", L"8B5CF6").c_str(), nullptr, 16) & 0xFFFFFF;
    r.brightness = std::clamp(ReadInt(f, L"RGB", L"Brightness", 100), 0, 100);
    r.speed      = std::clamp(ReadInt(f, L"RGB", L"Speed", 50), 0, 100);
    r.skip.clear();
    for (int i = 0, n2 = std::clamp(ReadInt(f, L"RGB", L"SkipCount", 0), 0, 128); i < n2; ++i)
        r.skip.push_back(ReadStr(f, L"RGB", (L"Skip" + std::to_wstring(i)).c_str(), L""));
    r.zones.clear();
    for (int i = 0, n2 = std::clamp(ReadInt(f, L"RGB", L"HeaderCount", 0), 0, 256); i < n2; ++i) {
        // leds|zone|device name
        const std::wstring v = ReadStr(f, L"RGB", (L"Header" + std::to_wstring(i)).c_str(), L"");
        const size_t a = v.find(L'|'), b = a == std::wstring::npos ? a : v.find(L'|', a + 1);
        if (b == std::wstring::npos) continue;
        r.zones.push_back({ v.substr(b + 1), _wtoi(v.c_str() + a + 1), std::clamp(_wtoi(v.c_str()), 0, 2000) });
    }

    const HoloSettings hd;
    cfg.holo.enabled     = ReadInt(f, L"Rust", L"Enabled", 0) != 0;
    cfg.holo.color       = std::clamp(ReadInt(f, L"Rust", L"ReticleColor", hd.color), 0, 3);
    cfg.holo.target      = std::clamp(ReadInt(f, L"Rust", L"TurnInto", hd.target), 0, 7);
    cfg.holo.strength    = std::clamp(ReadInt(f, L"Rust", L"Strength", hd.strength), 10, 100);
    cfg.holo.thick       = std::clamp(ReadInt(f, L"Rust", L"Thickness", hd.thick), -6, 12);
    cfg.holo.aimOnly     = ReadInt(f, L"Rust", L"AimOnly", 1) != 0;
    cfg.holo.wholeScreen = ReadInt(f, L"Rust", L"WholeScreen", 0) != 0;


    const FpsSettings fd;
    cfg.fps.enabled = ReadInt(f, L"FPS", L"Enabled", 0) != 0;
    cfg.fps.corner  = std::clamp(ReadInt(f, L"FPS", L"Corner", fd.corner), 0, 3);
    cfg.fps.size    = std::clamp(ReadInt(f, L"FPS", L"Size", fd.size), 14, 48);
    cfg.fps.color   = (unsigned)wcstoul(ReadStr(f, L"FPS", L"Color", L"00FF78").c_str(), nullptr, 16) & 0xFFFFFF;
    cfg.fps.low     = ReadInt(f, L"FPS", L"Low", 0) != 0;
    cfg.fps.panel   = ReadInt(f, L"FPS", L"Box", 1) != 0;
    cfg.fps.fullscreenOnly = ReadInt(f, L"FPS", L"FullscreenOnly", 0) != 0;
    cfg.gfx.level   = std::clamp(ReadInt(f, L"RustGraphics", L"Level", 0), 0, 3);
    cfg.gfx.scale   = std::clamp(ReadInt(f, L"RustGraphics", L"Scale", 100), 40, 100);
    cfg.gfx.pending = ReadInt(f, L"RustGraphics", L"Pending", 0) != 0;

    cfg.fans.clear();
    for (int i = 0, n2 = std::clamp(ReadInt(f, L"Fans", L"Count", 0), 0, 64); i < n2; ++i) {
        // percent|manual|fan id
        const std::wstring v = ReadStr(f, L"Fans", (L"Fan" + std::to_wstring(i)).c_str(), L"");
        const size_t a = v.find(L'|'), b = a == std::wstring::npos ? a : v.find(L'|', a + 1);
        if (b == std::wstring::npos || b + 1 >= v.size()) continue;
        cfg.fans[v.substr(b + 1)] = { _wtoi(v.c_str() + a + 1) != 0, std::clamp(_wtoi(v.c_str()), 30, 100) };
    }

    cfg.games.clear();
    const int ng = ReadInt(f, L"General", L"GameCount", -1);
    if (ng < 0) {
        // Older versions linked .exe files directly to profiles: turn those into game configs.
        for (size_t i = 1; i < cfg.profiles.size(); ++i)
            for (const auto& e : cfg.profiles[i].exes)
                if (FindGame(cfg, e) < 0) cfg.games.push_back({ e, cfg.profiles[i].name });
    } else {
        for (int i = 0; i < ng; ++i) {
            const std::wstring sec = L"Game" + std::to_wstring(i);
            GameConfig gc;
            gc.exe = ReadStr(f, sec, L"Exe", L"");
            CharLowerBuffW(gc.exe.data(), (DWORD)gc.exe.size());
            if (gc.exe.empty() || FindGame(cfg, gc.exe) >= 0) continue;
            gc.profile   = ReadStr(f, sec, L"Profile", L"");
            gc.crosshair = std::clamp(ReadInt(f, sec, L"Crosshair", 0), 0, 2);
            gc.resW      = std::max(0, ReadInt(f, sec, L"Width", 0));
            gc.resH      = std::max(0, ReadInt(f, sec, L"Height", 0));
            gc.resHz     = std::max(0, ReadInt(f, sec, L"Refresh", 0));
            cfg.games.push_back(gc);
        }
    }
    for (auto& p : cfg.profiles) p.exes.clear();
    return true;
}

static void Line(std::wstring& o, const wchar_t* k, const std::wstring& v) {
    o += k; o += L'='; o += v; o += L"\r\n";
}

bool SaveConfig(const AppConfig& cfg) {
    std::wstring o;
    o += L"; Rads profiles\r\n[General]\r\n";
    Line(o, L"Count", std::to_wstring(cfg.profiles.size()));
    Line(o, L"Selected", std::to_wstring(cfg.selected));
    Line(o, L"AutoSwitch", cfg.autoSwitch ? L"1" : L"0");
    Line(o, L"Enabled", cfg.enabled ? L"1" : L"0");
    Line(o, L"Monitor", cfg.monitor);
    Line(o, L"LeftApplied", cfg.leftApplied ? L"1" : L"0");
    Line(o, L"Theme", cfg.theme);
    Line(o, L"Animations", cfg.animations ? L"1" : L"0");
    Line(o, L"StartupSound", cfg.startupSound ? L"1" : L"0");
    Line(o, L"StretchRes",cfg.stretchRes ? L"1" : L"0");
    Line(o, L"GameCount", std::to_wstring(cfg.games.size()));

    const CrosshairSettings& c = cfg.crosshair;
    wchar_t hex[16];
    swprintf_s(hex, L"%06X", c.color & 0xFFFFFF);
    o += L"\r\n[Crosshair]\r\n";
    Line(o, L"Enabled", c.enabled ? L"1" : L"0");
    Line(o, L"OnlyInGames", c.onlyInGames ? L"1" : L"0");
    Line(o, L"Style", std::to_wstring(c.style));
    Line(o, L"Color", hex);
    Line(o, L"Length", std::to_wstring(c.length));
    Line(o, L"Thickness", std::to_wstring(c.thickness));
    Line(o, L"Gap", std::to_wstring(c.gap));
    Line(o, L"Dot", std::to_wstring(c.dot));
    Line(o, L"Circle", std::to_wstring(c.circle));
    Line(o, L"Outline", std::to_wstring(c.outline));
    Line(o, L"Opacity", std::to_wstring(c.opacity));

    const RgbSettings& r = cfg.rgb;
    swprintf_s(hex, L"%06X", r.color & 0xFFFFFF);
    o += L"\r\n[RGB]\r\n";
    Line(o, L"Enabled", r.enabled ? L"1" : L"0");
    Line(o, L"Effect", std::to_wstring(r.effect));
    Line(o, L"Color", hex);
    Line(o, L"Brightness", std::to_wstring(r.brightness));
    Line(o, L"Speed", std::to_wstring(r.speed));
    Line(o, L"SkipCount", std::to_wstring(r.skip.size()));
    for (size_t i = 0; i < r.skip.size(); ++i) Line(o, (L"Skip" + std::to_wstring(i)).c_str(), r.skip[i]);
    Line(o, L"HeaderCount", std::to_wstring(r.zones.size()));
    for (size_t i = 0; i < r.zones.size(); ++i)
        Line(o, (L"Header" + std::to_wstring(i)).c_str(),
             std::to_wstring(r.zones[i].leds) + L"|" + std::to_wstring(r.zones[i].zone) + L"|" + r.zones[i].device);

    o += L"\r\n[FPS]\r\n";
    Line(o, L"Enabled", cfg.fps.enabled ? L"1" : L"0");
    Line(o, L"Corner", std::to_wstring(cfg.fps.corner));
    Line(o, L"Size", std::to_wstring(cfg.fps.size));
    swprintf_s(hex, L"%06X", cfg.fps.color & 0xFFFFFF);
    Line(o, L"Color", hex);
    Line(o, L"Low", cfg.fps.low ? L"1" : L"0");
    Line(o, L"Box", cfg.fps.panel ? L"1" : L"0");
    Line(o, L"FullscreenOnly", cfg.fps.fullscreenOnly ? L"1" : L"0");
    o += L"\r\n[RustGraphics]\r\n";
    Line(o, L"Level", std::to_wstring(cfg.gfx.level));
    Line(o, L"Scale", std::to_wstring(cfg.gfx.scale));
    Line(o, L"Pending", cfg.gfx.pending ? L"1" : L"0");
    o += L"\r\n[Rust]\r\n";
    Line(o, L"Enabled", cfg.holo.enabled ? L"1" : L"0");
    Line(o, L"ReticleColor", std::to_wstring(cfg.holo.color));
    Line(o, L"TurnInto", std::to_wstring(cfg.holo.target));
    Line(o, L"Strength", std::to_wstring(cfg.holo.strength));
    Line(o, L"Thickness", std::to_wstring(cfg.holo.thick));
    Line(o, L"AimOnly", cfg.holo.aimOnly ? L"1" : L"0");
    Line(o, L"WholeScreen", cfg.holo.wholeScreen ? L"1" : L"0");


    o += L"\r\n[Fans]\r\n";
    Line(o, L"Count", std::to_wstring(cfg.fans.size()));
    int fi = 0;
    for (const auto& [id, s] : cfg.fans)
        Line(o, (L"Fan" + std::to_wstring(fi++)).c_str(), std::to_wstring(s.percent) + (s.manual ? L"|1|" : L"|0|") + id);

    for (size_t i = 0; i < cfg.profiles.size(); ++i) {
        const Profile& p = cfg.profiles[i];
        o += L"\r\n[Profile" + std::to_wstring(i) + L"]\r\n";
        Line(o, L"Name", p.name);
        for (int k = 0; k < kFieldCount; ++k)
            Line(o, kFields[k].key, std::to_wstring(p.s.*kFields[k].member));
    }

    for (size_t i = 0; i < cfg.games.size(); ++i) {
        const GameConfig& gc = cfg.games[i];
        o += L"\r\n[Game" + std::to_wstring(i) + L"]\r\n";
        Line(o, L"Exe", gc.exe);
        Line(o, L"Profile", gc.profile);
        Line(o, L"Crosshair", std::to_wstring(gc.crosshair));
        Line(o, L"Width", std::to_wstring(gc.resW));
        Line(o, L"Height", std::to_wstring(gc.resH));
        Line(o, L"Refresh", std::to_wstring(gc.resHz));
    }

    const std::wstring path = ConfigPath();
    const std::wstring tmp = path + L".tmp";
    HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    const wchar_t bom = 0xFEFF;   // UTF-16LE so the *PrivateProfile* APIs read Unicode names
    DWORD written = 0;
    bool ok = WriteFile(h, &bom, sizeof(bom), &written, nullptr) &&
              WriteFile(h, o.data(), (DWORD)(o.size() * sizeof(wchar_t)), &written, nullptr);
    CloseHandle(h);
    if (!ok) { DeleteFileW(tmp.c_str()); return false; }
    return MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
}

void SeedDefaults(AppConfig& cfg) {
    cfg.profiles.clear();

    Profile desktop;
    desktop.name = L"Desktop (default)";
    cfg.profiles.push_back(desktop);

    Profile fps;
    fps.name = L"Competitive FPS";
    fps.exes = { L"cs2.exe", L"valorant-win64-shipping.exe", L"r5apex.exe",
                 L"fortniteclient-win64-shipping.exe", L"overwatch.exe" };
    fps.s.vibrance = 80; fps.s.shadows = 35; fps.s.gamma = 115; fps.s.contrast = 5; fps.s.saturation = 110;
    cfg.profiles.push_back(fps);

    Profile vivid;
    vivid.name = L"Vivid";
    vivid.s.vibrance = 70; vivid.s.saturation = 125; vivid.s.contrast = 10; vivid.s.brightness = 2;
    cfg.profiles.push_back(vivid);

    Profile cine;
    cine.name = L"Cinematic";
    cine.s.contrast = 15; cine.s.temperature = -10; cine.s.saturation = 110; cine.s.vibrance = 60; cine.s.gamma = 95;
    cfg.profiles.push_back(cine);

    Profile night;
    night.name = L"Night (low blue)";
    night.s.temperature = -70; night.s.brightness = -10;
    cfg.profiles.push_back(night);

    cfg.games.clear();
    for (const auto& e : fps.exes) cfg.games.push_back({ e, fps.name });
    for (auto& p : cfg.profiles) p.exes.clear();
    cfg.crosshair = CrosshairSettings{};

    cfg.selected = 0;
    cfg.autoSwitch = true;
    cfg.enabled = true;
    cfg.monitor.clear();
}

int FindGame(const AppConfig& cfg, const std::wstring& exeLower) {
    if (exeLower.empty()) return -1;
    for (size_t i = 0; i < cfg.games.size(); ++i)
        if (cfg.games[i].exe == exeLower) return (int)i;
    return -1;
}

int ProfileIndexByName(const AppConfig& cfg, const std::wstring& name) {
    if (name.empty()) return -1;
    for (size_t i = 0; i < cfg.profiles.size(); ++i)
        if (cfg.profiles[i].name == name) return (int)i;
    return -1;
}

bool IsToneNeutral(const ColorSettings& s) {
    const ColorSettings d{};
    return s.brightness == d.brightness && s.contrast == d.contrast && s.gamma == d.gamma &&
           s.shadows == d.shadows && s.temperature == d.temperature &&
           s.red == d.red && s.green == d.green && s.blue == d.blue;
}
