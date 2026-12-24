// Settings window on GDI+. The page is painted into a cached bitmap only when something
// changed; the lighting preview repaints just the mouse, and only while it is visible.
#include "ui.h"
#include <windowsx.h>
#include <objidl.h>
#include <dwmapi.h>
#include <shlobj.h>
#include <algorithm>
#include <cmath>
#include <map>
namespace Gdiplus { using std::min; using std::max; }
#include <gdiplus.h>
#include "effects.h"
#include "games.h"
#include "json.h"
#include "synapse.h"

namespace rz {
using namespace Gdiplus;

static constexpr float W = 1080, H = 730, PX = 384, PW = W - 28 - PX;     // panel right of the mouse
static const Color BG(255, 18, 19, 23), CARD(255, 28, 30, 36), CARD2(255, 42, 45, 53), LINE(255, 58, 62, 72),
    INK(255, 238, 240, 243), DIM(255, 160, 166, 177), GOOD(255, 98, 200, 130), WARN(255, 240, 178, 80), DARK(255, 12, 13, 16);

static const wchar_t* kRunKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
static std::wstring exeCommand() {
    wchar_t p[MAX_PATH];
    GetModuleFileNameW(nullptr, p, MAX_PATH);
    return L"\"" + std::wstring(p) + L"\" --tray";
}
bool autostartEnabled() {
    wchar_t v[MAX_PATH * 2];
    DWORD n = sizeof v;
    return RegGetValueW(HKEY_CURRENT_USER, kRunKey, L"RzLite", RRF_RT_REG_SZ, nullptr, v, &n) == ERROR_SUCCESS && exeCommand() == v;
}
bool setAutostart(bool on) {
    std::wstring c = exeCommand();
    if (on) return RegSetKeyValueW(HKEY_CURRENT_USER, kRunKey, L"RzLite", REG_SZ, c.c_str(), (DWORD)((c.size() + 1) * 2)) == ERROR_SUCCESS;
    LSTATUS s = RegDeleteKeyValueW(HKEY_CURRENT_USER, kRunKey, L"RzLite");
    return s == ERROR_SUCCESS || s == ERROR_FILE_NOT_FOUND;
}

static Color col(uint32_t c, BYTE a = 255) { return Color(a, (BYTE)(c >> 16), (BYTE)(c >> 8), (BYTE)c); }
static Color col(Rgb c, BYTE a = 255) { return Color(a, c.r, c.g, c.b); }
static uint32_t hsv(float h, float s, float v) {
    Rgb p = hue(h);
    auto m = [&](uint8_t c) { return (uint32_t)std::lround(((c / 255.f) * s + (1 - s)) * v * 255); };
    return m(p.r) << 16 | m(p.g) << 8 | m(p.b);
}
static void toHsv(uint32_t c, float& h, float& s, float& v) {
    float r = (c >> 16 & 255) / 255.f, g = (c >> 8 & 255) / 255.f, b = (c & 255) / 255.f;
    float mx = (std::max)({r, g, b}), mn = (std::min)({r, g, b}), d = mx - mn;
    v = mx;
    s = mx > 0 ? d / mx : 0;
    if (d <= 0) return;                         // grey: keep the hue the user had
    h = (mx == r ? std::fmod((g - b) / d + 6, 6.f) : mx == g ? (b - r) / d + 2 : (r - g) / d + 4) / 6;
}

struct Hit {
    RectF r;
    std::function<void()> click;
    std::function<void(float, float, bool)> slide;      // position 0..1 in x and y, true when released
    std::function<void(int)> step;                      // arrow keys
    int tag = -1;                                       // button id: links a label with its spot on the mouse
};

enum Page { P_BUTTONS, P_LIGHT, P_PERF, P_BATTERY, P_SETTINGS };
// color: has one or two plain colors, multi: random / one / two, grad: accepts an own gradient
struct FxInfo { uint8_t id; const wchar_t* name; bool color, multi, grad, speed, arrows; const wchar_t* amount; };
static const FxInfo kFx[] = {
    {FX_FIREPLACE, L"Fireplace", false, false, true, true, false, L"Liveliness"}, {FX_FIRE, L"Fire", false, false, true, true, false, L"Flame height"}, {FX_STARLIGHT, L"Starlight", true, true, true, true, false, L"Stars"},
    {FX_TIDAL, L"Tidal", true, true, true, true, true, nullptr}, {FX_WAVE, L"Wave", false, false, true, true, true, nullptr},
    {FX_WHEEL, L"Color wheel", false, false, true, true, false, nullptr}, {FX_SPECTRUM, L"Spectrum", false, false, true, true, false, nullptr},
    {FX_BREATH, L"Breathing", true, true, true, true, false, nullptr}, {FX_STATIC, L"Static", true, false, false, false, false, nullptr},
    {FX_REACTIVE, L"Reactive", true, false, false, false, false, nullptr}, {FX_AUDIO, L"Audio meter", true, true, true, false, false, L"Sensitivity"},
    {FX_CUSTOM, L"Paint", true, false, false, false, false, nullptr}, {FX_BATTERY, L"Battery level", false, false, true, false, false, nullptr},
    {FX_OFF, L"Off", false, false, false, false, false, nullptr}};
static const FxInfo& fxInfo(uint8_t id) { for (auto& f : kFx) if (f.id == id) return f; return kFx[5]; }

struct Ui::Impl {
    HINSTANCE inst;
    Engine& eng;
    HWND h = nullptr;
    ULONG_PTR gdip = 0;
    float S = 1;
    Config cfg;
    Snapshot snap;
    size_t dev = 0;
    Page page = P_BUTTONS;
    int layer = 0, scope = 0;                   // scope: 0 whole mouse, else zone index + 1
    bool picking = false, armed = false;
    uint8_t pickBtn = 0;
    int pickCat = 0, slot = 0, stop = 0, presetPage = 0;
    bool showPresets = false;                  // slot: which color is being edited
    float hh = .33f, ss = 1, vv = 1;            // color picker state
    std::vector<Hit> hits;
    std::vector<int> lastTags;
    int hot = -1, focus = -1, drag = -1;
    POINT downAt{};
    bool keyFocus = false, tracking = false;
    int editing = 0;
    std::wstring editText;
    bool editFresh = false;
    std::function<void(const std::wstring&)> editDone;
    std::wstring note;
    bool noteGood = false;
    Graphics* g = nullptr;
    HDC mem = nullptr;
    HBITMAP bmp = nullptr;
    HGDIOBJ oldBmp = nullptr;
    SIZE bmpSize{};
    bool dirty = true, animating = false;
    Renderer preview;
    Light previewOf;
    ULONGLONG t0 = 0;
    Color accent{255, 53, 194, 209};
    // polling rate measurement
    bool raw = false;
    LONGLONG qpf = 1, winStart = 0;
    int winCount = 0, measured = 0;
    ULONGLONG measuredAt = 0;
    std::map<HANDLE, int> rawPid;

    Ui& owner;
    Impl(HINSTANCE i, Engine& e, Ui& o) : inst(i), eng(e), owner(o) {}

    // ---- data ----
    const Model& model() const { return models()[dev]; }
    DeviceConfig* dc() {
        auto it = cfg.devices.find(model().key);
        return it == cfg.devices.end() || !it->second.imported || it->second.profiles.empty() ? nullptr : &it->second;
    }
    Profile& prof() { return dc()->cur(); }
    const DevStatus& st() const { return snap.dev[dev]; }
    void commit(bool live = false) {
        DeviceConfig* d = dc();
        if (!d) return;
        for (auto& p : d->profiles) sanitize(model(), p);
        DeviceConfig copy = *d;
        std::string key = model().key;
        eng.edit([&](Config& c) { c.devices[key] = copy; }, live ? (int)dev : -1);
        note.clear();
        redraw();
    }
    void redraw() { dirty = true; if (h) InvalidateRect(h, nullptr, FALSE); }
    void go(Page p) {
        endEdit(true);
        page = p; picking = false; focus = -1; note.clear();
        syncColor();
        updateTimer();
        listenRaw(p == P_PERF);
        redraw();
    }
    void say(const std::wstring& s, bool good) { note = s; noteGood = good; redraw(); }

    // The light being edited on the Lighting page.
    Light& cur() {
        Profile& p = prof();
        if (scope && scope <= (int)model().zones.size()) return p.zones[model().zones[(size_t)scope - 1].id];
        return p.light;
    }
    void changed() {                            // editing a scope decides whether zones differ
        prof().perZone = scope != 0;
        commit();
    }
    void setScope(int n) {
        if (n && !prof().perZone) for (auto& z : model().zones) prof().zones[z.id] = prof().stored(z.id);    // start from what is shown now
        scope = n;
        if (n) showPresets = false;
        slot = stop = 0;
        syncColor();
        redraw();
    }
    bool own() { return !scope && !cur().stops.empty(); }           // editing an own gradient
    uint32_t& editedColor() {
        Light& l = cur();
        if (own()) { stop = (std::max)(0, (std::min)(stop, (int)l.stops.size() - 1)); return l.stops[(size_t)stop].color; }
        return slot ? l.color2 : l.color;
    }
    void syncColor() { if (dc() && !model().zones.empty()) toHsv(editedColor(), hh, ss, vv); }

    // ---- drawing helpers ----
    static void path(GraphicsPath& p, RectF r, float d) {
        d = (std::min)(d * 2, (std::min)(r.Width, r.Height));
        p.AddArc(r.X, r.Y, d, d, 180, 90);
        p.AddArc(r.GetRight() - d, r.Y, d, d, 270, 90);
        p.AddArc(r.GetRight() - d, r.GetBottom() - d, d, d, 0, 90);
        p.AddArc(r.X, r.GetBottom() - d, d, d, 90, 90);
        p.CloseFigure();
    }
    void box(RectF r, Color c, float rad = 8) { GraphicsPath p; path(p, r, rad); SolidBrush b(c); g->FillPath(&b, &p); }
    void frame(RectF r, Color c, float rad = 8, float w = 1) { GraphicsPath p; path(p, r, rad); Pen pen(c, w); g->DrawPath(&pen, &p); }
    void text(const std::wstring& s, RectF r, float size, Color c, bool bold = false, StringAlignment al = StringAlignmentNear, bool wrap = false) {
        Font f(bold ? L"Segoe UI Semibold" : L"Segoe UI", size, FontStyleRegular, UnitPixel);
        StringFormat sf(StringFormat::GenericTypographic());
        sf.SetAlignment(al);
        sf.SetLineAlignment(wrap ? StringAlignmentNear : StringAlignmentCenter);
        sf.SetFormatFlags(wrap ? 0 : StringFormatFlagsNoWrap);
        sf.SetTrimming(StringTrimmingEllipsisCharacter);
        SolidBrush b(c);
        g->DrawString(s.c_str(), (INT)s.size(), &f, r, &sf, &b);
    }
    float width(const std::wstring& s, float size, bool bold = false) {
        Font f(bold ? L"Segoe UI Semibold" : L"Segoe UI", size, FontStyleRegular, UnitPixel);
        RectF out;
        g->MeasureString(s.c_str(), (INT)s.size(), &f, PointF(0, 0), StringFormat::GenericTypographic(), &out);
        return out.Width;
    }
    bool isHot() const { return (int)hits.size() == hot; }      // is the element about to be added under the pointer
    size_t add(Hit x) {
        hits.push_back(std::move(x));
        size_t i = hits.size() - 1;
        if (keyFocus && (int)i == focus) { RectF r = hits[i].r; r.Inflate(3, 3); frame(r, INK, 10, 1.6f); }
        return i;
    }
    float chip(float x, float y, const std::wstring& s, bool on, std::function<void()> fn, float w = 0, float hgt = 32, bool enabled = true) {
        if (!w) w = width(s, 13, true) + 26;
        RectF r(x, y, w, hgt);
        box(r, on ? accent : isHot() && enabled ? LINE : CARD2);
        text(s, r, 13, on ? DARK : enabled ? INK : LINE, true, StringAlignmentCenter);
        add({r, enabled ? std::move(fn) : [] {}, {}, {}});
        return x + w + 8;
    }
    // One choice out of several, drawn as a single control.
    float segment(float x, float y, const std::vector<std::wstring>& names, int on, std::function<void(int)> fn) {
        float total = 6;
        std::vector<float> ws;
        for (auto& n : names) { ws.push_back(width(n, 13, true) + 28); total += ws.back(); }
        box(RectF(x, y, total, 36), CARD2, 10);
        float cx = x + 3;
        for (size_t i = 0; i < names.size(); i++) {
            RectF r(cx, y + 3, ws[i], 30);
            bool sel = (int)i == on;
            if (sel) box(r, accent);
            text(names[i], r, 13, sel ? DARK : isHot() ? INK : DIM, true, StringAlignmentCenter);
            int k = (int)i;
            add({r, [fn, k] { fn(k); }, {}, {}});
            cx += ws[i];
        }
        return x + total;
    }
    void toggle(float x, float y, bool on, const std::wstring& label, std::function<void()> fn) {
        box(RectF(x, y, 38, 22), on ? accent : LINE, 11);
        SolidBrush b(on ? DARK : DIM);
        g->FillEllipse(&b, x + (on ? 19 : 3), y + 3, 16.f, 16.f);
        float w = width(label, 13);
        text(label, RectF(x + 50, y - 3, w + 4, 28), 13, INK);
        add({RectF(x, y - 3, w + 54, 28), std::move(fn), {}, {}});
    }
    void slider(float x, float y, float w, float t, std::function<void(float, bool)> fn, std::function<void(int)> step) {
        t = (std::max)(0.f, (std::min)(1.f, t));
        box(RectF(x, y + 11, w, 5), LINE, 2.5f);
        box(RectF(x, y + 11, (std::max)(5.f, w * t), 5), accent, 2.5f);
        SolidBrush b(INK);
        float r = isHot() || drag == (int)hits.size() ? 9.f : 7.5f;
        g->FillEllipse(&b, x + w * t - r, y + 13.5f - r, r * 2, r * 2);
        add({RectF(x - 9, y, w + 18, 27), {}, [fn](float a, float, bool e) { fn(a, e); }, std::move(step)});
    }
    void field(int id, RectF r, const std::wstring& value, std::function<void(const std::wstring&)> done, StringAlignment al = StringAlignmentCenter, float size = 13) {
        bool on = editing == id;
        box(r, on ? BG : isHot() ? LINE : CARD2);
        if (on) frame(r, accent, 8, 1.5f);
        text(on ? editText + (editFresh ? L"" : L"|") : value, RectF(r.X + 10, r.Y, r.Width - 20, r.Height), size, on && editFresh ? accent : INK, true, al);
        add({r, [this, id, value, done] { endEdit(true); editing = id; editText = value; editFresh = true; editDone = done; redraw(); }, {}, {}});
    }
    void endEdit(bool keep) {
        if (!editing) return;
        editing = 0;
        auto fn = std::move(editDone);
        editDone = nullptr;
        std::wstring t = editText;
        if (keep && fn && !editFresh) fn(t);
        redraw();
    }
    void card(float y, float hgt, const wchar_t* title) {
        box(RectF(PX, y, PW, hgt), CARD, 12);
        if (title) text(title, RectF(PX + 20, y + 12, 300, 26), 15, INK, true);
    }
    int popup(HMENU m, RectF r) {
        POINT p{(LONG)(r.X * S), (LONG)(r.GetBottom() * S) + 2};
        ClientToScreen(h, &p);
        int id = TrackPopupMenu(m, TPM_RETURNCMD | TPM_NONOTIFY, p.x, p.y, 0, h, nullptr);
        DestroyMenu(m);
        return id;
    }

