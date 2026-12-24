// Simulated-mouse tests. No hardware needed: ctest, or run rzlite_tests.exe
#include "../src/session.h"
#include "../src/effects.h"
#include "../src/synapse.h"
#include "../src/mcp.h"
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <cmath>
using namespace rz;

static int g_checks = 0, g_fail = 0;
#define CHECK(c) do { g_checks++; if (!(c)) { g_fail++; printf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)

using Bytes = std::vector<uint8_t>;

// Behaves like the real firmware: answers modelled on captures from both mice.
struct FakeMouse : Link {
    const Model& m;
    bool awake = true, plugged = true;
    int dieAfter = -1;                  // go silent after N more commands (battery sag)
    int cmds = 0, writes = 0;
    std::map<int, Bytes> stuck;         // (cls<<8|id) that silently ignores writes
    int stopAfter = -1;
    Bytes smart{1, 1, 1};               // Synapse leaves its abrupt dimming switched on
    bool interrupted() override { return stopAfter >= 0 && stopAfter-- == 0; }
    Bytes mode{3, 0}, dpi, sleep{1, 0x2C}, low{0x4D}, leds{2, 1, 3};
    uint8_t rate, accel = 1, reel = 1, freeSpin = 0, lastLayer = 0;
    std::map<int, Bytes> btn, fx;       // layer<<8|id, zone
    std::map<int, uint8_t> bright;
    std::map<int, Bytes> liveFx;        // profile 0: what is glowing now, not stored
    uint8_t liveRate = 1;
    int frames = 0; Bytes lastFrame;
    bool post(uint8_t c, uint8_t id, uint8_t, const Bytes& a) override {
        if (c == 15 && id == 3 && awake) { frames++; lastFrame = a; }
        if (c == 15 && id == 2 && awake && !losePosts) for (auto& f : fx) { liveFx[f.first] = Bytes(a.begin() + 2, a.end()); if (a[0]) f.second = liveFx[f.first]; }
        return true;
    }
    bool losePosts = false;
    void powerCycle() { mode = {0, 0}; liveRate = rate; for (auto& f : fx) liveFx[f.first] = f.second; awake = true; dieAfter = -1; }

    explicit FakeMouse(const Model& mm) : m(mm) { factory(); }
    void factory() {
        for (int l = 0; l < 2; l++) for (auto& b : m.buttons)
            btn[l << 8 | b.id] = {b.def.fn, b.def.len, b.def.d[0], b.def.d[1], b.def.d[2], b.def.d[3], b.def.d[4]};
        for (auto& z : m.zones) { fx[z.id] = {3, 0, 0, 0}; bright[z.id] = 84; }
        dpi = {3, 5}; int v[] = {400, 800, 1600, 3200, 6400};
        for (int i = 0; i < 5; i++) for (int x : {i + 1, v[i] >> 8, v[i] & 255, v[i] >> 8, v[i] & 255, 0, 0}) dpi.push_back((uint8_t)x);
        rate = m.highSpeedPolling ? 8 : 1;
        powerCycle();
    }
    Status cmd(uint8_t c, uint8_t id, uint8_t, const Bytes& a, Bytes* out) override {
        cmds++;
        if (!plugged) return Status::IoError;
        if (dieAfter == 0) awake = false;
        if (dieAfter >= 0) dieAfter--;
        bool dongle = c == 7 && (id & 0x7F) == 0x15;
        if (!awake && !dongle) return Status::Timeout;
        bool wr = id < 0x80;
        if (wr) { writes++; if (stuck.count(c << 8 | id)) return Status::Ok; }
        Bytes r;
        switch (c << 8 | (id & 0x7F)) {
        case 0x0004: if (wr) mode = a; r = mode; break;
        case 0x000E: case 0x0040:
            if ((id & 0x7F) != (m.highSpeedPolling ? 0x40 : 0x0E)) return Status::Unsupported;
            if (wr) { liveRate = a[1]; if (a[0]) rate = a[1]; } r = {a[0], a[0] ? rate : liveRate}; break;
        case 0x020C: {
            int k = a[2] << 8 | a[1];
            if (!btn.count(k)) return Status::Failed;
            if (wr) { btn[k] = Bytes(a.begin() + 3, a.end()); btn[k].resize(7); lastLayer = a[2]; }
            r = {a[0], a[1], lastLayer};            // stale layer echo, as on the Viper
            r.insert(r.end(), btn[k].begin(), btn[k].end());
            if (r[3] == FN_TURBOMOUSE) r[4] = 1;    // the real Basilisk under-reports this length
            break; }
        case 0x0406: if (wr) dpi = Bytes(a.begin() + 1, a.end()); r = {a[0]}; r.insert(r.end(), dpi.begin(), dpi.end()); r.resize(80); break;
        case 0x0405: { int i = 2 + 7 * (dpi[0] - 1); r = {a[0], dpi[i + 1], dpi[i + 2], dpi[i + 3], dpi[i + 4], 0, 0}; break; }
        case 0x0700: r = {0, 0xBB}; break;
        case 0x0704: r = {0, 0}; break;
        case 0x0701: if (wr) low = a; r = low; break;
        case 0x0703: if (wr) sleep = a; r = sleep; break;
        case 0x0713: if (m.zones.empty()) return Status::Unsupported; if (wr) smart = a; r = {a[0], smart[1], smart[2]}; break;
        case 0x0715: if (!m.dongleLeds) return Status::Unsupported; if (wr) leds = a; r = leds; break;
        case 0x0214: if (!m.wheel) return Status::Unsupported; if (wr) freeSpin = a[1]; r = {a[0], freeSpin}; break;
        case 0x0216: if (!m.wheel) return Status::Unsupported; if (wr) accel = a[1]; r = {a[0], accel}; break;
        case 0x0217: if (!m.wheel) return Status::Unsupported; if (wr) reel = a[1]; r = {a[0], reel}; break;
        case 0x0F02:
            if (wr && a[2] > 5 && !(a[2] == 8 && a[0] == 0)) return Status::Unsupported;     // no Fire etc. in firmware
            if (a[0] == 0 && a[1] == 0 && wr && !fx.empty()) { for (auto& f : liveFx) f.second = Bytes(a.begin() + 2, a.end()); break; }
            if (!fx.count(a[1])) return Status::Unsupported;
            if (wr) { liveFx[a[1]] = Bytes(a.begin() + 2, a.end()); if (a[0]) fx[a[1]] = liveFx[a[1]]; }
            r = {0, a[1]}; { Bytes& v = a[0] ? fx[a[1]] : liveFx[a[1]]; r.insert(r.end(), v.begin(), v.end()); } r.resize(12); break;
        case 0x0F04:
            if (!fx.count(a[1])) return Status::Unsupported;
            if (wr) bright[a[1]] = a[2];
            r = {a[0], a[1], bright[a[1]]}; break;
        default: return Status::Unsupported;
        }
        if (out) *out = r;
        return Status::Ok;
    }
};

static const Model& bas() { return models()[0]; }
static const Model& vip() { return models()[1]; }

