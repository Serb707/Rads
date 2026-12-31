// Trains the tiny CNN that spots Rust's green holosight reticle and writes src/HoloModel.h.
// The training images are synthetic: random game-like backgrounds (grass, dirt, sky, grey, sand,
// rectangles, foliage speckles) with and without a glowing green ring-and-dot reticle in the middle.
// Build and run (from the project root, in a Visual Studio developer prompt):
//   cl /nologo /O2 /EHsc tools\train-holo.cpp /Fe:build\train-holo.exe
//   build\train-holo.exe
#define _CRT_SECURE_NO_WARNINGS
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

namespace {

struct Rng {
    uint32_t s;
    explicit Rng(uint32_t seed) : s(seed ? seed : 1) {}
    uint32_t u() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; }
    float f() { return (u() & 0xFFFFFF) / 16777216.0f; }
    float range(float a, float b) { return a + (b - a) * f(); }
    int irange(int a, int b) { return a + (int)(u() % (uint32_t)(b - a + 1)); }
};

constexpr int IN = 48, C1 = 4, C2 = 8, C3 = 12, FCH = 16;
constexpr int S0 = IN, S1 = IN / 2, S2 = IN / 4, S3 = IN / 8;      // 48, 24, 12, 6
constexpr int P1 = C1 * S1 * S1, P2 = C2 * S2 * S2, P3 = C3 * S3 * S3;
constexpr int N = IN * IN;

// ------------------------------------------------------------------ images ----

using Img = std::vector<float>;    // 3 * IN * IN, 0..255, planar RGB

void Background(Rng& r, Img& img) {
    float base[3];
    const int mode = r.irange(0, 4);
    if (mode == 0)      { base[0] = r.range(15, 70);  base[1] = r.range(70, 160);  base[2] = r.range(15, 60); }   // grass
    else if (mode == 1) { base[0] = r.range(70, 150); base[1] = r.range(50, 110);  base[2] = r.range(25, 80); }   // dirt
    else if (mode == 2) { base[0] = r.range(60, 140); base[1] = r.range(100, 180); base[2] = r.range(150, 240); } // sky
    else if (mode == 3) { float g = r.range(25, 160); base[0] = base[1] = base[2] = g; }                          // grey
    else                { base[0] = r.range(120, 235); base[1] = r.range(100, 210); base[2] = r.range(50, 150); } // sand / bright

    float grid[6][6][3];
    for (int gy = 0; gy < 6; ++gy) for (int gx = 0; gx < 6; ++gx) for (int c = 0; c < 3; ++c)
        grid[gy][gx][c] = base[c] + r.range(-55, 55);
    const float ax = r.range(-70, 70), ay = r.range(-70, 70);
    for (int y = 0; y < IN; ++y) for (int x = 0; x < IN; ++x) {
        const float fx = x / (float)(IN - 1) * 5, fy = y / (float)(IN - 1) * 5;
        const int ix = std::min(4, (int)fx), iy = std::min(4, (int)fy);
        const float tx = fx - ix, ty = fy - iy;
        for (int c = 0; c < 3; ++c) {
            const float v = (grid[iy][ix][c] * (1 - tx) + grid[iy][ix + 1][c] * tx) * (1 - ty) +
                            (grid[iy + 1][ix][c] * (1 - tx) + grid[iy + 1][ix + 1][c] * tx) * ty;
            img[(c * IN + y) * IN + x] = v + ax * (x / (float)IN - 0.5f) + ay * (y / (float)IN - 0.5f);
        }
    }

    // blocks and shapes (walls, rocks, buildings)
    const int shapes = r.irange(1, 6);
    for (int k = 0; k < shapes; ++k) {
        const int x0 = r.irange(-6, IN - 2), y0 = r.irange(-6, IN - 2);
        const int w = r.irange(3, 26), h = r.irange(3, 26);
        float col[3];
        if (r.f() < 0.45f) { col[0] = r.range(20, 90); col[1] = r.range(90, 220); col[2] = r.range(20, 80); }   // greenish
        else for (int c = 0; c < 3; ++c) col[c] = r.range(20, 230);
        const float a = r.range(0.25f, 0.9f);
        for (int y = std::max(0, y0); y < std::min(IN, y0 + h); ++y)
            for (int x = std::max(0, x0); x < std::min(IN, x0 + w); ++x)
                for (int c = 0; c < 3; ++c)
                    img[(c * IN + y) * IN + x] = img[(c * IN + y) * IN + x] * (1 - a) + col[c] * a;
    }

    // foliage speckles and grain
    if (r.f() < 0.6f) {
        const int dots = r.irange(80, 380);
        for (int k = 0; k < dots; ++k) {
            const int x = r.irange(0, IN - 1), y = r.irange(0, IN - 1);
            const int s = r.f() < 0.7f ? 1 : 2;
            const float gc[3] = { r.range(10, 90), r.range(110, 245), r.range(10, 90) };
            for (int yy = y; yy < std::min(IN, y + s); ++yy)
                for (int xx = x; xx < std::min(IN, x + s); ++xx)
                    for (int c = 0; c < 3; ++c)
                        img[(c * IN + yy) * IN + xx] += (gc[c] - img[(c * IN + yy) * IN + xx]) * 0.65f;
        }
    }
    const float grain = r.range(0, 14);
    for (auto& v : img) v = std::clamp(v + r.range(-grain, grain), 0.0f, 255.0f);
}

