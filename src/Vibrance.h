#pragma once
#include <string>
#include <vector>

// Hardware "digital vibrance" through the GPU driver.
//   NVIDIA: NVAPI Digital Vibrance Control (nvapi64.dll)
//   AMD:    ADL display saturation          (atiadlxx.dll)
// Both libraries are loaded at runtime, so the program runs on any GPU.
class HardwareVibrance {
public:
    ~HardwareVibrance() { Shutdown(); }

    // assumeDefaults: the current levels were left modified by a previous run, so treat the
    // driver default as the "original" to restore to.
    void Init(bool assumeDefaults = false);
    void Shutdown(bool restore = true);   // restore = put back the levels found at startup

    // level: 0..100, 50 = neutral. monitor: L"\\\\.\\DISPLAYn" or empty for all.
    // Returns the extra software saturation multiplier still needed
    // (1.0 when the driver handled everything).
    double Apply(int level, const std::wstring& monitor);
    void Restore();
    void Invalidate();               // forget cached levels so the next Apply re-sends them
    std::wstring BackendName() const;

    static double SoftwareFactor(int level) {
        return level <= 50 ? level / 50.0 : 1.0 + (level - 50) / 50.0;
    }

private:
    enum class Kind { Nvidia, Amd, Adlx };
    struct Target {
        Kind kind;
        std::wstring device;
        void* nvHandle = nullptr;
        void* adlxColor = nullptr;     // IADLXDisplayCustomColor*
        void* adlxDisplay = nullptr;   // IADLXDisplay*
        int adlAdapter = -1, adlDisplay = -1;
        int minV = 0, maxV = 0, defV = 0, origV = 0;
        int curV = -100000;
        bool broken = false;
    };

    bool InitNvidia();
    bool InitAmd();
    bool InitAdlx();
    bool SetLevel(Target& t, int v);
    void* adlxMod_ = nullptr;
    void* adlxTerminate_ = nullptr;

    std::vector<Target> targets_;
    void* nvMod_ = nullptr;
    void* adlMod_ = nullptr;
    void* adlCtx_ = nullptr;
    void* nvSet_ = nullptr;
    void* nvUnload_ = nullptr;
    void* adlSet_ = nullptr;
    void* adlDestroy_ = nullptr;
};
