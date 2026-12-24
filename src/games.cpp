#include "games.h"
#include <algorithm>
#include <dwmapi.h>

namespace rz {

static GameWatch* g_watch;

std::wstring exeOf(HWND w) {
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    HANDLE p = pid ? OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid) : nullptr;
    if (!p) return {};
    wchar_t path[1024];
    DWORD n = 1024;
    std::wstring s;
    if (QueryFullProcessImageNameW(p, 0, path, &n)) {
        s.assign(path, n);
        s.erase(0, s.find_last_of(L'\\') + 1);
        std::transform(s.begin(), s.end(), s.begin(), towlower);
    }
    CloseHandle(p);
    return s;
}

bool coversScreen(HWND w) {
    if (!w || w == GetDesktopWindow() || w == GetShellWindow() || !IsWindowVisible(w) || IsIconic(w)) return false;
    RECT r;
    MONITORINFO mi{sizeof mi};
    if (!GetWindowRect(w, &r) || !GetMonitorInfoW(MonitorFromWindow(w, MONITOR_DEFAULTTONEAREST), &mi)) return false;
    const RECT& m = mi.rcMonitor;
    if (r.left > m.left || r.top > m.top || r.right < m.right || r.bottom < m.bottom) return false;
    return (GetWindowLongW(w, GWL_STYLE) & WS_CAPTION) != WS_CAPTION;     // maximized windows keep their caption
}

bool isGame(const std::wstring& exe, bool fullscreen, const std::vector<std::wstring>& games, bool fsIsGame) {
    if (exe.empty()) return fsIsGame && fullscreen;     // protected games refuse to be asked for their name
    if (std::find(games.begin(), games.end(), exe) != games.end()) return true;
    if (!fsIsGame || !fullscreen) return false;
    static const wchar_t* notGames[] = {L"explorer.exe", L"chrome.exe", L"msedge.exe", L"firefox.exe", L"brave.exe", L"opera.exe",
        L"vivaldi.exe", L"arc.exe", L"vlc.exe", L"mpc-hc64.exe", L"mpc-be64.exe", L"mpv.exe", L"potplayermini64.exe", L"video.ui.exe",
        L"microsoft.media.player.exe", L"wmplayer.exe", L"netflix.exe", L"plex.exe", L"powerpnt.exe", L"acrobat.exe", L"mstsc.exe",
        L"lockapp.exe", L"logonui.exe", L"searchhost.exe", L"startmenuexperiencehost.exe", L"shellexperiencehost.exe", L"snippingtool.exe",
        L"screenclippinghost.exe", L"applicationframehost.exe", L"rzlite.exe", L"obs64.exe", L"discord.exe"};
    for (auto n : notGames) if (exe == n) return false;
    return true;
}

std::vector<App> openApps() {
    std::vector<App> out;
    EnumWindows([](HWND w, LPARAM p) -> BOOL {
        auto& v = *(std::vector<App>*)p;
        if (!IsWindowVisible(w) || GetWindow(w, GW_OWNER) || (GetWindowLongW(w, GWL_EXSTYLE) & WS_EX_TOOLWINDOW)) return TRUE;
        DWORD cloaked = 0;
        DwmGetWindowAttribute(w, DWMWA_CLOAKED, &cloaked, sizeof cloaked);
        wchar_t t[120];
        if (cloaked || !GetWindowTextW(w, t, 120)) return TRUE;
        App a{exeOf(w), t};
        if (a.exe.empty() || a.exe == L"explorer.exe" || a.exe == L"rzlite.exe") return TRUE;
        for (auto& x : v) if (x.exe == a.exe) return TRUE;
        v.push_back(a);
        return v.size() < 60;
    }, (LPARAM)&out);
    return out;
}

void GameWatch::start(HWND wnd, std::function<void(bool, const std::wstring&)> changed) {
    if (hook_) return;
    wnd_ = wnd;
    changed_ = std::move(changed);
    g_watch = this;
    hook_ = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, hook, 0, 0, WINEVENT_OUTOFCONTEXT);
    stage_ = 0;
    check();
}

void GameWatch::stop() {
    if (hook_) UnhookWinEvent(hook_);
    hook_ = nullptr;
    if (wnd_) KillTimer(wnd_, kTimer);
    if (state_) report(false, L"");
    if (g_watch == this) g_watch = nullptr;
}

void GameWatch::configure(std::vector<std::wstring> games, bool fs) {
    if (games == games_ && fs == fsGame_) return;
    games_ = std::move(games);
    fsGame_ = fs;
    if (hook_) { stage_ = 0; check(); }
}

void CALLBACK GameWatch::hook(HWINEVENTHOOK, DWORD, HWND, LONG, LONG, DWORD, DWORD) {
    if (g_watch) { g_watch->stage_ = 0; g_watch->check(); }
}
void GameWatch::onTimer() { KillTimer(wnd_, kTimer); if (hook_) check(); }

void GameWatch::report(bool game, const std::wstring& exe) { state_ = game; if (changed_) changed_(game, exe); }

void GameWatch::check() {
    HWND w = GetForegroundWindow();
    std::wstring exe = exeOf(w);
    bool game = isGame(exe, coversScreen(w), games_, fsGame_);
    if (game) { leftAt_ = 0; if (!state_) report(true, exe); return; }
    if (state_) {
        // Alt-tabbing for a moment must not change the rate back and forth.
        ULONGLONG now = GetTickCount64();
        if (!leftAt_) leftAt_ = now;
        if (now - leftAt_ >= 4900) { leftAt_ = 0; report(false, exe); return; }
        SetTimer(wnd_, kTimer, 5000, nullptr);
        return;
    }
    // Games often open a small window first and go full screen a little later: look again twice, then rest.
    static const UINT again[] = {3000, 12000};
    if (fsGame_ && stage_ < 2) SetTimer(wnd_, kTimer, again[stage_++], nullptr);
}

} // namespace rz
