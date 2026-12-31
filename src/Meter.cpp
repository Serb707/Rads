#define NOMINMAX
#include "Meter.h"
#include <cmath>
#include <cstring>
#include <random>

namespace gp = Gdiplus;

namespace {
gp::Color Fade(int r, int g, int b, float a) { return gp::Color((BYTE)std::lround(255 * std::clamp(a, 0.0f, 1.0f)), (BYTE)r, (BYTE)g, (BYTE)b); }

void Round(gp::GraphicsPath& p, float x, float y, float w, float h, float rad) {
    const float d = 2 * rad;
    p.AddArc(x, y, d, d, 180, 90);
    p.AddArc(x + w - d, y, d, d, 270, 90);
    p.AddArc(x + w - d, y + h - d, d, d, 0, 90);
    p.AddArc(x, y + h - d, d, d, 90, 90);
    p.CloseFigure();
}

// A soft round glow.
void Glow(gp::Graphics& gr, float x, float y, float r, const gp::Color& c) {
    gp::GraphicsPath p;
    p.AddEllipse(x - r, y - r, 2 * r, 2 * r);
    gp::PathGradientBrush b(&p);
    b.SetCenterColor(c);
    const gp::Color none(0, c.GetR(), c.GetG(), c.GetB());
    int n = 1;
    b.SetSurroundColors(&none, &n);
    gr.FillPath(&b, &p);
}

// Seven-segment digits like on the screen of a real one, right-aligned at x.
void Digits(gp::Graphics& gr, const char* text, float x, float y, float h, const gp::Color& on, const gp::Color& off) {
    static const int segs[10] = { 0b1110111, 0b0100100, 0b1011101, 0b1101101, 0b0101110, 0b1101011, 0b1111011, 0b0100101, 0b1111111, 0b1101111 };
    const float w = h * 0.52f, t = h * 0.13f, step = w + h * 0.20f;
    gp::SolidBrush lit(on), dim(off);
    for (int i = (int)std::strlen(text) - 1; i >= 0; --i) {
        if (text[i] == '.') { gr.FillRectangle(&lit, x + h * 0.035f, y + h - t, t, t); continue; }
        x -= step;
        const int m = segs[(text[i] - '0') % 10];
        const float half = (h - 3 * t) / 2, x0 = x + h * 0.20f;
        // top, upper left, upper right, middle, lower left, lower right, bottom
        const gp::RectF s[7] = { { x0 + t, y, w - 2 * t, t }, { x0, y + t, t, half }, { x0 + w - t, y + t, t, half }, { x0 + t, y + t + half, w - 2 * t, t },
                                 { x0, y + 2 * t + half, t, half }, { x0 + w - t, y + 2 * t + half, t, half }, { x0 + t, y + h - t, w - 2 * t, t } };
        static const int bit[7] = { 0, 1, 2, 3, 4, 5, 6 };
        for (int k = 0; k < 7; ++k) gr.FillRectangle(m >> bit[k] & 1 ? &lit : &dim, s[k]);
    }
}
}

