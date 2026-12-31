#define NOMINMAX
#include "Bass.h"
#include <windows.h>
#include <initguid.h>
#include <mmdeviceapi.h>
#include <functiondiscoverykeys_devpkey.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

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
    DWORD err = ok ? 0 : GetLastError();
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

std::string WithoutBlock(std::string text) {
    for (;;) {
        const size_t a = text.find(kBegin);
        if (a == std::string::npos) return text;
        const size_t e = text.find(kEnd, a);
        if (e == std::string::npos) { text.erase(a); return text; }
        size_t b = e + std::strlen(kEnd);
        while (b < text.size() && (text[b] == '\r' || text[b] == '\n')) ++b;
        text.erase(a, b - a);
    }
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
    all->GetDefaultAudioEndpoint(eRender, eConsole, &d);
    return d;
}

ComPtr<IPropertyStore> EffectSettings(IMMDevice* d, DWORD access) {
    ComPtr<IAudioSystemEffectsPropertyStore> fx;
    ComPtr<IPropertyStore> user;
    PROPVARIANT which;
    PropVariantInit(&which);
    which.vt = (VARTYPE)VT_CLSID;
    which.puuid = const_cast<GUID*>(&kWinFx);
    if (d && SUCCEEDED(d->Activate(__uuidof(IAudioSystemEffectsPropertyStore), CLSCTX_INPROC_SERVER, &which, &fx))) fx->OpenUserPropertyStore(access, &user);
    return user;
}

int GetInt(IPropertyStore* p, const PROPERTYKEY& k, int none) {
    PROPVARIANT v;
    PropVariantInit(&v);
    int r = none;
    if (SUCCEEDED(p->GetValue(k, &v))) r = v.vt == VT_BOOL ? v.boolVal != 0 : v.vt == VT_I4 || v.vt == VT_UI4 ? v.lVal : none;
    PropVariantClear(&v);
    return r;
}

HRESULT SetInt(IPropertyStore* p, const PROPERTYKEY& k, int value, bool isBool = false) {
    PROPVARIANT v;
    PropVariantInit(&v);
    v.vt = (VARTYPE)(isBool ? VT_BOOL : VT_I4);
    if (isBool) v.boolVal = value ? VARIANT_TRUE : VARIANT_FALSE; else v.lVal = value;
    return p->SetValue(k, v);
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

bool ParseArgs(const wchar_t* text, SoundSettings& s) {
    int v[5]{};
    if (swscanf_s(text, L"%d %d %d %d %d", &v[0], &v[1], &v[2], &v[3], &v[4]) != 5) return false;
    s.mode = v[0]; s.gain = v[1]; s.hz = v[2]; s.cut = v[3]; s.protect = v[4] != 0;
    s = Clamped(s);
    return true;
}

// old: the file is from a version that had other settings.
SoundSettings ReadApo(bool* old = nullptr) {
    SoundSettings s;
    const std::wstring dir = BassConfigDir();
    std::string config, ours;
    if (dir.empty() || ReadAll(dir + L"\\config.txt", config) || config.find(kBegin) == std::string::npos || ReadAll(dir + L"\\" + kFile, ours)) return s;
    auto after = [&](const char* tag) { const size_t at = ours.find(tag); return at == std::string::npos ? std::wstring() : std::wstring(ours.begin() + (ptrdiff_t)(at + std::strlen(tag)), ours.end()); };
    if (ParseArgs(after("# Mode: ").c_str(), s)) return s;
    int gain = 0, hz = 80, profile = 0, protect = 0;                 // both older kinds of file
    if (swscanf_s(after("# Sound: ").c_str(), L"%d %d %d %d", &gain, &hz, &profile, &protect) == 4 && !profile && gain > 0) {
        s.mode = SOUND_BASS;
        s.gain = gain;
        s.hz = hz;
        s.protect = protect != 0;
    } else {
        s.mode = SOUND_STEPS;
    }
    s = Clamped(s);
    if (old) *old = true;
    return s;
}

int ApplyApo(const SoundSettings& in) {
    const SoundSettings s = Clamped(in);
    const std::wstring dir = BassConfigDir();
    if (dir.empty()) return BASS_NO_APO;
    const std::wstring config = dir + L"\\config.txt", ours = dir + L"\\" + kFile;
    const std::vector<BassFilter> filters = BassFilters(s);
    std::string text;
    DWORD err = ReadAll(config, text);
    if (err && err != ERROR_FILE_NOT_FOUND) return Result(err);       // never overwrite settings that couldn't be read
    text = PauseSample(WithoutBlock(text), !filters.empty());
    if (filters.empty()) {
        if ((err = WriteAll(config, text)) != 0) return Result(err);
        DeleteFileW(ours.c_str());
        return BASS_OK;
    }

    char line[160];
    std::string body = "# SerbiaWare bass boost. Managed by Rads: change it in the app, not here.\r\n# Mode: ";
    for (wchar_t c : BassArgs(s)) body += (char)c;
    sprintf_s(line, "\r\nPreamp: %.2f dB\r\n", BassPreamp(s));
    body += line;
    int i = 0;
    for (const BassFilter& f : filters) {
        sprintf_s(line, "Filter %d: ON %s Fc %.1f Hz Gain %.2f dB Q %.2f\r\n", ++i, f.shelf ? "LSC" : "PK", f.fc, f.gain, f.q);
        body += line;
    }
    if ((err = WriteAll(ours, body)) != 0) return Result(err);
    if (!text.empty() && text.back() != '\n') text += "\r\n";
    text += kBegin;
    text += "\r\n# Turn it off in Rads to remove these lines.\r\nInclude: SerbiaWare Bass.txt\r\n";
    text += kEnd;
    text += "\r\n";
    return Result(WriteAll(config, text));
}

} // namespace