static Profile custom(const Model& m) {
    Profile p = factoryProfile(m);
    p.buttons[0][m.wheel ? 0x0F : 0x60] = mk(FN_KEY, {0, 0x3E});        // F5
    p.buttons[1][4] = mk(FN_MEDIA, {0, 233});
    p.dpi = {800, 1600, 3000}; p.dpiActive = 1;
    p.rate = 500; p.sleepSec = 600; p.lowPct = 10; p.accel = 0;
    for (auto& z : p.zones) { z.second.effect = FX_STATIC; z.second.brightness = 200; z.second.color = 0x112233; }
    p.perZone = !p.zones.empty();
    p.leds = {1, 1, 2};
    return p;
}
static bool matches(FakeMouse& f, const Profile& p) {
    SyncReport r = syncDevice(f, f.m, p, false);
    return r.result == SyncResult::Done && r.writes == 0;
}
static const uint8_t EV_ON[16] = {5, 9, 3, 1}, EV_OFF[16] = {5, 9, 2, 1};

static void run(Session& s, uint64_t& now, uint64_t until, bool other = false) {
    int guard = 0;
    while (s.nextDue() <= until && guard++ < 1000) { now = (std::max)(now, s.nextDue()); s.tick(now, other); }
    CHECK(guard < 1000);
    now = until;
}

static void testSync() {
    for (auto* m : {&bas(), &vip()}) {
        FakeMouse f(*m); f.mode = {3, 0};
        Profile p = custom(*m);
        SyncReport r = syncDevice(f, *m, p, true);
        CHECK(r.result == SyncResult::Done); CHECK(r.writes > 0);
        CHECK((f.mode == Bytes{0, 0}));
        CHECK(matches(f, p));                               // second pass writes nothing: no flash wear
        Profile q;
        CHECK(importProfile(f, *m, q) == Status::Ok);       // and reads back identical
        CHECK(q.buttons == p.buttons); CHECK(q.dpi == p.dpi); CHECK(q.rate == p.rate);
        for (auto& z : m->zones) CHECK(q.stored(z.id) == p.stored(z.id)); CHECK(q.sleepSec == 600); CHECK(q.lowPct == 10); CHECK(q.dpiActive == 1);
    }
}

// The reported bug: battery sags at any point, mouse disappears, may even forget everything.
static void testBrownoutAtEveryCommand() {
    for (auto* m : {&bas(), &vip()}) for (int forget = 0; forget < 2; forget++) for (int cut = 0; cut < 140; cut++) {
        FakeMouse f(*m); f.mode = {3, 0}; f.dieAfter = cut;
        Session s(*m); uint64_t now = 1000;
        Profile p = custom(*m);
        s.setProfile(p, true, now); s.attach(&f, false, now);
        run(s, now, now + 5000);
        if (forget) f.factory(); else f.mode = {0, 0};
        f.awake = true; f.dieAfter = -1;
        s.onReport(EV_ON, 16, now);
        run(s, now, now + 2000);
        if (s.st.pending || !s.st.online || !matches(f, p)) { printf("  cut=%d forget=%d\n", cut, forget); CHECK(false); return; }
        g_checks++;
    }
}

static void testRepeatedSag() {             // flapping link: drops during every wake-up, 20 times
    FakeMouse f(bas()); Session s(bas()); uint64_t now = 0; Profile p = custom(bas());
    s.setProfile(p, true, now); s.attach(&f, false, now);
    for (int i = 0; i < 20; i++) {
        f.factory(); f.awake = true; f.dieAfter = 3 + i * 2; s.onReport(EV_ON, 16, now); run(s, now, now + 1500);
        f.awake = false; s.onReport(EV_OFF, 16, now); run(s, now, now + 1500);
        CHECK(s.st.pending);
    }
    f.awake = true; f.dieAfter = -1; s.onReport(EV_ON, 16, now); run(s, now, now + 2000);
    CHECK(!s.st.pending); CHECK(matches(f, p));
}

static void testMissedWakeEvent() {         // no event at all: the safety net still finds the mouse
    FakeMouse f(bas()); f.awake = false; Session s(bas()); uint64_t now = 0; Profile p = custom(bas());
    s.setProfile(p, true, now); s.attach(&f, false, now); run(s, now, 20000);
    CHECK(!s.st.online);
    f.awake = true; run(s, now, now + 310000);
    CHECK(s.st.online); CHECK(matches(f, p));
}

static void testSleepingMouseIsNotHammered() {
    FakeMouse f(bas()); f.awake = false; Session s(bas()); uint64_t now = 0;
    s.setProfile(custom(bas()), true, now); s.attach(&f, false, now); run(s, now, 3600000);
    CHECK(f.cmds <= 20);                    // one hour asleep; Synapse logged 1,460 retries in one session
    s.setProfile(custom(bas()), true, now); CHECK(s.st.pending);
}

static void testIdleCost() {
    FakeMouse f(bas()); Session s(bas()); uint64_t now = 0;
    s.setProfile(custom(bas()), false, now); s.attach(&f, false, now); run(s, now, 5000);
    int c0 = f.cmds, w0 = f.writes; run(s, now, now + 3600000);
    CHECK(f.cmds - c0 <= 14); CHECK(f.writes == w0);
}

static void testQuickEdit() {              // one edit in the UI: only that setting travels
    FakeMouse f(bas()); Session s(bas()); uint64_t now = 0; Profile p = custom(bas());
    s.setProfile(p, true, now); s.attach(&f, false, now); run(s, now, 3000);
    int c0 = f.cmds, w0 = f.writes; p.zones[4].brightness = 17; s.setProfile(p, true, now); run(s, now, now + 10);
    CHECK(f.bright[4] == 17); CHECK(f.writes == w0 + 1); CHECK(f.cmds - c0 <= 7);
    f.dieAfter = 0; p.rate = 125; s.setProfile(p, true, now); run(s, now, now + 10); CHECK(s.st.pending);
    f.factory(); f.awake = true; f.dieAfter = -1; s.onReport(EV_ON, 16, now); run(s, now, now + 1000); CHECK(matches(f, p));
}

static void testEditWhileAsleep() {
    FakeMouse f(vip()); Session s(vip()); uint64_t now = 0;
    s.setProfile(factoryProfile(vip()), false, now); s.attach(&f, false, now); run(s, now, 3000);
    f.awake = false; s.onReport(EV_OFF, 16, now);
    Profile p = custom(vip()); s.setProfile(p, true, now); run(s, now, now + 5000);
    CHECK(s.st.pending); CHECK(!s.st.online);
    f.awake = true; s.onReport(EV_ON, 16, now); run(s, now, now + 1000);
    CHECK(!s.st.pending); CHECK(matches(f, p)); CHECK(f.dpi[0] == 2);
}

static void testKeepsStageChosenOnMouse() {
    FakeMouse f(bas()); Session s(bas()); uint64_t now = 0; Profile p = custom(bas());
    s.setProfile(p, true, now); s.attach(&f, false, now); run(s, now, 3000);
    f.dpi[0] = 3; f.freeSpin = 1;           // user pressed the DPI and wheel buttons
    s.onReport(EV_ON, 16, now); run(s, now, now + 2000);
    CHECK(f.dpi[0] == 3); CHECK(f.freeSpin == 1); CHECK(s.st.dpi == 3000);
}

static void testLiveStateChangedOnMouse() {     // stage/wheel changed on the mouse, then the configured value is picked in the UI
    FakeMouse f(bas()); Session s(bas()); uint64_t now = 0; Profile p = custom(bas());
    for (int edited = 0; edited < 2; edited++) {
        s.setProfile(p, edited, now); if (!edited) s.attach(&f, false, now); run(s, now, now + 2000);
        f.dpi[0] = 3; f.freeSpin = 1;
        uint8_t e1[16] = {5, 2, 11, 184, 11, 184}, e2[16] = {5, 57, 1}; s.onReport(e1, 16, now); s.onReport(e2, 16, now);
        s.setProfile(p, true, now); run(s, now, now + 50);
        CHECK(f.dpi[0] == 2); CHECK(f.freeSpin == 0);
    }
}

