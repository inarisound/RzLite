// Notices which mouse is being used, by asking Windows for raw input. After each packet it stops listening for a
// moment, so a mouse sending 1000 reports per second costs two wake-ups per second, and a resting one costs none.
#pragma once
#include <windows.h>
#include <functional>
#include <map>

namespace rz {

class MouseWatch {
public:
    // `used` receives the model index, or -1 for input that belongs to no particular device (remote control).
    void start(HWND wnd, std::function<void(int)> used);
    void stop();
    void onInput(HRAWINPUT h);
    void onTimer();                 // forward WM_TIMER with id kTimer
    void borrowed(bool byWindow);   // raw input exists once per process; the settings window needs it for its test
    static constexpr UINT_PTR kTimer = 78;
private:
    void listen(bool on);
    HWND wnd_ = nullptr;
    std::function<void(int)> used_;
    std::map<HANDLE, int> known_;
    bool running_ = false, listening_ = false, lent_ = false;
};

} // namespace rz