std::vector<BassFilter> BassFilters(const SoundSettings& in) {
    const SoundSettings s = Clamped(in);
    std::vector<BassFilter> f;
    if (s.mode == SOUND_BASS && s.gain > 0) f.push_back({ true, s.hz * 1.2, (double)s.gain, 0.7 });
    if (s.mode == SOUND_STEPS) {
        f.push_back({ true, s.cut * 0.7, -12, 0.7 });   // rumble, wind and engines hide steps
        f.push_back({ false, 2600, 11, 0.7 });          // where steps are heard best
        f.push_back({ false, 5800, 6, 1.0 });           // the crack of a headshot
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

double BassPreamp(const SoundSettings& s) {
    if (!s.protect) return 0;
    const std::vector<BassFilter> f = BassFilters(s);
    double top = 0;
    for (double hz = 15; hz < 20000; hz *= 1.03) top = std::max(top, BassLevel(f, hz));
    return -top;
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

// Windows: measured with quiet bursts like steps and headshots, wind and gunfire.
StepsEffect StepsLevels(SoundPath path, const SoundSettings& in) {
    const SoundSettings s = Clamped(in);
    if (path == SoundPath::Apo) {
        const double steps = (SoundLevel(path, s, 1500) + SoundLevel(path, s, 2600) + SoundLevel(path, s, 4000)) / 3, mid = SoundLevel(path, s, 400);
        return { steps, steps, SoundLevel(path, s, 5000), mid, SoundLevel(path, s, 50) };
    }
    constexpr double hz[] = { 50, 80, 120, 150, 200, 300 }, left[] = { 17, 13.7, 8.6, 4.6, -1.8, -12.8 };
    int i = 0;
    while (i < 4 && s.cut > hz[i + 1]) ++i;
    return { 20, 20, 14, -3, left[i] + (left[i + 1] - left[i]) * (s.cut - hz[i]) / (hz[i + 1] - hz[i]) };
}

SoundOutput ReadSound() {
    SoundOutput o;
    o.apoInstalled = !BassConfigDir().empty();
    ComPtr<IMMDeviceEnumerator> all;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&all)))) return o;
    const ComPtr<IMMDevice> d = DefaultOutput(all.Get());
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
    const ComPtr<IPropertyStore> user = EffectSettings(d.Get(), STGM_READ);
    const bool off = fx.off || (user && GetInt(user.Get(), kFxDisabled, 0) != 0);
    if (fx.apo) {
        o.path = off ? SoundPath::EffectsOff : SoundPath::Apo;
        o.now = ReadApo();
    } else if (fx.windows && user) {
        o.path = off ? SoundPath::EffectsOff : SoundPath::Windows;
        const int bass = GetInt(user.Get(), kFxBassMode, 0), hz = std::clamp(GetInt(user.Get(), kFxBassHz, 80), 50, 300);
        if (bass == 2) {
            const int step = GetInt(user.Get(), kFxBassGain, 2);     // 6 dB is what Windows uses if there is no valid value
            o.now.mode = SOUND_BASS;
            o.now.gain = 3 * (step >= 1 && step <= 7 ? step : 2);
            o.now.hz = hz;
        } else if (GetInt(user.Get(), kFxLoudness, 0)) {
            o.now.mode = SOUND_STEPS;
            if (bass == 1) o.now.cut = hz;
        }
    } else {
        o.path = SoundPath::NotSupported;
    }
    return o;
}

