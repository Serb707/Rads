#pragma once
#include <string>
#include <utility>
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
    void Shutdown(bool restore = true);   // restore = put back the levels we changed
    void RefreshTargets();                // find the displays again after hotplug or sleep; original levels are kept

    // level: 0..100, 50 = neutral. monitor: L"\\\\.\\DISPLAYn" or empty for all.
    // Returns the extra software saturation multiplier still needed (1.0 when the driver handled
    // everything, or when it refused and still holds a boost that the filter would stack on).
    double Apply(int level, const std::wstring& monitor);
    void Restore();                  // only touches levels we changed; what failed is tried again next time
    void Invalidate();               // forget cached levels so the next Apply re-sends them
    std::wstring BackendName() const;
    bool Matches(const std::wstring& monitor) const;   // false: the driver doesn't control this display (or we can't tell which it is)
    bool NeedsRetry() const;         // a level was refused, or a display is missing from the driver (it does that while asleep)

    // Original levels of the displays we changed, as monitor id + driver level. Load before Init(true).
    std::vector<std::pair<std::wstring, int>> SaveOriginals() const;
    void LoadOriginals(const std::vector<std::pair<std::wstring, int>>& originals);

    static double SoftwareFactor(int level) {
        return level <= 50 ? level / 50.0 : 1.0 + (level - 50) / 50.0;
    }

private:
    enum class Kind { Nvidia, Amd, Adlx };
    struct Target {
        Kind kind;
        std::wstring device, id;       // id: MonitorId of the device
        void* nvHandle = nullptr;
        void* adlxColor = nullptr;     // IADLXDisplayCustomColor*
        void* adlxDisplay = nullptr;   // IADLXDisplay*
        int adlAdapter = -1, adlDisplay = -1;
        int minV = 0, maxV = 0, defV = 0, origV = 0;
        int curV = 0;                  // what the driver holds, as far as we know
        bool sent = false;             // curV was set by us and is still valid
        bool touched = false;          // we changed it, so origV has to be put back
        bool failed = false;           // the driver refused the last level
    };
    struct Saved { std::wstring id; int origV; bool attached; };   // changed by us, but not in the driver's list right now

    bool InitNvidia();
    bool InitAmd();
    bool InitAdlx();
    void Enumerate();
    void Unload();
    static void MapAdlx(std::vector<Target>& targets);
    bool ReadLevel(const Target& t, int& v) const;
    bool Send(Target& t, int v);
    bool SetLevel(Target& t, int v);
    bool RestoreLevel(Target& t);
    void* adlxMod_ = nullptr;
    void* adlxTerminate_ = nullptr;

    std::vector<Target> targets_;
    std::vector<Saved> saved_;
    bool assume_ = false;            // levels left by a run that saved no originals: restore to the driver default
    bool loaded_ = false;            // saved_ came from the last run
    bool driver_ = false;            // a driver library works, even if it lists no display
    int empty_ = 0;                  // how often in a row it listed none
    void* nvMod_ = nullptr;
    void* adlMod_ = nullptr;
    void* adlCtx_ = nullptr;
    void* nvGet_ = nullptr;
    void* nvSet_ = nullptr;
    void* nvUnload_ = nullptr;
    void* adlGet_ = nullptr;
    void* adlSet_ = nullptr;
    void* adlDestroy_ = nullptr;
};