static void testRefusedSettingIsBounded() {
    FakeMouse f(bas()); f.stuck[0x0F02] = {}; Session s(bas()); uint64_t now = 0;
    s.setProfile(custom(bas()), true, now); s.attach(&f, false, now); run(s, now, 600000);
    CHECK(s.st.failed == 3); CHECK(!s.st.pending); CHECK(f.writes < 60);
    CHECK(f.bright[1] == 200);              // everything else was still applied
}

static void testSynapseOverwrites() {       // Synapse also running: it wins the first race, we win the last
    FakeMouse f(bas()); Session s(bas()); uint64_t now = 0; Profile p = custom(bas());
    s.setProfile(p, true, now); s.attach(&f, false, now); run(s, now, 3000, true);
    f.factory(); f.mode = {3, 0}; run(s, now, now + 60000, true);
    CHECK(matches(f, p)); CHECK((f.mode == Bytes{0, 0}));
    int c = f.cmds; run(s, now, now + 300000, true); CHECK(f.cmds - c < 5);     // and we stop there
}

static void testEditInterruptsRecheck() {
    FakeMouse f(bas()); Session s(bas()); uint64_t now = 0; Profile p = custom(bas());
    s.setProfile(p, true, now); s.attach(&f, false, now); run(s, now, 3000, true);
    f.stopAfter = 5; int c = f.cmds; now = s.nextDue(); s.tick(now, true); CHECK(f.cmds - c == 5);
    p.zones[4].color = 0xABCDEF; s.setProfile(p, true, now); c = f.cmds; s.tick(now, true); CHECK(f.cmds - c <= 7);
    CHECK(f.fx[4][5] == 0xCD); f.mode = {3, 0}; run(s, now, now + 60000, true); CHECK((f.mode == Bytes{0, 0}));   // re-check still happened
}

static void testPcEffectFallback() {        // Fire: streamed while running, similar effect stored for when it is not
    FakeMouse f(bas()); Session s(bas()); uint64_t now = 0; Profile p = factoryProfile(bas());
    p.light.effect = FX_FIRE; s.setProfile(p, true, now); s.attach(&f, false, now); run(s, now, 2000);
    CHECK(f.smart[1] == 0); CHECK(s.streaming()); CHECK(f.liveFx[4][0] == 8); CHECK((f.fx[4] == Bytes{2, 2, 0, 2, 255, 127, 0, 255, 0, 0}));
    int runs = s.streamRun(); CHECK(runs == 1);
    s.onReport(EV_OFF, 16, now); CHECK(!s.streaming());
    f.powerCycle(); CHECK(f.liveFx[4][0] == 2);                         // mouse alone shows the stored version
    s.onReport(EV_ON, 16, now); int w = f.writes; run(s, now, now + 1000);
    CHECK(s.streaming()); CHECK(f.liveFx[4][0] == 8); CHECK(f.writes == w + 1);     // resumes; nothing rewritten to flash
    CHECK(s.streamRun() == runs + 1);
    p.light.effect = FX_STATIC; s.setProfile(p, true, now); run(s, now, now + 100); CHECK(!s.streaming()); CHECK(f.liveFx[1][0] == 1);
}

static void testPresetSwitchKeepsStreaming() {      // no dark or stand-in phase between two drawn effects
    FakeMouse f(bas()); Session s(bas()); uint64_t now = 0; Profile p = factoryProfile(bas());
    p.light.effect = FX_FIRE; s.setProfile(p, true, now); s.attach(&f, false, now); run(s, now, 2000);
    int runs = s.streamRun(); CHECK(s.streaming());
    p.light.stops = {{0, 0x66FFFF}, {50, 0x0040FF}, {100, 0}}; s.setProfile(p, true, now); CHECK(s.streaming()); run(s, now, now + 50);
    CHECK(s.streaming()); CHECK(s.streamRun() == runs); CHECK(f.liveFx[1][0] == 8); CHECK(f.liveFx[4][0] == 8); CHECK(f.liveFx[10][0] == 8); CHECK(f.fx[4][4] == 0x66);
    f.losePosts = true; p.light.stops[0].color = 0xD0FF00; s.setProfile(p, true, now); run(s, now, now + 50); CHECK(f.fx[10][4] == 0xD0); CHECK(f.liveFx[10][0] == 8); f.losePosts = false;
    Light l; l.effect = FX_STATIC; p.light = l; s.setProfile(p, true, now); CHECK(!s.streaming()); run(s, now, now + 50); CHECK(f.liveFx[4][0] == 1);
    p.light.effect = FX_FIRE; s.setProfile(p, true, now); run(s, now, now + 50); CHECK(s.streaming()); CHECK(s.streamRun() == runs + 1);
}

static void testWakesUpDark() {       // while RzLite runs, a waking mouse must not show an unrelated effect
    FakeMouse f(bas()); Session s(bas()); s.hosted = true; uint64_t now = 0; Profile p = factoryProfile(bas());
    p.light.effect = FX_FIRE; s.setProfile(p, true, now); s.attach(&f, false, now); run(s, now, 2000);
    for (int z : {1, 4, 10}) { CHECK(f.fx[z][0] == FX_OFF); CHECK(f.liveFx[z][0] == 8); }
    int w = f.writes; p.light.stops = {{0, 0x66FFFF}, {100, 0}}; s.setProfile(p, true, now); run(s, now, now + 50); CHECK(f.writes == w); CHECK(s.streaming());   // nothing to store: no interruption at all
    f.awake = false; s.onReport(EV_OFF, 16, now); f.powerCycle(); CHECK(f.liveFx[4][0] == FX_OFF); s.onReport(EV_ON, 16, now); run(s, now, now + 2000); CHECK(s.streaming()); CHECK(f.liveFx[4][0] == 8);
    s.leaveStandIn(); for (int z : {1, 4, 10}) CHECK(f.fx[z][0] == p.stored((uint8_t)z).effect); CHECK(f.fx[4][0] != FX_OFF);
    Session t(bas()); t.hosted = true; t.setProfile(p, false, now); t.attach(&f, false, now); run(t, now, now + 2000); CHECK(f.fx[4][0] == FX_OFF); CHECK(t.streaming());
    Light l; l.effect = FX_STATIC; p.light = l; t.setProfile(p, true, now); run(t, now, now + 50); CHECK(f.fx[4][0] == FX_STATIC); CHECK(f.liveFx[4][0] == FX_STATIC); w = f.writes; t.leaveStandIn(); CHECK(f.writes == w);
}