// Additive glowing green ring and center dot, like the holosight reticle.
void DrawReticle(Rng& r, Img& img, float cx, float cy, float radius, float strength) {
    const float sigma = r.range(0.65f, 1.45f);
    const float halo = sigma * 2.4f;
    const float dotR = r.range(1.2f, 2.6f);
    const float col[3] = { r.range(20, 90), r.range(215, 255), r.range(40, 120) };
    const float tick = r.f();
    for (int y = 0; y < IN; ++y) for (int x = 0; x < IN; ++x) {
        const float dx = x - cx, dy = y - cy;
        const float d = std::sqrt(dx * dx + dy * dy);
        const float dr = d - radius;
        float glow = std::exp(-(dr * dr) / (2 * sigma * sigma)) + 0.35f * std::exp(-(dr * dr) / (2 * halo * halo));
        if (d < dotR) glow += 1.15f;
        else glow += 0.55f * std::exp(-((d - dotR) * (d - dotR)) / (2 * 0.65f * 0.65f));
        if (tick < 0.45f) {      // some reticles have short ticks on the ring
            const float armLen = r.range(2.5f, 4.5f);
            if (std::fabs(dy) < 0.9f && d > radius && d < radius + armLen) glow += 0.8f;
            if (std::fabs(dx) < 0.9f && d > radius && d < radius + armLen) glow += 0.8f;
        }
        const float a = std::min(1.2f, glow * strength);
        if (a < 0.01f) continue;
        for (int c = 0; c < 3; ++c)
            img[(c * IN + y) * IN + x] = std::min(255.0f, img[(c * IN + y) * IN + x] + a * col[c]);
    }
}

