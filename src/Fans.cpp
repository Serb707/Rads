#define NOMINMAX
#include "Fans.h"
#include "Bundle.h"
#include "Elevate.h"

#include <objbase.h>
#include <shlobj.h>
#include <algorithm>
#include <cstdlib>
#include <exception>

namespace fs = std::filesystem;

namespace {

fs::path BaseDir() {
    PWSTR p = nullptr;
    fs::path dir;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_ProgramFiles, 0, nullptr, &p))) dir = fs::path(p) / L"SerbiaWare";
    CoTaskMemFree(p);
    return dir;
}

bool DriverInstalled() {
    for (REGSAM view : { KEY_WOW64_64KEY, KEY_WOW64_32KEY }) {
        HKEY k = nullptr;
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\PawnIO", 0, KEY_READ | view, &k) == ERROR_SUCCESS) {
            RegCloseKey(k);
            return true;
        }
    }
    return false;
}

std::string Utf8(const std::wstring& s) {
    const int n = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0, nullptr, nullptr);
    std::string r((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), r.data(), n, nullptr, nullptr);
    return r;
}

std::wstring Wide(const std::string& s) {
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring r((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), r.data(), n);
    return r;
}

struct Handle {
    HANDLE h = nullptr;
    ~Handle() { if (h && h != INVALID_HANDLE_VALUE) CloseHandle(h); }
};

} // namespace

bool FanController::Installed() {
    std::error_code ec;
    return DriverInstalled() && fs::exists(BaseDir() / BundleName(BUNDLE_FANS, L"fans") / L"FanHelper.exe", ec);
}

int FanController::Install() {
    try {
        const fs::path dir = UnpackBundle(BUNDLE_FANS, BaseDir(), L"fans", L"FanHelper.exe");
        if (dir.empty()) return 1;
        if (DriverInstalled()) return 0;
        const std::wstring exe = (dir / L"PawnIO_setup.exe").wstring();
        std::wstring cmd = L"\"" + exe + L"\" -install -silent";
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi{};
        if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, dir.c_str(), &si, &pi)) return 2;
        CloseHandle(pi.hThread);
        Handle process{ pi.hProcess };
        DWORD code = 3;
        if (WaitForSingleObject(process.h, 120000) == WAIT_OBJECT_0) GetExitCodeProcess(process.h, &code);
        return (int)code;                                        // 0 = fine, 3010 = fine after a restart
    } catch (const std::exception&) {
        return 4;
    }
}

void FanController::Start(HWND owner, void (*notify)()) {
    Stop();
    notify_ = notify;
    stop_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    wake_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    { std::lock_guard l(mu_); status_ = {}; status_.state = Installed() ? FanStatus::Starting : FanStatus::Installing; pending_ = wanted_; }
    thread_ = std::thread([this, owner] {
        const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        try { Run(owner); } catch (const std::exception&) { Change(FanStatus::Failed); }
        if (SUCCEEDED(com)) CoUninitialize();
    });
}

void FanController::Stop() {
    if (stop_) SetEvent(stop_);
    if (thread_.joinable()) thread_.join();
    for (HANDLE* h : { &stop_, &wake_ }) if (*h) { CloseHandle(*h); *h = nullptr; }
    std::lock_guard l(mu_);
    status_ = {};
}

void FanController::Set(const std::wstring& id, int percent) {
    { std::lock_guard l(mu_); wanted_[id] = percent; pending_[id] = percent; }
    if (wake_) SetEvent(wake_);
}

void FanController::Reapply() {
    { std::lock_guard l(mu_); reapply_ = true; }
    if (wake_) SetEvent(wake_);
}

FanStatus FanController::Status() {
    std::lock_guard l(mu_);
    return status_;
}

void FanController::Change(FanStatus::State s) {
    { std::lock_guard l(mu_); status_ = {}; status_.state = s; }
    if (notify_) notify_();
}

void FanController::Run(HWND owner) {
    DWORD error = 0;
    if (!Installed()) {
        wchar_t self[MAX_PATH * 2];
        GetModuleFileNameW(nullptr, self, (DWORD)std::size(self));
        Handle setup{ RunElevated(owner, self, L"--install-fans", error, stop_) };
        if (error) { Change(error == ERROR_CANCELLED ? FanStatus::Declined : FanStatus::Failed); return; }
        DWORD code = 1;
        HANDLE waits[] = { setup.h, stop_ };
        const DWORD w = setup.h ? WaitForMultipleObjects(2, waits, FALSE, 150000) : WAIT_FAILED;
        if (w == WAIT_OBJECT_0 + 1) return;
        if (w == WAIT_OBJECT_0) GetExitCodeProcess(setup.h, &code);
        if (code == ERROR_SUCCESS_REBOOT_REQUIRED) { Change(FanStatus::NeedsRestart); return; }
        if (code != 0 || !Installed()) { Change(FanStatus::Failed); return; }
        if (WaitForSingleObject(stop_, 0) == WAIT_OBJECT_0) return;
        Change(FanStatus::Starting);
    }

    GUID id{};
    wchar_t guid[40];
    if (FAILED(CoCreateGuid(&id))) { Change(FanStatus::Failed); return; }
    StringFromGUID2(id, guid, 40);
    const std::wstring name = L"SerbiaWareFans-" + std::wstring(guid);
    Handle pipe{ CreateNamedPipeW((L"\\\\.\\pipe\\" + name).c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
                                  PIPE_TYPE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 65536, 65536, 0, nullptr) };
    if (pipe.h == INVALID_HANDLE_VALUE) { Change(FanStatus::Failed); return; }

    const std::wstring exe = (BaseDir() / BundleName(BUNDLE_FANS, L"fans") / L"FanHelper.exe").wstring();
    Handle helper{ RunElevated(owner, exe, name + L" " + std::to_wstring(GetCurrentProcessId()), error, stop_) };
    if (error || !helper.h) { Change(error == ERROR_CANCELLED ? FanStatus::Declined : FanStatus::Failed); return; }

    Handle done{ CreateEventW(nullptr, TRUE, FALSE, nullptr) };
    OVERLAPPED ov{};
    ov.hEvent = done.h;
    bool connected = ConnectNamedPipe(pipe.h, &ov) || GetLastError() == ERROR_PIPE_CONNECTED;
    if (!connected && GetLastError() == ERROR_IO_PENDING) {
        HANDLE waits[] = { done.h, stop_, helper.h };
        DWORD n = 0;
        if (WaitForMultipleObjects(3, waits, FALSE, 15000) == WAIT_OBJECT_0) connected = GetOverlappedResult(pipe.h, &ov, &n, FALSE);
        else { CancelIoEx(pipe.h, &ov); GetOverlappedResult(pipe.h, &ov, &n, TRUE); }
    }
    ULONG client = 0;
    if (connected && GetNamedPipeClientProcessId(pipe.h, &client) && client == GetProcessId(helper.h) && Talk(pipe.h, helper.h)) {
        WaitForSingleObject(helper.h, 5000);                     // it is giving the fans back
        return;
    }
    if (WaitForSingleObject(stop_, 0) != WAIT_OBJECT_0) Change(FanStatus::Failed);
}