    // ---- top bar ----
    void topBar() {
        float x = 28;
        for (size_t i = 0; i < models().size(); i++) {
            const DevStatus& s = snap.dev[i];
            bool on = i == dev && page != P_SETTINGS;
            RectF r(x, 16, 232, 52);
            box(r, on ? CARD2 : isHot() ? CARD : BG, 12);
            Color c = !s.present ? LINE : !s.online ? DIM : s.pending ? accent : s.failed ? WARN : GOOD;
            SolidBrush b(c);
            g->FillEllipse(&b, x + 14, 27.f, 9.f, 9.f);
            text(models()[i].name, RectF(x + 32, 19, 190, 24), 14.5f, s.present ? INK : DIM, true);
            std::wstring t = !s.present ? L"Not connected" : !s.online ? (s.pending && s.syncs ? L"Asleep, changes wait" : L"Asleep, move to wake")
                : s.pending ? L"Applying\x2026" : s.failed ? std::to_wstring(s.failed) + L" settings refused" : L"Ready";
            if (s.battery >= 0) t = std::to_wstring(s.battery) + L"%" + (s.charging ? L" charging" : L"") + L"  \x00B7  " + t;
            text(t, RectF(x + 32, 41, 196, 20), 12, s.present && s.battery >= 0 && s.battery <= 15 && !s.charging ? WARN : DIM);
            add({r, [this, i] { dev = i; scope = 0; slot = 0; go(page == P_SETTINGS ? P_BUTTONS : page); }, {}, {}});
            x += 240;
        }
        if (dc()) {
            RectF r(W - 28 - 44 - 8 - 240, 24, 240, 36);
            if (editing == 1) field(1, r, prof().name, editDone, StringAlignmentNear);
            else {
                box(r, isHot() ? LINE : CARD2, 10);
                text(prof().name, RectF(r.X + 14, r.Y, r.Width - 44, r.Height), 13.5f, INK, true);
                PointF v[] = {{r.GetRight() - 24, r.Y + 15}, {r.GetRight() - 13, r.Y + 15}, {r.GetRight() - 18.5f, r.Y + 21}};
                SolidBrush b(DIM);
                g->FillPolygon(&b, v, 3);
                add({r, [this, r] { profileMenu(r); }, {}, {}});
            }
        }
        RectF gr(W - 28 - 44, 24, 44, 36);
        box(gr, page == P_SETTINGS ? accent : isHot() ? LINE : CARD2, 10);
        Pen p(page == P_SETTINGS ? DARK : INK, 2);      // three sliders: settings
        for (int i = 0; i < 3; i++) {
            float ly = gr.Y + 11 + i * 7.f, kx = gr.X + (i == 1 ? 27 : 17);
            g->DrawLine(&p, gr.X + 12, ly, gr.X + 32, ly);
            SolidBrush b(page == P_SETTINGS ? DARK : INK);
            g->FillEllipse(&b, kx - 3, ly - 3, 6.f, 6.f);
        }
        add({gr, [this] { go(P_SETTINGS); }, {}, {}});
        if (!dc()) return;
        segment(28, 84, {L"Buttons", model().zones.empty() ? L"Receiver" : L"Lighting", L"Performance", L"Battery"}, page == P_SETTINGS ? -1 : page, [this](int i) { go((Page)i); });
    }
    void profileMenu(RectF r) {
        DeviceConfig* d = dc();
        if (!d) return;
        HMENU m = CreatePopupMenu();
        for (size_t i = 0; i < d->profiles.size(); i++)
            AppendMenuW(m, MF_STRING | ((int)i == d->active ? MF_CHECKED : 0), 100 + i, d->profiles[i].name.c_str());
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(m, MF_STRING | (d->profiles.size() >= 30 ? MF_GRAYED : 0), 1, L"Duplicate this profile");
        AppendMenuW(m, MF_STRING, 2, L"Rename\x2026");
        AppendMenuW(m, MF_STRING, 5, L"Import my profiles from Razer Synapse");
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(m, MF_STRING, 4, L"Reset to factory settings");
        AppendMenuW(m, MF_STRING | (d->profiles.size() < 2 ? MF_GRAYED : 0), 3, L"Delete this profile");
        int id = popup(m, r);
        d = dc();
        if (!id || !d) return;
        if (id >= 100 && id - 100 < (int)d->profiles.size()) { d->active = id - 100; scope = 0; }
        else if (id == 1) {
            Profile n = d->cur();
            n.name += L" copy";
            d->profiles.push_back(n);
            d->active = (int)d->profiles.size() - 1;
        } else if (id == 2) {
            editing = 1; editText = d->cur().name; editFresh = true;
            editDone = [this](const std::wstring& t) { if (!t.empty() && dc()) { prof().name = t; commit(); } };
            redraw();
            return;
        } else if (id == 5) { importFromSynapse(); return; }
        else if (id == 3 || id == 4) {
            std::wstring q = (id == 3 ? L"Delete the profile \"" : L"Reset the profile \"") + d->cur().name + L"\"? This cannot be undone.";
            if (MessageBoxW(h, q.c_str(), L"RzLite", MB_OKCANCEL | MB_ICONQUESTION) != IDOK || !(d = dc())) return;
            if (id == 3 && d->profiles.size() > 1) { d->profiles.erase(d->profiles.begin() + d->active); d->active = 0; }
            if (id == 4) { std::wstring n = d->cur().name; d->cur() = factoryProfile(model()); d->cur().name = n; }
        }
        syncColor();
        commit();
    }
    void importFromSynapse() {
        DeviceConfig* d = dc();
        SynapseProfiles sp;
        if (!d) return;
        if (!importSynapse(synapseDatabase(), model(), prof(), sp)) { say(L"No Synapse 4 profiles for this mouse were found on this PC.", false); return; }
        for (size_t i = 0; i < sp.profiles.size(); i++) {
            size_t at = 0;
            while (at < d->profiles.size() && d->profiles[at].name != sp.profiles[i].name) at++;
            if (at == d->profiles.size()) d->profiles.push_back(sp.profiles[i]); else d->profiles[at] = sp.profiles[i];
            if ((int)i == sp.active) d->active = (int)at;
        }
        scope = 0;
        syncColor();
        commit();
        std::wstring s = L"Imported " + std::to_wstring(sp.profiles.size()) + (sp.profiles.size() == 1 ? L" profile" : L" profiles") + L" from Synapse, now using \"" + prof().name + L"\".";
        if (!sp.notes.empty()) s += L" Not carried over: " + sp.notes[0] + (sp.notes.size() > 1 ? L" and " + std::to_wstring(sp.notes.size() - 1) + L" more." : L".");
        say(s, sp.notes.empty());
    }

    // ---- the mouse ----
    struct Spot { uint8_t id; float x, y; };
    const std::vector<Spot>& spots() const {
        static const std::vector<Spot> b = {{1, 90, 52}, {2, 168, 52}, {3, 128, 82}, {9, 128, 58}, {10, 128, 106}, {0x34, 110, 82}, {0x35, 146, 82},
            {0x6A, 128, 144}, {0x60, 128, 170}, {5, 53, 150}, {4, 44, 202}, {0x0F, 29, 249}, {0x0E, 128, 346}};
        static const std::vector<Spot> v = {{1, 92, 70}, {2, 166, 70}, {3, 128, 82}, {9, 128, 58}, {10, 128, 106}, {5, 60, 142}, {4, 61, 198}, {0x60, 128, 330}};
        return model().wheel ? b : v;
    }
    static const std::array<PointF, kLeds>& ledSpots() {
        static const std::array<PointF, kLeds> p = {{{128, 303}, {128, 80}, {68, 42}, {55, 128}, {40, 188}, {15, 240}, {40, 304}, {124, 374}, {194, 322},
            {209, 250}, {211, 160}, {205, 96}, {190, 38}}};
        return p;
    }
    Frame lights() {
        Frame f{};
        if (!dc() || model().zones.empty()) return f;
        double t = page == P_LIGHT ? (GetTickCount64() - t0) / 1000.0 : 1.4;
        Profile& p = prof();
        auto one = [&](const Light& l) {
            if (!drawnByPc(l)) return previewFirmware(l, t);
            if (!l.sameLook(previewOf)) { preview.reset(); previewOf = l; }
            float beat = (float)(.12 + .5 * std::pow(std::fabs(std::sin(t * 3.1)), 3) + .1 * std::sin(t * 11));
            return preview.render(l, t, beat, st().battery);
        };
        if (!p.perZone && !(scope && page == P_LIGHT)) f = one(p.light);
        else for (auto& z : model().zones) { Frame q = one(p.zones[z.id]); for (int i = 0; i < kLeds; i++) if (ledLayout()[(size_t)i].zone == z.id) f[(size_t)i] = q[(size_t)i]; }
        for (int i = 0; i < kLeds; i++) {
            const Light& l = p.perZone ? p.zones[ledLayout()[(size_t)i].zone] : p.light;
            float k = l.brightness ? .45f + .55f * l.brightness / 255.f : 0;       // screens show dim LEDs too dark
            if (tryAt) k *= (std::max)(0.f, restPreview((GetTickCount64() - tryAt) / 1000.f, p.light, tryWhat == 2));
            f[(size_t)i] = {(uint8_t)(f[(size_t)i].r * k), (uint8_t)(f[(size_t)i].g * k), (uint8_t)(f[(size_t)i].b * k)};
        }
        return f;
    }
    void glow(float x, float y, float r, Rgb c) {
        int m = (std::max)({c.r, c.g, c.b});
        if (m < 8) return;
        GraphicsPath p;
        p.AddEllipse(x - r, y - r, r * 2, r * 2);
        PathGradientBrush b(&p);
        b.SetCenterColor(col(c, (BYTE)(std::min)(255, 60 + m * 3 / 4)));
        Color edge = col(c, 0);
        INT n = 1;
        b.SetSurroundColors(&edge, &n);
        b.SetFocusScales(.12f, .12f);
        g->FillPath(&b, &p);
    }
    enum Part { All, ShellOnly, LampsOnly };        // the preview draws the shell once and the lamps per frame
    void mouse(float ox, float oy, float k, Part part = All, const Frame* given = nullptr) {
        GraphicsState saved = g->Save();
        g->TranslateTransform(ox, oy);
        g->ScaleTransform(k, k);
        bool bas = model().wheel;
        GraphicsPath bp;
        if (bas) {
            bp.AddBezier(62.f, 40.f, 80.f, -4.f, 176.f, -4.f, 194.f, 40.f);
            bp.AddBezier(194.f, 40.f, 214.f, 150.f, 214.f, 250.f, 200.f, 310.f);
            bp.AddBezier(200.f, 310.f, 182.f, 392.f, 78.f, 392.f, 46.f, 316.f);
            bp.AddBezier(46.f, 316.f, 32.f, 286.f, 8.f, 282.f, 12.f, 240.f);
            bp.AddBezier(12.f, 240.f, 18.f, 190.f, 48.f, 180.f, 62.f, 40.f);
        } else {
            bp.AddBezier(58.f, 44.f, 76.f, -4.f, 180.f, -4.f, 198.f, 44.f);
            bp.AddBezier(198.f, 44.f, 206.f, 130.f, 186.f, 190.f, 204.f, 290.f);
            bp.AddBezier(204.f, 290.f, 206.f, 396.f, 50.f, 396.f, 52.f, 290.f);
            bp.AddBezier(52.f, 290.f, 70.f, 190.f, 50.f, 130.f, 58.f, 44.f);
        }
        bp.CloseFigure();
        Frame f = given ? *given : lights();
        if (part != LampsOnly) {
        if (bas && part == All) for (int i = 2; i < kLeds; i++) glow(ledSpots()[(size_t)i].X, ledSpots()[(size_t)i].Y, 46, f[(size_t)i]);
        LinearGradientBrush skin(PointF(30, 0), PointF(210, 390), Color(255, 66, 70, 80), Color(255, 30, 32, 38));
        g->FillPath(&skin, &bp);
        Pen rim(Color(255, 92, 97, 109), 1.4f), seam(Color(255, 22, 23, 28), 2);
        g->DrawPath(&rim, &bp);
        g->DrawLine(&seam, 128.f, 6.f, 128.f, 42.f);
        g->DrawLine(&seam, 128.f, 120.f, 128.f, 132.f);
        g->DrawBezier(&seam, 59.f, 142.f, 100.f, 162.f, 156.f, 162.f, 199.f, 142.f);
        box(RectF(115, 42, 26, 78), DARK, 13);
        LinearGradientBrush roll(PointF(0, 48), PointF(0, 114), Color(255, 44, 47, 54), Color(255, 96, 101, 112));
        roll.SetWrapMode(WrapModeTileFlipY);
        { GraphicsPath wp; path(wp, RectF(119, 48, 18, 66), 9); g->FillPath(&roll, &wp); }
        for (int i = 0; i < 6; i++) g->DrawLine(&seam, 120.f, 57.f + i * 9.6f, 136.f, 57.f + i * 9.6f);
        }
        Color key(255, 80, 85, 96);
        if (bas) {
            if (part != ShellOnly) {
            Pen lp(col(f[1]), 2.6f);
            GraphicsPath wp; path(wp, RectF(116.5f, 44.5f, 23, 73), 11.5f);
            g->DrawPath(&lp, &wp);
            glow(128, 80, 30, {(uint8_t)(f[1].r / 3), (uint8_t)(f[1].g / 3), (uint8_t)(f[1].b / 3)});
            glow(128, 303, 34, f[0]);
            SolidBrush lb(col(f[0]));
            PointF tri[] = {{128, 289}, {141, 311}, {115, 311}};
            g->FillPolygon(&lb, tri, 3);
            Pen tp(col(f[0]), 5); tp.SetLineJoin(LineJoinRound); g->DrawPolygon(&tp, tri, 3);
            }
            if (part != LampsOnly) {
            box(RectF(120, 134, 16, 20), key, 5);
            box(RectF(120, 160, 16, 20), key, 5);
            box(RectF(47, 128, 12, 46), key, 6);
            box(RectF(38, 180, 12, 46), key, 6);
            box(RectF(23, 236, 12, 28), key, 6);
            }
        } else {
            box(RectF(55, 116, 9, 52), key, 4.5f);
            box(RectF(57, 174, 9, 52), key, 4.5f);
        }
        g->Restore(saved);
    }

