#include "activity.h"
#include <cwchar>
#include "model.h"

namespace rz {

void MouseWatch::listen(bool on) {
    if (lent_ || on == listening_) return;
    RAWINPUTDEVICE r{1, 2, (DWORD)(on ? RIDEV_INPUTSINK : RIDEV_REMOVE), on ? wnd_ : nullptr};
    if (RegisterRawInputDevices(&r, 1, sizeof r)) listening_ = on;
}

void MouseWatch::start(HWND wnd, std::function<void(int)> used) {
    if (running_) return;
    running_ = true;
    wnd_ = wnd;
    used_ = std::move(used);
    listen(true);
}

void MouseWatch::stop() {
    if (!running_) return;
    KillTimer(wnd_, kTimer);
    listen(false);
    running_ = false;
    known_.clear();
}

void MouseWatch::borrowed(bool byWindow) {
    if (byWindow) { lent_ = true; listening_ = false; return; }
    lent_ = false;
    if (running_) listen(true);
}

void MouseWatch::onInput(HRAWINPUT h) {
    if (!running_ || !listening_) return;           // left over from before we stopped listening
    RAWINPUTHEADER hd;
    UINT n = sizeof hd;
    if (GetRawInputData(h, RID_HEADER, &hd, &n, sizeof hd) == (UINT)-1) return;
    int model = -1;
    if (hd.hDevice) {
        auto it = known_.find(hd.hDevice);
        if (it == known_.end()) {
            wchar_t name[300] = L"";
            UINT len = 300;
            GetRawInputDeviceInfoW(hd.hDevice, RIDI_DEVICENAME, name, &len);
            _wcslwr_s(name);
            int m = -2;                             // some other mouse
            if (const wchar_t* p = wcsstr(name, L"vid_1532&pid_"))
                for (size_t i = 0; i < models().size(); i++) { int pid = (int)wcstol(p + 13, nullptr, 16); if (pid == models()[i].pidWired || pid == models()[i].pidDongle) m = (int)i; }
            it = known_.emplace(hd.hDevice, m).first;
        }
        model = it->second;
    }
    listen(false);
    SetTimer(wnd_, kTimer, 500, nullptr);
    if (model != -2) used_(model);
}

void MouseWatch::onTimer() { KillTimer(wnd_, kTimer); if (running_) listen(true); }

} // namespace rz
