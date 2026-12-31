#pragma once
#include <d3d11_4.h>
#include <d3d12.h>
#include <dcomp.h>
#include <presentation.h>
#include <functional>
#include "HoloShader.h"

// HoloShader's work on the graphics card's compute queue, which a busy game doesn't hold up. With Rust open the normal queue
// let one picture in twenty wait 10 ms or more, which is one or two pictures late; here it is under 1 ms.
// The colors are the same. The finished patch goes to the screen through Windows' presentation manager, because a normal swap chain needs the
// other queue. That exists since Windows 11; Create says no on older ones, and HoloShader is used instead.
class HoloCompute {
public:
    bool Create(ID3D11Device* device, ID3D11DeviceContext* context, int size, int screenHeight, HANDLE stop);
    // Draws one picture and waits until it is done. screen: the whole screen's picture, null = the last one again. x, y: the patch in it.
    bool Draw(IDXGIResource* screen, int x, int y, const HoloLook& look, float lead);
    // Puts the drawn picture on the screen. False = the screen doesn't take pictures anymore.
    bool Show();
    void Clear();                                       // an empty picture
    IUnknown* Surface() const { return surface_.Get(); }        // the content for a visual of `comp`
    IDCompositionDevice* Composition() const { return comp_.Get(); }
    void Forget() { known_ = false; }
    int Seen() const { return seen_; }                  // of the last picture
    bool GpuTime(double& ms) { ms = ms_; return ms_ > 0; }
    void Close();
    ID3D12Resource* Drawn() const { return at_ >= 0 ? out_[at_].res.Get() : nullptr; }      // for tests
    ID3D12CommandQueue* Queue() const { return queue_.Get(); }

private:
    template <class T> using Ptr = Microsoft::WRL::ComPtr<T>;
    struct Layer { Ptr<ID3D12Resource> res; D3D12_RESOURCE_STATES now = D3D12_RESOURCE_STATE_COMMON; };
    struct Buffer { Ptr<ID3D11Texture2D> tex; Ptr<ID3D12Resource> res; Ptr<IPresentationBuffer> shown; };
    enum { In, Cleaned, Parts, Marked, Rows, Place, Moved, Before, WideX, WideY, Layers };
    static constexpr int kBuffers = 4;                  // and one more that stays empty
    bool MakeBuffer(Buffer& b, bool empty);
    void To(Layer& l, D3D12_RESOURCE_STATES state);
    void Run(HoloPass pass, int target, UINT x, UINT y);
    bool Finish();
    Ptr<ID3D11Device> d11_;
    Ptr<ID3D11DeviceContext4> context_;
    Ptr<ID3D11Fence> ready11_;
    Ptr<ID3D12Device> device_;
    Ptr<ID3D12CommandQueue> queue_;
    Ptr<ID3D12CommandAllocator> memory_;
    Ptr<ID3D12GraphicsCommandList> list_;
    Ptr<ID3D12Fence> ready_, done_;
    Ptr<ID3D12RootSignature> root_;
    Ptr<ID3D12PipelineState> code_[HoloPasses];
    Ptr<ID3D12DescriptorHeap> views_;
    Ptr<ID3D12Resource> numbers_, back_, screen_;
    Ptr<ID3D12QueryHeap> clock_;
    Ptr<IPresentationManager> manager_;
    Ptr<IPresentationSurface> target_;
    Ptr<IDCompositionDevice> comp_;
    Ptr<IUnknown> surface_;
    struct Handle { HANDLE h = nullptr; ~Handle() { Reset(); } void Reset() { if (h) CloseHandle(h); h = nullptr; } } event_, share_;
    Layer layers_[Layers];
    Buffer out_[kBuffers], empty_;
    ID3D11Texture2D* seenScreen_ = nullptr;             // which texture screen_ is, only compared
    unsigned char *numbersAt_ = nullptr;
    const unsigned char* backAt_ = nullptr;
    UINT64 readyAt_ = 0, doneAt_ = 0, perSecond_ = 0;
    UINT step_ = 0;
    int size_ = 0, seen_ = 0, at_ = -1, full_ = 0;
    float scale_ = 1;
    double ms_ = 0;
    bool known_ = false;
};