void MakeSample(Rng& r, Img& img, int& label) {
    img.assign(3 * N, 0);
    Background(r, img);
    label = 0;
    if (r.f() < 0.55f) {
        label = 1;
        DrawReticle(r, img, IN / 2.0f - 0.5f + r.range(-1.5f, 1.5f), IN / 2.0f - 0.5f + r.range(-1.5f, 1.5f),
                    r.range(8.0f, 17.0f), r.range(0.55f, 1.0f));
    } else if (r.f() < 0.45f) {
        // Distractor: a green blob, bar or ring somewhere away from the middle, to force the model to
        // learn the reticle's shape and place instead of "some green".
        const float a = r.range(0, 6.283f);
        const float cx = IN / 2.0f + std::cos(a) * r.range(13.0f, 22.0f), cy = IN / 2.0f + std::sin(a) * r.range(13.0f, 22.0f);
        const float rad = r.range(2.0f, 7.5f);
        const float col[3] = { r.range(20, 90), r.range(160, 250), r.range(20, 110) };
        if (r.f() < 0.5f) {
            for (int y = 0; y < IN; ++y) for (int x = 0; x < IN; ++x) {
                const float dx = x - cx, dy = y - cy;
                if (dx * dx + dy * dy > rad * rad) continue;
                for (int c = 0; c < 3; ++c) img[(c * IN + y) * IN + x] = std::min(255.0f, img[(c * IN + y) * IN + x] + col[c] * 0.8f);
            }
        } else {
            const int x0 = r.irange(0, IN - 12), y0 = r.irange(0, IN - 6);
            const int w = r.irange(6, 20), h = r.irange(2, 8);
            for (int y = y0; y < std::min(IN, y0 + h); ++y) for (int x = x0; x < std::min(IN, x0 + w); ++x)
                for (int c = 0; c < 3; ++c) img[(c * IN + y) * IN + x] = std::min(255.0f, img[(c * IN + y) * IN + x] + col[c] * 0.7f);
        }
    }
}

// ----------------------------------------------------------------- network ----

struct Conv {
    int inC, outC, S;
    std::vector<float> w, b, gw, gb, a, prev;
    Conv(int ic, int oc, int s) : inC(ic), outC(oc), S(s),
        w((size_t)oc * ic * 9), b((size_t)oc), gw((size_t)oc * ic * 9), gb((size_t)oc),
        a((size_t)oc * s * s), prev((size_t)ic * s * s) {}

    void Init(Rng& r) {
        for (auto& v : w) v = r.range(-1, 1) * std::sqrt(2.0f / (inC * 9));
        std::fill(b.begin(), b.end(), 0.0f);
    }
    static int W(int oc, int ic, int inC, int ky, int kx) { return ((oc * inC + ic) * 3 + ky) * 3 + kx; }

    void Forward(const float* in) {
        std::memcpy(prev.data(), in, sizeof(float) * prev.size());
        for (int oc = 0; oc < outC; ++oc) for (int y = 0; y < S; ++y) for (int x = 0; x < S; ++x) {
            float sum = b[(size_t)oc];
            for (int ic = 0; ic < inC; ++ic) for (int ky = 0; ky < 3; ++ky) for (int kx = 0; kx < 3; ++kx) {
                const int iy = y + ky - 1, ix = x + kx - 1;
                if (iy < 0 || iy >= S || ix < 0 || ix >= S) continue;
                sum += w[(size_t)W(oc, ic, inC, ky, kx)] * prev[((size_t)ic * S + iy) * S + ix];
            }
            a[((size_t)oc * S + y) * S + x] = sum > 0 ? sum : 0;
        }
    }
    // dz is dL/da (same shape as a). Adds to gw/gb, writes dL/dprev.
    void Backward(const float* dz, float* dprev) {
        std::memset(dprev, 0, sizeof(float) * (size_t)inC * S * S);
        for (int oc = 0; oc < outC; ++oc) for (int y = 0; y < S; ++y) for (int x = 0; x < S; ++x) {
            const size_t ai = ((size_t)oc * S + y) * S + x;
            if (a[ai] <= 0) continue;
            const float dl = dz[ai];
            if (dl == 0) continue;
            gb[(size_t)oc] += dl;
            for (int ic = 0; ic < inC; ++ic) for (int ky = 0; ky < 3; ++ky) for (int kx = 0; kx < 3; ++kx) {
                const int iy = y + ky - 1, ix = x + kx - 1;
                if (iy < 0 || iy >= S || ix < 0 || ix >= S) continue;
                const size_t wi = (size_t)W(oc, ic, inC, ky, kx), pi = ((size_t)ic * S + iy) * S + ix;
                gw[wi] += dl * prev[pi];
                dprev[pi] += dl * w[wi];
            }
        }
    }
};