int ApplySound(const SoundOutput& to, const SoundSettings& in) {
    if (to.path == SoundPath::Apo) return ApplyApo(in);
    if (to.path != SoundPath::Windows) return BASS_FAILED;
    const SoundSettings s = Clamped(in);
    ComPtr<IMMDeviceEnumerator> all;
    ComPtr<IMMDevice> d;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&all))) || FAILED(all->GetDevice(to.id.c_str(), &d))) return BASS_FAILED;
    const ComPtr<IPropertyStore> user = EffectSettings(d.Get(), STGM_READWRITE);
    if (!user) return BASS_FAILED;
    const int step = s.mode == SOUND_BASS ? std::clamp((s.gain + 1) / 3, 0, 7) : 0;
    const bool steps = s.mode == SOUND_STEPS;
    HRESULT hr = S_OK;
    auto put = [&](const PROPERTYKEY& k, int v, bool isBool = false) { if (SUCCEEDED(hr) && GetInt(user.Get(), k, -1) != v) hr = SetInt(user.Get(), k, v, isBool); };
    if (step) put(kFxBassGain, step);
    if (step || steps) put(kFxBassHz, steps ? s.cut : s.hz);
    if (steps) put(kFxRecover, 1);
    put(kFxBassMode, step ? 2 : steps ? 1 : 0);
    put(kFxLoudness, steps, true);
    if (SUCCEEDED(hr)) hr = user->Commit();
    return SUCCEEDED(hr) ? BASS_OK : BASS_FAILED;
}

void UpdateOldBass() {
    bool old = false;
    const SoundSettings s = ReadApo(&old);
    if (old) ApplyApo(s);

    // Bass and louder steps at once, which one version allowed: they cancel out, and steps are what matters.
    ComPtr<IMMDeviceEnumerator> all;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&all)))) return;
    const ComPtr<IMMDevice> d = DefaultOutput(all.Get());
    const ComPtr<IPropertyStore> user = EffectSettings(d.Get(), STGM_READ);
    if (!user || GetInt(user.Get(), kFxBassMode, 0) != 2 || !GetInt(user.Get(), kFxLoudness, 0)) return;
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
    return std::to_wstring(s.mode) + L" " + std::to_wstring(s.gain) + L" " + std::to_wstring(s.hz) + L" " + std::to_wstring(s.cut) + L" " + std::to_wstring((int)s.protect);
}

int BassApplyArgs(const std::wstring& args) {
    SoundSettings s;
    return ParseArgs(args.c_str(), s) ? ApplyApo(s) : 2;
}