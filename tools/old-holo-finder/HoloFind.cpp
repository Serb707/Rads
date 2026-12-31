#include "HoloFind.h"
#include <algorithm>
#include <array>
#include <cmath>

namespace {
constexpr int N = HoloFinder::kN;
constexpr int kReach = 16;                                    // how far from the middle the center may be (recoil, sway)
constexpr float kRadii[] = { 8.0f, 9.5f, 11.0f, 12.5f, 14.0f };
constexpr float kAspects[] = { 1.0f, 1.17f, 1.34f };          // round, and 16:10 / 4:3 stretched to 16:9
constexpr float kGap = 4.0f;                                  // how far beside the ring the background is looked at
#ifndef HOLO_LEAD
#define HOLO_LEAD 0.7f
#endif
constexpr float kLead = HOLO_LEAD;                            // frames
constexpr int kColors = 6;
constexpr int kCoarse = 16, kFine = 32;                       // points on the ring

struct Spot { int on, in, out; };                             // offsets into a plane
struct Template { float rx, ry; std::array<Spot, kCoarse> spots; };

const std::vector<Template>& Templates() {
    static const std::vector<Template> all = [] {
        std::vector<Template> v;
        for (float a : kAspects) for (float r : kRadii) {
            Template t{ r * a, r, {} };
            if (t.rx > 17) continue;
            for (int i = 0; i < kCoarse; ++i) {
                const float w = (i + 0.5f) * 6.2831853f / kCoarse, c = std::cos(w), s = std::sin(w);
                auto at = [&](float d) { return (int)std::lround(s * (t.ry + d)) * N + (int)std::lround(c * (t.rx + d)); };
                t.spots[(size_t)i] = { at(0), at(-kGap - 0.5f), at(kGap + 0.5f) };
            }
            v.push_back(t);
        }
        return v;
    }();
    return all;
}
}

const wchar_t* HoloColorName(int color) {
    static const wchar_t* const names[kColors] = { L"red", L"green", L"cyan", L"blue", L"yellow", L"pink" };
    return color >= 0 && color < kColors ? names[color] : L"";
}

int HoloFinder::CropSize(int screenHeight) { return std::clamp((int)std::lround(N * screenHeight / 720.0), 64, 480) & ~1; }

// Averages the picture down (or up) to kN x kN, so one set of ring sizes fits every resolution.
void HoloFinder::Shrink(const uint32_t* px, int size) {
    const float step = size / (float)N;
    for (int y = 0; y < N; ++y) for (int x = 0; x < N; ++x) {
        const float x0 = x * step, x1 = x0 + step, y0 = y * step, y1 = y0 + step;
        float r = 0, g = 0, b = 0, area = 0;
        for (int sy = (int)y0; sy < size && sy < y1; ++sy) {
            const float hy = std::min(y1, sy + 1.0f) - std::max(y0, (float)sy);
            for (int sx = (int)x0; sx < size && sx < x1; ++sx) {
                const float w = hy * (std::min(x1, sx + 1.0f) - std::max(x0, (float)sx));
                const uint32_t v = px[sy * size + sx];
                r += w * ((v >> 16) & 255); g += w * ((v >> 8) & 255); b += w * (v & 255); area += w;
            }
        }
        const size_t i = (size_t)(y * N + x);
        const float k = area > 0 ? 1 / area : 0;
        rgb_[i] = r * k; rgb_[N * N + i] = g * k; rgb_[2 * N * N + i] = b * k;
    }
}

// How much each pixel leans towards one color. wide_ is the same with every pixel's best neighbor, for the rough search.
void HoloFinder::Plane(int color) {
    const float *r = rgb_.data(), *g = r + N * N, *b = g + N * N;
    for (int i = 0; i < N * N; ++i) {
        float v = 0;
        switch (color) {
            case 0: v = r[i] - std::max(g[i], b[i]); break;
            case 1: v = g[i] - std::max(r[i], b[i]); break;
            case 2: v = std::min(g[i], b[i]) - r[i]; break;
            case 3: v = b[i] - std::max(r[i], g[i]); break;
            case 4: v = std::min(r[i], g[i]) - b[i]; break;
            default: v = std::min(r[i], b[i]) - g[i]; break;
        }
        plane_[(size_t)i] = v;
    }
    for (int y = 1; y < N - 1; ++y) for (int x = 1; x < N - 1; ++x) {
        float m = -255;
        for (int dy = -1; dy <= 1; ++dy) for (int dx = -1; dx <= 1; ++dx) m = std::max(m, plane_[(size_t)((y + dy) * N + x + dx)]);
        wide_[(size_t)(y * N + x)] = m;
    }
}

