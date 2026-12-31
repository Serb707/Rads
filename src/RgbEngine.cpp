#include "RgbEngine.h"

#include "Bundle.h"

#include <shlobj.h>
#include <exception>
#include <filesystem>

namespace fs = std::filesystem;

namespace {

fs::path BaseDir() {
    PWSTR p = nullptr;
    fs::path dir;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &p))) dir = fs::path(p) / L"SerbiaWare" / L"RGB";
    CoTaskMemFree(p);
    return dir;
}

} // namespace

void RgbEngine::Start() {
    const int s = Poll();
    if (s == Starting || s == Running) return;
    Stop();
    state_ = Starting;
    thread_ = std::thread([this] {
        try { Run(); } catch (const std::exception&) { state_ = Failed; }
    });
}

void RgbEngine::Run() {
    const fs::path base = BaseDir();
    const fs::path dir = UnpackBundle(BUNDLE_RGB, base, L"engine", L"OpenRGB.exe");
    if (dir.empty()) { state_ = Failed; return; }
    dir_ = dir.wstring();
    const fs::path config = base / L"config";
    std::error_code ec;
    fs::create_directories(config, ec);
    fs::remove_all(config / L"logs", ec);                        // it writes a new log on every start

    if (!job_) {
        job_ = CreateJobObjectW(nullptr, nullptr);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION li{};
        li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (job_) SetInformationJobObject(job_, JobObjectExtendedLimitInformation, &li, sizeof(li));
    }
    const std::wstring exe = (dir / L"OpenRGB.exe").wstring();
    std::wstring cmd = L"\"" + exe + L"\" --server --server-host 127.0.0.1 --noautoconnect --loglevel 2 --config \"" + config.wstring() + L"\"";
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr, dir.c_str(), &si, &pi)) {
        fs::remove_all(dir, ec);                                 // damaged or quarantined: unpack again next time
        state_ = Failed;
        return;
    }
    if (job_) AssignProcessToJobObject(job_, pi.hProcess);
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    process_ = pi.hProcess;
    pid_ = pi.dwProcessId;
    startedAt_ = GetTickCount64();
    state_ = Running;
}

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
    if (thread_.joinable()) thread_.join();
    if (process_) {
        TerminateProcess(process_, 0);
        WaitForSingleObject(process_, 2000);
        CloseHandle(process_);
        process_ = nullptr;
    }
    if (job_) { CloseHandle(job_); job_ = nullptr; }
    pid_ = 0;
    state_ = Idle;
}
