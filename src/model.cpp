#include "model.h"
#include <windows.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <sstream>

namespace rz {

Action mk(uint8_t fn, std::initializer_list<uint8_t> data) {
    Action a;
    a.fn = fn;
    for (uint8_t b : data) if (a.len < 5) a.d[a.len++] = b;
    return a;
}

uint8_t dataLen(uint8_t fn, uint8_t first, uint8_t reported) {
    switch (fn) {
    case FN_OFF: return 0;
    case FN_MOUSE: case FN_POWER: case FN_DOUBLECLICK: case FN_HYPERSHIFT: case FN_SCROLLMODE: return 1;
    case FN_KEY: case FN_MEDIA: return 2;
    case FN_DPI: return first == 5 ? 5 : 1;
    case FN_TURBOKEY: return 4;
    case FN_TURBOMOUSE: return 3;
    }
    return (std::min)(reported, (uint8_t)5);
}

// ---- Models -----------------------------------------------------------------
const std::vector<Model>& models() {
    static const std::vector<Model> list = {
        {"basilisk-v3-pro-35k", L"Basilisk V3 Pro 35K", 0x00CC, 0x00CD, 35000, false, true, false,
         {125, 500, 1000},
         {{0x01, L"Left button", mk(FN_MOUSE, {1})},
          {0x02, L"Right button", mk(FN_MOUSE, {2})},
          {0x03, L"Wheel click", mk(FN_MOUSE, {3})},
          {0x09, L"Wheel up", mk(FN_MOUSE, {9})},
          {0x0A, L"Wheel down", mk(FN_MOUSE, {10})},
          {0x34, L"Wheel tilt left", mk(FN_TURBOMOUSE, {0x68, 0, 20})},
          {0x35, L"Wheel tilt right", mk(FN_TURBOMOUSE, {0x69, 0, 20})},
          {0x6A, L"Wheel mode button", mk(FN_SCROLLMODE, {1})},
          {0x60, L"DPI button", mk(FN_DPI, {6})},
          {0x05, L"Side forward", mk(FN_MOUSE, {5})},
          {0x04, L"Side back", mk(FN_MOUSE, {4})},
          {0x0F, L"Thumb paddle", mk(FN_DPI, {5, 0x01, 0x90, 0x01, 0x90})},
          {0x0E, L"Profile button (bottom)", mk(FN_PROFILE, {4})}},
         {{0x01, L"Scroll wheel"}, {0x04, L"Logo"}, {0x0A, L"Underglow"}}},
        {"viper-v4-pro", L"Viper V4 Pro", 0x00E5, 0x00E6, 50000, true, false, true,
         {125, 500, 1000, 2000, 4000, 8000},
         {{0x01, L"Left button", mk(FN_MOUSE, {1})},
          {0x02, L"Right button", mk(FN_MOUSE, {2})},
          {0x03, L"Wheel click", mk(FN_MOUSE, {3})},
          {0x09, L"Wheel up", mk(FN_MOUSE, {9})},
          {0x0A, L"Wheel down", mk(FN_MOUSE, {10})},
          {0x05, L"Side forward", mk(FN_MOUSE, {5})},
          {0x04, L"Side back", mk(FN_MOUSE, {4})},
          {0x60, L"DPI button (bottom)", mk(FN_DPI, {6})}},
         {}},
    };
    return list;
}

const Model* modelForPid(uint16_t pid) {
    for (auto& m : models()) if (m.pidWired == pid || m.pidDongle == pid) return &m;
    return nullptr;
}

// ---- Naming -----------------------------------------------------------------
std::wstring keyName(uint8_t h) {
    if (h >= 0x04 && h <= 0x1D) return std::wstring(1, (wchar_t)(L'A' + h - 0x04));
    if (h >= 0x1E && h <= 0x26) return std::wstring(1, (wchar_t)(L'1' + h - 0x1E));
    if (h == 0x27) return L"0";
    if (h >= 0x3A && h <= 0x45) return L"F" + std::to_wstring(h - 0x39);
    if (h >= 0x68 && h <= 0x73) return L"F" + std::to_wstring(h - 0x68 + 13);
    if (h >= 0x59 && h <= 0x61) return L"Num " + std::to_wstring(h - 0x58);
    static const std::map<int, const wchar_t*> names = {
        {0x28, L"Enter"}, {0x29, L"Esc"}, {0x2A, L"Backspace"}, {0x2B, L"Tab"}, {0x2C, L"Space"}, {0x2D, L"-"},
        {0x2E, L"="}, {0x2F, L"["}, {0x30, L"]"}, {0x31, L"\\"}, {0x33, L";"}, {0x34, L"'"}, {0x35, L"`"},
        {0x36, L","}, {0x37, L"."}, {0x38, L"/"}, {0x39, L"Caps Lock"}, {0x46, L"Print Screen"},
        {0x47, L"Scroll Lock"}, {0x48, L"Pause"}, {0x49, L"Insert"}, {0x4A, L"Home"}, {0x4B, L"Page Up"},
        {0x4C, L"Delete"}, {0x4D, L"End"}, {0x4E, L"Page Down"}, {0x4F, L"Right"}, {0x50, L"Left"},
        {0x51, L"Down"}, {0x52, L"Up"}, {0x53, L"Num Lock"}, {0x54, L"Num /"}, {0x55, L"Num *"},
        {0x56, L"Num -"}, {0x57, L"Num +"}, {0x58, L"Num Enter"}, {0x62, L"Num 0"}, {0x63, L"Num ."},
        {0x64, L"ISO \\"}, {0x65, L"Menu"}};
    auto it = names.find(h);
    if (it != names.end()) return it->second;
    wchar_t b[16];
    swprintf(b, 16, L"Key 0x%02X", h);
    return b;
}

uint8_t vkToHid(unsigned vk, bool ext) {
    if (vk >= 'A' && vk <= 'Z') return (uint8_t)(0x04 + vk - 'A');
    if (vk >= '1' && vk <= '9') return (uint8_t)(0x1E + vk - '1');
    if (vk == '0') return 0x27;
    if (vk >= VK_F1 && vk <= VK_F12) return (uint8_t)(0x3A + vk - VK_F1);
    if (vk >= VK_F13 && vk <= VK_F24) return (uint8_t)(0x68 + vk - VK_F13);
    if (vk >= VK_NUMPAD1 && vk <= VK_NUMPAD9) return (uint8_t)(0x59 + vk - VK_NUMPAD1);
    switch (vk) {
    case VK_NUMPAD0: return 0x62; case VK_DECIMAL: return 0x63; case VK_DIVIDE: return 0x54;
    case VK_MULTIPLY: return 0x55; case VK_SUBTRACT: return 0x56; case VK_ADD: return 0x57;
    case VK_RETURN: return ext ? 0x58 : 0x28;
    case VK_ESCAPE: return 0x29; case VK_BACK: return 0x2A; case VK_TAB: return 0x2B; case VK_SPACE: return 0x2C;
    case VK_OEM_MINUS: return 0x2D; case VK_OEM_PLUS: return 0x2E; case VK_OEM_4: return 0x2F; case VK_OEM_6: return 0x30;
    case VK_OEM_5: return 0x31; case VK_OEM_1: return 0x33; case VK_OEM_7: return 0x34; case VK_OEM_3: return 0x35;
    case VK_OEM_COMMA: return 0x36; case VK_OEM_PERIOD: return 0x37; case VK_OEM_2: return 0x38;
    case VK_CAPITAL: return 0x39; case VK_SNAPSHOT: return 0x46; case VK_SCROLL: return 0x47; case VK_PAUSE: return 0x48;
    case VK_INSERT: return 0x49; case VK_HOME: return 0x4A; case VK_PRIOR: return 0x4B; case VK_DELETE: return 0x4C;
    case VK_END: return 0x4D; case VK_NEXT: return 0x4E; case VK_RIGHT: return 0x4F; case VK_LEFT: return 0x50;
    case VK_DOWN: return 0x51; case VK_UP: return 0x52; case VK_NUMLOCK: return 0x53; case VK_OEM_102: return 0x64;
    case VK_APPS: return 0x65;
    }
    return 0;
}

static std::wstring mouseName(uint8_t b) {
    switch (b) {
    case 1: return L"Left click"; case 2: return L"Right click"; case 3: return L"Middle click";
    case 4: return L"Back"; case 5: return L"Forward"; case 9: return L"Scroll up"; case 10: return L"Scroll down";
    case 0x68: return L"Scroll left"; case 0x69: return L"Scroll right";
    }
    return L"Mouse button " + std::to_wstring(b);
}

static std::wstring combo(uint8_t mod, uint8_t key) {
    std::wstring s;
    static const struct { uint8_t bit; const wchar_t* n; } mods[] = {
        {0x01, L"Ctrl"}, {0x10, L"RCtrl"}, {0x02, L"Shift"}, {0x20, L"RShift"},
        {0x04, L"Alt"}, {0x40, L"RAlt"}, {0x08, L"Win"}, {0x80, L"RWin"}};
    for (auto& m : mods) if (mod & m.bit) s += (s.empty() ? L"" : L" + ") + std::wstring(m.n);
    if (key) s += (s.empty() ? L"" : L" + ") + keyName(key);
    return s.empty() ? L"No key" : s;
}

std::wstring describe(const Action& a) {
    auto be = [&](int i) { return (a.d[i] << 8) | a.d[i + 1]; };
    switch (a.fn) {
    case FN_OFF: return L"Disabled";
    case FN_MOUSE: return mouseName(a.d[0]);
    case FN_KEY: return combo(a.d[0], a.d[1]);
    case FN_DPI:
        switch (a.d[0]) {
        case 1: return L"DPI stage up"; case 2: return L"DPI stage down";
        case 5: return L"DPI hold (" + std::to_wstring(be(1)) + L")";
        case 6: return L"DPI cycle up"; case 7: return L"DPI cycle down";
        }
        return L"DPI";
    case FN_PROFILE: return L"Cycle onboard profile";
    case FN_POWER: return a.d[0] == 130 ? L"Sleep PC" : L"Power key";
    case FN_MEDIA:
        switch (be(0)) {
        case 226: return L"Mute"; case 233: return L"Volume up"; case 234: return L"Volume down";
        case 205: return L"Play / Pause"; case 181: return L"Next track"; case 182: return L"Previous track";
        case 183: return L"Stop";
        }
        return L"Media key";
    case FN_DOUBLECLICK: return L"Double click";
    case FN_HYPERSHIFT: return L"Hypershift (hold)";
    case FN_TURBOKEY: return combo(a.d[0], a.d[1]) + L" (turbo)";
    case FN_TURBOMOUSE:
        // Tilt repeats by nature, so do not label the stock scroll functions as "turbo".
        return mouseName(a.d[0]) + (a.d[0] >= 0x68 || a.d[0] == 9 || a.d[0] == 10 ? L"" : L" (turbo)");
    case FN_SCROLLMODE: return L"Toggle free-spin wheel";
    case 3: case 4: case 5: case 15: return L"Onboard macro";
    }
    return L"Custom function " + std::to_wstring(a.fn);
}

// ---- Profiles ---------------------------------------------------------------
bool knownEffect(int e) {
    return (e >= FX_OFF && e <= FX_REACTIVE) || e == FX_STARLIGHT || e == FX_FIRE || e == FX_AUDIO || e == FX_WHEEL ||
           e == FX_TIDAL || e == FX_BATTERY || e == FX_CUSTOM || e == FX_FIREPLACE;
}

Light firmwareVersion(const Light& l) {
    Light f = l;
    f.custom = {};
    f.stops.clear();
    f.tempo = 100;
    f.amount = 50;
    f.angle = 0;
    f.exact = false;
    f.fadeOut = Light{}.fadeOut;
    f.glowUp = Light{}.glowUp;
    // A custom gradient cannot be stored: keep its two most prominent colors.
    if (!l.stops.empty()) {
        std::vector<uint32_t> c;
        for (auto& s : l.stops) if (s.color && std::find(c.begin(), c.end(), s.color) == c.end()) c.push_back(s.color);
        if (!c.empty()) { f.color = c.front(); f.color2 = c.back(); f.colors = c.size() > 1 ? 2 : 1; }
    }
    switch (l.effect) {
    case FX_FIRE: f.effect = FX_BREATH; if (l.stops.empty()) { f.colors = 2; f.color = 0xFF7F00; f.color2 = 0xFF0000; } break;
    case FX_FIREPLACE: f.effect = FX_BREATH; if (l.stops.empty()) { f.colors = 2; f.color = 0xFF3C00; f.color2 = 0xC81E00; } break;
    case FX_STARLIGHT: case FX_TIDAL: f.effect = FX_BREATH; break;
    case FX_WHEEL: f.effect = FX_WAVE; break;
    case FX_AUDIO: f.effect = FX_STATIC; if (l.colors != 1) f.color = 0x00FF00; break;
    case FX_BATTERY: f.effect = FX_STATIC; f.color = 0x00FF00; break;
    case FX_CUSTOM: f.effect = FX_STATIC; break;
    }
    return f;
}

bool drawnByPc(const Light& l) {
    return pcEffect(l.effect) || (l.effect != FX_OFF && l.effect != FX_STATIC && l.effect != FX_REACTIVE && (l.exact || !l.stops.empty() || l.tempo != 100));
}

static void addFireplaces(Config& c) {
    auto add = [&](const wchar_t* name, std::vector<Stop> stops, int tempo, int amount, int bright) {
        Light l;
        l.effect = FX_FIREPLACE; l.stops = std::move(stops); l.tempo = tempo; l.amount = amount; l.brightness = (uint8_t)bright;
        l.custom.fill(0xFF4A00);
        c.presets.push_back({uniquePresetName(c, name), l});
    };
    add(L"Fireplace", {}, 100, 50, 84);
    add(L"Dying embers", {{0, 0xF03000}, {40, 0xB01800}, {75, 0x600C00}, {100, 0x280400}}, 50, 45, 70);
    add(L"Candle light", {{0, 0xFF9630}, {45, 0xFF6A10}, {100, 0xA03000}}, 140, 60, 84);
}

void seedPresets(Config& c) {
    // Added later than the other examples: also give them to people who already have a collection.
    if (c.presetsSeeded && !c.fireplacesSeeded) addFireplaces(c);
    c.fireplacesSeeded = true;
    if (c.presetsSeeded) return;
    c.presetsSeeded = true;
    auto add = [&](const wchar_t* name, uint8_t fx, std::vector<Stop> stops, int tempo, int amount) {
        Light l;
        l.effect = fx; l.stops = std::move(stops); l.tempo = tempo; l.amount = amount; l.brightness = 128;
        l.custom.fill(0x00FF00);
        c.presets.push_back({uniquePresetName(c, name), l});
    };
    addFireplaces(c);
    add(L"Blue flame", FX_FIRE, {{0, 0x66FFFF}, {50, 0x0040FF}, {100, 0}}, 100, 60);
    add(L"Toxic", FX_FIRE, {{0, 0xD0FF00}, {50, 0x00C040}, {100, 0}}, 80, 70);
    add(L"Aurora", FX_TIDAL, {{0, 0x001408}, {25, 0x00FF80}, {50, 0x0060FF}, {75, 0x9000FF}, {100, 0x001408}}, 60, 50);
    add(L"Sunset", FX_WAVE, {{0, 0xFF2000}, {35, 0xFF8000}, {65, 0xFF0060}, {100, 0xFF2000}}, 40, 50);
    add(L"Galaxy", FX_STARLIGHT, {{0, 0xFFFFFF}, {50, 0x8000FF}, {100, 0x0080FF}}, 70, 80);
}

std::wstring uniquePresetName(const Config& c, std::wstring base) {
    if (base.empty()) base = L"My preset";
    std::wstring n = base;
    for (int i = 2; std::any_of(c.presets.begin(), c.presets.end(), [&](const Preset& p) { return p.name == n; }); i++) n = base + L" " + std::to_wstring(i);
    return n;
}

Light Profile::stored(uint8_t zone) const {
    if (perZone) { auto it = zones.find(zone); if (it != zones.end()) return firmwareVersion(it->second); }
    Light f = firmwareVersion(light);
    if (!perZone && light.effect == FX_CUSTOM) f.color = light.custom[zone == 4 ? 0 : zone == 1 ? 1 : 7];
    return f;
}

static void fixLight(Light& l, bool allowPc) {
    if (!knownEffect(l.effect) || (pcEffect(l.effect) && !allowPc)) l.effect = FX_SPECTRUM;
    l.color &= 0xFFFFFF; l.color2 &= 0xFFFFFF;
    if (l.colors > 2) l.colors = 1;
    if (l.speed < 1 || l.speed > 3) l.speed = 2;
    for (auto& c : l.custom) c &= 0xFFFFFF;
    auto lim = [](int v, int lo, int hi) { return (std::max)(lo, (std::min)(hi, v)); };
    l.tempo = lim(l.tempo, 25, 400);
    l.amount = lim(l.amount, 1, 100);
    l.fadeOut = lim(l.fadeOut, 0, 600);
    l.glowUp = lim(l.glowUp, 0, 100);
    l.angle = ((l.angle % 360) + 360) % 360;
    if (!allowPc) { l.stops.clear(); l.tempo = 100; l.exact = false; }
    if (l.stops.size() > 10) l.stops.resize(10);
    for (auto& s : l.stops) { s.at = (uint8_t)lim(s.at, 0, 100); s.color &= 0xFFFFFF; }
    std::stable_sort(l.stops.begin(), l.stops.end(), [](const Stop& a, const Stop& b) { return a.at < b.at; });
}

Profile factoryProfile(const Model& m) {
    Profile p;
    for (auto& b : m.buttons) { p.buttons[0][b.id] = b.def; p.buttons[1][b.id] = b.def; }
    for (auto& z : m.zones) p.zones[z.id] = Light{};
    p.light.custom.fill(0x00FF00);
    return p;
}

bool hasLeftClick(const Profile& p) {
    for (auto& kv : p.buttons[0]) if (kv.second == mk(FN_MOUSE, {1})) return true;
    return false;
}

void sanitize(const Model& m, Profile& p) {
    auto clampi = [](int v, int lo, int hi) { return (std::max)(lo, (std::min)(hi, v)); };
    Profile f = factoryProfile(m);
    for (int l = 0; l < 2; l++) {
        for (auto it = p.buttons[l].begin(); it != p.buttons[l].end();)
            it = f.buttons[l].count(it->first) ? std::next(it) : p.buttons[l].erase(it);
        for (auto& kv : f.buttons[l]) p.buttons[l].insert(kv);
        for (auto& kv : p.buttons[l]) kv.second.len = dataLen(kv.second.fn, kv.second.d[0], kv.second.len);
    }
    if (!hasLeftClick(p)) p.buttons[0][1] = mk(FN_MOUSE, {1});
    for (auto it = p.zones.begin(); it != p.zones.end();)
        it = f.zones.count(it->first) ? std::next(it) : p.zones.erase(it);
    for (auto& kv : f.zones) p.zones.insert(kv);
    fixLight(p.light, true);
    for (auto& kv : p.zones) fixLight(kv.second, false);
    if (m.zones.empty()) p.perZone = false;
    p.idleOffMin = clampi(p.idleOffMin, 0, 60);
    if (std::find(m.rates.begin(), m.rates.end(), p.gameRate) == m.rates.end()) p.gameRate = 1000;
    if (p.dpi.empty()) p.dpi = f.dpi;
    if (p.dpi.size() > 5) p.dpi.resize(5);
    for (int& d : p.dpi) d = clampi((d + 25) / 50 * 50, 100, m.maxDpi);
    p.dpiActive = clampi(p.dpiActive, 0, (int)p.dpi.size() - 1);
    if (std::find(m.rates.begin(), m.rates.end(), p.rate) == m.rates.end()) p.rate = 1000;
    p.sleepSec = clampi(p.sleepSec, 60, 900);
    p.lowPct = clampi(p.lowPct, 5, 100);
    p.scrollFree = !!p.scrollFree; p.smartReel = !!p.smartReel; p.accel = !!p.accel;
    for (auto& l : p.leds) l = (uint8_t)clampi(l, 1, 3);
    if (p.name.empty()) p.name = L"Profile";
}

// ---- Text format ------------------------------------------------------------
static std::string utf8(const std::wstring& w) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s((size_t)n, 0);
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), &s[0], n, nullptr, nullptr);
    return s;
}
static std::wstring wide(const std::string& s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w((size_t)n, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n);
    return w;
}

