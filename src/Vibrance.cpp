#define NOMINMAX
#include "Vibrance.h"
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace {

// ---------------------------------------------------------------- NVAPI ----
// NVAPI exposes everything through nvapi_QueryInterface(id). These ids are the
// long-standing ones used by NVIDIA's own SDK for the functions below.
using NvQueryInterface = void* (__cdecl*)(unsigned int);
using NvInitialize     = int (__cdecl*)();
using NvUnload         = int (__cdecl*)();
using NvEnumDisplay    = int (__cdecl*)(unsigned int, void**);
using NvDisplayName    = int (__cdecl*)(void*, char*);   // char[64]
struct NvDvcInfo { unsigned int version; int currentLevel; int minLevel; int maxLevel; };
using NvGetDvcInfo     = int (__cdecl*)(void*, unsigned int, NvDvcInfo*);
using NvSetDvcLevel    = int (__cdecl*)(void*, unsigned int, int);

constexpr unsigned kNvInitialize         = 0x0150E828;
constexpr unsigned kNvUnload             = 0xD22BDD7E;
constexpr unsigned kNvEnumDisplayHandle  = 0x9ABDD40D;
constexpr unsigned kNvGetDisplayName     = 0x22A78B05;
constexpr unsigned kNvGetDVCInfo         = 0x4085DE45;
constexpr unsigned kNvSetDVCLevel        = 0x172409B4;

// ------------------------------------------------------------------ ADL ----
constexpr int ADL_MAX_PATH = 256;
constexpr int ADL_DISPLAY_COLOR_SATURATION = 1 << 2;
constexpr int ADL_DISPLAY_DISPLAYINFO_DISPLAYCONNECTED = 0x1;
constexpr int ADL_DISPLAY_DISPLAYINFO_DISPLAYMAPPED = 0x2;

struct AdapterInfo {
    int iSize;
    int iAdapterIndex;
    char strUDID[ADL_MAX_PATH];
    int iBusNumber;
    int iDeviceNumber;
    int iFunctionNumber;
    int iVendorID;
    char strAdapterName[ADL_MAX_PATH];
    char strDisplayName[ADL_MAX_PATH];
    int iPresent;
    int iExist;
    char strDriverPath[ADL_MAX_PATH];
    char strDriverPathExt[ADL_MAX_PATH];
    char strPNPString[ADL_MAX_PATH];
    int iOSDisplayIndex;
};
struct ADLDisplayID {
    int iDisplayLogicalIndex;
    int iDisplayPhysicalIndex;
    int iDisplayLogicalAdapterIndex;
    int iDisplayPhysicalAdapterIndex;
};
struct ADLDisplayInfo {
    ADLDisplayID displayID;
    int iDisplayControllerIndex;
    char strDisplayName[ADL_MAX_PATH];
    char strDisplayManufacturerName[ADL_MAX_PATH];
    int iDisplayType;
    int iDisplayOutputType;
    int iDisplayConnector;
    int iDisplayInfoMask;
    int iDisplayInfoValue;
};

using AdlMallocCb     = void* (__stdcall*)(int);
using AdlCreate       = int (*)(AdlMallocCb, int, void**);
using AdlDestroy      = int (*)(void*);
using AdlNumAdapters  = int (*)(void*, int*);
using AdlAdapterInfo  = int (*)(void*, AdapterInfo*, int);
using AdlDisplayInfo  = int (*)(void*, int, int*, ADLDisplayInfo**, int);
using AdlColorGet     = int (*)(void*, int, int, int, int*, int*, int*, int*, int*);
using AdlColorSet     = int (*)(void*, int, int, int, int);

void* __stdcall AdlAlloc(int size) { return std::malloc((size_t)size); }

// ----------------------------------------------------------------- ADLX ----
// Minimal declarations matching the vtable order of AMD's ADLX SDK (MIT licensed,
// github.com/GPUOpen-LibrariesAndSDKs/ADLX). Only slot order matters; methods we
// never call are declared with placeholder signatures to occupy their slot.
namespace adlx {
using Result = int;
inline bool Ok(Result r) { return r == 0 || r == 1 || r == 2; }   // OK, ALREADY_ENABLED, ALREADY_INITIALIZED
struct IntRange { int minValue, maxValue, step; };

struct IInterface {
    virtual long   __stdcall Acquire() = 0;
    virtual long   __stdcall Release() = 0;
    virtual Result __stdcall QueryInterface(const wchar_t*, void**) = 0;
};
struct IDisplay : IInterface {};   // we only pass it around

struct IDisplayList : IInterface {
    virtual unsigned __stdcall Size() = 0;
    virtual bool     __stdcall Empty() = 0;
    virtual unsigned __stdcall Begin() = 0;
    virtual unsigned __stdcall End() = 0;
    virtual Result   __stdcall AtGeneric(unsigned, IInterface**) = 0;
    virtual Result   __stdcall Clear() = 0;
    virtual Result   __stdcall Remove_Back() = 0;
    virtual Result   __stdcall Add_BackGeneric(IInterface*) = 0;
    virtual Result   __stdcall At(unsigned, IDisplay**) = 0;
    virtual Result   __stdcall Add_Back(IDisplay*) = 0;
};

struct ICustomColor : IInterface {
    virtual Result __stdcall IsHueSupported(bool*) = 0;
    virtual Result __stdcall GetHueRange(IntRange*) = 0;
    virtual Result __stdcall GetHue(int*) = 0;
    virtual Result __stdcall SetHue(int) = 0;
    virtual Result __stdcall IsSaturationSupported(bool*) = 0;
    virtual Result __stdcall GetSaturationRange(IntRange*) = 0;
    virtual Result __stdcall GetSaturation(int*) = 0;
    virtual Result __stdcall SetSaturation(int) = 0;
};

struct IDisplayServices : IInterface {
    virtual Result __stdcall GetNumberOfDisplays(unsigned*) = 0;
    virtual Result __stdcall GetDisplays(IDisplayList**) = 0;
    virtual Result __stdcall Get3DLUT(IDisplay*, void**) = 0;
    virtual Result __stdcall GetGamut(IDisplay*, void**) = 0;
    virtual Result __stdcall GetGamma(IDisplay*, void**) = 0;
    virtual Result __stdcall GetDisplayChangedHandling(void**) = 0;
    virtual Result __stdcall GetFreeSync(IDisplay*, void**) = 0;
    virtual Result __stdcall GetVirtualSuperResolution(IDisplay*, void**) = 0;
    virtual Result __stdcall GetGPUScaling(IDisplay*, void**) = 0;
    virtual Result __stdcall GetScalingMode(IDisplay*, void**) = 0;
    virtual Result __stdcall GetIntegerScaling(IDisplay*, void**) = 0;
    virtual Result __stdcall GetColorDepth(IDisplay*, void**) = 0;
    virtual Result __stdcall GetPixelFormat(IDisplay*, void**) = 0;
    virtual Result __stdcall GetCustomColor(IDisplay*, ICustomColor**) = 0;
};

struct ISystem {   // not derived from IInterface
    virtual Result __stdcall HybridGraphicsType(int*) = 0;
    virtual Result __stdcall GetGPUs(void**) = 0;
    virtual Result __stdcall QueryInterface(const wchar_t*, void**) = 0;
    virtual Result __stdcall GetDisplaysServices(IDisplayServices**) = 0;
};

using QueryFullVersionFn = Result (__cdecl*)(unsigned long long*);
using InitializeFn       = Result (__cdecl*)(unsigned long long, ISystem**);
using TerminateFn        = Result (__cdecl*)();
} // namespace adlx

std::wstring Widen(const char* s) {
    int n = MultiByteToWideChar(CP_ACP, 0, s, -1, nullptr, 0);
    if (n <= 1) return {};
    std::wstring w((size_t)n - 1, L'\0');
    MultiByteToWideChar(CP_ACP, 0, s, -1, w.data(), n);
    return w;
}

template <class T> T Fn(void* p) { return reinterpret_cast<T>(p); }

} // namespace

