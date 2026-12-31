#define NOMINMAX
#include "RustGfx.h"
#include <windows.h>
#include <tlhelp32.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <vector>

namespace {

// {name, light, potato, ultra}. nullptr: that level leaves it alone. '<' keeps the smaller of this and the player's
// own value and '>' the larger one, so no level ever raises the quality.
struct Setting { const char *name, *level[3]; };
const Setting kSettings[] = {
    { "graphicssettings.globaltexturemipmaplimit", { ">2", ">3", ">5" } },       // the smeared, flat textures
    { "graphicssettings.anisotropicfiltering",     { "<1", "<0", "<0" } },
    { "graphicssettings.shadowqualitypreset",      { "<1", "<0", "<0" } },
    { "graphicssettings.pixellightcount",          { "<0", "<0", "<0" } },
    { "graphicssettings.softparticles",            { "False", "False", "False" } },
    { "graphics.af",                               { "<1", "<1", "<1" } },
    { "graphics.parallax",                         { "<0", "<0", "<0" } },
    { "graphics.lodbias",                          { "<1", "<0.5", "<0.25" } },  // simpler models sooner
    { "graphics.giquality",                        { nullptr, "<0", "<0" } },
    { "graphics.shadowlights",                     { "<0", "<0", "<0" } },
    { "graphics.contactshadows",                   { "False", "False", "False" } },
    { "graphics.volumetric_clouds",                { "<0", "<0", "<0" } },
    { "graphics.advancedweather",                  { nullptr, "False", "False" } },
    { "graphics.dof",                              { "False", "False", "False" } },
    { "graphics.drawdistance",                     { nullptr, "<1500", "<1000" } },
    { "effects.antialiasing",                      { nullptr, "<0", "<0" } },
    { "effects.ao",                                { "False", "False", "False" } },
    { "effects.bloom",                             { "False", "False", "False" } },
    { "effects.lensdirt",                          { "False", "False", "False" } },
    { "effects.motionblur",                        { "False", "False", "False" } },
    { "effects.shafts",                            { "False", "False", "False" } },
    { "effects.sharpen",                           { nullptr, "False", "False" } },
    { "effects.vignet",                            { "False", "False", "False" } },
    { "effects.creationeffects",                   { "False", "False", "False" } },
    { "effects.maxgibs",                           { "<0", "<0", "<0" } },
    { "decor.quality",                             { "<0", "<0", "<0" } },
    { "grass.quality",                             { "<50", "<0", "<0" } },
    { "grass.displacement",                        { "False", "False", "False" } },
    { "mesh.quality",                              { "<50", "<0", "<0" } },
    { "particle.quality",                          { "<25", "<0", "<0" } },
    { "terrain.quality",                           { "<50", "<0", "<0" } },
    { "tree.quality",                              { "<50", "<10", "<0" } },
    { "tree.meshes",                               { "<30", "<5", "<0" } },
    { "water.quality",                             { "<0", "<0", "<0" } },
    { "water.reflections",                         { "<0", "<0", "<0" } },
    { "reflection.planarreflections",              { "False", "False", "False" } },
    { "sss.enabled",                               { "False", "False", "False" } },
    { "ui.inventoryplayerquality",                 { "<0", "<0", "<0" } },
};
const char* const kScale = "graphics.renderscale";

std::wstring BackupPath() { return ConfigDir() + L"\\rust-graphics-before.cfg"; }

bool Read(const std::wstring& path, std::string& out) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size{};
    DWORD n = 0;
    bool ok = GetFileSizeEx(h, &size) && size.QuadPart < 4 * 1024 * 1024;
    if (ok) {
        out.resize((size_t)size.QuadPart);
        ok = out.empty() || (ReadFile(h, out.data(), (DWORD)out.size(), &n, nullptr) && n == out.size());
    }
    CloseHandle(h);
    return ok;
}