    // ---- buttons ----
    void openPicker(uint8_t id) {
        endEdit(true);
        pickBtn = id;
        picking = armed = true;
        keyFocus = false;
        focus = -1;
        switch (prof().buttons[(size_t)layer][id].fn) {
        case FN_KEY: case FN_TURBOKEY: pickCat = 1; break;
        case FN_MEDIA: pickCat = 2; break;
        case FN_DPI: pickCat = 3; break;
        case FN_OFF: case FN_HYPERSHIFT: case FN_SCROLLMODE: case FN_PROFILE: case FN_POWER: pickCat = 4; break;
        default: pickCat = 0;
        }
        redraw();
    }
    void assign(Action a) {
        Profile& p = prof();
        Profile old = p;
        // A Hypershift button must keep its role on both layers, or releasing it would not be seen.
        bool both = a.fn == FN_HYPERSHIFT || p.buttons[0][pickBtn].fn == FN_HYPERSHIFT;
        p.buttons[(size_t)layer][pickBtn] = a;
        if (both) p.buttons[0][pickBtn] = p.buttons[1][pickBtn] = a;
        picking = false;
        focus = -1;
        if (!hasLeftClick(p)) {
            p = old;
            say(L"Not changed: one button has to stay Left click. Give another button Left click first.", false);
            return;
        }
        commit();
    }
    void buttonsPage() {
        const float k = 1.3f, ox = 540 - 128 * k, oy = 138;
        bool shift = false;
        for (auto& kv : prof().buttons[0]) shift |= kv.second.fn == FN_HYPERSHIFT;
        if (!shift) layer = 0;
        static const std::vector<uint8_t> bl = {1, 0x34, 5, 4, 0x0F, 0x0E}, br = {2, 9, 3, 0x35, 10, 0x6A, 0x60}, vl = {1, 5, 4, 0x60}, vr = {2, 9, 3, 10};
        const auto& left = model().wheel ? bl : vl;
        const auto& right = model().wheel ? br : vr;
        auto hotTag = [&](uint8_t id) { return hot >= 0 && hot < (int)lastTags.size() && lastTags[(size_t)hot] == id; };
        auto spot = [&](uint8_t id) { for (auto& s : spots()) if (s.id == id) return PointF(ox + s.x * k, oy + s.y * k); return PointF(ox, oy); };
        mouse(ox, oy, k);
        auto side = [&](const std::vector<uint8_t>& ids, bool isLeft) {
            float gap = ids.size() > 5 ? 72.f : 104.f, y0 = oy + 6 + (ids.size() > 5 ? (7 - ids.size()) * 20.f : 30.f);
            for (size_t i = 0; i < ids.size(); i++) {
                uint8_t id = ids[i];
                const ButtonDef* bd = nullptr;
                for (auto& b : model().buttons) if (b.id == id) bd = &b;
                const Action& a = prof().buttons[(size_t)layer][id];
                RectF r(isLeft ? 28.f : W - 28 - 256, y0 + i * gap, 256, 58);
                bool hv = hotTag(id), mine = a != bd->def;
                PointF s = spot(id);
                float ex = isLeft ? r.GetRight() : r.X, ey = r.Y + 29, bend = isLeft ? ex + 34 : ex - 34;
                Pen lp(hv ? accent : LINE, hv ? 2.f : 1.2f);
                PointF pts[] = {{ex, ey}, {bend, ey}, s};
                g->DrawLines(&lp, pts, 3);
                box(r, hv ? CARD2 : CARD, 12);
                if (mine) box(RectF(isLeft ? r.X : r.GetRight() - 4, r.Y + 14, 4, 30), accent, 2);
                text(bd->name, RectF(r.X + 18, r.Y + 8, 220, 18), 12, DIM);
                text(describe(a), RectF(r.X + 18, r.Y + 27, 222, 24), 15, mine ? accent : INK, true);
                add({r, [this, id] { openPicker(id); }, {}, {}, id});
            }
        };
        side(left, true);
        side(right, false);
        for (auto& s : spots()) {
            bool hv = hotTag(s.id);
            PointF p = spot(s.id);
            float r = hv ? 9.f : 6.f;
            SolidBrush o(DARK), i(hv ? accent : INK);
            g->FillEllipse(&o, p.X - r - 2, p.Y - r - 2, r * 2 + 4, r * 2 + 4);
            g->FillEllipse(&i, p.X - r, p.Y - r, r * 2, r * 2);
            uint8_t id = s.id;
            add({RectF(p.X - 13, p.Y - 13, 26, 26), [this, id] { openPicker(id); }, {}, {}, id});
        }
        if (shift) segment(540 - 170, 662, {L"Normal", L"While Hypershift is held"}, layer, [this](int i) { layer = i; redraw(); });
        else if (note.empty()) text(L"Click a label or a spot on the mouse to change what it does", RectF(240, 666, 600, 24), 12.5f, DIM, false, StringAlignmentCenter);
    }
    void picker() {
        hits.clear();                           // modal
        SolidBrush shade(Color(190, 8, 9, 11));
        g->FillRectangle(&shade, 0.f, 0.f, W, H);
        add({RectF(0, 0, W, H), [this] { picking = false; redraw(); }, {}, {}});
        RectF r(W / 2 - 340, 130, 680, 452);
        box(r, CARD, 16);
        add({r, [] {}, {}, {}});
        const ButtonDef* bd = nullptr;
        for (auto& b : model().buttons) if (b.id == pickBtn) bd = &b;
        const Action cur0 = prof().buttons[(size_t)layer][pickBtn];
        text(std::wstring(bd->name) + (layer ? L", while Hypershift is held" : L""), RectF(r.X + 28, r.Y + 18, 460, 30), 19, INK, true);
        text(L"Now: " + describe(cur0), RectF(r.X + 28, r.Y + 46, 460, 20), 13, DIM);
        chip(r.GetRight() - 28 - 84, r.Y + 22, L"Cancel", false, [this] { picking = false; redraw(); }, 84);
        RectF k(r.X + 28, r.Y + 80, r.Width - 56, 64);
        box(k, BG, 12);
        frame(k, armed ? accent : LINE, 12, armed ? 2.f : 1.f);
        text(armed ? L"Press any key or combination to use it" : L"Click here, then press a key", RectF(k.X, k.Y + 9, k.Width, 26), 15.5f, INK, true, StringAlignmentCenter);
        text(L"for example F5 or Ctrl + C", RectF(k.X, k.Y + 34, k.Width, 20), 12, DIM, false, StringAlignmentCenter);
        add({k, [this] { armed = true; keyFocus = false; redraw(); }, {}, {}});
        segment(r.X + 28, r.Y + 160, {L"Mouse", L"Keys", L"Media", L"DPI", L"Other"}, pickCat, [this](int i) { pickCat = i; redraw(); });
        float x0 = r.X + 28, x = x0, y = r.Y + 212, maxX = r.GetRight() - 28;
        auto opt = [&](const std::wstring& s, Action a) {
            float w = width(s, 13, true) + 26;
            if (x + w > maxX) { x = x0; y += 40; }
            x = chip(x, y, s, cur0 == a, [this, a] { assign(a); }, w);
        };
        if (pickCat == 0) {
            opt(L"Left click", mk(FN_MOUSE, {1})); opt(L"Right click", mk(FN_MOUSE, {2})); opt(L"Middle click", mk(FN_MOUSE, {3}));
            opt(L"Double click", mk(FN_DOUBLECLICK, {1})); opt(L"Back", mk(FN_MOUSE, {4})); opt(L"Forward", mk(FN_MOUSE, {5}));
            opt(L"Scroll up", mk(FN_MOUSE, {9})); opt(L"Scroll down", mk(FN_MOUSE, {10}));
            opt(L"Scroll left", mk(FN_TURBOMOUSE, {0x68, 0, 20})); opt(L"Scroll right", mk(FN_TURBOMOUSE, {0x69, 0, 20}));
            opt(L"Rapid left click", mk(FN_TURBOMOUSE, {1, 0, 100}));
        } else if (pickCat == 1) {
            opt(L"Ctrl", mk(FN_KEY, {0, 0xE0})); opt(L"Shift", mk(FN_KEY, {0, 0xE1})); opt(L"Alt", mk(FN_KEY, {0, 0xE2})); opt(L"Win", mk(FN_KEY, {0, 0xE3}));
            opt(L"Tab", mk(FN_KEY, {0, 0x2B})); opt(L"Esc", mk(FN_KEY, {0, 0x29})); opt(L"Copy", mk(FN_KEY, {1, 0x06})); opt(L"Paste", mk(FN_KEY, {1, 0x19}));
            opt(L"Undo", mk(FN_KEY, {1, 0x1D})); opt(L"Alt + Tab", mk(FN_KEY, {4, 0x2B})); opt(L"Show desktop", mk(FN_KEY, {8, 0x07}));
            opt(L"Screenshot area", mk(FN_KEY, {10, 0x16})); opt(L"Clipboard history", mk(FN_KEY, {8, 0x19})); opt(L"Close window", mk(FN_KEY, {4, 0x3D}));
            for (int i = 0; i < 12; i++) opt(L"F" + std::to_wstring(13 + i), mk(FN_KEY, {0, (uint8_t)(0x68 + i)}));
        } else if (pickCat == 2) {
            opt(L"Volume up", mk(FN_MEDIA, {0, 233})); opt(L"Volume down", mk(FN_MEDIA, {0, 234})); opt(L"Mute", mk(FN_MEDIA, {0, 226}));
            opt(L"Play / Pause", mk(FN_MEDIA, {0, 205})); opt(L"Next track", mk(FN_MEDIA, {0, 181})); opt(L"Previous track", mk(FN_MEDIA, {0, 182}));
            opt(L"Stop", mk(FN_MEDIA, {0, 183}));
        } else if (pickCat == 3) {
            opt(L"Next stage", mk(FN_DPI, {6})); opt(L"Previous stage", mk(FN_DPI, {7})); opt(L"Stage up", mk(FN_DPI, {1})); opt(L"Stage down", mk(FN_DPI, {2}));
            x = x0; y += 48;
            text(L"Sniper: slow down to this DPI while the button is held", RectF(x0, y, 460, 22), 12.5f, DIM);
            y += 28;
            for (int v : {100, 200, 400, 600, 800, 1200, 1600}) opt(std::to_wstring(v), mk(FN_DPI, {5, (uint8_t)(v >> 8), (uint8_t)v, (uint8_t)(v >> 8), (uint8_t)v}));
        } else {
            opt(L"Disabled", mk(FN_OFF)); opt(L"Hypershift", mk(FN_HYPERSHIFT, {1}));
            if (model().wheel) { opt(L"Switch wheel mode", mk(FN_SCROLLMODE, {1})); opt(L"Next onboard profile", mk(FN_PROFILE, {4})); }
            opt(L"Sleep PC", mk(FN_POWER, {130}));
            text(L"Hypershift: hold it and every other button can have a second function.", RectF(x0, y + 44, 560, 22), 12.5f, DIM);
        }
        Action def = bd->def;
        if (cur0 != def) chip(r.X + 28, r.GetBottom() - 50, L"Back to factory: " + describe(def), false, [this, def] { assign(def); });
    }

