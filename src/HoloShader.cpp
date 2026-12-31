#define NOMINMAX
#include "HoloShader.h"
#include <d3dcompiler.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>
#include <string>
#pragma comment(lib, "d3dcompiler.lib")

namespace {
const char kCode[] = R"(
cbuffer Settings : register(b0) {
    float3 lean;  float scale;      // lean: how much a color leans towards the reticle's, 0 for every gray
    float3 into;  float size;
    float4 undo[3];                 // takes Windows' color filter out of the picture, it is put on top of ours again
    float faint;  float clear;  float full;  float pure;     // pure: how pure the line is at least
    float thick;  float known;  float lead;  float thin;     // thick: how far the line's edges move out, thin: 1 = its own width, 0 = a hairline,
                                                            // lead: how many pictures ours is late
};
Texture2D<float4> a : register(t0);
Texture2D<float4> b : register(t1);
Texture2D<float4> m : register(t2);
Texture2D<float4> w : register(t3);
Texture2D<float4> pic : register(t4);
Texture2D<float4> old : register(t5);
SamplerState smooth_ : register(s0);                        // none is set, which means linear and clamped

float4 vs(uint i : SV_VertexID) : SV_Position { return float4(i == 1 ? 3 : -1, i == 2 ? -3 : 1, 0, 1); }

float4 at(Texture2D<float4> t, float2 p) { return t.Load(int3(clamp(p, 0, size - 1), 0)); }

// The game's own colors, and their lean.
float4 clean(float4 p : SV_Position) : SV_Target {
    float3 c = a.Load(int3(p.xy, 0)).rgb;
    c = saturate(float3(dot(undo[0].xyz, c), dot(undo[1].xyz, c), dot(undo[2].xyz, c)));
    return float4(c, dot(lean, c));
}

// How pure a color is in the reticle's direction. The line is, walls, grass and skin are pale.
float purity(float4 c) { return c.a / max(max(c.r, max(c.g, c.b)), 0.05); }

// The scenery behind a pixel, from what is around it without the parts that belong to the line and its glow, and how
// much more the pixel leans than that.
float4 split(float4 p : SV_Position) : SV_Target {
    float4 ring[24];
    float lowest = 9, mean = 0, n = 0.0001;
    int i;
    for (i = 0; i < 24; ++i) {
        float angle = i * 2.399963, far = (6 + 11 * (i / 23.0)) * scale;
        ring[i] = at(a, p.xy + round(far * float2(cos(angle), sin(angle))));
        lowest = min(lowest, ring[i].a);
        float w = 1 - smoothstep(pure * 0.45, pure * 0.83, purity(ring[i]));
        mean += ring[i].a * w;
        n += w;
    }
    mean = n > 1.5 ? mean / n : lowest + 0.02;         // nothing but reticle around: the least of it
    float4 behind = 0;
    n = 0;
    for (i = 0; i < 24; ++i) {
        float w = 1.001 - smoothstep(0.03, 0.10, ring[i].a - mean);
        behind += ring[i] * w;
        n += w;
    }
    behind /= n;
    return float4(behind.rgb, a.Load(int3(p.xy, 0)).a - max(behind.a, 0));
}

// Whether a pixel clearly is the line of a reticle: a strong lean, and a pure color. Tan walls and skin lean too, but are pale.
float line_at(float2 p) {
    float4 c = at(a, p);
    return smoothstep(clear * 0.75, clear, at(b, p).a) * smoothstep(pure * 0.67, pure, purity(c));
}

float inside(float2 p) { return 1 - smoothstep(0.84, 0.99, length(p - size / 2) / (size / 2)); }

float4 count(float4 p : SV_Position) : SV_Target {
    if (line_at(p.xy) < 0.9 || inside(p.xy) < 1) discard;
    return 0;
}

// r: how much of the old light goes, g: how much of the new one comes, b: where the reticle is at all.
float4 marks(float4 p : SV_Position) : SV_Target {
    float4 s = b.Load(int3(p.xy, 0));
    // The faint rim and glow only count beside the clear line, so leaves and other specks are left alone.
    float near = 0;
    [loop] for (int y = -3; y <= 3; ++y) [loop] for (int x = -3; x <= 3; ++x)
        near += line_at(p.xy + round(float2(x, y) * 2.4 * scale));
    near = smoothstep(0.4, 1.8, near);
    // The old light goes first and the new one comes in later, so the line doesn't get thicker and no old rim is left.
    float gone = smoothstep(faint, full * 0.55, s.a) * near;
    return float4(gone, smoothstep(full * 0.35, full, s.a) * near, saturate(gone * 8), 0);
}

// The middle of all marked pixels, read from the smallest mip level.
float4 where(float4 p : SV_Position) : SV_Target {
    float2 q = p.xy / 256;
    return float4(q, 0, 1) * m.SampleLevel(smooth_, q, 0).g * inside(q * size);
}

// Two pixels: that middle in screen pixels, and how it moves: speed, and how far off a guess from the speed was lately.
// That is let go of slowly, because recoil and shaking come in jerks.
float4 pace(float4 p : SV_Position) : SV_Target {
    float4 now = a.Load(int3(0, 0, LAST)), last = b.Load(int3(0, 0, 0)), move = b.Load(int3(1, 0, 0));
    bool have = now.a > 0.0002, both = have && known > 0 && last.a > 0;
    float2 at = have ? now.xy / now.a * size : 0;
    if (p.x < 1) return float4(at, 0, have ? 1 : 0);
    float2 speed = both ? at - last.xy : 0;
    float wrong = both ? min(length(speed - move.xy), 16 * scale) : 0;
    return float4(speed, max(wrong, (known > 0 ? move.b : 0) * 0.95), 0);
}

// Where the reticle will be by the time this is on the screen, seen from where it is in the picture. Only a movement
// that keeps its direction is followed on, and never faster than it was before, so it doesn't overshoot.
float2 ahead() {
    float2 now = pic.Load(int3(1, 0, 0)).xy, last = old.Load(int3(1, 0, 0)).xy;
    float len = length(now);
    float2 go = now * saturate(dot(now, last) / max(len * len, 0.01)) * smoothstep(0.25, 0.7, len) * lead;
    return go * min(1, 24 * scale / max(length(go), 0.01));
}

// Spreads the marks to the margin that is drawn with them.
float widen(float2 p, float2 dir) {
    float reach = 5 * scale + max(thick, 0) + 2.6 * a.Load(int3(1, 0, 0)).b, v = 0;
    int n = (int)ceil(reach);
    [loop] for (int i = -n; i <= n; ++i) {
        float2 q = p + i * dir;
        if (all(q >= 0) && all(q < size)) v = max(v, m.Load(int3(q, 0)).b * saturate((reach - abs(i)) / 2));
    }
    return v;
}

float4 widen_x(float4 p : SV_Position) : SV_Target { return float4(0, 0, widen(p.xy, float2(1, 0)), 1); }
float4 widen_y(float4 p : SV_Position) : SV_Target { return float4(0, 0, widen(p.xy, float2(0, 1)), 1); }

float line_near(float2 p) { return m.SampleLevel(smooth_, p / size, 0).g; }
float2 around(int i) { float angle = i * 0.3926991; return float2(cos(angle), sin(angle)); }

// How far it is from here to the edge of the line, at most 10 pixels.
float edge(float2 p, float2 dir) {
    float before = line_near(p);
    [loop] for (int i = 1; i <= 10; ++i) {
        float v = line_near(p + dir * i);
        if (v < 0.5) return i - 1 + saturate((before - 0.5) / max(before - v, 0.001));
        before = v;
    }
    return 10;
}

// The new line, with its edges moved in or out.
float shaped(float2 p) {
    float v = line_near(p);
    int i;
    if (thick > 0) {
        [loop] for (i = 0; i < 48; ++i) v = max(v, line_near(p + around(i) * thick * (1 + i / 16) / 3));
    } else if (thin < 1) {
        [loop] for (i = 0; i < 16; i += 2) v = max(v, line_near(p + around(i) * 1.5));      // the middle can lie between pixels
        if (v < 0.01) return 0;
        // Find the middle of the line from here, by moving to the middle of what is around. Measure how wide it is there.
        // Then only the part around the middle stays, and a pixel gets as much of it as it covers.
        float2 q = p;
        [loop] for (i = 0; i < 4; ++i) {                    // closer at the end, so a small ring isn't pulled inwards
            float3 sum = 0;
            [loop] for (int y = -6; y <= 6; ++y) [loop] for (int x = -6; x <= 6; ++x)
                if (x * x + y * y < (i < 2 ? 40 : 14)) { float2 o = float2(x, y) * scale; sum += float3(o, 1) * line_near(q + o); }
            q += sum.xy / max(sum.z, 0.01);
        }
        float narrow = 99, wide = 0;
        float2 across = 0;
        [loop] for (i = 0; i < 16; ++i) {
            float2 dir = float2(cos(i * 0.1963495), sin(i * 0.1963495));
            float both = edge(q, dir) + edge(q, -dir);
            if (both < narrow) { narrow = both; across = dir; }
            wide = max(wide, both);
        }
        float keep = 0.7 + max(narrow / 2 - 0.7, 0) * thin, off = wide < 1.8 * narrow ? length(p - q) : abs(dot(p - q, across));      // a dot or a line
        v = saturate(min(off + 0.5, keep) - max(off - 0.5, -keep));
    }
    return v;
}

float4 mix(float4 p : SV_Position) : SV_Target {
    float2 q = p.xy - ahead();
    float show = inside(p.xy) * w.SampleLevel(smooth_, q / size, 0).b;
    if (show <= 0) return 0;
    float3 o = lerp(lerp(a.Load(int3(p.xy, 0)).rgb, b.Load(int3(p.xy, 0)).rgb, m.Load(int3(p.xy, 0)).r), into, shaped(q));
    return float4(o * show, show);
})";

