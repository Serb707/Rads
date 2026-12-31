#pragma once
#include <d3d11.h>
#include <d3dcommon.h>
#include <wrl/client.h>
#include <initializer_list>

// What to change, see HoloShader.
struct HoloLook {
    int color = 1;                      // the reticle's color in Rust: 0 red, 1 green, 2 cyan, 3 blue
    unsigned rgb = 0;                   // the new color, 0xRRGGBB
    int strength = 75;                  // 0..100, higher also takes fainter pixels
    int thick = 0;                      // above 0: this many pixels thicker on a 1440p screen, below 0: thinner, -6 is a hairline
    float filter[3][3] = { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } };    // Windows' color filter that is on right now
    bool operator==(const HoloLook&) const = default;
};

// What the shaders are told, in the layout of their cbuffer.
struct HoloNumbers { float lean[3], scale, into[3], size, undo[3][4], faint, clear, full, pure, thick, known, lead, thin; };
HoloNumbers HoloNumbersFor(const HoloLook& look, int size, float scale, bool known, float lead);

// The same shaders for the compute queue, see HoloCompute. Null if they don't compile or stop was set while waiting for them.
enum HoloPass { HoloClean, HoloSplit, HoloMarks, HoloRows, HoloPlace, HoloPace, HoloWidenX, HoloWidenY, HoloMix, HoloPasses };
ID3DBlob* HoloComputeCode(HoloPass pass, HANDLE stop);

// Remaps the holosight's color in a square picture, on the graphics card. Every pixel is taken apart into the scenery
// and the reticle's light on top of it, and the light gets the new color. So soft edges stay soft, and a pixel without
// that light stays exactly as it was. It doesn't look for a shape.
// Only the reticle and a small margin are drawn, everything else is see-through: our picture is always a little late, and
// a late copy of the scenery would trail behind the game. The new color goes where the reticle is moving to, and
// the margin grows when it moves in jerks, so the old color doesn't peek out.
class HoloShader {
public:
    static int SizeFor(int screenHeight);                               // side of the square
    // Compiles the shaders once for the whole program, on a quiet background thread. Returns at once, call it as often as you like.
    static void Warm();
    // Waits for that if it isn't done yet. False if it failed or stop was set meanwhile.
    bool Create(ID3D11Device* device, ID3D11DeviceContext* context, HANDLE stop = nullptr);
    bool SetSize(int size, int screenHeight);
    ID3D11Texture2D* Input() const { return in_.Get(); }                // BGRA, size x size: put the picture here
    // lead: how many pictures later this one is seen. The reticle is drawn where it will be by then.
    void Draw(const HoloLook& look, ID3D11RenderTargetView* out, float lead = 1);       // premultiplied, clear where there is no reticle
    void Forget() { known_ = false; }                                   // the next picture doesn't follow the last one
    // How many pixels clearly had the reticle's color, a picture or two ago. -1 = not known yet.
    int Seen();
    // How long the graphics card took for one of the last pictures, once for each one measured. False = nothing new. Never waits.
    bool GpuTime(double& ms);

private:
    template <class T> using Ptr = Microsoft::WRL::ComPtr<T>;
    struct Layer { Ptr<ID3D11Texture2D> tex; Ptr<ID3D11RenderTargetView> to; Ptr<ID3D11ShaderResourceView> from; };
    struct Clock { Ptr<ID3D11Query> valid, from, to; bool asked = false; };
    void Pass(ID3D11PixelShader* ps, ID3D11RenderTargetView* to, std::initializer_list<ID3D11ShaderResourceView*> from);
    Ptr<ID3D11Device> device_;
    Ptr<ID3D11DeviceContext> context_;
    Ptr<ID3D11VertexShader> vs_;
    Ptr<ID3D11PixelShader> clean_, split_, count_, marks_, where_, pace_, widenX_, widenY_, mix_;
    Ptr<ID3D11Buffer> settings_;
    Ptr<ID3D11Query> query_;
    Clock clocks_[4];
    unsigned drawn_ = 0;
    Ptr<ID3D11Texture2D> in_;
    Ptr<ID3D11ShaderResourceView> inView_;
    Layer cleaned_, parts_, dummy_, marked_, place_, moved_, before_, wideX_, wideY_;
    int size_ = 0, seen_ = -1;
    float scale_ = 1;
    bool asked_ = false, known_ = false;
};