#pragma once
// Color themes. Each one is a background, a text color and two accents; every other color in the
// window is mixed from those, so a new theme is one line in kThemes. Include after gdiplus.h.
#include <algorithm>
#include <cmath>
#include <iterator>
#include <string>

struct Theme {
    const wchar_t *id, *name;
    unsigned bg, text, a, b;
    bool light = false;
};

inline const Theme kThemes[] = {
    { L"rads",    L"Rads",    0x0C0D0B, 0xF4F5EE, 0xFFDD00, 0xFFDD00 },            // the meter: black case, yellow screen
    { L"reactor", L"Reactor", 0x080D16, 0xEAF3FB, 0x19D3FF, 0x19D3FF },            // the blue light in a reactor pool
    { L"hazmat",  L"Hazmat",  0xEFEEE8, 0x17181A, 0xFF5A1F, 0xFF5A1F, true },      // white suit, orange tape
};
constexpr int kThemeCount = (int)std::size(kThemes);

inline int FindTheme(const std::wstring& id) {
    for (int i = 0; i < kThemeCount; ++i) if (id == kThemes[i].id) return i;
    return 0;                                     // also for the names of themes that older versions had
}

struct Palette {
    using C = Gdiplus::Color;
    C bg, side, card, cardLine, item, itemHot, over, sel, track, toggle, tick, tip;
    C text, soft, muted, faint, accentA, accentB, accentText, onAccent, on, warn, danger;

    static C Rgb(unsigned v) { return C(255, (BYTE)(v >> 16), (BYTE)(v >> 8), (BYTE)v); }
    static C Mix(const C& a, const C& b, float t) {
        auto m = [t](BYTE x, BYTE y) { return (BYTE)std::lround(x + (y - x) * t); };
        return C(255, m(a.GetR(), b.GetR()), m(a.GetG(), b.GetG()), m(a.GetB(), b.GetB()));
    }
    static float Luminance(const C& c) {
        auto f = [](BYTE v) { const float s = v / 255.0f; return s <= 0.04045f ? s / 12.92f : std::pow((s + 0.055f) / 1.055f, 2.4f); };
        return 0.2126f * f(c.GetR()) + 0.7152f * f(c.GetG()) + 0.0722f * f(c.GetB());
    }
    static float Contrast(const C& a, const C& b) {
        const float x = Luminance(a), y = Luminance(b);
        return (std::max(x, y) + 0.05f) / (std::min(x, y) + 0.05f);
    }
    // `c` moved towards `to` just far enough to be readable on `back`.
    static C Readable(const C& c, const C& to, const C& back, float ratio) {
        for (int i = 0; i < 20; ++i) {
            const C r = Mix(c, to, i * 0.05f);
            if (Contrast(r, back) >= ratio) return r;
        }
        return to;
    }

    static Palette From(const Theme& t) {
        Palette p;
        p.bg = Rgb(t.bg);
        p.text = Rgb(t.text);
        p.accentA = Rgb(t.a);
        p.accentB = Rgb(t.b);
        // Cards stand out by their tone. Only the light theme also gives them a thin line (cardLine).
        const C tint = Mix(p.text, p.accentA, 0.12f), white(255, 255, 255, 255);
        const float k = t.light ? 0.8f : 1.0f;
        p.side = t.light ? Mix(p.bg, white, 0.45f) : Mix(p.bg, tint, 0.03f);
        p.card = t.light ? Mix(p.bg, white, 0.80f) : Mix(p.bg, tint, 0.068f);
        p.cardLine = t.light ? Mix(p.bg, p.text, 0.11f) : Mix(p.card, tint, 0.075f);
        p.itemHot = Mix(p.card, tint, 0.045f * k);
        p.item = Mix(p.card, tint, 0.065f * k);
        p.over = Mix(p.card, tint, 0.125f * k);
        p.track = Mix(p.card, tint, 0.16f);
        p.toggle = Mix(p.card, tint, 0.10f);
        p.tick = Readable(Mix(p.card, p.text, 0.34f), p.text, p.over, 3.0f);     // outline of a switch that is off, and of colors
        p.sel = Mix(p.item, p.accentA, t.light ? 0.13f : 0.15f);
        p.tip = Mix(p.card, p.text, t.light ? 0.0f : 0.14f);
        p.soft = Mix(p.bg, p.text, 0.88f);
        p.muted = Readable(Mix(p.bg, p.text, 0.64f), p.text, p.over, 5.2f);
        p.faint = Readable(Mix(p.bg, p.text, 0.50f), p.text, p.over, 4.5f);
        p.accentText = Readable(p.accentA, p.text, p.item, 4.5f);
        // White or near black on the accents, whichever is readable across the whole gradient.
        const C ink(255, 12, 13, 18);
        auto worst = [&](const C& c) { return std::min({ Contrast(c, p.accentA), Contrast(c, p.accentB), Contrast(c, Mix(p.accentA, p.accentB, 0.5f)) }); };
        p.onAccent = worst(white) >= worst(ink) * 0.62f ? white : ink;
        p.on = t.light ? Rgb(0x0B7A52) : Rgb(0x4ADE6A);
        p.warn = t.light ? Rgb(0x9A4A06) : Rgb(0xFBBF24);
        p.danger = t.light ? Rgb(0xC01F1F) : Rgb(0xF87171);
        return p;
    }
};
