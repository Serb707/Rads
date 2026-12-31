// Draws the logo (src\Meter.cpp) into src\app.ico, sizes 16-256. Built and run by make-icon.ps1.
#include "../src/Meter.h"
#include <objidl.h>
#include <cstdio>
#pragma comment(lib, "gdiplus.lib")
#pragma comment(lib, "ole32.lib")
namespace gp = Gdiplus;
int wmain(int argc, wchar_t** argv) {
    if (argc < 2) return 1;
    ULONG_PTR token;
    gp::GdiplusStartupInput in;
    gp::GdiplusStartup(&token, &in, nullptr);
    CLSID png;
    (void)CLSIDFromString(L"{557CF406-1A04-11D3-9A73-0000F81EF32E}", &png);
    std::vector<std::vector<BYTE>> all;
    const int sizes[] = { 16, 20, 24, 32, 48, 64, 128, 256 };
    for (int n : sizes) {
        gp::Bitmap b(n, n, PixelFormat32bppARGB);
        { gp::Graphics g(&b); g.SetSmoothingMode(gp::SmoothingModeAntiAlias); g.SetPixelOffsetMode(gp::PixelOffsetModeHalf); DrawMeter(g, n / 2.0f, n / 2.0f, n / 2.0f); }
        IStream* s = nullptr;
        if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &s)) || b.Save(s, &png) != gp::Ok) return 2;
        STATSTG st{};
        s->Stat(&st, STATFLAG_NONAME);
        std::vector<BYTE> v((size_t)st.cbSize.QuadPart);
        s->Seek({}, STREAM_SEEK_SET, nullptr);
        s->Read(v.data(), (ULONG)v.size(), nullptr);
        s->Release();
        all.push_back(v);
    }
    FILE* f = nullptr;
    if (_wfopen_s(&f, argv[1], L"wb")) return 3;
    const WORD head[3] = { 0, 1, (WORD)all.size() };
    fwrite(head, 6, 1, f);
    DWORD at = 6 + 16 * (DWORD)all.size();
    for (size_t i = 0; i < all.size(); ++i) {
        const BYTE d = (BYTE)sizes[i];                      // 256 is written as 0
        const BYTE dims[4] = { d, d, 0, 0 };
        const WORD bits[2] = { 1, 32 };
        const DWORD size = (DWORD)all[i].size();
        fwrite(dims, 4, 1, f); fwrite(bits, 4, 1, f); fwrite(&size, 4, 1, f); fwrite(&at, 4, 1, f);
        at += size;
    }
    for (auto& v : all) fwrite(v.data(), v.size(), 1, f);
    fclose(f);
    gp::GdiplusShutdown(token);
}