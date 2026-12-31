#define NOMINMAX
#include "Tweaks.h"
#include "Elevate.h"

#include <objbase.h>
#include <powrprof.h>
#include <shlobj.h>
#include <algorithm>
#include <cstring>
#include <iterator>

#pragma comment(lib, "powrprof.lib")

namespace fs = std::filesystem;

namespace {

// Tests build this file with SW_TWEAK_ROOT set, which moves every key below a scratch key.
#ifdef SW_TWEAK_ROOT
const std::wstring kUser = SW_TWEAK_ROOT L"\\HKCU\\", kMachine = SW_TWEAK_ROOT L"\\HKLM\\";
const HKEY kMachineRoot = HKEY_CURRENT_USER;
constexpr bool kLive = false;
#else
const std::wstring kUser, kMachine;
const HKEY kMachineRoot = HKEY_LOCAL_MACHINE;
constexpr bool kLive = true;
#endif

enum Effect { FX_NONE, FX_MOUSE, FX_STICKY, FX_THEME, FX_SHELL, FX_POWER };

struct Value {
    bool machine;
    const wchar_t *key, *name;
    const wchar_t* text;         // not null: REG_SZ, otherwise REG_DWORD
    DWORD number;
    const wchar_t* offText;      // Windows' default, used when there is no saved original
    long long offNumber;         // -1 = the value doesn't exist by default
    bool absentIsOn = false;
};

struct Def {
    TweakInfo info;
    Effect effect;
    std::vector<Value> values;
};

#define EXPLORER_ADV L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced"
#define POLICY L"SOFTWARE\\Policies\\Microsoft\\Windows\\"

const std::vector<Def>& Defs() {
    static const std::vector<Def> defs = {
        // speed and gaming
        { { L"mouse", L"Raw mouse movement", L"Turns off mouse acceleration.",
            L"The pointer moves the same distance for the same hand movement. Most shooters feel better this way.", TG_SPEED, false, true }, FX_MOUSE,
          { { false, L"Control Panel\\Mouse", L"MouseSpeed", L"0", 0, L"1", 0 },
            { false, L"Control Panel\\Mouse", L"MouseThreshold1", L"0", 0, L"6", 0 },
            { false, L"Control Panel\\Mouse", L"MouseThreshold2", L"0", 0, L"10", 0 } } },
        { { L"gamemode", L"Game Mode", L"Windows gives games priority.",
            L"Windows holds back updates and background work while you play. This is on by default.", TG_SPEED, false, true }, FX_NONE,
          { { false, L"Software\\Microsoft\\GameBar", L"AutoGameModeEnabled", nullptr, 1, nullptr, 0, true },
            { false, L"Software\\Microsoft\\GameBar", L"AllowAutoGameMode", nullptr, 1, nullptr, 0, true } } },
        { { L"recording", L"No background recording", L"Stops Game Bar from capturing.",
            L"Frees some performance. Game Bar can't save clips while this is on.", TG_SPEED, false, false }, FX_NONE,
          { { false, L"System\\GameConfigStore", L"GameDVR_Enabled", nullptr, 0, nullptr, 1 },
            { false, L"Software\\Microsoft\\Windows\\CurrentVersion\\GameDVR", L"AppCaptureEnabled", nullptr, 0, nullptr, 1 } } },
        { { L"power", L"Ultimate power plan", L"Keeps the processor at full speed.",
            L"Uses more power and runs warmer. Not for laptops. Your current plan comes back when you turn it off.", TG_SPEED, false, false }, FX_POWER, {} },
        { { L"sticky", L"No Sticky Keys popup", L"Pressing Shift 5 times does nothing.",
            L"Stops the Sticky Keys question from pulling you out of a game.", TG_SPEED, false, true }, FX_STICKY,
          { { false, L"Control Panel\\Accessibility\\StickyKeys", L"Flags", L"506", 0, L"510", 0 } } },
        { { L"upload", L"No update sharing", L"Stops uploading updates to other PCs.",
            L"Windows Update normally uses some of your connection to send updates to other PCs.", TG_SPEED, true, true }, FX_NONE,
          { { true, POLICY L"DeliveryOptimization", L"DODownloadMode", nullptr, 0, nullptr, -1 } } },

        // privacy
        { { L"tracking", L"Less tracking", L"Ad ID, typing and feedback off.",
            L"Turns off your advertising ID, tailored tips, typing data, online speech and feedback questions.", TG_PRIVACY, false, true }, FX_NONE,
          { { false, L"Software\\Microsoft\\Windows\\CurrentVersion\\AdvertisingInfo", L"Enabled", nullptr, 0, nullptr, 1 },
            { false, L"Software\\Microsoft\\Windows\\CurrentVersion\\Privacy", L"TailoredExperiencesWithDiagnosticDataEnabled", nullptr, 0, nullptr, 1 },
            { false, L"Software\\Microsoft\\Speech_OneCore\\Settings\\OnlineSpeechPrivacy", L"HasAccepted", nullptr, 0, nullptr, -1 },
            { false, L"Software\\Microsoft\\Input\\TIPC", L"Enabled", nullptr, 0, nullptr, -1 },
            { false, L"Software\\Microsoft\\Siuf\\Rules", L"NumberOfSIUFInPeriod", nullptr, 0, nullptr, -1 } } },
        { { L"diagnostics", L"Minimum diagnostic data", L"Sends Microsoft as little as allowed.",
            L"Windows Home and Pro still send the required basics.", TG_PRIVACY, true, true }, FX_NONE,
          { { true, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Policies\\DataCollection", L"AllowTelemetry", nullptr, 0, nullptr, -1 } } },
        { { L"activity", L"No activity history", L"Stops logging what you open.",
            L"Stops Windows from publishing or uploading your activities. Clipboard history keeps working.", TG_PRIVACY, true, true }, FX_NONE,
          { { true, POLICY L"System", L"PublishUserActivities", nullptr, 0, nullptr, -1 },
            { true, POLICY L"System", L"UploadUserActivities", nullptr, 0, nullptr, -1 } } },
        { { L"promoted", L"Fewer promoted apps", L"Less app advertising from Microsoft.",
            L"Asks Windows not to install or suggest promoted Store apps. Some editions only follow this partly.", TG_PRIVACY, true, true }, FX_NONE,
          { { true, POLICY L"CloudContent", L"DisableWindowsConsumerFeatures", nullptr, 1, nullptr, -1 } } },

        // taskbar and Start
        { { L"left", L"Taskbar on the left", L"Start button in the corner.", L"Moves the Start button and icons from the center to the left.", TG_TASKBAR, false, false }, FX_SHELL,
          { { false, EXPLORER_ADV, L"TaskbarAl", nullptr, 0, nullptr, -1 } } },
        { { L"search", L"Hide taskbar search", L"You can still press Win and type.", L"Removes the search box or icon from the taskbar.", TG_TASKBAR, false, false }, FX_SHELL,
          { { false, L"Software\\Microsoft\\Windows\\CurrentVersion\\Search", L"SearchboxTaskbarMode", nullptr, 0, nullptr, -1 } } },
        { { L"taskview", L"Hide Task View button", L"Win+Tab still works.", L"Removes the Task View button from the taskbar.", TG_TASKBAR, false, false }, FX_SHELL,
          { { false, EXPLORER_ADV, L"ShowTaskViewButton", nullptr, 0, nullptr, -1 } } },
        { { L"widgets", L"Hide widgets", L"Removes weather and news.", L"Turns off the widgets board and its taskbar button. May need Restart Explorer.", TG_TASKBAR, true, false }, FX_SHELL,
          { { true, L"SOFTWARE\\Policies\\Microsoft\\Dsh", L"AllowNewsAndInterests", nullptr, 0, nullptr, -1 } } },
        { { L"endtask", L"End task on the taskbar", L"Right-click an app to force it closed.", L"Adds End task to the taskbar's right-click menu. Handy for frozen games.", TG_TASKBAR, false, false }, FX_SHELL,
          { { false, EXPLORER_ADV L"\\TaskbarDeveloperSettings", L"TaskbarEndTask", nullptr, 1, nullptr, -1 } } },
        { { L"bing", L"No web results in Start", L"Searches only this PC.", L"Turns off Bing results in Windows Search. Some Windows versions ignore it.", TG_TASKBAR, false, false }, FX_NONE,
          { { false, L"Software\\Microsoft\\Windows\\CurrentVersion\\Search", L"BingSearchEnabled", nullptr, 0, nullptr, -1 } } },

        // the rest of Windows
        { { L"dark", L"Dark mode", L"Windows and apps that support it.", L"Same as Settings > Personalization > Colors > Dark.", TG_WINDOWS, false, false }, FX_THEME,
          { { false, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"AppsUseLightTheme", nullptr, 0, nullptr, 1 },
            { false, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"SystemUsesLightTheme", nullptr, 0, nullptr, 1 } } },
        { { L"extensions", L"Show file extensions", L".exe, .png, .txt and so on.", L"Makes files that pretend to be something else easier to spot.", TG_WINDOWS, false, false }, FX_SHELL,
          { { false, EXPLORER_ADV, L"HideFileExt", nullptr, 0, nullptr, 1 } } },
        { { L"hidden", L"Show hidden files", L"For folders like AppData.", L"Shows hidden files and folders in File Explorer. Protected system files stay hidden.", TG_WINDOWS, false, false }, FX_SHELL,
          { { false, EXPLORER_ADV, L"Hidden", nullptr, 1, nullptr, 2 } } },
    };
    return defs;
}

HKEY Root(bool machine) { return machine ? kMachineRoot : HKEY_CURRENT_USER; }
std::wstring Path(bool machine, const std::wstring& key) { return (machine ? kMachine : kUser) + key; }
std::wstring SavedKey(bool machine, const Def& d) { return Path(machine, std::wstring(L"Software\\SerbiaWare\\Tweaks\\") + d.info.id); }

constexpr DWORD kAbsent = 0xFFFFFFFF;
struct Data { DWORD type = kAbsent; std::vector<BYTE> bytes; };

Data Get(HKEY root, const std::wstring& key, const wchar_t* name) {
    Data d;
    DWORD type = 0, size = 0;
    if (RegGetValueW(root, key.c_str(), name, RRF_RT_ANY | RRF_NOEXPAND, &type, nullptr, &size) != ERROR_SUCCESS) return d;
    d.bytes.resize(size);
    if (RegGetValueW(root, key.c_str(), name, RRF_RT_ANY | RRF_NOEXPAND, &type, d.bytes.data(), &size) != ERROR_SUCCESS) return {};
    d.bytes.resize(size);
    d.type = type;
    return d;
}

bool Put(HKEY root, const std::wstring& key, const wchar_t* name, const Data& d) {
    if (d.type == kAbsent) {
        const LSTATUS s = RegDeleteKeyValueW(root, key.c_str(), name);
        return s == ERROR_SUCCESS || s == ERROR_FILE_NOT_FOUND || s == ERROR_PATH_NOT_FOUND;
    }
    return RegSetKeyValueW(root, key.c_str(), name, d.type, d.bytes.data(), (DWORD)d.bytes.size()) == ERROR_SUCCESS;
}

Data Number(DWORD v) { Data d; d.type = REG_DWORD; d.bytes.resize(4); memcpy(d.bytes.data(), &v, 4); return d; }
Data Text(const wchar_t* s) {
    Data d;
    d.type = REG_SZ;
    const BYTE* p = reinterpret_cast<const BYTE*>(s);
    d.bytes.assign(p, p + (wcslen(s) + 1) * sizeof(wchar_t));
    return d;
}

bool IsOn(const Value& v) {
    const Data now = Get(Root(v.machine), Path(v.machine, v.key), v.name);
    if (now.type == kAbsent) return v.absentIsOn;
    const Data want = v.text ? Text(v.text) : Number(v.number);
    return now.type == want.type && now.bytes == want.bytes;
}

// --- power plan ---------------------------------------------------------

const GUID kUltimate = { 0xe9a42b02, 0xd5df, 0x448d, { 0xaa, 0x00, 0x03, 0xf1, 0x47, 0x49, 0xeb, 0x61 } };
const GUID kOurs     = { 0x5e2b1a4e, 0x77c1, 0x4d0b, { 0x9a, 0x31, 0x6d, 0x2f, 0x0c, 0x8e, 0x51, 0x77 } };
const GUID kBalanced = { 0x381b4222, 0xf694, 0x41f0, { 0x96, 0x85, 0xff, 0x5b, 0xb2, 0x60, 0xdf, 0x2e } };

bool PowerOn() {
    GUID* now = nullptr;
    if (!kLive || PowerGetActiveScheme(nullptr, &now) != ERROR_SUCCESS) return false;
    const bool ours = IsEqualGUID(*now, kOurs) || IsEqualGUID(*now, kUltimate);
    LocalFree(now);
    return ours;
}

bool SetPower(const Def& d, bool on) {
    if (!kLive) return true;
    const std::wstring saved = SavedKey(false, d);
    if (on) {
        GUID* now = nullptr;
        if (PowerGetActiveScheme(nullptr, &now) != ERROR_SUCCESS) return false;
        Data prev;
        prev.type = REG_BINARY;
        prev.bytes.assign(reinterpret_cast<BYTE*>(now), reinterpret_cast<BYTE*>(now) + sizeof(GUID));
        LocalFree(now);
        GUID id = kOurs, *dest = &id;
        const DWORD e = PowerDuplicateScheme(nullptr, &kUltimate, &dest);
        if (e != ERROR_SUCCESS && e != ERROR_ALREADY_EXISTS) return false;
        const wchar_t name[] = L"Rads Ultimate";
        PowerWriteFriendlyName(nullptr, &kOurs, nullptr, nullptr, reinterpret_cast<UCHAR*>(const_cast<wchar_t*>(name)), sizeof(name));
        return Put(HKEY_CURRENT_USER, saved, L"plan", prev) && PowerSetActiveScheme(nullptr, &kOurs) == ERROR_SUCCESS;
    }
    GUID prev = kBalanced;
    const Data s = Get(HKEY_CURRENT_USER, saved, L"plan");
    if (s.bytes.size() == sizeof(GUID)) memcpy(&prev, s.bytes.data(), sizeof(GUID));
    if (PowerSetActiveScheme(nullptr, &prev) != ERROR_SUCCESS && PowerSetActiveScheme(nullptr, &kBalanced) != ERROR_SUCCESS) return false;
    PowerDeleteScheme(nullptr, &kOurs);
    RegDeleteTreeW(HKEY_CURRENT_USER, saved.c_str());
    return true;
}

// --- switching ----------------------------------------------------------

bool SetPart(const Def& d, bool machine, bool on) {
    const HKEY root = Root(machine);
    const std::wstring saved = SavedKey(machine, d);
    if (on && std::all_of(d.values.begin(), d.values.end(), [&](const Value& v) { return v.machine != machine || IsOn(v); })) return true;
    bool ok = true, any = false;
    for (size_t i = 0; i < d.values.size(); ++i) {
        const Value& v = d.values[i];
        if (v.machine != machine) continue;
        any = true;
        const std::wstring key = Path(machine, v.key), slot = std::to_wstring(i);
        if (on) {
            if (Get(root, saved, slot.c_str()).type == kAbsent) {               // keep the first original
                const Data now = Get(root, key, v.name);
                Data keep;
                keep.type = REG_BINARY;
                keep.bytes.resize(4 + now.bytes.size());
                memcpy(keep.bytes.data(), &now.type, 4);
                if (!now.bytes.empty()) memcpy(keep.bytes.data() + 4, now.bytes.data(), now.bytes.size());
                if (!Put(root, saved, slot.c_str(), keep)) { ok = false; continue; }   // never change what can't be undone
            }
            ok = Put(root, key, v.name, v.text ? Text(v.text) : Number(v.number)) && ok;
        } else {
            const Data keep = Get(root, saved, slot.c_str());
            Data old;
            if (keep.bytes.size() >= 4) {
                memcpy(&old.type, keep.bytes.data(), 4);
                old.bytes.assign(keep.bytes.begin() + 4, keep.bytes.end());
            }
            if (keep.bytes.size() < 4)                                          // it was on before us: Windows' default
                old = v.offText ? Text(v.offText) : v.offNumber >= 0 ? Number((DWORD)v.offNumber) : Data{};
            ok = Put(root, key, v.name, old) && ok;
        }
    }
    if (any && !on && ok) RegDeleteTreeW(root, saved.c_str());
    return ok;
}

void Announce(Effect fx) {
    if (!kLive) return;
    auto text = [](const wchar_t* name) {
        const Data d = Get(HKEY_CURRENT_USER, L"Control Panel\\Mouse", name);
        return d.type == REG_SZ && d.bytes.size() >= 2 ? _wtoi(reinterpret_cast<const wchar_t*>(d.bytes.data())) : 0;
    };
    DWORD_PTR r = 0;
    switch (fx) {
    case FX_MOUSE: {
        int m[3] = { text(L"MouseThreshold1"), text(L"MouseThreshold2"), text(L"MouseSpeed") };
        SystemParametersInfoW(SPI_SETMOUSE, 0, m, SPIF_SENDCHANGE);
        break;
    }
    case FX_STICKY: {
        const Data d = Get(HKEY_CURRENT_USER, L"Control Panel\\Accessibility\\StickyKeys", L"Flags");
        STICKYKEYS k{ sizeof(k), 0 };
        if (d.type == REG_SZ && d.bytes.size() >= 2) k.dwFlags = (DWORD)_wtoi(reinterpret_cast<const wchar_t*>(d.bytes.data()));
        if (k.dwFlags) SystemParametersInfoW(SPI_SETSTICKYKEYS, sizeof(k), &k, SPIF_SENDCHANGE);
        break;
    }
    case FX_THEME:
        SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, 0, (LPARAM)L"ImmersiveColorSet", SMTO_ABORTIFHUNG, 1000, &r);
        break;
    case FX_SHELL:
        SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, 0, (LPARAM)L"TraySettings", SMTO_ABORTIFHUNG, 1000, &r);
        SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
        break;
    default: break;
    }
}

const Def* Find(const std::wstring& id) {
    for (const Def& d : Defs()) if (id == d.info.id) return &d;
    return nullptr;
}

} // namespace

std::vector<TweakInfo> ReadTweaks() {
    std::vector<TweakInfo> out;
    for (const Def& d : Defs()) {
        TweakInfo t = d.info;
        t.on = d.effect == FX_POWER ? PowerOn() : std::all_of(d.values.begin(), d.values.end(), IsOn);
        const bool machine = !d.values.empty() && d.values[0].machine;
        HKEY k = nullptr;
        if (RegOpenKeyExW(Root(machine), SavedKey(machine, d).c_str(), 0, KEY_READ, &k) == ERROR_SUCCESS) {
            t.changed = true;
            RegCloseKey(k);
        }
        out.push_back(t);
    }
    return out;
}

int SetTweaks(HWND owner, const std::vector<std::wstring>& ids, bool on) {
    std::wstring admin;
    for (const std::wstring& id : ids) {
        const Def* d = Find(id);
        if (d && d->info.admin) admin += (admin.empty() ? L"" : L",") + id;
    }
    int result = 0;
    if (!admin.empty()) {
        const std::wstring args = (on ? L"on " : L"off ") + admin;
        result = kLive ? RunSelfElevated(owner, L"--tweaks " + args, 30000) : TweaksElevated(args);
    }
    for (const std::wstring& id : ids) {
        const Def* d = Find(id);
        if (!d) continue;
        if (!d->info.admin) {
            const bool ok = d->effect == FX_POWER ? SetPower(*d, on) : SetPart(*d, false, on);
            if (!ok && !result) result = 1;
        }
        Announce(d->effect);
    }
    return result;
}

int TweaksElevated(const std::wstring& args) {
    const bool on = args.rfind(L"on ", 0) == 0;
    if (!on && args.rfind(L"off ", 0) != 0) return 2;
    std::wstring list = args.substr(on ? 3 : 4) + L",";
    int result = 0;
    for (size_t e; (e = list.find(L',')) != std::wstring::npos; list.erase(0, e + 1)) {
        const Def* d = Find(list.substr(0, e));
        if (!d || !d->info.admin) { if (e) result = 2; continue; }
        if (!SetPart(*d, true, on)) result = 1;
    }
    return result;
}

int CreateRestorePoint() {
    wchar_t sys[MAX_PATH];
    GetSystemDirectoryW(sys, MAX_PATH);
    return RunHidden(std::wstring(sys) + L"\\WindowsPowerShell\\v1.0\\powershell.exe",
        L"-NoProfile -NonInteractive -ExecutionPolicy Bypass -Command \"$ErrorActionPreference='Stop'; try { "
        L"Checkpoint-Computer -Description 'Rads' -RestorePointType MODIFY_SETTINGS -WarningVariable w -WarningAction SilentlyContinue; "
        L"if ($w) { exit 5 }; exit 0 } catch { exit 6 }\"", 180000);
}

fs::path TempFolder() {
    PWSTR p = nullptr;
    fs::path dir;
    // Not %TEMP%: that can point anywhere, even at a whole drive.
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &p))) dir = fs::path(p) / L"Temp";
    CoTaskMemFree(p);
    return dir;
}