void HardwareVibrance::Init(bool assumeDefaults) {
    Shutdown();
    InitNvidia();
    if (!InitAdlx())   // modern AMD drivers (RDNA3+) only expose displays through ADLX
        InitAmd();
    if (assumeDefaults)
        for (auto& t : targets_) t.origV = t.defV;
}

bool HardwareVibrance::InitAdlx() {
    HMODULE mod = LoadLibraryW(L"amdadlx64.dll");
    if (!mod) return false;
    auto queryVer  = reinterpret_cast<adlx::QueryFullVersionFn>(GetProcAddress(mod, "ADLXQueryFullVersion"));
    auto init      = reinterpret_cast<adlx::InitializeFn>(GetProcAddress(mod, "ADLXInitialize"));
    auto terminate = reinterpret_cast<adlx::TerminateFn>(GetProcAddress(mod, "ADLXTerminate"));
    unsigned long long ver = 0;
    adlx::ISystem* sys = nullptr;
    if (!queryVer || !init || !terminate || !adlx::Ok(queryVer(&ver)) || !adlx::Ok(init(ver, &sys)) || !sys) {
        FreeLibrary(mod);
        return false;
    }

    size_t before = targets_.size();
    adlx::IDisplayServices* ds = nullptr;
    adlx::IDisplayList* list = nullptr;
    if (adlx::Ok(sys->GetDisplaysServices(&ds)) && ds && adlx::Ok(ds->GetDisplays(&list)) && list) {
        for (unsigned i = list->Begin(); i != list->End(); ++i) {
            adlx::IDisplay* disp = nullptr;
            if (!adlx::Ok(list->At(i, &disp)) || !disp) continue;
            adlx::ICustomColor* cc = nullptr;
            bool supported = false;
            adlx::IntRange range{};
            int cur = 0;
            if (adlx::Ok(ds->GetCustomColor(disp, &cc)) && cc &&
                adlx::Ok(cc->IsSaturationSupported(&supported)) && supported &&
                adlx::Ok(cc->GetSaturationRange(&range)) && range.maxValue > range.minValue &&
                adlx::Ok(cc->GetSaturation(&cur))) {
                Target t{};
                t.kind = Kind::Adlx;
                t.adlxColor = cc;
                t.adlxDisplay = disp;
                t.minV = range.minValue;
                t.maxV = range.maxValue;
                t.defV = (range.minValue + range.maxValue) / 2;   // AMD: 0..200, 100 = neutral
                t.origV = std::clamp(cur, range.minValue, range.maxValue);
                targets_.push_back(t);
            } else {
                if (cc) cc->Release();
                disp->Release();
            }
        }
        list->Release();
    }
    if (ds) ds->Release();

    if (targets_.size() == before) {
        terminate();
        FreeLibrary(mod);
        return false;
    }
    adlxMod_ = mod;
    adlxTerminate_ = reinterpret_cast<void*>(terminate);
    return true;
}

