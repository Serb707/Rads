#define NOMINMAX
#include "Quiet.h"
#include <windows.h>
#include <audiopolicy.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cwchar>
#include <functional>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace {
constexpr float kQuiet = 0.25f;                  // 12 dB less
std::wstring g_dir;
bool g_loaded = false;

// A program that was turned down. id: Windows' name for it in the mixer, which stays the same when it is started again.
struct Turned { std::wstring id; float before, now; };
std::vector<Turned> g_turned;

std::wstring File() { return g_dir + L"\\Volumes before Rads.txt"; }

bool Store() {
    if (g_dir.empty()) return false;
    if (g_turned.empty()) return DeleteFileW(File().c_str()) || GetLastError() == ERROR_FILE_NOT_FOUND;
    FILE* f = nullptr;
    const std::wstring tmp = File() + L".tmp";
    if (_wfopen_s(&f, tmp.c_str(), L"w, ccs=UTF-8") || !f) return false;
    bool ok = true;
    for (const Turned& t : g_turned) ok &= fwprintf(f, L"%.4f %.4f %ls\n", t.before, t.now, t.id.c_str()) > 0;
    ok &= fclose(f) == 0;
    return ok && MoveFileExW(tmp.c_str(), File().c_str(), MOVEFILE_REPLACE_EXISTING);
}

void LoadOnce() {
    if (g_loaded || g_dir.empty()) return;
    g_loaded = true;
    FILE* f = nullptr;
    if (_wfopen_s(&f, File().c_str(), L"r, ccs=UTF-8") || !f) return;
    wchar_t line[2048];
    while (fgetws(line, 2048, f)) {
        Turned t{};
        int at = 0;
        if (swscanf_s(line, L"%f %f %n", &t.before, &t.now, &at) != 2 || !at) continue;
        t.id = line + at;
        while (!t.id.empty() && (t.id.back() == L'\n' || t.id.back() == L'\r')) t.id.pop_back();
        if (!t.id.empty() && t.before >= 0 && t.before <= 1) g_turned.push_back(t);
    }
    fclose(f);
}

std::wstring ExeOf(DWORD pid) {
    wchar_t path[MAX_PATH] = L"";
    DWORD n = MAX_PATH;
    if (HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) {
        if (!QueryFullProcessImageNameW(h, 0, path, &n)) path[0] = 0;
        CloseHandle(h);
    }
    const wchar_t* name = wcsrchr(path, L'\\');
    std::wstring s = name ? name + 1 : path;
    for (wchar_t& c : s) c = (wchar_t)towlower(c);
    return s;
}

// Friends have to stay loud. Steam's own window plays its voice chat.
bool IsVoice(const std::wstring& exe) {
    for (const wchar_t* v : { L"discord", L"teamspeak", L"ts3client", L"mumble", L"ventrilo", L"skype", L"teams", L"ms-teams", L"zoom", L"steam", L"guilded", L"telegram", L"whatsapp", L"signal" })
        if (exe.rfind(v, 0) == 0) return true;
    return false;
}

using Each = std::function<void(DWORD pid, const std::wstring& id, ISimpleAudioVolume* volume)>;
void ForEachProgram(const Each& f) {
    ComPtr<IMMDeviceEnumerator> all;
    ComPtr<IMMDeviceCollection> outputs;
    UINT n = 0;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&all))) || FAILED(all->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &outputs)) || FAILED(outputs->GetCount(&n))) return;
    for (UINT i = 0; i < n; ++i) {
        ComPtr<IMMDevice> d;
        ComPtr<IAudioSessionManager2> m;
        ComPtr<IAudioSessionEnumerator> list;
        int count = 0;
        if (FAILED(outputs->Item(i, &d)) || FAILED(d->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr, &m)) || FAILED(m->GetSessionEnumerator(&list)) || FAILED(list->GetCount(&count))) continue;
        for (int k = 0; k < count; ++k) {
            ComPtr<IAudioSessionControl> c;
            ComPtr<IAudioSessionControl2> two;
            ComPtr<ISimpleAudioVolume> v;
            DWORD pid = 0;
            LPWSTR id = nullptr;
            if (FAILED(list->GetSession(k, &c)) || FAILED(c.As(&two)) || FAILED(c.As(&v)) || two->IsSystemSoundsSession() == S_OK || FAILED(two->GetProcessId(&pid)) || !pid
                || FAILED(two->GetSessionIdentifier(&id)) || !id) continue;
            const std::wstring name = id;
            CoTaskMemFree(id);
            f(pid, name, v.Get());
        }
    }
}

bool Near(float a, float b) { return std::fabs(a - b) < 0.006f; }
}

void SetQuietDir(const std::wstring& dir) { g_dir = dir; }

void QuietOthers(unsigned long gamePid) {
    LoadOnce();
    if (!gamePid) return;
    const std::wstring game = ExeOf(gamePid);
    struct Job { ComPtr<ISimpleAudioVolume> volume; float to; };
    std::vector<Job> jobs;
    const size_t had = g_turned.size();
    ForEachProgram([&](DWORD pid, const std::wstring& id, ISimpleAudioVolume* volume) {
        float now = 0;
        if (pid == gamePid || pid == GetCurrentProcessId() || FAILED(volume->GetMasterVolume(&now)) || now <= 0) return;
        const std::wstring exe = ExeOf(pid);
        if (exe.empty() || exe == game || IsVoice(exe)) return;
        const auto same = std::find_if(g_turned.begin(), g_turned.end(), [&](const Turned& t) { return t.id == id; });
        if (same == g_turned.end()) {
            g_turned.push_back({ id, now, now * kQuiet });
            jobs.push_back({ volume, now * kQuiet });
        } else if ((size_t)(same - g_turned.begin()) >= had && Near(now, same->before)) {
            jobs.push_back({ volume, same->now });       // a second sound of the same program
        }                                                // else it is quiet already, or the user moved it
    });
    if (jobs.empty()) return;
    if (!Store()) { g_turned.resize(had); return; }      // without a note a crash would leave them quiet
    for (const Job& j : jobs) j.volume->SetMasterVolume(j.to, nullptr);
}

void LoudAgain(bool last) {
    LoadOnce();
    if (g_turned.empty()) return;
    static ULONGLONG tried = 0;
    static size_t left = 0;                              // programs that were closed meanwhile: look for them again now and then
    if (!last && left == g_turned.size() && GetTickCount64() - tried < 5000) return;
    tried = GetTickCount64();
    std::vector<std::wstring> done;
    ForEachProgram([&](DWORD, const std::wstring& id, ISimpleAudioVolume* volume) {
        float now = 0;
        for (const Turned& t : g_turned)
            if (t.id == id && SUCCEEDED(volume->GetMasterVolume(&now)) && (!Near(now, t.now) || SUCCEEDED(volume->SetMasterVolume(t.before, nullptr)))) done.push_back(id);
    });
    if (!done.empty()) {
        std::erase_if(g_turned, [&](const Turned& t) { return std::find(done.begin(), done.end(), t.id) != done.end(); });
        Store();
    }
    left = g_turned.size();
}
