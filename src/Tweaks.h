#pragma once
// Windows tweaks, inspired by Chris Titus Tech's WinUtil (MIT). Each one is a set of registry values
// (plus one power plan). The values that were there before are saved under Software\SerbiaWare\Tweaks,
// so switching a tweak off puts back what the PC had. Values that something else changed since then are left alone.
#include <windows.h>
#include <filesystem>
#include <string>
#include <vector>

enum TweakGroup { TG_SPEED, TG_PRIVACY, TG_TASKBAR, TG_WINDOWS };

// For the badges. Optional: takes something away or costs power, so it is a matter of taste.
enum TweakLevel { TL_SAFE, TL_OPTIONAL };
enum TweakAfter { TA_NOTHING, TA_SIGNOUT, TA_RESTART };      // what it may need before it works fully

struct TweakInfo {
    const wchar_t *id, *title, *desc, *tip;
    TweakGroup group;
    bool admin;          // writes machine-wide values
    bool recommended;
    TweakLevel level = TL_SAFE;
    TweakAfter after = TA_NOTHING;
    bool on = false;
    bool changed = false;    // Rads changed it and Undo can put it back
    bool wasOn = false;      // already on without Rads: switching it off uses Windows' default, and Undo turns it on again
};

std::vector<TweakInfo> ReadTweaks();
int CountChanged(const std::vector<TweakInfo>& tweaks);      // for "Undo (n)"

// Switches tweaks on or off. Machine-wide ones show one administrator prompt for all of them.
// Blocks: call from a worker thread. 0 = done, -1 = the user said no, otherwise an error.
int SetTweaks(HWND owner, const std::vector<std::wstring>& ids, bool on);
int UndoTweaks(HWND owner);      // the same for everything Rads changed: back to how it was before

// Elevated copy of this exe: --tweaks on|off|undo id,id,...   Only touches the machine-wide values.
int TweaksElevated(const std::wstring& args);

// Elevated copy: 0 = created, 5 = Windows made one less than a day ago, 6 = failed or protection is off.
int CreateRestorePoint();

// Files in the user's temp folder whose dates are all more than two days old. Does nothing if `dir` is a link.
struct TempFiles { unsigned long long bytes = 0; unsigned files = 0; };
TempFiles CleanTemp(const std::filesystem::path& dir, bool remove);
std::filesystem::path TempFolder();

bool RestartExplorer();
