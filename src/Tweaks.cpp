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
    DWORD offBit = 0;            // not 0: text is a number of flags and only this bit is cleared; the others stay the user's
};

struct Def {
    TweakInfo info;
    Effect effect;
    std::vector<Value> values;   // all machine-wide if info.admin, otherwise none
    bool enterprise = false;     // Home and Pro ignore it: only offered there while there is something to undo
};

#define EXPLORER_ADV L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced"
#define POLICY L"SOFTWARE\\Policies\\Microsoft\\Windows\\"

const std::vector<Def>& Defs() {
    static const std::vector<Def> defs = {
        // speed and gaming
        { { L"mouse", L"No pointer acceleration", L"Same hand movement, same distance.",
            L"Turns off Enhance pointer precision in Windows. Games that read the mouse directly already ignore it.", TG_SPEED, false, true }, FX_MOUSE,
          { { false, L"Control Panel\\Mouse", L"MouseSpeed", L"0", 0, L"1", 0 },
            { false, L"Control Panel\\Mouse", L"MouseThreshold1", L"0", 0, L"6", 0 },
            { false, L"Control Panel\\Mouse", L"MouseThreshold2", L"0", 0, L"10", 0 } } },
        { { L"gamemode", L"Game Mode", L"Windows gives games priority.",
            L"Windows holds back updates and background work while you play. This is on by default.", TG_SPEED, false, true }, FX_NONE,
          { { false, L"Software\\Microsoft\\GameBar", L"AutoGameModeEnabled", nullptr, 1, nullptr, 0, true },
            { false, L"Software\\Microsoft\\GameBar", L"AllowAutoGameMode", nullptr, 1, nullptr, 0, true } } },
        { { L"recording", L"No background recording", L"Stops Game Bar from capturing.",
            L"Usually off already, so it only helps if you had it on. Game Bar can't save clips while this is on.", TG_SPEED, false, false, TL_OPTIONAL }, FX_NONE,
          { { false, L"System\\GameConfigStore", L"GameDVR_Enabled", nullptr, 0, nullptr, 1 },
            { false, L"Software\\Microsoft\\Windows\\CurrentVersion\\GameDVR", L"AppCaptureEnabled", nullptr, 0, nullptr, 1 } } },
        { { L"power", L"Ultimate power plan", L"Keeps the processor at full speed.",
            L"Uses more power and runs warmer. Not for laptops. Your current plan comes back when you turn it off.", TG_SPEED, false, false, TL_OPTIONAL }, FX_POWER,
          { { false, nullptr, nullptr, nullptr, 0, nullptr, 0 } } },
        { { L"sticky", L"No Sticky Keys popup", L"Pressing Shift 5 times does nothing.",
            L"Turns off only the Shift shortcut, so it can't pull you out of a game. Your other Sticky Keys settings stay.", TG_SPEED, false, true }, FX_STICKY,
          { { false, L"Control Panel\\Accessibility\\StickyKeys", L"Flags", L"506", 0, L"510", 0, false, SKF_HOTKEYACTIVE } } },
        { { L"upload", L"No update sharing", L"Stops uploading updates to other PCs.",
            L"Windows Update can use some of your connection to send updates to other PCs.", TG_SPEED, true, true, TL_SAFE, TA_RESTART }, FX_NONE,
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
            L"Windows Home and Pro still send the required basics.", TG_PRIVACY, true, true, TL_SAFE, TA_RESTART }, FX_NONE,
          { { true, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Policies\\DataCollection", L"AllowTelemetry", nullptr, 0, nullptr, -1 } } },
        { { L"activity", L"No activity history", L"Stops logging what you open.",
            L"Stops Windows from publishing or uploading your activities. Clipboard history keeps working.", TG_PRIVACY, true, true }, FX_NONE,
          { { true, POLICY L"System", L"PublishUserActivities", nullptr, 0, nullptr, -1 },
            { true, POLICY L"System", L"UploadUserActivities", nullptr, 0, nullptr, -1 } } },
        { { L"promoted", L"Fewer promoted apps", L"Less app advertising from Microsoft.",
            L"Asks Windows not to install or suggest promoted Store apps. Windows Home and Pro ignore it.", TG_PRIVACY, true, false, TL_OPTIONAL }, FX_NONE,
          { { true, POLICY L"CloudContent", L"DisableWindowsConsumerFeatures", nullptr, 1, nullptr, -1 } }, true },

        // taskbar and Start
        { { L"left", L"Taskbar on the left", L"Start button in the corner.", L"Moves the Start button and icons from the center to the left.", TG_TASKBAR, false, false }, FX_SHELL,
          { { false, EXPLORER_ADV, L"TaskbarAl", nullptr, 0, nullptr, -1 } } },
        { { L"search", L"Hide taskbar search", L"You can still press Win and type.", L"Removes the search box or icon from the taskbar.", TG_TASKBAR, false, false, TL_OPTIONAL }, FX_SHELL,
          { { false, L"Software\\Microsoft\\Windows\\CurrentVersion\\Search", L"SearchboxTaskbarMode", nullptr, 0, nullptr, -1 } } },
        { { L"taskview", L"Hide Task View button", L"Win+Tab still works.", L"Removes the Task View button from the taskbar.", TG_TASKBAR, false, false, TL_OPTIONAL }, FX_SHELL,
          { { false, EXPLORER_ADV, L"ShowTaskViewButton", nullptr, 0, nullptr, -1 } } },
        { { L"widgets", L"Hide widgets", L"Removes weather and news.", L"Turns off the widgets board and its taskbar button. May need Restart Explorer.", TG_TASKBAR, true, false, TL_OPTIONAL, TA_SIGNOUT }, FX_SHELL,
          { { true, L"SOFTWARE\\Policies\\Microsoft\\Dsh", L"AllowNewsAndInterests", nullptr, 0, nullptr, -1 } } },
        { { L"endtask", L"End task on the taskbar", L"Right-click an app to force it closed.", L"Adds End task to the taskbar's right-click menu. Handy for frozen games.", TG_TASKBAR, false, false }, FX_SHELL,
          { { false, EXPLORER_ADV L"\\TaskbarDeveloperSettings", L"TaskbarEndTask", nullptr, 1, nullptr, -1 } } },
        { { L"bing", L"No web results in Start", L"Searches only this PC.", L"Turns off Bing results in Windows Search. Some Windows versions ignore it.", TG_TASKBAR, false, false, TL_OPTIONAL, TA_SIGNOUT }, FX_NONE,
          { { false, L"Software\\Microsoft\\Windows\\CurrentVersion\\Search", L"BingSearchEnabled", nullptr, 0, nullptr, -1 } } },

        // the rest of Windows
        { { L"dark", L"Dark mode", L"Windows and apps that support it.", L"Same as Settings > Personalization > Colors > Dark.", TG_WINDOWS, false, false }, FX_THEME,
          { { false, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"AppsUseLightTheme", nullptr, 0, nullptr, 1 },
            { false, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"SystemUsesLightTheme", nullptr, 0, nullptr, 1 } } },
        { { L"extensions", L"Show file extensions", L".exe, .png, .txt and so on.", L"Makes files that pretend to be something else easier to spot.", TG_WINDOWS, false, false }, FX_SHELL,
          { { false, EXPLORER_ADV, L"HideFileExt", nullptr, 0, nullptr, 1 } } },
        { { L"hidden", L"Show hidden files", L"For folders like AppData.", L"Shows hidden files and folders in File Explorer. Protected system files stay hidden.", TG_WINDOWS, false, false, TL_OPTIONAL }, FX_SHELL,
          { { false, EXPLORER_ADV, L"Hidden", nullptr, 1, nullptr, 2 } } },
    };
    return defs;
}

HKEY Root(bool machine) { return machine ? kMachineRoot : HKEY_CURRENT_USER; }
std::wstring Path(bool machine, const std::wstring& key) { return (machine ? kMachine : kUser) + key; }
std::wstring SavedKey(bool machine, const Def& d) { return Path(machine, std::wstring(L"Software\\SerbiaWare\\Tweaks\\") + d.info.id); }

constexpr DWORD kAbsent = 0xFFFFFFFF;
struct Data {
    DWORD type = kAbsent;
    std::vector<BYTE> bytes;
    bool operator==(const Data&) const = default;
};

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
Data Text(const std::wstring& s) {
    Data d;
    d.type = REG_SZ;
    const BYTE* p = reinterpret_cast<const BYTE*>(s.c_str());
    d.bytes.assign(p, p + (s.size() + 1) * sizeof(wchar_t));
    return d;
}
DWORD TextNumber(const Data& d) {                // 0: not a number
    if (d.type != REG_SZ) return 0;
    std::wstring s(d.bytes.size() / sizeof(wchar_t), L'\0');
    memcpy(s.data(), d.bytes.data(), s.size() * sizeof(wchar_t));
    return wcstoul(s.c_str(), nullptr, 10);
}

// --- power plan ---------------------------------------------------------

const GUID kUltimate = { 0xe9a42b02, 0xd5df, 0x448d, { 0xaa, 0x00, 0x03, 0xf1, 0x47, 0x49, 0xeb, 0x61 } };
const GUID kOurs     = { 0x5e2b1a4e, 0x77c1, 0x4d0b, { 0x9a, 0x31, 0x6d, 0x2f, 0x0c, 0x8e, 0x51, 0x77 } };
const GUID kBalanced = { 0x381b4222, 0xf694, 0x41f0, { 0x96, 0x85, 0xff, 0x5b, 0xb2, 0x60, 0xdf, 0x2e } };

Data Plan(const GUID& g) {
    Data d;
    d.type = REG_BINARY;
    d.bytes.assign(reinterpret_cast<const BYTE*>(&g), reinterpret_cast<const BYTE*>(&g) + sizeof(g));
    return d;
}

// Tests keep the "active plan" in the scratch key.
Data GetPlan() {
    if (!kLive) return Get(HKEY_CURRENT_USER, kUser + L"Power", L"active");
    GUID* now = nullptr;
    if (PowerGetActiveScheme(nullptr, &now) != ERROR_SUCCESS) return {};
    const Data d = Plan(*now);
    LocalFree(now);
    return d;
}

bool PutPlan(const Data& d) {
    if (d.bytes.size() != sizeof(GUID)) return false;
    if (!kLive) return Put(HKEY_CURRENT_USER, kUser + L"Power", L"active", d);
    GUID g;
    memcpy(&g, d.bytes.data(), sizeof(g));
    const bool ours = IsEqualGUID(g, kOurs);
    if (ours) {
        GUID id = kOurs, *dest = &id;
        const DWORD e = PowerDuplicateScheme(nullptr, &kUltimate, &dest);
        if (e != ERROR_SUCCESS && e != ERROR_ALREADY_EXISTS) return false;
        const wchar_t name[] = L"Rads Ultimate";
        PowerWriteFriendlyName(nullptr, &kOurs, nullptr, nullptr, reinterpret_cast<UCHAR*>(const_cast<wchar_t*>(name)), sizeof(name));
    }
    if (PowerSetActiveScheme(nullptr, &g) == ERROR_SUCCESS) return true;
    return !ours && PowerSetActiveScheme(nullptr, &kBalanced) == ERROR_SUCCESS;     // the old plan was deleted meanwhile
}

// --- one value: a registry value, or the power plan (no key) --------------

Data Now(const Value& v) { return v.key ? Get(Root(v.machine), Path(v.machine, v.key), v.name) : GetPlan(); }
bool HasFlags(const Value& v, const Data& now) { return v.offBit && now.type == REG_SZ && now.bytes.size() >= 2 && now.bytes[0] >= '0' && now.bytes[0] <= '9'; }
bool Change(const Value& v, const Data& d) { return v.key ? Put(Root(v.machine), Path(v.machine, v.key), v.name, d) : PutPlan(d); }

Data OnData(const Value& v, const Data& now) {
    if (!v.key) return Plan(kOurs);
    if (HasFlags(v, now)) return Text(std::to_wstring(TextNumber(now) & ~v.offBit));
    return v.text ? Text(v.text) : Number(v.number);
}

Data OffData(const Value& v, const Data& now) {
    if (!v.key) return Plan(kBalanced);
    if (HasFlags(v, now)) return Text(std::to_wstring(TextNumber(now) | v.offBit));
    return v.offText ? Text(v.offText) : v.offNumber >= 0 ? Number((DWORD)v.offNumber) : Data{};
}

bool IsOn(const Value& v, const Data& d) {
    if (d.type == kAbsent) return v.absentIsOn;
    return d == OnData(v, d) || (!v.key && d == Plan(kUltimate));
}

// --- saved originals ----------------------------------------------------

// Value <i> holds what was there before Rads and w<i> what Rads wrote, both as the type followed by the bytes. Versions
// before 30 December 2026 had no w<i> and only ever wrote the "on" value. The power plan is a bare GUID called "plan".
struct Slot {
    Data now, old;
    bool ours = false;           // the value is still what Rads wrote, so `old` is what to put back
};

std::wstring SlotName(const Value& v, size_t i) { return v.key ? std::to_wstring(i) : L"plan"; }

bool Load(HKEY root, const std::wstring& saved, const std::wstring& name, const Value& v, Data& out) {
    const Data d = Get(root, saved, name.c_str());
    if (!v.key) { out = d; return d.bytes.size() == sizeof(GUID); }
    if (d.bytes.size() < 4) return false;
    memcpy(&out.type, d.bytes.data(), 4);
    out.bytes.assign(d.bytes.begin() + 4, d.bytes.end());
    return true;
}

bool Save(HKEY root, const std::wstring& saved, const std::wstring& name, const Value& v, const Data& d) {
    if (!v.key) return d.bytes.size() == sizeof(GUID) && Put(root, saved, name.c_str(), d);
    Data keep;
    keep.type = REG_BINARY;
    keep.bytes.resize(4);
    memcpy(keep.bytes.data(), &d.type, 4);
    keep.bytes.insert(keep.bytes.end(), d.bytes.begin(), d.bytes.end());
    return Put(root, saved, name.c_str(), keep);
}

std::vector<Slot> Slots(const Def& d) {
    const HKEY root = Root(d.info.admin);
    const std::wstring saved = SavedKey(d.info.admin, d);
    std::vector<Slot> out;
    for (size_t i = 0; i < d.values.size(); ++i) {
        const Value& v = d.values[i];
        const std::wstring name = SlotName(v, i);
        Slot s;
        s.now = Now(v);
        Data wrote;
        if (Load(root, saved, name, v, s.old)) {
            if (!Load(root, saved, L"w" + name, v, wrote)) wrote = v.text ? Text(v.text) : OnData(v, s.now);
            s.ours = s.now == wrote;
        }
        if (!s.ours) s.old = s.now;                      // changed by someone else since: that is the value to keep now
        out.push_back(s);
    }
    return out;
}

bool AllOn(const Def& d, const std::vector<Slot>& slots, Data Slot::* which) {
    for (size_t i = 0; i < slots.size(); ++i) if (!IsOn(d.values[i], slots[i].*which)) return false;
    return true;
}

// --- switching ----------------------------------------------------------

// Puts back what is still ours and forgets the saved originals.
bool Undo(const Def& d, const std::vector<Slot>& slots) {
    bool ok = true;
    for (size_t i = 0; i < slots.size(); ++i) if (slots[i].ours) ok = Change(d.values[i], slots[i].old) && ok;
    if (ok) RegDeleteTreeW(Root(d.info.admin), SavedKey(d.info.admin, d).c_str());
    if (kLive && ok && d.effect == FX_POWER && GetPlan() != Plan(kOurs)) PowerDeleteScheme(nullptr, &kOurs);
    return ok;
}

bool Switch(const Def& d, bool on) {
    const std::vector<Slot> slots = Slots(d);
    const bool isOn = AllOn(d, slots, &Slot::now), wasOn = AllOn(d, slots, &Slot::old);
    if (on && isOn) return true;
    if (on == wasOn || (!on && !isOn)) return Undo(d, slots);
    // On, or off for something that was already on before Rads. Never changes what can't be undone.
    const HKEY root = Root(d.info.admin);
    const std::wstring saved = SavedKey(d.info.admin, d);
    bool ok = true;
    for (size_t i = 0; i < slots.size(); ++i) {
        const Value& v = d.values[i];
        const std::wstring name = SlotName(v, i);
        const Data want = on ? OnData(v, slots[i].now) : OffData(v, slots[i].now);
        ok = Save(root, saved, name, v, slots[i].old) && Save(root, saved, L"w" + name, v, want) && Change(v, want) && ok;
    }
    return ok;
}

enum Action { DO_OFF, DO_ON, DO_UNDO };
const wchar_t* const kActions[] = { L"off ", L"on ", L"undo " };

bool Run(const Def& d, Action a) { return a == DO_UNDO ? Undo(d, Slots(d)) : Switch(d, a == DO_ON); }
void Announce(Effect fx) {
    if (!kLive) return;
    auto text = [](const wchar_t* name) { return (int)TextNumber(Get(HKEY_CURRENT_USER, L"Control Panel\\Mouse", name)); };
    DWORD_PTR r = 0;
    switch (fx) {
    case FX_MOUSE: {
        int m[3] = { text(L"MouseThreshold1"), text(L"MouseThreshold2"), text(L"MouseSpeed") };
        SystemParametersInfoW(SPI_SETMOUSE, 0, m, SPIF_SENDCHANGE);
        break;
    }
    case FX_STICKY: {
        STICKYKEYS k{ sizeof(k), TextNumber(Get(HKEY_CURRENT_USER, L"Control Panel\\Accessibility\\StickyKeys", L"Flags")) };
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

bool Enterprise() {
    DWORD type = 0;
    GetProductInfo(10, 0, 0, 0, &type);
    switch (type) {
    case PRODUCT_ENTERPRISE: case PRODUCT_ENTERPRISE_N: case PRODUCT_ENTERPRISE_S: case PRODUCT_ENTERPRISE_S_N:
    case PRODUCT_EDUCATION: case PRODUCT_EDUCATION_N: case PRODUCT_IOTENTERPRISE: case PRODUCT_IOTENTERPRISES: return true;
    default: return false;
    }
}

int RunAll(HWND owner, const std::vector<std::wstring>& ids, Action a) {
    std::wstring admin;
    for (const std::wstring& id : ids) {
        const Def* d = Find(id);
        if (d && d->info.admin) admin += (admin.empty() ? L"" : L",") + id;
    }
    int result = 0;
    if (!admin.empty()) {
        const std::wstring args = kActions[a] + admin;
        result = kLive ? RunSelfElevated(owner, L"--tweaks " + args, 30000) : TweaksElevated(args);
    }
    for (const std::wstring& id : ids) {
        const Def* d = Find(id);
        if (!d) continue;
        if (!d->info.admin && !Run(*d, a) && !result) result = 1;
        Announce(d->effect);
    }
    return result;
}

} // namespace

std::vector<TweakInfo> ReadTweaks() {
    static const bool enterprise = Enterprise();
    std::vector<TweakInfo> out;
    for (const Def& d : Defs()) {
        const std::vector<Slot> slots = Slots(d);
        TweakInfo t = d.info;
        t.on = AllOn(d, slots, &Slot::now);
        t.changed = std::any_of(slots.begin(), slots.end(), [](const Slot& s) { return s.now != s.old; });
        t.wasOn = AllOn(d, slots, &Slot::old);
        if (!d.enterprise || enterprise || t.changed) out.push_back(t);
    }
    return out;
}

int CountChanged(const std::vector<TweakInfo>& tweaks) {
    return (int)std::count_if(tweaks.begin(), tweaks.end(), [](const TweakInfo& t) { return t.changed; });
}

int SetTweaks(HWND owner, const std::vector<std::wstring>& ids, bool on) { return RunAll(owner, ids, on ? DO_ON : DO_OFF); }

int UndoTweaks(HWND owner) {
    std::vector<std::wstring> ids;
    for (const TweakInfo& t : ReadTweaks()) if (t.changed) ids.push_back(t.id);
    return RunAll(owner, ids, DO_UNDO);
}

int TweaksElevated(const std::wstring& args) {
    int a = 0;
    while (a < 3 && args.rfind(kActions[a], 0) != 0) ++a;
    if (a == 3) return 2;
    std::wstring list = args.substr(wcslen(kActions[a])) + L",";
    int result = 0;
    for (size_t e; (e = list.find(L',')) != std::wstring::npos; list.erase(0, e + 1)) {
        const Def* d = Find(list.substr(0, e));
        if (!d || !d->info.admin) { if (e) result = 2; continue; }
        if (!Run(*d, (Action)a)) result = 1;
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
    const DWORD a = GetFileAttributesW(dir.c_str());
    if (a == INVALID_FILE_ATTRIBUTES || (a & FILE_ATTRIBUTE_REPARSE_POINT)) return total;   // a link can lead anywhere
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