static std::string lightText(const Light& l) {
    char b[80];
    snprintf(b, sizeof b, "%d %d %06x %06x %d %d %d", l.effect, l.brightness, l.color, l.color2, l.colors, l.speed, l.reverse);
    std::string s = b;
    snprintf(b, sizeof b, " %d %d %d %d %d %d", l.tempo, l.amount, l.angle, l.exact, l.fadeOut, l.glowUp);
    s += b;
    for (auto& x : l.stops) { snprintf(b, sizeof b, " %d:%06x", x.at, x.color); s += b; }
    return s;
}
static bool lightParse(const std::string& v, Light& l) {
    int e = 0, br = 0, n = l.colors, sp = l.speed, rv = 0;
    unsigned c = 0, c2 = l.color2;
    if (sscanf_s(v.c_str(), "%d %d %x %x %d %d %d", &e, &br, &c, &c2, &n, &sp, &rv) < 3) return false;     // 3 values: first release
    l.effect = (uint8_t)(e < 0 || e > 255 ? 255 : e);
    l.brightness = (uint8_t)(std::max)(0, (std::min)(255, br));
    l.color = c; l.color2 = c2;
    l.colors = (uint8_t)(n < 0 || n > 2 ? 1 : n);
    l.speed = (uint8_t)(sp < 1 || sp > 3 ? 2 : sp);
    l.reverse = rv != 0;
    std::istringstream in(v);
    std::string t;
    std::vector<int> extra;
    for (int i = 0; in >> t; i++) {
        size_t c1 = t.find(':');
        if (c1 != std::string::npos) { if (l.stops.size() < 10) l.stops.push_back({(uint8_t)(std::max)(0, (std::min)(100, atoi(t.c_str()))), (uint32_t)strtoul(t.c_str() + c1 + 1, nullptr, 16) & 0xFFFFFF}); }
        else if (i >= 7) extra.push_back(atoi(t.c_str()));
    }
    if (extra.size() > 0) l.tempo = extra[0];
    if (extra.size() > 1) l.amount = extra[1];
    if (extra.size() > 2) l.angle = extra[2];
    if (extra.size() > 3) l.exact = extra[3] != 0;
    if (extra.size() > 4) l.fadeOut = extra[4];
    if (extra.size() > 5) l.glowUp = extra[5];
    return true;
}

