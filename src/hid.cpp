#include "hid.h"
#include <objbase.h>
#include <hidsdi.h>
#include <setupapi.h>
#include <initguid.h>
#include <devpkey.h>
#include <cfgmgr32.h>
#include <algorithm>
#include <cstring>
#include <cwctype>

namespace rz {

static constexpr int kPacket = 90;
static constexpr int kReport = kPacket + 1;      // leading report id (0)

const char* statusName(Status s) {
    switch (s) {
    case Status::Ok: return "ok";
    case Status::Busy: return "busy";
    case Status::Failed: return "failed";
    case Status::Timeout: return "timeout";
    case Status::Unsupported: return "unsupported";
    case Status::IoError: return "io-error";
    }
    return "?";
}

uint8_t checksum(const uint8_t* p) {
    uint8_t x = 0;
    for (int i = 2; i < 88; i++) x ^= p[i];
    return x;
}

static int hexAfter(const std::wstring& s, const wchar_t* tag, int digits) {
    size_t i = s.find(tag);
    if (i == std::wstring::npos) return -1;
    return (int)wcstol(s.substr(i + wcslen(tag), digits).c_str(), nullptr, 16);
}

std::vector<HidPath> enumerateRazer() {
    std::vector<HidPath> out;
    GUID guid;
    HidD_GetHidGuid(&guid);
    HDEVINFO set = SetupDiGetClassDevsW(&guid, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (set == INVALID_HANDLE_VALUE) return out;
    SP_DEVICE_INTERFACE_DATA ifd{sizeof ifd};
    std::vector<uint8_t> buf;
    for (DWORD i = 0; SetupDiEnumDeviceInterfaces(set, nullptr, &guid, i, &ifd); i++) {
        DWORD need = 0;
        SetupDiGetDeviceInterfaceDetailW(set, &ifd, nullptr, 0, &need, nullptr);
        if (need < sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W)) continue;
        buf.assign(need, 0);
        auto* det = (SP_DEVICE_INTERFACE_DETAIL_DATA_W*)buf.data();
        det->cbSize = sizeof *det;
        SP_DEVINFO_DATA dev{sizeof dev};
        if (!SetupDiGetDeviceInterfaceDetailW(set, &ifd, det, need, nullptr, &dev)) continue;
        HidPath p;
        p.path = det->DevicePath;
        std::wstring low = p.path;
        std::transform(low.begin(), low.end(), low.begin(), towlower);
        // Match "hid#" so Razer's own virtual nodes (rzvirtual#...) are skipped.
        if (low.find(L"hid#vid_1532&pid_") == std::wstring::npos) continue;
        p.pid = (uint16_t)hexAfter(low, L"&pid_", 4);
        p.iface = hexAfter(low, L"&mi_", 2);
        p.collection = hexAfter(low, L"&col", 2);
        GUID cid{};
        DEVPROPTYPE type = 0;
        if (SetupDiGetDevicePropertyW(set, &dev, &DEVPKEY_Device_ContainerId, &type, (PBYTE)&cid, sizeof cid, nullptr, 0)) {
            wchar_t g[64];
            StringFromGUID2(cid, g, 64);
            p.container = g;
        }
        // Zero desired access: enough for feature reports, never blocks input.
        HANDLE h = CreateFileW(p.path.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            PHIDP_PREPARSED_DATA pp = nullptr;
            if (HidD_GetPreparsedData(h, &pp)) {
                HIDP_CAPS caps{};
                if (HidP_GetCaps(pp, &caps) == HIDP_STATUS_SUCCESS) {
                    p.usagePage = caps.UsagePage;
                    p.usage = caps.Usage;
                    p.featureLen = caps.FeatureReportByteLength;
                    p.inputLen = caps.InputReportByteLength;
                }
                HidD_FreePreparsedData(pp);
            }
            CloseHandle(h);
        }
        out.push_back(std::move(p));
    }
    SetupDiDestroyDeviceInfoList(set);
    return out;
}

bool Channel::open(const std::wstring& path) {
    close();
    std::lock_guard<std::mutex> g(mu_);
    h_ = CreateFileW(path.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    return isOpen();
}

void Channel::close() {
    std::lock_guard<std::mutex> g(mu_);
    if (h_ != INVALID_HANDLE_VALUE) CloseHandle(h_);
    h_ = INVALID_HANDLE_VALUE;
}

void Channel::pack(uint8_t* p, uint8_t cls, uint8_t id, uint8_t size, const std::vector<uint8_t>& args) {
    txn_ = (uint8_t)((txn_ + 1) % 31);
    p[1] = txn_;
    p[5] = size;
    p[6] = cls;
    p[7] = id;
    if (!args.empty()) memcpy(p + 8, args.data(), args.size());
    p[88] = checksum(p);
}

bool Channel::post(uint8_t cls, uint8_t id, uint8_t size, const std::vector<uint8_t>& args) {
    struct Waiting { std::atomic<int>& n; explicit Waiting(std::atomic<int>& x) : n(x) { n++; } ~Waiting() { n--; } } waiting(frames_);
    std::lock_guard<std::mutex> g(mu_);
    if (!isOpen() || size > 80 || args.size() > size) return false;
    uint8_t tx[kReport] = {};
    pack(tx + 1, cls, id, size, args);
    return HidD_SetFeature(h_, tx, kReport) != 0;
}

Status Channel::transact(uint8_t cls, uint8_t id, uint8_t size, const std::vector<uint8_t>& args,
                         std::vector<uint8_t>* out, int attempts) {
    if (!isOpen()) return Status::IoError;
    if (size > 80 || args.size() > size) return Status::Failed;
    Status last = Status::Timeout;
    for (int attempt = 0; attempt < attempts; attempt++) {
        if (attempt) Sleep(20u << (attempt < 4 ? attempt : 4));   // 40, 80, 160 ms: never hammer the radio
        for (int i = 0; i < 50 && frames_; i++) Sleep(1);
        std::lock_guard<std::mutex> g(mu_);
        uint8_t tx[kReport] = {};
        uint8_t* p = tx + 1;
        pack(p, cls, id, size, args);
        if (!HidD_SetFeature(h_, tx, kReport)) { last = Status::IoError; continue; }

        bool resend = false;
        for (int poll = 0; poll < 25 && !resend; poll++) {
            Sleep(poll == 0 ? 8 : 12);
            uint8_t rx[kReport] = {};
            if (!HidD_GetFeature(h_, rx, kReport)) { last = Status::IoError; resend = true; break; }
            const uint8_t* r = rx + 1;
            // Another program (Synapse) may have used the mailbox in between.
            if (r[1] != p[1] || r[6] != cls || r[7] != id) { last = Status::Busy; resend = true; break; }
            switch (r[0]) {
            case 0: case 1: last = Status::Busy; continue;       // still working: keep polling
            case 2:
                if (checksum(r) != r[88]) { last = Status::Failed; resend = true; break; }
                if (out) out->assign(r + 8, r + 8 + (std::min)((int)r[5], 80));
                return Status::Ok;
            case 3: last = Status::Failed; resend = true; break;
            case 4: last = Status::Timeout; resend = true; break;
            case 5: return Status::Unsupported;
            default: last = Status::Failed; resend = true; break;
            }
        }
    }
    return last;
}

} // namespace rz
