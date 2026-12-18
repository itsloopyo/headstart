// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "display_modes.h"

#include <Windows.h>
#include <dxgi.h>

#include <atomic>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

#include <cameraunlock/logging/file_log.h>

#include "feature_log.h"
#include "game_window.h"
#include "layout.h"
#include "resolution.h"
#include "window_style.h"

namespace uht::bondi::display_modes {
namespace {

namespace log = ::cameraunlock::logging;

// The game's string: the text, its length, and a capacity whose low bit says
// the buffer is not the string's to free. The game copies one it is handed.
struct AString {
    const char* text;
    std::uint16_t length;
    std::uint16_t capacity;
};
constexpr std::uint16_t kBorrowed = 1;

using FindFn = std::uint8_t*(__thiscall*)(void* registry, const char* name);
using AddFn = void(__stdcall*)(std::uint8_t* setting, const AString* value);
using SortFn = void(__cdecl*)(std::uint8_t* begin, std::uint8_t* end);
using SetPendingFn = void(__thiscall*)(std::uint8_t* setting, const char* value);

scan::Image g_image;
layout::Resolution g_r;
std::wstring g_chosenFile;
std::atomic<bool> g_armed{false};

// The main thread's from here.
bool g_started = false;
std::uint8_t* g_setting = nullptr;
std::vector<std::string> g_added;
std::string g_active;
std::string g_chosen;

template <class T>
T& At(std::uint8_t* object, std::uint32_t offset) {
    return *reinterpret_cast<T*>(object + offset);
}

BOOL CALLBACK AddMonitorShape(HMONITOR monitor, HDC, LPRECT, LPARAM out) {
    MONITORINFOEXW info = {};
    info.cbSize = sizeof(info);
    DEVMODEW mode = {};
    mode.dmSize = sizeof(mode);
    // The desktop's own mode: in exclusive full screen the current one is the game's.
    if (!GetMonitorInfoW(monitor, &info) || !EnumDisplaySettingsW(info.szDevice, ENUM_REGISTRY_SETTINGS, &mode)) {
        log::Line("display: a monitor's mode could not be read (error %lu); its shape is not added", GetLastError());
        return TRUE;
    }
    const float shape = float(mode.dmPelsWidth) / float(mode.dmPelsHeight);
    log::Line("display: monitor %lux%lu, aspect %.4f", mode.dmPelsWidth, mode.dmPelsHeight, shape);
    reinterpret_cast<std::vector<float>*>(out)->push_back(shape);
    return TRUE;
}

// The commit takes the settings in EDI.
void Commit(void* settings, void* commit) {
    __asm {
        push edi
        mov edi, settings
        call commit
        pop edi
    }
}

std::string ReadChosen() {
    const HANDLE file = CreateFileW(g_chosenFile.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        if (GetLastError() != ERROR_FILE_NOT_FOUND) log::Line("display: the chosen resolution could not be read (error %lu)", GetLastError());
        return {};
    }
    char text[32];
    DWORD read = 0;
    const BOOL ok = ReadFile(file, text, sizeof text, &read, nullptr);
    const DWORD error = GetLastError();
    CloseHandle(file);
    if (!ok) {
        log::Line("display: the chosen resolution could not be read (error %lu)", error);
        return {};
    }
    return std::string(text, read);
}

void KeepChosen(const std::string& chosen) {
    if (chosen == g_chosen) return;
    if (chosen.empty()) {
        if (DeleteFileW(g_chosenFile.c_str())) {
            g_chosen.clear();
            log::Line("display: the game keeps %s itself", g_active.c_str());
        } else log::Line("display: the resolution chosen before could not be forgotten (error %lu)", GetLastError());
        return;
    }
    const HANDLE file = CreateFileW(g_chosenFile.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    DWORD wrote = 0;
    const bool ok = file != INVALID_HANDLE_VALUE && WriteFile(file, chosen.data(), DWORD(chosen.size()), &wrote, nullptr) && wrote == chosen.size();
    const DWORD error = GetLastError();
    if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
    if (ok) {
        g_chosen = chosen;
        log::Line("display: %s is kept for the next start", chosen.c_str());
    } else log::Line("display: %s could not be kept for the next start (error %lu)", chosen.c_str(), error);
}

bool Added(const std::string& text) {
    for (const std::string& a : g_added)
        if (a == text) return true;
    return false;
}

void AddModes() {
    const auto* modes = *reinterpret_cast<const std::uint8_t* const*>(g_r.modes);
    const std::uint32_t count = *reinterpret_cast<const std::uint32_t*>(g_r.modeCount);
    if (!modes || !count) throw std::runtime_error("the game read no Direct3D 11 display modes");
    std::vector<float> shapes;
    if (!EnumDisplayMonitors(nullptr, nullptr, AddMonitorShape, reinterpret_cast<LPARAM>(&shapes)) || shapes.empty())
        throw std::runtime_error("no monitor's shape could be read");
    std::vector<resolution::Mode> read(count);
    for (std::uint32_t i = 0; i < count; ++i) std::memcpy(&read[i], modes + i * sizeof(DXGI_MODE_DESC), sizeof(resolution::Mode));
    const std::vector<std::string> wanted = resolution::OfShapes(read.data(), read.size(), shapes);
    if (wanted.empty()) {
        log::Line("display: none of the %u modes the game read has a monitor's shape, so none was added", count);
        return;
    }
    for (const std::string& mode : wanted) {
        const std::uint8_t* end = At<std::uint8_t*>(g_setting, g_r.optionsEnd);
        const std::uint8_t* begin = At<std::uint8_t*>(g_setting, g_r.options);
        const auto before = end - begin;
        const AString value{mode.c_str(), static_cast<std::uint16_t>(mode.size()), kBorrowed};
        reinterpret_cast<AddFn>(g_r.add)(g_setting, &value);
        // The game leaves out one it lists already.
        if (At<std::uint8_t*>(g_setting, g_r.optionsEnd) - At<std::uint8_t*>(g_setting, g_r.options) != before) g_added.push_back(mode);
    }
    if (g_added.empty()) {
        log::Line("display: the game already offers every mode of the monitors' shapes");
        return;
    }
    reinterpret_cast<SortFn>(g_r.sort)(At<std::uint8_t*>(g_setting, g_r.options), At<std::uint8_t*>(g_setting, g_r.optionsEnd));
    std::string all;
    for (const std::string& a : g_added) all += (all.empty() ? "" : ", ") + a;
    log::Line("display: added to the game's display options: %s", all.c_str());
}

// Whether the game runs in a window that a picture of this resolution would
// make as large as its monitor.
bool TooLargeForTheWindow(const std::string& text) {
    const HWND window = GameWindow();
    if (!window || !RunsInAWindow(GetWindowLongW(window, GWL_STYLE))) return false;
    MONITORINFO info = {sizeof(info)};
    if (!GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &info))
        throw std::runtime_error("the game window's monitor could not be read (error " + std::to_string(GetLastError()) + ")");
    const RECT& m = info.rcMonitor;
    return !resolution::FitsInAWindow(text, m.right - m.left, m.bottom - m.top);
}

void Begin() {
    auto* settings = *reinterpret_cast<std::uint8_t**>(g_r.settings);
    if (!settings) throw std::runtime_error("the game has no settings yet");
    std::uint8_t* setting = reinterpret_cast<FindFn>(g_r.find)(settings + g_r.registry, g_r.name);
    if (!setting) throw std::runtime_error("the game has no Resolution setting");
    if (const char* name = scan::ClassName(g_image, setting); std::strcmp(name, layout::kTextSettingClass) != 0)
        throw std::runtime_error(std::string("the game's Resolution setting is a ") + name);
    g_setting = setting;
    AddModes();
    g_active = At<AString>(g_setting, g_r.value).text;
    // A resolution given on the command line stands over the setting.
    if (At<std::uint8_t>(g_setting, g_r.overridden)) {
        log::Line("display: the resolution is set on the game's command line and is left as it is");
        g_setting = nullptr;
        return;
    }
    g_chosen = ReadChosen();
    const std::string restore = resolution::ToRestore(g_chosen, g_active, g_added);
    if (restore.empty()) {
        if (g_chosen.empty()) return;
        if (resolution::IsFallback(g_active)) log::Line("display: %s, chosen before, is not a mode of this monitor now, and is kept for when it is", g_chosen.c_str());
        else KeepChosen({});
        return;
    }
    if (TooLargeForTheWindow(restore)) {
        log::Line("display: %s, chosen before, is as large as the monitor and the game is set to run in a window, so the game stays at %s and the choice "
                  "is kept for full screen",
                  restore.c_str(), g_active.c_str());
        return;
    }
    const auto setPending = *reinterpret_cast<SetPendingFn*>(At<std::uint8_t*>(g_setting, 0) + g_r.setPending);
    setPending(g_setting, restore.c_str());
    Commit(settings, g_r.commit);
    const std::string fallback = g_active;
    g_active = At<AString>(g_setting, g_r.value).text;
    log::Line("display: the game had gone back to %s; %s was chosen before, %s was applied and the game now has %s", fallback.c_str(),
              g_chosen.c_str(), restore.c_str(), g_active.c_str());
}

}  // namespace

void Find(const scan::Image& image, const std::wstring& chosenFile) {
    g_image = image;
    g_r = layout::FindResolution(image);
    g_chosenFile = chosenFile;
}

void Arm() { g_armed.store(true, std::memory_order_release); }

void Frame() {
    if (!g_armed.load(std::memory_order_acquire)) return;
    if (!g_started) {
        g_started = true;
        try {
            Begin();
            feature::On("display-modes");
        } catch (const std::exception& e) {
            g_setting = nullptr;
            feature::Off("display-modes", e.what());
        }
    }
    if (!g_setting) return;
    const AString& value = At<AString>(g_setting, g_r.value);
    if (g_active.size() == value.length && std::memcmp(g_active.data(), value.text, value.length) == 0) return;
    g_active.assign(value.text, value.length);
    KeepChosen(Added(g_active) ? g_active : std::string());
}

}  // namespace uht::bondi::display_modes