bool HardwareVibrance::InitNvidia() {
    HMODULE mod = LoadLibraryW(L"nvapi64.dll");
    if (!mod) return false;
    auto qi = reinterpret_cast<NvQueryInterface>(GetProcAddress(mod, "nvapi_QueryInterface"));
    if (!qi) { FreeLibrary(mod); return false; }

    auto init    = reinterpret_cast<NvInitialize>(qi(kNvInitialize));
    auto enumD   = reinterpret_cast<NvEnumDisplay>(qi(kNvEnumDisplayHandle));
    auto getName = reinterpret_cast<NvDisplayName>(qi(kNvGetDisplayName));
    auto getDvc  = reinterpret_cast<NvGetDvcInfo>(qi(kNvGetDVCInfo));
    auto setDvc  = qi(kNvSetDVCLevel);
    auto unload  = qi(kNvUnload);
    if (!init || !enumD || !getDvc || !setDvc || init() != 0) { FreeLibrary(mod); return false; }

    size_t before = targets_.size();
    for (unsigned i = 0; i < 16; ++i) {
        void* h = nullptr;
        if (enumD(i, &h) != 0 || !h) break;
        NvDvcInfo info{};
        info.version = (unsigned)sizeof(NvDvcInfo) | (1u << 16);
        if (getDvc(h, 0, &info) != 0 || info.maxLevel <= info.minLevel) continue;
        Target t{};
        t.kind = Kind::Nvidia;
        t.nvHandle = h;
        char name[64] = {};
        if (getName && getName(h, name) == 0) t.device = Widen(name);
        t.minV = info.minLevel;
        t.maxV = info.maxLevel;
        t.defV = info.minLevel;          // driver level 0 == 50% in the NVIDIA Control Panel
        t.origV = info.currentLevel;
        targets_.push_back(t);
    }
    if (targets_.size() == before) {
        if (unload) reinterpret_cast<NvUnload>(unload)();
        FreeLibrary(mod);
        return false;
    }
    nvMod_ = mod;
    nvSet_ = setDvc;
    nvUnload_ = unload;
    return true;
}

