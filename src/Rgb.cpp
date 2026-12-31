#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include "Rgb.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <exception>
#include <set>

#pragma comment(lib, "ws2_32.lib")

namespace {

using Clock = std::chrono::steady_clock;

// Newest protocol we speak. 6 (OpenRGB 1.0+) has stable device ids and confirms every command; older
// servers are used at their own version, down to 1 (OpenRGB 0.5).
constexpr uint32_t kNewest = 6, kFallback = 3;
constexpr uint32_t kMaxPacket = 8u << 20;

enum : uint32_t {
    PKT_COUNT = 0, PKT_DATA = 1, PKT_ACK = 10, PKT_VERSION = 40, PKT_CLIENT_NAME = 50, PKT_LIST_UPDATED = 100,
    PKT_RESIZE_ZONE = 1000, PKT_UPDATE_LEDS = 1050, PKT_UPDATE_MODE = 1101,
};
enum : uint32_t {
    F_SPEED = 1u << 0, F_BRIGHTNESS = 1u << 4, F_PER_LED = 1u << 5, F_MODE_COLORS = 1u << 6, F_AUTO_SAVE = 1u << 9,
};
enum : uint32_t { COLORS_PER_LED = 1, COLORS_MODE = 2 };

struct Mode {
    std::string name;
    int32_t value = 0;
    uint32_t flags = 0, speedMin = 0, speedMax = 0, brightMin = 0, brightMax = 0, colorsMin = 0, colorsMax = 0;
    uint32_t speed = 0, brightness = 0, direction = 0, colorMode = 0;
    std::vector<uint32_t> colors;
};

struct Zone {
    std::string name;
    int min = 0, max = 0, count = 0;
    bool resizable = false;
};

struct Device {
    uint32_t id = 0;                  // what the server calls it (an index before protocol 6)
    std::wstring label;               // unique display name
    std::vector<Zone> zones;
    int pending = 0;                  // commands the server has not confirmed yet (protocol 6)
    Clock::time_point sentAt{}, sentAtLeds{};
    std::string name;
    int type = 0;
    std::vector<Mode> modes;
    size_t leds = 0;
    int direct = -1;                  // index of a live "Direct" mode, when streaming is safe
    bool controlled = false;          // we changed this device's lights
    bool inDirect = false;
    std::string applied;              // what was last sent to a device that uses built-in effects
    std::vector<uint32_t> last;
};

// ------------------------------------------------------- byte buffers ----

struct Reader {
    const std::vector<uint8_t>& b;
    size_t p = 0;
    bool ok = true;
    template <class T> T Get() {
        T v{};
        if (!ok || b.size() - p < sizeof(T)) { ok = false; return v; }
        memcpy(&v, b.data() + p, sizeof(T));
        p += sizeof(T);
        return v;
    }
    void Skip(size_t n) { if (!ok || b.size() - p < n) ok = false; else p += n; }
    std::string Str() {
        const size_t n = Get<uint16_t>();
        if (!ok || b.size() - p < n) { ok = false; return {}; }
        std::string s((const char*)b.data() + p, n);
        p += n;
        while (!s.empty() && s.back() == '\0') s.pop_back();
        return s;
    }
};

struct Writer {
    std::vector<uint8_t> b;
    template <class T> void Put(T v) {
        const size_t n = b.size();
        b.resize(n + sizeof(T));
        memcpy(b.data() + n, &v, sizeof(T));
    }
    void Str(const std::string& s) {
        Put((uint16_t)(s.size() + 1));
        b.insert(b.end(), s.begin(), s.end());
        b.push_back(0);
    }
    void PatchSize() { const uint32_t n = (uint32_t)b.size(); memcpy(b.data(), &n, 4); }   // data_size field
};

std::wstring Wide(const std::string& s) {
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
    return w;
}

std::string LowerA(std::string s) {
    for (char& c : s) if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
    return s;
}

// --------------------------------------------------------- connection ----

class Link {
public:
    ~Link() { Close(); }
    bool Connected() const { return s_ != INVALID_SOCKET; }
    void Close() { if (s_ != INVALID_SOCKET) { closesocket(s_); s_ = INVALID_SOCKET; } }