// Returns true when we were asked to stop, false when the helper went away.
bool FanController::Talk(HANDLE pipe, HANDLE helper) {
    Handle readDone{ CreateEventW(nullptr, TRUE, FALSE, nullptr) }, writeDone{ CreateEventW(nullptr, TRUE, FALSE, nullptr) };
    auto send = [&](const std::string& text) {
        OVERLAPPED ov{};
        ov.hEvent = writeDone.h;
        DWORD n = 0;
        if (!WriteFile(pipe, text.data(), (DWORD)text.size(), nullptr, &ov) && GetLastError() != ERROR_IO_PENDING) return false;
        if (WaitForSingleObject(writeDone.h, 3000) != WAIT_OBJECT_0) CancelIoEx(pipe, &ov);
        return GetOverlappedResult(pipe, &ov, &n, TRUE) && n == text.size();
    };

    char buf[4096];
    std::string text;
    FanStatus next;
    OVERLAPPED ov{};
    ov.hEvent = readDone.h;
    auto startRead = [&] { return ReadFile(pipe, buf, sizeof(buf), nullptr, &ov) || GetLastError() == ERROR_IO_PENDING; };
    bool reading = startRead(), stopped = false;
    SetEvent(wake_);                                             // send the remembered speeds
    while (reading) {
        HANDLE waits[] = { stop_, readDone.h, wake_, helper };
        const DWORD w = WaitForMultipleObjects(4, waits, FALSE, INFINITE);
        if (w == WAIT_OBJECT_0) { send("Q\n"); stopped = true; break; }
        if (w == WAIT_OBJECT_0 + 1) {
            DWORD n = 0;
            reading = GetOverlappedResult(pipe, &ov, &n, FALSE) && n > 0;
            if (!reading) return false;
            text.append(buf, n);
            for (size_t e; (e = text.find('\n')) != std::string::npos; text.erase(0, e + 1)) Read(text.substr(0, e), next);
            if (text.size() > 65536) break;
            reading = startRead();
            if (!reading) return false;
        } else if (w == WAIT_OBJECT_0 + 2) {
            std::map<std::wstring, int> todo;
            bool again = false;
            { std::lock_guard l(mu_); todo.swap(pending_); std::swap(again, reapply_); }
            std::string out = again ? "R\n" : "";
            for (const auto& [id, v] : todo) out += v < 0 ? "A\t" + Utf8(id) + "\n" : "S\t" + Utf8(id) + "\t" + std::to_string(v) + "\n";
            if (!out.empty() && !send(out)) break;
        } else {
            break;
        }
    }
    DWORD n = 0;
    CancelIoEx(pipe, &ov);
    if (reading) GetOverlappedResult(pipe, &ov, &n, TRUE);
    return stopped;
}

// One line from the helper: T cpu gpu hot | F id name rpm percent min failed | E (end of one report)
void FanController::Read(const std::string& line, FanStatus& next) {
    std::vector<std::string> p;
    for (size_t a = 0;;) {
        const size_t b = line.find('\t', a);
        p.push_back(line.substr(a, b == std::string::npos ? b : b - a));
        if (b == std::string::npos) break;
        a = b + 1;
    }
    if (p[0] == "T" && p.size() >= 4) {
        next = {};
        next.state = FanStatus::Running;
        next.cpu = atoi(p[1].c_str());
        next.gpu = atoi(p[2].c_str());
        next.hot = p[3] == "1";
    } else if (p[0] == "F" && p.size() >= 7 && next.fans.size() < 64) {
        FanInfo f;
        f.id = Wide(p[1]);
        f.name = Wide(p[2]);
        f.rpm = atoi(p[3].c_str());
        f.percent = std::min(100, atoi(p[4].c_str()));
        f.min = std::clamp(atoi(p[5].c_str()), 0, 99);
        f.failed = p[6] == "1";
        next.fans.push_back(std::move(f));
    } else if (p[0] == "E" && next.state == FanStatus::Running) {
        { std::lock_guard l(mu_); status_ = next; }
        if (notify_) notify_();
    }
}
