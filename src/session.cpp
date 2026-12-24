#include "session.h"
#include <algorithm>

namespace rz {

using Bytes = std::vector<uint8_t>;
static constexpr uint8_t kStored = 1;       // onboard profile 1: active and kept in flash
static uint8_t hi(int v) { return (uint8_t)(v >> 8); }
static uint8_t lo(int v) { return (uint8_t)v; }

static Bytes effectArgs(uint8_t profile, uint8_t zone, const Light& l) {
    Bytes b{profile, zone, l.effect, 0, 0, 0};
    auto add = [&](uint32_t c) { b.push_back((uint8_t)(c >> 16)); b.push_back((uint8_t)(c >> 8)); b.push_back((uint8_t)c); b[5]++; };
    static const uint8_t wave[] = {0x3C, 0x28, 0x14};
    switch (l.effect) {
    case FX_STATIC: add(l.color); break;
    case FX_BREATH: b[3] = l.colors; if (l.colors >= 1) add(l.color); if (l.colors == 2) add(l.color2); break;
    case FX_WAVE: b[3] = l.reverse ? 2 : 1; b[4] = wave[l.speed - 1]; break;
    case FX_REACTIVE: b[4] = (uint8_t)(4 - l.speed); add(l.color); break;
    }
    return b;
}

static uint8_t rateCode(const Model& m, int hz) { return (uint8_t)((m.highSpeedPolling ? 8000 : 1000) / hz); }

namespace {
// Thrown out of the sync when the mouse stops answering: there is no point in
// sending the remaining commands, the whole pass is repeated once it is back.
struct Gone { Status why; };
struct Yield {};

struct Pass {
    Link& link;
    SyncReport rep;
    bool interruptible = false;

