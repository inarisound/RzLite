// A small local record of the battery, to see how long the mouse really lasts with which settings.
// Plain CSV next to the settings file; a line is added only when something changed, plus one every 15 minutes.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace rz {

struct BatterySample {
    int64_t time = 0;               // seconds since 1970, UTC
    std::string mouse;              // Model::key
    double percent = 0;             // steps of 0.4
    bool charging = false, awake = false, lightsOff = false;
    bool start = false;             // RzLite was started: nothing is known about the time before
    int rate = 0;                   // polling rate in effect
    std::string profile, effect;
};

// Decides what is worth a line. One per mouse.
class BatteryRecorder {
public:
    static constexpr uint64_t kEvery = 15 * 60000;      // while awake, also without any change
    bool wants(const BatterySample& s, uint64_t now);   // true: write `s`, with `s.start` = first()
    bool first() const { return lines_ == 1; }
    uint64_t due() const { return lines_ && last_.awake ? at_ + kEvery : ~0ull; }
private:
    BatterySample last_;
    uint64_t at_ = 0, lines_ = 0;
};

std::string toCsv(const BatterySample& s);
bool fromCsv(const std::string& line, BatterySample& s);
void appendBattery(const std::wstring& path, const BatterySample& s);       // starts a new file at 1 MB, keeps one old one
std::vector<BatterySample> loadBattery(const std::wstring& path, int64_t since);

// The latest reading of a mouse, or -1.
double lastBattery(const std::vector<BatterySample>& v, const std::string& mouse);

struct BatteryUse {
    std::string profile;
    double awakeHours = 0, restHours = 0, darkHours = 0, used = 0;          // hours on battery, percent used
    double perHour() const { return awakeHours > 0 ? used / awakeHours : 0; }
    bool reliable() const { return awakeHours >= 2 && used >= 2; }          // enough to draw conclusions from
};
// Time on a cable, across a restart of RzLite or while the PC slept is left out.
std::vector<BatteryUse> summarizeBattery(const std::vector<BatterySample>& v, const std::string& mouse);

} // namespace rz
