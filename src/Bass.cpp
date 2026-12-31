#define NOMINMAX
#include "Bass.h"
#include <windows.h>
#include <initguid.h>
#include <mmdeviceapi.h>
#include <functiondiscoverykeys_devpkey.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <optional>

using Microsoft::WRL::ComPtr;

namespace {
const char* const kBegin = "# >>> SerbiaWare bass boost >>>";
const char* const kEnd   = "# <<< SerbiaWare bass boost <<<";
const char* const kPaused = "# SerbiaWare paused: ";
const wchar_t* const kFile = L"SerbiaWare Bass.txt";

// 0 done, else a Windows error
DWORD ReadAll(const std::wstring& path, std::string& out) {
    out.clear();
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return GetLastError();
    LARGE_INTEGER size{};
    DWORD n = 0, err = 0;
    if (!GetFileSizeEx(h, &size)) err = GetLastError();
    else if (size.QuadPart > 4 * 1024 * 1024) err = ERROR_FILE_TOO_LARGE;
    else {
        out.resize((size_t)size.QuadPart);
        if (!out.empty() && (!ReadFile(h, out.data(), (DWORD)out.size(), &n, nullptr) || n != out.size())) err = ERROR_READ_FAULT;
    }
    CloseHandle(h);
    return err;
}

DWORD WriteAll(const std::wstring& path, const std::string& data) {
    std::string now;
    if (!ReadAll(path, now) && now == data) return 0;
    const std::wstring tmp = path + L".swtmp";
    HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return GetLastError();
    DWORD n = 0;
    const bool ok = data.empty() || (WriteFile(h, data.data(), (DWORD)data.size(), &n, nullptr) && n == data.size());
    DWORD err = ok && FlushFileBuffers(h) ? 0 : GetLastError();
    CloseHandle(h);
    // Equalizer APO may be reading the file at this very moment
    for (int i = 0; !err; ++i) {
        if (MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) return 0;
        const DWORD e = GetLastError();
        if (i >= 5 || (e != ERROR_SHARING_VIOLATION && e != ERROR_ACCESS_DENIED)) err = e;
        else Sleep(10);
    }
    DeleteFileW(tmp.c_str());
    return err;
}

std::vector<std::string> Lines(const std::string& text) {
    std::vector<std::string> v;
    for (size_t a = 0; a < text.size();) {
        const size_t e = text.find('\n', a);
        v.push_back(text.substr(a, e == std::string::npos ? std::string::npos : e - a + 1));
        if (e == std::string::npos) break;
        a = e + 1;
    }
    return v;
}

std::string Trimmed(const std::string& l) {
    const size_t a = l.find_first_not_of(" \t\r\n");
    return a == std::string::npos ? std::string() : l.substr(a, l.find_last_not_of(" \t\r\n") + 1 - a);
}

// Takes our block out of config.txt, line by line: whatever isn't ours stays, also between the marks. Without the end mark it
// stops at the first line that isn't ours. device: which output the block was for, empty if it had no Device line.
std::string WithoutBlock(const std::string& text, bool* found = nullptr, std::string* device = nullptr) {
    const std::vector<std::string> lines = Lines(text);
    std::string out;
    bool in = false;
    for (size_t i = 0; i < lines.size(); ++i) {
        const std::string l = Trimmed(lines[i]);
        if (l == kBegin) { in = true; if (found) *found = true; continue; }
        if (l == kEnd) { in = false; continue; }
        if (in) {
            if (l.rfind("Device: {", 0) == 0 && device) *device = l.substr(8);
            if (l == "Include: SerbiaWare Bass.txt" || l == "Device: all" || l.rfind("Device: {", 0) == 0 ||
                (l.rfind("# Turn it off in ", 0) == 0 && l.ends_with(" to remove these lines."))) continue;
            in = std::any_of(lines.begin() + (ptrdiff_t)i, lines.end(), [](const std::string& x) { return Trimmed(x) == kEnd; });
        }
        out += lines[i];
    }
    return out;
}

// Equalizer APO's installer leaves an example in config.txt that turns everything down by 6 dB. While our boost is on
// (it brings its own headroom) those three untouched lines are commented out; turning it off puts them back.
std::string PauseSample(const std::string& text, bool pause) {
    static const char* const sample[] = { "Preamp: -6 dB", "Include: example.txt", "GraphicEQ: 25 0; 40 0; 63 0; 100 0; 160 0; 250 0; 400 0; 630 0; 1000 0; 1600 0; 2500 0; 4000 0; 6300 0; 10000 0; 16000 0" };
    std::vector<std::string> lines = Lines(text);
    for (std::string& l : lines) if (l.rfind(kPaused, 0) == 0) l.erase(0, std::strlen(kPaused));
    if (pause) {
        std::vector<std::string*> used;
        for (std::string& l : lines) if (l.find_first_not_of(" \t\r\n") != std::string::npos) used.push_back(&l);
        bool untouched = used.size() == 3;
        for (size_t i = 0; untouched && i < 3; ++i) untouched = used[i]->substr(0, used[i]->find_last_not_of(" \t\r\n") + 1) == sample[i];
        if (untouched) for (std::string* l : used) l->insert(0, kPaused);
    }
    std::string out;
    for (const std::string& l : lines) out += l;
    return out;
}

SoundSettings Clamped(SoundSettings s) {
    s.mode = std::clamp(s.mode, 0, 2);
    s.gain = std::clamp(s.gain, 0, 24);
    s.hz = std::clamp(s.hz, 50, 300);
    s.cut = std::clamp(s.cut, 50, 300);
    s.strength = std::clamp(s.strength, 0, 100);
    s.protect = true;
    return s;
}

int Result(DWORD err) { return !err ? BASS_OK : err == ERROR_ACCESS_DENIED ? BASS_DENIED : BASS_FAILED; }

// ------------------------------------------------------ Windows' effects ----

// The settings of Windows' own sound effects. Found by measuring WMALFXGFXDSP.dll, the file that runs them.
const GUID kWinFx = { 0xb13412ee, 0x07af, 0x4c57, { 0xb0, 0x8b, 0xe3, 0x27, 0xf8, 0xdb, 0x08, 0x5b } };
const PROPERTYKEY kFxLoudness = { { 0xfc52a749, 0x4be9, 0x4510, { 0x89, 0x6e, 0x96, 0x6b, 0xa6, 0x52, 0x59, 0x80 } }, 3 };    // bool
const PROPERTYKEY kFxBassGain = { { 0xae7f0b2a, 0x96fc, 0x493a, { 0x92, 0x47, 0xa0, 0x19, 0xf1, 0xf7, 0x01, 0xe1 } }, 3 };    // 1..7, 3 dB each
const PROPERTYKEY kFxBassHz   = { { 0x61e8acb9, 0xf04f, 0x4f40, { 0xa6, 0x5f, 0x8f, 0x49, 0xfa, 0xb3, 0xba, 0x10 } }, 4 };
const PROPERTYKEY kFxBassMode = { { 0x1864a4e0, 0xefc1, 0x45e6, { 0xa6, 0x75, 0x57, 0x86, 0xcb, 0xf3, 0xb9, 0xf0 } }, 4 };    // 0 off, 1 cuts the bass, 2 boosts it
// How fast quiet sounds come back up after a loud one. 7 is slowest; unset is 4, which leaves a headshot right after your own shot
// 10 dB quieter than before. 1 makes it 12 dB louder.
const PROPERTYKEY kFxRecover  = { { 0x9c00eeed, 0xedce, 0x4cd8, { 0xae, 0x08, 0xcb, 0x05, 0xe8, 0xef, 0x57, 0xa0 } }, 3 };
const PROPERTYKEY kFxDisabled = { { 0x1da5d803, 0xd492, 0x4edd, { 0x8c, 0x23, 0xe0, 0xc0, 0xff, 0xee, 0x7f, 0x0e } }, 5 };    // "Audio enhancements" is off

std::wstring IdOf(IMMDevice* d) {
    LPWSTR s = nullptr;
    std::wstring id;
    if (d && SUCCEEDED(d->GetId(&s)) && s) { id = s; CoTaskMemFree(s); }
    return id;
}

ComPtr<IMMDevice> DefaultOutput(IMMDeviceEnumerator* all) {
    ComPtr<IMMDevice> d;
    if (all) all->GetDefaultAudioEndpoint(eRender, eConsole, &d);
    return d;
}

ComPtr<IMMDeviceEnumerator> Outputs() {
    ComPtr<IMMDeviceEnumerator> all;
    CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&all));
    return all;
}

