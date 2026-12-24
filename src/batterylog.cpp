#include "batterylog.h"
#include <windows.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>

namespace rz {

static const char* kHead = "time_utc_seconds,mouse,percent,charging,awake,lights_off,started,polling_hz,profile,effect\r\n";

static std::string clean(std::string s) {
    for (char& c : s) if (c == ',' || c == '\r' || c == '\n' || c == '"') c = ' ';
    return s;
}

bool BatteryRecorder::wants(const BatterySample& s, uint64_t now) {
    if (!lines_ && !s.awake) return false;          // nothing known yet
    if (lines_) {
        BatterySample a = last_, b = s;
        a.time = b.time = 0;
        a.start = b.start = false;
        if (toCsv(a) == toCsv(b) && now < due()) return false;
    }
    last_ = s;
    at_ = now;
    lines_++;
    return true;
}

std::string toCsv(const BatterySample& s) {
    char b[160];
    snprintf(b, sizeof b, "%lld,%s,%.1f,%d,%d,%d,%d,%d,", (long long)s.time, s.mouse.c_str(), s.percent, s.charging, s.awake, s.lightsOff, s.start, s.rate);
    return b + clean(s.profile) + "," + clean(s.effect);
}

bool fromCsv(const std::string& line, BatterySample& s) {
    std::vector<std::string> f(1);
    for (char c : line) { if (c == ',') f.emplace_back(); else if (c != '\r') f.back() += c; }
    if (f.size() != 10 || f[0].empty() || f[0].find_first_not_of("0123456789") != std::string::npos) return false;
    s.time = _atoi64(f[0].c_str());
    s.mouse = f[1];
    s.percent = atof(f[2].c_str());
    s.charging = f[3] == "1"; s.awake = f[4] == "1"; s.lightsOff = f[5] == "1"; s.start = f[6] == "1";
    s.rate = atoi(f[7].c_str());
    s.profile = f[8];
    s.effect = f[9];
    return s.time > 1600000000 && s.percent >= 0 && s.percent <= 100;
}

void appendBattery(const std::wstring& path, const BatterySample& s) {
    WIN32_FILE_ATTRIBUTE_DATA a{};
    if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &a) && (a.nFileSizeHigh || a.nFileSizeLow > (1u << 20)))
        MoveFileExW(path.c_str(), (path + L".old").c_str(), MOVEFILE_REPLACE_EXISTING);
    HANDLE h = CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;          // open in a spreadsheet: skip this line, the next one carries on
    LARGE_INTEGER size{};
    GetFileSizeEx(h, &size);
    std::string t = (size.QuadPart ? "" : kHead) + toCsv(s) + "\r\n";
    DWORD n;
    WriteFile(h, t.data(), (DWORD)t.size(), &n, nullptr);
    CloseHandle(h);
}

std::vector<BatterySample> loadBattery(const std::wstring& path, int64_t since) {
    std::vector<BatterySample> out;
    for (const std::wstring& p : {path + L".old", path}) {
        HANDLE h = CreateFileW(p.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (h == INVALID_HANDLE_VALUE) continue;
        LARGE_INTEGER size{};
        GetFileSizeEx(h, &size);
        std::string t((size_t)(std::min<LONGLONG>)(size.QuadPart, 4 << 20), 0);
        DWORD n = 0;
        if (!t.empty() && !ReadFile(h, &t[0], (DWORD)t.size(), &n, nullptr)) n = 0;
        t.resize(n);
        CloseHandle(h);
        for (size_t i = 0; i < t.size();) {
            size_t e = t.find('\n', i);
            if (e == std::string::npos) e = t.size();
            BatterySample s;
            if (fromCsv(t.substr(i, e - i), s) && s.time >= since) out.push_back(std::move(s));
            i = e + 1;
        }
    }
    return out;
}

double lastBattery(const std::vector<BatterySample>& v, const std::string& mouse) {
    for (size_t i = v.size(); i-- > 0;) if (v[i].mouse == mouse) return v[i].percent;
    return -1;
}

std::vector<BatteryUse> summarizeBattery(const std::vector<BatterySample>& v, const std::string& mouse) {
    std::vector<BatteryUse> out;
    const BatterySample* a = nullptr;
    for (auto& b : v) {
        if (b.mouse != mouse) continue;
        if (a && !b.start && !a->charging && !b.charging && b.time > a->time) {
            double h = (b.time - a->time) / 3600., drop = a->percent - b.percent;
            // An awake mouse reports at least every 15 minutes; a longer gap means the PC was asleep.
            bool gap = a->awake && h > .4;
            if (!gap && drop > -1 && drop < 30) {
                auto it = std::find_if(out.begin(), out.end(), [&](const BatteryUse& u) { return u.profile == a->profile; });
                if (it == out.end()) { out.push_back({a->profile}); it = out.end() - 1; }
                (a->awake ? it->awakeHours : it->restHours) += h;
                if (a->awake && a->lightsOff) it->darkHours += h;
                it->used += drop;
            }
        }
        a = &b;
    }
    return out;
}

} // namespace rz
