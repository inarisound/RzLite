// Lighting effects the mouse firmware cannot run. RzLite draws them for the 13 LEDs
// and streams one small packet per frame. Pure functions, no Windows calls.
#pragma once
#include <array>
#include <cstdint>
#include <vector>
#include "model.h"

namespace rz {

static constexpr int kLeds = 13;
struct Rgb { uint8_t r = 0, g = 0, b = 0; bool operator==(const Rgb& o) const { return r == o.r && g == o.g && b == o.b; } };
using Frame = std::array<Rgb, kLeds>;

struct LedPos { float x, y; uint8_t zone; };        // 0..1 across the mouse, y from front to back
const std::array<LedPos, kLeds>& ledLayout();        // index = position in the frame packet

inline Rgb rgb(uint32_t c) { return {(uint8_t)(c >> 16), (uint8_t)(c >> 8), (uint8_t)c}; }
Rgb hue(float h);                                    // 0..1, full saturation

// Colors at `n` equal steps along a gradient. Every segment includes both of its end colors.
std::vector<Rgb> gradient(const std::vector<Stop>& stops, int n);
// The gradient an effect uses: the user's own, or the one Synapse would build from the simple color options.
std::vector<Stop> effectStops(const Light& l);

// Works in steps of 40 ms like Synapse's engine, whose behaviour it reproduces (docs/EFFECTS.md).
class Renderer {
public:
    static constexpr double kStep = 0.04;
    // t: seconds since the effect started, level: audio peak 0..1, battery: percent
    Frame render(const Light& l, double t, float level, int battery);
    void reset() { *this = Renderer(); }
private:
    struct Star { int cell = 0, pos = 0; std::vector<Rgb> color; };
    void setup(const Light& l);
    void step(const Light& l, float level);
    uint32_t rnd(uint32_t n) { seed_ = seed_ * 1664525u + 1013904223u; return (seed_ >> 8) % n; }
    uint32_t seed_ = 20261224;
    bool ready_ = false;
    long long frame_ = -1;
    std::vector<Rgb> lut_;
    std::array<int, kLeds> off_{};
    std::vector<Star> stars_;
    std::vector<int> flames_;
    std::array<float, kLeds> glow_{};
    bool lit_ = false;
    int lastCycle_ = -1;
    float meter_ = 0;
    bool heard_ = false;
};

// What the UI shows for effects that run inside the mouse (approximation of the firmware).
// (approximation of the firmware)
Frame previewFirmware(const Light& l, double t);

// Eases light between dark (0) and full (1); the slow start and end hide where it begins and stops.
inline float easeLight(float x) { x = x < 0 ? 0 : x > 1 ? 1 : x; return x * x * (3 - 2 * x); }
// For trying out the settings: goes dark, waits a second, comes back. `wakeOnly` skips the first part. Below 0 when over.
float restPreview(float sec, const Light& l, bool wakeOnly);

// Dims a frame without spoiling its color. The LEDs only know whole steps, and below about a dozen of them plain
// scaling turns orange into green (2:0.7 becomes 2:1) and makes every step a visible jump. So in that range:
// the strongest color channel leads and the others follow its ratio, rounded down rather than up; every light takes
// its last steps at a slightly different moment; and the animation calms down like embers.
class Dimmer {
public:
    // `shade` 0..1; at 1 the frame passes through untouched. `brightness`: what the mouse multiplies with itself, 0..255.
    Frame apply(const Frame& f, float shade, int brightness);
private:
    std::array<std::array<float, 3>, kLeds> calm_{};
    std::array<int, kLeds> level_{};
};

} // namespace rz
