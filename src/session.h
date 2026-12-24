// Keeps one mouse in the state the user asked for. Free of Windows calls so the
// tests can run it against a simulated mouse with a simulated clock.
#pragma once
#include "hid.h"
#include "model.h"

namespace rz {

struct Link {
    virtual ~Link() = default;
    virtual Status cmd(uint8_t cls, uint8_t id, uint8_t size, const std::vector<uint8_t>& args,
                       std::vector<uint8_t>* out) = 0;
    // Sends without waiting for an answer (lighting frames).
    virtual bool post(uint8_t cls, uint8_t id, uint8_t size, const std::vector<uint8_t>& args) = 0;
    virtual bool interrupted() { return false; }    // the user changed something: cut a re-check short
};

enum class SyncResult { Done, Partial, Offline, Interrupted };
struct SyncReport {
    SyncResult result = SyncResult::Offline;
    int reads = 0, writes = 0;
    std::vector<std::string> failed;
};

// Reads every setting and writes only those that differ, then verifies the write.
// `userEdit` also applies things the mouse's own buttons can change (DPI stage, wheel mode).
// `known` (optional) is what the mouse is already confirmed to have: equal settings are skipped,
// which makes a single edit in the UI take a few milliseconds instead of a full check.
// `keepStream`: frames are being shown; go back to them right after each write that interrupts them.
// `hosted`: RzLite draws the lighting, so the mouse stores darkness instead of a stand-in. A mouse that wakes up shows
// what it has stored until RzLite is back, and an unrelated bright effect in that second is startling.
SyncReport syncDevice(Link& link, const Model& m, const Profile& p, bool userEdit, const Profile* known = nullptr,
                      bool interruptible = false, bool keepStream = false, bool hosted = false);
// Reads the settings stored in the mouse. Leaves `out` untouched unless everything was read.
Status importProfile(Link& link, const Model& m, Profile& out);

struct DevStatus {
    bool present = false;       // receiver or cable plugged in
    bool online = false;        // mouse itself is awake and answering
    bool pending = false;       // settings are waiting to be applied or verified
    bool wired = false;
    int battery = -1;           // percent, -1 unknown
    int batteryRaw = 0;         // 0..255 as the mouse reports it
    bool remembered = false;    // `battery` is from an earlier run of RzLite, the mouse has not reported yet
    bool charging = false;
    int dpi = 0;
    int freeSpin = -1;
    int rate = 0;               // polling rate in effect right now, 0 unknown
    bool lightsOff = false;     // switched off because the PC is idle
    int failed = 0;             // settings the mouse refused
    int syncs = 0, totalWrites = 0;
    bool operator==(const DevStatus& o) const {
        return present == o.present && online == o.online && pending == o.pending && wired == o.wired &&
               battery == o.battery && batteryRaw == o.batteryRaw && remembered == o.remembered && charging == o.charging && dpi == o.dpi && freeSpin == o.freeSpin && rate == o.rate && lightsOff == o.lightsOff && failed == o.failed;
    }
};

class Session {
public:
    static constexpr uint64_t kNever = ~0ull;
    explicit Session(const Model& m) : model(m) {}

    void attach(Link* link, bool wired, uint64_t now);
    void detach();
    void setProfile(const Profile& p, bool userEdit, uint64_t now);     // desired state
    void onReport(const uint8_t* data, size_t n, uint64_t now);         // HID input report 5
    void tick(uint64_t now, bool otherDriverRunning);
    uint64_t nextDue() const;
    void setLiveRate(int hz, uint64_t now);         // temporary rate, 0 = use the stored one
    void setLightsOff(bool off, uint64_t now);
    // Stays true while a changed setting is on its way, so switching presets does not interrupt the animation.
    bool streaming() const { return link_ && st.online && live_ == Live::Stream && wantLive() == Live::Stream && (!st.pending || !full_); }
    const Profile& profile() const { return want_; }
    int streamRun() const { return streamRun_; }    // changes whenever the mouse was switched to frame mode again
    void leaveStandIn();                // RzLite closes: leave an effect the mouse can show alone
    void refreshBattery(uint64_t now) { if (st.online) batteryAt_ = now; }

    const Model& model;
    DevStatus st;
    bool hosted = false;                // see syncDevice
    bool wantImport = false;            // first run: adopt what the mouse has
    bool importReady = false;           // `imported` is valid, owner should store it
    Profile imported;
    SyncReport last;

private:
    void wentOffline(uint64_t now);
    void wentOnline(uint64_t now);
    void readBattery(uint64_t now);
    bool applyLive(uint64_t now);       // rate and lighting that exist only while powered
    enum class Live { Unknown, Stored, Off, Stream };
    Live wantLive() const;

    Link* link_ = nullptr;
    Profile want_, applied_;
    bool have_ = false, userEdit_ = false, full_ = true;    // full_: nothing is known about the mouse
    uint64_t syncAt_ = kNever, batteryAt_ = kNever, recheckAt_ = kNever;
    Live live_ = Live::Unknown;
    int streamRun_ = 0;
    int liveRate_ = 0, rateWant_ = 0;
    bool lightsOff_ = false, liveDirty_ = false;
    int backoff_ = 0, partial_ = 0, rechecks_ = 0;
};

} // namespace rz
