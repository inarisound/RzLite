// Background thread: owns the HID handles and one Session per supported mouse.
// It sleeps in WaitForMultipleObjects until hardware, the UI or a timer needs it.
#pragma once
#include <windows.h>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include "batterylog.h"
#include "session.h"

namespace rz {

struct Snapshot {
    std::vector<DevStatus> dev;     // same order as models()
    bool game = false;              // a game is in front (only tracked when a profile uses it)
    std::wstring gameExe;
    bool synapse = false;           // Razer Synapse is running
    bool saveFailed = false;
};

class Engine {
public:
    Engine();
    ~Engine();
    void start(HWND notify, UINT msg, std::wstring configPath, bool demo = false);     // demo: no hardware, no file
    void stop();
    Config config();
    Snapshot snapshot();
    // Edits the settings; the affected mouse is updated right away or when it wakes up.
    // `force` (model index) also sends DPI stage and wheel mode when the file already has that value,
    // because the buttons on the mouse can have changed them.
    void edit(const std::function<void(Config&)>& fn, int force = -1);
    void refresh();                 // window opened: update battery and Synapse state
    void mouseUsed(int model);      // -1: unknown which one
    void tryRest(int model, int what);      // show the resting animation now: 1 all of it, 2 only waking up, 0 stop
    void setGame(bool active, const std::wstring& exe);
    std::vector<BatterySample> batteryHistory(int days);     // reads the file
    std::wstring batteryFile();
    void rescan();                  // devices changed or the PC resumed from sleep

private:
    struct Impl;
    void run();
    std::unique_ptr<Impl> d_;
    std::thread thread_;
};

} // namespace rz
