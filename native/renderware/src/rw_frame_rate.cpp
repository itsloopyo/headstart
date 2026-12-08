// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "rw_frame_rate.h"

#include <chrono>
#include <cstdint>
#include <cstring>
#include <exception>
#include <fstream>
#include <optional>
#include <thread>
#include <vector>

#include <cameraunlock/logging/file_log.h>

#include "feature_log.h"
#include "memory.h"
#include "rw_live.h"

namespace uht::rw::frame_rate {
namespace {

namespace log = cameraunlock::logging;

constexpr auto kLookEvery = std::chrono::seconds(2);

// The refresh of the display the window is on, 0 when it cannot be read (no
// window yet, or a driver that reports its default rate as 0 or 1).
int RefreshOf(HWND window) {
    if (!window) return 0;
    MONITORINFOEXW info{};
    info.cbSize = sizeof(info);
    if (!GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &info)) return 0;
    DEVMODEW mode{};
    mode.dmSize = sizeof(mode);
    if (!EnumDisplaySettingsW(info.szDevice, ENUM_CURRENT_SETTINGS, &mode)) return 0;
    return mode.dmDisplayFrequency > 1 ? static_cast<int>(mode.dmDisplayFrequency) : 0;
}

// The constants lie in the game's code, which is not writable: the page is
// opened for the write and closed again. The game's main thread runs that
// code meanwhile, so each write is one aligned store where it can be: the
// limit is read whole, old or new.
bool Write(std::uintptr_t at, std::uint32_t value, std::size_t bytes, DWORD& error) {
    DWORD old = 0;
    if (!VirtualProtect(reinterpret_cast<void*>(at), bytes, PAGE_EXECUTE_READWRITE, &old)) {
        error = GetLastError();
        return false;
    }
    if (bytes == 1) *reinterpret_cast<volatile std::uint8_t*>(at) = static_cast<std::uint8_t>(value);
    else if (bytes == 2) *reinterpret_cast<volatile std::uint16_t*>(at) = static_cast<std::uint16_t>(value);
    else if (at % 4 == 0) InterlockedExchange(reinterpret_cast<volatile LONG*>(at), static_cast<LONG>(value));
    else *reinterpret_cast<volatile std::uint32_t*>(at) = value;  // one mov, inside one cache line (Start checks)
    DWORD ignored = 0;
    VirtualProtect(reinterpret_cast<void*>(at), bytes, old, &ignored);
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(at), bytes);
    return true;
}

struct Extra {
    std::string name;
    std::uintptr_t at = 0;
    std::size_t bytes = 0;
    std::uint32_t game = 0, set = 0;
};

// A floor on the game's time step ([frame_rate] step_floors): `at` is the
// operand in the game's code, `game` the address it holds, `floor` the value
// there. While the rate is raised the operand holds `copy`, the backend's own.
struct Floor {
    std::string name;
    std::uintptr_t at = 0;
    std::uint32_t game = 0;
    double floor = 0;
    profile::Holds holds = profile::Holds::F32;
    void* copy = nullptr;
};

// The backend's copies of the floors. The game's code points at them while the
// rate is raised; the backend is never unloaded while the game runs.
alignas(8) double gF64[profile::kMostStepFloors];
alignas(8) float gF32[profile::kMostStepFloors];

// One aligned store, which the game's FPU load reads whole, old or new.
void SetCopy(const Floor& f, double value) {
    if (f.holds == profile::Holds::F64) {
        LONG64 bits;
        std::memcpy(&bits, &value, sizeof(bits));
        InterlockedExchange64(reinterpret_cast<volatile LONG64*>(f.copy), bits);
    } else {
        const float v = static_cast<float>(value);
        LONG bits;
        std::memcpy(&bits, &v, sizeof(bits));
        InterlockedExchange(reinterpret_cast<volatile LONG*>(f.copy), bits);
    }
}

#ifdef UHT_DEV_INPUT
std::optional<int> DevRate(const std::wstring& dir) {
    std::ifstream in(dir + L"\\CameraUnlockFps.txt");
    int fps = 0;
    if (in >> fps && fps >= 1 && fps <= 1000) return fps;
    return std::nullopt;
}
#endif

// A store crossing a cache line is not one store.
bool CrossesLine(std::uintptr_t a, std::size_t bytes) { return (a & 63) + bytes > 64; }

// The [frame_rate] while_raised values as they read now; empty when each can
// be read and written in one store, else why not.
std::string ReadExtras(const profile::Profile& p, std::vector<Extra>& out) {
    for (const profile::RaisedWrite& rw : p.frameRate->whileRaised) {
        Extra e;
        e.name = rw.value;
        e.at = live::AddressOf(rw.value);
        e.bytes = profile::WidthBytes(p.values.at(rw.value).width);
        e.set = rw.set;
        const std::optional<double> v = live::Number(rw.value);
        if (!e.at || !v || CrossesLine(e.at, e.bytes)) return rw.value + " cannot be read, or written in one store";
        e.game = static_cast<std::uint32_t>(*v);
        out.push_back(e);
    }
    return {};
}

