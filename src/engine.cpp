#include "engine.h"
#include "api.h"
#include "effects.h"
#include "synapse.h"
#include <initguid.h>
#include <cfgmgr32.h>
#include <hidclass.h>
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include <tlhelp32.h>
#include <algorithm>
#include <cwchar>

namespace rz {

namespace {

struct ChannelLink : Link {
    Channel ch;
    bool post(uint8_t cls, uint8_t id, uint8_t size, const std::vector<uint8_t>& args) override { return ch.post(cls, id, size, args); }
    std::function<bool()> stop;
    bool interrupted() override { return stop && stop(); }
    Status cmd(uint8_t cls, uint8_t id, uint8_t size, const std::vector<uint8_t>& args, std::vector<uint8_t>* out) override {
        return ch.transact(cls, id, size, args, out);
    }
};

// Overlapped reader for one input collection.
struct Reader {
    HANDLE h = INVALID_HANDLE_VALUE;
    OVERLAPPED ov{};
    uint8_t buf[64]{};
    DWORD len = 0;
    size_t model = 0;
    bool dead = false;

    bool open(const HidPath& p, size_t mi) {
        if (!p.inputLen || p.inputLen > sizeof buf) return false;
        model = mi;
        len = p.inputLen;
        h = CreateFileW(p.path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
        if (h == INVALID_HANDLE_VALUE) return false;
        ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        return ov.hEvent && arm();
    }
    bool arm() {
        ResetEvent(ov.hEvent);
        if (!ReadFile(h, buf, len, nullptr, &ov) && GetLastError() != ERROR_IO_PENDING) dead = true;
        return !dead;
    }
    ~Reader() {
        if (h != INVALID_HANDLE_VALUE) {
            DWORD n;
            if (CancelIoEx(h, &ov) || GetLastError() != ERROR_NOT_FOUND) GetOverlappedResult(h, &ov, &n, TRUE);
            CloseHandle(h);
        }
        if (ov.hEvent) CloseHandle(ov.hEvent);
    }
};

// Peak level of whatever the PC is playing. Windows measures it anyway; nothing is recorded.
struct AudioMeter {
    IAudioMeterInformation* m = nullptr;
    uint64_t retry = 0;
    bool com = false;
    float level(uint64_t now) {
        if (now >= retry) {                 // also follows a change of the default output device
            release();
            retry = now + 5000;
            if (!com) com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
            IMMDeviceEnumerator* en = nullptr;
            IMMDevice* dev = nullptr;
            if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), (void**)&en))) {
                if (SUCCEEDED(en->GetDefaultAudioEndpoint(eRender, eConsole, &dev))) {
                    dev->Activate(__uuidof(IAudioMeterInformation), CLSCTX_ALL, nullptr, (void**)&m);
                    dev->Release();
                }
                en->Release();
            }
        }
        float v = 0;
        if (m && FAILED(m->GetPeakValue(&v))) { release(); v = 0; }
        return v;
    }
    void release() { if (m) m->Release(); m = nullptr; }
    ~AudioMeter() { release(); if (com) CoUninitialize(); }
};