    // ---- lighting ----
    Rgb swatch(const Light& l, float t, int i) {
        auto dimmed = [](Rgb a, float k) { return Rgb{(uint8_t)(a.r * k), (uint8_t)(a.g * k), (uint8_t)(a.b * k)}; };
        switch (l.effect) {
        case FX_OFF: return {40, 40, 46};
        case FX_STATIC: return rgb(l.color);
        case FX_CUSTOM: return rgb(l.custom[(size_t)i % kLeds]);
        case FX_REACTIVE: return dimmed(rgb(l.color), (std::max)(0.f, 1 - t * 1.3f));
        case FX_BATTERY: if (l.stops.empty()) return t < .3f ? Rgb{255, 60, 0} : t < .6f ? Rgb{255, 190, 0} : Rgb{60, 220, 90}; break;
        case FX_STARLIGHT: {
            static const float s[] = {.1f, .9f, .15f, .4f, 1, .1f, .6f, .1f, .8f, .3f};
            Rgb a = !l.stops.empty() ? rgb(l.stops[(size_t)i % l.stops.size()].color) : l.colors == 0 ? hue(i * .37f) : l.colors == 2 && i % 2 ? rgb(l.color2) : rgb(l.color);
            return dimmed(a, s[i % 10]);
        }
        case FX_BREATH: if (!l.stops.empty()) return gradient(l.stops, 101)[(size_t)(t * 100)]; if (!l.colors) return hue(t); break;
        case FX_TIDAL: if (!l.colors && l.stops.empty()) return dimmed(hue(t < .5f ? .1f : .7f), std::fabs(std::sin(t * 6.28f))); break;
        }
        return gradient(effectStops(l), 101)[(size_t)(t * 100)];
    }
    void strip(RectF bar, const Light& l, BYTE al) {
        const int dots = l.effect == FX_STARLIGHT || l.effect == FX_CUSTOM ? 10 : 24;
        if (dots == 10) {                       // separate lights
            float dw = bar.Width / dots, d = (std::min)(dw - 2, bar.Height);
            for (int i = 0; i < dots; i++) box(RectF(bar.X + i * dw + (dw - d) / 2, bar.Y + (bar.Height - d) / 2, d, d), col(swatch(l, (i + .5f) / dots, i), al), d);
            return;
        }
        Color cs[24];
        REAL ps[24];
        for (int i = 0; i < 24; i++) { cs[i] = col(swatch(l, i / 23.f, i), al); ps[i] = i / 23.f; }
        LinearGradientBrush gb(PointF(bar.X - .5f, 0), PointF(bar.GetRight() + .5f, 0), cs[0], cs[23]);
        gb.SetInterpolationColors(cs, ps, 24);
        GraphicsPath bp;
        path(bp, bar, bar.Height / 2);
        g->FillPath(&gb, &bp);
    }
    void editPresets(const std::function<void(Config&)>& fn) { fn(cfg); eng.edit(fn); redraw(); }
    int presetIndex() { for (size_t i = 0; i < cfg.presets.size(); i++) if (cfg.presets[i].name == prof().preset) return (int)i; return -1; }
    void savePreset(bool asNew) {
        Light l = prof().light;
        int at = presetIndex();
        if (!asNew && at >= 0) { editPresets([at, l](Config& c) { if (at < (int)c.presets.size()) c.presets[(size_t)at].light = l; }); say(L"Preset \"" + prof().preset + L"\" updated.", true); return; }
        std::wstring n = uniquePresetName(cfg, L"My " + std::wstring(fxInfo(l.effect).name));
        editPresets([n, l](Config& c) { c.presets.push_back({n, l}); });
        prof().preset = n;
        prof().perZone = false;
        commit();
        showPresets = true;
        presetPage = ((int)cfg.presets.size() - 1) / 15;
        renamePreset((int)cfg.presets.size() - 1);          // type a name right away
    }
    void renamePreset(int i) {
        endEdit(true);
        std::wstring old = cfg.presets[(size_t)i].name;
        editing = 3; editText = old; editFresh = true;
        editRow = i;
        editDone = [this, old](const std::wstring& t) {
            if (t.empty() || t == old) return;
            std::wstring n = uniquePresetName(cfg, t);
            editPresets([old, n](Config& c) {
                for (auto& p : c.presets) if (p.name == old) { p.name = n; break; }
                for (auto& d : c.devices) for (auto& p : d.second.profiles) if (p.preset == old) p.preset = n;
            });
        };
        redraw();
    }
    int editRow = -1;
    void presetMenu(int i, RectF r) {
        HMENU m = CreatePopupMenu();
        AppendMenuW(m, MF_STRING, 1, L"Rename\x2026");
        AppendMenuW(m, MF_STRING, 2, L"Duplicate");
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(m, MF_STRING, 3, L"Delete");
        int id = popup(m, r);
        if (i >= (int)cfg.presets.size()) return;
        Preset p = cfg.presets[(size_t)i];
        if (id == 1) renamePreset(i);
        else if (id == 2) { p.name = uniquePresetName(cfg, p.name + L" copy"); editPresets([p](Config& c) { c.presets.push_back(p); }); }
        else if (id == 3 && MessageBoxW(h, (L"Delete the preset \"" + p.name + L"\"? This cannot be undone.").c_str(), L"RzLite", MB_OKCANCEL | MB_ICONQUESTION) == IDOK)
            editPresets([n = p.name](Config& c) {
                c.presets.erase(std::remove_if(c.presets.begin(), c.presets.end(), [&](const Preset& q) { return q.name == n; }), c.presets.end());
                for (auto& d : c.devices) for (auto& q : d.second.profiles) if (q.preset == n) q.preset.clear();
            });
    }
    void tile(RectF r, const Light& l, const std::wstring& name, bool on, bool can, std::function<void()> fn) {
        box(r, on || (isHot() && can) ? CARD2 : CARD, 12);
        if (on) frame(r, accent, 12, 2);
        strip(RectF(r.X + 14, r.Y + 10, r.Width - 28, 14), l, can ? 255 : 60);
        text(name, RectF(r.X + 6, r.Y + 29, r.Width - 12, 22), 13, can ? INK : LINE, true, StringAlignmentCenter);
        add({r, std::move(fn), {}, {}});
    }
    void gallery(float y) {
        const float tw = (PW - 4 * 10) / 5, th = 56;
        auto cell = [&](int n) { return RectF(PX + (n % 5) * (tw + 10), y + (n / 5) * (th + 8), tw, th); };
        const Light& now = cur();
        if (!showPresets) {
            int n = 0;
            for (auto& f : kFx) {
                bool can = !scope || !pcEffect(f.id);
                Light l = now;                  // keeps the user's colors, drops the fine tuning of the previous effect
                l.effect = f.id; l.stops.clear(); l.tempo = 100; l.amount = 50; l.angle = 0; l.exact = false; l.reverse = false;
                if (f.id == FX_AUDIO) l.colors = 0;
                else if (now.effect == FX_AUDIO && now.colors == 0) l.colors = 1;
                bool on = now.effect == f.id && (scope != 0) == prof().perZone && prof().preset.empty();
                if (on) l = now;
                tile(cell(n++), l, f.name, on, can, [this, l, can] {
                    if (!can) { say(L"This effect needs the whole mouse. Choose \"Whole mouse\" above first.", false); return; }
                    if (cur().effect != l.effect || !prof().preset.empty()) { cur() = l; if (!scope) prof().preset.clear(); }
                    slot = stop = 0;
                    syncColor();
                    changed();
                });
            }
            return;
        }
        int pages = ((int)cfg.presets.size() + 14) / 15;
        presetPage = (std::max)(0, (std::min)(presetPage, pages - 1));
        for (int n = 0; n < 15 && presetPage * 15 + n < (int)cfg.presets.size(); n++) {
            int i = presetPage * 15 + n;
            const Preset& p = cfg.presets[(size_t)i];
            RectF r = cell(n);
            bool on = prof().preset == p.name && !prof().perZone;
            tile(r, p.light, editing == 3 && editRow == i ? L"" : p.name, on, true, [this, i] {
                if (i >= (int)cfg.presets.size()) return;
                scope = 0;
                prof().light = cfg.presets[(size_t)i].light;
                prof().preset = cfg.presets[(size_t)i].name;
                slot = stop = 0;
                syncColor();
                changed();
            });
            if (editing == 3 && editRow == i) field(3, RectF(r.X + 6, r.Y + 28, r.Width - 12, 24), p.name, editDone);
            else {
                RectF b(r.GetRight() - 26, r.Y + 30, 22, 20);
                bool hv = isHot();
                SolidBrush d(hv ? INK : DIM);
                for (int k = 0; k < 3; k++) g->FillEllipse(&d, b.X + 4 + k * 5.5f, b.Y + 8, 3.2f, 3.2f);
                add({b, [this, i, b] { presetMenu(i, b); }, {}, {}});
            }
        }
        if (cfg.presets.empty()) text(L"No presets yet. Set up an effect and press \"Save as preset\".", RectF(PX, y + 60, PW, 30), 14, DIM, false, StringAlignmentCenter);
    }
    void colorPicker(float x, float cy) {
        RectF sv(x, cy, 196, 100);
        GraphicsPath sp; path(sp, sv, 8);
        LinearGradientBrush a(PointF(sv.X - 1, 0), PointF(sv.GetRight() + 1, 0), Color(255, 255, 255, 255), col(hue(hh)));
        g->FillPath(&a, &sp);
        LinearGradientBrush b(PointF(0, sv.Y - 1), PointF(0, sv.GetBottom() + 1), Color(0, 0, 0, 0), Color(255, 0, 0, 0));
        g->FillPath(&b, &sp);
        Pen ring(INK, 2), dk(DARK, 4);
        float px = sv.X + ss * sv.Width, py = sv.Y + (1 - vv) * sv.Height;
        g->DrawEllipse(&dk, px - 7, py - 7, 14.f, 14.f);
        g->DrawEllipse(&ring, px - 7, py - 7, 14.f, 14.f);
        add({RectF(sv.X - 8, sv.Y - 8, sv.Width + 16, sv.Height + 16), {}, [this](float a1, float b1, bool e) { ss = a1; vv = 1 - b1; editedColor() = hsv(hh, ss, vv); if (e) changed(); }, {}});
        for (int i = 0; i < 40; i++) box(RectF(x + i * 4.9f, cy + 114, 5.5f, 12), col(hue(i / 40.f)), .1f);
        float hx = x + hh * 196;
        box(RectF(hx - 5, cy + 110, 10, 20), DARK, 5);
        box(RectF(hx - 3, cy + 112, 6, 16), INK, 3);
        add({RectF(x - 8, cy + 108, 212, 24), {}, [this](float a1, float, bool e) { hh = (std::min)(a1, .9999f); if (ss < .05f) ss = 1; if (vv < .05f) vv = 1; editedColor() = hsv(hh, ss, vv); if (e) changed(); },
             [this](int d) { hh += d * .02f; hh -= std::floor(hh); editedColor() = hsv(hh, ss, vv); changed(); }});
        static const uint32_t sw[] = {0xFF0000, 0xFF6A00, 0xFFC800, 0x00FF00, 0x00FFC8, 0x0080FF, 0x7A00FF, 0xFF00A0, 0xFFFFFF, 0x000000};
        for (int i = 0; i < 10; i++) {
            RectF r(x + i * 28.2f, cy + 142, 22, 22);
            box(r, col(sw[i]), 11);
            if (isHot() || i == 9) frame(r, isHot() ? INK : LINE, 11, 1.6f);
            uint32_t c = sw[i];
            add({r, [this, c] { editedColor() = c; syncColor(); changed(); }, {}, {}});
        }
        const Light& l = cur();
        int slots = !own() && l.colors == 2 && fxInfo(l.effect).multi ? 2 : 1;
        for (int i = 0; i < slots; i++) {
            RectF w(x + 214, cy + 2 + i * 40.f, 34, 34);
            box(w, col(own() ? editedColor() : i ? l.color2 : l.color), 9);
            if (slots > 1 && slot == i) { RectF o = w; o.Inflate(3, 3); frame(o, INK, 11, 2); }
            add({w, [this, i] { if (!own()) slot = i; syncColor(); redraw(); }, {}, {}});
        }
        wchar_t hex[10];
        swprintf(hex, 10, L"%06X", editedColor());
        field(2, RectF(x + 210, cy + 106, 72, 26), hex, [this](const std::wstring& t) {
            if (t.size() == 6 && t.find_first_not_of(L"0123456789abcdefABCDEF") == std::wstring::npos) { editedColor() = (uint32_t)wcstoul(t.c_str(), nullptr, 16); syncColor(); changed(); }
        });
    }
    void gradientBar(float x, float y, float w) {
        Light& l = cur();
        RectF bar(x, y, w, 16);
        Light show = l;
        show.effect = FX_WAVE;
        strip(bar, show, 255);
        add({RectF(x - 8, y - 2, w + 16, 20), {}, [this](float t, float, bool e) {        // empty part of the bar: add a color there
            if (!e || cur().stops.size() >= 10) return;
            int at = (int)std::lround(t * 100);
            Rgb c = gradient(cur().stops, 101)[(size_t)at];
            auto& v = cur().stops;
            size_t k = 0;
            while (k < v.size() && v[k].at <= at) k++;
            v.insert(v.begin() + (ptrdiff_t)k, Stop{(uint8_t)at, (uint32_t)c.r << 16 | (uint32_t)c.g << 8 | c.b});
            stop = (int)k;
            syncColor();
            changed();
        }, {}});
        for (int i = 0; i < (int)l.stops.size(); i++) {
            float px = x + l.stops[(size_t)i].at / 100.f * w;
            bool sel = i == stop;
            PointF v[] = {{px, y + 15}, {px - 6, y + 23}, {px + 6, y + 23}};
            SolidBrush b(sel ? INK : DIM);
            g->FillPolygon(&b, v, 3);
            box(RectF(px - 7, y + 22, 14, 14), sel ? INK : DIM, 4);
            box(RectF(px - 5, y + 24, 10, 10), col(l.stops[(size_t)i].color), 3);
            add({RectF(px - 9, y + 14, 18, 24), {}, [this, i, x, w](float t, float, bool e) {
                if (i >= (int)cur().stops.size()) return;
                if (stop != i) { stop = i; syncColor(); }
                // `t` is relative to this small handle, so take the pointer position itself
                POINT p; GetCursorPos(&p); ScreenToClient(h, &p); (void)t;
                float at = (p.x / S - x) / w * 100;
                auto& v = cur().stops;
                float lo = i ? v[(size_t)i - 1].at + 1.f : 0, hi = i + 1 < (int)v.size() ? v[(size_t)i + 1].at - 1.f : 100;
                if (dragged) v[(size_t)i].at = (uint8_t)std::lround((std::max)(lo, (std::min)(hi, at)));
                if (e) changed();
            }, [this, i](int d) { auto& v = cur().stops; int lo = i ? v[(size_t)i - 1].at + 1 : 0, hi = i + 1 < (int)v.size() ? v[(size_t)i + 1].at - 1 : 100;
                stop = i; v[(size_t)i].at = (uint8_t)(std::max)(lo, (std::min)(hi, v[(size_t)i].at + d)); syncColor(); changed(); }});
        }
    }
    bool dragged = false;                       // the pointer really moved since the button went down
    static std::wstring seconds(int tenths) { return std::to_wstring(tenths / 10) + (tenths % 10 ? L"." + std::to_wstring(tenths % 10) : L"") + L" s"; }
    bool restView = false;                      // the card shows how the lights go to sleep and wake up
    ULONGLONG tryAt = 0;
    int tryWhat = 0;
    void tryRest(int what) {                    // on the mouse and in the picture at the same time
        tryWhat = tryAt && what == tryWhat ? 0 : what;
        tryAt = tryWhat ? GetTickCount64() : 0;
        eng.tryRest((int)dev, tryWhat);
        redraw();
    }
    void restOptions(float x, float y) {
        const Light& l = cur();
        const bool lamps = !scope && drawnByPc(l);
        const float vx = x + 150;
        text(L"Sleep & wake", RectF(x, y, 200, 28), 15, INK, true);
        chip(PX + PW - 96, y - 2, L"Done", false, [this] { restView = false; if (tryAt) tryRest(tryWhat); redraw(); }, 76);
        y += 44;
        static const int mins[] = {0, 1, 3, 10};
        static const wchar_t* mn[] = {L"Never", L"1 min", L"3 min", L"10 min"};
        int idle = 0;
        for (int i = 0; i < 4; i++) if (prof().idleOffMin >= mins[i]) idle = i;
        text(L"Lights off at rest", RectF(x, y, 140, 30), 13, DIM);
        float ix = vx;
        for (int i = 0; i < 4; i++) ix = chip(ix, y, mn[i], idle == i, [this, i] { prof().idleOffMin = mins[i]; commit(); }, 70, 30);
        y += 44;
        if (lamps) {
            auto line = [&](const wchar_t* name, int v, int most, int step, int what, int Light::*field) {
                text(name, RectF(x, y, 140, 27), 13, DIM);
                slider(vx + 8, y, 300, (float)v / most, [this, most, step, field](float t, bool e) { cur().*field = (int)std::lround(t * most / step) * step; if (e) changed(); },
                       [this, most, step, field](int d) { cur().*field = (std::max)(0, (std::min)(most, cur().*field + d * step)); changed(); });
                text(v ? seconds(v) : L"at once", RectF(vx + 324, y, 60, 27), 13, INK, true);
                bool on = tryAt && tryWhat == what;
                chip(vx + 394, y - 2, on ? L"Stop" : L"Try", on, [this, what] { tryRest(what); }, 66, 30);
                y += 40;
            };
            line(L"Fade out over", l.fadeOut, 600, 10, 1, &Light::fadeOut);
            line(L"Glow up over", l.glowUp, 100, 5, 2, &Light::glowUp);
            text(prof().idleOffMin ? L"These two times are saved with the preset. The lights glow up when the mouse wakes up or is moved again."
                                   : L"These two times are saved with the preset. The lights only fade out if you let them go off at rest.",
                 RectF(x, y, PW - 40, 22), 12.5f, DIM);
        } else text(l.effect == FX_OFF ? L"The lights are off." : L"This effect runs inside the mouse, which can only switch its lights on and off at once. Effects drawn by RzLite, such as Fire, can fade out and glow up.",
                    RectF(x, y, PW - 40, 44), 13, DIM, false, StringAlignmentNear, true);
        y += lamps ? 36 : 56;
        toggle(x, y, prof().dimMoving, L"Dim while the mouse moves", [this] { prof().dimMoving = !prof().dimMoving; commit(); });
    }
    void lightPage() {
        if (model().zones.empty()) { receiverPage(); return; }
        mouse(28, 138, 1.28f);
        Light& l = cur();
        const FxInfo& fi = fxInfo(l.effect);
        const bool full = !scope;
        if (l.effect == FX_CUSTOM && full) {
            for (int i = 0; i < kLeds; i++) {
                PointF p(28 + ledSpots()[(size_t)i].X * 1.28f, 138 + ledSpots()[(size_t)i].Y * 1.28f);
                bool hv = isHot();
                SolidBrush a(DARK), b(col(l.custom[(size_t)i]));
                float r = hv ? 14.f : 11.f;
                g->FillEllipse(&a, p.X - r - 2, p.Y - r - 2, r * 2 + 4, r * 2 + 4);
                g->FillEllipse(&b, p.X - r, p.Y - r, r * 2, r * 2);
                Pen w(INK, 1.5f);
                g->DrawEllipse(&w, p.X - r, p.Y - r, r * 2, r * 2);
                add({RectF(p.X - 15, p.Y - 15, 30, 30), [this, i] { cur().custom[(size_t)i] = cur().color; changed(); }, {}, {}});
            }
            text(L"Click a light to paint it", RectF(28, 646, 330, 22), 12.5f, DIM, false, StringAlignmentCenter);
        }
        std::vector<std::wstring> names{L"Whole mouse"};
        for (auto& z : model().zones) names.push_back(z.name);
        segment(PX, 84, names, scope, [this](int i) { setScope(i); });

        float y = 130;
        if (full) {
            float ex = segment(PX, y, {L"Effects", L"My presets (" + std::to_wstring(cfg.presets.size()) + L")"}, showPresets, [this](int i) { endEdit(true); showPresets = i != 0; redraw(); });
            int pages = ((int)cfg.presets.size() + 14) / 15;
            if (showPresets && pages > 1) {
                ex = chip(ex + 14, y + 2, L"<", false, [this] { presetPage--; redraw(); }, 34);
                text(std::to_wstring(presetPage + 1) + L" / " + std::to_wstring(pages), RectF(ex - 4, y + 2, 44, 32), 13, DIM, false, StringAlignmentCenter);
                chip(ex + 42, y + 2, L">", false, [this] { presetPage++; redraw(); }, 34);
            }
            int at = presetIndex();
            bool edited = at >= 0 && cfg.presets[(size_t)at].light != l;
            float bx = PX + PW - 136;
            chip(bx, y + 2, L"Save as preset", false, [this] { savePreset(true); }, 136);
            if (edited) chip(bx - 128, y + 2, L"Save changes", true, [this] { savePreset(false); }, 120);
        }
        y += 44;
        gallery(y);
        y += 3 * 64 + 4;

        // options of the selected effect only
        const float ch = 312, x = PX + 20, cy = y + 14, right = PX + 330, rw = PW - 350;
        card(y, ch, nullptr);
        if (restView) { restOptions(x, cy); return; }
        bool isOwn = own(), plainColor = fi.color && !(fi.multi && l.colors == 0);
        if (isOwn || plainColor) colorPicker(x, cy);
        else {
            const wchar_t* t = l.effect == FX_FIREPLACE ? L"A log fire that burns slowly: glowing embers at the palm, warmth drifting forward, no flicker." : l.effect == FX_FIRE ? L"Synapse's Fire, frame by frame: fast flames that rise from the palm end." : l.effect == FX_OFF ? L"All lights stay dark." :
                l.effect == FX_BATTERY ? L"The underglow fills up like a gauge, from red to green." : l.effect == FX_AUDIO ? L"The whole mouse follows the volume of whatever the PC is playing: green, yellow, red." :
                fi.multi ? L"A new random color each time." : L"Runs through all colors.";
            text(t, RectF(x, cy + 6, 280, 80), 13.5f, DIM, false, StringAlignmentNear, true);
        }
        float ry = cy;
        if (fi.multi || (fi.grad && full)) {
            std::vector<std::wstring> o;
            if (fi.multi) o = {l.effect == FX_AUDIO ? L"Classic" : L"Random", L"One", L"Two"}; else o = {L"Original colors"};
            if (fi.grad && full) o.push_back(fi.multi ? L"Own" : L"Own colors");
            int ownAt = fi.grad && full ? (int)o.size() - 1 : -1;
            bool multi = fi.multi;
            segment(right, ry, o, isOwn ? ownAt : multi ? l.colors : 0, [this, ownAt, multi](int i) {
                Light& q = cur();
                if (i == ownAt) { if (q.stops.empty()) { q.stops = q.effect == FX_STARLIGHT || q.effect == FX_BREATH ? std::vector<Stop>{{0, q.color}, {100, q.color2}} : effectStops(q); if (q.stops.size() > 10) q.stops.resize(10); } }
                else { q.stops.clear(); if (multi) q.colors = (uint8_t)i; }
                slot = stop = 0;
                syncColor();
                changed();
            });
            ry += 48;
        }
        if (isOwn) {
            gradientBar(right + 6, ry, rw - 100);
            if (l.stops.size() > 2) chip(right + rw - 82, ry, L"Remove", false, [this] { auto& v = cur().stops; if (stop < (int)v.size()) v.erase(v.begin() + stop); stop = 0; syncColor(); changed(); }, 82, 28);
            else text(L"Click to add", RectF(right + rw - 82, ry, 82, 20), 12, DIM, false, StringAlignmentFar);
            ry += 46;
        }
        auto line = [&](const wchar_t* name, const std::wstring& value, float t, std::function<void(float, bool)> fn, std::function<void(int)> st1) {
            text(name, RectF(right, ry, 86, 27), 13, DIM);
            slider(right + 92, ry, rw - 150, t, std::move(fn), std::move(st1));
            text(value, RectF(right + rw - 48, ry, 48, 27), 13, INK, true, StringAlignmentFar);
            ry += 32;
        };
        if (fi.speed && full)
            line(L"Speed", std::to_wstring(l.tempo) + L"%", std::log(l.tempo / 25.f) / std::log(16.f),
                 [this](float t, bool e) { int v = (int)std::lround(25 * std::pow(16.f, t) / 5) * 5; cur().tempo = std::abs(v - 100) < 8 ? 100 : v; if (e) changed(); }, [this](int d) { cur().tempo += d * 5; changed(); });
        else if (l.effect == FX_REACTIVE || (fi.id == FX_WAVE && !full)) {
            bool re = l.effect == FX_REACTIVE;
            text(re ? L"Fade" : L"Speed", RectF(right, ry, 60, 36), 13, DIM);
            segment(right + 60, ry, {re ? L"Long" : L"Slow", L"Medium", re ? L"Short" : L"Fast"}, l.speed - 1, [this](int i) { cur().speed = (uint8_t)(i + 1); changed(); });
            ry += 44;
        }
        if (fi.amount && full)
            line(fi.amount, std::to_wstring(l.amount * 2) + L"%", l.amount / 100.f, [this](float t, bool e) { int v = (std::max)(1, (int)std::lround(t * 100)); cur().amount = std::abs(v - 50) < 4 ? 50 : v; if (e) changed(); },
                 [this](int d) { cur().amount += d; changed(); });
        if (fi.arrows && full) {
            text(L"Direction", RectF(right, ry, 86, 32), 13, DIM);
            static const wchar_t* ar[] = {L"\x2192", L"\x2193", L"\x2190", L"\x2191"};       // right, back, left, front
            float ax = right + 86;
            for (int i = 0; i < 4; i++) ax = chip(ax, ry, ar[i], (l.angle + 45) / 90 % 4 == i, [this, i] { cur().angle = i * 90; changed(); }, 40, 30);
            ry += 38;
        }
        if (fi.id == FX_WHEEL || (fi.id == FX_WAVE && !full)) { toggle(right, ry + 4, l.reverse, L"Reverse direction", [this] { cur().reverse = !cur().reverse; changed(); }); ry += 34; }
        if (full && !isOwn && l.tempo == 100 && (l.effect == FX_WAVE || l.effect == FX_SPECTRUM || l.effect == FX_BREATH))
            toggle(right, ry + 4, l.exact, L"Draw it exactly like Synapse", [this] { cur().exact = !cur().exact; changed(); });

        float by = y + ch - 90;
        Pen lp(CARD2, 1);
        g->DrawLine(&lp, PX + 20, by - 6, PX + PW - 20, by - 6);
        text(L"Brightness", RectF(x, by, 90, 27), 13, DIM);
        slider(x + 82, by, 150, l.brightness / 255.f, [this](float t, bool e) { cur().brightness = (uint8_t)std::lround(t * 255); if (e) changed(); },
               [this](int d) { cur().brightness = (uint8_t)(std::max)(0, (std::min)(255, cur().brightness + d * 13)); changed(); });
        text(std::to_wstring((int)std::lround(l.brightness / 2.55f)) + L"%", RectF(x + 246, by, 44, 27), 13, INK, true);
        const bool lamps = full && drawnByPc(l);
        text(L"Sleep & wake", RectF(right, by, 120, 27), 13, INK, true);
        std::wstring sum = prof().idleOffMin ? L"Off after " + std::to_wstring(prof().idleOffMin) + L" min of rest" : L"Lights stay on at rest";
        if (lamps && prof().idleOffMin) sum += L", glows up in " + seconds(l.glowUp);
        text(sum, RectF(right, by + 26, rw - 80, 22), 12.5f, DIM);
        chip(right + rw - 66, by + 4, L"Edit", false, [this] { restView = true; redraw(); }, 66);
        text(full && drawnByPc(l) ? L"Drawn by RzLite. Without it: " + std::wstring(fxInfo(firmwareVersion(l).effect).name) + L"."
                                  : L"Runs inside the mouse, saves battery.",
             RectF(x, by + 38, 300, 22), 12, DIM);
    }
    void receiverPage() {
        mouse(28, 138, 1.28f);
        card(138, 262, L"Lights on the receiver");
        text(L"The Viper itself has no lights. Choose what the three on its receiver show.", RectF(PX + 20, 176, PW - 40, 22), 13, DIM);
        for (int i = 0; i < 3; i++) {
            float y = 212 + i * 58.f;
            SolidBrush b(accent);
            for (int k = 0; k < 3; k++) { SolidBrush d(k == i ? accent : LINE); g->FillEllipse(&d, PX + 24 + k * 16.f, y + 13, 10.f, 10.f); }
            segment(PX + 96, y, {L"Battery level", L"Connection quality", L"Polling rate"}, prof().leds[(size_t)i] - 1, [this, i](int k) { prof().leds[(size_t)i] = (uint8_t)(k + 1); commit(); });
        }
    }