void DrawMeter(gp::Graphics& gr, float cx, float cy, float r, const MeterLook& look) {
    const float a = look.alpha;
    const bool detail = r >= 15, digits = r >= 28;
    const float hw = (detail ? 0.60f : 0.68f) * r, top = cy - 0.98f * r, tall = 1.96f * r;
    {   // the black case, with a lighter edge so it stands out on dark backgrounds
        gp::GraphicsPath body;
        Round(body, cx - hw, top, 2 * hw, tall, 0.20f * r);
        gp::LinearGradientBrush b(gp::PointF(cx - hw, top), gp::PointF(cx + hw * 0.6f, top + tall), Fade(66, 68, 76, a), Fade(17, 17, 20, a));
        gr.FillPath(&b, &body);
        gp::Pen edge(Fade(122, 125, 136, a), std::max(1.0f, 0.028f * r));
        gr.DrawPath(&edge, &body);
        if (detail) {
            gp::Pen seam(Fade(120, 122, 130, 0.55f * a), std::max(1.0f, 0.02f * r));
            gr.DrawLine(&seam, cx - hw * 0.86f, cy + 0.86f * r, cx + hw * 0.86f, cy + 0.86f * r);
            for (int side = -1; side <= 1; side += 2) for (int i = 0; i < 4; ++i)           // the grips
                gr.DrawLine(&seam, cx + side * hw * 0.99f, cy + (0.34f + 0.09f * i) * r, cx + side * hw * 0.91f, cy + (0.37f + 0.09f * i) * r);
        }
    }
    {   // the screen
        const float fx = (detail ? 0.48f : 0.52f) * r, fy = cy - (detail ? 0.82f : 0.80f) * r, fh = 0.66f * r, in = (detail ? 0.085f : 0.12f) * r;
        gp::GraphicsPath frame, glass;
        Round(frame, cx - fx, fy, 2 * fx, fh, 0.08f * r);
        gp::LinearGradientBrush y(gp::PointF(cx, fy - 1), gp::PointF(cx, fy + fh + 1), Fade(255, 216, 20, a), Fade(238, 172, 0, a));
        gr.FillPath(&y, &frame);
        Round(glass, cx - fx + in, fy + in, 2 * (fx - in), fh - 2 * in, 0.03f * r);
        const float lit = std::max({ look.blades[0], look.blades[1], look.blades[2] });
        gp::LinearGradientBrush g(gp::PointF(cx, fy + in - 1), gp::PointF(cx, fy + fh - in + 1), Fade(178 + (int)(40 * lit), 196 + (int)(44 * lit), 140 + (int)(10 * lit), a), Fade(128 + (int)(40 * lit), 148 + (int)(44 * lit), 98, a));
        gr.FillPath(&g, &glass);
        gp::Pen edge(Fade(24, 26, 20, a), std::max(1.0f, 0.03f * r));
        if (detail) gr.DrawPath(&edge, &glass);
        if (digits) Digits(gr, look.reading, cx + fx - in - 0.06f * r, fy + fh / 2 - 0.155f * r, 0.31f * r, Fade(26, 32, 20, a), Fade(26, 32, 20, 0.07f * a));
    }
    if (detail) for (int i = 0; i < 3; ++i) {
        const float x = cx + (i - 1) * 0.25f * r, y = cy - 0.02f * r, k = std::clamp(look.lights[i], 0.0f, 1.0f), d = 0.042f * r;
        if (k > 0.6f) Glow(gr, x, y, 0.17f * r, Fade(255, 232, 70, (k - 0.6f) * 2.1f * a));
        gp::SolidBrush b(Fade(110 + (int)(145 * k), 88 + (int)(144 * k), (int)(80 * k), a));
        gr.FillEllipse(&b, x - d, y - d, 2 * d, 2 * d);
    }
    {   // the radiation symbol
        const float x = cx, y = cy + (detail ? 0.45f : 0.40f) * r, out = (detail ? 0.40f : 0.50f) * r, in = (detail ? 0.155f : 0.17f) * r, dot = (detail ? 0.095f : 0.10f) * r;
        const float all = (look.blades[0] + look.blades[1] + look.blades[2]) / 3;
        if (all > 0.02f) Glow(gr, x, y, out * 1.75f, Fade(255, 214, 0, 0.55f * all * a));
        gp::Pen rim(Fade(196, 198, 204, a), std::max(1.0f, 0.02f * r));
        for (int i = 0; i < 3; ++i) {
            const float from = -90.0f + 120 * i - 30, k = std::clamp(look.blades[i], 0.0f, 1.0f);
            gp::GraphicsPath p;
            p.AddArc(x - out, y - out, 2 * out, 2 * out, from, 60);
            p.AddArc(x - in, y - in, 2 * in, 2 * in, from + 60, -60);
            p.CloseFigure();
            gp::SolidBrush b(Fade(246 + (int)(9 * k), 194 + (int)(50 * k), (int)(130 * k), a));
            gr.FillPath(&b, &p);
            if (digits) gr.DrawPath(&rim, &p);
        }
        gp::SolidBrush b(Fade(246, 194, 0, a));
        gr.FillEllipse(&b, x - dot, y - dot, 2 * dot, 2 * dot);
        if (digits) gr.DrawEllipse(&rim, x - dot, y - dot, 2 * dot, 2 * dot);
    }
}

double Geiger::Level(double ms) {
    const double up = std::clamp(ms / 1750, 0.0, 1.0), down = std::clamp((ms - 1950) / 700, 0.0, 1.0);
    return up * up * (3 - 2 * up) * (1 - down * down);
}

const Geiger& GeigerTrack() {
    static const Geiger track = [] {
        Geiger g;
        std::mt19937 rnd(1986);
        std::uniform_real_distribution<double> u(0.0, 1.0);
        // Decays come at random, so the gaps are random too: the higher the level, the shorter on average.
        for (double t = 60; t < Geiger::kMs - 60;) {
            g.clicks.push_back(t);
            const double perSecond = 5 + 62 * Geiger::Level(t);
            t += std::max(3.0, -std::log(1 - u(rnd)) * 1000 / perSecond);
        }
        constexpr int rate = 44100;
        std::vector<double> s((size_t)(rate * Geiger::kMs / 1000));
        for (double at : g.clicks) {
            const double loud = 0.55 + 0.45 * u(rnd), tone = 1500 + 1700 * u(rnd), phase = u(rnd) * 6.28;
            const size_t start = (size_t)(at * rate / 1000);
            for (size_t i = 0; i < rate / 40 && start + i < s.size(); ++i) {
                const double t = (double)i / rate;
                s[start + i] += loud * ((u(rnd) * 2 - 1) * std::exp(-t / 0.0007) + 0.6 * std::sin(6.2832 * tone * t + phase) * std::exp(-t / 0.0016) + 0.35 * std::sin(6.2832 * 240 * t) * std::exp(-t / 0.004));
            }
        }
        const uint32_t bytes = (uint32_t)s.size() * 2;
        struct Header { char riff[4]; uint32_t size; char wave[8]; uint32_t fmt; uint16_t pcm, channels; uint32_t rate, perSecond; uint16_t block, bits; char data[4]; uint32_t bytes; };
        const Header h{ { 'R', 'I', 'F', 'F' }, 36 + bytes, { 'W', 'A', 'V', 'E', 'f', 'm', 't', ' ' }, 16, 1, 1, rate, rate * 2, 2, 16, { 'd', 'a', 't', 'a' }, bytes };
        static_assert(sizeof(Header) == 44);
        g.wav.resize(44 + bytes);
        std::memcpy(g.wav.data(), &h, 44);
        for (size_t i = 0; i < s.size(); ++i) {
            const int16_t v = (int16_t)std::lround(std::tanh(s[i] * 1.1) * 0.42 * 32767);       // not too loud in a headset
            std::memcpy(&g.wav[44 + 2 * i], &v, 2);
        }
        return g;
    }();
    return track;
}