// Draws and sends the frames of effects the firmware does not have. Own thread and a precise timer: commands to the
// mouse, disk writes or a busy PC must not make the animation stutter. Every frame is exactly one 40 ms step further
// than the last one sent, so a hiccup can only pause the animation, never make it jump.
class Lamps {
public:
    ~Lamps() { stop(); }
    void start(size_t mice) {
        slots_.resize(mice);
        for (auto& s : slots_) s = std::make_unique<Slot>();
        th_ = std::thread([this] { run(); });
    }
    void stop() {
        if (!th_.joinable()) return;
        { std::lock_guard<std::mutex> g(mu_); quit_ = true; }
        SetEvent(wake_);
        th_.join();
        CloseHandle(wake_);
    }
    // Called by the engine thread whenever something may have changed.
    // `darkAt`: when the lights go out because the mouse rests, 0 = never.
    void update(size_t i, const Session& s, Link* link, uint64_t darkAt) {
        bool on = s.streaming();
        const Light& l = s.profile().light;
        std::lock_guard<std::mutex> g(mu_);
        Slot& q = *slots_[i];
        q.battery = s.st.battery;
        q.dimMoving = s.profile().dimMoving;
        q.darkAt = darkAt;
        if (q.on == on && (!on || (q.light.sameLook(l) && q.link == link && q.run == s.streamRun()))) {
            if (on || !drawnByPc(l)) q.light = l;       // new times apply without a restart; remembers an effect of the mouse itself
            return;
        }
        // A new preset blends in quickly. Lights that come on (mouse woke up, was touched, RzLite started) glow up slowly.
        const bool dark = !q.on || q.run != s.streamRun();
        if (on && dark && (q.light.sameLook(l) || !q.lit)) { q.glow = 0; q.fade = kBlend; q.shade = 1; }
        else if (on) { if (dark) q.raw = Frame{}; q.from = q.raw; q.fade = 0; }
        q.lit |= on;
        if (!q.light.sameLook(l)) q.fresh = true;
        q.on = on; q.light = l; q.link = link; q.run = s.streamRun();
        q.resend = true;
        SetEvent(wake_);
    }
    void tryRest(size_t i, int what) {
        std::lock_guard<std::mutex> g(mu_);
        slots_[i]->tryAt = what ? GetTickCount64() : 0;
        slots_[i]->tryWake = what == 2;
    }

private:
    static constexpr int kBlend = 12;               // frames, about half a second
    struct Slot { bool on = false, fresh = true, resend = true; Light light; bool dimMoving = false; uint64_t darkAt = 0; float shade = 1; Link* link = nullptr; int battery = -1, run = 0, fade = 0, quiet = 0; long long n = 0; Renderer r; Frame last{}, raw{}, from{}; Dimmer dim; int glow = 1 << 20; bool lit = false; uint64_t tryAt = 0; bool tryWake = false; };
    void run() {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
        HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, 2 /* high resolution */, TIMER_ALL_ACCESS);
        if (!timer) timer = CreateWaitableTimerExW(nullptr, nullptr, 0, TIMER_ALL_ACCESS);
        LARGE_INTEGER hz, t;
        QueryPerformanceFrequency(&hz);
        QueryPerformanceCounter(&t);
        const LONGLONG step = hz.QuadPart / 25;
        LONGLONG next = t.QuadPart;
        AudioMeter audio;
        for (;;) {
            bool any = false;
            {
                std::lock_guard<std::mutex> g(mu_);
                if (quit_) break;
                for (auto& s : slots_) any |= s->on;
            }
            if (!any) { WaitForSingleObject(wake_, INFINITE); QueryPerformanceCounter(&t); next = t.QuadPart; continue; }
            QueryPerformanceCounter(&t);
            if (t.QuadPart > next + 2 * step) next = t.QuadPart;        // the PC stalled: go on from here
            LARGE_INTEGER due;
            due.QuadPart = -(std::max<LONGLONG>)(1, (next - t.QuadPart) * 10000000 / hz.QuadPart);
            if (next > t.QuadPart && SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE)) WaitForSingleObject(timer, 1000);
            next += step;
            POINT p;
            if (GetCursorPos(&p) && (p.x != at_.x || p.y != at_.y)) { at_ = p; movedAt_ = next; }
            moving_ = next - movedAt_ < hz.QuadPart * 3 / 2;
            for (auto& s : slots_) draw(*s, audio);
        }
        CloseHandle(timer);
    }
    void draw(Slot& s, AudioMeter& audio) {
        std::lock_guard<std::mutex> g(mu_);         // the engine only blocks here when it changes the lighting
        if (!s.on || !s.link) return;
        if (s.fresh) { s.r.reset(); s.n = 0; s.fresh = false; }
        const Light& l = s.light;
        Frame f = s.r.render(l, s.n++ * Renderer::kStep + .001, l.effect == FX_AUDIO ? audio.level(GetTickCount64()) : 0, s.battery);
        if (s.fade < kBlend) {
            s.fade++;
            auto mix = [&](uint8_t a, uint8_t b) { return (uint8_t)((a * (kBlend - s.fade) + b * s.fade) / kBlend); };
            for (size_t i = 0; i < f.size(); i++) f[i] = {mix(s.from[i].r, f[i].r), mix(s.from[i].g, f[i].g), mix(s.from[i].b, f[i].b)};
        }
        float goal = s.dimMoving && moving_ ? .25f : 1.f;                   // about a second from one level to the other
        if (s.darkAt && l.fadeOut) {                                        // resting: burn down just before the lights go out
            uint64_t now = GetTickCount64();
            float left = now >= s.darkAt ? 0.f : (float)(s.darkAt - now) / (l.fadeOut * 100.f);
            if (left < 1) goal = (std::min)(goal, easeLight(left));
        }
        const float glowFrames = l.glowUp * 2.5f;
        s.shade += (std::max)(-.03f, (std::min)(glowFrames > 1 ? 1 / glowFrames : 1.f, goal - s.shade));      // brighter takes its time
        s.raw = f;
        float glow = 1;
        if (s.glow < glowFrames) glow = easeLight(s.glow++ / glowFrames);
        if (s.tryAt) {
            float v = restPreview((GetTickCount64() - s.tryAt) / 1000.f, l, s.tryWake);
            if (v < 0) s.tryAt = 0; else glow *= v;
        }
        f = s.dim.apply(f, s.shade * glow, l.brightness);
        if (f == s.last && !s.resend && ++s.quiet < 100) return;        // unchanged: save the radio
        s.quiet = 0;
        s.resend = false;
        s.last = f;
        std::vector<uint8_t> b{0, 0, 0, 0, 12};
        for (auto& c : f) { b.push_back(c.r); b.push_back(c.g); b.push_back(c.b); }
        s.link->post(15, 0x03, (uint8_t)b.size(), b);
        static FILE* trace = [] { wchar_t p[MAX_PATH]; FILE* o = nullptr; if (GetEnvironmentVariableW(L"RZLITE_TRACE", p, MAX_PATH)) _wfopen_s(&o, p, L"w"); return o; }();   // diagnostics only
        if (trace) {
            LARGE_INTEGER q, hz;
            QueryPerformanceCounter(&q);
            QueryPerformanceFrequency(&hz);
            fprintf(trace, "%.5f %lld", (double)q.QuadPart / hz.QuadPart, s.n - 1);
            for (size_t i = 5; i < b.size(); i++) fprintf(trace, " %d", b[i]);
            fputc('\n', trace);
            fflush(trace);
        }
    }
    std::mutex mu_;
    std::vector<std::unique_ptr<Slot>> slots_;
    std::thread th_;
    HANDLE wake_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    bool quit_ = false, moving_ = false;
    POINT at_{};
    LONGLONG movedAt_ = 0;
};