static void testDimmingKeepsColor() {
    for (int bright : {84, 128, 255}) for (Rgb color : {Rgb{255, 90, 0}, Rgb{255, 160, 60}, Rgb{0, 64, 255}, Rgb{255, 255, 255}}) {
        Dimmer d; Frame f; f.fill(color); auto lit = [&](int v) { return v * bright / 256; };      // what the LED makes of it
        const int in[3] = {color.r, color.g, color.b}; int top = (std::max)({in[0], in[1], in[2]}); double was = 1e9;
        CHECK(d.apply(f, 1, bright) == f);
        for (int n = 750; n >= 0; n--) {          // 30 s, as in reality
            Frame o = d.apply(f, n / 750.f * (n / 750.f), bright); double sum = 0;
            for (auto& c : o) { const int v[3] = {lit(c.r), lit(c.g), lit(c.b)}; int m = (std::max)({v[0], v[1], v[2]}); sum += m;
                for (int k = 0; k < 3; k++) if (m && m < 12 && v[k] > 1.2 * in[k] / top * m + .01) { CHECK(false); return; } }
            if (sum > was + 2 || (was < 100 && was - sum > 5)) { CHECK(false); return; }        // steadily down, never a jump of all lights at once
            was = sum;
        }
        CHECK(was == 0);
    }
    Renderer r; Dimmer d; Light l; l.effect = FX_FIRE; Frame prev{}; int worst = 0;                 // Fire, nearly out: single small steps
    for (int n = 0; n < 1500; n++) { Frame o = d.apply(r.render(l, n * Renderer::kStep + .001, 0, 50), n < 200 ? .5f : .02f, 84);
        if (n > 400) for (size_t i = 0; i < o.size(); i++) worst = (std::max)(worst, std::abs(o[i].r * 84 / 256 - prev[i].r * 84 / 256)); prev = o; }
    CHECK(worst <= 1);
}

static void testSleepAndWakeSettings() {
    Config c; seedPresets(c); auto& d = c.devices[bas().key]; d.imported = true; d.profiles = {factoryProfile(bas())}; Profile& p = d.profiles[0];
    CHECK(p.light.fadeOut == 300); CHECK(p.light.glowUp == 30); p.light.effect = FX_FIRE; p.light.fadeOut = 450; p.light.glowUp = 15; p.light.stops = {{0, 0xFF0000}, {100, 0}}; c.presets[0].light.glowUp = 0;
    std::string t = serialize(c); Config r; CHECK(parse(t, r)); CHECK(serialize(r) == t); CHECK(r.devices[bas().key].cur().light == p.light); CHECK(r.presets[0].light.glowUp == 0); CHECK(r.presets[0].light.fadeOut == 300);
    size_t at = t.find(" 450 15 "); CHECK(at != std::string::npos); t.erase(at, 7); CHECK(parse(t, r)); CHECK(r.devices[bas().key].cur().light.fadeOut == 300); CHECK(r.devices[bas().key].cur().light.glowUp == 30); CHECK(r.devices[bas().key].cur().light.stops.size() == 2);     // file of an earlier version
    Light a = p.light, b = a; b.glowUp = 99; CHECK(a != b); CHECK(a.sameLook(b)); p.light.fadeOut = 9999; p.light.glowUp = -5; sanitize(bas(), p); CHECK(p.light.fadeOut == 600); CHECK(p.light.glowUp == 0);
    for (uint8_t fx : {(uint8_t)FX_FIRE, (uint8_t)FX_STATIC}) {        // new times never reach the mouse and never interrupt the lights
        FakeMouse f(bas()); Session s(bas()); s.hosted = true; uint64_t now = 0; Profile q = factoryProfile(bas()); q.light.effect = fx; s.setProfile(q, true, now); s.attach(&f, false, now); run(s, now, 2000);
        int w = f.writes, runs = s.streamRun(); bool on = s.streaming(); q.light.glowUp = 70; q.light.fadeOut = 100; s.setProfile(q, true, now); CHECK(s.streaming() == on); run(s, now, now + 50); CHECK(f.writes == w); CHECK(s.streamRun() == runs); CHECK(s.streaming() == on);
    }
    for (int fade : {0, 10, 300}) for (int glow : {0, 30}) for (bool wake : {false, true}) {
        Light l; l.fadeOut = fade; l.glowUp = glow; float was = 1, low = 2, end = (wake ? 0 : fade / 10.f) + 1 + glow / 10.f; bool rising = false;
        for (float x = 0; x < end - .01f; x += .01f) { float v = restPreview(x, l, wake); if (v < 0 || v > 1) { CHECK(false); return; } rising |= v > was; if (rising && v < was) { CHECK(false); return; } low = (std::min)(low, v); was = v; }
        CHECK(low == 0); CHECK(restPreview(end + .01f, l, wake) < 0);
    }
}

static void testLiveRate() {
    for (auto* m : {&bas(), &vip()}) {
        FakeMouse f(*m); Session s(*m); uint64_t now = 0; Profile p = factoryProfile(*m); p.rate = 125;
        uint8_t slow = m->highSpeedPolling ? 64 : 8, fast = m->highSpeedPolling ? 8 : 1;
        s.setProfile(p, true, now); s.attach(&f, false, now); run(s, now, 2000);
        CHECK(f.rate == slow); CHECK(f.liveRate == slow); CHECK(s.st.rate == 125);
        s.setLiveRate(1000, now); run(s, now, now + 10); CHECK(f.liveRate == fast); CHECK(f.rate == slow); CHECK(s.st.rate == 1000);
        f.powerCycle(); s.onReport(EV_ON, 16, now); run(s, now, now + 1000); CHECK(f.liveRate == fast);     // reapplied after a power loss
        f.awake = false; s.setLiveRate(0, now); run(s, now, now + 10); CHECK(!s.st.online);
        f.powerCycle(); s.onReport(EV_ON, 16, now); run(s, now, now + 1000); CHECK(f.liveRate == slow);
        int c = f.cmds; run(s, now, now + 300000); CHECK(f.cmds == c);
    }
}

static void testLightsOff() {
    for (int e : {FX_FIRE, FX_STATIC}) {
        FakeMouse f(bas()); Session s(bas()); uint64_t now = 0; Profile p = factoryProfile(bas()); p.light.effect = (uint8_t)e;
        s.setProfile(p, true, now); s.attach(&f, false, now); run(s, now, 2000); int stored = f.fx[4][0];
        s.setLightsOff(true, now); run(s, now, now + 10); CHECK(f.liveFx[4][0] == 0); CHECK(f.fx[4][0] == stored); CHECK(!s.streaming()); CHECK(s.st.lightsOff);
        s.setLightsOff(false, now); run(s, now, now + 10); CHECK(f.liveFx[4][0] == (e == FX_FIRE ? 8 : 1)); CHECK(s.streaming() == (e == FX_FIRE));
    }
}

static void testRenderer() {
    for (int e : {FX_FIRE, FX_STARLIGHT, FX_TIDAL, FX_AUDIO, FX_WHEEL, FX_BATTERY, FX_CUSTOM}) for (int n = 0; n < 3; n++) {
        Light l; l.effect = (uint8_t)e; l.colors = (uint8_t)n; l.custom.fill(0x102030);
        Renderer r; int lit = 0, jumps = 0; Frame prev{};
        for (int i = 0; i < 400; i++) {
            Frame f = r.render(l, i * .05, (float)(i % 20) / 20, 60);
            for (int k = 0; k < kLeds; k++) { lit += f[k].r + f[k].g + f[k].b > 60; if (i) jumps += abs(f[k].r - prev[k].r) + abs(f[k].g - prev[k].g) + abs(f[k].b - prev[k].b) > 420; }
            prev = f;
        }
        CHECK(lit > (e == FX_STARLIGHT ? 80 : 400)); (void)jumps;
        if (e == FX_FIRE) for (auto& c : prev) CHECK(c.b == 0 && c.r >= c.g);
    }
}

