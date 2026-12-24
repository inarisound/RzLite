#include "synapse.h"
#include "json.h"
#include <windows.h>
#include <algorithm>
#include <cstring>
#include <map>
#include <memory>

namespace rz {

#include "synapse_keys.inc"

// ---- LevelDB (the format behind Chromium's local storage) --------------------
// Every read is bounds checked: the files belong to another program and may be mid-write.
namespace {

struct Cur {
    const uint8_t* p; size_t n; size_t i = 0; bool ok = true;
    explicit Cur(const std::string& s) : p((const uint8_t*)s.data()), n(s.size()) {}
    uint8_t u8() { if (i >= n) { ok = false; return 0; } return p[i++]; }
    uint64_t le(int c) { uint64_t v = 0; for (int k = 0; k < c; k++) v |= (uint64_t)u8() << (8 * k); return v; }
    uint64_t var() { uint64_t v = 0; for (int s = 0; s < 64; s += 7) { uint8_t b = u8(); v |= (uint64_t)(b & 127) << s; if (b < 128) return v; } ok = false; return 0; }
    std::string take(uint64_t c) { if (!ok || c > n - i) { ok = false; return {}; } std::string s((const char*)p + i, (size_t)c); i += (size_t)c; return s; }
};

bool unsnappy(const std::string& in, std::string& out) {
    Cur c(in);
    uint64_t want = c.var();
    if (!c.ok || want > (64u << 20)) return false;
    out.clear();
    out.reserve((size_t)want);
    while (c.ok && c.i < c.n) {
        uint8_t t = c.u8();
        size_t len, off;
        if ((t & 3) == 0) {
            uint64_t l = t >> 2;
            if (l >= 60) l = c.le((int)l - 59);
            out += c.take(l + 1);
            if (out.size() > want) return false;
            continue;
        }
        if ((t & 3) == 1) { len = ((t >> 2) & 7) + 4u; off = ((size_t)(t >> 5) << 8) | c.u8(); }
        else { len = (t >> 2) + 1u; off = (size_t)c.le((t & 3) == 2 ? 2 : 4); }
        if (!c.ok || !off || off > out.size() || out.size() + len > want) return false;
        for (size_t k = 0; k < len; k++) out += out[out.size() - off];
    }
    return c.ok && out.size() == want;
}

bool readBlock(const std::string& f, uint64_t off, uint64_t size, std::string& out) {
    if (off > f.size() || size > f.size() - off || f.size() - off - size < 5) return false;
    std::string raw = f.substr((size_t)off, (size_t)size);
    char type = f[(size_t)(off + size)];
    if (type == 0) { out = std::move(raw); return true; }
    return type == 1 && unsnappy(raw, out);
}

template <class Fn> void entries(const std::string& b, Fn fn) {
    if (b.size() < 4) return;
    uint32_t restarts;
    memcpy(&restarts, b.data() + b.size() - 4, 4);
    if (restarts > b.size() / 4 - 1) return;
    std::string body = b.substr(0, b.size() - 4 - 4u * restarts), key;
    Cur c(body);
    while (c.ok && c.i < c.n) {
        uint64_t shared = c.var(), add = c.var(), vlen = c.var();
        if (!c.ok || shared > key.size()) return;
        key.resize((size_t)shared);
        key += c.take(add);
        std::string v = c.take(vlen);
        if (c.ok) fn(key, v);
    }
}

struct Best { uint64_t seq = 0; bool live = false; std::string value; bool any = false; };

void offer(Best& b, uint64_t seq, bool live, const std::string& v) {
    if (b.any && seq <= b.seq) return;
    b.any = true; b.seq = seq; b.live = live; b.value = v;
}

void scanTable(const std::string& f, const std::string& want, Best& best) {
    if (f.size() < 48) return;
    std::string foot = f.substr(f.size() - 48), index, block;
    Cur c(foot);
    c.var(); c.var();
    uint64_t off = c.var(), size = c.var();
    if (!c.ok || !readBlock(f, off, size, index)) return;
    entries(index, [&](const std::string&, const std::string& h) {
        Cur hc(h);
        uint64_t o = hc.var(), s = hc.var();
        if (!hc.ok || !readBlock(f, o, s, block)) return;
        entries(block, [&](const std::string& k, const std::string& v) {
            if (k.size() != want.size() + 8 || k.compare(0, want.size(), want)) return;
            uint64_t tag;
            memcpy(&tag, k.data() + want.size(), 8);
            offer(best, tag >> 8, (tag & 255) == 1, v);
        });
    });
}

void scanLog(const std::string& f, const std::string& want, Best& best) {
    std::string rec;
    size_t i = 0;
    while (i + 7 <= f.size()) {
        size_t left = 32768 - i % 32768;
        if (left < 7) { i += left; continue; }
        size_t len = (uint8_t)f[i + 4] | (size_t)(uint8_t)f[i + 5] << 8;
        int type = f[i + 6];
        i += 7;
        if (type < 1 || type > 4 || len > f.size() - i) return;     // unwritten tail
        if (type <= 2) rec.clear();
        rec.append(f, i, len);
        i += len;
        if (type != 1 && type != 4) continue;
        Cur c(rec);
        uint64_t seq = c.le(8), n = c.le(4);
        for (uint64_t k = 0; k < n && c.ok; k++) {
            uint8_t op = c.u8();
            std::string key = c.take(c.var()), v;
            if (op) v = c.take(c.var());
            if (c.ok && key == want) offer(best, seq + k, op == 1, v);
        }
    }
}

// ---- JSON --------------------------------------------------------------------
std::wstring wide(const std::string& s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w((size_t)n, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n);
    return w;
}
bool color(const J& j, uint32_t& c) {
    if (j.t != J::Str || j.str.size() != 7 || j.str[0] != '#') return false;
    c = (uint32_t)strtoul(j.str.c_str() + 1, nullptr, 16);
    return true;
}

uint8_t buttonId(const std::string& s) {
    static const std::map<std::string, int> ids = {
        {"LeftClick", 1}, {"RightClick", 2}, {"ScrollButton", 3}, {"Button4", 4}, {"Button5", 5}, {"DKM_M_03", 4}, {"DKM_M_04", 5},
        {"ScrollUp", 9}, {"ScrollDown", 10}, {"DKM_SB_01", 14}, {"DKM_SB_02", 15}, {"DKM_SB_03", 0x60}, {"DKM_M_106", 0x6A},
        {"ScrollLeft", 0x34}, {"ScrollRight", 0x35}, {"RepeatScrollLeft", 0x34}, {"RepeatScrollRight", 0x35}};
    auto it = ids.find(s);
    return it == ids.end() ? 0 : (uint8_t)it->second;
}

int period(const J& turbo) { int k = turbo["keysPerSecond"].i(7); return 1000 / (std::max)(1, (std::min)(k, 100)); }

bool action(const J& m, Action& a) {
    const std::string& type = m["outputType"].str;
    if (type == "disableGroup") { a = mk(FN_OFF); return true; }
    if (type == "hyperShiftGroup") { a = mk(FN_HYPERSHIFT, {1}); return true; }
    if (type == "mouseGroup") {
        const J& g = m["mouseGroup"];
        static const std::map<std::string, int> ms = {{"Click", 1}, {"Menu", 2}, {"ScrollButton", 3}, {"Previous", 4}, {"Next", 5},
            {"ScrollUp", 9}, {"ScrollDown", 10}, {"ScrollLeft", 0x68}, {"ScrollRight", 0x69}, {"RepeatScrollUp", 0x109},
            {"RepeatScrollDown", 0x10A}, {"RepeatScrollLeft", 0x168}, {"RepeatScrollRight", 0x169}};
        const std::string& s = g["mouseAssignment"].str;
        if (s == "DoubleClick") { a = mk(FN_DOUBLECLICK, {1}); return true; }
        if (s == "ScrollModeSwitch") { a = mk(FN_SCROLLMODE, {1}); return true; }
        auto it = ms.find(s);
        if (it == ms.end()) return false;
        uint8_t b = (uint8_t)it->second;
        bool tilt = b == 0x68 || b == 0x69, turbo = g["turboMode"]["isTurbo"].b(false);
        if (turbo || tilt || it->second > 0xFF) {
            int ms1 = turbo && !tilt ? period(g["turboMode"]) : tilt ? 20 : 142;
            a = mk(FN_TURBOMOUSE, {b, (uint8_t)(ms1 >> 8), (uint8_t)ms1});
        } else a = mk(FN_MOUSE, {b});
        return true;
    }
    if (type == "keyboardGroup") {
        const J& g = m["keyboardGroup"];
        int hid = 0;
        if (g["key"].t == J::Obj) hid = g["key"]["HID"].i(0);
        else { auto it = kKeys.find(g["key"].str); if (it != kKeys.end()) hid = it->second; }
        uint8_t mod = 0;
        static const std::map<std::string, int> mods = {{"Left_Ctrl", 1}, {"Left_Shift", 2}, {"Left_Alt", 4}, {"Left_GUI", 8},
            {"Right_Ctrl", 16}, {"Right_Shift", 32}, {"Right_Alt", 64}, {"Right_GUI", 128}};
        for (auto& x : g["modifiers"].arr) { auto it = mods.find(x.str); if (it != mods.end()) mod |= (uint8_t)it->second; }
        if (hid <= 3 || hid > 231) return false;
        if (g["turboMode"]["isTurbo"].b(false)) {
            int p = period(g["turboMode"]);
            a = mk(FN_TURBOKEY, {mod, (uint8_t)hid, (uint8_t)(p >> 8), (uint8_t)p});
        } else a = mk(FN_KEY, {mod, (uint8_t)hid});
        return true;
    }
    if (type == "sensitivityGroup") {
        const J& g = m["sensitivityGroup"];
        const std::string& s = g["sensitivityAssignment"].str;
        if (s == "DPI_Clutch") {
            int x = (std::max)(100, (std::min)(50000, g["x"].i(400))), y = (std::max)(100, (std::min)(50000, g["y"].i(x)));
            a = mk(FN_DPI, {5, (uint8_t)(x >> 8), (uint8_t)x, (uint8_t)(y >> 8), (uint8_t)y});
            return true;
        }
        int v = s == "DPI_Up" ? 1 : s == "DPI_Down" ? 2 : s == "DPI_CycleUp" ? 6 : s == "DPI_CycleDown" ? 7 : 0;
        if (v) a = mk(FN_DPI, {(uint8_t)v});
        return v != 0;
    }
    if (type == "multimediaGroup") {
        static const std::map<std::string, int> mm = {{"MediaEject", 184}, {"MuteVolume", 226}, {"VolumeDown", 234}, {"VolumeUp", 233},
            {"PrevTrack", 182}, {"MediaStop", 183}, {"Play", 205}, {"NextTrack", 181}, {"CycleApps", 671},
            {"DisplayBrightnessUp", 111}, {"DisplayBrightnessDown", 112}, {"SpotlightSearch", 545}};
        auto it = mm.find(m["multimediaGroup"]["multimediaAssignment"].str);
        if (it == mm.end()) return false;
        a = mk(FN_MEDIA, {(uint8_t)(it->second >> 8), (uint8_t)it->second});
        return true;
    }
    if (type == "profileNavigationGroup") { a = mk(FN_PROFILE, {4}); return true; }
    return false;       // macros, program launches: run by Synapse on the PC
}

void lighting(const J& p, Profile& out, std::vector<std::wstring>& notes) {
    static const std::map<int, int> fx = {{0, FX_OFF}, {1, FX_STATIC}, {2, FX_BREATH}, {3, FX_SPECTRUM}, {4, FX_WAVE}, {5, FX_REACTIVE},
        {7, FX_STARLIGHT}, {8, FX_FIRE}, {12, FX_AUDIO}, {13, FX_WHEEL}, {14, FX_BATTERY}, {19, FX_TIDAL}};
    const J& q = p["quickEffects"];
    const J& s = q["selectedEffectSetting"];
    Light& l = out.light;
    auto it = fx.find(q["selectedEffectId"].i(3));
    if (it == fx.end()) { notes.push_back(L"Unknown lighting effect in \"" + out.name + L"\", Spectrum is used"); l.effect = FX_SPECTRUM; }
    else l.effect = (uint8_t)it->second;
    color(s["color1"], l.color);
    l.colors = s["isRandom"].b(false) ? 0 : color(s["color2"], l.color2) ? 2 : 1;
    if (l.effect == FX_AUDIO) l.colors = s["color1"].t == J::Str && s["color1"].str != "#00ff00" ? 1 : 0;
    int dur = s["duration"].i(2), dir = s["direction"].i(l.effect == FX_WAVE ? 2 : 1);
    l.speed = (uint8_t)(4 - (std::max)(1, (std::min)(3, dur)));
    l.reverse = l.effect == FX_WAVE ? dir == 1 : dir == 2;
    bool on = p["brightness"]["isEnabled"].b(true);
    int pct = (std::max)(0, (std::min)(100, p["brightness"]["value"].i(33)));
    l.brightness = on ? (uint8_t)((pct * 255 + 50) / 100) : 0;
    l.exact = l.effect == FX_BREATH || l.effect == FX_SPECTRUM || l.effect == FX_WAVE;      // Synapse draws these on the PC too
    if (l.effect == FX_WAVE) { static const int turn[] = {0, 180, 0, 270, 90, 0, 180}; l.angle = turn[dir >= 0 && dir <= 6 ? dir : 0]; l.reverse = false; }
    l.custom.fill(l.color);
    out.perZone = false;
    for (auto& z : out.zones) z.second = firmwareVersion(l);
    out.dimMoving = p["smartDimming"]["isEnabled"].b(false);
    const J& idle = p["switchOffLighting"];
    out.idleOffMin = idle["isIdleEnabled"].b(false) ? (std::max)(1, idle["idleMinutes"].i(1)) : 0;
}

} // namespace

bool leveldbFind(const std::vector<std::pair<bool, std::string>>& files, const std::string& key, std::string& value) {
    Best best;
    for (auto& f : files) f.first ? scanTable(f.second, key, best) : scanLog(f.second, key, best);
    if (!best.any || !best.live) return false;
    value = std::move(best.value);
    return true;
}

bool convertSynapse(const std::string& json, const Model& m, const Profile& base, SynapseProfiles& out) {
    Parser ps{json.data(), json.data() + json.size()};
    J root = ps.value();
    if (!ps.ok || root["profiles"].t != J::Arr) return false;
    out = {};
    wchar_t pc[MAX_COMPUTERNAME_LENGTH + 1] = L"";
    DWORD n = MAX_COMPUTERNAME_LENGTH + 1;
    GetComputerNameW(pc, &n);
    for (auto& p : root["profiles"].arr) {
        if (p.t != J::Obj || out.profiles.size() >= 20) continue;
        Profile o = factoryProfile(m);
        o.sleepSec = base.sleepSec;
        o.lowPct = base.lowPct;
        o.name = wide(p["name"].str);
        if (pc[0] && o.name.rfind(std::wstring(pc) + L"-", 0) == 0) o.name.erase(0, wcslen(pc) + 1);   // "MYPC-Default"
        if (o.name.find_first_not_of(L' ') == std::wstring::npos) o.name = L"Profile";
        o.name = L"Synapse: " + o.name;
        const J& st = p["dpiStages"];
        if (!st["stages"].arr.empty()) {
            o.dpi.clear();
            int active = st["active"].i(1) - 1, k = 0;
            for (auto& s : st["stages"].arr) {
                if (s["visible"].b(true)) { if (k == active) o.dpiActive = (int)o.dpi.size(); o.dpi.push_back(s["x"].i(800)); }
                k++;
            }
        }
        o.rate = p["pollingRateWireless"].i(p["pollingRate"].i(1000));
        const J& game = p["inGamePollingRate"];
        o.autoRate = game["state"].b(false);
        o.gameRate = game["wireless"].i(o.rate);
        const J& sw = p["scrollWheel"];
        o.accel = sw["accelerationEnabled"].b(o.accel != 0);
        o.smartReel = sw["smartReelEnabled"].b(o.smartReel != 0);
        o.scrollFree = sw["scrollMode"].t == J::Str && sw["scrollMode"].str != "Tactile";
        for (auto& l : p["indicatorLedConfiguration"].arr) { int i = l["index"].i(-1); if (i >= 0 && i < 3) o.leds[(size_t)i] = (uint8_t)l["ledStatus"].i(1); }
        if (!m.zones.empty()) lighting(p, o, out.notes);
        for (auto& x : p["mappings"].arr) {
            uint8_t id = buttonId(x["inputID"].str);
            size_t layer = x["isHyperShift"].b(false) ? 1 : 0;
            Action a;
            const ButtonDef* bd = nullptr;
            for (auto& b : m.buttons) if (b.id == id) bd = &b;
            if (!bd) continue;
            if (action(x, a)) o.buttons[layer][id] = a;
            else out.notes.push_back(std::wstring(bd->name) + L": \"" + wide(x["outputType"].str) + L"\" is not supported");
            if (a.fn == FN_HYPERSHIFT) o.buttons[1][id] = a;
        }
        sanitize(m, o);
        if (p["guid"].str == root["activeProfile"].str) out.active = (int)out.profiles.size();
        out.profiles.push_back(std::move(o));
    }
    return !out.profiles.empty();
}

std::wstring synapseDatabase() {
    wchar_t b[MAX_PATH];
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", b, MAX_PATH);
    if (!n || n >= MAX_PATH) return {};
    std::wstring d = std::wstring(b) + L"\\Razer\\RazerAppEngine\\User Data\\Default\\Local Storage\\leveldb";
    return GetFileAttributesW(d.c_str()) == INVALID_FILE_ATTRIBUTES ? L"" : d;
}

bool importSynapse(const std::wstring& folder, const Model& m, const Profile& base, SynapseProfiles& out) {
    if (folder.empty()) return false;
    std::vector<std::pair<bool, std::string>> files;
    WIN32_FIND_DATAW fd;
    HANDLE f = FindFirstFileW((folder + L"\\*").c_str(), &fd);
    if (f == INVALID_HANDLE_VALUE) return false;
    do {
        std::wstring name = fd.cFileName;
        bool ldb = name.size() > 4 && !_wcsicmp(name.c_str() + name.size() - 4, L".ldb");
        bool log = name.size() > 4 && !_wcsicmp(name.c_str() + name.size() - 4, L".log");
        if ((!ldb && !log) || fd.nFileSizeHigh || fd.nFileSizeLow > (64u << 20)) continue;
        HANDLE h = CreateFileW((folder + L"\\" + name).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (h == INVALID_HANDLE_VALUE) continue;
        std::string s(fd.nFileSizeLow, 0);
        DWORD got = 0;
        if (ReadFile(h, &s[0], (DWORD)s.size(), &got, nullptr)) { s.resize(got); files.emplace_back(ldb, std::move(s)); }
        CloseHandle(h);
    } while (FindNextFileW(f, &fd));
    FindClose(f);

    // Chromium key: '_' origin NUL encoding text. Encoding byte 1 = Latin-1, 0 = UTF-16.
    std::string key = std::string("_https://apps.razer.com") + '\0' + '\1' + "synapse_" + std::to_string(m.pidWired), v;
    if (!leveldbFind(files, key, v) || v.size() < 2) return false;
    std::string json;
    if (v[0] == 1) for (size_t i = 1; i < v.size(); i++) Parser::put(json, (uint8_t)v[i]);
    else for (size_t i = 1; i + 1 < v.size(); i += 2) {
        unsigned c = (uint8_t)v[i] | (unsigned)(uint8_t)v[i + 1] << 8;
        if (c >= 0xD800 && c < 0xDC00 && i + 3 < v.size()) { unsigned d = (uint8_t)v[i + 2] | (unsigned)(uint8_t)v[i + 3] << 8; c = 0x10000 + ((c - 0xD800) << 10) + (d & 0x3FF); i += 2; }
        Parser::put(json, c);
    }
    return convertSynapse(json, m, base, out);
}

} // namespace rz
