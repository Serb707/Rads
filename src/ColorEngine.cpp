#define NOMINMAX
#include "ColorEngine.h"
#include <windows.h>
#include <magnification.h>
#include <algorithm>
#include <cmath>
#include <cstring>

#pragma comment(lib, "Magnification.lib")

namespace {

constexpr double kPi = 3.14159265358979323846;

void LinearRamp(unsigned short r[3][256]) {
    for (int c = 0; c < 3; ++c)
        for (int i = 0; i < 256; ++i) r[c][i] = (unsigned short)(i * 257);
}

void BuildRamp(const ColorSettings& s, unsigned short ramp[3][256]) {
    double gain[3] = { s.red / 100.0, s.green / 100.0, s.blue / 100.0 };
    const double t = s.temperature;
    if (t < 0) { gain[1] *= 1.0 + t * 0.0018; gain[2] *= 1.0 + t * 0.0055; }   // warm: cut blue (and a bit of green)
    else       { gain[0] *= 1.0 - t * 0.0045; gain[1] *= 1.0 - t * 0.0018; }   // cool: cut red

    const double g  = s.gamma / 100.0;
    const double c  = 1.0 + s.contrast / 100.0;
    const double b  = s.brightness / 100.0 * 0.5;
    const double sh = s.shadows / 100.0 * 1.5;

    double prev[3] = { 0, 0, 0 };
    for (int i = 0; i < 256; ++i) {
        double x = i / 255.0;
        x += sh * x * std::pow(1.0 - x, 3.0);       // shadow lift, monotonic for sh <= 1.5
        x = std::pow(x, 1.0 / g);                    // gamma
        x = (x - 0.5) * c + 0.5 + b;                 // contrast around mid grey, then brightness
        for (int ch = 0; ch < 3; ++ch) {
            double v = std::clamp(x * gain[ch], 0.0, 1.0);
            v = std::max(v, prev[ch]);               // keep the ramp non-decreasing
            prev[ch] = v;
            ramp[ch][i] = (unsigned short)std::lround(v * 65535.0);
        }
    }
}

bool SetRamp(const std::wstring& device, unsigned short ramp[3][256]) {
    HDC dc = CreateDCW(L"DISPLAY", device.c_str(), nullptr, nullptr);
    if (!dc) return false;
    BOOL ok = SetDeviceGammaRamp(dc, ramp);
    DeleteDC(dc);
    return ok != FALSE;
}

bool GetRamp(const std::wstring& device, unsigned short ramp[3][256]) {
    HDC dc = CreateDCW(L"DISPLAY", device.c_str(), nullptr, nullptr);
    if (!dc) return false;
    BOOL ok = GetDeviceGammaRamp(dc, ramp);
    DeleteDC(dc);
    return ok != FALSE;
}

// 3x3 matrices in column-vector form: out = A * in.
struct M3 { double m[3][3]; };

M3 Mul(const M3& a, const M3& b) {
    M3 r{};
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            for (int k = 0; k < 3; ++k) r.m[i][j] += a.m[i][k] * b.m[k][j];
    return r;
}

M3 SaturationMatrix(double s) {
    const double lr = 0.2126, lg = 0.7152, lb = 0.0722;   // Rec.709 luma
    M3 r{};
    const double l[3] = { lr, lg, lb };
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) r.m[i][j] = (1.0 - s) * l[j] + (i == j ? s : 0.0);
    return r;
}

M3 HueMatrix(double deg) {
    const double a = deg * kPi / 180.0, c = std::cos(a), s = std::sin(a);
    return M3{ {
        { 0.213 + c * 0.787 - s * 0.213, 0.715 - c * 0.715 - s * 0.715, 0.072 - c * 0.072 + s * 0.928 },
        { 0.213 - c * 0.213 + s * 0.143, 0.715 + c * 0.285 + s * 0.140, 0.072 - c * 0.072 - s * 0.283 },
        { 0.213 - c * 0.213 - s * 0.787, 0.715 - c * 0.715 + s * 0.715, 0.072 + c * 0.928 + s * 0.072 },
    } };
}

// How much a color leans towards the reticle's color pushes each channel all the way down or up, whichever the new color
// needs. Grays don't lean at all and stay as they are; the reticle and its glow lean the most and end up in the new color.
M3 HoloMatrix(int color, int target, int strength) {
    static const double push[8][3] = { { -1, -1, -1 }, { 1, 1, 1 }, { 1, -1, 1 }, { 1, 1, -1 }, { 1, -1, -1 }, { -1, -1, 1 }, { -1, 1, 1 }, { -1, 1, -1 } };
    const double* to = push[std::clamp(target, 0, 7)];
    static const double colors[4][3] = { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 1, 1 }, { 0.2, 0.65, 1 } };
    const double* h = colors[std::clamp(color, 0, 3)];
    const double mean = (h[0] + h[1] + h[2]) / 3, k = 4.0 * std::clamp(strength, 0, 100) / 100;
    double w[3], reach = 0;
    for (int i = 0; i < 3; ++i) { w[i] = h[i] - mean; reach += w[i] * h[i]; }
    M3 r{};
    for (int i = 0; i < 3; ++i) for (int j = 0; j < 3; ++j) r.m[i][j] = (i == j ? 1.0 : 0.0) + to[i] * k * w[j] / reach;
    return r;
}

} // namespace

void ColorEngine::Init(bool assumeDefaults) {
    hw_.Init(assumeDefaults);
    assumeLinear_ = assumeDefaults;
    RefreshMonitors();
    assumeLinear_ = false;
}

