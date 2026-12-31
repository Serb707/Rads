#define NOMINMAX
#define INITGUID
#include "Fps.h"
#include "Elevate.h"
#include <evntcons.h>
#include <evntrace.h>
#include <lm.h>
#include <sddl.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <vector>
namespace Gdiplus { using std::min; using std::max; }
#include <gdiplus.h>
#pragma comment(lib, "netapi32.lib")
#pragma comment(lib, "advapi32.lib")

namespace gp = Gdiplus;

namespace {

const GUID kDxgi  = { 0xca11c036, 0x0102, 0x4a2d, { 0xa6, 0xad, 0xf0, 0x3c, 0xfe, 0xd5, 0xd3, 0xc9 } };
const GUID kD3d9  = { 0x783aca0a, 0x790e, 0x4d7f, { 0x84, 0x51, 0xaa, 0x85, 0x05, 0x11, 0xc6, 0xb9 } };
const GUID kDxgk  = { 0x802ec45a, 0x1e99, 0x4b83, { 0x99, 0x20, 0x87, 0xc9, 0x82, 0x77, 0xba, 0x9d } };

// One listening session. Runs until Close(); Process() returns then.
class Tracer {
public:
    explicit Tracer(FpsShared* s) : shared_(s) { LARGE_INTEGER f; QueryPerformanceFrequency(&f); freq_ = (double)f.QuadPart; }
    ~Tracer() { Close(); }

    // 0, or a Windows error (ERROR_ACCESS_DENIED: not allowed to listen)
    ULONG Open(const wchar_t* name) {
        name_ = name;
        ULONG e = Create();
        if (e == ERROR_ALREADY_EXISTS) {                  // left over from a crash
            Control(0, EVENT_TRACE_CONTROL_STOP);
            e = Create();
        }
        if (e) { session_ = 0; return e; }
        // DirectX 10 to 12 and Direct3D 9 say when a program shows a frame. Vulkan and OpenGL don't, but the graphics kernel does.
        if ((e = Listen(kDxgi, 0x2, { 42, 55 })) != 0) { Close(); return e; }
        Listen(kD3d9, 0x2, { 1 });
        Listen(kDxgk, 0x8000000, { 184 });
        EVENT_TRACE_LOGFILEW log{};
        log.LoggerName = name_.data();
        log.ProcessTraceMode = PROCESS_TRACE_MODE_REAL_TIME | PROCESS_TRACE_MODE_EVENT_RECORD | PROCESS_TRACE_MODE_RAW_TIMESTAMP;
        log.EventRecordCallback = [](EVENT_RECORD* r) { static_cast<Tracer*>(r->UserContext)->On(*r); };
        log.Context = this;
        trace_ = OpenTraceW(&log);
        if (trace_ == INVALID_PROCESSTRACE_HANDLE) { e = GetLastError(); Close(); return e ? e : ERROR_GEN_FAILURE; }
        return 0;
    }
    void Process() { ProcessTrace(&trace_, 1, nullptr, nullptr); }
    void Close() {
        if (session_) Control(session_, EVENT_TRACE_CONTROL_STOP);
        session_ = 0;
        if (trace_ != INVALID_PROCESSTRACE_HANDLE) CloseTrace(trace_);
        trace_ = INVALID_PROCESSTRACE_HANDLE;
    }