bool synapseRunning() {
    HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (s == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W e{};
    e.dwSize = sizeof e;
    bool hit = false;
    for (BOOL ok = Process32FirstW(s, &e); ok && !hit; ok = Process32NextW(s, &e))
        hit = !_wcsicmp(e.szExeFile, L"RazerAppEngine.exe") || !_wcsicmp(e.szExeFile, L"Razer Synapse 3.exe");
    CloseHandle(s);
    return hit;
}

} // namespace

struct Engine::Impl {
    HWND notify = nullptr;
    UINT msg = 0;
    std::wstring path;
    HANDLE wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    HCMNOTIFICATION cm = nullptr;

    std::mutex mu;                      // guards everything in this block
    Config cfg;
    Snapshot snap;
    bool game = false;
    std::wstring gameExe;
    std::vector<uint64_t> usedAt = std::vector<uint64_t>(models().size(), GetTickCount64());
    unsigned force = 0;                 // bit per model
    int tryModel = -1, tryWhat = 0;
    bool quit = false, edited = false, wantRescan = true, wantRefresh = false;

    ~Impl() { if (wake) CloseHandle(wake); }

    static DWORD CALLBACK onDevice(HCMNOTIFICATION, PVOID ctx, CM_NOTIFY_ACTION action, PCM_NOTIFY_EVENT_DATA ev, DWORD) {
        if (action != CM_NOTIFY_ACTION_DEVICEINTERFACEARRIVAL && action != CM_NOTIFY_ACTION_DEVICEINTERFACEREMOVAL) return ERROR_SUCCESS;
        std::wstring link = ev->u.DeviceInterface.SymbolicLink;
        std::transform(link.begin(), link.end(), link.begin(), towlower);
        if (link.find(L"vid_1532") == std::wstring::npos) return ERROR_SUCCESS;
        auto* self = (Impl*)ctx;
        { std::lock_guard<std::mutex> g(self->mu); self->wantRescan = true; }
        SetEvent(self->wake);
        return ERROR_SUCCESS;
    }
};

