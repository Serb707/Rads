#pragma once
#include <string>
#include "Profiles.h"

// Potato graphics for Rust, with any graphics card: lowers the settings in Rust's own cfg\client.cfg, several of them
// further than its menu goes. No driver tools, nothing in the running game. Rust reads the file when it starts and
// writes it when it closes, so it can only be changed while Rust is closed.
std::wstring RustConfigPath();             // empty: Rust wasn't found
bool RustRunning();                        // also true when Windows can't say

enum { GFX_OK = 0, GFX_NOT_FOUND, GFX_RUNNING, GFX_FAILED };
// level 0 puts back the values from before the first change; 1 light, 2 potato, 3 ultra potato. scale: render resolution, %.
// The whole file as it was before the last three changes is in the settings folder: rust-client-1.cfg (newest) to 3.
int RustGraphicsApply(int level, int scale);

struct RustGraphicsNow { int same = 0, total = 0; };     // how many of the level's settings the file has now. Only reads
RustGraphicsNow RustGraphicsCheck(int level, int scale);
