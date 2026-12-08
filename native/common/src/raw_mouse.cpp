// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "raw_mouse.h"

#include <atomic>
#include <future>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include <cameraunlock/logging/file_log.h>

namespace uht::raw_mouse {
namespace {

namespace log = ::cameraunlock::logging;

// The HID usage page and usage of a mouse (generic desktop, mouse).
constexpr USHORT kUsagePage = 0x01, kUsageMouse = 0x02;

// INPUTSINK: the raw mouse comes to `window` whether or not it has the focus.
bool RegisterRawMouse(HWND window) {
    const RAWINPUTDEVICE device{kUsagePage, kUsageMouse, RIDEV_INPUTSINK, window};
    return RegisterRawInputDevices(&device, 1, sizeof(device)) != 0;
}

// Counts since the last Take. Written by the thread the raw input comes to.
std::atomic<long> g_countsX{0};
std::atomic<long> g_countsY{0};
std::atomic<long> g_wheel{0};

std::atomic<bool> g_heardOwn{false}, g_heardGame{false};

// Movement while another process has the foreground is the mouse moving
// something else, so it is dropped as it comes rather than kept for the view.
void Count(LPARAM lparam, std::atomic<bool>& heard, const char* where) {
    if (!GameHasForeground()) return;
    RAWINPUT input{};
    UINT size = sizeof(input);
    if (GetRawInputData(reinterpret_cast<HRAWINPUT>(lparam), RID_INPUT, &input, &size, sizeof(RAWINPUTHEADER)) !=
            static_cast<UINT>(-1) &&
        input.header.dwType == RIM_TYPEMOUSE) {
        if (input.data.mouse.usButtonFlags & RI_MOUSE_WHEEL)
            g_wheel.fetch_add(static_cast<SHORT>(input.data.mouse.usButtonData), std::memory_order_relaxed);
        if (input.data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE) return;
        g_countsX.fetch_add(input.data.mouse.lLastX, std::memory_order_relaxed);
        g_countsY.fetch_add(input.data.mouse.lLastY, std::memory_order_relaxed);
        if ((input.data.mouse.lLastX || input.data.mouse.lLastY) && !heard.exchange(true))
            log::Line("raw mouse: the first mouse movement came to %s", where);
    }
}

LRESULT CALLBACK RawProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_INPUT) Count(lparam, g_heardOwn, "the module's own window");
    return DefWindowProcW(window, message, wparam, lparam);
}

// The game window's own procedure, which every message is handed on to.
WNDPROC g_gameProc = nullptr;
HWND g_listened = nullptr;

LRESULT CALLBACK GameProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    // Read before the game's procedure, which hands the input back to Windows.
    if (message == WM_INPUT) Count(lparam, g_heardGame, "the game's window");
    return CallWindowProcW(g_gameProc, window, message, wparam, lparam);
}

// Raw input goes to a window, so the module keeps a message-only one with a
// thread to pump it. Registering it takes the raw mouse from any other window
// of the process, so a game that registers raw mouse input itself is read
// through ListenOn instead.
void RawThread(std::promise<std::string> started) {
    WNDCLASSEXW cls{};
    cls.cbSize = sizeof(cls);
    cls.lpfnWndProc = &RawProc;
    cls.hInstance = GetModuleHandleW(nullptr);
    cls.lpszClassName = L"UniversalHeadTrackingMouseLook";
    if (!RegisterClassExW(&cls)) {
        started.set_value("RegisterClassEx failed (" + std::to_string(GetLastError()) + ")");
        return;
    }
    const HWND window = CreateWindowExW(0, cls.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, cls.hInstance, nullptr);
    if (!window) {
        started.set_value("CreateWindowEx failed (" + std::to_string(GetLastError()) + ")");
        return;
    }
    // This window never has the focus, the game's does.
    if (!RegisterRawMouse(window)) {
        started.set_value("RegisterRawInputDevices failed (" + std::to_string(GetLastError()) + ")");
        return;
    }
    started.set_value({});
    MSG message;
    while (GetMessageW(&message, nullptr, 0, 0) > 0) DispatchMessageW(&message);
}

// Raw mouse input goes to one window a process, and a game can take it off
// (RIDEV_REMOVE). With none registered, it is registered for the game's window.
void KeepRegistered() {
    // Asked every drawn frame, so the buffer is kept and read in one call, grown only when
    // the game registers more devices than it holds.
    static std::vector<RAWINPUTDEVICE> devices(8);
    UINT count = static_cast<UINT>(devices.size());
    UINT got = GetRegisteredRawInputDevices(devices.data(), &count, sizeof(RAWINPUTDEVICE));
    if (got == static_cast<UINT>(-1) && GetLastError() == ERROR_INSUFFICIENT_BUFFER) {
        devices.resize(count);
        got = GetRegisteredRawInputDevices(devices.data(), &count, sizeof(RAWINPUTDEVICE));
    }
    if (got == static_cast<UINT>(-1))
        throw std::runtime_error("raw mouse: the registered raw input devices were not read (" + std::to_string(GetLastError()) + ")");
    for (UINT i = 0; i < got; ++i)
        if (devices[i].usUsagePage == kUsagePage && devices[i].usUsage == kUsageMouse) return;
    if (!RegisterRawMouse(g_listened))
        throw std::runtime_error("raw mouse: the raw mouse was not registered again (" + std::to_string(GetLastError()) + ")");
    log::Line("raw mouse: nothing had the raw mouse input, so it is registered for the game's window");
}

}  // namespace

bool GameHasForeground() {
    DWORD process = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &process);
    return process == GetCurrentProcessId();
}

void Start() {
    std::promise<std::string> started;
    std::future<std::string> result = started.get_future();
    // Runs until the process ends; nothing joins a thread at exit.
    std::thread(RawThread, std::move(started)).detach();
    if (const std::string why = result.get(); !why.empty()) throw std::runtime_error("raw mouse: " + why);
    log::Line("raw mouse: raw mouse input registered");
}

void ListenOn(HWND window) {
    if (g_listened == window) {
        KeepRegistered();
        return;
    }
    if (g_listened) throw std::logic_error("raw mouse: already reads another window's raw input");
    // Set before the swap: the window's thread may hand GameProc a message at once.
    g_gameProc = reinterpret_cast<WNDPROC>(GetWindowLongPtrW(window, GWLP_WNDPROC));
    if (!g_gameProc) throw std::runtime_error("raw mouse: the game window's procedure was not read (" + std::to_string(GetLastError()) + ")");
    if (!SetWindowLongPtrW(window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&GameProc)))
        throw std::runtime_error("raw mouse: the game window's procedure was not replaced (" + std::to_string(GetLastError()) + ")");
    g_listened = window;
    log::Line("raw mouse: also reads the raw mouse input sent to the game's window");
}

Counts Take() {
    return {g_countsX.exchange(0, std::memory_order_relaxed), g_countsY.exchange(0, std::memory_order_relaxed),
            g_wheel.exchange(0, std::memory_order_relaxed)};
}

}  // namespace uht::raw_mouse
