#pragma once
#include <windows.h>
#include <algorithm>
#include <cstdint>
#include <vector>
namespace Gdiplus { using std::min; using std::max; }
#include <gdiplus.h>

// The logo: a handheld radiation meter with a yellow screen, three lights and the radiation symbol.
struct MeterLook {
    float alpha = 1;
    float lights[3] = { 0.55f, 0.55f, 0.55f };      // 0 off .. 1 bright
    float blades[3] = { 0, 0, 0 };                  // how much each part of the symbol glows
    const char* reading = "0.16";                   // digits and a point
};
// r: half its height. Small sizes leave out the details.
void DrawMeter(Gdiplus::Graphics& gr, float cx, float cy, float r, const MeterLook& look = {});

// The Geiger crackle of the opening, made here from noise: single clicks that get more frequent and calm down again.
struct Geiger {
    static constexpr double kMs = 2700;
    std::vector<double> clicks;                     // when, in ms
    std::vector<uint8_t> wav;                       // 16-bit mono WAV file
    static double Level(double ms);                 // 0..1, how strong the radiation is at that moment
};
const Geiger& GeigerTrack();