std::string serialize(const Config& c) {
    std::ostringstream o;
    char b[64];
    o << "# RzLite settings. Safe to edit while RzLite is closed.\n[app]\nversion=1\n"
      << "lowBatteryAlert=" << c.lowBatteryAlert << "\nalertPct=" << c.alertPct << "\nfullscreenIsGame=" << c.fullscreenIsGame << "\nagents=" << c.agents << "\nfireplacesSeeded=" << c.fireplacesSeeded << "\npresetsSeeded=" << c.presetsSeeded << "\n";
    for (auto& g : c.games) o << "game=" << utf8(g) << "\n";
    for (auto& p : c.presets) {
        o << "\n[preset]\nname=" << utf8(p.name) << "\nlight=" << lightText(p.light) << "\ncustom=";
        for (uint32_t x : p.light.custom) { snprintf(b, sizeof b, "%06x ", x); o << b; }
        o << "\n";
    }
    for (auto& dk : c.devices) {
        auto& d = dk.second;
        o << "\n[device " << dk.first << "]\nimported=" << d.imported << "\nactive=" << d.active << "\n";
        for (auto& p : d.profiles) {
            std::string name = utf8(p.name);
            for (char& ch : name) if (ch == '\n' || ch == '\r') ch = ' ';
            o << "\n[profile " << dk.first << "]\nname=" << name << "\n";
            for (int l = 0; l < 2; l++)
                for (auto& kv : p.buttons[l]) {
                    snprintf(b, sizeof b, "button.%d.%02x=%02x", l, kv.first, kv.second.fn);
                    o << b;
                    for (int i = 0; i < kv.second.len; i++) { snprintf(b, sizeof b, " %02x", kv.second.d[i]); o << b; }
                    o << "\n";
                }
            for (auto& z : p.zones) {
                snprintf(b, sizeof b, "zone.%02x=", z.first);
                o << b << lightText(z.second) << "\n";
            }
            o << "light=" << lightText(p.light) << "\nperZone=" << p.perZone << "\ncustom=";
            for (uint32_t c13 : p.light.custom) { snprintf(b, sizeof b, "%06x ", c13); o << b; }
            o << "\npreset=" << utf8(p.preset) << "\ndimMoving=" << p.dimMoving << "\nidleOffMin=" << p.idleOffMin << "\nautoRate=" << p.autoRate << "\ngameRate=" << p.gameRate << "\n";
            o << "dpi=";
            for (size_t i = 0; i < p.dpi.size(); i++) o << (i ? " " : "") << p.dpi[i];
            o << "\ndpiActive=" << p.dpiActive << "\nrate=" << p.rate << "\nsleepSec=" << p.sleepSec
              << "\nlowPct=" << p.lowPct << "\nscrollFree=" << p.scrollFree << "\nsmartReel=" << p.smartReel
              << "\naccel=" << p.accel << "\nleds=" << (int)p.leds[0] << " " << (int)p.leds[1] << " " << (int)p.leds[2] << "\n";
        }
    }
    o << "\n[end]\n";       // marker: proves the file was written completely
    return o.str();
}