    bool Connect() {
        Close();
        SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (s == INVALID_SOCKET) return false;
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_port = htons(6742);
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);      // this PC only
        u_long nb = 1;
        ioctlsocket(s, FIONBIO, &nb);
        bool ok = connect(s, (sockaddr*)&a, sizeof(a)) == 0;
        if (!ok && WSAGetLastError() == WSAEWOULDBLOCK) {
            fd_set w;
            FD_ZERO(&w);
            FD_SET(s, &w);
            timeval tv{ 0, 700000 };
            ok = select(0, nullptr, &w, nullptr, &tv) == 1;
        }
        if (!ok) { closesocket(s); return false; }
        nb = 0;
        ioctlsocket(s, FIONBIO, &nb);
        DWORD ms = 4000;
        setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char*)&ms, sizeof(ms));
        setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char*)&ms, sizeof(ms));
        BOOL nodelay = TRUE;
        setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char*)&nodelay, sizeof(nodelay));
        s_ = s;
        return true;
    }

    bool Send(uint32_t dev, uint32_t id, const std::vector<uint8_t>& data) {
        Writer w;
        w.b = { 'O', 'R', 'G', 'B' };
        w.Put(dev);
        w.Put(id);
        w.Put((uint32_t)data.size());
        w.b.insert(w.b.end(), data.begin(), data.end());
        size_t off = 0;
        while (off < w.b.size()) {
            const int n = send(s_, (const char*)w.b.data() + off, (int)(w.b.size() - off), 0);
            if (n <= 0) { Close(); return false; }
            off += (size_t)n;
        }
        return true;
    }

    // Reads one packet; blocks up to the socket timeout.
    bool Receive(uint32_t& id, std::vector<uint8_t>& data) {
        uint8_t h[16];
        if (!ReadAll(h, sizeof(h)) || memcmp(h, "ORGB", 4) != 0) { Close(); return false; }
        uint32_t size = 0;
        memcpy(&id, h + 8, 4);
        memcpy(&size, h + 12, 4);
        if (size > kMaxPacket) { Close(); return false; }
        data.resize(size);
        if (size && !ReadAll(data.data(), size)) { Close(); return false; }
        if (id == PKT_LIST_UPDATED) { listChanged = true; changedAt = Clock::now(); }
        if (id == PKT_ACK) { uint32_t dev = 0; memcpy(&dev, h + 4, 4); acks.push_back(dev); }
        return true;
    }

    // Waits for a reply, skipping notifications that arrive in between.
    bool Expect(uint32_t id, std::vector<uint8_t>& data) {
        const auto end = Clock::now() + std::chrono::seconds(8);
        uint32_t got = 0;
        while (Clock::now() < end) {
            if (!Receive(got, data)) return false;
            if (got == id) return true;
        }
        Close();
        return false;
    }

    // Handles anything the server sent on its own (also notices a closed connection).
    void Pump() {
        while (Connected()) {
            fd_set r;
            FD_ZERO(&r);
            FD_SET(s_, &r);
            timeval tv{ 0, 0 };
            if (select(0, &r, nullptr, nullptr, &tv) != 1) return;
            uint32_t id = 0;
            std::vector<uint8_t> d;
            if (!Receive(id, d)) return;
        }
    }

    bool listChanged = false;
    Clock::time_point changedAt{};
    std::vector<uint32_t> acks;       // device ids of confirmed commands
    uint32_t version = 0;

private:
    bool ReadAll(uint8_t* p, size_t n) {
        while (n) {
            const int r = recv(s_, (char*)p, (int)n, 0);
            if (r <= 0) return false;
            p += r;
            n -= (size_t)r;
        }
        return true;
    }
    SOCKET s_ = INVALID_SOCKET;
};