float HoloFinder::Sample(float x, float y) const {
    x = std::clamp(x, 0.0f, N - 1.01f); y = std::clamp(y, 0.0f, N - 1.01f);
    const int ix = (int)x, iy = (int)y;
    const float fx = x - ix, fy = y - iy;
    const float* p = &plane_[(size_t)(iy * N + ix)];
    return (p[0] * (1 - fx) + p[1] * fx) * (1 - fy) + (p[N] * (1 - fx) + p[N + 1] * fx) * fy;
}

// How much the ring stands out from what is just inside and outside it, and how much of the circle does.
float HoloFinder::Ring(float x, float y, float rx, float ry, float need, float& coverage) const {
    static const auto dir = [] {
        std::array<std::pair<float, float>, kFine> d;
        for (int i = 0; i < kFine; ++i) d[(size_t)i] = { std::cos(i * 6.2831853f / kFine), std::sin(i * 6.2831853f / kFine) };
        return d;
    }();
    int hits = 0;
    float sum = 0;
    for (const auto& [c, s] : dir) {
        const float on = Sample(x + c * rx, y + s * ry), in = Sample(x + c * (rx - kGap), y + s * (ry - kGap)), out = Sample(x + c * (rx + kGap), y + s * (ry + kGap));
        const float d = on - (in + out) / 2;
        if (on > 8 && d >= need && on > std::max(in, out) + need / 3) ++hits;
        sum += std::clamp(d, -40.0f, 120.0f);
    }
    coverage = hits / (float)kFine;
    return sum / kFine;
}

HoloHit HoloFinder::Search(int color, float need) {
    Plane(color);
    struct Rough { float score; int x, y; const Template* t; };
    std::array<Rough, 4> best{};
    for (const Template& t : Templates())
        for (int y = N / 2 - kReach; y <= N / 2 + kReach; y += 2) for (int x = N / 2 - kReach; x <= N / 2 + kReach; x += 2) {
            const int at = y * N + x;
            int hits = 0;
            float sum = 0;
            for (int i = 0; i < kCoarse; ++i) {
                const Spot& s = t.spots[(size_t)i];
                const float on = wide_[(size_t)(at + s.on)], d = on - (plane_[(size_t)(at + s.in)] + plane_[(size_t)(at + s.out)]) / 2;
                if (on > 8 && d >= need * 0.8f) ++hits;
                sum += std::clamp(d, -40.0f, 120.0f);
                if (i == 7 && hits < 4) break;
            }
            if (hits < 10) continue;
            const float score = sum / kCoarse * hits / kCoarse;
            // keep the best few places that are not next to each other
            int slot = -1;
            for (int k = 0; k < (int)best.size(); ++k)
                if (best[(size_t)k].t && std::abs(best[(size_t)k].x - x) <= 3 && std::abs(best[(size_t)k].y - y) <= 3) { slot = k; break; }
            if (slot < 0) slot = (int)(std::min_element(best.begin(), best.end(), [](const Rough& a, const Rough& b) { return a.score < b.score; }) - best.begin());
            if (score > best[(size_t)slot].score) best[(size_t)slot] = { score, x, y, &t };
        }

    HoloHit hit;
    for (const Rough& r : best) {
        if (!r.t) continue;
        float v[4] = { (float)r.x, (float)r.y, r.t->rx, r.t->ry }, cover = 0;
        float score = Ring(v[0], v[1], v[2], v[3], need, cover);
        for (float step : { 1.0f, 0.5f, 0.25f }) for (int round = 0; round < 4; ++round) {
            bool moved = false;
            for (int k = 0; k < 4; ++k) for (float s : { -step, step }) {
                float w[4] = { v[0], v[1], v[2], v[3] }, c = 0;
                w[k] += s;
                if (w[2] < 7 || w[3] < 7 || w[2] > 18.5f || w[3] > 15.5f || w[2] < w[3] * 0.88f || w[2] > w[3] * 1.5f) continue;
                const float q = Ring(w[0], w[1], w[2], w[3], need, c);
                if (q > score) { score = q; cover = c; std::copy(w, w + 4, v); moved = true; }
            }
            if (!moved) break;
        }
        if (cover < 0.72f || score < need || score <= hit.score) continue;
        hit = { true, v[0], v[1], v[2], v[3], color, score };
    }
    return hit;
}

