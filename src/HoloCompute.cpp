#define NOMINMAX
#include "HoloCompute.h"
#include <d3dcompiler.h>
#include <dxgi1_4.h>
#include <algorithm>
#include <cstring>

using Microsoft::WRL::ComPtr;

namespace {
constexpr UINT kSlots = 7;                              // per pass: what it reads (t0 to t5), then what it writes
constexpr D3D12_RESOURCE_STATES kRead = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, kWrite = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
constexpr UINT kTimes = 256;                            // where the two times are in the buffer that comes back

// Loaded when needed, so the app still starts on a Windows without them.
template <class F> F Load(const wchar_t* dll, const char* name) {
    const HMODULE m = LoadLibraryExW(dll, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    return m ? reinterpret_cast<F>(GetProcAddress(m, name)) : nullptr;
}

// The slow part of a start, kept until the app closes so every start after the first is quick. Only the holo's thread uses it.
struct Kept {
    LUID card{};
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12RootSignature> root;
    ComPtr<ID3D12PipelineState> code[HoloPasses];
};
Kept& Keep() { static Kept* const k = new Kept; return *k; }       // never deleted: the driver may be gone by then

D3D12_RESOURCE_DESC BufferDesc(UINT64 bytes) {
    return { D3D12_RESOURCE_DIMENSION_BUFFER, 0, bytes, 1, 1, 1, DXGI_FORMAT_UNKNOWN, { 1, 0 }, D3D12_TEXTURE_LAYOUT_ROW_MAJOR, D3D12_RESOURCE_FLAG_NONE };
}
}

bool HoloCompute::MakeBuffer(Buffer& b, bool empty) {
    const CD3D11_TEXTURE2D_DESC d(DXGI_FORMAT_R8G8B8A8_UNORM, (UINT)size_, (UINT)size_, 1, 1, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET | D3D11_BIND_UNORDERED_ACCESS,
                                  D3D11_USAGE_DEFAULT, 0, 1, 0, D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_SHARED_NTHANDLE);
    if (FAILED(d11_->CreateTexture2D(&d, nullptr, &b.tex))) return false;
    ComPtr<ID3D11RenderTargetView> to;
    const float none[4] = {};
    if (FAILED(d11_->CreateRenderTargetView(b.tex.Get(), nullptr, &to))) return false;
    context_->ClearRenderTargetView(to.Get(), none);
    if (FAILED(manager_->AddBufferFromResource(b.tex.Get(), &b.shown))) return false;
    if (empty) return true;
    ComPtr<IDXGIResource1> r;
    Handle h;
    return SUCCEEDED(b.tex.As(&r)) && SUCCEEDED(r->CreateSharedHandle(nullptr, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE, nullptr, &h.h)) && SUCCEEDED(device_->OpenSharedHandle(h.h, IID_PPV_ARGS(&b.res)));
}

bool HoloCompute::Create(ID3D11Device* device, ID3D11DeviceContext* context, int size, int screenHeight, HANDLE stop) {
    Close();
    size_ = size;
    scale_ = screenHeight / 1440.0f;
    d11_ = device;
    const auto make12 = Load<PFN_D3D12_CREATE_DEVICE>(L"d3d12.dll", "D3D12CreateDevice");
    const auto pack = Load<PFN_D3D12_SERIALIZE_ROOT_SIGNATURE>(L"d3d12.dll", "D3D12SerializeRootSignature");
    const auto makePresent = Load<HRESULT(WINAPI*)(IUnknown*, REFIID, void**)>(L"dcomp.dll", "CreatePresentationFactory");
    const auto makeSurface = Load<HRESULT(WINAPI*)(DWORD, SECURITY_ATTRIBUTES*, HANDLE*)>(L"dcomp.dll", "DCompositionCreateSurfaceHandle");
    if (!make12 || !pack || !makePresent || !makeSurface) return false;

    // The way to the screen first, because that is what older versions of Windows don't have.
    ComPtr<IPresentationFactory> factory;
    ComPtr<IDXGIDevice> dxgi;
    if (FAILED(device->QueryInterface(IID_PPV_ARGS(&dxgi))) || FAILED(context->QueryInterface(IID_PPV_ARGS(&context_)))
        || FAILED(makePresent(device, IID_PPV_ARGS(&factory))) || !factory->IsPresentationSupported() || FAILED(factory->CreatePresentationManager(&manager_))
        || FAILED(makeSurface(COMPOSITIONOBJECT_ALL_ACCESS, nullptr, &share_.h)) || FAILED(manager_->CreatePresentationSurface(share_.h, &target_))
        || FAILED(DCompositionCreateDevice(dxgi.Get(), IID_PPV_ARGS(&comp_))) || FAILED(comp_->CreateSurfaceFromHandle(share_.h, &surface_))) return false;
    const RECT all{ 0, 0, size, size };
    if (FAILED(target_->SetAlphaMode(DXGI_ALPHA_MODE_PREMULTIPLIED)) || FAILED(target_->SetColorSpace(DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709)) || FAILED(target_->SetSourceRect(&all))) return false;

    ComPtr<IDXGIAdapter> adapter;
    DXGI_ADAPTER_DESC card{};
    if (FAILED(dxgi->GetAdapter(&adapter)) || FAILED(adapter->GetDesc(&card))) return false;
    Kept& kept = Keep();
    if (!kept.device || std::memcmp(&kept.card, &card.AdapterLuid, sizeof(LUID)) != 0 || FAILED(kept.device->GetDeviceRemovedReason())) {
        kept = {};
        if (FAILED(make12(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&kept.device)))) return false;
        kept.card = card.AdapterLuid;
    }
    device_ = kept.device;
    const D3D12_COMMAND_QUEUE_DESC q{ D3D12_COMMAND_LIST_TYPE_COMPUTE, D3D12_COMMAND_QUEUE_PRIORITY_HIGH, D3D12_COMMAND_QUEUE_FLAG_NONE, 0 };
    if (FAILED(device_->CreateCommandQueue(&q, IID_PPV_ARGS(&queue_))) || FAILED(device_->CreateCommandAllocator(q.Type, IID_PPV_ARGS(&memory_)))
        || FAILED(device_->CreateCommandList(0, q.Type, memory_.Get(), nullptr, IID_PPV_ARGS(&list_))) || FAILED(list_->Close())
        || FAILED(device_->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&done_)))) return false;
    event_.h = CreateEventW(nullptr, FALSE, FALSE, nullptr);

    // Windows hands the picture over on the other queue. This tells ours when it is complete.
    ComPtr<ID3D11Device5> five;
    Handle h;
    if (!event_.h || FAILED(device->QueryInterface(IID_PPV_ARGS(&five))) || FAILED(five->CreateFence(0, D3D11_FENCE_FLAG_SHARED, IID_PPV_ARGS(&ready11_)))
        || FAILED(ready11_->CreateSharedHandle(nullptr, GENERIC_ALL, nullptr, &h.h)) || FAILED(device_->OpenSharedHandle(h.h, IID_PPV_ARGS(&ready_)))) return false;

    const D3D12_DESCRIPTOR_RANGE ranges[] = { { D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 6, 0, 0, 0 }, { D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 1, 0, 0, 6 } };
    D3D12_ROOT_PARAMETER params[2]{};
    params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
    params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[1].DescriptorTable = { 2, ranges };
    D3D12_STATIC_SAMPLER_DESC smooth{};
    smooth.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
    smooth.AddressU = smooth.AddressV = smooth.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    smooth.MaxLOD = D3D12_FLOAT32_MAX;
    const D3D12_ROOT_SIGNATURE_DESC rd{ 2, params, 1, &smooth, D3D12_ROOT_SIGNATURE_FLAG_NONE };
    ComPtr<ID3DBlob> sig, err;
    if (!kept.root && (FAILED(pack(&rd, D3D_ROOT_SIGNATURE_VERSION_1, &sig, &err)) || FAILED(device_->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(), IID_PPV_ARGS(&kept.root))))) return false;
    root_ = kept.root;
    for (int i = 0; i < HoloPasses; code_[i] = kept.code[i], ++i) {
        if (kept.code[i]) continue;
        if (stop && WaitForSingleObject(stop, 0) == WAIT_OBJECT_0) return false;
        ID3DBlob* code = HoloComputeCode((HoloPass)i, stop);
        if (!code) return false;
        D3D12_COMPUTE_PIPELINE_STATE_DESC p{};
        p.pRootSignature = root_.Get();
        p.CS = { code->GetBufferPointer(), code->GetBufferSize() };
        if (FAILED(device_->CreateComputePipelineState(&p, IID_PPV_ARGS(&kept.code[i])))) return false;
    }

    const D3D12_HEAP_PROPERTIES normal{ D3D12_HEAP_TYPE_DEFAULT, D3D12_CPU_PAGE_PROPERTY_UNKNOWN, D3D12_MEMORY_POOL_UNKNOWN, 0, 0 },
                                up{ D3D12_HEAP_TYPE_UPLOAD, D3D12_CPU_PAGE_PROPERTY_UNKNOWN, D3D12_MEMORY_POOL_UNKNOWN, 0, 0 },
                                down{ D3D12_HEAP_TYPE_READBACK, D3D12_CPU_PAGE_PROPERTY_UNKNOWN, D3D12_MEMORY_POOL_UNKNOWN, 0, 0 };
    const struct { DXGI_FORMAT f; int w, h; } kinds[Layers] = { { DXGI_FORMAT_B8G8R8A8_UNORM, size, size }, { DXGI_FORMAT_R16G16B16A16_FLOAT, size, size }, { DXGI_FORMAT_R16G16B16A16_FLOAT, size, size },
        { DXGI_FORMAT_R8G8B8A8_UNORM, size, size }, { DXGI_FORMAT_R32G32B32A32_FLOAT, 1, size }, { DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 1 }, { DXGI_FORMAT_R32G32B32A32_FLOAT, 2, 1 },
        { DXGI_FORMAT_R32G32B32A32_FLOAT, 2, 1 }, { DXGI_FORMAT_R8G8B8A8_UNORM, size, size }, { DXGI_FORMAT_R8G8B8A8_UNORM, size, size } };
    for (int i = 0; i < Layers; ++i) {
        const D3D12_RESOURCE_DESC d{ D3D12_RESOURCE_DIMENSION_TEXTURE2D, 0, (UINT64)kinds[i].w, (UINT)kinds[i].h, 1, 1, kinds[i].f, { 1, 0 }, D3D12_TEXTURE_LAYOUT_UNKNOWN, i == In ? D3D12_RESOURCE_FLAG_NONE : D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS };
        if (FAILED(device_->CreateCommittedResource(&normal, D3D12_HEAP_FLAG_NONE, &d, D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&layers_[i].res)))) return false;
        layers_[i].now = D3D12_RESOURCE_STATE_COMMON;
    }
    const D3D12_RESOURCE_DESC nd = BufferDesc(256), bd = BufferDesc(512);
    const D3D12_RANGE nothing{ 0, 0 };
    if (FAILED(device_->CreateCommittedResource(&up, D3D12_HEAP_FLAG_NONE, &nd, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&numbers_))) || FAILED(numbers_->Map(0, &nothing, (void**)&numbersAt_))
        || FAILED(device_->CreateCommittedResource(&down, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&back_))) || FAILED(back_->Map(0, nullptr, (void**)&backAt_))) return false;
    const D3D12_QUERY_HEAP_DESC cd{ D3D12_QUERY_HEAP_TYPE_TIMESTAMP, 2, 0 };       // only for the numbers on the page
    if (FAILED(queue_->GetTimestampFrequency(&perSecond_)) || FAILED(device_->CreateQueryHeap(&cd, IID_PPV_ARGS(&clock_)))) { clock_.Reset(); perSecond_ = 0; }

    for (Buffer& b : out_) if (!MakeBuffer(b, false)) return false;
    if (!MakeBuffer(empty_, true)) return false;
    context_->Flush();

    // What every pass reads and writes never changes, except for the last one, which has a set for each buffer.
    static constexpr int none = -1, reads[HoloPasses][6] = { { In, none, none, none, none, none }, { Cleaned, none, none, none, none, none }, { Cleaned, Parts, none, none, none, none },
        { Cleaned, Parts, Marked, none, none, none }, { Rows, none, none, none, none, none }, { Place, Before, none, none, none, none }, { Moved, none, Marked, none, none, none },
        { Moved, none, WideX, none, none, none }, { Cleaned, Parts, Marked, WideY, Moved, Before } };
    static constexpr int writes[HoloPasses] = { Cleaned, Parts, Marked, Rows, Place, Moved, WideX, WideY, none };
    const D3D12_DESCRIPTOR_HEAP_DESC vd{ D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, (HoloPasses - 1 + kBuffers) * kSlots, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0 };
    if (FAILED(device_->CreateDescriptorHeap(&vd, IID_PPV_ARGS(&views_)))) return false;
    step_ = device_->GetDescriptorHandleIncrementSize(vd.Type);
    for (UINT set = 0; set < HoloPasses - 1 + kBuffers; ++set) {
        const int pass = std::min((int)set, (int)HoloMix);
        for (UINT i = 0; i < kSlots; ++i) {
            const D3D12_CPU_DESCRIPTOR_HANDLE at{ views_->GetCPUDescriptorHandleForHeapStart().ptr + (SIZE_T)(set * kSlots + i) * step_ };
            if (i == 6) device_->CreateUnorderedAccessView(pass == HoloMix ? out_[set - HoloMix].res.Get() : layers_[writes[pass]].res.Get(), nullptr, nullptr, at);
            else if (reads[pass][i] != none) device_->CreateShaderResourceView(layers_[reads[pass][i]].res.Get(), nullptr, at);
            else {
                D3D12_SHADER_RESOURCE_VIEW_DESC n{};
                n.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
                n.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
                n.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
                n.Texture2D.MipLevels = 1;
                device_->CreateShaderResourceView(nullptr, &n, at);
            }
        }
    }
    return true;
}

