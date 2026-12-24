// Low-level Razer "protocol 2.5" transport over HID feature reports.
#pragma once
#include <windows.h>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace rz {

enum class Status {
    Ok,
    Busy,          // device kept answering "busy"
    Failed,        // device rejected the command
    Timeout,       // dongle is present but the mouse did not answer (asleep / off)
    Unsupported,   // command not implemented by this firmware
    IoError,       // USB/HID level failure (unplugged)
};
const char* statusName(Status s);

struct HidPath {
    std::wstring path;
    std::wstring container;     // groups the interfaces of one physical device
    uint16_t pid = 0;
    int iface = -1;             // USB interface number (MI_xx)
    int collection = -1;        // HID top level collection (COLxx)
    uint16_t usagePage = 0, usage = 0;
    uint16_t featureLen = 0, inputLen = 0;
};
std::vector<HidPath> enumerateRazer();

// One control channel. The engine thread opens it and sends commands; the lighting thread only posts frames.
// A command holds the lock for one attempt (a few ms), never while waiting to try again.
class Channel {
public:
    Channel() = default;
    ~Channel() { close(); }
    Channel(const Channel&) = delete;
    Channel& operator=(const Channel&) = delete;

    bool open(const std::wstring& path);
    void close();
    bool isOpen() const { return h_ != INVALID_HANDLE_VALUE; }

    // Sends one command and waits for its answer. `size` is the protocol's data
    // size field. `out` receives that many payload bytes on success.
    Status transact(uint8_t cls, uint8_t id, uint8_t size, const std::vector<uint8_t>& args,
                    std::vector<uint8_t>* out = nullptr, int attempts = 4);

    bool post(uint8_t cls, uint8_t id, uint8_t size, const std::vector<uint8_t>& args);     // no answer awaited

private:
    void pack(uint8_t* packet90, uint8_t cls, uint8_t id, uint8_t size, const std::vector<uint8_t>& args);
    std::mutex mu_;
    std::atomic<int> frames_{0};        // frames waiting for the lock: they go before the next command
    HANDLE h_ = INVALID_HANDLE_VALUE;
    uint8_t txn_ = 0;
};

uint8_t checksum(const uint8_t* packet90);

} // namespace rz