TempFiles CleanTemp(const fs::path& dir, bool remove) {
    TempFiles total;
    if (dir.empty()) return total;
    WIN32_FIND_DATAW f;
    const HANDLE h = FindFirstFileW((dir / L"*").c_str(), &f);
    if (h == INVALID_HANDLE_VALUE) return total;
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    auto num = [](const FILETIME& t) { return ((unsigned long long)t.dwHighDateTime << 32) | t.dwLowDateTime; };
    const unsigned long long limit = num(ft) - 2ull * 24 * 3600 * 10000000;
    do {
        if (!wcscmp(f.cFileName, L".") || !wcscmp(f.cFileName, L"..")) continue;
        if (f.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) continue;           // links can lead out of the folder
        const fs::path p = dir / f.cFileName;
        const bool old = std::max({ num(f.ftCreationTime), num(f.ftLastWriteTime), num(f.ftLastAccessTime) }) < limit;
        if (f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            const TempFiles t = CleanTemp(p, remove);
            total.bytes += t.bytes;
            total.files += t.files;
            if (remove && old) RemoveDirectoryW(p.c_str());                        // only works when empty
        } else if (old && (!remove || DeleteFileW(p.c_str()))) {                   // files in use just stay
            total.bytes += ((unsigned long long)f.nFileSizeHigh << 32) | f.nFileSizeLow;
            ++total.files;
        }
    } while (FindNextFileW(h, &f));
    FindClose(h);
    return total;
}

bool RestartExplorer() {
    const HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr);
    DWORD pid = 0;
    if (!tray || !GetWindowThreadProcessId(tray, &pid)) return false;
    const HANDLE p = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, pid);
    if (!p) return false;
    const bool ok = TerminateProcess(p, 1) != 0;                                   // Windows starts it again by itself
    if (ok) WaitForSingleObject(p, 3000);
    CloseHandle(p);
    for (int i = 0; i < 30 && !FindWindowW(L"Shell_TrayWnd", nullptr); ++i) Sleep(100);
    if (ok && !FindWindowW(L"Shell_TrayWnd", nullptr)) {
        wchar_t win[MAX_PATH];
        GetWindowsDirectoryW(win, MAX_PATH);
        ShellExecuteW(nullptr, L"open", (std::wstring(win) + L"\\explorer.exe").c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }
    return ok;
}