void HoloCompute::To(Layer& l, D3D12_RESOURCE_STATES state) {
    if (l.now == state) return;
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition = { l.res.Get(), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, l.now, state };
    list_->ResourceBarrier(1, &b);
    l.now = state;
}

// target: the layer it writes, which is readable afterwards, or -1 for the buffer that goes to the screen.
void HoloCompute::Run(HoloPass pass, int target, UINT x, UINT y) {
    if (target >= 0) To(layers_[target], kWrite);
    D3D12_GPU_DESCRIPTOR_HANDLE at = views_->GetGPUDescriptorHandleForHeapStart();
    at.ptr += (UINT64)(pass + (target < 0 ? at_ : 0)) * kSlots * step_;
    list_->SetPipelineState(code_[pass].Get());
    list_->SetComputeRootDescriptorTable(1, at);
    list_->Dispatch(x, y, 1);
    if (target >= 0) To(layers_[target], kRead);
}

bool HoloCompute::Finish() {
    ID3D12CommandList* const l = list_.Get();
    if (FAILED(list_->Close())) return false;
    queue_->ExecuteCommandLists(1, &l);
    if (FAILED(queue_->Signal(done_.Get(), ++doneAt_)) || FAILED(done_->SetEventOnCompletion(doneAt_, event_.h))) return false;
    return WaitForSingleObject(event_.h, 500) == WAIT_OBJECT_0 && done_->GetCompletedValue() == doneAt_;       // after a driver crash it is the largest number
}