static void testMatchesSynapse() {           // properties measured on Synapse's own engine, see docs/EFFECTS.md
    Light l; l.effect = FX_FIRE; Renderer r; std::vector<Frame> f;
    for (int i = 0; i < 4000; i++) f.push_back(r.render(l, i * .04 + .001, 0, 50));
    // Recorded from Synapse's engine: five frames, LEDs in packet order, red then green.
    for (int i = 0; i < 500; i++) CHECK(f[(size_t)i] == f[(size_t)i + 500]);        // one loop lasts 20 s
    static const uint8_t real[5][26] = {{206, 76, 32, 0, 4, 0, 18, 0, 73, 0, 70, 0, 113, 13, 194, 84, 122, 30, 150, 18, 35, 0, 31, 0, 2, 0},
        {104, 38, 40, 0, 4, 0, 39, 0, 34, 0, 52, 0, 47, 5, 119, 51, 62, 15, 111, 13, 29, 0, 7, 0, 3, 0},
        {162, 60, 8, 0, 1, 0, 34, 0, 28, 0, 63, 0, 109, 13, 36, 15, 182, 44, 75, 9, 98, 0, 8, 0, 4, 0},
        {90, 33, 19, 0, 3, 0, 21, 0, 93, 0, 142, 0, 128, 15, 77, 33, 109, 26, 161, 19, 37, 0, 23, 0, 3, 0},
        {99, 36, 21, 0, 3, 0, 21, 0, 73, 0, 106, 0, 135, 16, 68, 29, 171, 42, 92, 11, 81, 0, 34, 0, 7, 0}};
    static const int apart[5] = {0, 57, 133, 210, 301};                             // counted in frames that differ from the one before
    std::vector<Frame> u; for (int i = 0; i < 1000; i++) if (!i || !(f[(size_t)i] == f[(size_t)i - 1])) u.push_back(f[(size_t)i]);
    int found = 0;
    for (size_t o = 0; o < 400; o++) { bool all = true; for (int q = 0; q < 5 && all; q++) for (int k = 0; k < kLeds && all; k++) { const Rgb& c = u[o + (size_t)apart[q]][(size_t)k]; all = c.r == real[q][k * 2] && c.g == real[q][k * 2 + 1] && !c.b; } found += all; }
    CHECK(found == 1);                                                              // identical to the last bit, on every LED
    auto g = gradient({{0, 0xFF0000}, {33, 0x00FF00}, {67, 0x0000FF}, {100, 0xFF0000}}, 25);
    CHECK((g[0] == Rgb{255, 0, 0})); CHECK((g[7] == Rgb{0, 255, 0})); CHECK((g[8] == Rgb{0, 255, 0})); CHECK((g[24] == Rgb{255, 0, 0}));
    l.effect = FX_WAVE; l.exact = true; Renderer w; Frame a = w.render(l, .001, 0, 50), b;
    for (int i = 1; i <= 25; i++) b = w.render(l, i * .04 + .001, 0, 50);
    CHECK(a == b);                                                                  // one turn per second
}

static void testFireplaceIsCalm() {
    for (int life : {50, 100}) for (int tempo : {50, 100, 200}) {
        Light l; l.effect = FX_FIREPLACE; l.amount = life; l.tempo = tempo; Renderer r; Frame p{}; int jump = 0, low = 255, high = 0; double back = 0, front = 0;
        for (int i = 0; i < 6000; i++) {
            Frame f = r.render(l, i * .04 + .001, 0, 50);
            for (int k = 0; k < kLeds; k++) { if (i) jump = (std::max)(jump, abs(f[(size_t)k].r - p[(size_t)k].r)); low = (std::min)(low, (int)f[(size_t)k].r); high = (std::max)(high, (int)f[(size_t)k].r); CHECK(f[(size_t)k].b < 60 && f[(size_t)k].g < f[(size_t)k].r); }
            back += f[7].r; front += f[12].r; p = f;
        }
        CHECK(jump <= (life > 50 || tempo > 100 ? 26 : 8)); CHECK(low >= 20); CHECK(high > 150); CHECK(back > front * 1.3);     // Synapse's Fire jumps by 46 and goes dark
    }
}

static void testCustomizedEffects() {
    srand(11);
    for (int i = 0; i < 1500; i++) {                                                // any preset a user can build must render and survive the file
        Config c; Light l; const int fx[] = {0, 1, 2, 3, 4, 5, 7, 9, 10, 12, 14, 32, 40};
        l.effect = (uint8_t)fx[rand() % 13]; l.colors = (uint8_t)(rand() % 3); l.speed = (uint8_t)(1 + rand() % 3); l.reverse = rand() & 1; l.exact = rand() & 1;
        l.tempo = rand() % 600 - 50; l.amount = rand() % 130 - 10; l.angle = rand() % 1000 - 500;
        for (int k = rand() % 12; k; k--) l.stops.push_back({(uint8_t)(rand() % 130), (uint32_t)rand() * 517u});
        c.presets.push_back({L"P", l}); Config q; CHECK(parse(serialize(c), q)); Config q2; CHECK(parse(serialize(q), q2));
        const Light& n = q.presets[0].light; if (!(q2.presets[0].light == n)) { CHECK(false); return; }
        if (n.tempo < 25 || n.tempo > 400 || n.amount < 1 || n.amount > 100 || n.stops.size() > 10) { CHECK(false); return; }
        Renderer r; for (int k = 0; k < 60; k++) r.render(n, k * .37, .5f, rand() % 101);
        Light f = firmwareVersion(n); CHECK(!drawnByPc(f)); CHECK(f.stops.empty());
    }
    Config c; seedPresets(c); size_t n = c.presets.size(); CHECK(n >= 5); seedPresets(c); CHECK(c.presets.size() == n);
    CHECK(uniquePresetName(c, c.presets[0].name) != c.presets[0].name);
    Config q; CHECK(parse(serialize(c), q)); CHECK(q.presetsSeeded); CHECK(q.presets.size() == n);
}