// With `running` it looks for Rust just before the file is replaced, and leaves the file alone if Rust is open.
bool Write(const std::wstring& path, const std::string& data, bool* running = nullptr) {
    const std::wstring tmp = path + L".swtmp";
    HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD n = 0;
    const bool ok = WriteFile(h, data.data(), (DWORD)data.size(), &n, nullptr) && n == data.size() && FlushFileBuffers(h);
    CloseHandle(h);
    if (ok && running) *running = RustRunning();
    if (ok && !(running && *running) && MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) return true;
    DeleteFileW(tmp.c_str());
    return false;
}

// Keeps the whole file as it was before the last three changes, newest first.
bool KeepCopy(const std::string& text) {
    const std::wstring base = ConfigDir() + L"\\rust-client-";
    const std::wstring fresh = base + L"new.cfg", one = base + L"1.cfg", two = base + L"2.cfg", three = base + L"3.cfg";
    if (!Write(fresh, text)) return false;
    MoveFileExW(two.c_str(), three.c_str(), MOVEFILE_REPLACE_EXISTING);
    MoveFileExW(one.c_str(), two.c_str(), MOVEFILE_REPLACE_EXISTING);
    return MoveFileExW(fresh.c_str(), one.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
}

// Where the value of a `name "value"` line is. False: the file doesn't have it.
bool Find(const std::string& text, const std::string& name, size_t& at, size_t& len) {
    const std::string start = name + " \"";
    for (size_t p = text.find(start); p != std::string::npos; p = text.find(start, p + 1)) {
        if (p && text[p - 1] != '\n') continue;
        at = p + start.size();
        const size_t end = text.find_first_of("\"\r\n", at);
        if (end == std::string::npos || text[end] != '"') return false;
        len = end - at;
        return true;
    }
    return false;
}

std::string Wanted(const char* rule, const std::string& own) {
    if (*rule != '<' && *rule != '>') return rule;
    char* end = nullptr;
    const double mine = std::strtod(own.c_str(), &end), want = std::strtod(rule + 1, nullptr);
    if (end == own.c_str()) return rule + 1;
    return (*rule == '<' ? mine <= want : mine >= want) ? own : std::string(rule + 1);
}

// The values a level gives, from the player's own ones.
std::vector<std::pair<std::string, std::string>> Values(int level, int scale, const std::string& own) {
    std::vector<std::pair<std::string, std::string>> v;
    size_t at = 0, len = 0;
    for (const Setting& s : kSettings)
        if (const char* rule = s.level[level - 1]; rule && Find(own, s.name, at, len)) v.push_back({ s.name, Wanted(rule, own.substr(at, len)) });
    if (Find(own, kScale, at, len)) {
        char t[16];
        sprintf_s(t, "<%g", std::clamp(scale, 40, 100) / 100.0);
        v.push_back({ kScale, Wanted(t, own.substr(at, len)) });
    }
    return v;
}

bool SameValue(const std::string& a, const std::string& b) {
    char *ea, *eb;
    const double x = std::strtod(a.c_str(), &ea), y = std::strtod(b.c_str(), &eb);
    return a == b || (ea != a.c_str() && eb != b.c_str() && std::fabs(x - y) < 0.001);
}

} // namespace

bool RustRunning() {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return true;        // can't tell: better to wait than to lose the change
    PROCESSENTRY32W p{ sizeof(p) };
    BOOL ok = Process32FirstW(snap, &p);
    bool found = !ok;
    for (; ok && !found; ok = Process32NextW(snap, &p))
        found = _wcsicmp(p.szExeFile, L"RustClient.exe") == 0;
    CloseHandle(snap);
    return found;
}