bool HoloCompute::Draw(IDXGIResource* screen, int x, int y, const HoloLook& look, float lead) {
    if (!views_) return false;
    at_ = -1;
    for (int i = 0; i < kBuffers && at_ < 0; ++i) {
        boolean free = FALSE;
        if (SUCCEEDED(out_[i].shown->IsAvailable(&free)) && free) at_ = i;
    }
    if (at_ < 0) return true;                           // Show says when that goes on for too long
    if (screen) {
        ComPtr<ID3D11Texture2D> tex;
        if (FAILED(screen->QueryInterface(IID_PPV_ARGS(&tex)))) return false;
        if (tex.Get() != seenScreen_ || !screen_) {
            ComPtr<IDXGIResource1> r;
            Handle h;
            screen_.Reset();
            if (FAILED(tex.As(&r)) || FAILED(r->CreateSharedHandle(nullptr, DXGI_SHARED_RESOURCE_READ, nullptr, &h.h)) || FAILED(device_->OpenSharedHandle(h.h, IID_PPV_ARGS(&screen_)))) return false;
            seenScreen_ = tex.Get();
        }
        if (FAILED(context_->Signal(ready11_.Get(), ++readyAt_))) return false;
        context_->Flush();
        if (FAILED(queue_->Wait(ready_.Get(), readyAt_))) return false;
    }
    const HoloNumbers n = HoloNumbersFor(look, size_, scale_, known_, lead);
    std::memcpy(numbersAt_, &n, sizeof(n));

    if (FAILED(memory_->Reset()) || FAILED(list_->Reset(memory_.Get(), nullptr))) return false;
    if (clock_) list_->EndQuery(clock_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 0);
    if (screen) {
        To(layers_[In], D3D12_RESOURCE_STATE_COPY_DEST);
        D3D12_TEXTURE_COPY_LOCATION to{}, from{};
        to.pResource = layers_[In].res.Get();
        from.pResource = screen_.Get();                 // Type 0 of both: one whole subresource
        const D3D12_BOX box{ (UINT)x, (UINT)y, 0, (UINT)(x + size_), (UINT)(y + size_), 1 };
        list_->CopyTextureRegion(&to, 0, 0, 0, &from, &box);
    }
    To(layers_[In], kRead);
    To(layers_[Before], kRead);
    ID3D12DescriptorHeap* const heap = views_.Get();
    list_->SetDescriptorHeaps(1, &heap);
    list_->SetComputeRootSignature(root_.Get());
    list_->SetComputeRootConstantBufferView(0, numbers_->GetGPUVirtualAddress());
    const UINT g = (UINT)(size_ + 7) / 8;
    Run(HoloClean, Cleaned, g, g);
    Run(HoloSplit, Parts, g, g);
    Run(HoloMarks, Marked, g, g);
    Run(HoloRows, Rows, (UINT)(size_ + 63) / 64, 1);
    Run(HoloPlace, Place, 1, 1);
    Run(HoloPace, Moved, 1, 1);
    Run(HoloWidenX, WideX, g, g);
    Run(HoloWidenY, WideY, g, g);
    Run(HoloMix, -1, g, g);
    To(layers_[Moved], D3D12_RESOURCE_STATE_COPY_SOURCE);
    To(layers_[Before], D3D12_RESOURCE_STATE_COPY_DEST);
    list_->CopyResource(layers_[Before].res.Get(), layers_[Moved].res.Get());
    To(layers_[Place], D3D12_RESOURCE_STATE_COPY_SOURCE);
    D3D12_TEXTURE_COPY_LOCATION to{}, from{};
    to.pResource = back_.Get();
    to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    to.PlacedFootprint.Footprint = { DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 1, 1, 256 };
    from.pResource = layers_[Place].res.Get();
    list_->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
    if (clock_) {
        list_->EndQuery(clock_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 1);
        list_->ResolveQueryData(clock_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 0, 2, back_.Get(), kTimes);
    }
    if (!Finish()) return false;
    known_ = true;
    float place[4];
    std::memcpy(place, backAt_, sizeof(place));
    seen_ = (int)place[2];
    if (clock_) {
        UINT64 t[2];
        std::memcpy(t, backAt_ + kTimes, sizeof(t));
        ms_ = t[1] > t[0] ? (t[1] - t[0]) * 1000.0 / perSecond_ : 0;
    }
    return true;
}