// ------------------------------------------------------------ devices ----

Mode ReadMode(Reader& r, uint32_t ver) {
    Mode m;
    m.name = r.Str();
    if (ver < 6) m.value = r.Get<int32_t>();
    const bool bright = ver >= 3;
    m.flags = r.Get<uint32_t>();
    m.speedMin = r.Get<uint32_t>();
    m.speedMax = r.Get<uint32_t>();
    if (bright) { m.brightMin = r.Get<uint32_t>(); m.brightMax = r.Get<uint32_t>(); }
    m.colorsMin = r.Get<uint32_t>();
    m.colorsMax = r.Get<uint32_t>();
    m.speed = r.Get<uint32_t>();
    if (bright) m.brightness = r.Get<uint32_t>();
    m.direction = r.Get<uint32_t>();
    m.colorMode = r.Get<uint32_t>();
    const int n = r.Get<uint16_t>();
    for (int i = 0; i < n && r.ok; ++i) m.colors.push_back(r.Get<uint32_t>());
    return m;
}

bool ReadDevice(const std::vector<uint8_t>& data, Device& d, uint32_t ver) {
    Reader r{ data };
    r.Get<uint32_t>();                                   // data_size
    d.type = r.Get<int32_t>();
    d.name = r.Str();
    for (int i = 0; i < 5; ++i) r.Str();                 // vendor, description, version, serial, location
    const int modes = r.Get<uint16_t>();
    r.Get<int32_t>();                                    // active mode
    for (int i = 0; i < modes && r.ok; ++i) d.modes.push_back(ReadMode(r, ver));
    const int zones = r.Get<uint16_t>();
    for (int i = 0; i < zones && r.ok; ++i) {
        Zone z;
        z.name = r.Str();
        r.Get<int32_t>();                                // type
        z.min = (int)r.Get<uint32_t>();
        z.max = (int)r.Get<uint32_t>();
        z.count = (int)r.Get<uint32_t>();
        r.Skip(r.Get<uint16_t>());                       // matrix map
        if (ver >= 4)
            for (int k = r.Get<uint16_t>(); k > 0 && r.ok; --k) {
                r.Str();
                r.Skip(12);                              // type, start, count
                if (ver >= 6) { r.Skip(r.Get<uint16_t>()); r.Skip(4); }
            }
        z.resizable = z.max > z.min && z.min >= 0;
        if (ver >= 5) {
            const uint32_t zoneFlags = r.Get<uint32_t>();
            z.resizable = z.resizable && (zoneFlags & 3) != 0;                     // "size is configurable"
        }
        if (ver >= 6) {
            r.Get<int32_t>();
            for (int k = r.Get<uint16_t>(); k > 0 && r.ok; --k) ReadMode(r, ver);
            r.Str();
        }
        d.zones.push_back(std::move(z));
    }
    d.leds = r.Get<uint16_t>();
    if (!r.ok || d.modes.empty()) return false;

    // Streaming colors is only done on devices that are built for it and have a live "Direct" mode:
    // fan hubs and coolers, LED strips, keyboards, mice, headsets, speakers, cases, accessories.
    // Motherboards, RAM and graphics cards may write every update to their own flash memory (ASRock
    // boards do), so those only ever get a single command per change and run built-in effects.
    const bool live = (d.type >= 3 && d.type <= 10) || d.type == 12 || d.type == 15 || d.type == 17 || d.type == 18;
    if (live)
        for (size_t i = 0; i < d.modes.size(); ++i)
            if (LowerA(d.modes[i].name) == "direct" && !(d.modes[i].flags & F_AUTO_SAVE)) d.direct = (int)i;
    return true;
}

// Remembers that the server owes us a confirmation, so slow devices are never flooded.
bool Sent(Link& link, Device& d, bool ok) {
    if (ok && link.version >= 6) { ++d.pending; d.sentAt = Clock::now(); }
    return ok;
}