    // Works out the numbers from the frames seen so far.
    void Publish() {
        Control(session_, EVENT_TRACE_CONTROL_FLUSH);
        std::lock_guard<std::mutex> lock(mu_);
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        // What the program itself reports is best; the kernel's view is only for programs that report nothing.
        const std::deque<LONGLONG>* best = nullptr;
        for (int kind = 0; kind < 3 && !best; ++kind) {
            size_t most = 0;
            for (auto& [key, times] : frames_) {
                if (key.first != kind || times.size() < 3 || (double)(now.QuadPart - times.back()) > 1.5 * freq_) continue;
                const size_t recent = (size_t)(times.end() - std::lower_bound(times.begin(), times.end(), times.back() - (LONGLONG)freq_));
                if (recent > most) { most = recent; best = &times; }        // the busiest window of the program
            }
        }
        float fps = 0, low = 0;
        if (best) {
            const auto from = std::lower_bound(best->begin(), best->end(), best->back() - (LONGLONG)(freq_ * 1.0));
            const size_t n = (size_t)(best->end() - from);
            if (n >= 2) fps = (float)((double)(n - 1) * freq_ / (double)std::max<LONGLONG>(1, best->back() - *from));
            std::vector<LONGLONG> gaps;
            for (size_t i = 1; i < best->size(); ++i) gaps.push_back((*best)[i] - (*best)[i - 1]);
            if (gaps.size() >= 100) {
                const size_t k = std::max<size_t>(1, gaps.size() / 100);
                std::partial_sort(gaps.begin(), gaps.begin() + (ptrdiff_t)k, gaps.end(), std::greater<>());
                double sum = 0;
                for (size_t i = 0; i < k; ++i) sum += (double)gaps[i];
                low = (float)(k * freq_ / sum);
            }
        }
        shared_->fps = fps;
        shared_->low = low;
    }

private:
    struct Props { EVENT_TRACE_PROPERTIES p; wchar_t name[128]; };
    static void Fill(Props& x) {
        x = {};
        x.p.Wnode.BufferSize = sizeof(x);
        x.p.Wnode.Flags = WNODE_FLAG_TRACED_GUID;
        x.p.Wnode.ClientContext = 1;                     // times from the performance counter
        x.p.LoggerNameOffset = offsetof(Props, name);
    }
    ULONG Create() {
        Props x;
        Fill(x);
        x.p.LogFileMode = EVENT_TRACE_REAL_TIME_MODE;
        x.p.BufferSize = 64;
        x.p.MinimumBuffers = 8;
        x.p.MaximumBuffers = 32;
        x.p.FlushTimer = 1;                              // seconds; Publish asks for more
        return StartTraceW(&session_, name_.c_str(), &x.p);
    }
    void Control(TRACEHANDLE h, ULONG code) { Props x; Fill(x); ControlTraceW(h, name_.c_str(), &x.p, code); }

    ULONG Listen(const GUID& provider, ULONGLONG keyword, std::initializer_list<USHORT> ids) {
        BYTE buf[64]{};                                   // only these events, so the log stays tiny
        auto* f = reinterpret_cast<EVENT_FILTER_EVENT_ID*>(buf);
        f->FilterIn = TRUE;
        for (USHORT id : ids) f->Events[f->Count++] = id;
        EVENT_FILTER_DESCRIPTOR d{ (ULONGLONG)(ULONG_PTR)f, (ULONG)(offsetof(EVENT_FILTER_EVENT_ID, Events) + sizeof(USHORT) * f->Count), EVENT_FILTER_TYPE_EVENT_ID };
        ENABLE_TRACE_PARAMETERS p{};
        p.Version = ENABLE_TRACE_PARAMETERS_VERSION_2;
        p.EnableFilterDesc = &d;
        p.FilterDescCount = 1;
        return EnableTraceEx2(session_, &provider, EVENT_CONTROL_CODE_ENABLE_PROVIDER, TRACE_LEVEL_VERBOSE, keyword, 0, 0, &p);
    }

    void On(const EVENT_RECORD& r) {
        const DWORD want = shared_->target;
        if (!want || r.EventHeader.ProcessId != want) return;
        const USHORT id = r.EventHeader.EventDescriptor.Id;
        int kind;
        ULONGLONG chain = 0;
        if (r.EventHeader.ProviderId == kDxgi && (id == 42 || id == 55)) {
            const size_t ptr = (r.EventHeader.Flags & EVENT_HEADER_FLAG_32_BIT_HEADER) ? 4 : 8;
            DWORD flags = 0;
            if (r.UserDataLength >= ptr + 4) {
                std::memcpy(&chain, r.UserData, ptr);
                std::memcpy(&flags, (const BYTE*)r.UserData + ptr, 4);
            }
            if (flags & 1) return;                        // DXGI_PRESENT_TEST: nothing is shown
            kind = 0;
        } else if (r.EventHeader.ProviderId == kD3d9 && id == 1) kind = 1;
        else if (r.EventHeader.ProviderId == kDxgk && id == 184) kind = 2;
        else return;
        std::lock_guard<std::mutex> lock(mu_);
        if (want != seen_) { seen_ = want; frames_.clear(); }
        if (frames_.size() > 24) frames_.clear();
        auto& t = frames_[{ kind, chain }];
        const LONGLONG at = r.EventHeader.TimeStamp.QuadPart;
        if (!t.empty() && at <= t.back()) return;
        if (!t.empty() && (double)(at - t.back()) > 2 * freq_) t.clear();     // it was paused, that isn't a slow frame
        t.push_back(at);
        while (t.size() > 2 && ((double)(at - t.front()) > 10 * freq_ || t.size() > 12000)) t.pop_front();
    }

