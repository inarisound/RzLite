#include "api.h"
#include <algorithm>
#include <cmath>

namespace rz {

static const std::vector<std::pair<const char*, int>>& effects();
std::string effectName(int id) { for (auto& e : effects()) if (e.second == id) return e.first; return id == FX_CUSTOM ? "paint" : "unknown"; }

namespace {

struct Fail { std::string why; };
[[noreturn]] void fail(const std::string& s) { throw Fail{s}; }

std::string low(std::string s) { for (char& c : s) c = (char)tolower((unsigned char)c); return s; }
std::string squash(const std::string& s) { std::string o; for (char c : low(s)) if (isalnum((unsigned char)c) || (unsigned char)c > 127) o += c; return o; }

} // namespace
static const std::vector<std::pair<const char*, int>>& effects() {
    static const std::vector<std::pair<const char*, int>> e = {{"off", FX_OFF}, {"static", FX_STATIC}, {"breathing", FX_BREATH}, {"spectrum", FX_SPECTRUM},
        {"wave", FX_WAVE}, {"reactive", FX_REACTIVE}, {"starlight", FX_STARLIGHT}, {"fireplace", FX_FIREPLACE}, {"fire", FX_FIRE}, {"audio_meter", FX_AUDIO},
        {"color_wheel", FX_WHEEL}, {"tidal", FX_TIDAL}, {"battery_level", FX_BATTERY}};
    return e;
}
namespace {

std::string hex(uint32_t c) { char b[10]; snprintf(b, sizeof b, "#%06X", c); return b; }
uint32_t parseColor(const J& j) {
    static const std::map<std::string, uint32_t> names = {{"red", 0xFF0000}, {"orange", 0xFF6A00}, {"yellow", 0xFFC800}, {"green", 0x00FF00}, {"cyan", 0x00FFFF},
        {"blue", 0x0040FF}, {"purple", 0x7A00FF}, {"pink", 0xFF00A0}, {"white", 0xFFFFFF}, {"black", 0}};
    auto it = names.find(low(j.str));
    if (it != names.end()) return it->second;
    std::string s = j.str;
    if (!s.empty() && s[0] == '#') s.erase(0, 1);
    if (j.t != J::Str || s.size() != 6 || s.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos) fail("Colors are written as \"#RRGGBB\", got " + dump(j));
    return (uint32_t)strtoul(s.c_str(), nullptr, 16);
}

// "basilisk", "viper" or part of the name. Without it: the only configured mouse, or an error naming the choices.
size_t pickMouse(const J& a, const Config& c, bool needLights = false) {
    std::vector<size_t> ok;
    std::string want = squash(a["mouse"].str), all;
    for (size_t i = 0; i < models().size(); i++) {
        auto& m = models()[i];
        auto it = c.devices.find(m.key);
        if (it == c.devices.end() || !it->second.imported || it->second.profiles.empty()) continue;
        all += (all.empty() ? "" : ", ") + toUtf8(m.name);
        if (needLights && want.empty() && m.zones.empty()) continue;
        if (want.empty() || squash(toUtf8(m.name)).find(want) != std::string::npos) ok.push_back(i);
    }
    if (all.empty()) fail("No mouse has been set up yet. Connect one and wake it up by moving it.");
    if (ok.size() != 1) fail((want.empty() ? "Several mice are set up, pass \"mouse\": " : "Unknown mouse. Choose one of: ") + all);
    if (needLights && models()[ok[0]].zones.empty()) fail(toUtf8(models()[ok[0]].name) + " has no lights.");
    return ok[0];
}

std::string lightJson(const Light& l) {
    std::string o = "{\"effect\":" + quote(effectName(l.effect)) + ",\"brightness\":" + std::to_string((int)std::lround(l.brightness / 2.55));
    if (!l.stops.empty()) {
        o += ",\"gradient\":[";
        for (size_t i = 0; i < l.stops.size(); i++) o += (i ? "," : "") + std::string("{\"at\":") + std::to_string(l.stops[i].at) + ",\"color\":" + quote(hex(l.stops[i].color)) + "}";
        o += "]";
    } else if (l.effect == FX_STATIC || l.effect == FX_REACTIVE || ((l.effect == FX_BREATH || l.effect == FX_STARLIGHT || l.effect == FX_TIDAL || l.effect == FX_AUDIO) && l.colors))
        o += ",\"colors\":[" + quote(hex(l.color)) + (l.colors == 2 && l.effect != FX_STATIC && l.effect != FX_REACTIVE ? "," + quote(hex(l.color2)) : "") + "]";
    if (l.tempo != 100) o += ",\"speed\":" + std::to_string(l.tempo);
    if (l.amount != 50) o += ",\"amount\":" + std::to_string(l.amount * 2);
    if (l.angle) o += ",\"direction\":" + std::to_string(l.angle);
    auto sec = [&](const char* k, int v) { o += std::string(",\"") + k + "\":" + std::to_string(v / 10) + (v % 10 ? "." + std::to_string(v % 10) : ""); };
    if (l.fadeOut != Light{}.fadeOut) sec("fade_out_seconds", l.fadeOut);
    if (l.glowUp != Light{}.glowUp) sec("glow_up_seconds", l.glowUp);
    return o + "}";
}

void applyLight(const J& a, Light& l) {
    if (a["effect"].t != J::Null) {
        int id = -1;
        for (auto& e : effects()) if (squash(e.first) == squash(a["effect"].str)) id = e.second;
        if (id < 0) { std::string n; for (auto& e : effects()) n += std::string(n.empty() ? "" : ", ") + e.first; fail("Unknown effect. Choose one of: " + n); }
        {   // naming an effect starts from its normal look, also when a customized version of it is on
            Light f; f.brightness = l.brightness; f.color = l.color; f.color2 = l.color2; f.custom = l.custom; f.effect = (uint8_t)id; f.fadeOut = l.fadeOut; f.glowUp = l.glowUp; if (id == FX_AUDIO) f.colors = 0; l = f; }
    }
    const J& cs = a["colors"];
    const J& gr = a["gradient"];
    if (cs.t == J::Arr) {
        l.stops.clear();
        if (cs.arr.size() > 2) fail("\"colors\" takes one or two colors; use \"gradient\" for more.");
        l.colors = (uint8_t)cs.arr.size();
        if (cs.arr.size() > 0) l.color = parseColor(cs.arr[0]);
        if (cs.arr.size() > 1) l.color2 = parseColor(cs.arr[1]);
    }
    if (gr.t == J::Arr) {
        if (l.effect <= FX_STATIC || l.effect == FX_REACTIVE) fail("This effect takes no gradient; use \"colors\".");
        if (gr.arr.size() < 2 || gr.arr.size() > 10) fail("A gradient needs 2 to 10 colors.");
        l.stops.clear();
        for (size_t i = 0; i < gr.arr.size(); i++) {
            const J& s = gr.arr[i];
            bool plain = s.t == J::Str;
            int at = plain ? (int)(i * 100 / (gr.arr.size() - 1)) : s["at"].i(-1);
            if (at < 0 || at > 100) fail("Gradient positions \"at\" go from 0 to 100.");
            l.stops.push_back({(uint8_t)at, parseColor(plain ? s : s["color"])});
        }
    }
    auto num = [&](const char* k, int lo, int hi, int cur) {
        if (a[k].t == J::Null) return cur;
        int v = a[k].i(lo - 1);
        if (a[k].t != J::Num || v < lo || v > hi) fail(std::string("\"") + k + "\" must be a number from " + std::to_string(lo) + " to " + std::to_string(hi) + ".");
        return v;
    };
    l.brightness = (uint8_t)std::lround(num("brightness", 0, 100, (int)std::lround(l.brightness / 2.55)) * 2.55);
    l.tempo = num("speed", 25, 400, l.tempo);
    l.amount = (std::max)(1, num("amount", 2, 200, l.amount * 2) / 2);
    l.angle = num("direction", 0, 359, l.angle);
    auto seconds = [&](const char* k, int hi, int cur) {
        if (a[k].t == J::Null) return cur;
        if (a[k].t != J::Num || !(a[k].num >= 0 && a[k].num <= hi)) fail(std::string("\"") + k + "\" must be a number from 0 to " + std::to_string(hi) + ".");
        return (int)std::lround(a[k].num * 10);
    };
    l.fadeOut = seconds("fade_out_seconds", 60, l.fadeOut);
    l.glowUp = seconds("glow_up_seconds", 10, l.glowUp);
}

const std::vector<std::pair<const char*, Action>>& namedActions() {
    static const std::vector<std::pair<const char*, Action>> v = {
        {"left_click", mk(FN_MOUSE, {1})}, {"right_click", mk(FN_MOUSE, {2})}, {"middle_click", mk(FN_MOUSE, {3})}, {"double_click", mk(FN_DOUBLECLICK, {1})},
        {"back", mk(FN_MOUSE, {4})}, {"forward", mk(FN_MOUSE, {5})}, {"scroll_up", mk(FN_MOUSE, {9})}, {"scroll_down", mk(FN_MOUSE, {10})},
        {"scroll_left", mk(FN_TURBOMOUSE, {0x68, 0, 20})}, {"scroll_right", mk(FN_TURBOMOUSE, {0x69, 0, 20})},
        {"volume_up", mk(FN_MEDIA, {0, 233})}, {"volume_down", mk(FN_MEDIA, {0, 234})}, {"mute", mk(FN_MEDIA, {0, 226})}, {"play_pause", mk(FN_MEDIA, {0, 205})},
        {"next_track", mk(FN_MEDIA, {0, 181})}, {"previous_track", mk(FN_MEDIA, {0, 182})}, {"dpi_next", mk(FN_DPI, {6})}, {"dpi_previous", mk(FN_DPI, {7})},
        {"hypershift", mk(FN_HYPERSHIFT, {1})}, {"wheel_mode", mk(FN_SCROLLMODE, {1})}, {"disabled", mk(FN_OFF)}};
    return v;
}

Action parseAction(const std::string& text, const ButtonDef& b) {
    std::string s = low(text);
    if (s == "factory") return b.def;
    for (auto& n : namedActions()) if (squash(n.first) == squash(s)) return n.second;
    if (s.rfind("dpi_hold:", 0) == 0) {
        int v = atoi(s.c_str() + 9);
        if (v < 100 || v > 50000) fail("dpi_hold needs a value from 100 to 50000, for example \"dpi_hold:400\".");
        return mk(FN_DPI, {5, (uint8_t)(v >> 8), (uint8_t)v, (uint8_t)(v >> 8), (uint8_t)v});
    }
    if (s.rfind("key:", 0) == 0) {
        uint8_t mod = 0, key = 0;
        std::string rest = s.substr(4), part;
        size_t i = 0;
        while (i <= rest.size()) {
            size_t p = rest.find('+', i == rest.size() ? i : i + 1);
            if (p == std::string::npos) p = rest.size();
            part = squash(rest.substr(i, p - i));
            if (part.empty()) { part = rest.substr(i, p - i); while (!part.empty() && part.back() == ' ') part.pop_back(); while (!part.empty() && part[0] == ' ') part.erase(0, 1); }
            i = p + 1;
            if (part == "ctrl" || part == "control") mod |= 1; else if (part == "shift") mod |= 2; else if (part == "alt") mod |= 4; else if (part == "win" || part == "windows") mod |= 8;
            else {
                uint8_t f = 0;
                for (int h = 4; h <= 0x73 && !f; h++) { std::string n = toUtf8(keyName((uint8_t)h)); if (low(n) == part || (!squash(n).empty() && squash(n) == part)) f = (uint8_t)h; }
                if (!f || key) fail("Unknown key \"" + part + "\". Examples: \"key:F5\", \"key:Ctrl+C\", \"key:Win+Shift+S\".");
                key = f;
            }
        }
        if (!key && !mod) fail("No key given. Example: \"key:Ctrl+C\".");
        if (!key) for (int k = 0; k < 4; k++) if (mod == 1 << k) return mk(FN_KEY, {0, (uint8_t)(0xE0 + k)});
        return mk(FN_KEY, {mod, key});
    }
    std::string n;
    for (auto& a : namedActions()) n += std::string(a.first) + ", ";
    fail("Unknown action. Use " + n + "factory, \"key:Ctrl+C\" or \"dpi_hold:400\".");
}

std::string schemaMouse() { return "\"mouse\":{\"type\":\"string\",\"description\":\"basilisk or viper. Needed when both are set up.\"}"; }
std::string lightProps() {
    std::string e;
    for (auto& x : effects()) e += (e.empty() ? "" : ",") + quote(x.first);
    return "\"effect\":{\"type\":\"string\",\"enum\":[" + e + "]},"
        "\"colors\":{\"type\":\"array\",\"maxItems\":2,\"items\":{\"type\":\"string\"},\"description\":\"One or two colors as #RRGGBB, for static, breathing, reactive, starlight, tidal and audio_meter. An empty array means random colors.\"},"
        "\"gradient\":{\"type\":\"array\",\"minItems\":2,\"maxItems\":10,\"description\":\"Own color gradient, for every effect except off, static and reactive. Fire and fireplace: first color is the hottest. Colors as strings are spread evenly.\","
        "\"items\":{\"anyOf\":[{\"type\":\"string\"},{\"type\":\"object\",\"properties\":{\"at\":{\"type\":\"integer\",\"minimum\":0,\"maximum\":100},\"color\":{\"type\":\"string\"}},\"required\":[\"at\",\"color\"]}]}},"
        "\"brightness\":{\"type\":\"integer\",\"minimum\":0,\"maximum\":100},"
        "\"fade_out_seconds\":{\"type\":\"number\",\"minimum\":0,\"maximum\":60,\"description\":\"How slowly the lights go dark when the mouse rests (see set_power), default 30\"},"
        "\"glow_up_seconds\":{\"type\":\"number\",\"minimum\":0,\"maximum\":10,\"description\":\"How slowly they come back on waking up or being touched, default 3\"},"
        "\"speed\":{\"type\":\"integer\",\"minimum\":25,\"maximum\":400,\"description\":\"Percent of normal speed\"},"
        "\"amount\":{\"type\":\"integer\",\"minimum\":2,\"maximum\":200,\"description\":\"Percent of normal: flame height, liveliness of the fireplace, number of stars or audio sensitivity\"},"
        "\"direction\":{\"type\":\"integer\",\"minimum\":0,\"maximum\":359,\"description\":\"Turns wave and tidal by this many degrees\"}";
}

ApiResult run(ApiHost& host, const std::string& name, const J& a) {
    Config c = host.config();
    auto known = [&](std::initializer_list<const char*> keys) {     // a typo must not look like success
        for (auto& kv : a.obj) if (std::none_of(keys.begin(), keys.end(), [&](const char* k) { return kv.first == k; })) fail("Unknown argument \"" + kv.first + "\".");
    };
    auto done = [](const std::string& s) { return ApiResult{"{\"ok\":true" + (s.empty() ? "" : "," + s) + "}"}; };
    auto later = [&](size_t i) { auto s = host.status(); return std::string("\"applied\":") + (i < s.size() && s[i].online ? "\"now\"" : "\"when the mouse wakes up\""); };
    auto editProfile = [&](size_t i, const std::function<void(Profile&)>& fn, bool live = false) {
        std::string key = models()[i].key;
        host.edit([&](Config& q) {
            auto& d = q.devices[key];
            if (d.profiles.empty()) return;
            fn(d.cur());
            sanitize(models()[i], d.cur());
        }, live ? (int)i : -1);
    };

    if (name == "get_status") {
        known({});
        auto st = host.status();
        std::string o;
        for (size_t i = 0; i < models().size() && i < st.size(); i++) {
            auto it = c.devices.find(models()[i].key);
            bool set = it != c.devices.end() && it->second.imported && !it->second.profiles.empty();
            o += (o.empty() ? "" : ",") + std::string("{\"mouse\":") + quote(models()[i].name) + ",\"connected\":" + (st[i].present ? "true" : "false") + ",\"awake\":" + (st[i].online ? "true" : "false");
            if (st[i].battery >= 0) o += ",\"battery_percent\":" + std::to_string(st[i].battery) + ",\"charging\":" + (st[i].charging ? "true" : "false") + (st[i].online && !st[i].remembered ? "" : ",\"battery_is_last_known\":true");
            if (st[i].online && st[i].dpi) o += ",\"dpi\":" + std::to_string(st[i].dpi);
            if (st[i].online && st[i].rate) o += ",\"polling_rate_hz\":" + std::to_string(st[i].rate);
            if (set) {
                auto& d = it->second;
                const Profile& p = d.cur();
                o += ",\"profile\":" + quote(p.name) + ",\"profiles\":[";
                for (size_t k = 0; k < d.profiles.size(); k++) o += (k ? "," : "") + quote(d.profiles[k].name);
                o += "],\"dpi_stages\":[";
                for (size_t k = 0; k < p.dpi.size(); k++) o += (k ? "," : "") + std::to_string(p.dpi[k]);
                o += "],\"automatic_polling\":" + std::string(p.autoRate ? "true" : "false") + ",\"sleep_minutes\":" + std::to_string(p.sleepSec / 60);
                if (!models()[i].zones.empty()) {
                    if (p.perZone) { o += ",\"lighting_per_zone\":{"; bool f = true; for (auto& z : models()[i].zones) { o += (f ? "" : ",") + quote(z.name) + ":" + lightJson(p.zones.at(z.id)); f = false; } o += "}"; }
                    else o += ",\"lighting\":" + lightJson(p.light) + (p.preset.empty() ? "" : ",\"preset\":" + quote(p.preset));
                }
            }
            o += "}";
        }
        return {"{\"mice\":[" + o + "]}"};
    }
    if (name == "set_profile") {
        known({"mouse", "profile"});
        size_t i = pickMouse(a, c);
        auto& d = c.devices[models()[i].key];
        std::string all;
        for (size_t k = 0; k < d.profiles.size(); k++) {
            all += (k ? ", " : "") + toUtf8(d.profiles[k].name);
            if (low(toUtf8(d.profiles[k].name)) != low(a["profile"].str)) continue;
            host.edit([&](Config& q) { q.devices[models()[i].key].active = (int)k; }, -1);
            return done(later(i));
        }
        fail("No such profile. Available: " + all);
    }
    if (name == "list_lighting") {
        known({});
        std::string e, p;
        for (auto& x : effects()) e += (e.empty() ? "" : ",") + quote(x.first);
        for (auto& x : c.presets) p += (p.empty() ? "" : ",") + std::string("{\"name\":") + quote(x.name) + ",\"lighting\":" + lightJson(x.light) + "}";
        return {"{\"effects\":[" + e + "],\"presets\":[" + p + "]}"};
    }
    auto findPreset = [&](const std::string& n) { for (size_t k = 0; k < c.presets.size(); k++) if (low(toUtf8(c.presets[k].name)) == low(n)) return (int)k; return -1; };
    if (name == "set_lighting") {
        known({"mouse", "preset", "effect", "colors", "gradient", "brightness", "speed", "amount", "direction", "fade_out_seconds", "glow_up_seconds"});
        if (a.obj.empty() || (a.obj.size() == 1 && a["mouse"].t != J::Null)) fail("Say what to change: a preset, an effect or any of its options.");
        size_t i = pickMouse(a, c, true);
        const Profile& p = c.devices[models()[i].key].cur();
        Light l = p.light;
        std::wstring preset;
        if (a["preset"].t != J::Null) {
            int k = findPreset(a["preset"].str);
            if (k < 0) fail("No such preset. list_lighting shows them.");
            l = c.presets[(size_t)k].light;
            preset = c.presets[(size_t)k].name;
        } else preset = a["effect"].t == J::Null ? p.preset : L"";
        applyLight(a, l);
        editProfile(i, [&](Profile& q) { q.light = l; q.perZone = false; q.preset = preset; });
        return done("\"lighting\":" + lightJson(l) + "," + later(i));
    }
    if (name == "save_preset") {
        known({"name", "overwrite", "effect", "colors", "gradient", "brightness", "speed", "amount", "direction", "fade_out_seconds", "glow_up_seconds"});
        std::wstring n = fromUtf8(a["name"].str);
        if (n.empty() || n.size() > 40) fail("A preset needs a name of 1 to 40 characters.");
        if (a["effect"].t == J::Null) fail("A preset needs an \"effect\".");
        Light l;
        l.effect = 255;
        l.brightness = 128;
        applyLight(a, l);
        int k = findPreset(a["name"].str);
        if (k >= 0 && !a["overwrite"].b(false)) fail("A preset with this name exists. Pass \"overwrite\": true to replace it.");
        if (k < 0 && c.presets.size() >= 200) fail("There are already 200 presets.");
        host.edit([&](Config& q) {
            for (auto& x : q.presets) if (low(toUtf8(x.name)) == low(a["name"].str)) { x.light = l; return; }
            q.presets.push_back({n, l});
        }, -1);
        return done("\"preset\":" + quote(n) + ",\"lighting\":" + lightJson(l));
    }
    if (name == "delete_preset") {
        known({"name"});
        if (findPreset(a["name"].str) < 0) fail("No such preset.");
        host.edit([&](Config& q) { q.presets.erase(std::remove_if(q.presets.begin(), q.presets.end(), [&](const Preset& x) { return low(toUtf8(x.name)) == low(a["name"].str); }), q.presets.end()); }, -1);
        return done("");
    }
    if (name == "set_dpi") {
        known({"mouse", "dpi", "stages"});
        size_t i = pickMouse(a, c);
        const Model& m = models()[i];
        std::vector<int> st = c.devices[m.key].cur().dpi;
        auto check = [&](int v) { if (v < 100 || v > m.maxDpi) fail("DPI goes from 100 to " + std::to_string(m.maxDpi) + " on this mouse."); return (v + 25) / 50 * 50; };
        if (a["stages"].t == J::Arr) {
            if (a["stages"].arr.empty() || a["stages"].arr.size() > 5) fail("1 to 5 stages are possible.");
            st.clear();
            for (auto& x : a["stages"].arr) st.push_back(check(x.i(0)));
        }
        int act = (std::min)(c.devices[m.key].cur().dpiActive, (int)st.size() - 1);
        if (a["dpi"].t != J::Null) {
            int v = check(a["dpi"].i(0));
            auto it = std::find(st.begin(), st.end(), v);
            if (it != st.end()) act = (int)(it - st.begin()); else st[(size_t)act] = v;     // not a stage yet: change the one in use
        } else if (a["stages"].t != J::Arr) fail("Pass \"dpi\" or \"stages\".");
        editProfile(i, [&](Profile& p) { p.dpi = st; p.dpiActive = act; }, true);
        return done("\"dpi\":" + std::to_string(st[(size_t)act]) + "," + later(i));
    }
    if (name == "set_polling_rate") {
        known({"mouse", "hz", "game_hz"});
        size_t i = pickMouse(a, c);
        const Model& m = models()[i];
        std::string all;
        for (int r : m.rates) all += (all.empty() ? "" : ", ") + std::to_string(r);
        auto check = [&](const char* k) { int v = a[k].i(0); if (std::find(m.rates.begin(), m.rates.end(), v) == m.rates.end()) fail(std::string("\"") + k + "\" must be one of " + all + "."); return v; };
        int hz = check("hz"), game = a["game_hz"].t == J::Null ? 0 : check("game_hz");
        editProfile(i, [&](Profile& p) { p.rate = hz; p.autoRate = game != 0; if (game) p.gameRate = game; });
        return done("\"automatic\":" + std::string(game ? "true" : "false") + "," + later(i));
    }
    if (name == "get_buttons") {
        known({"mouse"});
        size_t i = pickMouse(a, c);
        const Profile& p = c.devices[models()[i].key].cur();
        std::string o;
        for (auto& b : models()[i].buttons) o += (o.empty() ? "" : ",") + std::string("{\"button\":") + quote(b.name) + ",\"function\":" + quote(describe(p.buttons[0].at(b.id))) + ",\"with_hypershift\":" + quote(describe(p.buttons[1].at(b.id))) + "}";
        return {"{\"profile\":" + quote(p.name) + ",\"buttons\":[" + o + "]}"};
    }
    if (name == "set_button") {
        known({"mouse", "button", "action", "hypershift_layer"});
        size_t i = pickMouse(a, c);
        const ButtonDef* b = nullptr;
        std::string all;
        for (auto& x : models()[i].buttons) { all += (all.empty() ? "" : ", ") + toUtf8(x.name); if (squash(toUtf8(x.name)) == squash(a["button"].str)) b = &x; }
        if (!b) fail("Unknown button. Choose one of: " + all);
        Action act = parseAction(a["action"].str, *b);
        bool layer = a["hypershift_layer"].b(false);
        Profile test = c.devices[models()[i].key].cur();
        auto put = [&](Profile& p) {
            bool both = act.fn == FN_HYPERSHIFT || p.buttons[0][b->id].fn == FN_HYPERSHIFT;
            p.buttons[layer][b->id] = act;
            if (both) p.buttons[0][b->id] = p.buttons[1][b->id] = act;
        };
        put(test);
        if (!hasLeftClick(test)) fail("Refused: one button has to stay left_click, otherwise the mouse cannot be used. Assign left_click to another button first.");
        editProfile(i, put);
        return done("\"function\":" + quote(describe(act)) + "," + later(i));
    }
    if (name == "set_power") {
        known({"mouse", "sleep_minutes", "lights_off_idle_minutes", "dim_while_moving"});
        const J& dm = a["dim_while_moving"];
        size_t i = pickMouse(a, c);
        const J& s = a["sleep_minutes"];
        const J& l = a["lights_off_idle_minutes"];
        if (s.t == J::Null && l.t == J::Null && dm.t == J::Null) fail("Pass \"sleep_minutes\", \"lights_off_idle_minutes\" or \"dim_while_moving\".");
        if (dm.t != J::Null && dm.t != J::Bool) fail("\"dim_while_moving\" is true or false.");
        if (s.t != J::Null && (s.i(0) < 1 || s.i(0) > 15)) fail("\"sleep_minutes\" goes from 1 to 15.");
        if (l.t != J::Null && (l.i(-1) < 0 || l.i(-1) > 60)) fail("\"lights_off_idle_minutes\" goes from 0 (never) to 60.");
        editProfile(i, [&](Profile& p) { if (s.t != J::Null) p.sleepSec = s.i(5) * 60; if (l.t != J::Null) p.idleOffMin = l.i(0); if (dm.t != J::Null) p.dimMoving = dm.b(false); });
        return done(later(i));
    }
    if (name == "get_battery_history") {
        known({"mouse", "days"});
        size_t i = pickMouse(a, c);
        int days = a["days"].t == J::Null ? 30 : a["days"].i(0);
        if (days < 1 || days > 365) fail("\"days\" goes from 1 to 365.");
        auto all = host.battery ? host.battery(days) : std::vector<BatterySample>{};
        std::string o, r;
        char b[200];
        for (auto& u : summarizeBattery(all, models()[i].key)) {
            snprintf(b, sizeof b, ",\"awake_hours\":%.1f,\"lights_off_hours\":%.1f,\"asleep_hours\":%.1f,\"percent_used\":%.1f", u.awakeHours, u.darkHours, u.restHours, (std::max)(0., u.used));
            o += (o.empty() ? "" : ",") + std::string("{\"profile\":") + quote(u.profile) + b;
            if (u.reliable()) { snprintf(b, sizeof b, ",\"percent_per_awake_hour\":%.2f,\"awake_hours_per_charge\":%.0f", u.perHour(), 100 / u.perHour()); o += b; }
            else o += ",\"note\":\"too little data yet\"";
            const auto& d = c.devices[models()[i].key];
            for (auto& p : d.profiles) if (toUtf8(p.name) == u.profile) {
                o += ",\"settings\":{\"lighting\":" + lightJson(p.light) + ",\"polling_hz\":" + std::to_string(p.rate) + ",\"game_polling_hz\":" + (p.autoRate ? std::to_string(p.gameRate) : "null") +
                     ",\"sleep_minutes\":" + std::to_string(p.sleepSec / 60) + ",\"lights_off_idle_minutes\":" + std::to_string(p.idleOffMin) + ",\"dim_while_moving\":" + (p.dimMoving ? "true" : "false") + "}";
                break;
            }
            o += "}";
        }
        std::vector<const BatterySample*> mine;
        for (auto& x : all) if (x.mouse == models()[i].key) mine.push_back(&x);
        for (size_t k = mine.size() > 40 ? mine.size() - 40 : 0; k < mine.size(); k++) {
            snprintf(b, sizeof b, "{\"time\":%lld,\"percent\":%.1f,\"charging\":%s,\"awake\":%s,\"lights_off\":%s,\"polling_hz\":%d}", (long long)mine[k]->time, mine[k]->percent, mine[k]->charging ? "true" : "false", mine[k]->awake ? "true" : "false", mine[k]->lightsOff ? "true" : "false", mine[k]->rate);
            r += (r.empty() ? "" : ",") + std::string(b);
        }
        return {"{\"mouse\":" + quote(models()[i].name) + ",\"by_profile\":[" + o + "],\"recent\":[" + r + "]}"};
    }
    fail("Unknown tool \"" + name + "\".");
}

} // namespace

std::string toolList() {
    std::string o;
    auto add = [&](const char* name, const char* title, const std::string& desc, const std::string& props, const char* req, bool readOnly, bool destructive = false) {
        o += (o.empty() ? "" : ",") + std::string("{\"name\":") + quote(name) + ",\"title\":" + quote(title) + ",\"description\":" + quote(desc) +
             ",\"inputSchema\":{\"type\":\"object\",\"properties\":{" + props + "},\"required\":[" + req + "],\"additionalProperties\":false},\"annotations\":{\"readOnlyHint\":" +
             (readOnly ? "true" : "false") + ",\"destructiveHint\":" + (destructive ? "true" : "false") + ",\"idempotentHint\":true,\"openWorldHint\":false}}";
    };
    std::string acts;
    for (auto& a : namedActions()) acts += std::string(a.first) + ", ";
    add("get_status", "Mouse status", "Battery, connection, DPI, polling rate, profiles and current lighting of the user's Razer mice.", "", "", true);
    add("set_profile", "Switch profile", "Activates one of the profiles listed by get_status.", schemaMouse() + ",\"profile\":{\"type\":\"string\"}", "\"profile\"", false);
    add("list_lighting", "List effects and presets", "Available lighting effects and the user's saved presets.", "", "", true);
    add("set_lighting", "Set lighting", "Changes the lighting. Pass a saved preset, or an effect with options, or only the options to change on the current effect.",
        schemaMouse() + ",\"preset\":{\"type\":\"string\"}," + lightProps(), "", false);
    add("save_preset", "Save lighting preset", "Creates a lighting preset in the user's collection without activating it. Use set_lighting with \"preset\" to show it.",
        "\"name\":{\"type\":\"string\"},\"overwrite\":{\"type\":\"boolean\"}," + lightProps(), "\"name\",\"effect\"", false);
    add("delete_preset", "Delete lighting preset", "Permanently deletes a preset. Ask the user first.", "\"name\":{\"type\":\"string\"}", "\"name\"", false, true);
    add("set_dpi", "Set sensitivity", "Sets the DPI in use, or replaces the list of up to five stages the DPI button cycles through.",
        schemaMouse() + ",\"dpi\":{\"type\":\"integer\"},\"stages\":{\"type\":\"array\",\"minItems\":1,\"maxItems\":5,\"items\":{\"type\":\"integer\"}}", "", false);
    add("set_polling_rate", "Set polling rate", "Reports per second. With game_hz the rate changes automatically while a game is in front, which saves battery otherwise. Basilisk: 125, 500, 1000. Viper: also 2000, 4000, 8000.",
        schemaMouse() + ",\"hz\":{\"type\":\"integer\"},\"game_hz\":{\"type\":\"integer\"}", "\"hz\"", false);
    add("get_buttons", "List buttons", "What every mouse button does.", schemaMouse(), "", true);
    add("set_button", "Assign button", "Assigns a function to a button. Actions: " + acts + "factory, a key such as \"key:F5\" or \"key:Ctrl+Shift+T\", or \"dpi_hold:400\".",
        schemaMouse() + ",\"button\":{\"type\":\"string\",\"description\":\"Name as shown by get_buttons\"},\"action\":{\"type\":\"string\"},\"hypershift_layer\":{\"type\":\"boolean\"}", "\"button\",\"action\"", false);
    add("set_power", "Power saving", "Sleep timer (1 to 15 minutes) and lights-off time when idle (0 = never).",
        schemaMouse() + ",\"sleep_minutes\":{\"type\":\"integer\"},\"lights_off_idle_minutes\":{\"type\":\"integer\"},\"dim_while_moving\":{\"type\":\"boolean\"}", "", false);
    add("get_battery_history", "Battery history", "How fast the battery really drained with each profile, together with that profile's settings, plus the latest readings. Use it to compare settings before suggesting changes.",
        schemaMouse() + ",\"days\":{\"type\":\"integer\",\"minimum\":1,\"maximum\":365}", "", true);
    return "[" + o + "]";
}

ApiResult callTool(ApiHost& host, const std::string& name, const J& args) {
    try {
        return run(host, name, args);
    } catch (const Fail& f) {
        return {f.why, true};
    }
}

} // namespace rz
