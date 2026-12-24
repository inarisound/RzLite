// RzLite: tray icon, single instance handling and low battery alerts.
#include <windows.h>
#include <shellapi.h>
#include <string>
#include "engine.h"
#include "games.h"
#include "mcp.h"
#include "activity.h"
#include "ui.h"
using namespace rz;

static constexpr UINT WM_TRAY = WM_APP + 1, WM_STATE = WM_APP + 2, WM_SHOWUI = WM_APP + 3;
static const wchar_t* kClass = L"RzLiteTray";
static UINT g_taskbarCreated;
static Engine g_engine;
static Ui* g_ui;
static NOTIFYICONDATAW g_nid{sizeof(NOTIFYICONDATAW)};
static std::vector<bool> g_alerted;
static bool g_demo;
static GameWatch g_games;
static PipeServer g_agents;
static MouseWatch g_used;

static std::wstring statusLine(size_t i, const Snapshot& s) {
    const DevStatus& d = s.dev[i];
    std::wstring t = models()[i].name;
    t += L": ";
    if (!d.present) return t + L"not connected";
    if (d.battery >= 0) t += std::to_wstring(d.battery) + L"%" + (d.charging ? L" charging" : L"") + (d.online ? L"" : L", asleep");
    else t += d.online ? L"connected" : L"asleep";
    return t;
}

static void updateTray() {
    Snapshot s = g_engine.snapshot();
    Config c = g_engine.config();
    std::wstring tip;
    for (size_t i = 0; i < s.dev.size(); i++)
        if (s.dev[i].present) tip += (tip.empty() ? L"" : L"\n") + statusLine(i, s);
    if (tip.empty()) tip = L"RzLite: no mouse connected";
    g_nid.uFlags = NIF_TIP | NIF_SHOWTIP;
    wcsncpy_s(g_nid.szTip, tip.c_str(), _TRUNCATE);
    Shell_NotifyIconW(NIM_MODIFY, &g_nid);

    g_alerted.resize(s.dev.size());
    for (size_t i = 0; i < s.dev.size(); i++) {
        const DevStatus& d = s.dev[i];
        if (d.battery < 0 || d.remembered) continue;
        if (d.charging || d.battery > c.alertPct + 5) g_alerted[i] = false;
        else if (d.battery <= c.alertPct && !g_alerted[i] && c.lowBatteryAlert) {
            g_alerted[i] = true;            // once per discharge
            NOTIFYICONDATAW n = g_nid;
            n.uFlags = NIF_INFO;
            n.dwInfoFlags = NIIF_WARNING;
            wcscpy_s(n.szInfoTitle, L"Mouse battery low");
            wcsncpy_s(n.szInfo, (std::wstring(models()[i].name) + L" is at " + std::to_wstring(d.battery) + L"%.").c_str(), _TRUNCATE);
            Shell_NotifyIconW(NIM_MODIFY, &n);
        }
    }
}

static void addTray(HWND h) {
    g_nid.hWnd = h;
    g_nid.uID = 1;
    g_nid.uFlags = NIF_ICON | NIF_MESSAGE;
    g_nid.uCallbackMessage = WM_TRAY;
    if (!g_nid.hIcon)
        g_nid.hIcon = (HICON)LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1), IMAGE_ICON,
                                        GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);
    Shell_NotifyIconW(NIM_ADD, &g_nid);
    updateTray();
}

static void trayMenu(HWND h) {
    Snapshot s = g_engine.snapshot();
    Config c = g_engine.config();
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING, 1, L"Open RzLite");
    SetMenuDefaultItem(m, 1, FALSE);
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    for (size_t i = 0; i < models().size(); i++) {
        if (!s.dev[i].present) continue;
        auto it = c.devices.find(models()[i].key);
        if (it != c.devices.end() && it->second.profiles.size() > 1) {
            HMENU sub = CreatePopupMenu();
            for (size_t p = 0; p < it->second.profiles.size() && p < 90; p++)
                AppendMenuW(sub, MF_STRING | ((int)p == it->second.active ? MF_CHECKED : 0), 100 * (i + 1) + p, it->second.profiles[p].name.c_str());
            AppendMenuW(m, MF_POPUP, (UINT_PTR)sub, statusLine(i, s).c_str());
        } else AppendMenuW(m, MF_STRING | MF_GRAYED, 0, statusLine(i, s).c_str());
    }
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, 2, L"Exit");
    POINT p;
    GetCursorPos(&p);
    SetForegroundWindow(h);
    int id = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY, p.x, p.y, 0, h, nullptr);
    PostMessageW(h, WM_NULL, 0, 0);
    DestroyMenu(m);
    if (id == 1) g_ui->show();
    else if (id == 2) DestroyWindow(h);
    else if (id >= 100) {
        size_t i = (size_t)id / 100 - 1;
        int p2 = id % 100;
        g_engine.edit([&](Config& cfg) {
            auto it = cfg.devices.find(models()[i].key);
            if (it != cfg.devices.end() && p2 < (int)it->second.profiles.size()) it->second.active = p2;
        });
    }
}