    FpsShared* shared_;
    std::wstring name_;
    double freq_ = 1;
    TRACEHANDLE session_ = 0, trace_ = INVALID_PROCESSTRACE_HANDLE;
    std::mutex mu_;
    DWORD seen_ = 0;
    std::map<std::pair<int, ULONGLONG>, std::deque<LONGLONG>> frames_;
};

// Listens until one of the handles is set or shared->stop. Returns a Windows error if it can't.
ULONG Listen(FpsShared* s, const wchar_t* name, std::initializer_list<HANDLE> until, const std::function<void()>& started) {
    Tracer t(s);
    if (const ULONG e = t.Open(name)) return e;
    started();
    std::thread pump([&t] { t.Process(); });
    const std::vector<HANDLE> h(until);
    while (!s->stop && WaitForMultipleObjects((DWORD)h.size(), h.data(), FALSE, 200) == WAIT_TIMEOUT) t.Publish();
    t.Close();
    pump.join();
    s->fps = s->low = 0;
    return 0;
}

std::wstring MapName(DWORD pid) { return L"Local\\SerbiaWareFps-" + std::to_wstring(pid); }

// So that no administrator prompt is needed after the next sign-in.
bool LetUserListen(HANDLE process) {
    HANDLE token = nullptr;
    BYTE user[256], group[SECURITY_MAX_SID_SIZE];
    DWORD n = 0, size = sizeof(group);
    if (!OpenProcessToken(process, TOKEN_QUERY, &token)) return false;
    const bool ok = GetTokenInformation(token, TokenUser, user, sizeof(user), &n) && CreateWellKnownSid(WinBuiltinPerfLoggingUsersSid, nullptr, group, &size);
    CloseHandle(token);
    wchar_t name[256], domain[256];
    DWORD nn = 256, nd = 256;
    SID_NAME_USE use;
    if (!ok || !LookupAccountSidW(nullptr, group, name, &nn, domain, &nd, &use)) return false;      // the group's name depends on Windows' language
    LOCALGROUP_MEMBERS_INFO_0 m{ reinterpret_cast<TOKEN_USER*>(user)->User.Sid };
    const NET_API_STATUS e = NetLocalGroupAddMembers(nullptr, name, 0, reinterpret_cast<LPBYTE>(&m), 1);
    return e == NERR_Success || e == ERROR_MEMBER_IN_ALIAS;
}

} // namespace

int FpsHelper(const std::wstring& args) {
    const DWORD pid = wcstoul(args.c_str(), nullptr, 10);
    HANDLE app = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!app) return 1;
    HANDLE map = OpenFileMappingW(FILE_MAP_READ | FILE_MAP_WRITE, FALSE, MapName(pid).c_str());
    auto* s = map ? static_cast<FpsShared*>(MapViewOfFile(map, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, sizeof(FpsShared))) : nullptr;
    if (!s) return 2;
    const ULONG e = Listen(s, L"SerbiaWareFpsHelper", { app }, [s] { s->ready = 1; });
    if (e) s->ready = 2;
    return e ? 3 : 0;
}

int FpsAllow(const std::wstring& args) {
    HANDLE app = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, wcstoul(args.c_str(), nullptr, 10));
    if (!app) return 1;
    const bool ok = LetUserListen(app);
    CloseHandle(app);
    return ok ? 0 : 2;
}