Engine::Engine() = default;
Engine::~Engine() { stop(); }

void Engine::start(HWND notify, UINT msg, std::wstring configPath, bool demo) {
    d_ = std::make_unique<Impl>();
    d_->notify = notify;
    d_->msg = msg;
    d_->path = std::move(configPath);
    d_->snap.dev.resize(models().size());
    if (demo) {
        for (size_t i = 0; i < models().size(); i++) {
            auto& dc = d_->cfg.devices[models()[i].key];
            dc.imported = true;
            dc.profiles = {factoryProfile(models()[i])};
            dc.cur().light.effect = FX_FIRE;
            DevStatus& s = d_->snap.dev[i];
            s.present = true;
            s.online = !i;
            s.battery = i ? 12 : 73;
            s.dpi = 1600;
            s.rate = 1000;
        }
        seedPresets(d_->cfg);
        PostMessageW(notify, msg, 0, 0);
        return;
    }
    loadConfig(d_->path, d_->cfg);      // nothing usable: settings are read back from the mouse itself
    seedPresets(d_->cfg);
    CM_NOTIFY_FILTER f{};
    f.cbSize = sizeof f;
    f.FilterType = CM_NOTIFY_FILTER_TYPE_DEVICEINTERFACE;
    f.u.DeviceInterface.ClassGuid = GUID_DEVINTERFACE_HID;
    CM_Register_Notification(&f, d_.get(), Impl::onDevice, &d_->cm);
    thread_ = std::thread([this] { run(); });
}

void Engine::stop() {
    if (!d_) return;
    if (d_->cm) CM_Unregister_Notification(d_->cm);     // waits for callbacks in flight
    d_->cm = nullptr;
    { std::lock_guard<std::mutex> g(d_->mu); d_->quit = true; }
    SetEvent(d_->wake);
    if (thread_.joinable()) thread_.join();
    d_.reset();
}

Config Engine::config() { if (!d_) return {}; std::lock_guard<std::mutex> g(d_->mu); return d_->cfg; }
Snapshot Engine::snapshot() { Snapshot none; none.dev.resize(models().size()); if (!d_) return none; std::lock_guard<std::mutex> g(d_->mu); return d_->snap; }