HRESULT EffectSettings(IMMDevice* d, DWORD access, ComPtr<IPropertyStore>& user) {
    ComPtr<IAudioSystemEffectsPropertyStore> fx;
    PROPVARIANT which;
    PropVariantInit(&which);
    which.vt = (VARTYPE)VT_CLSID;
    which.puuid = const_cast<GUID*>(&kWinFx);
    const HRESULT hr = d ? d->Activate(__uuidof(IAudioSystemEffectsPropertyStore), CLSCTX_INPROC_SERVER, &which, &fx) : E_POINTER;
    return FAILED(hr) ? hr : fx->OpenUserPropertyStore(access, user.ReleaseAndGetAddressOf());
}

int GetInt(IPropertyStore* p, const PROPERTYKEY& k, int none) {
    PROPVARIANT v;
    PropVariantInit(&v);
    int r = none;
    if (SUCCEEDED(p->GetValue(k, &v))) r = v.vt == VT_BOOL ? v.boolVal != 0 : v.vt == VT_I4 || v.vt == VT_UI4 ? v.lVal : none;
    PropVariantClear(&v);
    return r;
}

// Opens the settings of one output. The tests put a made-up store here.
using OpenFx = std::function<HRESULT(DWORD access, ComPtr<IPropertyStore>&)>;
OpenFx SettingsOf(const std::wstring& id) {
    return [id](DWORD access, ComPtr<IPropertyStore>& p) {
        const ComPtr<IMMDeviceEnumerator> all = Outputs();
        ComPtr<IMMDevice> d;
        const HRESULT hr = all ? all->GetDevice(id.c_str(), &d) : E_FAIL;
        return FAILED(hr) ? hr : EffectSettings(d.Get(), access, p);
    };
}

int FxResult(HRESULT hr) {
    return SUCCEEDED(hr) ? BASS_OK : hr == E_ACCESSDENIED || hr == STG_E_ACCESSDENIED ? BASS_FX_DENIED
         : hr == E_NOINTERFACE || hr == E_NOTIMPL || hr == HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED) ? BASS_UNSUPPORTED : BASS_FAILED;
}

// Every setting Rads writes. type 0: the output has no such value.
struct FxValue { VARTYPE type = 0; unsigned long long raw = 0; };
enum { FX_LOUD, FX_GAIN, FX_HZ, FX_MODE, FX_RECOVER, FX_COUNT };
using FxValues = std::array<FxValue, FX_COUNT>;
const PROPERTYKEY* const kFxKeys[FX_COUNT] = { &kFxLoudness, &kFxBassGain, &kFxBassHz, &kFxBassMode, &kFxRecover };
constexpr int kFxPlain[FX_COUNT] = { 0, 2, 80, 0, 4 };          // what Windows does without a value