void FpsMeter::Start(HWND owner, bool ask) {
    if (thread_.joinable()) {
        if (state_ == Starting || state_ == Running) return;
        Stop();
    }
    stop_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    PSECURITY_DESCRIPTOR sd = nullptr;                   // this user and administrators
    ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;;GA;;;OW)(A;;GA;;;BA)", SDDL_REVISION_1, &sd, nullptr);
    SECURITY_ATTRIBUTES sa{ sizeof(sa), sd, FALSE };
    map_ = CreateFileMappingW(INVALID_HANDLE_VALUE, &sa, PAGE_READWRITE, 0, sizeof(FpsShared), MapName(GetCurrentProcessId()).c_str());
    if (sd) LocalFree(sd);
    shared_ = map_ ? static_cast<FpsShared*>(MapViewOfFile(map_, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, sizeof(FpsShared))) : nullptr;
    if (!stop_ || !shared_) { state_ = Failed; return; }
    elevated_ = false;
    state_ = Starting;
    thread_ = std::thread([this, owner, ask] { Run(owner, ask); });
}

void FpsMeter::Run(HWND owner, bool ask) {
    const ULONG e = Listen(shared_, L"SerbiaWareFps", { stop_ }, [this] { state_ = Running; });
    if (!e) return;
    if (e != ERROR_ACCESS_DENIED) { state_ = Failed; return; }
    if (!ask) { state_ = Denied; return; }
    elevated_ = true;
    wchar_t self[MAX_PATH * 2];
    GetModuleFileNameW(nullptr, self, (DWORD)std::size(self));
    DWORD error = 0;
    HANDLE helper = RunElevated(owner, self, L"--fps " + std::to_wstring(GetCurrentProcessId()), error, stop_);
    if (!helper) { state_ = error == ERROR_CANCELLED ? Denied : Failed; return; }
    HANDLE waits[] = { stop_, helper };
    while (WaitForMultipleObjects(2, waits, FALSE, 100) == WAIT_TIMEOUT) if (shared_->ready == 1) state_ = Running;
    if (WaitForSingleObject(stop_, 0) == WAIT_OBJECT_0) { shared_->stop = 1; WaitForSingleObject(helper, 3000); }
    else state_ = Failed;                                // it ended by itself
    shared_->fps = shared_->low = 0;
    CloseHandle(helper);
}

void FpsMeter::Stop() {
    if (stop_) SetEvent(stop_);
    if (thread_.joinable()) thread_.join();
    if (shared_) UnmapViewOfFile(shared_);
    if (map_) CloseHandle(map_);
    if (stop_) CloseHandle(stop_);
    shared_ = nullptr;
    map_ = stop_ = nullptr;
    state_ = Off;
}

// ---------------------------------------------------------------- overlay ----