bool SendMode(Link& link, Device& d, int index, const Mode& m) {
    Writer w;
    w.Put((uint32_t)0);
    w.Put((int32_t)index);
    w.Str(m.name);
    const bool bright = link.version >= 3;
    if (link.version < 6) w.Put(m.value);
    w.Put(m.flags);
    w.Put(m.speedMin);
    w.Put(m.speedMax);
    if (bright) { w.Put(m.brightMin); w.Put(m.brightMax); }
    w.Put(m.colorsMin);
    w.Put(m.colorsMax);
    w.Put(m.speed);
    if (bright) w.Put(m.brightness);
    w.Put(m.direction);
    w.Put(m.colorMode);
    w.Put((uint16_t)m.colors.size());
    for (uint32_t c : m.colors) w.Put(c);
    w.PatchSize();
    return Sent(link, d, link.Send(d.id, PKT_UPDATE_MODE, w.b));
}

bool SendLeds(Link& link, Device& d, const std::vector<uint32_t>& colors) {
    Writer w;
    w.Put((uint32_t)0);
    w.Put((uint16_t)colors.size());
    for (uint32_t c : colors) w.Put(c);
    w.PatchSize();
    return Sent(link, d, link.Send(d.id, PKT_UPDATE_LEDS, w.b));
}

// Reads the device list. If it changes meanwhile, link.listChanged is left set and the caller retries.
bool Enumerate(Link& link, std::vector<Device>& devs) {
    std::vector<uint8_t> d;
    std::vector<Device> old = std::move(devs);
    devs.clear();
    link.listChanged = false;
    link.acks.clear();
    if (!link.Send(0, PKT_COUNT, {}) || !link.Expect(PKT_COUNT, d) || d.size() < 4) return false;
    uint32_t n = 0;
    memcpy(&n, d.data(), 4);
    n = std::min(n, 256u);
    std::vector<uint32_t> ids(n);
    for (uint32_t i = 0; i < n; ++i) ids[i] = i;
    if (link.version >= 6) {
        if (d.size() < 4 + 4 * (size_t)n) return false;
        if (n) memcpy(ids.data(), d.data() + 4, 4 * (size_t)n);
    }
    for (uint32_t i = 0; i < n && !link.listChanged; ++i) {
        Writer w;
        if (link.version < 6) w.Put(link.version);
        if (!link.Send(ids[i], PKT_DATA, w.b) || !link.Expect(PKT_DATA, d)) return false;
        Device dev;
        if (!ReadDevice(d, dev, link.version)) continue;          // unreadable: leave that one alone
        dev.id = ids[i];
        const std::wstring base = Wide(dev.name);
        dev.label = base;
        for (int k = 2; std::any_of(devs.begin(), devs.end(), [&](const Device& o) { return o.label == dev.label; }); ++k)
            dev.label = base + L" (" + std::to_wstring(k) + L")";
        for (const Device& o : old) {
            if (o.label != dev.label) continue;
            dev.controlled = o.controlled;
            if (link.version >= 6 && o.id == dev.id && o.leds == dev.leds) {   // same device, nothing to resend
                dev.applied = o.applied;
                dev.inDirect = o.inDirect;
                dev.last = o.last;
            }
        }
        devs.push_back(std::move(dev));
    }
    if (n > 0 && devs.empty() && !link.listChanged) return false;  // nothing readable: wrong format
    return link.Connected();
}
// ------------------------------------------------------------- colors ----

uint32_t Pack(float r, float g, float b) {
    auto q = [](float v) { return (uint32_t)std::lround(std::clamp(v, 0.0f, 1.0f) * 255); };
    return q(r) | (q(g) << 8) | (q(b) << 16);            // OpenRGB order: 0x00BBGGRR
}