    // ---- performance ----
    void perfPage() {
        mouse(28, 138, 1.28f);
        Profile& p = prof();
        const DevStatus& s = st();
        float y = 84, x = PX + 20;
        int active = p.dpiActive;               // the stage the mouse is really on, its own button can change it
        if (s.online && s.dpi && p.dpi[(size_t)active] != s.dpi) for (size_t i = 0; i < p.dpi.size(); i++) if (p.dpi[i] == s.dpi) { active = (int)i; break; }
        card(y, 184, L"Sensitivity (DPI)");
        float tw = (PW - 40 - 4 * 10) / 5;
        for (size_t i = 0; i < 5; i++) {
            RectF r(x + i * (tw + 10), y + 46, tw, 58);
            if (i < p.dpi.size()) {
                bool on = (int)i == active;
                box(r, on ? accent : isHot() ? LINE : CARD2, 10);
                text(std::to_wstring(p.dpi[i]), RectF(r.X, r.Y + 6, tw, 30), 20, on ? DARK : INK, true, StringAlignmentCenter);
                text(on ? L"in use" : L"stage " + std::to_wstring(i + 1), RectF(r.X, r.Y + 34, tw, 18), 11.5f, on ? DARK : DIM, false, StringAlignmentCenter);
                add({r, [this, i] { prof().dpiActive = (int)i; snap.dev[dev].dpi = prof().dpi[i]; commit(true); }, {}, {}});
            } else if (i == p.dpi.size()) {
                frame(r, isHot() ? INK : LINE, 10, 1.4f);
                text(L"+ Add", r, 13, DIM, true, StringAlignmentCenter);
                add({r, [this] { prof().dpi.push_back((std::min)(model().maxDpi, prof().dpi.back() * 2)); commit(); }, {}, {}});
            }
        }
        float span = std::log(model().maxDpi / 100.f);
        size_t a = (size_t)active;
        auto setDpi = [this, a](int v, bool e) {
            if (a >= prof().dpi.size()) return;
            prof().dpi[a] = (std::max)(100, (std::min)(model().maxDpi, v));
            prof().dpiActive = (int)a;
            snap.dev[dev].dpi = prof().dpi[a];
            if (e) commit(true);
        };
        slider(x + 4, y + 128, 390, std::log(p.dpi[a] / 100.f) / span, [setDpi, span](float t, bool e) { setDpi((int)std::lround(100 * std::exp(t * span) / 50) * 50, e); },
               [setDpi, v = p.dpi[a]](int d) { setDpi(v + d * 50, true); });
        field(10, RectF(x + 420, y + 126, 90, 32), std::to_wstring(p.dpi[a]), [setDpi](const std::wstring& t) { int v = _wtoi(t.c_str()); if (v > 0) setDpi(v, true); });
        if (p.dpi.size() > 1) chip(x + 522, y + 126, L"Remove", false, [this, a] {
            Profile& q = prof();
            q.dpi.erase(q.dpi.begin() + (ptrdiff_t)a);
            q.dpiActive = (std::max)(0, (std::min)((int)a, (int)q.dpi.size() - 1));
            snap.dev[dev].dpi = q.dpi[(size_t)q.dpiActive];
            commit(true);
        });

        y += 196;
        float ph = p.autoRate ? 262.f : 146.f;
        card(y, ph, L"Polling rate");
        segment(x + 128, y + 12, {L"Always the same", L"Automatic for games"}, p.autoRate, [this](int i) {
            Profile& q = prof();
            if (i && !q.autoRate) { q.gameRate = (std::max)(q.rate, 1000); if (q.rate >= 1000) q.rate = 125; }
            if (!i && q.autoRate) q.rate = q.gameRate;
            q.autoRate = i != 0;
            commit();
        });
        auto rates = [&](float ry, int now, std::function<void(int)> fn) { float cx = x + 128; for (int r : model().rates) cx = chip(cx, ry, std::to_wstring(r) + (r == 125 || model().rates.size() < 5 ? L" Hz" : L""), now == r, [fn, r] { fn(r); }); };
        float ry = y + 60;
        if (!p.autoRate) {
            text(L"Reports per second", RectF(x, ry, 124, 32), 13, DIM);
            rates(ry, p.rate, [this](int r) { prof().rate = r; commit(); });
        } else {
            text(L"In games", RectF(x, ry, 124, 32), 13, DIM);
            rates(ry, p.gameRate, [this](int r) { prof().gameRate = r; commit(); });
            text(L"Everything else", RectF(x, ry + 40, 124, 32), 13, DIM);
            rates(ry + 40, p.rate, [this](int r) { prof().rate = r; commit(); });
            text(L"What is a game", RectF(x, ry + 80, 124, 32), 13, DIM);
            toggle(x + 128, ry + 85, cfg.fullscreenIsGame, L"Any full-screen program", [this] { bool v = !cfg.fullscreenIsGame; eng.edit([v](Config& c) { c.fullscreenIsGame = v; }); });
            float gx = x + 128;
            size_t shown = 0;
            for (auto& e : cfg.games) {
                std::wstring n = e.size() > 4 ? e.substr(0, e.size() - 4) : e;
                float w = width(n, 12.5f) + 40;
                if (gx + w > PX + PW - 190) break;
                RectF r(gx, ry + 120, w, 28);
                box(r, isHot() ? LINE : CARD2, 14);
                text(n + L"   \x00D7", r, 12.5f, INK, false, StringAlignmentCenter);
                std::wstring ex = e;
                add({r, [this, ex] { eng.edit([ex](Config& c) { c.games.erase(std::remove(c.games.begin(), c.games.end(), ex), c.games.end()); }); }, {}, {}});
                gx += w + 6;
                shown++;
            }
            std::wstring more = cfg.games.size() > shown ? L"Games (" + std::to_wstring(cfg.games.size()) + L")\x2026" : L"+ Add a program";
            RectF r(gx, ry + 118, width(more, 13, true) + 26, 32);
            chip(r.X, r.Y, more, false, [this, r] { gameMenu(r); }, r.Width);
        }
        float my = y + ph - 40;
        std::wstring nowt = !s.online ? L"The mouse is asleep." : L"Right now: " + std::to_wstring(s.rate ? s.rate : p.rate) + L" Hz" +
            (p.autoRate ? snap.game ? L", game in front" : L", no game in front" : L"");
        text(nowt, RectF(x, my, 280, 26), 13, INK, true);
        text(measured ? L"Measured while moving: " + std::to_wstring(measured) + L" Hz" : L"Move the mouse here in circles to measure it",
             RectF(x + 290, my, PW - 330, 26), 13, measured ? GOOD : DIM, false, StringAlignmentFar);

        y += ph + 12;
        if (!model().wheel) return;
        card(y, 92, nullptr);
        text(L"Wheel", RectF(x, y + 10, 80, 36), 15, INK, true);
        bool fs = s.freeSpin >= 0 ? s.freeSpin == 1 : p.scrollFree == 1;
        segment(x + 128, y + 10, {L"Tactile", L"Free spin"}, fs, [this](int i) { prof().scrollFree = i; snap.dev[dev].freeSpin = i; commit(true); });
        toggle(x + 128, y + 58, p.smartReel, L"Free spin on a fast flick", [this] { prof().smartReel ^= 1; commit(); });
        toggle(x + 370, y + 58, p.accel, L"Scroll acceleration", [this] { prof().accel ^= 1; commit(); });
    }
    void gameMenu(RectF r) {
        auto apps = openApps();
        HMENU m = CreatePopupMenu();
        for (size_t i = 0; i < apps.size(); i++) {
            bool in = std::find(cfg.games.begin(), cfg.games.end(), apps[i].exe) != cfg.games.end();
            std::wstring t = apps[i].title.substr(0, 50) + L"\t" + apps[i].exe;
            AppendMenuW(m, MF_STRING | (in ? MF_CHECKED : 0), 100 + i, t.c_str());
        }
        if (apps.empty()) AppendMenuW(m, MF_STRING | MF_GRAYED, 0, L"No other programs are open");
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(m, MF_STRING, 1, L"Choose a program file\x2026");
        if (!cfg.games.empty()) {
            HMENU sub = CreatePopupMenu();
            for (size_t i = 0; i < cfg.games.size() && i < 400; i++) AppendMenuW(sub, MF_STRING, 1000 + i, cfg.games[i].c_str());
            AppendMenuW(m, MF_POPUP, (UINT_PTR)sub, L"Remove");
        }
        int id = popup(m, r);
        std::wstring exe;
        if (id >= 1000 && id - 1000 < (int)cfg.games.size()) {
            exe = cfg.games[(size_t)id - 1000];
            eng.edit([exe](Config& c) { c.games.erase(std::remove(c.games.begin(), c.games.end(), exe), c.games.end()); });
            return;
        }
        if (id >= 100 && id - 100 < (int)apps.size()) exe = apps[(size_t)id - 100].exe;
        else if (id == 1) {
            IFileOpenDialog* d = nullptr;
            HRESULT co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
            if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&d)))) {
                COMDLG_FILTERSPEC f{L"Programs", L"*.exe"};
                d->SetFileTypes(1, &f);
                IShellItem* it = nullptr;
                PWSTR path0 = nullptr;
                if (SUCCEEDED(d->Show(h)) && SUCCEEDED(d->GetResult(&it))) {
                    if (SUCCEEDED(it->GetDisplayName(SIGDN_FILESYSPATH, &path0))) { exe = path0; CoTaskMemFree(path0); }
                    it->Release();
                }
                d->Release();
            }
            if (SUCCEEDED(co)) CoUninitialize();
            exe.erase(0, exe.find_last_of(L'\\') + 1);
            std::transform(exe.begin(), exe.end(), exe.begin(), towlower);
        }
        if (!exe.empty()) eng.edit([exe](Config& c) {
            auto it = std::find(c.games.begin(), c.games.end(), exe);
            if (it != c.games.end()) c.games.erase(it); else c.games.push_back(exe);
        });
    }
    void listenRaw(bool on) {
        measured = winCount = 0;
        if (raw == on || !h) return;
        if (on && owner.rawInput) owner.rawInput(true);
        RAWINPUTDEVICE r{1, 2, (DWORD)(on ? 0 : RIDEV_REMOVE), on ? h : nullptr};
        if (RegisterRawInputDevices(&r, 1, sizeof r)) raw = on;
        if (!on && owner.rawInput) owner.rawInput(false);
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        qpf = f.QuadPart;
    }
    void onRaw(HRAWINPUT hr) {
        RAWINPUTHEADER hd;
        UINT n = sizeof hd;
        if (GetRawInputData(hr, RID_HEADER, &hd, &n, sizeof hd) == (UINT)-1) return;
        auto it = rawPid.find(hd.hDevice);
        if (it == rawPid.end()) {
            wchar_t name[300] = L"";
            UINT len = 300;
            GetRawInputDeviceInfoW(hd.hDevice, RIDI_DEVICENAME, name, &len);
            _wcslwr_s(name);
            const wchar_t* p = wcsstr(name, L"vid_1532&pid_");
            it = rawPid.emplace(hd.hDevice, p ? (int)wcstol(p + 13, nullptr, 16) : 0).first;
        }
        if (it->second != model().pidWired && it->second != model().pidDongle) return;
        LARGE_INTEGER t;
        QueryPerformanceCounter(&t);
        if (!winCount || t.QuadPart - winStart > qpf) { winStart = t.QuadPart; winCount = 1; return; }
        winCount++;
        double sec = (double)(t.QuadPart - winStart) / qpf;
        if (sec < .5) return;
        int hz = (int)std::lround((winCount - 1) / sec);
        winCount = 0;
        eng.mouseUsed((int)dev);
        ULONGLONG now = GetTickCount64();
        // Slow movement sends fewer reports, so keep the best recent value.
        if (hz > measured || now - measuredAt > 2500) { measured = hz; measuredAt = now; redraw(); }
    }

    // ---- battery ----
    std::vector<BatteryUse> uses;
    size_t usesDev = ~(size_t)0;
    ULONGLONG usesAt = 0;
    void loadUses() {
        ULONGLONG now = GetTickCount64();
        if (usesDev == dev && now - usesAt < 60000) return;
        usesDev = dev;
        usesAt = now;
        uses = summarizeBattery(eng.batteryHistory(30), model().key);
        std::sort(uses.begin(), uses.end(), [](const BatteryUse& a, const BatteryUse& b) { return a.awakeHours > b.awakeHours; });
    }
    void batteryPage() {
        mouse(28, 138, 1.28f);
        Profile& p = prof();
        const DevStatus& s = st();
        float x = PX + 20, y = 138;
        card(y, 128, nullptr);
        text(s.battery < 0 ? L"--" : std::to_wstring(s.battery) + L"%", RectF(x, y + 14, 180, 60), 46, s.battery >= 0 && s.battery <= 15 ? WARN : INK, true);
        text(s.battery < 0 ? L"Known once the mouse wakes up" : !s.online ? L"Last known, before it went to sleep" : s.charging ? L"Charging" : s.wired ? L"On cable" : L"On battery", RectF(x, y + 78, 260, 26), 13.5f, s.charging ? GOOD : DIM);
        RectF b(PX + PW - 300, y + 34, 270, 56);
        frame(b, LINE, 14, 2);
        box(RectF(b.GetRight() + 3, b.Y + 17, 6, 22), LINE, 3);
        if (s.battery >= 0) box(RectF(b.X + 6, b.Y + 6, (std::max)(12.f, (b.Width - 12) * s.battery / 100.f), 44), s.battery <= 15 ? WARN : s.charging ? GOOD : accent, 9);
        y += 140;
        const bool lamps = !model().zones.empty();
        bool eco = p.autoRate && p.rate <= 125 && p.sleepSec <= 120 && (!lamps || (p.idleOffMin == 1 && p.dimMoving));
        card(y, 118, L"Battery saver");
        text(std::wstring(lamps ? L"Same effect, but: soft light while you move the mouse, burning down to dark within a minute of rest. " : L"") + L"125 Hz outside games, full speed in games. Sleeps after 2 minutes.",
             RectF(x, y + 42, PW - 170, 44), 13, DIM, false, StringAlignmentNear, true);
        toggle(PX + PW - 108, y + 48, eco, eco ? L"On" : L"Off", [this, eco] {
            Profile& q = prof();
            if (eco) { q.rate = q.gameRate; q.autoRate = false; q.idleOffMin = 0; q.dimMoving = false; q.sleepSec = 300; }
            else { q.gameRate = (std::max)(q.autoRate ? q.gameRate : q.rate, 1000); q.autoRate = true; q.rate = 125; if (!model().zones.empty()) { q.idleOffMin = 1; q.dimMoving = true; } q.sleepSec = (std::min)(q.sleepSec, 120); }
            commit();
        });
        y += 130;
        card(y, 146, L"Details");
        text(L"Sleep when idle for", RectF(x, y + 50, 150, 27), 13, DIM);
        slider(x + 170, y + 50, 330, (p.sleepSec / 60 - 1) / 14.f, [this](float t, bool e) { prof().sleepSec = 60 * (1 + (int)std::lround(t * 14)); if (e) commit(); }, [this](int d) { prof().sleepSec += 60 * d; commit(); });
        text(std::to_wstring(p.sleepSec / 60) + L" min", RectF(x + 524, y + 50, 100, 27), 13, INK, true);
        text(L"Dim to save power at", RectF(x, y + 94, 150, 27), 13, DIM);
        slider(x + 170, y + 94, 330, (p.lowPct - 5) / 95.f, [this](float t, bool e) { prof().lowPct = 5 + 5 * (int)std::lround(t * 19); if (e) commit(); }, [this](int d) { prof().lowPct += 5 * d; commit(); });
        text(L"below " + std::to_wstring(p.lowPct) + L"%", RectF(x + 524, y + 94, 100, 27), 13, INK, true);
        y += 158;
        loadUses();
        card(y, 122, L"Measured battery life");
        if (uses.empty()) text(L"RzLite is now keeping a record. Numbers appear after about two hours of use.", RectF(x, y + 42, PW - 40, 24), 13, DIM);
        for (size_t i = 0; i < uses.size() && i < 3; i++) {
            const BatteryUse& u = uses[i];
            float ry = y + 40 + 25 * i;
            wchar_t t[120];
            if (u.reliable()) swprintf_s(t, L"about %.0f hours of use per charge", 100 / u.perHour());
            else wcscpy_s(t, L"still measuring");
            text(fromUtf8(u.profile), RectF(x, ry, 190, 24), 13, INK, true);
            text(t, RectF(x + 200, ry, 250, 24), 13, u.reliable() ? INK : DIM);
            swprintf_s(t, L"%.1f h measured", u.awakeHours);
            text(t, RectF(x + 460, ry, 160, 24), 13, DIM);
        }
    }

    // ---- settings ----
    void copySetup() {                          // the block most MCP clients expect in their settings
        wchar_t p[MAX_PATH];
        GetModuleFileNameW(nullptr, p, MAX_PATH);
        std::wstring e;
        for (wchar_t c : std::wstring(p)) { if (c == L'\\') e += c; e += c; }
        std::wstring s = L"{\n  \"mcpServers\": {\n    \"rzlite\": {\n      \"command\": \"" + e + L"\",\n      \"args\": [\"--mcp\"]\n    }\n  }\n}\n";
        bool ok = false;
        if (OpenClipboard(h)) {
            EmptyClipboard();
            if (HGLOBAL g1 = GlobalAlloc(GMEM_MOVEABLE, (s.size() + 1) * 2)) {
                memcpy(GlobalLock(g1), s.c_str(), (s.size() + 1) * 2);
                GlobalUnlock(g1);
                ok = SetClipboardData(CF_UNICODETEXT, g1) != nullptr;
                if (!ok) GlobalFree(g1);
            }
            CloseClipboard();
        }
        say(ok ? L"Copied. Paste it into the MCP settings of your agent." : L"The clipboard is busy, try again.", ok);
    }
    void settingsPage() {
        float x = 28, w = W - 56, y = 138;
        box(RectF(x, y, w, 186), CARD, 12);
        toggle(x + 20, y + 142, cfg.agents, L"Let AI agents control the mice (MCP server, only on this PC)", [this] { bool v = !cfg.agents; eng.edit([v](Config& c) { c.agents = v; }); });
        chip(x + w - 200, y + 137, L"Copy agent setup", false, [this] { copySetup(); }, 180, 34);
        bool as = autostartEnabled();
        toggle(x + 20, y + 22, as, L"Start with Windows, hidden in the tray", [this, as] { if (!setAutostart(!as)) say(L"Windows refused to change the startup entry.", false); redraw(); });
        toggle(x + 20, y + 62, cfg.lowBatteryAlert, L"Tell me when a mouse battery is low", [this] { bool v = !cfg.lowBatteryAlert; eng.edit([v](Config& c) { c.lowBatteryAlert = v; }); });
        text(L"Alert at", RectF(x + 70, y + 102, 70, 27), 13, DIM);
        slider(x + 140, y + 102, 300, (cfg.alertPct - 5) / 45.f,
               [this](float t, bool e) { cfg.alertPct = 5 + (int)std::lround(t * 45); if (e) { int v = cfg.alertPct; eng.edit([v](Config& c) { c.alertPct = v; }); } },
               [this](int d) { int v = (std::max)(5, (std::min)(50, cfg.alertPct + d)); eng.edit([v](Config& c) { c.alertPct = v; }); });
        text(std::to_wstring(cfg.alertPct) + L"%", RectF(x + 460, y + 102, 60, 27), 13, INK, true);
        y += 200;
        box(RectF(x, y, w, 170), CARD, 12);
        text(L"Razer Synapse", RectF(x + 20, y + 14, 300, 26), 15, INK, true);
        text(L"Copy your Synapse profiles for the selected mouse: buttons, lighting, DPI, polling rate and wheel. Synapse does not need to run and is not changed.",
             RectF(x + 20, y + 44, w - 280, 44), 13, DIM, false, StringAlignmentNear, true);
        chip(x + w - 220, y + 44, L"Import profiles", false, [this] { if (dc()) importFromSynapse(); else say(L"Connect and wake the mouse first.", false); }, 200, 36);
        text(snap.synapse ? L"Synapse is running and also controls these mice, so the two overwrite each other. Exit it from its tray icon and turn off its startup entry."
                          : L"Synapse is not running. RzLite has the mice to itself.",
             RectF(x + 20, y + 98, w - 40, 24), 13, snap.synapse ? WARN : GOOD);
        text(L"Other Razer hardware, such as keyboards, still needs Synapse.", RectF(x + 20, y + 128, w - 40, 24), 12.5f, DIM);
    }

    // ---- painting ----
    void pickAccent() {
        uint32_t c = 0x35C2D1;
        if (dc() && !model().zones.empty()) {
            const Light& l = prof().perZone ? prof().zones[model().zones[0].id] : prof().light;
            if (!prof().perZone && !l.stops.empty()) { for (auto& q : l.stops) if (q.color) { c = q.color; break; } }
            else if (l.effect == FX_FIRE || l.effect == FX_FIREPLACE) c = 0xFF8A2A;
            else if (fxInfo(l.effect).color && l.effect != FX_CUSTOM && l.colors) c = l.color;
        }
        float r = (c >> 16 & 255) / 255.f, g1 = (c >> 8 & 255) / 255.f, b = (c & 255) / 255.f;
        { float m = .3f * r + .59f * g1 + .11f * b; r += (m - r) * .28f; g1 += (m - g1) * .28f; b += (m - b) * .28f; }      // take the edge off pure LED colors
        for (int i = 0; i < 40 && .3f * r + .59f * g1 + .11f * b < .5f; i++) { r += (1 - r) * .06f; g1 += (1 - g1) * .06f; b += (1 - b) * .06f; }   // stay readable
        accent = Color(255, (BYTE)(r * 255), (BYTE)(g1 * 255), (BYTE)(b * 255));
    }
    void setup(Graphics& gr) {
        g = &gr;
        gr.SetSmoothingMode(SmoothingModeAntiAlias);
        gr.SetPixelOffsetMode(PixelOffsetModeHalf);
        gr.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);
        gr.ScaleTransform(S, S);
    }
    void render() {
        Graphics gr(mem);
        setup(gr);
        gr.Clear(BG);
        pickAccent();
        lastTags.clear();
        for (auto& x : hits) lastTags.push_back(x.tag);
        hits.clear();
        topBar();
        if (page == P_SETTINGS) settingsPage();
        else if (!dc()) {
            const DevStatus& s = st();
            picking = false;
            text(s.present ? L"Waiting for the mouse" : L"This mouse is not connected", RectF(0, 300, W, 40), 24, INK, true, StringAlignmentCenter);
            text(s.present ? L"Move it to wake it up. RzLite then takes over the settings you already have." : L"Plug in its receiver or cable. Its settings appear here on their own.",
                 RectF(0, 344, W, 26), 14, DIM, false, StringAlignmentCenter);
        } else if (page == P_BUTTONS) buttonsPage();
        else if (page == P_LIGHT) lightPage();
        else if (page == P_PERF) perfPage();
        else batteryPage();
        bool warn = note.empty() || !noteGood;
        std::wstring foot = !note.empty() ? note : snap.saveFailed ? L"Could not write RzLite.ini. Settings are in the mouse but not on disk."
            : snap.synapse && page != P_SETTINGS ? L"Razer Synapse is running and may overwrite these settings. Open Settings for details." : L"";
        if (!foot.empty() && !picking) text(foot, RectF(28, H - 36, W - 56, 24), 13, warn ? WARN : GOOD, true, StringAlignmentCenter);
        if (picking) picker();
        g = nullptr;
    }
    // Preview: shell kept as a premultiplied bitmap, glows blended by hand. Far cheaper than GDI+ gradients.
    std::vector<uint32_t> shell, canvas;
    SIZE shellSize{};
    void buildShell(int w, int ht, float y0) {
        shellSize = {w, ht};
        shell.assign((size_t)w * ht, 0);
        Bitmap b(w, ht, w * 4, PixelFormat32bppPARGB, (BYTE*)shell.data());
        Graphics gr(&b);
        setup(gr);
        gr.ResetTransform();
        gr.TranslateTransform(0, -y0 * S);
        gr.ScaleTransform(S, S);
        mouse(28, 138, 1.28f, ShellOnly);
        g = nullptr;
    }
    void animate() {
        if (tryAt && restPreview((GetTickCount64() - tryAt) / 1000.f, prof().light, tryWhat == 2) < 0) { tryAt = 0; redraw(); }
        if (dirty || !mem || IsIconic(h) || GetForegroundWindow() != h) return;
        const RectF r(0, 130, PX - 8, 556);
        const int w = (int)(r.Width * S), ht = (int)(r.Height * S), top = (int)(r.Y * S);
        if (shellSize.cx != w || shellSize.cy != ht) buildShell(w, ht, top / S);
        const uint32_t bg = (uint32_t)BG.GetValue();
        canvas.assign((size_t)w * ht, bg);
        Frame f = lights();
        for (int i = 2; i < kLeds; i++) {
            Rgb c = f[(size_t)i];
            int m = (std::max)({c.r, c.g, c.b});
            if (m < 8) continue;
            const float peak = (float)(std::min)(255, 60 + m * 3 / 4), R = 46 * 1.28f * S;
            const float cx = (28 + ledSpots()[(size_t)i].X * 1.28f) * S, cy = (138 + ledSpots()[(size_t)i].Y * 1.28f) * S - top;
            for (int y = (std::max)(0, (int)(cy - R)); y < (std::min)(ht, (int)(cy + R) + 1); y++) {
                float half = R * R - (y - cy) * (y - cy);
                if (half <= 0) continue;
                half = std::sqrt(half);
                uint32_t* row = &canvas[(size_t)y * w];
                for (int x = (std::max)(0, (int)(cx - half)); x < (std::min)(w, (int)(cx + half) + 1); x++) {
                    if (shell[(size_t)y * w + x] >> 24 == 255) continue;        // hidden behind the mouse
                    float d = std::sqrt((x - cx) * (x - cx) + (y - cy) * (y - cy)) / R, a0 = (1 - d) / .88f;
                    if (a0 <= 0) continue;
                    int a = (int)(peak * (a0 > 1 ? 1 : a0)), ia = 255 - a;
                    uint32_t p = row[x];
                    row[x] = 0xFF000000u | (((p >> 16 & 255) * ia + c.r * a) / 255) << 16 | (((p >> 8 & 255) * ia + c.g * a) / 255) << 8 | ((p & 255) * ia + c.b * a) / 255;
                }
            }
        }
        for (size_t i = 0; i < canvas.size(); i++) {
            uint32_t t = shell[i], a = t >> 24;
            if (!a) continue;
            uint32_t p = canvas[i], ia = 255 - a;
            canvas[i] = a == 255 ? t : 0xFF000000u | ((t >> 16 & 255) + (p >> 16 & 255) * ia / 255) << 16 | ((t >> 8 & 255) + (p >> 8 & 255) * ia / 255) << 8 | ((t & 255) + (p & 255) * ia / 255);
        }
        BITMAPINFO bi{};
        bi.bmiHeader = {sizeof(BITMAPINFOHEADER), w, -ht, 1, 32, BI_RGB, 0, 0, 0, 0, 0};
        SetDIBitsToDevice(mem, 0, top, w, ht, 0, 0, 0, ht, canvas.data(), &bi, DIB_RGB_COLORS);
        {
            Graphics gr(mem);
            setup(gr);
            mouse(28, 138, 1.28f, LampsOnly, &f);
            g = nullptr;
        }
        RECT rc{0, top, w, top + ht};
        InvalidateRect(h, &rc, FALSE);
    }
    void updateTimer() {
        bool paint = dc() && page == P_LIGHT && !scope && prof().light.effect == FX_CUSTOM;
        bool want = h && page == P_LIGHT && dc() && !model().zones.empty() && !picking && !paint;
        if (want == animating) return;
        animating = want;
        if (want) { t0 = GetTickCount64(); SetTimer(h, 1, 40, nullptr); } else if (h) KillTimer(h, 1);
    }
    void paintWindow(HDC out, const RECT& rc0) {
        RECT rc;
        GetClientRect(h, &rc);
        if (!mem || bmpSize.cx != rc.right || bmpSize.cy != rc.bottom) {
            freeBitmap();
            mem = CreateCompatibleDC(out);
            bmp = CreateCompatibleBitmap(out, rc.right, rc.bottom);
            oldBmp = SelectObject(mem, bmp);
            bmpSize = {rc.right, rc.bottom};
            dirty = true;
        }
        if (dirty) { dirty = false; render(); updateTimer(); }
        BitBlt(out, rc0.left, rc0.top, rc0.right - rc0.left, rc0.bottom - rc0.top, mem, rc0.left, rc0.top, SRCCOPY);
    }
    void freeBitmap() {
        if (!mem) return;
        SelectObject(mem, oldBmp);
        DeleteObject(bmp);
        DeleteDC(mem);
        mem = nullptr;
        shell = {};
        canvas = {};
        shellSize = {};
    }

    // ---- input ----
    int hitAt(float x, float y) const {
        for (int i = (int)hits.size() - 1; i >= 0; i--) if (hits[(size_t)i].r.Contains(x, y)) return i;
        return -1;
    }
    void slideTo(float x, float y, bool end) {
        if (drag < 0 || drag >= (int)hits.size() || !hits[(size_t)drag].slide) return;
        const RectF& r = hits[(size_t)drag].r;
        auto fn = hits[(size_t)drag].slide;         // the call may repaint and rebuild `hits`
        auto c = [](float v) { return (std::max)(0.f, (std::min)(1.f, v)); };
        fn(c((x - r.X - 8.5f) / (r.Width - 17)), c((y - r.Y - 8) / (r.Height - 16)), end);
        redraw();
    }
    bool captureKey(WPARAM vk, LPARAM l) {
        if (!picking || !armed) return false;
        if (vk == VK_ESCAPE) return false;
        if (vk == VK_TAB && GetKeyState(VK_MENU) >= 0) { armed = false; return false; }     // keyboard users: leave the box
        if (vk == VK_CONTROL || vk == VK_SHIFT || vk == VK_MENU || vk == VK_LWIN || vk == VK_RWIN) return true;
        uint8_t hid = vkToHid((unsigned)vk, (l >> 24) & 1), mod = 0;
        if (!hid) return true;
        if (GetKeyState(VK_CONTROL) < 0) mod |= 1;
        if (GetKeyState(VK_SHIFT) < 0) mod |= 2;
        if (GetKeyState(VK_MENU) < 0) mod |= 4;
        if (GetKeyState(VK_LWIN) < 0 || GetKeyState(VK_RWIN) < 0) mod |= 8;
        assign(mk(FN_KEY, {mod, hid}));
        return true;
    }
    void key(WPARAM vk) {
        if (editing) {
            if (vk == VK_RETURN || vk == VK_TAB) endEdit(true);
            else if (vk == VK_ESCAPE) endEdit(false);
            return;
        }
        int n = (int)hits.size();
        if (vk == VK_ESCAPE) { if (picking) { picking = false; redraw(); } else DestroyWindow(h); }
        else if (vk == VK_TAB && n) {
            int dir = GetKeyState(VK_SHIFT) < 0 ? n - 1 : 1, first = picking ? 2 : 0;
            keyFocus = true;
            focus = focus < 0 ? first : (focus + dir) % n;
            if (focus < first) focus = dir == 1 ? first : n - 1;
            redraw();
        } else if (focus >= 0 && focus < n) {
            auto x = hits[(size_t)focus];
            if ((vk == VK_RETURN || vk == VK_SPACE) && x.click) x.click();
            else if (x.step && (vk == VK_LEFT || vk == VK_DOWN)) x.step(-1);
            else if (x.step && (vk == VK_RIGHT || vk == VK_UP)) x.step(1);
        }
    }
    void setDpi(UINT dpi) {
        MONITORINFO mi{sizeof mi};
        S = dpi / 96.f;
        if (!GetMonitorInfoW(MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST), &mi)) return;
        float fit = (std::min)((mi.rcWork.right - mi.rcWork.left) / (W + 40), (mi.rcWork.bottom - mi.rcWork.top) / (H + 60));
        if (fit > 0.4f) S = (std::min)(S, fit);     // small screens: shrink instead of running off the edge
    }
    void sizeWindow(bool center) {
        RECT r{0, 0, (LONG)std::lround(W * S), (LONG)std::lround(H * S)};
        AdjustWindowRectExForDpi(&r, (DWORD)GetWindowLongW(h, GWL_STYLE), FALSE, 0, GetDpiForWindow(h));
        int w = r.right - r.left, ht = r.bottom - r.top;
        MONITORINFO mi{sizeof mi};
        GetMonitorInfoW(MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST), &mi);
        SetWindowPos(h, nullptr, (mi.rcWork.left + mi.rcWork.right - w) / 2, (mi.rcWork.top + mi.rcWork.bottom - ht) / 2, w, ht,
                     SWP_NOZORDER | SWP_NOACTIVATE | (center ? 0 : SWP_NOMOVE));
    }

    static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
        Impl* d = (Impl*)GetWindowLongPtrW(h, GWLP_USERDATA);
        if (m == WM_NCCREATE) {
            d = (Impl*)((CREATESTRUCTW*)l)->lpCreateParams;
            d->h = h;
            SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)d);
        }
        return d ? d->on(m, w, l) : DefWindowProcW(h, m, w, l);
    }
    LRESULT on(UINT m, WPARAM w, LPARAM l) {
        float mx = GET_X_LPARAM(l) / S, my = GET_Y_LPARAM(l) / S;
        switch (m) {
        case WM_ERASEBKGND: return 1;
        case WM_PAINT: { PAINTSTRUCT ps; HDC c = BeginPaint(h, &ps); paintWindow(c, ps.rcPaint); EndPaint(h, &ps); return 0; }
        case WM_TIMER: if (w == 1) animate(); return 0;
        case WM_INPUT: onRaw((HRAWINPUT)l); break;
        case WM_MOUSEMOVE: {
            UpdateWindow(h);                        // never hit-test against a layout that is about to be replaced
            if (drag >= 0) { if (std::abs(GET_X_LPARAM(l) - downAt.x) + std::abs(GET_Y_LPARAM(l) - downAt.y) > 2) dragged = true; slideTo(mx, my, false); return 0; }
            if (!tracking) { TRACKMOUSEEVENT t{sizeof t, TME_LEAVE, h, 0}; tracking = TrackMouseEvent(&t) != 0; }
            int n = hitAt(mx, my);
            if (n != hot) { hot = n; redraw(); }
            return 0;
        }
        case WM_MOUSELEAVE: tracking = false; if (hot != -1) { hot = -1; redraw(); } return 0;
        case WM_LBUTTONDOWN: {
            keyFocus = false;
            UpdateWindow(h);
            int n = hitAt(mx, my);
            if (n >= 0 && hits[(size_t)n].slide) { endEdit(true); UpdateWindow(h); drag = n; focus = n; dragged = false; downAt = {GET_X_LPARAM(l), GET_Y_LPARAM(l)}; SetCapture(h); slideTo(mx, my, false); return 0; }
            if (n < 0) { endEdit(true); return 0; }
            focus = n;
            auto fn = hits[(size_t)n].click;
            if (editing) endEdit(true);
            if (fn) fn();
            return 0;
        }
        case WM_LBUTTONUP: if (drag >= 0) { slideTo(mx, my, true); drag = -1; ReleaseCapture(); redraw(); } return 0;
        case WM_CAPTURECHANGED: if (drag >= 0) { drag = -1; reload(); } return 0;
        case WM_SETCURSOR:
            if (LOWORD(l) == HTCLIENT) { SetCursor(LoadCursorW(nullptr, hot >= 0 && !(picking && hot < 2) ? IDC_HAND : IDC_ARROW)); return TRUE; }
            break;
        case WM_KEYDOWN: UpdateWindow(h); if (!captureKey(w, l)) key(w); return 0;
        case WM_SYSKEYDOWN: if (w != VK_ESCAPE && captureKey(w, l)) return 0; break;
        case WM_SYSCHAR: if (picking && armed) return 0; break;             // no beep while capturing Alt combos
        case WM_KEYUP: if (w == VK_SNAPSHOT) captureKey(w, l); return 0;    // Print Screen only sends key-up
        case WM_CHAR:
            if (editing && w != 13 && w != 27 && w != 9) {
                if (editFresh) { if (w != 8) editText.clear(); editFresh = false; }
                bool num = editing >= 10, hex = editing == 2;
                size_t cap = num ? 5u : hex ? 6u : 40u;
                if (w == 8) { if (!editText.empty()) editText.pop_back(); }
                else if (w >= 32 && editText.size() < cap && (!num || (w >= '0' && w <= '9')) && (!hex || iswxdigit((wint_t)w))) editText += (wchar_t)w;
                redraw();
            }
            return 0;
        case WM_ACTIVATE: if (LOWORD(w) != WA_INACTIVE) eng.refresh(); else endEdit(true); return 0;
        case WM_DPICHANGED: setDpi(HIWORD(w)); sizeWindow(false); redraw(); return 0;
        case WM_DESTROY:
            endEdit(true);
            listenRaw(false);
            KillTimer(h, 1);
            SetWindowLongPtrW(h, GWLP_USERDATA, 0);
            h = nullptr;
            hits = {};
            hot = focus = drag = -1;
            picking = tracking = animating = false;
            freeBitmap();
            GdiplusShutdown(gdip);
            gdip = 0;
            SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1);   // back to tray footprint
            return 0;
        }
        return DefWindowProcW(h, m, w, l);
    }
    void reload() {
        if (drag >= 0) return;              // do not yank a slider from under the user
        cfg = eng.config();
        snap = eng.snapshot();
        redraw();
    }
};

