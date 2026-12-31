#include "Bundle.h"

#include <windows.h>
#include <setupapi.h>

#pragma comment(lib, "setupapi.lib")

namespace fs = std::filesystem;

namespace {

UINT CALLBACK OnCabinet(PVOID context, UINT what, UINT_PTR p1, UINT_PTR) {
    if (what == SPFILENOTIFY_FILEINCABINET) {
        auto* info = reinterpret_cast<FILE_IN_CABINET_INFO_W*>(p1);
        const fs::path name(info->NameInCabinet);                // may have folders, always ours
        if (name.is_absolute() || name.wstring().find(L"..") != std::wstring::npos) return FILEOP_ABORT;
        const fs::path target = *static_cast<const fs::path*>(context) / name;
        std::error_code ec;
        fs::create_directories(target.parent_path(), ec);
        return wcscpy_s(info->FullTargetName, target.c_str()) == 0 ? FILEOP_DOIT : FILEOP_ABORT;
    }
    if (what == SPFILENOTIFY_FILEEXTRACTED) return reinterpret_cast<FILEPATHS_W*>(p1)->Win32Error;
    return what == SPFILENOTIFY_NEEDNEWCABINET ? ERROR_FILE_NOT_FOUND : NO_ERROR;
}

const BYTE* Data(int resource, DWORD& size) {
    const HRSRC res = FindResourceW(nullptr, MAKEINTRESOURCEW(resource), MAKEINTRESOURCEW(10) /*RT_RCDATA*/);
    const HGLOBAL mem = res ? LoadResource(nullptr, res) : nullptr;
    size = res ? SizeofResource(nullptr, res) : 0;
    return mem && size ? static_cast<const BYTE*>(LockResource(mem)) : nullptr;
}

} // namespace

std::wstring BundleName(int resource, const wchar_t* prefix) {
    DWORD size = 0;
    const BYTE* data = Data(resource, size);
    if (!data) return {};
    unsigned h = 2166136261u;                                    // FNV-1a
    for (DWORD i = 0; i < size; ++i) h = (h ^ data[i]) * 16777619u;
    wchar_t hex[16];
    swprintf_s(hex, L"%08x", h);
    return prefix + (L"-" + std::wstring(hex));
}

fs::path UnpackBundle(int resource, const fs::path& base, const wchar_t* prefix, const wchar_t* proof) {
    DWORD size = 0;
    const BYTE* data = Data(resource, size);
    if (!data || base.empty()) return {};
    const fs::path dir = base / BundleName(resource, prefix);
    std::error_code ec, ignore;
    if (fs::exists(dir / proof, ec)) return dir;

    fs::create_directories(base, ec);
    for (const auto& e : fs::directory_iterator(base, ec))       // other versions and unfinished unpacking
        if (e.path().filename().wstring().rfind(prefix, 0) == 0) fs::remove_all(e.path(), ignore);

    const fs::path tmp = base / (std::wstring(prefix) + L".tmp"), cab = base / (std::wstring(prefix) + L".cab");
    if (!fs::create_directories(tmp, ec)) return {};
    const HANDLE f = CreateFileW(cab.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return {};
    DWORD written = 0;
    bool ok = WriteFile(f, data, size, &written, nullptr) && written == size;
    CloseHandle(f);
    ok = ok && SetupIterateCabinetW(cab.c_str(), 0, OnCabinet, const_cast<fs::path*>(&tmp));
    fs::remove(cab, ignore);
    if (ok) fs::rename(tmp, dir, ec);                            // only a complete copy gets the final name
    if (!ok || ec) { fs::remove_all(tmp, ignore); return {}; }
    return dir;
}