// The same passes for the compute queue, plus two that find the middle of the marks and count the clear ones without mip levels.
const char kCompute[] = R"(
RWTexture2D<float4> o : register(u0);
#define PASS(name, from) [numthreads(8, 8, 1)] void name(uint3 i : SV_DispatchThreadID) { o[i.xy] = from(float4(i.xy + 0.5, 0, 1)); }
PASS(c_clean, clean)
PASS(c_split, split)
PASS(c_marks, marks)
PASS(c_widen_x, widen_x)
PASS(c_widen_y, widen_y)
PASS(c_mix, mix)
[numthreads(2, 1, 1)] void c_pace(uint3 i : SV_DispatchThreadID) { o[i.xy] = pace(float4(i.xy + 0.5, 0, 1)); }

// One row each: the marked pixels' places and weight, and in z how many clearly are the line.
[numthreads(64, 1, 1)] void c_rows(uint3 i : SV_DispatchThreadID) {
    float4 sum = 0;
    if (i.x >= (uint)size) return;
    [loop] for (uint x = 0; x < (uint)size; ++x) {
        float2 p = float2(x, i.x) + 0.5;
        float s = inside(p), v = m.Load(int3(x, i.x, 0)).g * s;
        if (v > 0 || s >= 1) sum += float4(p / size * v, s >= 1 && line_at(p) >= 0.9 ? 1 : 0, v);
    }
    o[uint2(0, i.x)] = sum;
}
[numthreads(1, 1, 1)] void c_place(uint3 i : SV_DispatchThreadID) {
    float4 sum = 0;
    [loop] for (uint y = 0; y < (uint)size; ++y) sum += a.Load(int3(0, y, 0));
    o[uint2(0, 0)] = float4(sum.xy / (size * size), sum.z, sum.w / (size * size));
}
)";