struct Net {
    Conv c1{ 3, C1, S0 }, c2{ C1, C2, S1 }, c3{ C2, C3, S2 };
    std::vector<float> w4, b4, gw4, gb4, w5, b5, gw5, gb5;
    std::vector<int> i1, i2, i3;                   // pool argmax
    std::vector<float> p1, p2, p3, h;
    Net() : w4((size_t)FCH * P3), b4((size_t)FCH), gw4((size_t)FCH * P3), gb4((size_t)FCH), w5(FCH), b5(1), gw5(FCH), gb5(1),
            i1((size_t)P1), i2((size_t)P2), i3((size_t)P3), p1((size_t)P1), p2((size_t)P2), p3((size_t)P3), h(FCH) {}

    void Init(Rng& r) {
        c1.Init(r); c2.Init(r); c3.Init(r);
        for (auto& v : w4) v = r.range(-1, 1) * std::sqrt(2.0f / P3);
        for (auto& v : w5) v = r.range(-1, 1) * std::sqrt(2.0f / FCH);
        std::fill(b4.begin(), b4.end(), 0.0f);
        std::fill(b5.begin(), b5.end(), 0.0f);
    }
    void ZeroGrad() {
        std::fill(c1.gw.begin(), c1.gw.end(), 0.0f); std::fill(c1.gb.begin(), c1.gb.end(), 0.0f);
        std::fill(c2.gw.begin(), c2.gw.end(), 0.0f); std::fill(c2.gb.begin(), c2.gb.end(), 0.0f);
        std::fill(c3.gw.begin(), c3.gw.end(), 0.0f); std::fill(c3.gb.begin(), c3.gb.end(), 0.0f);
        std::fill(gw4.begin(), gw4.end(), 0.0f); std::fill(gb4.begin(), gb4.end(), 0.0f);
        std::fill(gw5.begin(), gw5.end(), 0.0f); gb5[0] = 0;
    }
    void Pool(const Conv& c, std::vector<float>& p, std::vector<int>& idx) {
        const int so = c.S / 2;
        for (int ch = 0; ch < c.outC; ++ch) for (int y = 0; y < so; ++y) for (int x = 0; x < so; ++x) {
            int best = 0; float bv = -1e30f;
            for (int dy = 0; dy < 2; ++dy) for (int dx = 0; dx < 2; ++dx) {
                const int i = (ch * c.S + y * 2 + dy) * c.S + x * 2 + dx;
                if (c.a[(size_t)i] > bv) { bv = c.a[(size_t)i]; best = i; }
            }
            p[((size_t)ch * so + y) * so + x] = bv;
            idx[((size_t)ch * so + y) * so + x] = best;
        }
    }
    float Forward(const float* in) {
        c1.Forward(in); Pool(c1, p1, i1);
        c2.Forward(p1.data()); Pool(c2, p2, i2);
        c3.Forward(p2.data()); Pool(c3, p3, i3);
        for (int j = 0; j < FCH; ++j) {
            float s = b4[(size_t)j];
            for (int k = 0; k < P3; ++k) s += w4[(size_t)j * P3 + k] * p3[(size_t)k];
            h[(size_t)j] = s > 0 ? s : 0;
        }
        float o = b5[0];
        for (int j = 0; j < FCH; ++j) o += w5[(size_t)j] * h[(size_t)j];
        return 1.0f / (1.0f + std::exp(-o));
    }