std::wstring RustConfigPath() {
    wchar_t steam[MAX_PATH];
    DWORD n = sizeof(steam);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath", RRF_RT_REG_SZ, nullptr, steam, &n) != ERROR_SUCCESS) return {};
    std::vector<std::wstring> roots{ steam };
    std::string vdf;                                      // Steam's list of other library folders
    if (Read(std::wstring(steam) + L"\\steamapps\\libraryfolders.vdf", vdf))
        for (size_t p = vdf.find("\"path\""); p != std::string::npos; p = vdf.find("\"path\"", p + 6)) {
            const size_t a = vdf.find('"', p + 6), b = a == std::string::npos ? a : vdf.find('"', a + 1);
            if (b == std::string::npos) break;
            std::string s;
            for (size_t i = a + 1; i < b; ++i) { if (vdf[i] == '\\' && i + 1 < b && vdf[i + 1] == '\\') ++i; s += vdf[i]; }
            wchar_t w[MAX_PATH];
            if (MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, w, MAX_PATH)) roots.push_back(w);
        }
    // Only the install Steam knows about counts. A folder left behind in an old library is used when there is no such install.
    auto exists = [](const std::wstring& p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; };
    std::wstring leftover;
    bool installed = false;
    for (std::wstring r : roots) {
        std::replace(r.begin(), r.end(), L'/', L'\\');
        const std::wstring cfg = r + L"\\steamapps\\common\\Rust\\cfg\\client.cfg";
        const bool here = exists(r + L"\\steamapps\\appmanifest_252490.acf"), found = exists(cfg);
        if (here && found) return cfg;
        installed = installed || here;
        if (found && leftover.empty()) leftover = cfg;
    }
    return installed ? std::wstring() : leftover;
}

int RustGraphicsApply(int level, int scale) {
    const std::wstring path = RustConfigPath();
    if (path.empty()) return GFX_NOT_FOUND;
    if (RustRunning()) return GFX_RUNNING;
    std::string text, own;
    if (!Read(path, text) || text.empty()) return GFX_FAILED;
    const bool saved = Read(BackupPath(), own) && !own.empty();
    size_t at = 0, len = 0;
    if (!saved && level <= 0) return GFX_OK;              // never changed
    if (level > 0) {                                      // the player's values, also for settings a newer Rads added
        const size_t before = own.size();
        auto keep = [&](const char* name) {
            if (!Find(own, name, at, len) && Find(text, name, at, len)) own += std::string(name) + " \"" + text.substr(at, len) + "\"\r\n";
        };
        for (const Setting& s : kSettings) keep(s.name);
        keep(kScale);
        CreateDirectoryW(ConfigDir().c_str(), nullptr);
        if (own.empty() || (own.size() != before && !Write(BackupPath(), own))) return GFX_FAILED;
    }
    const std::string original = text;
    auto set = [&](const std::string& name, const std::string& value) { if (Find(text, name, at, len)) text.replace(at, len, value); };
    // Back to the player's own values first: a lighter level must undo what a heavier one did.
    for (const Setting& s : kSettings) if (Find(own, s.name, at, len)) set(s.name, own.substr(at, len));
    if (Find(own, kScale, at, len)) set(kScale, own.substr(at, len));
    if (level > 0) for (const auto& [name, value] : Values(std::min(level, 3), scale, own)) set(name, value);
    if (text != original) {
        bool running = false;
        if (!KeepCopy(original)) return GFX_FAILED;
        if (!Write(path, text, &running)) return running ? GFX_RUNNING : GFX_FAILED;
    }
    if (level <= 0) DeleteFileW(BackupPath().c_str());
    return GFX_OK;
}

RustGraphicsNow RustGraphicsCheck(int level, int scale) {
    RustGraphicsNow r;
    std::string text, own;
    if (level < 1 || level > 3 || !Read(RustConfigPath(), text) || !Read(BackupPath(), own)) return r;
    size_t at = 0, len = 0;
    for (const auto& [name, value] : Values(level, scale, own)) {
        if (!Find(text, name, at, len)) continue;
        ++r.total;
        r.same += SameValue(text.substr(at, len), value);
    }
    return r;
}
