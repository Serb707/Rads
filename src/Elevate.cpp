#include "Elevate.h"

#include <objbase.h>
#include <shellapi.h>
#include <memory>
#include <thread>
#include <utility>

namespace {

HANDLE Ask(HWND owner, const std::wstring& exe, const std::wstring& args, DWORD& error) {
    SHELLEXECUTEINFOW ei{};
    ei.cbSize = sizeof(ei);
    ei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    ei.hwnd = owner;
    ei.lpVerb = L"runas";
    ei.lpFile = exe.c_str();
    ei.lpParameters = args.c_str();
    ei.nShow = SW_HIDE;
    error = ShellExecuteExW(&ei) ? 0 : GetLastError();
    return error ? nullptr : ei.hProcess;
}

} // namespace

HANDLE RunElevated(HWND owner, const std::wstring& exe, const std::wstring& args, DWORD& error, HANDLE stop) {
    struct Shared {
        HANDLE done = CreateEventW(nullptr, TRUE, FALSE, nullptr), process = nullptr;
        DWORD error = ERROR_CANCELLED;
        ~Shared() { if (process) CloseHandle(process); if (done) CloseHandle(done); }
    };
    auto s = std::make_shared<Shared>();
    error = ERROR_CANCELLED;
    if (!s->done) return nullptr;
    std::thread([s, owner, exe, args] {
        const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        s->process = Ask(owner, exe, args, s->error);
        if (SUCCEEDED(com)) CoUninitialize();
        SetEvent(s->done);
    }).detach();
    HANDLE waits[] = { s->done, stop };
    if (WaitForMultipleObjects(stop ? 2 : 1, waits, FALSE, INFINITE) != WAIT_OBJECT_0) return nullptr;
    error = s->error;
    return std::exchange(s->process, nullptr);
}

static int WaitExit(HANDLE process, DWORD timeoutMs) {
    if (!process) return -2;
    DWORD code = (DWORD)-2;
    if (WaitForSingleObject(process, timeoutMs) == WAIT_OBJECT_0) GetExitCodeProcess(process, &code);
    CloseHandle(process);
    return (int)code;
}

int RunSelfElevated(HWND owner, const std::wstring& args, DWORD timeoutMs) {
    wchar_t self[MAX_PATH * 2];
    GetModuleFileNameW(nullptr, self, (DWORD)std::size(self));
    DWORD error = 0;
    const HANDLE p = RunElevated(owner, self, args, error);
    if (error) return error == ERROR_CANCELLED ? -1 : -2;
    return WaitExit(p, timeoutMs);
}

int RunHidden(const std::wstring& exe, const std::wstring& args, DWORD timeoutMs) {
    std::wstring cmd = L"\"" + exe + L"\" " + args;
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) return -2;
    CloseHandle(pi.hThread);
    return WaitExit(pi.hProcess, timeoutMs);
}
