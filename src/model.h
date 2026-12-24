// Device descriptions, settings and the text config file. No I/O to hardware here.
#pragma once
#include <array>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace rz {

// ---- Button functions -------------------------------------------------------
// The mouse firmware itself executes these, so remaps cost no CPU at all.
enum Fn : uint8_t {
    FN_OFF = 0, FN_MOUSE = 1, FN_KEY = 2, FN_DPI = 6, FN_PROFILE = 7, FN_POWER = 9, FN_MEDIA = 10,
    FN_DOUBLECLICK = 11, FN_HYPERSHIFT = 12, FN_TURBOKEY = 13, FN_TURBOMOUSE = 14, FN_SCROLLMODE = 18,
};

struct Action {
    uint8_t fn = 0, len = 0;
    std::array<uint8_t, 5> d{};
    bool operator==(const Action& o) const {
        if (fn != o.fn || len != o.len) return false;
        for (int i = 0; i < len; i++) if (d[i] != o.d[i]) return false;
        return true;
    }
    bool operator!=(const Action& o) const { return !(*this == o); }
};
Action mk(uint8_t fn, std::initializer_list<uint8_t> data = {});
// Firmware may report a shorter length than it stores (wheel tilt: 1 instead of 3).
// This is the number of bytes that really belong to a function.
uint8_t dataLen(uint8_t fn, uint8_t firstByte, uint8_t reported);
std::wstring describe(const Action& a);
std::wstring keyName(uint8_t hidUsage);
uint8_t vkToHid(unsigned vk, bool extended);     // 0 when there is no HID equivalent

struct ButtonDef {
    uint8_t id;                 // firmware button id
    const wchar_t* name;
    Action def;                 // factory function
};
struct ZoneDef { uint8_t id; const wchar_t* name; };

struct Model {
    const char* key;            // stable id used in the config file
    const wchar_t* name;
    uint16_t pidWired, pidDongle;
    int maxDpi;
    bool highSpeedPolling;      // uses the 8 kHz command family
    bool wheel;                 // smart wheel (free spin, smart reel, acceleration)
    bool dongleLeds;            // three status LEDs on the receiver
    std::vector<int> rates;
    std::vector<ButtonDef> buttons;
    std::vector<ZoneDef> zones;
};
const std::vector<Model>& models();
const Model* modelForPid(uint16_t pid);

// ---- Settings ---------------------------------------------------------------
enum Effect : uint8_t {
    // run inside the mouse
    FX_OFF = 0, FX_STATIC = 1, FX_BREATH = 2, FX_SPECTRUM = 3, FX_WAVE = 4, FX_REACTIVE = 5,
    // drawn by RzLite, see effects.h
    FX_STARLIGHT = 7, FX_FIRE = 9, FX_AUDIO = 10, FX_WHEEL = 12, FX_TIDAL = 14, FX_BATTERY = 32, FX_CUSTOM = 33, FX_FIREPLACE = 40,
};
bool knownEffect(int e);
inline bool pcEffect(uint8_t e) { return e > FX_REACTIVE; }

struct Stop { uint8_t at = 0; uint32_t color = 0; bool operator==(const Stop& o) const { return at == o.at && color == o.color; } };