bool parse(const std::string& text, Config& out) {
    Config c;
    std::istringstream in(text);
    std::string line;
    DeviceConfig* dev = nullptr;
    Profile* prof = nullptr;
    Preset* pre = nullptr;
    bool complete = false, versionOk = false, seenLight = true;
    auto migrate = [&] {        // first release: zones only
        if (prof && !seenLight && !prof->zones.empty()) {
            Light f = prof->zones.begin()->second;
            bool same = true;
            for (auto& z : prof->zones) same &= z.second == f;
            f.custom.fill(f.color);
            prof->light = f;
            prof->perZone = !same;
        }
    };
    while (std::getline(in, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        if (line[0] == '[') {
            migrate();
            dev = nullptr; prof = nullptr; pre = nullptr;
            if (line == "[preset]" && c.presets.size() < 200) { c.presets.emplace_back(); pre = &c.presets.back(); }
            if (line == "[end]") { complete = true; break; }
            if (line.compare(0, 8, "[device ") == 0 && line.back() == ']') dev = &c.devices[line.substr(8, line.size() - 9)];
            if (line.compare(0, 9, "[profile ") == 0 && line.back() == ']') {
                auto& list = c.devices[line.substr(9, line.size() - 10)].profiles;
                list.emplace_back();
                prof = &list.back();
                prof->dpi.clear();
                seenLight = false;
            }
            continue;
        }
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string k = line.substr(0, eq), v = line.substr(eq + 1);
        int n = atoi(v.c_str());
        if (prof) {
            unsigned a = 0, b = 0;
            if (k == "name") prof->name = wide(v);
            else if (sscanf_s(k.c_str(), "button.%u.%x", &a, &b) == 2 && a < 2 && b < 256) {
                std::istringstream hs(v);
                unsigned x; Action act; int i = -1;
                while (hs >> std::hex >> x) {
                    if (i < 0) act.fn = (uint8_t)x; else if (i < 5) { act.d[i] = (uint8_t)x; act.len = (uint8_t)(i + 1); }
                    i++;
                }
                if (i >= 0) prof->buttons[a][(uint8_t)b] = act;
            } else if (sscanf_s(k.c_str(), "zone.%x", &b) == 1 && b < 256) {
                Light z;
                if (lightParse(v, z)) prof->zones[(uint8_t)b] = z;
            } else if (k == "light") { seenLight = lightParse(v, prof->light); }
            else if (k == "custom") {
                std::istringstream cs(v); unsigned x;
                for (size_t i = 0; i < prof->light.custom.size() && cs >> std::hex >> x; i++) prof->light.custom[i] = x;
            }
            else if (k == "preset") prof->preset = wide(v);
            else if (k == "perZone") prof->perZone = n != 0;
            else if (k == "dimMoving") prof->dimMoving = n != 0;
            else if (k == "idleOffMin") prof->idleOffMin = n;
            else if (k == "autoRate") prof->autoRate = n != 0;
            else if (k == "gameRate") prof->gameRate = n;
             else if (k == "dpi") { std::istringstream ds(v); int x; while (ds >> x) prof->dpi.push_back(x); }
            else if (k == "dpiActive") prof->dpiActive = n;
            else if (k == "rate") prof->rate = n;
            else if (k == "sleepSec") prof->sleepSec = n;
            else if (k == "lowPct") prof->lowPct = n;
            else if (k == "scrollFree") prof->scrollFree = n;
            else if (k == "smartReel") prof->smartReel = n;
            else if (k == "accel") prof->accel = n;
            else if (k == "leds") {
                int x = 0, y = 0, z = 0;
                if (sscanf_s(v.c_str(), "%d %d %d", &x, &y, &z) == 3) prof->leds = {(uint8_t)x, (uint8_t)y, (uint8_t)z};
            }
        } else if (pre) {
            if (k == "name") pre->name = wide(v);
            else if (k == "light") lightParse(v, pre->light);
            else if (k == "custom") { std::istringstream cs(v); unsigned x; for (size_t i = 0; i < pre->light.custom.size() && cs >> std::hex >> x; i++) pre->light.custom[i] = x; }
        } else if (dev) {
            if (k == "imported") dev->imported = n != 0;
            else if (k == "active") dev->active = n;
        } else {
            if (k == "version") versionOk = n == 1;
            else if (k == "lowBatteryAlert") c.lowBatteryAlert = n != 0;
            else if (k == "agents") c.agents = n != 0;
            else if (k == "fireplacesSeeded") c.fireplacesSeeded = n != 0;
            else if (k == "presetsSeeded") c.presetsSeeded = n != 0;
            else if (k == "fullscreenIsGame") c.fullscreenIsGame = n != 0;
            else if (k == "game") { if (!v.empty() && c.games.size() < 500) c.games.push_back(wide(v)); }
            else if (k == "alertPct") c.alertPct = (std::max)(1, (std::min)(50, n));
        }
    }
    if (!complete || !versionOk) return false;
    for (auto& p : c.presets) { fixLight(p.light, true); if (p.name.empty()) p.name = L"Preset"; }
    for (auto& dk : c.devices) {
        auto& d = dk.second;
        for (auto& m : models())
            if (dk.first == m.key) for (auto& p : d.profiles) sanitize(m, p);
        if (d.active < 0 || d.active >= (int)d.profiles.size()) d.active = 0;
    }
    out = std::move(c);
    return true;
}

static bool readAll(const std::wstring& path, std::string& s) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD size = GetFileSize(h, nullptr), got = 0;
    bool ok = size < (4u << 20);
    if (ok) { s.resize(size); ok = !size || (ReadFile(h, &s[0], size, &got, nullptr) && got == size); }
    CloseHandle(h);
    return ok;
}

bool saveConfig(const std::wstring& path, const Config& c) {
    std::string text = serialize(c);
    std::wstring tmp = path + L".tmp", bak = path + L".bak";
    HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD put = 0;
    bool ok = WriteFile(h, text.data(), (DWORD)text.size(), &put, nullptr) && put == text.size() && FlushFileBuffers(h);
    CloseHandle(h);
    if (!ok) { DeleteFileW(tmp.c_str()); return false; }
    // Only a readable current file may become the backup.
    std::string cur; Config probe;
    if (readAll(path, cur) && parse(cur, probe)) CopyFileW(path.c_str(), bak.c_str(), FALSE);
    return MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
}

bool loadConfig(const std::wstring& path, Config& c) {
    std::string s;
    if (readAll(path, s) && parse(s, c)) return true;
    return readAll(path + L".bak", s) && parse(s, c);
}

} // namespace rz