FxValue Fx(int key, int v) { return { (VARTYPE)(key == FX_LOUD ? VT_BOOL : VT_I4), (unsigned)v }; }
int Num(const FxValues& v, int key) { return v[key].type ? (int)v[key].raw : kFxPlain[key]; }
bool Same(const FxValue& a, const FxValue& b) { return !a.type == !b.type && a.raw == b.raw; }
bool Same(const FxValues& a, const FxValues& b) { for (int k = 0; k < FX_COUNT; ++k) if (!Same(a[k], b[k])) return false; return true; }

HRESULT ReadFx(IPropertyStore* p, FxValues& out) {
    out = {};
    for (int k = 0; k < FX_COUNT; ++k) {
        PROPVARIANT v;
        PropVariantInit(&v);
        const HRESULT hr = p->GetValue(*kFxKeys[k], &v);
        const VARTYPE vt = v.vt;
        if (SUCCEEDED(hr)) {
            if (vt == VT_BOOL) out[k] = { vt, v.boolVal ? 1ull : 0 };
            else if (vt == VT_I4 || vt == VT_UI4 || vt == VT_R4 || vt == VT_INT || vt == VT_UINT) out[k] = { vt, v.ulVal };
            else if (vt != VT_EMPTY) out[k].type = VT_ILLEGAL;
        }
        PropVariantClear(&v);
        if (FAILED(hr) && hr != HRESULT_FROM_WIN32(ERROR_NOT_FOUND)) return hr;
        if (out[k].type == VT_ILLEGAL) return E_NOTIMPL;         // couldn't be put back later, so don't touch it
    }
    return S_OK;
}

// Writes what differs, then opens the settings again to see if they stayed. plain: write Windows' normal value instead of deleting one.
HRESULT WriteFx(const OpenFx& open, const FxValues& want, bool plain = false) {
    ComPtr<IPropertyStore> p;
    FxValues now;
    HRESULT hr = open(STGM_READWRITE, p);
    if (SUCCEEDED(hr)) hr = ReadFx(p.Get(), now);
    FxValues goal = want;
    for (int k = 0; plain && k < FX_COUNT; ++k) if (!goal[k].type && now[k].type) goal[k] = Fx(k, kFxPlain[k]);
    bool changed = false;
    for (int k = 0; SUCCEEDED(hr) && k < FX_COUNT; ++k) {
        if (Same(now[k], goal[k])) continue;
        PROPVARIANT v;
        PropVariantInit(&v);
        v.vt = goal[k].type;
        if (v.vt == VT_BOOL) v.boolVal = goal[k].raw ? VARIANT_TRUE : VARIANT_FALSE; else if (v.vt) v.ulVal = (ULONG)goal[k].raw;
        hr = p->SetValue(*kFxKeys[k], v);
        changed = true;
    }
    if (FAILED(hr) || !changed) return hr;
    if (FAILED(hr = p->Commit())) return hr;
    p.Reset();
    if (SUCCEEDED(hr = open(STGM_READ, p))) hr = ReadFx(p.Get(), now);
    return FAILED(hr) ? hr : Same(now, goal) ? S_OK : E_FAIL;
}
HRESULT PutBack(const OpenFx& open, const FxValues& v) {
    const HRESULT hr = WriteFx(open, v);
    return SUCCEEDED(hr) ? hr : WriteFx(open, v, true);
}

// What an output was set to before Rads first changed it, one line per output. A line stays until the output has it back.
std::wstring g_soundDir;
struct Saved { std::string id; FxValues v; };

std::string Narrow(const std::wstring& w) { std::string s; for (wchar_t c : w) s += c < 128 ? (char)c : '?'; return s; }

DWORD LoadSaved(std::vector<Saved>& all) {
    all.clear();
    if (g_soundDir.empty()) return ERROR_PATH_NOT_FOUND;
    std::string text;
    const DWORD err = ReadAll(g_soundDir + L"\\Sound before Rads.txt", text);
    if (err) return err == ERROR_FILE_NOT_FOUND ? 0 : err;
    for (const std::string& line : Lines(text)) {
        char id[200];
        unsigned t[FX_COUNT];
        Saved s;
        if (line[0] == '#' || sscanf_s(line.c_str(), "%199s %u:%llu %u:%llu %u:%llu %u:%llu %u:%llu", id, (unsigned)sizeof(id), &t[0], &s.v[0].raw, &t[1], &s.v[1].raw,
                                       &t[2], &s.v[2].raw, &t[3], &s.v[3].raw, &t[4], &s.v[4].raw) != 1 + 2 * FX_COUNT) continue;
        for (int k = 0; k < FX_COUNT; ++k) s.v[k].type = (VARTYPE)t[k];
        s.id = id;
        all.push_back(s);
    }
    return 0;
}

DWORD StoreSaved(const std::vector<Saved>& all) {
    const std::wstring path = g_soundDir + L"\\Sound before Rads.txt";
    if (all.empty()) return DeleteFileW(path.c_str()) || GetLastError() == ERROR_FILE_NOT_FOUND ? 0 : GetLastError();
    std::string text = "# Your sound settings from before Rads changed them. Off in Rads puts them back.\r\n";
    for (const Saved& s : all) {
        text += s.id;
        for (const FxValue& v : s.v) text += " " + std::to_string(v.type) + ":" + std::to_string(v.raw);
        text += "\r\n";
    }
    return WriteAll(path, text);
}

const Saved* Find(const std::vector<Saved>& all, const std::string& id) {
    for (const Saved& s : all) if (s.id == id) return &s;
    return nullptr;
}