    Status get(uint8_t cls, uint8_t id, uint8_t size, const Bytes& args, Bytes& out, size_t minLen) {
        if (interruptible && link.interrupted()) throw Yield{};
        rep.reads++;
        Status s = link.cmd(cls, id, size, args, &out);
        if (s == Status::Timeout || s == Status::IoError) throw Gone{s};
        if (s == Status::Ok && out.size() < minLen) s = Status::Failed;
        return s;
    }
    // same(data) says whether the device already has the wanted value.
    template <class Same>
    void ensure(const char* name, uint8_t cls, uint8_t id, uint8_t getSize, const Bytes& getArgs, size_t minLen,
                Same same, uint8_t setSize, const Bytes& setArgs, bool backToFrames = false) {
        Bytes cur;
        Status s = get(cls, (uint8_t)(id | 0x80), getSize, getArgs, cur, minLen);
        if (s == Status::Unsupported) return;           // this firmware has no such setting
        if (s == Status::Ok && same(cur)) return;
        for (int i = 0; i < 2; i++) {
            rep.writes++;
            s = link.cmd(cls, id, setSize, setArgs, nullptr);
            if (s == Status::Timeout || s == Status::IoError) throw Gone{s};
            // Storing an effect also shows it. Return to the running animation before anyone can see that.
            if (backToFrames && link.cmd(15, 0x02, 6, {0, 0, 8, 0, 0, 0}, nullptr) == Status::Timeout) throw Gone{Status::Timeout};
            if (s == Status::Unsupported) break;
            if (get(cls, (uint8_t)(id | 0x80), getSize, getArgs, cur, minLen) == Status::Ok && same(cur)) return;
        }
        rep.failed.push_back(name);
    }
};
} // namespace

SyncReport syncDevice(Link& link, const Model& m, const Profile& p, bool userEdit, const Profile* k, bool interruptible, bool keepStream, bool hosted) {
    auto toStore = [hosted](const Profile& q, uint8_t zone) {
        Light z = q.stored(zone);
        if (hosted && !q.perZone && drawnByPc(q.light)) { Light off; off.effect = FX_OFF; off.brightness = z.brightness; return off; }
        return z;
    };
    Pass c{link, {}, interruptible};
    auto is = [](size_t at, Bytes want) {
        return [at, want](const Bytes& d) {
            return d.size() >= at + want.size() && std::equal(want.begin(), want.end(), d.begin() + (ptrdiff_t)at);
        };
    };
    try {
        // Onboard mode first: from here on the firmware runs the stored settings by itself.
        if (!k) c.ensure("device mode", 0, 0x04, 2, {}, 2, is(0, {0, 0}), 2, {0, 0});

        for (uint8_t layer = 0; layer < 2; layer++)
            for (auto& kv : p.buttons[layer]) {
                const Action& a = kv.second;
                if (k) { auto it = k->buttons[layer].find(kv.first); if (it != k->buttons[layer].end() && it->second == a) continue; }
                Bytes set{kStored, kv.first, layer, a.fn, a.len, a.d[0], a.d[1], a.d[2], a.d[3], a.d[4]};
                for (size_t i = 5u + a.len; i < 10; i++) set[i] = 0;
                c.ensure("button", 2, 0x0C, 10, {kStored, kv.first, layer}, 10,
                         [&](const Bytes& d) {
                             // d[2] is a stale layer echo on some firmware: ignored on purpose.
                             return d[1] == kv.first && d[3] == a.fn && std::equal(set.begin() + 5, set.begin() + 5 + a.len, d.begin() + 5);   // not d[4], see dataLen
                         }, 10, set);
            }

        Bytes cur;
        if (!(k && k->dpi == p.dpi && k->dpiActive == p.dpiActive) && c.get(4, 0x86, 80, {kStored}, cur, 3) == Status::Ok) {
            int n = (int)p.dpi.size();
            uint8_t active = (uint8_t)(p.dpiActive + 1);
            if (!userEdit && cur[1] >= 1 && cur[1] <= n) active = cur[1];   // keep the stage chosen on the mouse
            Bytes set{kStored, active, (uint8_t)n};
            for (int i = 0; i < 5; i++) {
                int v = i < n ? p.dpi[(size_t)i] : 0;
                Bytes stage{(uint8_t)(i < n ? i + 1 : 0), hi(v), lo(v), hi(v), lo(v), 0, 0};
                set.insert(set.end(), stage.begin(), stage.end());
            }
            c.ensure("dpi", 4, 0x06, 80, {kStored}, 3 + 7u * n,
                     [&](const Bytes& d) {
                         if (d[1] != active || d[2] != n) return false;
                         for (int i = 0; i < n; i++)
                             if (!std::equal(set.begin() + 3 + 7 * i, set.begin() + 8 + 7 * i, d.begin() + 3 + 7 * i)) return false;
                         return true;
                     }, 38, set);
        }

        uint8_t rate = rateCode(m, p.rate), pollCmd = m.highSpeedPolling ? 0x40 : 0x0E;
        if (!k || k->rate != p.rate) c.ensure("polling rate", 0, pollCmd, 2, {kStored}, 2, is(1, {rate}), 2, {kStored, rate});
        if (!k || k->sleepSec != p.sleepSec) c.ensure("sleep timer", 7, 0x03, 2, {}, 2, is(0, {hi(p.sleepSec), lo(p.sleepSec)}), 2, {hi(p.sleepSec), lo(p.sleepSec)});
        uint8_t low = (uint8_t)((p.lowPct * 255 + 50) / 100);
        if (!k || k->lowPct != p.lowPct) c.ensure("low power threshold", 7, 0x01, 1, {}, 1, is(0, {low}), 1, {low});

        if (m.wheel) {
            if (!k || k->accel != p.accel) c.ensure("scroll acceleration", 2, 0x16, 2, {kStored}, 2, is(1, {(uint8_t)p.accel}), 2, {kStored, (uint8_t)p.accel});
            if (!k || k->smartReel != p.smartReel) c.ensure("smart reel", 2, 0x17, 80, {kStored}, 2, is(1, {(uint8_t)p.smartReel}), 80, {kStored, (uint8_t)p.smartReel});
            if (userEdit && (!k || k->scrollFree != p.scrollFree))
                c.ensure("wheel mode", 2, 0x14, 2, {kStored}, 2, is(1, {(uint8_t)p.scrollFree}), 2, {kStored, (uint8_t)p.scrollFree});
        }
        if (!p.zones.empty()) {
            // The abrupt dimming inside the mouse is only used for effects that also run inside the mouse.
            auto inMouse = [](const Profile& q) { return (uint8_t)(q.dimMoving && (q.perZone || !drawnByPc(q.light))); };
            uint8_t dim = inMouse(p);
            if (!k || inMouse(*k) != dim) c.ensure("smart dimming", 7, 0x13, 3, {kStored}, 3, is(1, {dim}), 3, {kStored, dim, 1});
        }
        if (keepStream && !p.zones.empty() && !p.perZone && p.light.effect != FX_CUSTOM) {
            // Store the stand-in effect for all zones with one write and return to the frames in the same breath.
            // The checks below read it back and repair whatever did not arrive.
            const Light z = toStore(p, p.zones.begin()->first);
            if (!k || !(toStore(*k, p.zones.begin()->first) == z)) {
                Bytes all = effectArgs(kStored, 0, z);
                link.post(15, 0x02, (uint8_t)all.size(), all);
                if (link.cmd(15, 0x02, 6, {0, 0, 8, 0, 0, 0}, nullptr) == Status::Timeout) throw Gone{Status::Timeout};
            }
        }
        for (auto& kv : p.zones) {
            const Light z = toStore(p, kv.first);
            if (k && toStore(*k, kv.first) == z) continue;
            Bytes set = effectArgs(kStored, kv.first, z);
            c.ensure("lighting effect", 15, 0x02, 80, {kStored, kv.first}, 6,
                     [&](const Bytes& d) {
                         return d.size() >= set.size() && std::equal(set.begin() + 2, set.end(), d.begin() + 2);
                     }, (uint8_t)set.size(), set, keepStream);
            c.ensure("brightness", 15, 0x04, 3, {kStored, kv.first}, 3, is(2, {z.brightness}), 3, {kStored, kv.first, z.brightness});
        }
        if (m.dongleLeds && (!k || k->leds != p.leds))
            c.ensure("receiver LEDs", 7, 0x15, 3, {}, 3, is(0, {p.leds[0], p.leds[1], p.leds[2]}), 3, {p.leds[0], p.leds[1], p.leds[2]});
        c.rep.result = c.rep.failed.empty() ? SyncResult::Done : SyncResult::Partial;
    } catch (const Gone&) {
        c.rep.result = SyncResult::Offline;
    } catch (const Yield&) {
        c.rep.result = SyncResult::Interrupted;
    }
    return c.rep;
}

Status importProfile(Link& link, const Model& m, Profile& out) {
    Profile p = factoryProfile(m);
    Status bad = Status::Ok;
    auto get = [&](uint8_t cls, uint8_t id, uint8_t size, const Bytes& args, size_t minLen, Bytes& d) {
        if (bad != Status::Ok) return false;
        Status s = link.cmd(cls, id, size, args, &d);
        if (s == Status::Unsupported) return false;
        if (s != Status::Ok) { bad = s; return false; }
        return d.size() >= minLen;
    };
    Bytes d;
    for (uint8_t layer = 0; layer < 2; layer++)
        for (auto& b : m.buttons)
            if (get(2, 0x8C, 10, {kStored, b.id, layer}, 10, d)) {
                Action a;
                a.fn = d[3];
                a.len = dataLen(d[3], d[5], d[4]);
                std::copy(d.begin() + 5, d.begin() + 5 + a.len, a.d.begin());
                p.buttons[layer][b.id] = a;
            }
    if (get(4, 0x86, 80, {kStored}, 3, d) && d[2] >= 1 && d[2] <= 5 && d.size() >= 3u + 7u * d[2]) {
        p.dpi.clear();
        for (int i = 0; i < d[2]; i++) p.dpi.push_back((d[4 + 7 * i] << 8) | d[5 + 7 * i]);
        p.dpiActive = d[1] - 1;
    }
    if (get(0, m.highSpeedPolling ? 0xC0 : 0x8E, 2, {kStored}, 2, d) && d[1]) p.rate = (m.highSpeedPolling ? 8000 : 1000) / d[1];
    if (get(7, 0x83, 2, {}, 2, d)) p.sleepSec = (d[0] << 8) | d[1];
    if (get(7, 0x81, 1, {}, 1, d)) p.lowPct = (d[0] * 100 + 127) / 255;
    if (m.wheel) {
        if (get(2, 0x94, 2, {kStored}, 2, d)) p.scrollFree = d[1];
        if (get(2, 0x96, 2, {kStored}, 2, d)) p.accel = d[1];
        if (get(2, 0x97, 80, {kStored}, 2, d)) p.smartReel = d[1];
    }
    for (auto& zd : m.zones) {
        Light& z = p.zones[zd.id];
        if (get(15, 0x82, 80, {kStored, zd.id}, 6, d)) {
            uint8_t e = d[2];
            z.effect = e <= FX_REACTIVE ? e : (uint8_t)FX_SPECTRUM;     // host-streamed frames cannot be stored
            if (d[5] >= 1 && d.size() >= 9) z.color = ((uint32_t)d[6] << 16) | ((uint32_t)d[7] << 8) | d[8];
            if (d[5] >= 2 && d.size() >= 12) z.color2 = ((uint32_t)d[9] << 16) | ((uint32_t)d[10] << 8) | d[11];
            if (e == FX_BREATH) z.colors = (std::min)(d[5], (uint8_t)2);
            if (e == FX_WAVE) { z.reverse = d[3] == 2; z.speed = d[4] > 0x32 ? 1 : d[4] > 0x1E ? 2 : 3; }
            if (e == FX_REACTIVE && d[4] >= 1 && d[4] <= 3) z.speed = (uint8_t)(4 - d[4]);
        }
        if (get(15, 0x84, 3, {kStored, zd.id}, 3, d)) z.brightness = d[2];
    }
    if (m.dongleLeds && get(7, 0x95, 3, {}, 3, d)) p.leds = {d[0], d[1], d[2]};
    if (bad != Status::Ok) return bad;
    if (!p.zones.empty()) {
        p.light = p.zones.begin()->second;
        for (auto& z : p.zones) p.perZone |= z.second != p.light;
        p.light.custom.fill(p.light.color);
    }
    p.gameRate = p.rate;
    sanitize(m, p);
    out = std::move(p);
    return Status::Ok;
}

// ---- Session ----------------------------------------------------------------
void Session::attach(Link* link, bool wired, uint64_t now) {
    link_ = link;
    st.present = true;
    st.wired = wired;
    st.online = false;
    backoff_ = partial_ = 0;
    rechecks_ = 2;
    full_ = true;
    live_ = Live::Unknown;
    liveRate_ = 0;
    st.pending = true;
    syncAt_ = now + 300;
    batteryAt_ = kNever;
}

void Session::detach() {
    link_ = nullptr;
    st.present = st.online = st.wired = st.charging = false;
    st.pending = true;              // verify again on the next attach
    syncAt_ = batteryAt_ = recheckAt_ = kNever;
}

void Session::setProfile(const Profile& p, bool userEdit, uint64_t now) {
    want_ = p;
    have_ = true;
    userEdit_ = userEdit_ || userEdit;
    liveDirty_ = true;
    st.pending = true;
    partial_ = 0;
    // While the mouse sleeps the edit simply waits: the wake-up event triggers it.
    if (link_ && (st.online || syncAt_ == kNever)) syncAt_ = now;
}

void Session::wentOnline(uint64_t now) {
    st.online = true;
    st.pending = true;
    backoff_ = partial_ = 0;
    rechecks_ = 2;
    full_ = true;
    live_ = Live::Unknown;
    liveRate_ = 0;
    recheckAt_ = kNever;
    syncAt_ = now + 400;            // let the radio link settle before the first command
}

void Session::wentOffline(uint64_t now) {
    st.online = false;
    st.pending = true;
    full_ = true;
    live_ = Live::Unknown;
    liveRate_ = 0;
    batteryAt_ = recheckAt_ = kNever;
    // Wake-ups are reported by the receiver, so these retries are only a safety net.
    static const uint64_t wait[] = {2000, 10000, 60000, 300000};
    syncAt_ = now + wait[(std::min)(backoff_, 3)];
    backoff_++;
}

void Session::onReport(const uint8_t* b, size_t n, uint64_t now) {
    if (n < 6 || b[0] != 5 || !link_) return;
    switch (b[1]) {
    case 9:                                         // radio link changed
        if (b[3] != 1) break;                       // not the mouse
        if (b[2] == 3) wentOnline(now);
        else if (b[2] == 2) { backoff_ = 3; wentOffline(now); }
        break;
    case 49:                                        // battery
        st.battery = (b[2] * 100 + 127) / 255;
        st.batteryRaw = b[2];
        st.remembered = false;
        st.charging = b[3] != 0;
        if (!st.online) wentOnline(now);
        break;
    // Changed on the mouse itself: remember that it no longer matches what was applied.
    case 2: st.dpi = (b[2] << 8) | b[3]; applied_.dpiActive = -1; break;
    case 57: st.freeSpin = b[2]; applied_.scrollFree = b[2]; break;
    }
}

void Session::readBattery(uint64_t now) {
    Bytes d;
    Status s = link_->cmd(7, 0x80, 2, {}, &d);
    if (s == Status::Timeout || s == Status::IoError) { backoff_ = 0; wentOffline(now); return; }
    if (s == Status::Ok && d.size() >= 2) { st.battery = (d[1] * 100 + 127) / 255; st.batteryRaw = d[1]; st.remembered = false; }
    if (link_->cmd(7, 0x84, 2, {}, &d) == Status::Ok && d.size() >= 2) st.charging = d[1] != 0;
    batteryAt_ = now + 600000;      // changes also arrive as events; this is a backstop
}

void Session::tick(uint64_t now, bool other) {
    if (!link_) return;
    if (now >= syncAt_) {
        syncAt_ = kNever;
        if (wantImport) {
            Profile p;
            if (importProfile(*link_, model, p) != Status::Ok) { wentOffline(now); return; }
            imported = p;
            importReady = true;
            wantImport = false;
            want_ = p;
            have_ = true;
        }
        if (have_) {
            bool quick = !full_;
            bool keep = quick && live_ == Live::Stream && wantLive() == Live::Stream;
            last = syncDevice(*link_, model, want_, userEdit_, quick ? &applied_ : nullptr, false, keep, hosted);
            st.totalWrites += last.writes;
            if (last.result == SyncResult::Offline) { wentOffline(now); return; }
            // Storing a value also changes the live one: a stream or a temporary rate has to be set up again.
            if (last.writes && live_ != Live::Stored && !keep) live_ = Live::Unknown;
            if (last.writes && (!quick || applied_.rate != want_.rate)) liveRate_ = 0;
            st.syncs++;
            st.online = true;
            backoff_ = 0;
            st.failed = (int)last.failed.size();
            if (last.result == SyncResult::Partial && partial_ < 3) {
                syncAt_ = now + (2000ull << partial_++);        // bounded: never fight the firmware forever
                st.pending = true;
                full_ = true;
            } else {
                applied_ = want_;
                if (!userEdit_) { applied_.dpiActive = -1; applied_.scrollFree = -1; }  // left as found on the mouse
                full_ = false;
                st.pending = false;
                userEdit_ = false;
                // Synapse pushes its own settings a few seconds after a wake-up; look again afterwards.
                if (other && rechecks_ > 0 && recheckAt_ == kNever) recheckAt_ = now + 6000;
            }
            Bytes d;
            if (link_->cmd(4, 0x85, 7, {0}, &d) == Status::Ok && d.size() >= 3) st.dpi = (d[1] << 8) | d[2];
            if (model.wheel && link_->cmd(2, 0x94, 2, {kStored}, &d) == Status::Ok && d.size() >= 2) st.freeSpin = d[1];
            if (!quick) readBattery(now);
        }
    }
    if (now >= recheckAt_ && syncAt_ == kNever && have_) {
        recheckAt_ = kNever;
        last = syncDevice(*link_, model, want_, false, nullptr, true, false, hosted);
        st.totalWrites += last.writes;
        if (last.result == SyncResult::Offline) { wentOffline(now); return; }
        if (last.result == SyncResult::Interrupted) recheckAt_ = now + 1500;
        else if (--rechecks_ > 0) recheckAt_ = now + 20000;
        if (last.writes || last.result != SyncResult::Interrupted) { live_ = Live::Unknown; liveRate_ = 0; }
    }
    if (st.online && !st.pending && have_ && !applyLive(now)) return;
    liveDirty_ = false;
    if (now >= batteryAt_) readBattery(now);
}

void Session::leaveStandIn() {
    if (!hosted || !link_ || !st.online || !have_ || want_.perZone || !drawnByPc(want_.light)) return;
    for (auto& z : model.zones) {
        Bytes b = effectArgs(kStored, z.id, want_.stored(z.id));
        Status s = link_->cmd(15, 0x02, (uint8_t)b.size(), b, nullptr);
        if (s == Status::Timeout || s == Status::IoError) return;
    }
}

Session::Live Session::wantLive() const {
    if (lightsOff_) return Live::Off;
    return !want_.perZone && drawnByPc(want_.light) ? Live::Stream : Live::Stored;
}

void Session::setLiveRate(int hz, uint64_t) { if (hz != rateWant_) { rateWant_ = hz; liveDirty_ = true; } }
void Session::setLightsOff(bool off, uint64_t) { if (off != lightsOff_) { lightsOff_ = off; liveDirty_ = true; } }

bool Session::applyLive(uint64_t now) {
    auto gone = [&](Status s) { if (s != Status::Timeout && s != Status::IoError) return false; wentOffline(now); return true; };
    int hz = rateWant_ ? rateWant_ : want_.rate;
    if (liveRate_ != hz) {
        // Profile 0 is the running state: nothing is written to the mouse's flash here.
        uint8_t code = rateCode(model, hz), id = model.highSpeedPolling ? 0x40 : 0x0E;
        Bytes d;
        Status s = link_->cmd(0, (uint8_t)(id | 0x80), 2, {0}, &d);
        if (gone(s)) return false;
        if (s == Status::Ok && d.size() >= 2 && d[1] != code && gone(link_->cmd(0, id, 2, {0, code}, nullptr))) return false;
        liveRate_ = st.rate = hz;
    }
    Live w = wantLive();
    if (!model.zones.empty() && live_ != w) {
        if (w == Live::Stored) {
            for (auto& z : model.zones) if (gone(link_->cmd(15, 0x02, (uint8_t)effectArgs(0, z.id, want_.stored(z.id)).size(), effectArgs(0, z.id, want_.stored(z.id)), nullptr))) return false;
        } else if (gone(link_->cmd(15, 0x02, 6, {0, 0, (uint8_t)(w == Live::Off ? 0 : 8), 0, 0, 0}, nullptr))) return false;
        live_ = w;
        if (w == Live::Stream) streamRun_++;
        st.lightsOff = w == Live::Off;
    }
    return true;
}

uint64_t Session::nextDue() const { return liveDirty_ && link_ && st.online && !st.pending ? 0 : link_ ? (std::min)({syncAt_, batteryAt_, recheckAt_}) : kNever; }

} // namespace rz