uint32_t Scaled(unsigned rgb, float k) {
    return Pack(((rgb >> 16) & 255) / 255.0f * k, ((rgb >> 8) & 255) / 255.0f * k, (rgb & 255) / 255.0f * k);
}

uint32_t Hue(float h, float v) {                          // h in turns
    h = (h - std::floor(h)) * 6;
    const float x = 1 - std::fabs(std::fmod(h, 2.0f) - 1);
    switch ((int)h) {
    case 0: return Pack(v, x * v, 0);
    case 1: return Pack(x * v, v, 0);
    case 2: return Pack(0, v, x * v);
    case 3: return Pack(0, x * v, v);
    case 4: return Pack(x * v, 0, v);
    default: return Pack(v, 0, x * v);
    }
}

int FindMode(const Device& d, std::initializer_list<const char*> names) {
    for (const char* n : names)
        for (size_t i = 0; i < d.modes.size(); ++i)
            if (LowerA(d.modes[i].name) == n) return (int)i;
    return -1;
}

uint32_t Between(uint32_t lo, uint32_t hi, int percent) {  // lo may be larger than hi (inverted speeds)
    return (uint32_t)((int64_t)lo + ((int64_t)hi - (int64_t)lo) * percent / 100);
}

// One command (plus colors) that switches a device to one of its own effects.
bool ApplyBuiltIn(Link& link, Device& d, const RgbSettings& s, bool off) {
    int mi = -1;
    if (off) mi = FindMode(d, { "off" });
    else if (s.effect == 1) mi = FindMode(d, { "breathing", "pulse" });
    else if (s.effect == 2) mi = FindMode(d, { "spectrum cycle", "color cycle", "colour cycle", "cycle", "rainbow" });
    else if (s.effect == 3) mi = FindMode(d, { "rainbow wave", "rainbow", "wave", "spectrum wave", "spectrum cycle", "color cycle" });
    if (mi < 0) mi = FindMode(d, { "static", "direct", "custom" });
    if (mi < 0) return true;                              // nothing this device can do

    Mode m = d.modes[(size_t)mi];
    const bool hwBright = (m.flags & F_BRIGHTNESS) && m.brightMax != m.brightMin;
    if (m.flags & F_SPEED) m.speed = Between(m.speedMin, m.speedMax, s.speed);
    if (hwBright && !off) m.brightness = Between(m.brightMin, m.brightMax, s.brightness);
    const uint32_t c = off ? 0 : Scaled(s.color, hwBright ? 1.0f : s.brightness / 100.0f);
    const bool perLed = (m.flags & F_PER_LED) != 0;
    if (perLed) m.colorMode = COLORS_PER_LED;
    else if (m.flags & F_MODE_COLORS) {
        m.colorMode = COLORS_MODE;
        m.colors.assign(std::max<size_t>({ m.colors.size(), m.colorsMin, 1 }), c);
    }
    if (!SendMode(link, d, mi, m)) return false;
    return !perLed || d.leds == 0 || SendLeds(link, d, std::vector<uint32_t>(d.leds, c));
}

void Frame(const RgbSettings& s, double t, size_t n, std::vector<uint32_t>& out) {
    const float k = s.brightness / 100.0f;
    const double period = 10.0 - 0.09 * s.speed;          // 10 s slow ... 1 s fast
    const float ph = (float)std::fmod(t / period, 1.0);
    out.resize(n);
    for (size_t i = 0; i < n; ++i) {
        if (s.effect == 1) out[i] = Scaled(s.color, k * (0.5f - 0.5f * std::cos(ph * 6.2831853f)));
        else if (s.effect == 2) out[i] = Hue(ph, k);
        else if (s.effect == 3) out[i] = Hue(ph + (float)i / (float)std::max<size_t>(n, 8), k);
        else out[i] = Scaled(s.color, k);
    }
}

} // namespace

// ---------------------------------------------------------- controller ----