// The versions before there was a saved file set the fastest recovery, which Windows' own window doesn't offer.
bool LooksOurs(const FxValues& v) { return Num(v, FX_RECOVER) == 1 && (Num(v, FX_LOUD) || Num(v, FX_MODE)); }

FxValues TurnedOff(FxValues v) {
    if (Num(v, FX_LOUD)) v[FX_LOUD] = Fx(FX_LOUD, 0);
    if (Num(v, FX_MODE)) v[FX_MODE] = Fx(FX_MODE, 0);
    return v;
}

int RecoveryOf(int strength) { return strength < 25 ? 3 : strength < 75 ? 2 : 1; }

// Off without saved values (an output an older version changed) turns off both effects and leaves the rest alone.
int ApplyWindows(const OpenFx& open, const std::wstring& wid, const SoundSettings& in) {
    const SoundSettings s = Clamped(in);
    const std::string id = Narrow(wid);
    const int step = s.mode == SOUND_BASS ? std::clamp((s.gain + 1) / 3, 0, 7) : 0;
    std::vector<Saved> all;
    if (LoadSaved(all)) return BASS_NO_BACKUP;
    const Saved* saved = Find(all, id);
    ComPtr<IPropertyStore> p;
    FxValues before;
    HRESULT hr = open(STGM_READ, p);
    if (SUCCEEDED(hr)) hr = ReadFx(p.Get(), before);
    if (FAILED(hr)) return FxResult(hr);
    p.Reset();

    auto forget = [&] { std::erase_if(all, [&](const Saved& x) { return x.id == id; }); return StoreSaved(all); };
    if (!step && s.mode != SOUND_STEPS) {
        hr = saved ? PutBack(open, saved->v) : WriteFx(open, TurnedOff(before));
        if (SUCCEEDED(hr)) return saved && forget() ? BASS_NO_BACKUP : BASS_OK;
    } else {
        const bool fresh = !saved;
        if (fresh) {
            all.push_back({ id, LooksOurs(before) ? TurnedOff(before) : before });
            if (StoreSaved(all)) return BASS_NO_BACKUP;          // nothing was changed yet
            saved = &all.back();
        }
        FxValues want = saved->v;
        want[FX_LOUD] = Fx(FX_LOUD, !step);
        want[FX_MODE] = Fx(FX_MODE, step ? 2 : 1);
        want[FX_HZ] = Fx(FX_HZ, step ? s.hz : s.cut);
        if (step) want[FX_GAIN] = Fx(FX_GAIN, step); else want[FX_RECOVER] = Fx(FX_RECOVER, RecoveryOf(s.strength));
        hr = WriteFx(open, want);
        if (SUCCEEDED(hr)) return BASS_OK;
        if (SUCCEEDED(PutBack(open, before))) { if (fresh) forget(); }
        return FxResult(hr);
    }
    PutBack(open, before);
    return FxResult(hr);
}

// Puts an output back, but only if Rads changed it.
int RestoreWindows(const OpenFx& open, const std::wstring& id, bool* was = nullptr) {
    std::vector<Saved> all;
    if (LoadSaved(all)) return BASS_NO_BACKUP;
    bool ours = Find(all, Narrow(id)) != nullptr;
    if (!ours) {
        ComPtr<IPropertyStore> p;
        FxValues v;
        ours = SUCCEEDED(open(STGM_READ, p)) && SUCCEEDED(ReadFx(p.Get(), v)) && LooksOurs(v);
    }
    if (was) *was = ours;
    return ours ? ApplyWindows(open, id, {}) : BASS_OK;
}