void Engine::edit(const std::function<void(Config&)>& fn, int force) {
    if (!d_) return;
    { std::lock_guard<std::mutex> g(d_->mu); fn(d_->cfg); d_->edited = true; if (force >= 0) d_->force |= 1u << force; }
    SetEvent(d_->wake);
    if (!thread_.joinable()) PostMessageW(d_->notify, d_->msg, 0, 0);
}
static int64_t unixTime() {
    FILETIME f;
    GetSystemTimeAsFileTime(&f);
    return (int64_t)((((uint64_t)f.dwHighDateTime << 32 | f.dwLowDateTime) - 116444736000000000ull) / 10000000);
}
std::wstring Engine::batteryFile() {            // RzLite.ini -> RzLite.battery.csv
    if (!d_ || d_->path.empty()) return {};
    size_t dot = d_->path.rfind(L'.');
    return d_->path.substr(0, dot) + L".battery.csv";
}
std::vector<BatterySample> Engine::batteryHistory(int days) {
    if (d_ && !thread_.joinable()) {            // demo: something to look at
        std::vector<BatterySample> v;
        for (auto& m : models()) for (int i = 0; i < 60; i++) {
            BatterySample s;
            s.time = unixTime() + (i - 60) * 900;
            s.mouse = m.key;
            s.percent = 90 - i * (i < 40 ? .45 : .3);
            s.awake = true;
            s.profile = i < 40 ? "Default" : "Battery saver";
            v.push_back(s);
        }
        return v;
    }
    std::wstring f = batteryFile();
    return f.empty() ? std::vector<BatterySample>{} : loadBattery(f, unixTime() - days * 86400ll);
}
void Engine::refresh() { if (!d_) return; { std::lock_guard<std::mutex> g(d_->mu); d_->wantRefresh = true; } SetEvent(d_->wake); }
void Engine::mouseUsed(int model) {
    if (!d_) return;
    {
        std::lock_guard<std::mutex> g(d_->mu);
        for (size_t i = 0; i < d_->usedAt.size(); i++) if (model < 0 || (int)i == model) d_->usedAt[i] = GetTickCount64();
    }
    SetEvent(d_->wake);
}
void Engine::tryRest(int model, int what) {
    if (!d_) return;
    { std::lock_guard<std::mutex> g(d_->mu); d_->tryModel = model; d_->tryWhat = what; }
    SetEvent(d_->wake);
}
void Engine::setGame(bool on, const std::wstring& exe) {
    if (!d_) return;
    { std::lock_guard<std::mutex> g(d_->mu); d_->game = d_->snap.game = on; d_->snap.gameExe = exe; }
    SetEvent(d_->wake);
    PostMessageW(d_->notify, d_->msg, 0, 0);
}
void Engine::rescan() { if (!d_) return; { std::lock_guard<std::mutex> g(d_->mu); d_->wantRescan = true; } SetEvent(d_->wake); }