// The window hook is installed only while some profile switches its polling rate automatically.
static void watchGames(HWND h) {
    Config c = g_engine.config();
    bool want = false;
    for (auto& d : c.devices) if (!d.second.profiles.empty()) want |= d.second.cur().autoRate;
    g_games.configure(c.games, c.fullscreenIsGame);
    if (want) g_games.start(h, [](bool on, const std::wstring& exe) { g_engine.setGame(on, exe); });
    else g_games.stop();
    // The same goes for noticing when a mouse rests: only needed for lights that go out by themselves.
    bool rest = false;
    for (auto& m : models()) {
        auto it = c.devices.find(m.key);
        if (it != c.devices.end() && !it->second.profiles.empty() && !m.zones.empty()) rest |= it->second.cur().idleOffMin > 0;
    }
    if (rest && !g_demo) g_used.start(h, [](int model) { g_engine.mouseUsed(model); });
    else g_used.stop();
}

static void serveAgents() {
    if (!g_engine.config().agents) { g_agents.stop(); return; }
    g_agents.start({[] { return g_engine.config(); },
                    [](const std::function<void(Config&)>& fn, int force) { g_engine.edit(fn, force); },
                    [] { return g_engine.snapshot().dev; },
                    [](int days) { return g_engine.batteryHistory(days); }});
}

static LRESULT CALLBACK wndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == g_taskbarCreated && m) { addTray(h); return 0; }       // Explorer restarted
    switch (m) {
    case WM_TRAY:
        if (l == WM_LBUTTONUP || l == WM_LBUTTONDBLCLK) g_ui->show();
        else if (l == WM_RBUTTONUP) trayMenu(h);
        return 0;
    case WM_TIMER: if (w == GameWatch::kTimer) g_games.onTimer(); else if (w == MouseWatch::kTimer) g_used.onTimer(); return 0;
    case WM_INPUT: g_used.onInput((HRAWINPUT)l); break;
    case WM_STATE: watchGames(h); if (!g_demo) serveAgents(); updateTray(); g_ui->onState(); return 0;
    case WM_SHOWUI: g_ui->show(); return 0;
    case WM_POWERBROADCAST: if (w == PBT_APMRESUMEAUTOMATIC) g_engine.rescan(); return TRUE;
    case WM_ENDSESSION: if (w) { g_agents.stop(); g_engine.stop(); } return 0;           // flush settings before Windows ends us
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

static std::wstring configPath() {
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring dir = exe;
    dir.resize(dir.find_last_of(L'\\') + 1);
    std::wstring probe = dir + L"RzLite.write-test";
    HANDLE f = CreateFileW(probe.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (f != INVALID_HANDLE_VALUE) { CloseHandle(f); return dir + L"RzLite.ini"; }     // portable: next to the exe
    wchar_t base[MAX_PATH];
    if (!GetEnvironmentVariableW(L"LOCALAPPDATA", base, MAX_PATH)) return dir + L"RzLite.ini";
    std::wstring d = std::wstring(base) + L"\\RzLite";
    CreateDirectoryW(d.c_str(), nullptr);
    return d + L"\\RzLite.ini";
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, LPWSTR cmd, int) {
    if (wcsstr(cmd, L"--mcp")) return runMcp();
    const bool demo = wcsstr(cmd, L"--demo") != nullptr;       // runs beside a normal instance
    g_demo = demo;
    if (demo) kClass = L"RzLiteDemo";
    HANDLE once = demo ? nullptr : CreateMutexW(nullptr, TRUE, L"Local\\RzLite.SingleInstance");
    if (once && GetLastError() == ERROR_ALREADY_EXISTS) {
        if (HWND other = FindWindowW(kClass, nullptr)) {
            DWORD pid = 0;
            GetWindowThreadProcessId(other, &pid);
            AllowSetForegroundWindow(pid);
            PostMessageW(other, WM_SHOWUI, 0, 0);
        }
        return 0;
    }
    WNDCLASSW wc{};
    wc.lpfnWndProc = wndProc;
    wc.hInstance = inst;
    wc.lpszClassName = kClass;
    RegisterClassW(&wc);
    g_taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    HWND h = CreateWindowW(kClass, L"RzLite", WS_OVERLAPPED, 0, 0, 0, 0, nullptr, nullptr, inst, nullptr);
    Ui ui(inst, g_engine);
    g_ui = &ui;
    ui.rawInput = [](bool taken) { g_used.borrowed(taken); };
    g_engine.start(h, WM_STATE, configPath(), demo);
    addTray(h);
    if (!demo) serveAgents();
    if (!wcsstr(cmd, L"--tray")) ui.show();
    if (demo && ui.hwnd()) SetWindowTextW(ui.hwnd(), L"RzLite demo");

    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) { TranslateMessage(&m); DispatchMessageW(&m); }
    g_agents.stop();
    g_used.stop();
    g_games.stop();
    Shell_NotifyIconW(NIM_DELETE, &g_nid);
    g_engine.stop();
    if (once) CloseHandle(once);
    return 0;
}