void RgbController::Start(void (*notify)()) {
    if (thread_.joinable()) return;
    notify_ = notify;
    stop_ = false;
    thread_ = std::thread([this] { Run(); });
}

void RgbController::Stop() {
    if (!thread_.joinable()) return;
    { std::lock_guard l(mu_); stop_ = true; }
    cv_.notify_all();
    thread_.join();
}

void RgbController::Set(const RgbSettings& s, bool active, bool watch) {
    {
        std::lock_guard l(mu_);
        if (settings_ == s && active_ == active && watch_ == watch) return;
        settings_ = s;
        active_ = active;
        watch_ = watch;
        dirty_ = true;
    }
    cv_.notify_all();
}

RgbStatus RgbController::Status() {
    std::lock_guard l(mu_);
    return status_;
}

void RgbController::ReapplySoon() {
    { std::lock_guard l(mu_); reapply_ = true; }
    cv_.notify_all();
}

void RgbController::Run() {
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return;
    Link link;
    std::vector<Device> devs;
    std::vector<uint32_t> frame;
    std::set<std::string> resized;                        // header sizes already requested on this connection
    uint32_t newest = kNewest;
    const auto t0 = Clock::now();
    auto nextTry = t0, changedAt = t0 - std::chrono::seconds(1), reapplyAt = Clock::time_point::max();
    bool wasConnected = false;

    auto publish = [&](bool connected) {
        RgbStatus st;
        st.connected = connected;
        st.tried = true;
        if (connected)
            for (const auto& d : devs) {
                RgbDeviceInfo info{ d.label, (int)d.leds, {}, d.direct >= 0 };
                for (size_t z = 0; z < d.zones.size(); ++z)
                    if (d.zones[z].resizable) info.headers.push_back({ (int)z, Wide(d.zones[z].name), d.zones[z].count, d.zones[z].max });
                st.devices.push_back(std::move(info));
            }
        { std::lock_guard l(mu_); status_ = std::move(st); }
        if (notify_) notify_();
    };

    auto open = [&]() -> bool {
        std::vector<uint8_t> d;
        Writer ver;
        ver.Put(newest);
        if (!link.Connect() || !link.Send(0, PKT_VERSION, ver.b) || !link.Expect(PKT_VERSION, d) || d.size() < 4) return false;
        uint32_t server = 0;
        memcpy(&server, d.data(), 4);
        link.version = std::min(server, newest);
        if (link.version < 1) return false;
        const char name[] = "Rads";
        if (!link.Send(0, PKT_CLIENT_NAME, std::vector<uint8_t>(name, name + sizeof(name)))) return false;
        resized.clear();
        return Enumerate(link, devs);
    };

    for (bool stop = false; !stop;) {
        RgbSettings s;
        bool active, watch, animating = false;
        {
            std::lock_guard l(mu_);
            s = settings_;
            active = active_;
            watch = watch_;
            stop = stop_;
            if (dirty_) { changedAt = Clock::now(); dirty_ = false; }
            if (reapply_) { reapplyAt = Clock::now() + std::chrono::seconds(5); reapply_ = false; }
        }
        const auto now = Clock::now();

        try {
            if (!link.Connected()) {
                if (wasConnected) { wasConnected = false; devs.clear(); publish(false); }
                if (!stop && (active || watch) && now >= nextTry) {
                    bool ok = open();
                    if (!ok && newest > kFallback && link.version > kFallback) {   // try the older, simpler format
                        newest = kFallback;
                        ok = open();
                    }
                    if (!ok) { link.Close(); devs.clear(); newest = kNewest; }
                    wasConnected = ok;
                    publish(ok);
                    nextTry = Clock::now() + std::chrono::seconds(3);
                }
            } else {
                link.Pump();
                // OpenRGB announces every device it finds: wait until that calms down, then read the list once.
                if (link.Connected() && link.listChanged && now - link.changedAt >= std::chrono::milliseconds(800)) {
                    if (Enumerate(link, devs)) publish(true); else link.Close();
                }
                for (uint32_t id : link.acks)
                    for (Device& d : devs) if (d.id == id && d.pending > 0) --d.pending;
                link.acks.clear();
            }

            if (now >= reapplyAt) {
                reapplyAt = Clock::time_point::max();
                for (Device& d : devs) { d.applied.clear(); d.inDirect = false; d.last.clear(); }
            }

            // Device numbers may be stale while the list is changing, so nothing is sent until it is read again.
            // Wait for sliders to settle before talking to devices that may save every change.
            const bool settled = stop || now - changedAt >= std::chrono::milliseconds(400);
            const std::string want = std::to_string(s.effect) + "/" + std::to_string(s.color) + "/" +
                                     std::to_string(s.brightness) + "/" + std::to_string(s.speed);
            for (size_t i = 0; i < devs.size() && link.Connected() && !link.listChanged; ++i) {
                Device& d = devs[i];
                if (d.pending > 0) {
                    if (now - d.sentAt < std::chrono::seconds(4) && !stop) {       // still busy with the last command
                        animating = animating || (active && s.effect != 0 && d.direct >= 0);
                        continue;
                    }
                    d.pending = 0;
                }

                for (const auto& z : s.zones) {
                    if (stop || z.device != d.label || z.zone < 0 || z.zone >= (int)d.zones.size()) continue;
                    const Zone& zone = d.zones[(size_t)z.zone];
                    const int leds = std::clamp(z.leds, zone.min, zone.max);
                    if (!zone.resizable || zone.count == leds) continue;
                    if (!resized.insert(std::to_string(d.id) + "/" + std::to_string(z.zone) + "/" + std::to_string(leds)).second) continue;
                    Writer w;
                    w.Put((int32_t)z.zone);
                    w.Put((int32_t)leds);
                    if (!link.Send(d.id, PKT_RESIZE_ZONE, w.b)) break;
                    d.applied.clear();
                    d.last.clear();
                    link.listChanged = true;                                       // read the new layout
                    link.changedAt = now;
                }
                if (link.listChanged || !link.Connected()) break;

                const bool use = active && std::find(s.skip.begin(), s.skip.end(), d.label) == s.skip.end();
                if (d.direct >= 0) {
                    if ((!use && !d.controlled) || d.leds == 0) continue;
                    if (use) {
                        Frame(s, std::chrono::duration<double>(now - t0).count(), d.leds, frame);
                        if (s.effect != 0) animating = true;
                    } else {
                        frame.assign(d.leds, 0);
                    }
                    if (!d.inDirect) { d.inDirect = SendMode(link, d, d.direct, d.modes[(size_t)d.direct]); d.last.clear(); }
                    const bool refresh = use && now - d.sentAtLeds >= std::chrono::seconds(20);   // in case it was reset
                    if ((frame != d.last || refresh) && SendLeds(link, d, frame)) { d.last = frame; d.sentAtLeds = now; }
                    d.controlled = use;
                } else if (settled) {
                    if (use && d.applied != want) {
                        if (ApplyBuiltIn(link, d, s, false)) { d.applied = want; d.controlled = true; }
                    } else if (!use && d.controlled) {
                        if (ApplyBuiltIn(link, d, s, true)) { d.applied.clear(); d.controlled = false; }
                    }
                }
            }
        } catch (const std::exception&) {                 // e.g. out of memory on absurd data: start over
            link.Close();
            nextTry = Clock::now() + std::chrono::seconds(3);
        }
        if (stop) break;

        std::unique_lock l(mu_);
        // Servers that do not confirm commands get fewer frames, so slow fan hubs can keep up.
        if (!dirty_ && !stop_) cv_.wait_for(l, std::chrono::milliseconds(!animating ? 200 : link.version >= 6 ? 33 : 66));
    }
    link.Close();
    WSACleanup();
}