    void Backward(float prob, int label) {
        const float dO = prob - (float)label;
        gb5[0] += dO;
        float dh[FCH];
        for (int j = 0; j < FCH; ++j) {
            gw5[(size_t)j] += dO * h[(size_t)j];
            dh[j] = h[(size_t)j] > 0 ? dO * w5[(size_t)j] : 0.0f;
        }
        std::vector<float> dp3((size_t)P3, 0.0f);
        for (int j = 0; j < FCH; ++j) {
            gb4[(size_t)j] += dh[j];
            for (int k = 0; k < P3; ++k) {
                gw4[(size_t)j * P3 + k] += dh[j] * p3[(size_t)k];
                dp3[(size_t)k] += dh[j] * w4[(size_t)j * P3 + k];
            }
        }
        std::vector<float> dz3((size_t)C3 * S2 * S2, 0.0f), dp2((size_t)C2 * S1 * S1, 0.0f);
        for (int ch = 0; ch < C3; ++ch) for (int y = 0; y < S3; ++y) for (int x = 0; x < S3; ++x)
            dz3[(size_t)i3[((size_t)ch * S3 + y) * S3 + x]] = dp3[((size_t)ch * S3 + y) * S3 + x];
        c3.Backward(dz3.data(), dp2.data());
        std::vector<float> dz2((size_t)C2 * S1 * S1, 0.0f), dp1((size_t)C1 * S1 * S1, 0.0f);
        for (int ch = 0; ch < C2; ++ch) for (int y = 0; y < S2; ++y) for (int x = 0; x < S2; ++x)
            dz2[(size_t)i2[((size_t)ch * S2 + y) * S2 + x]] = dp2[((size_t)ch * S2 + y) * S2 + x];
        c2.Backward(dz2.data(), dp1.data());
        std::vector<float> dz1((size_t)C1 * S0 * S0, 0.0f), d0((size_t)3 * IN * IN, 0.0f);
        for (int i = 0; i < P1; ++i) dz1[(size_t)i1[(size_t)i]] = dp1[(size_t)i];
        c1.Backward(dz1.data(), d0.data());
    }

    // Adam over every parameter tensor.
    int Step(float lr, float beta1, float beta2, int t) {
        struct T { std::vector<float>* w; std::vector<float>* g; };
        const T tensors[] = {
            { &c1.w, &c1.gw }, { &c1.b, &c1.gb }, { &c2.w, &c2.gw }, { &c2.b, &c2.gb }, { &c3.w, &c3.gw }, { &c3.b, &c3.gb },
            { &w4, &gw4 }, { &b4, &gb4 }, { &w5, &gw5 }, { &b5, &gb5 },
        };
        int count = 0;
        // lazily sized moment buffers: one per tensor, stored in a map-free way below
        for (const auto& tt : tensors) {
            auto& w = *tt.w; auto& g = *tt.g;
            for (size_t i = 0; i < w.size(); ++i) {
                // simple Adam with per-parameter state kept in static maps keyed by address
                static std::vector<std::pair<const void*, std::pair<std::vector<float>, std::vector<float>>>> state;
                std::vector<float>* m = nullptr; std::vector<float>* v = nullptr;
                for (auto& e : state) if (e.first == &w) { m = &e.second.first; v = &e.second.second; break; }
                if (!m) {
                    state.push_back({ &w, { std::vector<float>(w.size(), 0.0f), std::vector<float>(w.size(), 0.0f) } });
                    m = &state.back().second.first; v = &state.back().second.second;
                }
                const float gi = g[i];
                (*m)[i] = beta1 * (*m)[i] + (1 - beta1) * gi;
                (*v)[i] = beta2 * (*v)[i] + (1 - beta2) * gi * gi;
                const float mh = (*m)[i] / (1 - std::pow(beta1, (float)t));
                const float vh = (*v)[i] / (1 - std::pow(beta2, (float)t));
                w[i] -= lr * mh / (std::sqrt(vh) + 1e-8f);
                g[i] = 0;
                ++count;
            }
        }
        return count;
    }
};

void WriteArray(FILE* f, const char* name, const std::vector<float>& v) {
    std::fprintf(f, "inline const float %s[%zu] = {\n", name, v.size());
    for (size_t i = 0; i < v.size(); ++i) {
        std::fprintf(f, "%.6gf%s", v[i], i + 1 == v.size() ? "" : (i % 10 == 9 ? ",\n" : ", "));
    }
    std::fprintf(f, "\n};\n");
}

} // namespace