void ColorEngine::RefreshMonitors() {
    std::vector<Mon> fresh;
    DISPLAY_DEVICEW dd{};
    dd.cb = sizeof(dd);
    for (DWORD i = 0; EnumDisplayDevicesW(nullptr, i, &dd, 0); ++i, dd.cb = sizeof(dd)) {
        if (!(dd.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP)) continue;
        Mon m;
        m.device = dd.DeviceName;
        DISPLAY_DEVICEW md{};
        md.cb = sizeof(md);
        m.friendly = EnumDisplayDevicesW(dd.DeviceName, 0, &md, 0) ? md.DeviceString : dd.DeviceString;

        // Keep the original ramp we captured earlier; never re-capture one we modified.
        auto old = std::find_if(mons_.begin(), mons_.end(), [&](const Mon& o) { return o.device == m.device; });
        if (old != mons_.end()) {
            std::memcpy(m.orig, old->orig, sizeof(m.orig));
        } else if (assumeLinear_ || !GetRamp(m.device, m.orig)) {
            LinearRamp(m.orig);
        }
        std::memcpy(m.desired, m.orig, sizeof(m.desired));
        fresh.push_back(std::move(m));
    }
    mons_ = std::move(fresh);
}

std::vector<std::pair<std::wstring, std::wstring>> ColorEngine::Monitors() const {
    std::vector<std::pair<std::wstring, std::wstring>> out;
    for (const auto& m : mons_) out.emplace_back(m.device, m.friendly);
    return out;
}

ColorEngine::Result ColorEngine::Apply(const ColorSettings& s, const std::wstring& monitor) {
    Result r;
    bool known = false;
    for (const auto& m : mons_)
        if (_wcsicmp(m.device.c_str(), monitor.c_str()) == 0) known = true;

    const bool neutralTone = IsToneNeutral(s);
    for (auto& m : mons_) {
        const bool on = !known || _wcsicmp(m.device.c_str(), monitor.c_str()) == 0;
        if (on && !neutralTone) { BuildRamp(s, m.desired); m.custom = true; }
        else                    { std::memcpy(m.desired, m.orig, sizeof(m.desired)); m.custom = false; }
        if (!SetRamp(m.device, m.desired) && m.custom) r.gammaOk = false;
    }

    const double residual = hw_.Apply(s.vibrance, known ? monitor : std::wstring());
    r.filterOk = SetFilter(s.saturation / 100.0 * residual, s.hue);
    return r;
}

bool ColorEngine::SetHolo(int color, int target, int strength) {
    if (color < 0 || strength <= 0) color = -1, target = 0, strength = 0;
    if (color == holo_ && target == holoTarget_ && strength == holoStrength_) return true;
    holo_ = color;
    holoTarget_ = target;
    holoStrength_ = strength;
    if (SetFilter(sat_, hue_)) return true;
    holo_ = -1;                                 // try again on the next call
    holoTarget_ = 0;
    holoStrength_ = 0;
    return false;
}

void ColorEngine::FilterMatrix(float (&m)[3][3]) const {
    const M3 a = Mul(HueMatrix(hue_), SaturationMatrix(sat_));
    for (int i = 0; i < 3; ++i) for (int j = 0; j < 3; ++j) m[i][j] = magInit_ ? (float)a.m[i][j] : (i == j ? 1.0f : 0.0f);
}

bool ColorEngine::SetFilter(double sat, int hueDeg) {
    sat_ = sat;
    hue_ = hueDeg;
    const bool identity = std::fabs(sat - 1.0) < 0.001 && hueDeg == 0 && holo_ < 0;
    if (identity) {
        // Turn the full-screen filter off completely so it costs nothing.
        if (magInit_) {
            MAGCOLOREFFECT id{};
            for (int i = 0; i < 5; ++i) id.transform[i][i] = 1.0f;
            MagSetFullscreenColorEffect(&id);
            MagUninitialize();
            magInit_ = false;
        }
        return true;
    }
    if (!magInit_) {
        magInit_ = MagInitialize() != FALSE;
        if (!magInit_) return false;
    }
    M3 a = Mul(HueMatrix(hueDeg), SaturationMatrix(sat));
    if (holo_ >= 0) a = Mul(a, HoloMatrix(holo_, holoTarget_, holoStrength_));       // first, on the game's own colors
    MAGCOLOREFFECT e{};
    // MAGCOLOREFFECT is row-vector form ([r g b a 1] * M), so transpose.
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) e.transform[i][j] = (float)a.m[j][i];
    e.transform[3][3] = 1.0f;
    e.transform[4][4] = 1.0f;
    return MagSetFullscreenColorEffect(&e) != FALSE;
}

void ColorEngine::Restore() {
    for (auto& m : mons_) {
        std::memcpy(m.desired, m.orig, sizeof(m.desired));
        m.custom = false;
        SetRamp(m.device, m.desired);
    }
    hw_.Restore();
    SetFilter(1.0, 0);
}

void ColorEngine::Reassert() {
    unsigned short cur[3][256];
    for (auto& m : mons_) {
        if (!m.custom) continue;
        if (!GetRamp(m.device, cur) || std::memcmp(cur, m.desired, sizeof(cur)) != 0)
            SetRamp(m.device, m.desired);
    }
}

void ColorEngine::Invalidate() { hw_.Invalidate(); }

void ColorEngine::ResetToLinear() {
    for (auto& m : mons_) LinearRamp(m.orig);
    Restore();
}

void ColorEngine::Detach() {
    holo_ = -1;
    SetFilter(1.0, 0);      // the Windows color filter cannot outlive the process
    hw_.Shutdown(false);    // release the driver libraries but keep the vibrance level
    mons_.clear();          // gamma ramps stay as they are
}

void ColorEngine::Shutdown() {
    holo_ = -1;
    Restore();
    hw_.Shutdown();
}
