#pragma once
#include <cstdint>
#include <vector>

// Finds Rust's holosight reticle in a picture of the middle of the screen: a thin ring in one bright color,
// about 1.5% of the screen height in radius. It looks for the shape, so the color the player chose in Rust
// doesn't matter, and big patches of grass or red walls are not mistaken for it.
struct HoloHit {
    bool found = false;
    float x = 0, y = 0;       // center, in pixels of the picture given to Find
    float rx = 0, ry = 0;     // radius; the two differ when the resolution is stretched
    int color = -1;           // see HoloColorName
    float score = 0;
};

const wchar_t* HoloColorName(int color);

class HoloFinder {
public:
    static constexpr int kN = 96;                 // side of the picture it works on, for a 720 pixel high screen
    // Side of the square to copy from the middle of a screen this high.
    static int CropSize(int screenHeight);
    // px: size x size, 0xXXRRGGBB, top-down. sensitivity 0..100: higher finds fainter reticles.
    // last: where it was a moment ago. Near that spot a much fainter ring is enough (weak is set then), because
    // muzzle flash and smoke wash it out for a few frames.
    HoloHit Find(const uint32_t* px, int size, int sensitivity, const HoloHit* last = nullptr, bool* weak = nullptr);
    void Reset() { color_ = -1; }

private:
    void Shrink(const uint32_t* px, int size);
    void Plane(int color);
    HoloHit Search(int color, float need);
    HoloHit Near(const HoloHit& last, float need) const;
    float Sample(float x, float y) const;
    float Ring(float x, float y, float rx, float ry, float need, float& coverage) const;

    std::vector<float> rgb_ = std::vector<float>(3 * kN * kN), plane_ = std::vector<float>(kN * kN), wide_ = std::vector<float>(kN * kN);
    int color_ = -1;          // the color found last, tried first
};

// Follows the reticle from frame to frame: when to show the cover, and where.
class HoloTracker {
public:
    // now: time of the picture in ms. Returns what to cover, or nullptr for nothing.
    const HoloHit* Step(HoloFinder& finder, const uint32_t* px, int size, int sensitivity, double now);
    void Lose() { seen_ = 0; vx_ = vy_ = 0; }
    bool Tracking() const { return seen_ > 0; }
    float Grow() const { return grow_; }          // how much wider the cover should be while it moves fast, pixels

private:
    HoloHit at_, draw_;
    float vx_ = 0, vy_ = 0, grow_ = 0;            // pixels per frame
    int seen_ = 0;
    double strong_ = 0, last_ = 0, frame_ = 7;    // last clear match, last match, usual time between frames
};