// The ring of a moment ago, moved a little: its size and color are known, so half a ring is proof enough.
HoloHit HoloFinder::Near(const HoloHit& last, float need) const {
    HoloHit hit;
    for (float oy : { 0.0f, -4.0f, 4.0f }) for (float ox : { 0.0f, -4.0f, 4.0f }) {
        float x = last.x + ox, y = last.y + oy, cover = 0;
        float score = Ring(x, y, last.rx, last.ry, need, cover);
        for (float step : { 2.0f, 1.0f, 0.5f, 0.25f }) for (int round = 0; round < 3; ++round) {
            bool moved = false;
            for (int k = 0; k < 4; ++k) {
                const float nx = x + (k == 0 ? step : k == 1 ? -step : 0), ny = y + (k == 2 ? step : k == 3 ? -step : 0);
                float c = 0;
                const float q = Ring(nx, ny, last.rx, last.ry, need, c);
                if (q > score) { score = q; cover = c; x = nx; y = ny; moved = true; }
            }
            if (!moved) break;
        }
        if (cover >= 0.5f && score >= need * 0.8f && score > hit.score && std::hypot(x - last.x, y - last.y) < 9) hit = { true, x, y, last.rx, last.ry, last.color, score };
    }
    return hit;
}

HoloHit HoloFinder::Find(const uint32_t* px, int size, int sensitivity, const HoloHit* last, bool* weak) {
    if (weak) *weak = false;
    if (last) color_ = last->color;    Shrink(px, size);
    const float need = 60.0f - 0.44f * std::clamp(sensitivity, 0, 100);    // 60 strict .. 16 faint
    HoloHit hit;
    if (color_ >= 0) hit = Search(color_, need);
    if (!hit.found && last) {                              // plane_ still holds this color
        const float to = N / (float)size;
        HoloHit was = *last;
        was.x = was.x * to - 0.5f; was.y = was.y * to - 0.5f; was.rx *= to; was.ry *= to;
        hit = Near(was, need * 0.4f);
        if (hit.found && weak) *weak = true;
    }    if (!hit.found) {
        for (int c = 0; c < kColors; ++c) {
            if (c == color_) continue;
            const HoloHit h = Search(c, need);
            if (h.found && h.score > hit.score) hit = h;
        }
    }
    if (!hit.found) return hit;
    color_ = hit.color;
    const float k = size / (float)N;
    hit.x = (hit.x + 0.5f) * k; hit.y = (hit.y + 0.5f) * k; hit.rx *= k; hit.ry *= k;
    return hit;
}

const HoloHit* HoloTracker::Step(HoloFinder& finder, const uint32_t* px, int size, int sensitivity, double now) {
    bool weak = false;
    const bool sure = seen_ >= 2;
    const HoloHit h = finder.Find(px, size, sensitivity, sure && now - strong_ < 3000 ? &at_ : nullptr, &weak);
    if (!h.found) {
        if (!sure || now - last_ > 60) { Lose(); return nullptr; }
        vx_ = vy_ = 0;                                     // a flash hides it: wait where it was
        return &draw_;
    }
    const float jump = seen_ ? std::hypot(h.x - at_.x, h.y - at_.y) : 0;
    if (!seen_ || now - last_ > 60 || jump > size * 0.2f) {     // the first sight of it; one lucky match is not enough
        at_ = h; seen_ = 1; vx_ = vy_ = 0; last_ = strong_ = now;
        return nullptr;
    }
    const double dt = std::clamp(now - last_, 1.0, 50.0);
    frame_ += (std::min(dt, 25.0) - frame_) * 0.1;
    const float k = (float)(frame_ / dt);
    vx_ = (h.x - at_.x) * k; vy_ = (h.y - at_.y) * k;
    const float speed = std::hypot(vx_, vy_), keep = jump < size * 0.008f ? 0.6f : 0.0f;     // steady while the sight is steady
    at_.x = at_.x * keep + h.x * (1 - keep); at_.y = at_.y * keep + h.y * (1 - keep);
    at_.rx = at_.rx * 0.8f + h.rx * 0.2f; at_.ry = at_.ry * 0.8f + h.ry * 0.2f;
    at_.color = h.color; at_.score = h.score; at_.found = true;
    last_ = now;
    if (!weak) strong_ = now;
    ++seen_;
    draw_ = at_;
    grow_ = 0;
    if (keep == 0) {                                       // the screen shows our picture a moment later: aim ahead a little
        const float most = at_.rx * 0.5f;
        draw_.x += std::clamp(vx_ * kLead, -most, most); draw_.y += std::clamp(vy_ * kLead, -most, most);
        grow_ = std::min(speed * 0.8f, at_.rx * 0.35f);
    }
    return &draw_;
}