int main() {
    Rng r(12345);
    Net net;
    net.Init(r);

    std::printf("start\n");
    std::fflush(stdout);
    Img img;
    const int batch = 16, steps = 3200;
    float lr = 0.004f;
    for (int step = 1; step <= steps; ++step) {
        if (step == 1600) lr = 0.002f;
        if (step == 2400) lr = 0.001f;
        net.ZeroGrad();
        float loss = 0;
        for (int b = 0; b < batch; ++b) {
            int label = 0;
            MakeSample(r, img, label);
            float in[3 * N];
            for (int i = 0; i < 3 * N; ++i) in[i] = img[(size_t)i] / 255.0f;
            const float p = net.Forward(in);
            const float pc = std::clamp(p, 1e-5f, 1 - 1e-5f);
            loss += -(label * std::log(pc) + (1 - label) * std::log(1 - pc));
            net.Backward(p, label);
        }
        if (step == 1) { std::printf("forward/backward ok, loss %.4f\n", loss / batch); std::fflush(stdout); }
        net.Step(lr, 0.9f, 0.999f, step);
        if (step == 1) { std::printf("step ok\n"); std::fflush(stdout); }
        if (step % 200 == 0) {
            int correct = 0, tp = 0, fn = 0, fp = 0, tn = 0;
            const int val = 600;
            for (int k = 0; k < val; ++k) {
                int label = 0;
                MakeSample(r, img, label);
                float in[3 * N];
                for (int i = 0; i < 3 * N; ++i) in[i] = img[(size_t)i] / 255.0f;
                const bool hit = net.Forward(in) > 0.55f;
                correct += hit == (label == 1);
                if (label) (hit ? tp : fn)++; else (hit ? fp : tn)++;
            }
            std::printf("step %4d  loss %.4f  val %.1f%%  (reticle found %d/%d, false alarms %d/%d)\n",
                        step, loss / batch, 100.0f * correct / val, tp, tp + fn, fp, fp + tn);
            std::fflush(stdout);
        }
    }

    FILE* f = std::fopen("src/HoloModel.h", "w");
    if (!f) { std::printf("cannot write src/HoloModel.h\n"); return 1; }
    std::fprintf(f, "// Generated by tools/train-holo.cpp. Tiny CNN that scores how likely a 48x48 RGB screen crop\n");
    std::fprintf(f, "// shows Rust's green holosight reticle. Layout: conv 3x3 (pad 1) + ReLU + maxpool 2, three times,\n");
    std::fprintf(f, "// then a hidden layer and one output. Input is planar RGB in 0..1. Do not edit by hand.\n");
    std::fprintf(f, "#pragma once\nnamespace holo_model {\n");
    std::fprintf(f, "constexpr int SZ = %d, C1 = %d, C2 = %d, C3 = %d, FCH = %d;   // SZ: side of the input crop (IN is a Windows macro)\n", IN, C1, C2, C3, FCH);
    std::fprintf(f, "constexpr int S0 = %d, S1 = %d, S2 = %d, S3 = %d;\n", S0, S1, S2, S3);
    std::fprintf(f, "constexpr int P3 = C3 * S3 * S3;\n");
    WriteArray(f, "W1", net.c1.w); WriteArray(f, "B1", net.c1.b);
    WriteArray(f, "W2", net.c2.w); WriteArray(f, "B2", net.c2.b);
    WriteArray(f, "W3", net.c3.w); WriteArray(f, "B3", net.c3.b);
    WriteArray(f, "W4", net.w4);   WriteArray(f, "B4", net.b4);
    WriteArray(f, "W5", net.w5);   WriteArray(f, "B5", net.b5);
    std::fprintf(f, "} // namespace holo_model\n");
    std::fclose(f);
    std::printf("wrote src/HoloModel.h\n");
    return 0;
}
