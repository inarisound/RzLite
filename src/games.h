// Tells whether the program in front is a game. Driven by window-change events, never polls.
#pragma once
#include <windows.h>
#include <functional>
#include <string>
#include <vector>

namespace rz {

struct App { std::wstring exe, title; };        // exe: lower case file name
std::vector<App> openApps();                    // programs with a visible window, for the "add game" menu
std::wstring exeOf(HWND w);
bool coversScreen(HWND w);
bool isGame(const std::wstring& exe, bool fullscreen, const std::vector<std::wstring>& games, bool fullscreenIsGame);

class GameWatch {
public:
    ~GameWatch() { stop(); }
    // Call from a thread with a message loop. `changed` receives (is game, exe name).
    void start(HWND timerWindow, std::function<void(bool, const std::wstring&)> changed);
    void stop();
    void configure(std::vector<std::wstring> games, bool fullscreenIsGame);
    void onTimer();                             // forward WM_TIMER with id kTimer
    static constexpr UINT_PTR kTimer = 77;
private:
    static void CALLBACK hook(HWINEVENTHOOK, DWORD, HWND, LONG, LONG, DWORD, DWORD);
    void check();
    void report(bool game, const std::wstring& exe);
    HWINEVENTHOOK hook_ = nullptr;
    HWND wnd_ = nullptr;
    std::function<void(bool, const std::wstring&)> changed_;
    std::vector<std::wstring> games_;
    bool fsGame_ = true, state_ = false;
    int stage_ = 0;
    ULONGLONG leftAt_ = 0;
};

} // namespace rz