// The [frame_rate] step_floors as they read now, each given its copy; empty
// when each points at a floor on the time step, else why not.
std::string ReadFloors(const profile::FrameRate& f, std::vector<Floor>& out) {
    for (const profile::StepFloor& sf : f.stepFloors) {
        Floor fl;
        fl.name = sf.value;
        fl.holds = sf.holds;
        fl.at = live::AddressOf(sf.value);
        const std::optional<double> v = live::Number(sf.value);
        if (!fl.at || !v || CrossesLine(fl.at, 4)) return "the floor on the game's time step " + sf.value + " cannot be read, or written in one store";
        fl.game = static_cast<std::uint32_t>(*v);
        std::optional<double> floor;
        if (sf.holds == profile::Holds::F64) floor = mem::Read<double>(fl.game);
        else if (const std::optional<float> f32 = mem::Read<float>(fl.game)) floor = *f32;
        // A floor on a step is a short time: anything else means the shape found some other constant.
        if (!floor || !(*floor >= 1e-6) || !(*floor < 1000))
            return sf.value + " does not point at a floor on the time step (it holds " +
                   (floor ? std::to_string(*floor) : std::string("nothing readable")) + ")";
        fl.floor = *floor;
        const std::size_t i = out.size();
        fl.copy = sf.holds == profile::Holds::F64 ? static_cast<void*>(&gF64[i]) : static_cast<void*>(&gF32[i]);
        out.push_back(fl);
    }
    return {};
}

// What the limiter thread writes, and the game's own values it puts back.
struct Limit {
    profile::FrameRate f;
    std::function<HWND()> window;
    std::wstring dir;
    std::uintptr_t at = 0;
    int gameFps = 0;
    std::vector<Extra> extras;
    std::vector<Floor> floors;
};

// The limit first, so no frame runs at the raised rate with the game's own constants. If the limit
// cannot be put back the floors stay lowered: the game's own floor at a raised rate runs it fast.
// Empty when every write went in, else which did not and the error of each.
std::string PutBack(const Limit& l) {
    DWORD error = 0;
    if (!Write(l.at, static_cast<std::uint32_t>(l.gameFps), 4, error))
        return "the frame limit " + l.f.limit + " (error " + std::to_string(error) +
               "), so the other constants and the time step floors were left";
    std::string failed;
    const auto note = [&](const std::string& name) {
        failed += (failed.empty() ? "" : ", ") + name + " (error " + std::to_string(error) + ")";
    };
    for (const Extra& e : l.extras)
        if (!Write(e.at, e.game, e.bytes, error)) note(e.name);
    for (const Floor& fl : l.floors)
        if (!Write(fl.at, fl.game, 4, error)) note("the time step floor " + fl.name);
    return failed;
}

// Takes the game from `written` fps to `target`; false (with `error`) when a
// write failed.
bool MoveTo(const Limit& l, int written, int target, DWORD& error) {
    const bool raised = target != l.gameFps;
    // The other constants change first when raising and last when lowering, so the raised rate
    // never runs with what holds only at the game's own.
    bool ok = true;
    const auto extrasTo = [&](bool raise) {
        for (const Extra& e : l.extras) ok = ok && Write(e.at, raise ? e.set : e.game, e.bytes, error);
    };
    // The floors go to the new rate's before a faster rate and after a slower one, so no frame
    // runs with a floor meant for a slower rate.
    const auto floorsTo = [&](int fps) {
        for (const Floor& fl : l.floors) {
            if (fps == l.gameFps) {
                ok = ok && Write(fl.at, fl.game, 4, error);
                continue;
            }
            SetCopy(fl, FloorAt(fl.floor, l.gameFps, fps));
            ok = ok && Write(fl.at, static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(fl.copy)), 4, error);
        }
    };
    const bool faster = target > written;
    if (raised) extrasTo(true);
    if (faster) floorsTo(target);
    ok = ok && Write(l.at, static_cast<std::uint32_t>(target), 4, error);
    if (!faster) floorsTo(target);
    if (!raised) extrasTo(false);
    return ok;
}