bool HardwareVibrance::InitAmd() {
    HMODULE mod = LoadLibraryW(L"atiadlxx.dll");
    if (!mod) mod = LoadLibraryW(L"atiadlxy.dll");
    if (!mod) return false;

    auto create   = reinterpret_cast<AdlCreate>(GetProcAddress(mod, "ADL2_Main_Control_Create"));
    auto destroy  = reinterpret_cast<AdlDestroy>(GetProcAddress(mod, "ADL2_Main_Control_Destroy"));
    auto numAd    = reinterpret_cast<AdlNumAdapters>(GetProcAddress(mod, "ADL2_Adapter_NumberOfAdapters_Get"));
    auto adInfo   = reinterpret_cast<AdlAdapterInfo>(GetProcAddress(mod, "ADL2_Adapter_AdapterInfo_Get"));
    auto dispInfo = reinterpret_cast<AdlDisplayInfo>(GetProcAddress(mod, "ADL2_Display_DisplayInfo_Get"));
    auto colGet   = reinterpret_cast<AdlColorGet>(GetProcAddress(mod, "ADL2_Display_Color_Get"));
    auto colSet   = reinterpret_cast<AdlColorSet>(GetProcAddress(mod, "ADL2_Display_Color_Set"));
    if (!create || !destroy || !numAd || !adInfo || !dispInfo || !colGet || !colSet) { FreeLibrary(mod); return false; }

    void* ctx = nullptr;
    if (create(AdlAlloc, 1, &ctx) < 0 || !ctx) { FreeLibrary(mod); return false; }

    size_t before = targets_.size();
    int count = 0;
    if (numAd(ctx, &count) >= 0 && count > 0) {
        std::vector<AdapterInfo> adapters((size_t)count);
        for (auto& a : adapters) a.iSize = sizeof(AdapterInfo);
        if (adInfo(ctx, adapters.data(), (int)(sizeof(AdapterInfo) * adapters.size())) >= 0) {
            for (const AdapterInfo& a : adapters) {
                if (!a.iPresent) continue;
                int nd = 0;
                ADLDisplayInfo* di = nullptr;
                if (dispInfo(ctx, a.iAdapterIndex, &nd, &di, 0) < 0 || !di) continue;
                for (int d = 0; d < nd; ++d) {
                    const ADLDisplayInfo& x = di[d];
                    const int need = ADL_DISPLAY_DISPLAYINFO_DISPLAYCONNECTED | ADL_DISPLAY_DISPLAYINFO_DISPLAYMAPPED;
                    if ((x.iDisplayInfoValue & need) != need) continue;
                    if (x.displayID.iDisplayLogicalAdapterIndex != a.iAdapterIndex) continue;  // de-duplicate
                    int cur = 0, def = 0, mn = 0, mx = 0, step = 0;
                    if (colGet(ctx, a.iAdapterIndex, x.displayID.iDisplayLogicalIndex,
                               ADL_DISPLAY_COLOR_SATURATION, &cur, &def, &mn, &mx, &step) < 0) continue;
                    if (mx <= mn) continue;
                    Target t{};
                    t.kind = Kind::Amd;
                    t.adlAdapter = a.iAdapterIndex;
                    t.adlDisplay = x.displayID.iDisplayLogicalIndex;
                    t.device = Widen(a.strDisplayName);
                    t.minV = mn; t.maxV = mx; t.defV = std::clamp(def, mn, mx); t.origV = cur;
                    targets_.push_back(t);
                }
                std::free(di);
            }
        }
    }
    if (targets_.size() == before) {
        destroy(ctx);
        FreeLibrary(mod);
        return false;
    }
    adlMod_ = mod;
    adlCtx_ = ctx;
    adlSet_ = reinterpret_cast<void*>(colSet);
    adlDestroy_ = reinterpret_cast<void*>(destroy);
    return true;
}