void Engine::run() {
    Impl& d = *d_;
    const auto& ms = models();
    std::vector<std::unique_ptr<Session>> sess;
    std::vector<std::unique_ptr<ChannelLink>> links;
    std::vector<std::unique_ptr<Reader>> readers;
    for (auto& m : ms) { sess.push_back(std::make_unique<Session>(m)); sess.back()->hosted = true; links.push_back(std::make_unique<ChannelLink>()); links.back()->stop = [&d] { std::lock_guard<std::mutex> g(d.mu); return d.edited || d.quit; }; }

    uint64_t rescanAt = 0, saveAt = Session::kNever;
    Config local;
    auto pushConfig = [&](bool userEdit) {
        for (size_t i = 0; i < ms.size(); i++) {
            auto it = local.devices.find(ms[i].key);
            bool ready = it != local.devices.end() && it->second.imported && !it->second.profiles.empty();
            sess[i]->wantImport = !ready;
            if (ready) sess[i]->setProfile(it->second.cur(), userEdit, GetTickCount64());
        }
    };
    { std::lock_guard<std::mutex> g(d.mu); local = d.cfg; }
    pushConfig(false);
    {   // a mouse that sleeps cannot be asked: show what it had last time
        auto past = loadBattery(batteryFile(), 0);
        for (size_t i = 0; i < ms.size(); i++) {
            double v = lastBattery(past, ms[i].key);
            if (v < 0) continue;
            sess[i]->st.battery = (int)(v + .5);
            sess[i]->st.batteryRaw = (int)(v * 2.55 + .5);
            sess[i]->st.remembered = true;
        }
    }
    bool synapse = synapseRunning();
    Lamps lamps;                    // declared after `links`: stops before they go away
    lamps.start(ms.size());
    std::vector<uint64_t> idleAt(ms.size(), Session::kNever);
    std::vector<BatteryRecorder> record(ms.size());
    const std::wstring recordFile = batteryFile();

    for (;;) {
        uint64_t now = GetTickCount64();
        bool quit, edited, refresh, game;
        std::vector<uint64_t> usedAt;
        {
            std::lock_guard<std::mutex> g(d.mu);
            quit = d.quit;
            game = d.game;
            usedAt = d.usedAt;
            if (d.tryModel >= 0 && d.tryModel < (int)ms.size()) lamps.tryRest((size_t)d.tryModel, d.tryWhat);
            d.tryModel = -1;
            edited = d.edited; d.edited = false;
            refresh = d.wantRefresh; d.wantRefresh = false;
            if (d.wantRescan) { d.wantRescan = false; rescanAt = now + (rescanAt ? 500 : 0); }  // devices arrive interface by interface
            if (edited) {
                unsigned force = d.force;
                d.force = 0;
                Config old = std::move(local);
                local = d.cfg;
                // Only the mouse whose active profile changed needs a push.
                for (size_t i = 0; i < ms.size(); i++) {
                    auto a = old.devices.find(ms[i].key), b = local.devices.find(ms[i].key);
                    if (b == local.devices.end() || b->second.profiles.empty()) continue;
                    Config x, y;
                    if (a != old.devices.end() && !a->second.profiles.empty()) x.devices["p"].profiles = {a->second.cur()};
                    y.devices["p"].profiles = {b->second.cur()};
                    if ((force >> i & 1) || serialize(x) != serialize(y)) sess[i]->setProfile(b->second.cur(), true, now);
                }
                saveAt = now + 400;
            }
        }
        if (quit) break;
        if (refresh) { synapse = synapseRunning(); for (auto& s : sess) s->refreshBattery(now); }

        if (rescanAt != Session::kNever && now >= rescanAt) {
            rescanAt = Session::kNever;
            readers.clear();
            auto all = enumerateRazer();
            synapse = synapseRunning();
            for (size_t i = 0; i < ms.size(); i++) {
                sess[i]->detach();
                links[i]->ch.close();
                const HidPath* ctl = nullptr;
                for (auto& p : all) {
                    if (p.featureLen != 91 || (p.pid != ms[i].pidWired && p.pid != ms[i].pidDongle)) continue;
                    if (!ctl || p.pid == ms[i].pidWired) ctl = &p;      // the cable wins while plugged in
                }
                if (!ctl || !links[i]->ch.open(ctl->path)) continue;
                for (auto& p : all)
                    if (p.pid == ctl->pid && p.usagePage == 1 && p.usage == 0 && readers.size() < 60) {
                        auto r = std::make_unique<Reader>();
                        if (r->open(p, i)) readers.push_back(std::move(r));
                    }
                sess[i]->attach(links[i].get(), ctl->pid == ms[i].pidWired, now);
            }
        }

        for (size_t i = 0; i < ms.size(); i++) {
            Session& s = *sess[i];
            const Profile& p = s.profile();
            s.setLiveRate(p.autoRate ? (game ? p.gameRate : p.rate) : 0, now);
            idleAt[i] = Session::kNever;
            uint64_t darkAt = 0;
            if (p.idleOffMin > 0 && s.st.online && !ms[i].zones.empty()) {
                darkAt = usedAt[i] + p.idleOffMin * 60000ull;       // counts this mouse only, not the keyboard
                s.setLightsOff(now >= darkAt, now);
                if (now < darkAt) idleAt[i] = darkAt;               // using the mouse wakes this thread by itself
            } else s.setLightsOff(false, now);
            lamps.update(i, s, links[i].get(), darkAt);         // a new preset shows at once, storing it may take a moment
            if (s.nextDue() <= now) { s.tick(now, synapse); lamps.update(i, s, links[i].get(), darkAt); }
            if (s.importReady) {
                s.importReady = false;
                s.imported.name = L"Default";
                std::lock_guard<std::mutex> g(d.mu);
                auto& dc = d.cfg.devices[ms[i].key];
                if (!dc.imported || dc.profiles.empty()) {
                    dc.imported = true;
                    dc.active = 0;
                    dc.profiles = {s.imported};
                    // Effects such as Fire exist only in Synapse, not in the mouse: take its profiles when it has some.
                    SynapseProfiles sp;
                    if (importSynapse(synapseDatabase(), ms[i], s.imported, sp)) {
                        dc.profiles = sp.profiles;
                        dc.active = sp.active;
                        s.setProfile(dc.cur(), true, now);
                    }
                    local = d.cfg;
                    saveAt = now;
                }
            }
        }
        if (now >= saveAt) {
            bool ok = saveConfig(d.path, local);
            saveAt = ok ? Session::kNever : now + 30000;
            std::lock_guard<std::mutex> g(d.mu);
            d.snap.saveFailed = !ok;
        }

        bool changed = false;
        {
            std::lock_guard<std::mutex> g(d.mu);
            for (size_t i = 0; i < ms.size(); i++)
                if (!(d.snap.dev[i] == sess[i]->st)) { d.snap.dev[i] = sess[i]->st; changed = true; }
            if (d.snap.synapse != synapse) { d.snap.synapse = synapse; changed = true; }
        }
        for (size_t i = 0; i < ms.size(); i++) {
            const DevStatus& st = sess[i]->st;
            auto it = local.devices.find(ms[i].key);
            if (st.battery < 0 || st.remembered || it == local.devices.end() || it->second.profiles.empty()) continue;
            const Profile& p = it->second.cur();
            BatterySample b;
            b.time = unixTime();
            b.mouse = ms[i].key;
            b.percent = st.batteryRaw / 2.55;
            b.charging = st.charging || st.wired;
            b.awake = st.online;
            b.lightsOff = st.lightsOff;
            b.rate = st.rate;
            b.profile = toUtf8(p.name);
            b.effect = ms[i].zones.empty() ? "" : effectName(p.light.effect);
            if (record[i].wants(b, now)) { b.start = record[i].first(); appendBattery(recordFile, b); }
        }
        if (changed || edited || refresh) PostMessageW(d.notify, d.msg, 0, 0);

        uint64_t due = (std::min)(rescanAt, saveAt);
        for (size_t i = 0; i < sess.size(); i++) due = (std::min)({due, sess[i]->nextDue(), idleAt[i], record[i].due()});
        now = GetTickCount64();
        DWORD wait = due == Session::kNever ? INFINITE : due <= now ? 0 : (DWORD)(std::min<uint64_t>)(due - now, 0x7FFFFFFF);
        std::vector<HANDLE> hs{d.wake};
        std::vector<Reader*> rs;
        for (auto& r : readers) if (!r->dead) { hs.push_back(r->ov.hEvent); rs.push_back(r.get()); }
        DWORD w = WaitForMultipleObjects((DWORD)hs.size(), hs.data(), FALSE, wait);
        if (w == WAIT_FAILED) { Sleep(1000); continue; }        // never spin
        for (Reader* r : rs) {                                  // drain every reader that has data
            if (WaitForSingleObject(r->ov.hEvent, 0) != WAIT_OBJECT_0) continue;
            DWORD n = 0;
            if (!GetOverlappedResult(r->h, &r->ov, &n, FALSE)) { r->dead = true; continue; }
            sess[r->model]->onReport(r->buf, n, GetTickCount64());
            r->arm();
        }
    }
    lamps.stop();
    for (auto& s : sess) s->leaveStandIn();
    bool dirty = saveAt != Session::kNever;
    { std::lock_guard<std::mutex> g(d.mu); if (d.edited) dirty = true; local = d.cfg; }
    if (dirty) saveConfig(d.path, local);
}

} // namespace rz
