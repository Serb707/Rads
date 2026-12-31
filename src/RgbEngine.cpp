#include "RgbEngine.h"

#include "Bundle.h"

#include <shlobj.h>
#include <exception>
#include <filesystem>

namespace fs = std::filesystem;

namespace {

bool Elevated() {
    HANDLE t = nullptr;
    TOKEN_ELEVATION e{};
    DWORD n = 0;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &t)) return true;          // unknown: use the safer folder
    const bool ok = GetTokenInformation(t, TokenElevation, &e, sizeof(e), &n);
    CloseHandle(t);
    return !ok || e.TokenIsElevated;
}

// As administrator, neither the engine nor its settings (it loads plugins from there) may come from a
// folder that any program can write to.
fs::path BaseDir(bool elevated) {
    PWSTR p = nullptr;
    fs::path dir;
    if (SUCCEEDED(SHGetKnownFolderPath(elevated ? FOLDERID_ProgramFiles : FOLDERID_LocalAppData, 0, nullptr, &p))) dir = fs::path(p) / L"SerbiaWare" / L"RGB";
    CoTaskMemFree(p);
    return dir;
}

} // namespace

void RgbEngine::Start() {
    const int s = Poll();
    if (s == Starting || s == Running) return;
    Next(Starting, true);
}

void RgbEngine::StopAsync() {
    if (state_ != Idle && state_ != Stopping) Next(Stopping, false);
}

// Queues a step: end the running engine, then start a new one if `run`.
void RgbEngine::Next(State now, bool run) {
    unsigned turn;
    { std::lock_guard l(mu_); turn = ++turn_; state_ = now; }
    thread_ = std::thread([this, turn, run, before = std::move(thread_)]() mutable {
        if (before.joinable()) before.join();
        Kill();
        if (!run) { Report(turn, Idle); return; }
        try { Run(turn); } catch (const std::exception&) { Report(turn, Failed); }
    });
}

bool RgbEngine::Report(unsigned turn, State s) {
    std::lock_guard l(mu_);
    if (turn != turn_) return false;
    state_ = s;
    return true;
}

void RgbEngine::Run(unsigned turn) {
    if (turn != turn_) return;                                   // switched off again meanwhile
    const bool elevated = Elevated();
    const fs::path base = BaseDir(elevated);
    const fs::path dir = UnpackBundle(BUNDLE_RGB, base, L"engine", L"OpenRGB.exe");
    if (dir.empty()) { Report(turn, Failed); return; }
    if (turn != turn_) return;
    dir_ = dir.wstring();
    const fs::path config = base / L"config";
    std::error_code ec;
    fs::create_directories(config, ec);
    fs::remove_all(config / L"logs", ec);                        // it writes a new log on every start

    job_ = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION li{};
    li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!job_ || !SetInformationJobObject(job_, JobObjectExtendedLimitInformation, &li, sizeof(li))) { Report(turn, Failed); return; }
    if (elevated)                                                // the engine's Qt would load DLLs from these
        for (const wchar_t* v : { L"QT_PLUGIN_PATH", L"QT_QPA_PLATFORM_PLUGIN_PATH" }) SetEnvironmentVariableW(v, nullptr);
    const std::wstring exe = (dir / L"OpenRGB.exe").wstring();
    std::wstring cmd = L"\"" + exe + L"\" --server --server-host 127.0.0.1 --noautoconnect --loglevel 2 --config \"" + config.wstring() + L"\"";
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr, dir.c_str(), &si, &pi)) {
        fs::remove_all(dir, ec);                                 // damaged or quarantined: unpack again next time
        Report(turn, Failed);
        return;
    }
    process_ = pi.hProcess;
    pid_ = pi.dwProcessId;
    // Outside the job it could outlive this app, so then it does not run at all.
    const bool ok = AssignProcessToJobObject(job_, pi.hProcess) && ResumeThread(pi.hThread) != (DWORD)-1;
    CloseHandle(pi.hThread);
    if (!ok) { Kill(); Report(turn, Failed); return; }
    startedAt_ = GetTickCount64();
    Report(turn, Running);                                       // if it is not wanted anymore, the next step ends it
}

// While the state is Running no step is at work, so process_ and dir_ can be used here.
RgbEngine::State RgbEngine::Poll() {
    if (state_ == Running && WaitForSingleObject(process_, 0) == WAIT_OBJECT_0) {
        if (GetTickCount64() - startedAt_ < 5000) {              // could not even start: files may be missing
            std::error_code ec;
            fs::remove_all(dir_, ec);
        }
        pid_ = 0;
        state_ = Failed;
    }
    return static_cast<State>(state_.load());
}

void RgbEngine::Stop() {
    { std::lock_guard l(mu_); ++turn_; }
    if (thread_.joinable()) thread_.join();
    Kill();
    state_ = Idle;
}

void RgbEngine::Kill() {
    if (process_) {
        TerminateProcess(process_, 0);
        WaitForSingleObject(process_, 2000);
        CloseHandle(process_);
        process_ = nullptr;
    }
    if (job_) { CloseHandle(job_); job_ = nullptr; }
    pid_ = 0;
}