SoundState ReadState(const FxValues& v, SoundSettings& now) {
    const int bass = Num(v, FX_MODE), hz = std::clamp(Num(v, FX_HZ), 50, 300), rec = Num(v, FX_RECOVER);
    const bool loud = Num(v, FX_LOUD) != 0;
    if (bass == 2) {
        const int step = Num(v, FX_GAIN);
        now.mode = SOUND_BASS;
        now.gain = 3 * (step >= 1 && step <= 7 ? step : 2);      // 6 dB is what Windows uses if there is no valid value
        now.hz = hz;
        return loud ? SoundState::PartlyOn : SoundState::Bass;
    }
    if (!loud && bass != 1) return SoundState::Off;
    now.mode = SOUND_STEPS;
    if (bass == 1) now.cut = hz;
    if (rec >= 1 && rec <= 3) now.strength = (3 - rec) * 50;
    return loud && bass == 1 && rec >= 1 && rec <= 3 ? SoundState::Footsteps : SoundState::PartlyOn;
}
// Which effects Windows loads for an output, from its registry key.
struct Loaded { bool windows = false, apo = false, off = false; };
Loaded LoadedEffects(const std::wstring& id) {
    Loaded r;
    const size_t at = id.rfind(L'{');
    HKEY key = nullptr;
    if (at == std::wstring::npos || RegOpenKeyExW(HKEY_LOCAL_MACHINE, (L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\MMDevices\\Audio\\Render\\" + id.substr(at) + L"\\FxProperties").c_str(),
                                                  0, KEY_READ | KEY_WOW64_64KEY, &key) != ERROR_SUCCESS) return r;
    wchar_t name[256];
    BYTE data[2048];
    for (DWORD k = 0;; ++k) {
        DWORD nn = 256, nd = sizeof(data) - 4, type = 0;
        const LSTATUS st = RegEnumValueW(key, k, name, &nn, nullptr, &type, data, &nd);
        if (st == ERROR_MORE_DATA) continue;
        if (st != ERROR_SUCCESS) break;
        std::memset(data + nd, 0, 4);
        if (type == REG_SZ || type == REG_MULTI_SZ) {
            std::wstring text((const wchar_t*)data, nd / sizeof(wchar_t));
            for (wchar_t& c : text) c = (wchar_t)towupper(c);
            if (text.find(L"EACD2258-FCAC-4FF4-B36D-419E924A6D79") != std::wstring::npos || text.find(L"EC1CC9CE-FAED-4822-828A-82A81A6F018F") != std::wstring::npos) r.apo = true;
            if (text.find(L"C9453E73-8C5C-4463-9984-AF8BAB2F5447") != std::wstring::npos) r.windows = true;
        } else if (type == REG_DWORD && nd == 4 && _wcsicmp(name, L"{1da5d803-d492-4edd-8c23-e0c0ffee7f0e},5") == 0) {
            r.off = *(const DWORD*)data != 0;
        }
    }
    RegCloseKey(key);
    return r;
}

// What Windows' boost really does, measured at 80 Hz for +3 to +21 dB, in tenths of a dB. Other cutoffs only move it sideways.
constexpr double kMeasuredHz[] = { 12, 20, 30, 40, 50, 60, 70, 80, 92, 104, 120, 140, 160, 200, 256, 320, 400, 560, 800, 1280, 2400 };
constexpr short kMeasured[7][21] = {
    { 1, 2, 5, 8, 12, 15, 16, 13, 5, -6, -20, -32, -39, -46, -49, -51, -51, -52, -52, -52, -52 },
    { 1, 3, 6, 11, 16, 20, 22, 19, 10, -2, -19, -36, -48, -61, -69, -73, -75, -76, -77, -77, -78 },
    { 1, 3, 7, 12, 18, 23, 26, 24, 15, 2, -16, -36, -51, -70, -84, -92, -96, -100, -102, -103, -103 },
    { 1, 4, 8, 14, 20, 26, 29, 27, 19, 6, -12, -33, -50, -74, -93, -106, -114, -121, -125, -128, -129 },
    { 1, 4, 9, 15, 22, 28, 31, 30, 22, 9, -9, -31, -48, -74, -98, -114, -127, -139, -147, -152, -154 },
    { 1, 4, 9, 15, 23, 29, 33, 32, 24, 12, -7, -28, -46, -73, -99, -119, -135, -153, -165, -175, -179 },
    { 2, 4, 9, 16, 23, 30, 34, 33, 26, 14, -5, -26, -44, -72, -99, -120, -139, -162, -180, -195, -203 },
};

// -------------------------------------------------------- Equalizer APO ----

// "{...}" of an output's ID, which is how Equalizer APO tells outputs apart. Empty if it isn't one: this also comes from a command line.
std::string GuidOf(const std::wstring& id) {
    const size_t at = id.rfind(L'{');
    std::string g = at == std::wstring::npos ? "" : Narrow(id.substr(at));
    while (!g.empty() && g.back() == ' ') g.pop_back();
    return g.size() == 38 && g.back() == '}' && g.find_first_not_of("0123456789abcdefABCDEF-", 1) == 37 ? g : "";
}

// How many of the numbers were there: 5 from versions without a strength, 0 if they make no sense.
int ParseArgs(const wchar_t* text, SoundSettings& s) {
    int v[6]{ 0, 0, 0, 0, 0, 100 };
    const int n = swscanf_s(text, L"%d %d %d %d %d %d", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]);
    if (n < 5) return 0;
    s.mode = v[0]; s.gain = v[1]; s.hz = v[2]; s.cut = v[3]; s.strength = v[5];
    s = Clamped(s);
    return n;
}

struct ApoNow {
    SoundSettings s;
    bool on = false, old = false;                                // old: from a version with other settings, or without a Device line
    std::string device;                                          // the output it is for, empty: all
    bool For(const std::string& guid) const { return on && (device.empty() || _stricmp(device.c_str(), guid.c_str()) == 0); }
};
ApoNow ReadApo(const std::wstring& dir) {
    ApoNow r;
    std::string config, ours;
    if (dir.empty() || ReadAll(dir + L"\\config.txt", config)) return r;
    WithoutBlock(config, &r.on, &r.device);
    if (!r.on || ReadAll(dir + L"\\" + kFile, ours)) { r.on = false; return r; }
    r.old = r.device.empty();
    auto after = [&](const char* tag) { const size_t at = ours.find(tag); return at == std::string::npos ? std::wstring() : std::wstring(ours.begin() + (ptrdiff_t)(at + std::strlen(tag)), ours.end()); };
    if (const int n = ParseArgs(after("# Mode: ").c_str(), r.s)) { r.old |= n < 6; return r; }
    int gain = 0, hz = 80, profile = 0, protect = 0;                 // both older kinds of file
    if (swscanf_s(after("# Sound: ").c_str(), L"%d %d %d %d", &gain, &hz, &profile, &protect) == 4 && !profile && gain > 0) {
        r.s.mode = SOUND_BASS;
        r.s.gain = gain;
        r.s.hz = hz;
    } else {
        r.s.mode = SOUND_STEPS;
    }
    r.s = Clamped(r.s);
    r.old = true;
    return r;
}

