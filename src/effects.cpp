#include "effects.h"
#include <algorithm>
#include <cmath>

namespace rz {

const std::array<LedPos, kLeds>& ledLayout() {
    // From Synapse's LED matrix for this mouse (7 rows x 5 columns).
    static const std::array<LedPos, kLeds> p = {{
        {0.50f, 0.83f, 0x04}, {0.50f, 0.00f, 0x01}, {0.00f, 0.00f, 0x0A}, {0.00f, 0.33f, 0x0A}, {0.00f, 0.50f, 0x0A},
        {0.00f, 0.67f, 0x0A}, {0.00f, 0.83f, 0x0A}, {0.50f, 1.00f, 0x0A}, {1.00f, 0.83f, 0x0A}, {1.00f, 0.67f, 0x0A},
        {1.00f, 0.33f, 0x0A}, {1.00f, 0.17f, 0x0A}, {1.00f, 0.00f, 0x0A}}};
    return p;
}

static float clamp01(float v) { return (std::max)(0.f, (std::min)(1.f, v)); }
static Rgb mix(Rgb a, Rgb b, float t) {
    t = clamp01(t);
    auto m = [t](uint8_t x, uint8_t y) { return (uint8_t)std::lround(x + (y - x) * t); };
    return {m(a.r, b.r), m(a.g, b.g), m(a.b, b.b)};
}
static Rgb dim(Rgb a, float t) { return mix({}, a, t); }

Rgb hue(float h) {
    h = (h - std::floor(h)) * 6;
    int i = (int)h;
    uint8_t up = (uint8_t)std::lround((h - i) * 255), dn = (uint8_t)(255 - up);
    switch (i) {
    case 0: return {255, up, 0}; case 1: return {dn, 255, 0}; case 2: return {0, 255, up};
    case 3: return {0, dn, 255}; case 4: return {up, 0, 255}; default: return {255, 0, dn};
    }
}

// Position of each LED in Synapse's 7 x 5 grid; the frame packet order is the array index.
static const struct { int row, col; } kCell[kLeds] = {{5, 2}, {0, 2}, {0, 0}, {2, 0}, {3, 0}, {4, 0}, {5, 0}, {6, 2}, {5, 4}, {4, 4}, {2, 4}, {1, 4}, {0, 4}};
static constexpr int kRows = 7, kCols = 5;

std::vector<Rgb> gradient(const std::vector<Stop>& stops, int n) {
    std::vector<Rgb> out((size_t)(std::max)(n, 1));
    if (stops.empty() || n < 1) return out;
    std::vector<int> at;
    for (auto& s : stops) at.push_back(s.at * n / 100);
    for (size_t i = 1; i < at.size(); i++) at[i] = (std::max)(at[i], at[i - 1] + 1);        // every color gets at least one step
    for (int i = 0; i < n; i++) {
        size_t k = 0;
        while (k + 1 < at.size() && at[k + 1] <= i) k++;
        if (i < at[0] || k + 1 >= at.size()) { out[(size_t)i] = rgb(i < at[0] ? stops.front().color : stops.back().color); continue; }
        int a = at[k], b = at[k + 1] - 1;
        Rgb x = rgb(stops[k].color), y = rgb(stops[k + 1].color);
        double t = b > a ? (double)(i - a) / (b - a) : 0;
        out[(size_t)i] = {(uint8_t)(x.r + (y.r - x.r) * t + 1e-9), (uint8_t)(x.g + (y.g - x.g) * t + 1e-9), (uint8_t)(x.b + (y.b - x.b) * t + 1e-9)};    // cut off like the original
    }
    return out;
}

std::vector<Stop> effectStops(const Light& l) {
    if (!l.stops.empty() && l.effect != FX_STARLIGHT && l.effect != FX_BREATH) return l.stops;
    const uint32_t a = l.color, b = l.colors == 2 ? l.color2 : 0;
    switch (l.effect) {
    case FX_FIRE: return {{0, 0xFF7F00}, {50, 0xFF0000}, {100, 0}};
    case FX_STARLIGHT: return l.colors == 2 ? std::vector<Stop>{{0, 0}, {33, a}, {67, b}, {100, 0}} : std::vector<Stop>{{0, 0}, {33, a}, {67, 0}, {100, 0}};
    case FX_TIDAL:
        if (l.colors == 2) return {{0, 0}, {10, 0}, {25, a}, {40, 0}, {60, 0}, {75, b}, {90, 0}, {100, 0}};
        return {{0, 0}, {15, 0}, {30, a}, {40, 0}, {65, 0}, {70, a}, {90, 0}, {100, 0}};
    case FX_WAVE: return {{0, 0xFF0000}, {33, 0x00FF00}, {67, 0x0000FF}, {100, 0xFF0000}};
    case FX_BREATH:
        if (l.colors == 2) return {{0, 0}, {12, 0}, {25, a}, {38, a}, {50, 0}, {62, 0}, {75, b}, {88, b}, {100, 0}};
        return {{0, 0}, {25, 0}, {50, a}, {75, a}, {100, 0}};
    case FX_FIREPLACE: return {{0, 0xFF7818}, {30, 0xFF4A00}, {60, 0xD82400}, {85, 0x801000}, {100, 0x380600}};       // bright flame to dying ember
    case FX_AUDIO: 
        if (l.colors == 1) return {{0, 0}, {100, a}};
        if (l.colors == 2) return {{0, a}, {100, b}};
        return {{0, 0x00FF00}, {50, 0xFFFF00}, {100, 0xFF0000}};
    default: return {{0, 0xFF18FF}, {18, 0xFF0F10}, {28, 0xFF8000}, {35, 0xEFFF00}, {42, 0xE0FF00}, {49, 0x00FF00}, {52, 0x00FFFF},
                     {64, 0x1858FF}, {77, 0x1858FF}, {100, 0xFF18FF}};     // Spectrum and Color wheel
    }
}

// Synapse's fire is one fixed loop of 100 flame steps, identical on every start: heat comes from the C runtime's
// rand() with its default seed, 23 values per step, of which this mouse shows columns 0, 2 and 4.
struct Flames {
    static constexpr int kSteps = 100;
    int value[kSteps][kLeds];
    explicit Flames(double height) {
        static const int taper[3] = {8, 4, 6};              // loss at the palm edge, then per row towards the front
        static const int cool[6][3] = {{128, 96, 128}, {128, 64, 96}, {96, 32, 64}, {64, 16, 32}, {32, 8, 16}, {16, 6, 8}};
        static int sheet[kSteps][kRows][3];
        uint32_t seed = 1;
        for (int i = 0; i < kSteps; i++) for (int c = 0; c < 23; c++) {
            seed = seed * 214013u + 2531011u;
            int v = (int)(seed >> 16 & 0x7FFF) % 192 + 32;
            if (c < 5 && c % 2 == 0) sheet[i][kRows - 1][c / 2] = v - taper[c / 2] * v / 255;
        }
        for (int r = kRows - 2; r >= 0; r--) for (int c = 0; c < 3; c++) {
            int loss = (std::min)(255, (int)(cool[r][c] / height));
            for (int i = 0; i < kSteps; i++) {              // the flame moves one row forward per step and cools
                int v = sheet[i][r + 1][c];
                sheet[(i + 1) % kSteps][r][c] = loss * v / 255 < v ? v - v * loss / 255 : 1;
            }
        }
        for (int i = 0; i < kSteps; i++) for (int k = 0; k < kLeds; k++) value[i][k] = sheet[i][kCell[k].row][kCell[k].col / 2];
    }
};
// Place of each LED in the 256 step gradient: hottest at the palm.
static const uint8_t kTint[kLeds] = {32, 192, 224, 192, 160, 128, 96, 16, 64, 96, 160, 192, 224};

static int frames(double normalMs, const Light& l) { return (std::max)(2, (int)(normalMs / 40 * 100 / l.tempo)); }
// Synapse's three steps expressed as milliseconds.
static double starMs(const Light& l) { return l.speed >= 3 ? 500 : l.speed == 2 ? 1700 : 2000; }

void Renderer::setup(const Light& l) {
    ready_ = true;
    auto turn = [&](int normal) { return (normal + l.angle + (l.reverse ? 180 : 0)) * 3.14159265358979 / 180; };
    double rate = l.tempo / 100. * (l.speed <= 1 ? .6 : l.speed == 2 ? 1. : 1.4);
    switch (l.effect) {
    case FX_WAVE: {
        int n = (std::max)(8, (int)(25 / rate));
        lut_ = gradient(effectStops(l), n);
        double a = turn(90 + 270);
        for (int i = 0; i < kLeds; i++) off_[(size_t)i] = (int)std::lround(std::trunc(((kCell[i].col * std::cos(a) / kCols + kCell[i].row * std::sin(a) / kRows) * n) * 1.0001));
        break;
    }
    case FX_TIDAL: {
        int n = (std::max)(16, (int)(125 / rate));
        lut_ = gradient(effectStops(l), n);
        double a = turn(160);
        for (int i = 0; i < kLeds; i++) off_[(size_t)i] = -(int)std::ceil((kCell[i].col - 5) * std::cos(a) * n / kCols + kCell[i].row * std::sin(a) * n / kRows - 1e-6);
        break;
    }
    case FX_WHEEL: {
        int n = (std::max)(8, (int)(75 / rate));
        lut_ = gradient(effectStops(l), n);
        for (int i = 0; i < kLeds; i++) {
            double a = std::atan2(kCell[i].row - 3., kCell[i].col - 2.) / 6.28318530718 + 1 + l.angle / 360.;
            off_[(size_t)i] = (int)((l.reverse ? 2 - a : a) * n) % n;
        }
        break;
    }
    case FX_SPECTRUM: lut_ = gradient(effectStops(l), frames(37740, l)); break;
    case FX_AUDIO: lut_ = gradient(effectStops(l), 1025); break;
    case FX_FIRE: case FX_FIREPLACE: lut_ = gradient(effectStops(l), 256); break;
    }
}

void Renderer::step(const Light& l, float level) {
    frame_++;
    if (l.effect == FX_AUDIO) {
        // Whole mouse in one color; jumps up with the sound, sinks to zero within a second.
        meter_ = (std::max)(0.f, meter_ - .04f * l.tempo / 100.f);
        float v = (std::min)(1.f, (std::max)(0.f, level) * l.amount / 50.f);
        if (v > 0) heard_ = true;
        meter_ = (std::max)(meter_, v);
    }
    if (l.effect != FX_STARLIGHT) return;
    for (auto& s : stars_) s.pos++;
    stars_.erase(std::remove_if(stars_.begin(), stars_.end(), [](const Star& s) { return s.pos >= (int)s.color.size(); }), stars_.end());
    int life = frames(starMs(l), l), every = (std::max)(1, life / 8);
    if (frame_ % every) return;
    const int cells = kRows * kCols, most = (std::max)(1, cells * l.amount / 250);          // 7 stars on the grid by default
    if ((int)stars_.size() >= most) return;
    for (uint32_t n = rnd((uint32_t)(most - (int)stars_.size() + 1)); n; n--) {
        int cell = -1;
        for (int tries = 0; tries < 3 && cell < 0; tries++) {
            int c = (int)rnd((uint32_t)cells);
            if (std::none_of(stars_.begin(), stars_.end(), [c](const Star& s) { return s.cell == c; })) cell = c;
        }
        if (cell < 0) break;
        Light one = l;
        if (!l.stops.empty()) {                 // own gradient: each star picks one of its colors
            std::vector<uint32_t> pick;
            for (auto& s : l.stops) if (s.color) pick.push_back(s.color);
            if (!pick.empty()) { one.color = pick[rnd((uint32_t)pick.size())]; one.colors = 1; }
        } else if (l.colors == 0) { Rgb c = hue(rnd(1000) / 1000.f); one.color = (uint32_t)c.r << 16 | (uint32_t)c.g << 8 | c.b; one.colors = 1; }
        int len = (std::max)(4, (int)rnd((uint32_t)life) + 5);
        float strength = (rnd(80) + 20) / 100.f;
        Star s;
        s.cell = cell;
        s.color = gradient(effectStops(one), len);
        for (auto& c : s.color) c = dim(c, strength);
        stars_.push_back(std::move(s));
    }
}

// Smooth random curve between -1 and 1: one new value per unit of time, soft in between, never a jump.
static double wander(int curve, double t) {
    auto value = [curve](long long i) {
        uint64_t x = (uint64_t)(i + 1000003) * 0x9E3779B97F4A7C15ull ^ (uint64_t)(curve + 1) * 0xC2B2AE3D27D4EB4Full;
        x ^= x >> 29; x *= 0xBF58476D1CE4E5B9ull; x ^= x >> 32;
        return (double)(x % 20001) / 10000 - 1;
    };
    double i = std::floor(t), f = t - i;
    f = f * f * f * (f * (f * 6 - 15) + 10);
    return value((long long)i) * (1 - f) + value((long long)i + 1) * f;
}

// A log fire that has settled: a steady bed of embers at the palm, slow tongues of warmth that drift forward, the
// whole hearth swelling and sinking, and now and then a log that flares up gently.
static float hearth(int led, double t, double life) {
    const auto& p = ledLayout()[(size_t)led];
    double back = p.y, side = (p.x - .5) * 2;                                   // 0 front .. 1 palm, -1 left .. 1 right
    double swell = .10 * wander(0, t / 4.7) + .05 * wander(1, t / 2.3);         // everything together
    double drift = t / 3.1 - (1 - back) * 1.4;                                  // what glows at the back arrives in front later
    int lane = side < -.3 ? 0 : side > .3 ? 2 : 1;
    double tongue = .20 * wander(10 + lane, drift) + .08 * wander(20 + lane, drift * 2.1);
    double own = .05 * wander(40 + led, t / 1.9);
    double flare = (std::max)(0., wander(60 + lane, t / 5.3) - .55) * .55 * (.35 + .65 * back);
    double base = .30 + .42 * back - .05 * std::abs(side);
    return (float)(base + (swell + tongue + own + flare) * life);
}

Frame Renderer::render(const Light& l, double t, float level, int battery) {
    Frame f{};
    if (!ready_) setup(l);
    long long want = (long long)(t / kStep + 1e-6);
    if (want - frame_ > 200) frame_ = want - 200;       // the PC slept: do not replay everything
    while (frame_ < want) step(l, level);
    const int n = (int)lut_.size();
    switch (l.effect) {
    case FX_FIRE: {
        if (flames_.empty()) { Flames fl(l.amount / 50.); flames_.assign(&fl.value[0][0], &fl.value[0][0] + Flames::kSteps * kLeds); }
        const int len = (std::max)(2, 5 * 100 / l.tempo);
        const int step = (int)(frame_ / len % Flames::kSteps), at = (int)(frame_ % len), next = (step + 1) % Flames::kSteps;
        for (int i = 0; i < kLeds; i++) {
            int a = flames_[(size_t)(step * kLeds + i)], b = flames_[(size_t)(next * kLeds + i)];
            int v = (int)(a + (b - a) * (double)at / (len - 1));
            const Rgb& c = lut_[kTint[i]];
            f[(size_t)i] = {(uint8_t)(c.r * v / 255), (uint8_t)(c.g * v / 255), (uint8_t)(c.b * v / 255)};
        }
        break;
    }
    case FX_FIREPLACE: {
        const double time = frame_ * kStep * l.tempo / 100., life = l.amount / 50.;
        const float most = .012f * (std::max)(1.f, l.tempo / 100.f) * (std::max)(1.f, (float)life);    // embers have inertia
        for (int i = 0; i < kLeds; i++) {
            float heat = (std::max)(.12f, (std::min)(1.f, hearth(i, time, life))), &g = glow_[(size_t)i];
            g = lit_ ? g + (std::max)(-most, (std::min)(most, heat - g)) : heat;
            // Color and brightness both follow the heat, blended finely so that no step is visible.
            float at = (1 - g) * 255;
            int k = (std::min)(254, (int)at);
            f[(size_t)i] = dim(mix(lut_[(size_t)k], lut_[(size_t)k + 1], at - k), .35f + .65f * g);
        }
        lit_ = true;
        break;
    }
    case FX_STARLIGHT:
        for (auto& s : stars_) for (int i = 0; i < kLeds; i++) if (kCell[i].row * kCols + kCell[i].col == s.cell) f[(size_t)i] = s.color[(size_t)s.pos];
        break;
    case FX_WAVE: case FX_TIDAL: case FX_WHEEL: {
        int now = (int)(frame_ % n);
        if (l.effect == FX_TIDAL && l.colors == 0 && l.stops.empty() && lastCycle_ != (int)(frame_ / n)) {      // new color for every tide
            lastCycle_ = (int)(frame_ / n);
            Light one = l;
            Rgb c = hue(rnd(1000) / 1000.f);
            one.colors = 1;
            one.color = (uint32_t)c.r << 16 | (uint32_t)c.g << 8 | c.b;
            lut_ = gradient(effectStops(one), n);
        }
        for (int i = 0; i < kLeds; i++) {
            int k = l.effect == FX_WAVE ? off_[(size_t)i] - now : off_[(size_t)i] + now;
            f[(size_t)i] = lut_[(size_t)(((k % n) + n) % n)];
        }
        break;
    }
    case FX_BREATH: {
        const size_t colors = l.stops.empty() ? 0 : l.stops.size();
        int len = frames(l.colors == 2 && !colors ? 14000 : 7000, l), cycle = (int)(frame_ / len);
        if (cycle != lastCycle_) {
            lastCycle_ = cycle;
            Light one = l;
            if (colors) { one.color = l.stops[(size_t)cycle % colors].color; one.colors = 1; }          // one breath per color
            else if (!l.colors) { Rgb c = hue(rnd(1000) / 1000.f); one.color = (uint32_t)c.r << 16 | (uint32_t)c.g << 8 | c.b; one.colors = 1; }
            lut_ = gradient(effectStops(one), len);
        }
        f.fill(lut_[(size_t)(frame_ % len)]);
        break;
    }
    case FX_SPECTRUM: f.fill(lut_[(size_t)(frame_ % n)]); break;
    case FX_AUDIO: if (heard_) f.fill(lut_[(size_t)(meter_ * 1024)]); break;
    case FX_BATTERY: {
        const auto& led = ledLayout();
        float b = clamp01(battery < 0 ? 1.f : battery / 100.f);
        Rgb c = !l.stops.empty() ? gradient(l.stops, 101)[(size_t)(b * 100)] : b < .5f ? mix({255, 0, 0}, {255, 180, 0}, b * 2) : mix({255, 180, 0}, {0, 255, 0}, b * 2 - 1);
        for (int i = 0; i < kLeds; i++) f[(size_t)i] = led[(size_t)i].zone != 0x0A || 1 - led[(size_t)i].y <= b + .001f ? c : dim(c, .06f);
        break;
    }
    case FX_CUSTOM: for (int i = 0; i < kLeds; i++) f[(size_t)i] = rgb(l.custom[(size_t)i]); break;
    case FX_STATIC: f.fill(rgb(l.color)); break;
    default: break;
    }
    return f;
}

Frame previewFirmware(const Light& l, double t) {
    Frame f{};
    const auto& led = ledLayout();
    for (int i = 0; i < kLeds; i++) {
        Rgb c{};
        switch (l.effect) {
        case FX_STATIC: c = rgb(l.color); break;
        case FX_REACTIVE: { double q = std::fmod(t, 1.6), d = .35 * (4 - l.speed); c = dim(rgb(l.color), q < d ? (float)(1 - q / d) : 0); break; }
        case FX_BREATH: {
            int n = (int)std::floor(t / 3.2);
            c = l.colors == 0 ? hue(n * .381f) : l.colors == 2 && (n & 1) ? rgb(l.color2) : rgb(l.color);
            c = dim(c, (float)(.5 - .5 * std::cos(t / 3.2 * 6.28318)));
            break;
        }
        case FX_SPECTRUM: c = hue((float)(t / 9)); break;
        case FX_WAVE: c = hue((float)(led[i].y * .6 + t / (l.speed <= 1 ? 4.5 : l.speed == 2 ? 2.5 : 1.2) * (l.reverse ? 1 : -1))); break;
        default: break;
        }
        f[i] = c;
    }
    return f;
}

float restPreview(float sec, const Light& l, bool wakeOnly) {
    const float fade = l.fadeOut / 10.f, glow = l.glowUp / 10.f;
    if (wakeOnly) sec += fade;
    if (sec < fade) return easeLight(1 - sec / fade);
    sec -= fade + 1;
    return sec < 0 ? 0 : sec < glow ? easeLight(sec / glow) : -1;
}

Frame Dimmer::apply(const Frame& f, float shade, int brightness) {
    shade = (std::max)(0.f, (std::min)(1.f, shade));
    const float follow = (std::min)(1.f, .05f + 1.5f * shade);
    const float unit = brightness > 0 ? 256.f / brightness : 256.f;     // frame value that makes one step of light
    Frame out = f;
    for (size_t i = 0; i < f.size(); i++) {
        const uint8_t in[3] = {f[i].r, f[i].g, f[i].b};
        auto& c = calm_[i];
        for (int k = 0; k < 3; k++) c[k] = shade >= .999f ? in[k] : c[k] + (in[k] - c[k]) * follow;
        const float top = (std::max)({c[0], c[1], c[2]}), light = top * shade / unit;
        const float at = light + ((i * 5 % kLeds) + .5f) / kLeds;       // each light changes at its own moment
        int n = (int)at;
        const float hold = (std::min)(.3f, light * .5f);                // no flicker between two steps
        if (n != level_[i] && at > level_[i] - hold && at < level_[i] + 1 + hold) n = level_[i];
        level_[i] = shade > 0 ? n : 0;
        if (shade >= .999f) continue;
        const float up = .15f + .35f * (std::max)(0.f, (std::min)(1.f, (light - 12) / 12));     // plain rounding once there are enough steps
        uint8_t v[3];
        for (int k = 0; k < 3; k++) {
            int step = c[k] >= top ? level_[i] : (int)(c[k] / top * level_[i] + up);
            v[k] = (uint8_t)(std::min)(255.f, std::ceil(step * unit));
        }
        out[i] = {v[0], v[1], v[2]};
    }
    return out;
}

} // namespace rz