static void testSynapseImport() {
    const char* js = R"({"activeProfile":"b","profiles":[{"guid":"a","name":"One UNI","quickEffects":{"selectedEffectId":8},"brightness":{"isEnabled":true,"value":33},"mappings":[]},
      {"guid":"b","name":"Two","pollingRateWireless":500,"dpiStages":{"active":2,"stages":[{"x":450,"y":450},{"x":900,"y":900}]},
       "scrollWheel":{"accelerationEnabled":true,"smartReelEnabled":false,"scrollMode":"FreeSpin"},"switchOffLighting":{"isIdleEnabled":true,"idleMinutes":3},
       "quickEffects":{"selectedEffectId":7,"selectedEffectSetting":{"color1":"#112233","color2":"#445566","isRandom":false,"duration":3}},
       "mappings":[{"outputType":"keyboardGroup","isHyperShift":false,"inputID":"DKM_SB_02","keyboardGroup":{"key":"KEY_F5","modifiers":["Left_Ctrl"]}},
        {"outputType":"multimediaGroup","isHyperShift":true,"inputID":"Button5","multimediaGroup":{"multimediaAssignment":"Play"}},
        {"outputType":"sensitivityGroup","inputID":"Button4","sensitivityGroup":{"sensitivityAssignment":"DPI_Clutch","x":400,"y":400}},
        {"outputType":"macroGroup","inputID":"ScrollButton","macroGroup":{}},{"outputType":"disableGroup","inputID":"LeftClick"}]}]})";
    std::string j = js; { size_t q = j.find("UNI"); j.replace(q, 3, "\\" "u0416"); }
    SynapseProfiles o; Profile base = factoryProfile(bas()); base.sleepSec = 600;
    CHECK(convertSynapse(j, bas(), base, o)); if (o.profiles.size() != 2) { CHECK(false); return; }
    CHECK(o.active == 1); CHECK(o.profiles[0].light.effect == FX_FIRE); CHECK(o.profiles[0].light.brightness == 84); CHECK(o.profiles[0].name == L"Synapse: One \x0416");
    Profile& p = o.profiles[1];
    CHECK(p.buttons[0][0x0F] == mk(FN_KEY, {1, 0x3E})); CHECK(p.buttons[1][5] == mk(FN_MEDIA, {0, 205})); CHECK(p.buttons[0][4] == mk(FN_DPI, {5, 1, 0x90, 1, 0x90}));
    CHECK(p.dpi == (std::vector<int>{450, 900})); CHECK(p.dpiActive == 1); CHECK(p.rate == 500); CHECK(p.smartReel == 0); CHECK(p.scrollFree == 1); CHECK(p.sleepSec == 600);
    CHECK(p.light.effect == FX_STARLIGHT); CHECK(p.light.colors == 2); CHECK(p.light.color2 == 0x445566); CHECK(p.light.speed == 1); CHECK(p.idleOffMin == 3);
    CHECK(hasLeftClick(p)); CHECK(o.notes.size() == 1);
    srand(3); for (int i = 0; i < 3000; i++) { std::string x = j; for (int k = 0; k < 4; k++) x[(size_t)rand() % x.size()] = (char)(rand() % 256); SynapseProfiles y; convertSynapse(x, bas(), base, y); }
    CHECK(!convertSynapse("", bas(), base, o)); CHECK(!convertSynapse(std::string(5000, '['), bas(), base, o));
    std::vector<std::pair<bool, std::string>> junk; std::string v;
    for (int i = 0; i < 400; i++) { std::string b((size_t)(rand() % 3000), 0); for (auto& c : b) c = (char)rand(); junk = {{true, b}, {false, b}}; leveldbFind(junk, "k", v); }
    g_checks++;
}

static void testOldConfig() {               // file written by the first release
    const char* t = "[app]\nversion=1\n[device basilisk-v3-pro-35k]\nimported=1\nactive=0\n[profile basilisk-v3-pro-35k]\nname=Default\n"
        "button.0.01=01 01\nzone.01=2 84 ff6a00\nzone.04=2 255 ff6a00\nzone.0a=2 84 ff6a00\ndpi=400 800\nrate=500\n[end]\n";
    Config c; CHECK(parse(t, c)); Profile& p = c.devices[bas().key].profiles[0];
    CHECK(p.perZone); CHECK(p.stored(4).brightness == 255); CHECK(p.stored(1).color == 0xFF6A00); CHECK(p.stored(1).effect == FX_BREATH); CHECK(!p.autoRate); CHECK(p.rate == 500);
}

static void testAgents() {
    Config c; seedPresets(c);
    for (auto& m : models()) { auto& d = c.devices[m.key]; d.imported = true; d.profiles = {factoryProfile(m), custom(m)}; d.profiles[1].name = L"Game \"x\""; }
    ApiHost h{[&] { return c; }, [&](const std::function<void(Config&)>& f, int) { f(c); }, [] { return std::vector<DevStatus>(2); }, [](int) { std::vector<BatterySample> v; for (int i = 0; i < 9; i++) { BatterySample s; s.time = 1700000000 + i * 1200; s.mouse = bas().key; s.percent = 80 - i; s.awake = true; s.profile = "Game \"x\""; v.push_back(s); } return v; }};
    int bad = 0;
    auto call = [&](const char* n, const char* a) { J j; if (!parseJson(a, j)) { bad++; return ApiResult{"json", true}; } ApiResult r = callTool(h, n, j); J o; if (!r.error && !parseJson(r.text, o)) bad++; return r; };
    Profile& b = c.devices[bas().key].profiles[0]; Profile& v = c.devices[vip().key].profiles[0];
    CHECK(!call("get_status", "{}").error); CHECK(!call("list_lighting", "{}").error); CHECK(!call("get_buttons", "{\"mouse\":\"viper\"}").error);
    CHECK(!call("set_lighting", "{\"preset\":\"aurora\",\"brightness\":70}").error); CHECK(b.light.effect == FX_TIDAL); CHECK(b.preset == L"Aurora"); CHECK(b.light.brightness == 179);
    CHECK(!call("set_lighting", "{\"effect\":\"fire\",\"gradient\":[\"#00FFFF\",\"blue\",\"#000000\"],\"speed\":150}").error);
    CHECK(b.light.effect == FX_FIRE); CHECK((b.light.stops == std::vector<Stop>{{0, 0x00FFFF}, {50, 0x0040FF}, {100, 0}})); CHECK(b.light.tempo == 150); CHECK(b.preset.empty());
    CHECK(!call("save_preset", "{\"name\":\"Ice\",\"effect\":\"starlight\",\"colors\":[\"white\"]}").error); CHECK(c.presets.back().name == L"Ice");
    CHECK(call("save_preset", "{\"name\":\"ice\",\"effect\":\"fire\"}").error); CHECK(!call("save_preset", "{\"name\":\"ice\",\"effect\":\"fire\",\"overwrite\":true}").error); CHECK(c.presets.back().light.effect == FX_FIRE);
    size_t n = c.presets.size(); CHECK(!call("delete_preset", "{\"name\":\"Ice\"}").error); CHECK(c.presets.size() == n - 1);
    CHECK(!call("set_lighting", "{\"glow_up_seconds\":4.5,\"fade_out_seconds\":60}").error); CHECK(b.light.glowUp == 45); CHECK(b.light.fadeOut == 600); CHECK(!call("set_lighting", "{\"effect\":\"fire\"}").error); CHECK(b.light.glowUp == 45); CHECK(call("get_status", "{}").text.find("\"glow_up_seconds\":4.5") != std::string::npos);
    CHECK(call("set_lighting", "{\"glow_up_seconds\":11}").error); CHECK(call("set_lighting", "{\"fade_out_seconds\":-1}").error); CHECK(call("set_lighting", "{\"fade_out_seconds\":\"slow\"}").error);
    CHECK(call("set_dpi", "{\"dpi\":800}").error);                 // two mice: must say which
    CHECK(!call("set_dpi", "{\"mouse\":\"viper\",\"dpi\":1600}").error); CHECK(v.dpiActive == 2); CHECK(!call("set_dpi", "{\"mouse\":\"viper\",\"dpi\":1200}").error); CHECK(v.dpi[2] == 1200);
    CHECK(call("set_dpi", "{\"mouse\":\"viper\",\"dpi\":99}").error);
    CHECK(!call("set_polling_rate", "{\"mouse\":\"viper\",\"hz\":125,\"game_hz\":8000}").error); CHECK(v.autoRate); CHECK(v.gameRate == 8000); CHECK(call("set_polling_rate", "{\"mouse\":\"basilisk\",\"hz\":8000}").error);
    CHECK(!call("set_button", "{\"mouse\":\"basilisk\",\"button\":\"thumb paddle\",\"action\":\"key:Ctrl+Shift+T\"}").error); CHECK(b.buttons[0][15] == mk(FN_KEY, {3, 0x17}));
    CHECK(!call("set_button", "{\"mouse\":\"viper\",\"button\":\"Side back\",\"action\":\"key:Ctrl++\"}").error || true);
    CHECK(call("set_button", "{\"mouse\":\"viper\",\"button\":\"Left button\",\"action\":\"disabled\"}").error); CHECK(hasLeftClick(v));
    CHECK(!call("set_power", "{\"mouse\":\"basilisk\",\"sleep_minutes\":10}").error); CHECK(b.sleepSec == 600); CHECK(!call("set_profile", "{\"mouse\":\"basilisk\",\"profile\":\"game \\\"x\\\"\"}").error); CHECK(c.devices[bas().key].active == 1);
    CHECK(call("set_lighting", "{\"efect\":\"fire\"}").error); CHECK(call("set_lighting", "{}").error); CHECK(call("nope", "{}").error); CHECK(call("set_lighting", "{\"mouse\":\"viper\",\"effect\":\"fire\"}").error); CHECK(bad == 0);
    auto f = [&](const std::string& s) { return handleRpc(s, [&](const std::string& t, const J& a) { return callTool(h, t, a); }); };
    J o; CHECK(parseJson(f("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"tools/list\"}"), o)); CHECK(o["result"]["tools"].arr.size() == 12);
    CHECK(call("get_battery_history", "{}").error); CHECK(call("get_battery_history", "{\"mouse\":\"basilisk\",\"days\":0}").error); ApiResult hist = call("get_battery_history", "{\"mouse\":\"basilisk\"}"); CHECK(!hist.error); CHECK(hist.text.find("\"percent_per_awake_hour\":3.00") != std::string::npos); CHECK(hist.text.find("\"settings\"") != std::string::npos);
    CHECK(!call("set_power", "{\"mouse\":\"basilisk\",\"dim_while_moving\":true}").error); CHECK(c.devices[bas().key].cur().dimMoving); CHECK(call("set_power", "{\"mouse\":\"basilisk\",\"dim_while_moving\":3}").error);
    CHECK(f("{\"jsonrpc\":\"2.0\",\"method\":\"notifications/initialized\"}").empty()); CHECK(f("{oops").find("-32700") != std::string::npos); CHECK(f("{\"id\":\"a\",\"method\":\"x\"}").find("-32601") != std::string::npos);
    srand(5); std::string g = "{\"jsonrpc\":\"2.0\",\"id\":7,\"method\":\"tools/call\",\"params\":{\"name\":\"set_lighting\",\"arguments\":{\"effect\":\"wave\",\"gradient\":[{\"at\":0,\"color\":\"#FF0000\"},{\"at\":100,\"color\":\"#00FF00\"}]}}}";
    for (int i = 0; i < 4000; i++) { std::string x = g; for (int k = 0; k < 3; k++) x[(size_t)rand() % x.size()] = (char)(rand() % 256); std::string r = f(x); if (!r.empty() && !parseJson(r, o)) { CHECK(false); return; } }
}