Ui::Ui(HINSTANCE inst, Engine& engine) : d_(std::make_unique<Impl>(inst, engine, *this)) {
    WNDCLASSW wc{};
    wc.lpfnWndProc = Impl::proc;
    wc.hInstance = inst;
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    wc.lpszClassName = L"RzLiteWindow";
    RegisterClassW(&wc);
}
Ui::~Ui() { if (d_->h) DestroyWindow(d_->h); }
bool Ui::isOpen() const { return d_->h != nullptr; }
HWND Ui::hwnd() const { return d_->h; }

void Ui::show() {
    Impl& d = *d_;
    if (!d.h) {
        GdiplusStartupInput in;
        if (GdiplusStartup(&d.gdip, &in, nullptr) != Ok) return;
        d.cfg = d.eng.config();
        d.snap = d.eng.snapshot();
        d.dirty = true;
        if (!d.snap.dev[d.dev].present)
            for (size_t i = 0; i < d.snap.dev.size(); i++) if (d.snap.dev[i].present) { d.dev = i; break; }
        DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
        CreateWindowExW(0, L"RzLiteWindow", L"RzLite", style, CW_USEDEFAULT, CW_USEDEFAULT, 1080, 760, nullptr, nullptr, d.inst, &d);
        if (!d.h) { GdiplusShutdown(d.gdip); return; }
        BOOL dark = TRUE;
        DwmSetWindowAttribute(d.h, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof dark);
        d.setDpi(GetDpiForWindow(d.h));
        d.sizeWindow(true);
        d.go(d.page);
        ShowWindow(d.h, SW_SHOWNORMAL);
    } else if (IsIconic(d.h)) ShowWindow(d.h, SW_RESTORE);
    SetForegroundWindow(d.h);
    d.eng.refresh();
}
void Ui::onState() { if (d_->h) d_->reload(); }

} // namespace rz