// Off leaves a block that is for another output alone.
int ApplyApo(const std::wstring& dir, const std::string& guid, const SoundSettings& in) {
    const SoundSettings s = Clamped(in);
    if (dir.empty()) return BASS_NO_APO;
    const std::wstring config = dir + L"\\config.txt", ours = dir + L"\\" + kFile;
    const std::vector<BassFilter> filters = BassFilters(s);
    std::string text, oldOurs, device;
    DWORD err = ReadAll(config, text);
    if (err && err != ERROR_FILE_NOT_FOUND) return Result(err);       // never overwrite settings that couldn't be read
    const std::string before = text;
    text = WithoutBlock(text, nullptr, &device);
    if (filters.empty()) {
        if (!device.empty() && _stricmp(device.c_str(), guid.c_str()) != 0) return BASS_OK;
        text = PauseSample(text, false);
        if (text != before && (err = WriteAll(config, text)) != 0) return Result(err);
        DeleteFileW(ours.c_str());
        return BASS_OK;
    }
    if (guid.empty()) return BASS_FAILED;
    text = PauseSample(text, true);

    char line[160];
    std::string body = "# SerbiaWare bass boost. Managed by Rads: change it in the app, not here.\r\n# Mode: " + Narrow(BassArgs(s));
    sprintf_s(line, "\r\nPreamp: %.2f dB\r\n", BassPreamp(s));
    body += line;
    int i = 0;
    for (const BassFilter& f : filters) {
        sprintf_s(line, "Filter %d: ON %s Fc %.1f Hz Gain %.2f dB Q %.2f\r\n", ++i, f.shelf ? "LSC" : "PK", f.fc, f.gain, f.q);
        body += line;
    }
    if (!text.empty() && text.back() != '\n') text += "\r\n";
    text += std::string(kBegin) + "\r\n# Turn it off in Rads to remove these lines.\r\nDevice: " + guid + "\r\nInclude: SerbiaWare Bass.txt\r\nDevice: all\r\n" + kEnd + "\r\n";

    const bool had = !ReadAll(ours, oldOurs);
    std::string check;
    if ((err = WriteAll(ours, body)) != 0) return Result(err);
    if ((err = WriteAll(config, text)) == 0 && ((err = ReadAll(config, check)) != 0 || check != text)) {
        if (!err) err = ERROR_WRITE_FAULT;
        WriteAll(config, before);
    }
    if (err) { if (had) WriteAll(ours, oldOurs); else DeleteFileW(ours.c_str()); }
    return Result(err);
}

std::wstring DefaultId() { return IdOf(DefaultOutput(Outputs().Get()).Get()); }

std::optional<SoundSettings> g_waiting;                          // wanted, but the output in between couldn't do it

int ApplyTo(const SoundOutput& to, const SoundSettings& s) {
    switch (to.path) {
    case SoundPath::Apo:
        RestoreWindows(SettingsOf(to.id), to.id);                // from before Equalizer APO was attached to it
        return ApplyApo(BassConfigDir(), GuidOf(to.id), s);
    case SoundPath::Windows: return ApplyWindows(SettingsOf(to.id), to.id, s);
    case SoundPath::EffectsOff: return BASS_EFFECTS_OFF;
    case SoundPath::NotSupported: return to.error ? to.error : BASS_UNSUPPORTED;
    default: return BASS_NO_OUTPUT;
    }
}

// ----------------------------------------------------- the output changes ----

struct Watcher : IMMNotificationClient {
    HWND hwnd;
    UINT message;
    Watcher(HWND h, UINT m) : hwnd(h), message(m) {}
    STDMETHODIMP QueryInterface(REFIID id, void** p) override {
        *p = id == __uuidof(IUnknown) || id == __uuidof(IMMNotificationClient) ? this : nullptr;
        return *p ? S_OK : E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return 2; }         // lives until StopWatchingSound
    STDMETHODIMP_(ULONG) Release() override { return 1; }
    STDMETHODIMP OnDefaultDeviceChanged(EDataFlow flow, ERole role, LPCWSTR) override {
        if (flow == eRender && role == eConsole) PostMessageW(hwnd, message, 0, 0);
        return S_OK;
    }
    STDMETHODIMP OnDeviceStateChanged(LPCWSTR, DWORD) override { return S_OK; }
    STDMETHODIMP OnDeviceAdded(LPCWSTR) override { return S_OK; }
    STDMETHODIMP OnDeviceRemoved(LPCWSTR) override { return S_OK; }
    STDMETHODIMP OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) override { return S_OK; }
};
Watcher* g_watcher = nullptr;
IMMDeviceEnumerator* g_watched = nullptr;

} // namespace

void SetSoundDir(const std::wstring& dir) { g_soundDir = dir; }

bool WatchSoundOutput(HWND hwnd, unsigned message) {
    StopWatchingSound();
    ComPtr<IMMDeviceEnumerator> all = Outputs();
    if (!all) return false;
    g_watcher = new Watcher(hwnd, message);
    if (FAILED(all->RegisterEndpointNotificationCallback(g_watcher))) { delete g_watcher; g_watcher = nullptr; return false; }
    g_watched = all.Detach();
    return true;
}
void StopWatchingSound() {
    if (!g_watched) return;
    g_watched->UnregisterEndpointNotificationCallback(g_watcher);    // waits for a running call
    g_watched->Release();
    delete g_watcher;
    g_watched = nullptr;
    g_watcher = nullptr;
}