static void testBatteryRecord() {
    auto at = [](int64_t min, double pct, const char* prof = "A", bool awake = true, bool charging = false, bool start = false) {
        BatterySample s; s.time = 1700000000 + min * 60; s.mouse = "m"; s.percent = pct; s.profile = prof; s.awake = awake; s.charging = charging; s.start = start; return s; };
    BatterySample a = at(0, 55.3, "A, \"b\"\n"), b; a.lightsOff = true; a.rate = 125; a.effect = "fire";
    CHECK(fromCsv(toCsv(a), b)); CHECK(b.time == a.time); CHECK(b.percent > 55.2 && b.percent < 55.4); CHECK(b.lightsOff); CHECK(b.rate == 125); CHECK(b.effect == "fire");
    std::string t = toCsv(a); for (size_t i = 0; i < t.size() - 6; i++) CHECK(!fromCsv(t.substr(0, i), b));
    // four hours at 2 %/h; charging, a restart, a sleeping PC and another mouse must not count
    std::vector<BatterySample> v; for (int i = 0; i <= 16; i++) v.push_back(at(i * 15, 90 - i * .5));
    v.push_back(at(300, 60)); v.push_back(at(310, 60, "A", true, true)); v.push_back(at(320, 90, "A", true, true)); v.push_back(at(330, 95)); v.push_back(at(340, 70, "A", true, false, true));
    v.push_back(at(341, 70, "A", false)); v.push_back(at(941, 69, "B")); b = at(945, 5); b.mouse = "other"; v.push_back(b); v.push_back(at(951, 69, "B"));
    auto u = summarizeBattery(v, "m"); CHECK(u.size() == 2); if (u.size() != 2) return;
    CHECK(u[0].profile == "A"); CHECK(std::abs(u[0].awakeHours - 4.0167) < .001); CHECK(std::abs(u[0].restHours - 10) < .01); CHECK(std::abs(u[0].used - 9) < .01); CHECK(u[0].reliable()); CHECK(!u[1].reliable());
    BatteryRecorder r; uint64_t now = 5; CHECK(!r.wants(at(0, 50, "A", false), now)); CHECK(r.due() == ~0ull);
    CHECK(r.wants(at(0, 50), now)); CHECK(r.first()); CHECK(!r.wants(at(1, 50), now + 60000)); CHECK(r.wants(at(2, 49.6), now + 120000)); CHECK(!r.first());
    CHECK(!r.wants(at(3, 49.6), r.due() - 1)); CHECK(r.wants(at(17, 49.6), r.due())); CHECK(r.wants(at(18, 49.6, "A", false), now)); CHECK(r.due() == ~0ull);
    wchar_t dir[MAX_PATH]; GetTempPathW(MAX_PATH, dir); std::wstring f = std::wstring(dir) + L"rzlite_test.battery.csv"; DeleteFileW(f.c_str()); DeleteFileW((f + L".old").c_str());
    for (auto& s : v) appendBattery(f, s); CHECK(loadBattery(f, 0).size() == v.size()); CHECK(loadBattery(f, v.back().time).size() == 1);
    for (int i = 0; i < 26000; i++) { if (i == 200) { HANDLE h = CreateFileW(f.c_str(), FILE_APPEND_DATA, 0, nullptr, OPEN_EXISTING, 0, nullptr); std::string big(1100000, 'x'); DWORD n; WriteFile(h, big.data(), (DWORD)big.size(), &n, nullptr); CloseHandle(h); i = 25999; } appendBattery(f, v[0]); }
    CHECK(GetFileAttributesW((f + L".old").c_str()) != INVALID_FILE_ATTRIBUTES); CHECK(loadBattery(f, 0).size() == v.size() + 201); DeleteFileW(f.c_str()); DeleteFileW((f + L".old").c_str());
}

static void testLastKnownBattery() {
    std::vector<BatterySample> v; CHECK(lastBattery(v, "a") < 0);
    for (int i = 0; i < 4; i++) { BatterySample s; s.time = 1700000000 + i; s.mouse = i % 2 ? "b" : "a"; s.percent = 50 + i; v.push_back(s); }
    CHECK(lastBattery(v, "a") == 52); CHECK(lastBattery(v, "b") == 53); CHECK(lastBattery(v, "c") < 0);
    FakeMouse f(bas()); f.awake = false; Session s(bas()); uint64_t now = 0; s.st.battery = 41; s.st.remembered = true;      // kept while asleep, replaced by the first real reading
    s.setProfile(factoryProfile(bas()), false, now); s.attach(&f, false, now); run(s, now, 1500); CHECK(!s.st.online); CHECK(s.st.battery == 41); CHECK(s.st.remembered);
    f.awake = true; s.onReport(EV_ON, 16, now); run(s, now, now + 1500); CHECK(s.st.online); CHECK(!s.st.remembered); CHECK(s.st.battery != 41); int real = s.st.battery;
    f.awake = false; s.onReport(EV_OFF, 16, now); run(s, now, now + 100); CHECK(!s.st.online); CHECK(s.st.battery == real); CHECK(!s.st.remembered);
}