SIZE DrawFps(gp::Graphics& gr, float x, float y, const FpsSettings& s, int fps, int low) {
    const float px = (float)s.size, pad = s.panel ? std::round(px * 0.38f) : 2.0f;
    gp::FontFamily semi(L"Segoe UI Semibold"), plain(L"Segoe UI");
    const gp::FontFamily& f = semi.IsAvailable() ? semi : plain;
    gp::Font big(&f, px, gp::FontStyleRegular, gp::UnitPixel), small_(&f, std::max(9.0f, px * 0.58f), gp::FontStyleRegular, gp::UnitPixel);
    gp::StringFormat fmt(gp::StringFormat::GenericTypographic());
    auto width = [&](const std::wstring& t, const gp::Font& font) { gp::RectF r; gr.MeasureString(t.c_str(), -1, &font, gp::PointF(0, 0), &fmt, &r); return r.Width; };
    const std::wstring number = std::to_wstring(fps), lowText = std::to_wstring(low);
    // Room for three digits, so the box doesn't jump between 99 and 100.
    const float digits = std::max(width(L"000", big), width(number, big)), unit = width(L"FPS", small_), gap = px * 0.25f;
    const bool showLow = s.low;
    const float line2 = showLow ? px * 0.82f : 0, w = pad * 2 + digits + gap + unit, h = pad * 1.4f + px * 1.12f + line2;
    gr.SetSmoothingMode(gp::SmoothingModeAntiAlias);
    gr.SetTextRenderingHint(gp::TextRenderingHintAntiAliasGridFit);
    if (s.panel) {
        const float r = std::min(px * 0.45f, h / 2) * 2;
        gp::GraphicsPath p;
        p.AddArc(x, y, r, r, 180, 90); p.AddArc(x + w - r, y, r, r, 270, 90); p.AddArc(x + w - r, y + h - r, r, r, 0, 90); p.AddArc(x, y + h - r, r, r, 90, 90);
        p.CloseFigure();
        gp::SolidBrush back(gp::Color(165, 10, 11, 14));
        gr.FillPath(&back, &p);
    }
    const gp::Color c(255, (BYTE)(s.color >> 16), (BYTE)(s.color >> 8), (BYTE)s.color);
    auto text = [&](const std::wstring& t, const gp::Font& font, float tx, float ty, const gp::Color& col) {
        gp::SolidBrush edge(gp::Color(s.panel ? 90 : 200, 0, 0, 0)), b(col);
        gr.DrawString(t.c_str(), -1, &font, gp::PointF(tx + 1, ty + 1), &fmt, &edge);
        gr.DrawString(t.c_str(), -1, &font, gp::PointF(tx, ty), &fmt, &b);
    };
    const float top = y + pad * 0.45f;
    text(number, big, x + pad + digits - width(number, big), top, c);
    text(L"FPS", small_, x + pad + digits + gap, top + px * 0.50f, gp::Color(255, 225, 228, 234));
    if (showLow) {
        const std::wstring t = low > 0 ? L"1% low " + lowText : L"1% low –";
        text(t, small_, x + w - pad - width(t, small_), top + px * 1.25f, gp::Color(255, 190, 194, 203));
    }
    return { (LONG)std::ceil(w), (LONG)std::ceil(h) };
}

void FpsOverlay::Show(const FpsSettings& s, const RECT& area, int fps, int low) {
    if (!hwnd_) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = [](HWND h, UINT m, WPARAM w, LPARAM l) -> LRESULT { return m == WM_NCHITTEST ? HTTRANSPARENT : DefWindowProcW(h, m, w, l); };
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"SerbiaWareFpsOverlay";
        RegisterClassExW(&wc);
        hwnd_ = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, wc.lpszClassName, L"", WS_POPUP, 0, 0, 8, 8, nullptr, nullptr, wc.hInstance, nullptr);
        if (!hwnd_) return;
    }
    if (!shown_ || !(s == last_) || !EqualRect(&area, &area_) || fps != fps_ || low != low_) {
        const int W = s.size * 6 + 40, H = s.size * 3 + 20;
        BITMAPINFO bi{};
        bi.bmiHeader = { sizeof(bi.bmiHeader), W, -H, 1, 32, BI_RGB, 0, 0, 0, 0, 0 };
        void* bits = nullptr;
        HDC screen = GetDC(nullptr), mem = CreateCompatibleDC(screen);
        HBITMAP dib = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (dib) {
            HGDIOBJ old = SelectObject(mem, dib);
            SIZE used{};
            {
                gp::Bitmap bmp(W, H, W * 4, PixelFormat32bppPARGB, (BYTE*)bits);
                gp::Graphics gr(&bmp);
                gr.Clear(gp::Color(0, 0, 0, 0));
                used = DrawFps(gr, 0, 0, s, fps, low);
            }
            used.cx = std::min<LONG>(used.cx, W); used.cy = std::min<LONG>(used.cy, H);
            const int m = 12;
            POINT src{ 0, 0 }, pos{ s.corner % 2 ? area.right - used.cx - m : area.left + m, s.corner / 2 ? area.bottom - used.cy - m : area.top + m };
            BLENDFUNCTION blend{ AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
            UpdateLayeredWindow(hwnd_, screen, &pos, &used, mem, &src, 0, &blend, ULW_ALPHA);
            SelectObject(mem, old);
            DeleteObject(dib);
        }
        DeleteDC(mem);
        ReleaseDC(nullptr, screen);
        last_ = s; area_ = area; fps_ = fps; low_ = low;
    }
    SetWindowPos(hwnd_, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_SHOWWINDOW);
    shown_ = true;
}
