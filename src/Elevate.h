#pragma once
#include <windows.h>
#include <string>

// Starts a program as administrator, hidden. Returns its process handle, or nullptr with `error` set
// (ERROR_CANCELLED = the user said no). With `stop` it gives up as soon as that event is set: Windows'
// prompt can stay open for minutes and can't be cancelled from here.
HANDLE RunElevated(HWND owner, const std::wstring& exe, const std::wstring& args, DWORD& error, HANDLE stop = nullptr);

// Runs this exe as administrator with `args`, waits, and returns its exit code.
// -1 = the user said no, -2 = it could not be started or took longer than `timeoutMs`.
int RunSelfElevated(HWND owner, const std::wstring& args, DWORD timeoutMs);

// Runs a program hidden and waits. Returns its exit code, or -2.
int RunHidden(const std::wstring& exe, const std::wstring& args, DWORD timeoutMs);