struct Light {
    uint8_t effect = FX_SPECTRUM;
    uint8_t brightness = 84;            // 0..255 as stored by the device
    uint32_t color = 0x00FF00, color2 = 0x0066FF;       // 0xRRGGBB
    uint8_t colors = 1;                 // 0 random, 1, 2
    uint8_t speed = 2;                  // 1 slow .. 3 fast
    bool reverse = false;
    std::array<uint32_t, 13> custom{};  // FX_CUSTOM: one color per LED
    // Fine control, used by presets. Defaults reproduce Synapse.
    std::vector<Stop> stops;            // own color gradient, empty = the effect's usual colors
    int tempo = 100;                    // percent of the normal speed, 25..400
    int amount = 50;                    // how busy: number of stars, height of the flames
    int angle = 0;                      // direction of Wave and Tidal in degrees, 0 = front to back
    bool exact = false;                 // draw like Synapse instead of using the version inside the mouse
    // How it goes dark when the mouse rests and comes back when it is used, in tenths of a second.
    int fadeOut = 300, glowUp = 30;
    bool sameLook(const Light& o) const {
        return effect == o.effect && brightness == o.brightness && color == o.color && color2 == o.color2 &&
               colors == o.colors && speed == o.speed && reverse == o.reverse && custom == o.custom &&
               stops == o.stops && tempo == o.tempo && amount == o.amount && angle == o.angle && exact == o.exact;
    }
    bool operator==(const Light& o) const { return sameLook(o) && fadeOut == o.fadeOut && glowUp == o.glowUp; }
    bool operator!=(const Light& o) const { return !(*this == o); }
};
// The closest effect the mouse can run alone; stored in it and shown while RzLite is not running.
Light firmwareVersion(const Light& l);
// True when RzLite has to draw it: unknown to the firmware, or customized beyond what the firmware can do.
bool drawnByPc(const Light& l);

struct Preset { std::wstring name; Light light; };

struct Profile {
    std::wstring name = L"Default";
    // [layer][button id]; layer 1 is active while a Hypershift button is held
    std::array<std::map<uint8_t, Action>, 2> buttons;
    Light light;                        // whole mouse
    bool perZone = false;               // use `zones` instead of `light`
    std::map<uint8_t, Light> zones;
    std::wstring preset;                // name of the preset `light` came from, empty = none
    // Synapse calls this Smart Dimming: 25 % while the mouse moves. The mouse's own version jumps between the two
    // levels, seen as sudden bursts of light, so RzLite fades by itself whenever it draws the effect.
    bool dimMoving = false;
    int idleOffMin = 0;                 // lights off after this many minutes without input, 0 never
    std::vector<int> dpi{400, 800, 1600, 3200, 6400};
    int dpiActive = 2;                  // index into dpi
    int rate = 1000;                    // stored in the mouse
    bool autoRate = false;              // switch to gameRate while a game is in front
    int gameRate = 1000;
    int sleepSec = 300;
    int lowPct = 30;                    // low power mode below this battery level
    int scrollFree = 0;                 // 0 tactile, 1 free spin
    int smartReel = 1, accel = 1;
    std::array<uint8_t, 3> leds{2, 1, 3};

    Light stored(uint8_t zone) const;   // what the mouse should hold for a zone
};

struct DeviceConfig {
    bool imported = false;              // false until the mouse's own settings were read once
    int active = 0;
    std::vector<Profile> profiles;
    Profile& cur() { return profiles[(size_t)active]; }
    const Profile& cur() const { return profiles[(size_t)active]; }
};

struct Config {
    bool lowBatteryAlert = true;
    int alertPct = 15;
    bool fullscreenIsGame = true;
    bool agents = true;                 // accept requests from the MCP server
    std::vector<std::wstring> games;    // lower case exe names
    std::map<std::string, DeviceConfig> devices;
    std::vector<Preset> presets;        // the user's own lighting, shared by all profiles
    bool fireplacesSeeded = false;
    bool presetsSeeded = false;         // the example presets were added once
};
void seedPresets(Config& c);
std::wstring uniquePresetName(const Config& c, std::wstring base);


Profile factoryProfile(const Model& m);
void sanitize(const Model& m, Profile& p);          // clamps everything into a legal range
bool hasLeftClick(const Profile& p);                // guard against locking yourself out

std::string serialize(const Config& c);
bool parse(const std::string& text, Config& out);   // false when damaged or incomplete

// Crash/power-loss safe: write temp, flush, atomic replace, keep previous as .bak
bool saveConfig(const std::wstring& path, const Config& c);
bool loadConfig(const std::wstring& path, Config& c);

} // namespace rz