std::vector<BassFilter> BassFilters(const SoundSettings& in) {
    const SoundSettings s = Clamped(in);
    std::vector<BassFilter> f;
    if (s.mode == SOUND_BASS && s.gain > 0) f.push_back({ true, s.hz * 1.2, (double)s.gain, 0.7 });
    if (s.mode == SOUND_STEPS) {
        const double t = s.strength / 50.0;                                  // 0 light, 1 normal, 2 strong
        auto at = [t](double light, double normal, double strong) { return t < 1 ? light + (normal - light) * t : normal + (strong - normal) * (t - 1); };
        f.push_back({ true, s.cut * 0.6, at(-4, -8, -10), 0.7 });            // rumble, wind and engines hide steps
        f.push_back({ false, 2800, at(3, 6, 8), 0.8 });                      // where steps are heard best
        f.push_back({ false, 5500, at(1.5, 3, 4), 1.2 });                    // the crack of a headshot
    }
    return f;
}
// The filters Equalizer APO uses (Audio EQ Cookbook), at 48 kHz.
static double BassLevel(const std::vector<BassFilter>& filters, double hz) {
    double total = 0;
    const double w = 2 * 3.14159265358979 * hz / 48000, phi = 4 * std::pow(std::sin(w / 2), 2);
    for (const BassFilter& f : filters) {
        const double A = std::pow(10, f.gain / 40), w0 = 2 * 3.14159265358979 * f.fc / 48000, c = std::cos(w0), al = std::sin(w0) / (2 * f.q), r = 2 * std::sqrt(A) * al;
        double b0, b1, b2, a0, a1, a2;
        if (f.shelf) {
            b0 = A * ((A + 1) - (A - 1) * c + r); b1 = 2 * A * ((A - 1) - (A + 1) * c); b2 = A * ((A + 1) - (A - 1) * c - r);
            a0 = (A + 1) + (A - 1) * c + r; a1 = -2 * ((A - 1) + (A + 1) * c); a2 = (A + 1) + (A - 1) * c - r;
        } else {
            b0 = 1 + al * A; b1 = a1 = -2 * c; b2 = 1 - al * A; a0 = 1 + al / A; a2 = 1 - al / A;
        }
        auto power = [phi](double x0, double x1, double x2) { return std::pow(x0 + x1 + x2, 2) + (x0 * x2 * phi - (x1 * (x0 + x2) + 4 * x0 * x2)) * phi; };
        total += 10 * std::log10(std::max(1e-30, power(b0, b1, b2)) / std::max(1e-30, power(a0, a1, a2)));
    }
    return total;
}

// Always enough that no pitch gets louder than it was, so nothing distorts.
double BassPreamp(const SoundSettings& in) {
    const SoundSettings s = Clamped(in);
    thread_local SoundSettings last;                             // the graph asks for every point
    thread_local double preamp = 0;
    if (s == last) return preamp;
    const std::vector<BassFilter> f = BassFilters(s);
    double top = 0;
    if (s.mode == SOUND_STEPS) top = s.strength < 50 ? 3.5 + s.strength * 0.07 : 7 + (s.strength - 50) * 0.05;
    for (double hz = 1; hz < 23000; hz *= 1.01) top = std::max(top, BassLevel(f, hz) + 0.05);
    last = s;
    return preamp = f.empty() ? 0 : -std::ceil(top * 100) / 100;
}

double SoundLevel(SoundPath path, const SoundSettings& s, double hz) {
    if (path == SoundPath::Apo) return BassLevel(BassFilters(s), hz) + BassPreamp(s);
    const int step = s.mode == SOUND_BASS ? std::clamp((s.gain + 1) / 3, 0, 7) : 0;
    if (!step) return 0;
    const short* m = kMeasured[step - 1];
    const double x = hz * 80 / std::clamp(s.hz, 50, 300);
    constexpr int last = (int)std::size(kMeasuredHz) - 1;
    if (x <= kMeasuredHz[0]) return m[0] / 10.0;
    for (int i = 0; i < last; ++i) if (x < kMeasuredHz[i + 1]) {
        const double t = std::log(x / kMeasuredHz[i]) / std::log(kMeasuredHz[i + 1] / kMeasuredHz[i]);
        return (m[i] + (m[i + 1] - m[i]) * t) / 10;
    }
    return m[last] / 10.0;
}
// Windows: measured with made-up steps, headshots, wind and gunfire, so in a game these are estimates. A headshot counts half on
// its own and half right after your own shot. Equalizer APO: calculated; it only changes the tone and can't tell loud from quiet.
StepsEffect StepsLevels(SoundPath path, const SoundSettings& in) {
    const SoundSettings s = Clamped(in);
    if (path == SoundPath::Apo) {
        const double steps = (SoundLevel(path, s, 1500) + SoundLevel(path, s, 2600) + SoundLevel(path, s, 4000)) / 3, mid = SoundLevel(path, s, 400);
        return { steps, 0, SoundLevel(path, s, 5000), mid, SoundLevel(path, s, 50), false };
    }
    constexpr double measured[3][3] = { { 20, 14, -3 }, { 19, 10, -4 }, { 10, 6, -5 } };      // recovery 1..3: after shots, headshots, gunfire
    const double* m = measured[RecoveryOf(s.strength) - 1];
    constexpr double hz[] = { 50, 80, 120, 150, 200, 300 }, left[] = { 17, 13.7, 8.6, 4.6, -1.8, -12.8 };
    int i = 0;
    while (i < 4 && s.cut > hz[i + 1]) ++i;
    return { 20, m[0], m[1], m[2], left[i] + (left[i + 1] - left[i]) * (s.cut - hz[i]) / (hz[i + 1] - hz[i]) };
}