bool HoloCompute::Show() {
    if (at_ < 0) return ++full_ < 200;                  // all buffers still wait for the screen
    full_ = 0;
    const bool ok = SUCCEEDED(target_->SetBuffer(out_[at_].shown.Get())) && SUCCEEDED(manager_->Present());
    at_ = -1;
    return ok;
}

void HoloCompute::Clear() {
    boolean free = FALSE;
    if (empty_.shown && SUCCEEDED(empty_.shown->IsAvailable(&free)) && free && SUCCEEDED(target_->SetBuffer(empty_.shown.Get()))) manager_->Present();
}

void HoloCompute::Close() {
    if (queue_ && done_ && event_.h && SUCCEEDED(queue_->Signal(done_.Get(), ++doneAt_)) && SUCCEEDED(done_->SetEventOnCompletion(doneAt_, event_.h))) WaitForSingleObject(event_.h, 500);
    for (Buffer& b : out_) b = {};
    empty_ = {};
    for (Layer& l : layers_) l = {};
    for (auto& c : code_) c.Reset();
    surface_.Reset(); comp_.Reset(); target_.Reset(); manager_.Reset();
    clock_.Reset(); screen_.Reset(); back_.Reset(); numbers_.Reset(); views_.Reset(); root_.Reset();
    list_.Reset(); memory_.Reset(); ready_.Reset(); done_.Reset(); queue_.Reset(); device_.Reset();
    ready11_.Reset(); context_.Reset(); d11_.Reset();
    event_.Reset(); share_.Reset();
    seenScreen_ = nullptr; numbersAt_ = nullptr; backAt_ = nullptr;
    readyAt_ = doneAt_ = perSecond_ = 0;
    size_ = seen_ = full_ = 0;
    at_ = -1;
    ms_ = 0;
    known_ = false;
}