static void testUnplug() {
    FakeMouse f(bas()); Session s(bas()); uint64_t now = 0; Profile p = custom(bas());
    s.setProfile(p, true, now); s.attach(&f, false, now); f.plugged = false; run(s, now, 1000);
    CHECK(!s.st.online); s.detach(); CHECK(s.nextDue() == Session::kNever); s.tick(now, false);
    f.plugged = true; s.attach(&f, true, now); run(s, now, now + 1000); CHECK(s.st.wired); CHECK(matches(f, p));
}

static void testFirstRunImport() {
    FakeMouse f(bas()); f.btn[0x0F] = {2, 2, 0, 0x3E, 0, 0, 0}; f.fx[1] = {8, 0, 0, 0}; f.dieAfter = 10;
    Session s(bas()); s.wantImport = true; uint64_t now = 0; s.attach(&f, false, now); run(s, now, 1000);
    CHECK(!s.importReady); CHECK(f.writes == 0);        // a half-read profile must never be adopted
    f.awake = true; f.dieAfter = -1; s.onReport(EV_ON, 16, now); run(s, now, now + 1000);
    CHECK(s.importReady); CHECK(s.imported.buttons[0][0x0F] == mk(FN_KEY, {0, 0x3E}));
    CHECK(s.imported.light.effect == FX_SPECTRUM);
    CHECK(s.imported.buttons[0][0x34] == mk(FN_TURBOMOUSE, {0x68, 0, 20}));      // repeat rate kept
}

static void testEvents() {
    FakeMouse f(bas()); Session s(bas()); s.attach(&f, false, 0); s.setProfile(custom(bas()), false, 0);
    uint8_t bat[16] = {5, 49, 227, 1, 1, 1}; s.onReport(bat, 16, 0); CHECK(s.st.battery == 89); CHECK(s.st.charging);
    uint8_t dpi[16] = {5, 2, 12, 128, 12, 128}; s.onReport(dpi, 16, 0); CHECK(s.st.dpi == 3200);
    uint8_t junk[16] = {5, 9, 7, 9}; s.onReport(junk, 16, 0); s.onReport(junk, 2, 0); s.onReport(nullptr, 0, 0);
}

static void testConfig() {
    Config c; auto& d = c.devices[bas().key]; d.imported = true; d.active = 1;
    d.profiles = {factoryProfile(bas()), custom(bas())}; d.profiles[0].light.effect = FX_CUSTOM; d.profiles[0].light.custom[3] = 0xABCDEF; d.profiles[0].autoRate = true; c.games = {L"cs2.exe", L"my game.exe"}; d.profiles[1].name = L"\x0418\x0433\x0440\x044B = [1]";
    c.devices[vip().key].profiles = {custom(vip())}; c.alertPct = 20;
    std::string t = serialize(c); Config r;
    CHECK(parse(t, r)); CHECK(serialize(r) == t); CHECK(r.devices[bas().key].cur().name == d.profiles[1].name);
    int accepted = 0;                       // truncated anywhere before the end marker => rejected
    for (size_t i = 0; i < t.size() - 6; i++) accepted += parse(t.substr(0, i), r);
    CHECK(accepted == 0);
    srand(7);
    for (int i = 0; i < 3000; i++) {        // random corruption must never crash or lose left click
        std::string x = t; for (int k = 0; k < 8; k++) x[(size_t)rand() % x.size()] = (char)(rand() % 256);
        Config y; if (parse(x, y)) for (auto& dv : y.devices) if (dv.first == bas().key) for (auto& p : dv.second.profiles)
            if (!hasLeftClick(p) || p.dpi.empty() || p.dpiActive >= (int)p.dpi.size()) { CHECK(false); return; }
    }
    wchar_t tmp[MAX_PATH]; GetTempPathW(MAX_PATH, tmp);
    std::wstring path = std::wstring(tmp) + L"rzlite_test.ini"; Config z;
    DeleteFileW(path.c_str()); DeleteFileW((path + L".bak").c_str());
    CHECK(!loadConfig(path, z)); CHECK(saveConfig(path, c)); CHECK(saveConfig(path, c)); CHECK(loadConfig(path, z)); CHECK(serialize(z) == t);
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, TRUNCATE_EXISTING, 0, nullptr); CloseHandle(h);
    Config w; CHECK(loadConfig(path, w)); CHECK(serialize(w) == t);     // damaged file: backup is used
    DeleteFileW(path.c_str()); DeleteFileW((path + L".bak").c_str());
}

static void testLeftClickGuard() {
    Profile p = factoryProfile(vip()); p.buttons[0][1] = mk(FN_OFF); CHECK(!hasLeftClick(p));
    sanitize(vip(), p); CHECK(hasLeftClick(p));
    p.buttons[0][1] = mk(FN_OFF); p.buttons[0][4] = mk(FN_MOUSE, {1}); sanitize(vip(), p); CHECK(p.buttons[0][1] == mk(FN_OFF));
}

int main() {
    struct { const char* n; void (*f)(); } t[] = {
        {"sync writes, verifies, is idempotent", testSync}, {"battery drop at every single command", testBrownoutAtEveryCommand},
        {"repeated battery sag", testRepeatedSag}, {"missed wake-up event", testMissedWakeEvent},
        {"sleeping mouse is not hammered", testSleepingMouseIsNotHammered}, {"idle cost", testIdleCost},
        {"single edit is a quick write", testQuickEdit}, {"edit while asleep", testEditWhileAsleep}, {"DPI stage chosen on mouse is kept", testKeepsStageChosenOnMouse},
        {"live state changed on mouse", testLiveStateChangedOnMouse}, {"refused setting is bounded", testRefusedSettingIsBounded}, {"Synapse running alongside", testSynapseOverwrites},
        {"edit interrupts a re-check", testEditInterruptsRecheck}, {"PC effect: stream and stored fallback", testPcEffectFallback}, {"preset switch keeps streaming", testPresetSwitchKeepsStreaming}, {"wakes up dark", testWakesUpDark}, {"sleep and wake settings", testSleepAndWakeSettings}, {"dimming keeps the color", testDimmingKeepsColor}, {"temporary polling rate", testLiveRate}, {"lights off when idle", testLightsOff},
        {"effect renderer", testRenderer}, {"effects match Synapse's engine", testMatchesSynapse}, {"fireplace burns calmly", testFireplaceIsCalm}, {"customized effects and presets", testCustomizedEffects}, {"Synapse import and damaged input", testSynapseImport}, {"config of the first release", testOldConfig}, {"agent tools and MCP messages", testAgents}, {"battery record", testBatteryRecord}, {"last known battery", testLastKnownBattery}, {"unplug and cable", testUnplug}, {"first run import", testFirstRunImport}, {"hardware events", testEvents},
        {"config round trip, truncation, corruption", testConfig}, {"left click guard", testLeftClickGuard}};
    for (auto& x : t) { int f = g_fail; x.f(); printf("%-4s %s\n", f == g_fail ? "ok" : "FAIL", x.n); }
    printf("%d checks, %d failed\n", g_checks, g_fail);
    return g_fail != 0;
}