SoundOutput ReadSound() {
    SoundOutput o;
    o.apoInstalled = !BassConfigDir().empty();
    const ComPtr<IMMDevice> d = DefaultOutput(Outputs().Get());
    if (!d) return o;
    o.id = IdOf(d.Get());
    ComPtr<IPropertyStore> props;
    if (SUCCEEDED(d->OpenPropertyStore(STGM_READ, &props))) {
        PROPVARIANT v;
        PropVariantInit(&v);
        if (SUCCEEDED(props->GetValue(PKEY_Device_FriendlyName, &v)) && v.vt == VT_LPWSTR && v.pwszVal) o.name = v.pwszVal;
        PropVariantClear(&v);
    }
    const Loaded fx = LoadedEffects(o.id);
    ComPtr<IPropertyStore> user;
    FxValues values;
    HRESULT hr = EffectSettings(d.Get(), STGM_READ, user);
    const bool off = fx.off || (user && GetInt(user.Get(), kFxDisabled, 0) != 0);
    if (SUCCEEDED(hr)) hr = ReadFx(user.Get(), values);
    if (fx.apo) {
        o.path = off ? SoundPath::EffectsOff : SoundPath::Apo;
        const ApoNow apo = ReadApo(BassConfigDir());
        if (apo.For(GuidOf(o.id))) o.now = apo.s;
        o.state = o.now.mode == SOUND_STEPS ? SoundState::EqOnly : o.now.mode == SOUND_BASS ? SoundState::Bass : SoundState::Off;
    } else if (fx.windows && SUCCEEDED(hr)) {
        o.path = off ? SoundPath::EffectsOff : SoundPath::Windows;
        o.state = ReadState(values, o.now);
    } else {
        o.path = SoundPath::NotSupported;
        o.error = fx.windows ? FxResult(hr) : BASS_UNSUPPORTED;
    }
    if (off) o.state = SoundState::Off;
    return o;
}

int ApplySound(const SoundOutput& to, const SoundSettings& s) {
    const std::wstring id = DefaultId();
    if (id.empty()) return BASS_NO_OUTPUT;
    g_waiting.reset();
    if (id == to.id) return ApplyTo(to, s);
    MoveSound(to.id, {});                                        // the output changed since the page was drawn
    return ApplyTo(ReadSound(), s);
}

int MoveSound(const std::wstring& oldId, const SoundSettings& wanted, SoundSettings* used) {
    const SoundOutput now = ReadSound();
    if (now.id == oldId) return BASS_OK;
    std::vector<Saved> all;
    LoadSaved(all);
    bool ours = false;
    const std::string nowId = Narrow(now.id);
    for (const Saved& s : all) if (s.id != nowId) RestoreWindows(SettingsOf(std::wstring(s.id.begin(), s.id.end())), std::wstring(s.id.begin(), s.id.end()));
    ours = Find(all, Narrow(oldId)) != nullptr;
    if (!ours && !oldId.empty()) RestoreWindows(SettingsOf(oldId), oldId, &ours);

    const std::wstring dir = BassConfigDir();
    const std::string oldGuid = GuidOf(oldId);
    const ApoNow apo = ReadApo(dir);
    int cleared = BASS_OK;
    if (!oldGuid.empty() && LoadedEffects(oldId).apo && apo.For(oldGuid)) {
        ours = true;
        if (now.path != SoundPath::Apo || wanted.mode == SOUND_OFF) cleared = ApplyApo(dir, oldGuid, {});
    }

    if (ours) g_waiting = wanted;
    if (!g_waiting) return cleared;                              // the old sound was the user's own, so there is nothing to bring along
    const SoundSettings s = *g_waiting;
    if (used) *used = s;
    if (s.mode == SOUND_OFF) { g_waiting.reset(); return cleared; }
    const int code = ApplyTo(now, s);
    if (code == BASS_OK) g_waiting.reset();
    return code ? code : cleared;
}

void UpdateOldBass() {
    const ComPtr<IMMDevice> d = DefaultOutput(Outputs().Get());
    const std::wstring id = IdOf(d.Get());
    if (id.empty()) return;
    if (LoadedEffects(id).apo) {
        const std::wstring dir = BassConfigDir();
        const ApoNow apo = ReadApo(dir);
        if (apo.old && apo.For(GuidOf(id))) ApplyApo(dir, GuidOf(id), apo.s);
        return;
    }
    // Bass and louder steps at once, which one version allowed: they cancel out, and steps are what matters.
    ComPtr<IPropertyStore> user;
    FxValues v;
    std::vector<Saved> all;
    if (FAILED(EffectSettings(d.Get(), STGM_READ, user)) || FAILED(ReadFx(user.Get(), v)) || LoadSaved(all)) return;
    if (Num(v, FX_MODE) != 2 || !Num(v, FX_LOUD) || !(Find(all, Narrow(id)) || LooksOurs(v))) return;
    SoundOutput o = ReadSound();
    o.now.mode = SOUND_STEPS;
    if (o.path == SoundPath::Windows) ApplySound(o, o.now);
}
std::wstring BassConfigDir() {
    wchar_t path[MAX_PATH];
    DWORD n = sizeof(path);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\EqualizerAPO", L"ConfigPath", RRF_RT_REG_SZ | RRF_SUBKEY_WOW6464KEY, nullptr, path, &n) != ERROR_SUCCESS) return {};
    std::wstring dir = path;
    while (!dir.empty() && dir.back() == L'\\') dir.pop_back();
    const DWORD a = GetFileAttributesW(dir.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) ? dir : L"";
}

std::wstring BassArgs(const SoundSettings& in) {
    const SoundSettings s = Clamped(in);
    std::wstring r;
    for (int v : { s.mode, s.gain, s.hz, s.cut, (int)s.protect, s.strength }) r += (r.empty() ? L"" : L" ") + std::to_wstring(v);
    return r;
}
std::wstring BassArgs(const SoundSettings& s, const std::wstring& outputId) { return BassArgs(s) + L" " + outputId; }

int BassApplyArgs(const std::wstring& args) {
    SoundSettings s;
    if (!ParseArgs(args.c_str(), s)) return 2;
    const bool com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED));
    const std::wstring id = GuidOf(args).empty() ? DefaultId() : args;
    if (!LoadedEffects(id).apo) s.mode = SOUND_OFF;              // the sound moved away from Equalizer APO
    const std::wstring dir = BassConfigDir();
    const std::string guid = GuidOf(id), had = ReadApo(dir).device;
    const int code = ApplyApo(dir, s.mode || had.empty() ? guid : had, s);
    if (com) CoUninitialize();
    return code;
}