// The compiled shaders. They are the same for every graphics card, so once is enough for the whole program.
enum Shader { Vs, Clean, Split, Count, Marks, Where, Pace, WidenX, WidenY, Mix, Shaders };
const char* const kNames[Shaders] = { "vs", "clean", "split", "count", "marks", "where", "pace", "widen_x", "widen_y", "mix" };
const char* const kPasses[HoloPasses] = { "c_clean", "c_split", "c_marks", "c_rows", "c_place", "c_pace", "c_widen_x", "c_widen_y", "c_mix" };
struct Compiled {
    std::mutex lock;                                    // for the next three
    HANDLE thread = nullptr;
    bool running = false, ok = false, computeOk = false;
    const HANDLE done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    Microsoft::WRL::ComPtr<ID3DBlob> code[Shaders], compute[HoloPasses];     // only the thread touches these until ok
};
Compiled& Codes() { static Compiled* const c = new Compiled; return *c; }      // never deleted, the thread may still run at exit

DWORD WINAPI CompileAll(void*) {
    Compiled& c = Codes();
    const D3D_SHADER_MACRO mip[] = { { "LAST", "8" }, {} }, flat[] = { { "LAST", "0" }, {} };       // where the middle of the marks is kept
    const std::string both = std::string(kCode) + kCompute;
    bool ok = true, computeOk = true;
    for (int i = 0; computeOk && i < HoloPasses; ++i)
        computeOk = SUCCEEDED(D3DCompile(both.data(), both.size(), nullptr, flat, nullptr, kPasses[i], "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, c.compute[i].ReleaseAndGetAddressOf(), nullptr));
    for (int i = 0; ok && i < Shaders; ++i)
        ok = SUCCEEDED(D3DCompile(kCode, sizeof(kCode) - 1, nullptr, mip, nullptr, kNames[i], i == Vs ? "vs_5_0" : "ps_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, c.code[i].ReleaseAndGetAddressOf(), nullptr));
    std::lock_guard l(c.lock);
    c.ok = ok;
    c.computeOk = computeOk;
    c.running = false;
    SetEvent(c.done);
    return 0;
}

void Invert(const float (&m)[3][3], float (&out)[3][4]) {
    const double a = m[0][0], b = m[0][1], c = m[0][2], d = m[1][0], e = m[1][1], f = m[1][2], g = m[2][0], h = m[2][1], i = m[2][2];
    const double det = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g);
    const double r[3][3] = { { e * i - f * h, c * h - b * i, b * f - c * e }, { f * g - d * i, a * i - c * g, c * d - a * f }, { d * h - e * g, b * g - a * h, a * e - b * d } };
    for (int y = 0; y < 3; ++y) for (int x = 0; x < 3; ++x)
        out[y][x] = std::fabs(det) > 0.02 ? (float)(r[y][x] / det) : (x == y ? 1.0f : 0.0f);     // nearly gray can't be undone
}
}

// Waits until everything is compiled. False if stop was set meanwhile.
static bool WaitCompiled(HANDLE stop) {
    HoloShader::Warm();
    Compiled& c = Codes();
    bool wait;
    {
        std::lock_guard l(c.lock);
        wait = c.running;
        if (wait) SetThreadPriority(c.thread, THREAD_PRIORITY_ABOVE_NORMAL);        // now somebody needs it
    }
    if (!wait) return true;
    const HANDLE either[] = { c.done, stop };
    return WaitForMultipleObjects(stop ? 2 : 1, either, FALSE, INFINITE) == WAIT_OBJECT_0;
}

ID3DBlob* HoloComputeCode(HoloPass pass, HANDLE stop) {
    if (!WaitCompiled(stop)) return nullptr;
    Compiled& c = Codes();
    std::lock_guard l(c.lock);
    return c.computeOk ? c.compute[pass].Get() : nullptr;
}

int HoloShader::SizeFor(int screenHeight) { return std::clamp(screenHeight / 5, 120, 720) & ~1; }

void HoloShader::Warm() {
    Compiled& c = Codes();
    std::lock_guard l(c.lock);
    if (c.ok || c.running || !c.done) return;
    if (c.thread) CloseHandle(c.thread);
    ResetEvent(c.done);
    c.thread = CreateThread(nullptr, 0, CompileAll, nullptr, CREATE_SUSPENDED, nullptr);
    if (!c.thread) return;
    c.running = true;
    SetThreadPriority(c.thread, THREAD_PRIORITY_LOWEST);
    ResumeThread(c.thread);
}

bool HoloShader::Create(ID3D11Device* device, ID3D11DeviceContext* context, HANDLE stop) {
    device_ = device;
    context_ = context;
    if (!WaitCompiled(stop)) return false;
    Compiled& c = Codes();
    {
        std::lock_guard l(c.lock);
        if (!c.ok) return false;
    }
    if (FAILED(device->CreateVertexShader(c.code[Vs]->GetBufferPointer(), c.code[Vs]->GetBufferSize(), nullptr, vs_.ReleaseAndGetAddressOf()))) return false;
    const struct { Shader code; Ptr<ID3D11PixelShader>& to; } all[] = { { Clean, clean_ }, { Split, split_ }, { Count, count_ }, { Marks, marks_ }, { Where, where_ }, { Pace, pace_ }, { WidenX, widenX_ }, { WidenY, widenY_ }, { Mix, mix_ } };
    for (auto& p : all)
        if (FAILED(device->CreatePixelShader(c.code[p.code]->GetBufferPointer(), c.code[p.code]->GetBufferSize(), nullptr, p.to.ReleaseAndGetAddressOf()))) return false;
    const D3D11_QUERY_DESC span{ D3D11_QUERY_TIMESTAMP_DISJOINT, 0 }, stamp{ D3D11_QUERY_TIMESTAMP, 0 };
    for (Clock& k : clocks_)                            // only for the numbers, so it doesn't matter if a card can't
        if (FAILED(device->CreateQuery(&span, &k.valid)) || FAILED(device->CreateQuery(&stamp, &k.from)) || FAILED(device->CreateQuery(&stamp, &k.to))) k = {};
    const CD3D11_BUFFER_DESC b(sizeof(HoloNumbers), D3D11_BIND_CONSTANT_BUFFER);
    const D3D11_QUERY_DESC q{ D3D11_QUERY_OCCLUSION, 0 };
    return SUCCEEDED(device->CreateBuffer(&b, nullptr, &settings_)) && SUCCEEDED(device->CreateQuery(&q, &query_));
}

bool HoloShader::SetSize(int size, int screenHeight) {
    scale_ = screenHeight / 1440.0f;
    if (size == size_) return true;
    size_ = 0;
    known_ = false;
    auto layer = [&](Layer& l, DXGI_FORMAT f, int side = 0, bool mips = false) {
        if (!side) side = size;
        const CD3D11_TEXTURE2D_DESC d(f, (UINT)side, (UINT)side, 1, mips ? 0 : 1, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, D3D11_USAGE_DEFAULT, 0, 1, 0, mips ? D3D11_RESOURCE_MISC_GENERATE_MIPS : 0);
        return SUCCEEDED(device_->CreateTexture2D(&d, nullptr, l.tex.ReleaseAndGetAddressOf()))
            && SUCCEEDED(device_->CreateRenderTargetView(l.tex.Get(), nullptr, l.to.ReleaseAndGetAddressOf()))
            && SUCCEEDED(device_->CreateShaderResourceView(l.tex.Get(), nullptr, l.from.ReleaseAndGetAddressOf()));
    };
    const CD3D11_TEXTURE2D_DESC d(DXGI_FORMAT_B8G8R8A8_UNORM, (UINT)size, (UINT)size, 1, 1, D3D11_BIND_SHADER_RESOURCE);
    if (FAILED(device_->CreateTexture2D(&d, nullptr, in_.ReleaseAndGetAddressOf())) || FAILED(device_->CreateShaderResourceView(in_.Get(), nullptr, inView_.ReleaseAndGetAddressOf()))) return false;
    if (!layer(cleaned_, DXGI_FORMAT_R16G16B16A16_FLOAT) || !layer(parts_, DXGI_FORMAT_R16G16B16A16_FLOAT) || !layer(dummy_, DXGI_FORMAT_R8_UNORM)
        || !layer(marked_, DXGI_FORMAT_R8G8B8A8_UNORM) || !layer(wideX_, DXGI_FORMAT_R8G8B8A8_UNORM) || !layer(wideY_, DXGI_FORMAT_R8G8B8A8_UNORM)
        || !layer(place_, DXGI_FORMAT_R16G16B16A16_FLOAT, 256, true) || !layer(moved_, DXGI_FORMAT_R32G32B32A32_FLOAT, 2) || !layer(before_, DXGI_FORMAT_R32G32B32A32_FLOAT, 2)) return false;
    size_ = size;
    return true;
}

HoloNumbers HoloNumbersFor(const HoloLook& look, int size, float scale, bool known, float lead) {
    static const float leans[4][3] = { { 1, -0.5f, -0.5f }, { -0.5f, 1, -0.5f }, { -1, 0.5f, 0.5f }, { -0.7f, 0.05f, 0.65f } };
    const float k = std::clamp(look.strength, 0, 100) / 100.0f;
    HoloNumbers s{};
    std::memcpy(s.lean, leans[std::clamp(look.color, 0, 3)], sizeof(s.lean));
    for (int i = 0; i < 3; ++i) s.into[i] = ((look.rgb >> (16 - 8 * i)) & 255) / 255.0f;
    s.scale = scale;
    s.size = (float)size;
    Invert(look.filter, s.undo);
    s.faint = 0.045f - 0.035f * k;
    s.clear = 0.34f - 0.20f * k;
    s.full = 0.46f - 0.32f * k;
    // A strong color profile cuts colors off, and what is left of the reticle's is paler once the filter is taken out
    // again. Follow one through it and ask for less if needed.
    static const float usual[4][3] = { { 0.92f, 0.18f, 0.22f }, { 0.23f, 0.89f, 0.35f }, { 0.21f, 0.84f, 0.85f }, { 0.24f, 0.61f, 0.96f } };
    float seen[3], back[3], lean = 0;
    for (int i = 0; i < 3; ++i) {
        seen[i] = 0;
        for (int j = 0; j < 3; ++j) seen[i] += look.filter[i][j] * usual[std::clamp(look.color, 0, 3)][j];
        seen[i] = std::clamp(seen[i], 0.0f, 1.0f);
    }
    for (int i = 0; i < 3; ++i) {
        back[i] = std::clamp(s.undo[i][0] * seen[0] + s.undo[i][1] * seen[1] + s.undo[i][2] * seen[2], 0.0f, 1.0f);
        lean += s.lean[i] * back[i];
    }
    s.pure = std::clamp(0.85f * lean / std::max({ back[0], back[1], back[2], 0.05f }), 0.12f, 0.36f);
    s.clear = std::min(s.clear, std::max(0.6f * lean, 0.04f));
    s.full = std::min(s.full, std::max(0.6f * lean, 0.05f));
    s.faint = std::min(s.faint, s.full * 0.25f);
    s.thick = std::clamp(look.thick, -8, 16) / 2.0f * scale;           // half on each side
    s.thin = look.thick < 0 ? 1 + std::max(look.thick, -6) / 6.0f : 1.0f;
    s.known = known ? 1.0f : 0.0f;
    s.lead = lead;
    return s;
}

void HoloShader::Pass(ID3D11PixelShader* ps, ID3D11RenderTargetView* to, std::initializer_list<ID3D11ShaderResourceView*> from) {
    ID3D11ShaderResourceView* none[6] = {};
    context_->PSSetShaderResources(0, 6, none);         // a layer can't be read while it is still the target
    context_->OMSetRenderTargets(1, &to, nullptr);
    context_->PSSetShaderResources(0, (UINT)from.size(), from.begin());
    context_->PSSetShader(ps, nullptr, 0);
    context_->Draw(3, 0);
}

void HoloShader::Draw(const HoloLook& look, ID3D11RenderTargetView* out, float lead) {
    if (!size_) return;
    const HoloNumbers s = HoloNumbersFor(look, size_, scale_, known_, lead);
    // Every fourth picture is timed, if there is a clock whose last time was already read.
    Clock* clock = nullptr;
    if (drawn_++ % 4 == 0)
        for (Clock& c : clocks_) if (c.valid && !c.asked) { clock = &c; break; }
    if (clock) { context_->Begin(clock->valid.Get()); context_->End(clock->from.Get()); }
    context_->UpdateSubresource(settings_.Get(), 0, nullptr, &s, 0, 0);

    const CD3D11_VIEWPORT view(0.0f, 0.0f, (float)size_, (float)size_), middle(0.0f, 0.0f, 256.0f, 256.0f);
    context_->RSSetViewports(1, &view);
    context_->IASetInputLayout(nullptr);
    context_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context_->VSSetShader(vs_.Get(), nullptr, 0);
    context_->PSSetConstantBuffers(0, 1, settings_.GetAddressOf());
    Pass(clean_.Get(), cleaned_.to.Get(), { inView_.Get() });
    Pass(split_.Get(), parts_.to.Get(), { cleaned_.from.Get() });
    if (!asked_) {
        context_->Begin(query_.Get());
        Pass(count_.Get(), dummy_.to.Get(), { cleaned_.from.Get(), parts_.from.Get() });
        context_->End(query_.Get());
        asked_ = true;
    }
    Pass(marks_.Get(), marked_.to.Get(), { cleaned_.from.Get(), parts_.from.Get() });
    context_->RSSetViewports(1, &middle);
    Pass(where_.Get(), place_.to.Get(), { nullptr, nullptr, marked_.from.Get() });
    context_->RSSetViewports(1, &view);
    ID3D11RenderTargetView* off = nullptr;
    context_->OMSetRenderTargets(1, &off, nullptr);
    context_->GenerateMips(place_.from.Get());
    Pass(pace_.Get(), moved_.to.Get(), { place_.from.Get(), before_.from.Get() });
    Pass(widenX_.Get(), wideX_.to.Get(), { moved_.from.Get(), nullptr, marked_.from.Get() });
    Pass(widenY_.Get(), wideY_.to.Get(), { moved_.from.Get(), nullptr, wideX_.from.Get() });
    Pass(mix_.Get(), out, { cleaned_.from.Get(), parts_.from.Get(), marked_.from.Get(), wideY_.from.Get(), moved_.from.Get(), before_.from.Get() });
    context_->CopyResource(before_.tex.Get(), moved_.tex.Get());
    known_ = true;
    ID3D11RenderTargetView* none = nullptr;
    context_->OMSetRenderTargets(1, &none, nullptr);
    if (clock) { context_->End(clock->to.Get()); context_->End(clock->valid.Get()); clock->asked = true; }
}

bool HoloShader::GpuTime(double& ms) {
    for (Clock& c : clocks_) {
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT span{};
        UINT64 from = 0, to = 0;
        if (!c.asked || context_->GetData(c.valid.Get(), &span, sizeof(span), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK
            || context_->GetData(c.from.Get(), &from, sizeof(from), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK
            || context_->GetData(c.to.Get(), &to, sizeof(to), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK) continue;
        c.asked = false;
        if (span.Disjoint || !span.Frequency || to < from) continue;
        ms = (to - from) * 1000.0 / span.Frequency;
        return true;
    }
    return false;
}

int HoloShader::Seen() {
    UINT64 n = 0;
    if (asked_ && context_->GetData(query_.Get(), &n, sizeof(n), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK) { seen_ = (int)n; asked_ = false; }
    return seen_;
}