// The limiter thread: every kLookEvery, the rate the game is held to follows
// the display's refresh (or the profile's fps) until the backend stops.
void Hold(const Limit& l) {
    const profile::FrameRate& f = l.f;
    const int gameFps = l.gameFps;
    try {
        int written = gameFps;
        int lastRefresh = -1, goodRefresh = 0;
        // The feature line: on while the rate is raised, off with why while it is not.
        enum class Said { Nothing, On, Off } said = Said::Nothing;
        for (;;) {
            if (live::Failed()) {
                if (const std::string failed = PutBack(l); failed.empty())
                    log::Line("frame-rate: the backend stopped, so the game's own %d fps and constants are back", gameFps);
                else
                    log::Line("frame-rate: the backend stopped, and the game's own %d fps and constants are not all back; not written: %s",
                              gameFps, failed.c_str());
                return;
            }
            // A window being made again or a mode change can hide the refresh for a moment; the last one read stands.
            if (const int r = RefreshOf(l.window())) goodRefresh = r;
            const int refresh = goodRefresh;
            int wanted = f.fps ? f.fps : refresh;
            const char* source = f.fps ? "the profile's" : "the display's refresh";
#ifdef UHT_DEV_INPUT
            if (const std::optional<int> dev = DevRate(l.dir)) wanted = *dev, source = "CameraUnlockFps.txt's";
#endif
            if (!f.fps && refresh != lastRefresh) {
                lastRefresh = refresh;
                if (refresh) log::Line("frame-rate: the game's display refreshes at %d Hz", refresh);
                else log::Line("frame-rate: the display's refresh cannot be read; the game keeps its own %d fps", gameFps);
            }
            const int target = wanted ? Target(wanted, f.wholeMs, gameFps) : gameFps;
            if (target != written) {
                DWORD error = 0;
                const bool raised = target != gameFps;
                if (!MoveTo(l, written, target, error)) {
                    if (const std::string failed = PutBack(l); failed.empty())
                        log::Line("frame-rate: the game's code could not be written (error %lu); its own %d fps and constants are back",
                                  error, gameFps);
                    else
                        log::Line("frame-rate: the game's code could not be written (error %lu), and its own %d fps and constants are "
                                  "not all back; not written: %s",
                                  error, gameFps, failed.c_str());
                    feature::Off("frame-rate", "the game's code could not be written");
                    return;
                }
                const std::string floorsSaid =
                    l.floors.empty() ? "" : raised ? ", its time step floors at " + std::to_string(FloorAt(1.0, gameFps, target)) + " of its own"
                                                   : ", its time step floors put back";
                log::Line("frame-rate: the game is held to %d fps (from %s %d%s)%s%s", target, source, wanted,
                          f.wholeMs && target != wanted && target != gameFps ? ", lowered to a whole number of milliseconds a frame" : "",
                          l.extras.empty() ? "" : raised ? ", its other constants set for the raised rate" : ", its other constants put back",
                          floorsSaid.c_str());
                written = target;
            }
            if (written != gameFps && said != Said::On) {
                said = Said::On;
                feature::On("frame-rate");
            } else if (written == gameFps && said != Said::Off) {
                said = Said::Off;
                feature::Off("frame-rate", wanted ? "the display is no faster than the game's own " + std::to_string(gameFps) + " fps"
                                                  : "the display's refresh cannot be read");
            }
            std::this_thread::sleep_for(kLookEvery);
        }
    } catch (const std::exception& e) {
        const std::string failed = PutBack(l);
        feature::Off("frame-rate", failed.empty() ? std::string("it stopped, so the game's own rate is back: ") + e.what()
                                                  : std::string("it stopped (") + e.what() +
                                                        "), and the game's own rate and constants are not all back; not written: " + failed);
    }
}

}  // namespace

void Start(const profile::Profile& p, std::function<HWND()> window, const std::wstring& dir) {
    const profile::FrameRate& f = *p.frameRate;
    const std::uintptr_t at = live::AddressOf(f.limit);
    const std::optional<double> read = live::Number(f.limit);
    if (!at || !read) {
        feature::Off("frame-rate", "the game's frame limit " + f.limit + " cannot be read");
        return;
    }
    const int gameFps = static_cast<int>(*read);
    if (gameFps < 1 || gameFps > 1000) {
        feature::Off("frame-rate", "the game's frame limit " + f.limit + " reads " + std::to_string(gameFps) + ", which is no frame rate");
        return;
    }
    if (CrossesLine(at, 4)) {
        feature::Off("frame-rate", "the game's frame limit crosses a cache line, so it cannot be written in one store while the game runs");
        return;
    }
    Limit limit{f, std::move(window), dir, at, gameFps, {}, {}};
    if (const std::string why = ReadExtras(p, limit.extras); !why.empty()) {
        feature::Off("frame-rate", why);
        return;
    }
    if (const std::string why = ReadFloors(f, limit.floors); !why.empty()) {
        feature::Off("frame-rate", why);
        return;
    }
    std::string also;
    for (const Extra& e : limit.extras) also += ", " + e.name + " " + std::to_string(e.game) + " (" + std::to_string(e.set) + " while raised)";
    for (const Floor& fl : limit.floors) also += ", time step floor " + fl.name + " " + std::to_string(fl.floor);
    log::Line("frame-rate: the game's own limit is %d fps%s", gameFps, also.c_str());
    std::thread([limit = std::move(limit)] { Hold(limit); }).detach();
}

}  // namespace uht::rw::frame_rate