bool HardwareVibrance::SetLevel(Target& t, int v) {
    if (t.curV == v) return true;
    int rc = -1;
    if (t.kind == Kind::Nvidia && nvSet_)
        rc = Fn<NvSetDvcLevel>(nvSet_)(t.nvHandle, 0, v);
    else if (t.kind == Kind::Amd && adlSet_)
        rc = Fn<AdlColorSet>(adlSet_)(adlCtx_, t.adlAdapter, t.adlDisplay, ADL_DISPLAY_COLOR_SATURATION, v);
    else if (t.kind == Kind::Adlx && t.adlxColor)
        rc = adlx::Ok(static_cast<adlx::ICustomColor*>(t.adlxColor)->SetSaturation(v)) ? 0 : -1;
    const bool ok = (t.kind == Kind::Nvidia || t.kind == Kind::Adlx) ? rc == 0 : rc >= 0;
    if (ok) t.curV = v;
    return ok;
}

double HardwareVibrance::Apply(int level, const std::wstring& monitor) {
    level = std::clamp(level, 0, 100);

    bool monitorKnown = false;
    if (!monitor.empty())
        for (const auto& t : targets_)
            if (!t.broken && _wcsicmp(t.device.c_str(), monitor.c_str()) == 0) monitorKnown = true;

    bool anyOn = false, anyFailed = false;
    double residual = 1.0;
    for (auto& t : targets_) {
        if (t.broken) continue;
        const bool on = !monitorKnown || _wcsicmp(t.device.c_str(), monitor.c_str()) == 0;
        int v;
        if (!on) {
            v = t.origV;
        } else if (t.kind == Kind::Nvidia) {
            // NVAPI levels only cover 50%..100% of the control-panel slider.
            v = level <= 50 ? t.minV : t.minV + (int)std::lround((t.maxV - t.minV) * (level - 50) / 50.0);
            if (level < 50) residual = level / 50.0;
        } else {
            v = level >= 50 ? t.defV + (int)std::lround((t.maxV - t.defV) * (level - 50) / 50.0)
                            : t.minV + (int)std::lround((t.defV - t.minV) * level / 50.0);
        }
        if (!SetLevel(t, v)) {
            t.broken = true;           // driver refused: fall back to the software filter
            if (on) anyFailed = true;
            continue;
        }
        if (on) anyOn = true;
    }
    if (!anyOn || anyFailed) return SoftwareFactor(level);
    return residual;
}

void HardwareVibrance::Restore() {
    for (auto& t : targets_)
        if (!t.broken) SetLevel(t, t.origV);
}

void HardwareVibrance::Invalidate() {
    for (auto& t : targets_) t.curV = -100000;
}

void HardwareVibrance::Shutdown(bool restore) {
    if (restore && !targets_.empty()) {
        Invalidate();
        Restore();
    }
    for (auto& t : targets_) {
        if (t.adlxColor) static_cast<adlx::ICustomColor*>(t.adlxColor)->Release();
        if (t.adlxDisplay) static_cast<adlx::IDisplay*>(t.adlxDisplay)->Release();
    }
    targets_.clear();
    if (adlxTerminate_) Fn<adlx::TerminateFn>(adlxTerminate_)();
    if (adlxMod_) FreeLibrary((HMODULE)adlxMod_);
    adlxMod_ = adlxTerminate_ = nullptr;
    if (adlCtx_ && adlDestroy_) Fn<AdlDestroy>(adlDestroy_)(adlCtx_);
    if (adlMod_) FreeLibrary((HMODULE)adlMod_);
    if (nvUnload_) Fn<NvUnload>(nvUnload_)();
    if (nvMod_) FreeLibrary((HMODULE)nvMod_);
    nvMod_ = adlMod_ = adlCtx_ = nvSet_ = nvUnload_ = adlSet_ = adlDestroy_ = nullptr;
}

std::wstring HardwareVibrance::BackendName() const {
    bool nv = false, amd = false, adlxUsed = false;
    for (const auto& t : targets_) {
        if (t.broken) continue;
        if (t.kind == Kind::Nvidia) nv = true;
        else if (t.kind == Kind::Adlx) adlxUsed = true;
        else amd = true;
    }
    if (adlxUsed) { amd = true; }
    if (nv && amd) return L"Vibrance: NVIDIA + AMD driver";
    if (adlxUsed) return L"Vibrance: AMD driver (ADLX)";
    if (nv) return L"Vibrance: NVIDIA driver (DVC)";
    if (amd) return L"Vibrance: AMD driver (saturation)";
    return L"Vibrance: software filter";
}
