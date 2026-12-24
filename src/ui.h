#pragma once
#include <windows.h>
#include <functional>
#include <memory>
#include "engine.h"

namespace rz {

bool autostartEnabled();
bool setAutostart(bool on);

// The settings window. It exists only while open; closing it frees everything.
class Ui {
public:
    Ui(HINSTANCE inst, Engine& engine);
    ~Ui();
    void show();
    void onState();         // engine reported a change
    bool isOpen() const;
    HWND hwnd() const;
    std::function<void(bool)> rawInput;     // told when the window takes over or returns raw mouse input
private:
    struct Impl;
    std::unique_ptr<Impl> d_;
};

} // namespace rz
