#pragma once
// Windows tweaks, inspired by Chris Titus Tech's WinUtil (MIT). Each one is a set of registry values
// (plus one power plan). The values that were there before are saved under Software\SerbiaWare\Tweaks,
// so switching a tweak off puts back exactly what the PC had.
#include <windows.h>
#include <filesystem>
#include <string>
#include <vector>

enum TweakGroup { TG_SPEED, TG_PRIVACY, TG_TASKBAR, TG_WINDOWS };

struct TweakInfo {
    const wchar_t *id, *title, *desc, *tip;
    TweakGroup group;
    bool admin;          // writes machine-wide values
    bool recommended;
    bool on;
    bool changed;        // we hold saved originals for it
};

std::vector<TweakInfo> ReadTweaks();

// Switches tweaks on or off. Machine-wide ones show one administrator prompt for all of them.
// Blocks: call from a worker thread. 0 = done, -1 = the user said no, otherwise an error.
int SetTweaks(HWND owner, const std::vector<std::wstring>& ids, bool on);

// Elevated copy of this exe: --tweaks on|off id,id,...   Only touches the machine-wide values.
int TweaksElevated(const std::wstring& args);

// Elevated copy: 0 = created, 5 = Windows made one less than a day ago, 6 = failed or protection is off.
int CreateRestorePoint();

// Files in the user's temp folder that nothing touched for two days.
struct TempFiles { unsigned long long bytes = 0; unsigned files = 0; };
TempFiles CleanTemp(const std::filesystem::path& dir, bool remove);
std::filesystem::path TempFolder();

bool RestartExplorer();
