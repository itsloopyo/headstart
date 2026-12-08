// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "frame_rate.h"

#include <Windows.h>

#include <cstdint>
#include <cstring>
#include <filesystem>
#include <stdexcept>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "profile_shared.h"

namespace uht::gamebryo::frame_rate {
namespace {

namespace log = cameraunlock::logging;

using UpdateFn = void(__thiscall*)(void* timer, std::uint32_t tick);

// How long the unlock runs before it logs the frame rate it saw.
constexpr double kReportAfterSeconds = 10.0;

struct State {
    Timer t;
    UpdateFn original = nullptr;
    float gameStep = 0;
    double ticksPerSecond = 0;
    // The performance counter at the last frame this update counted; 0 when the
    // game's own update counted it.
    std::int64_t last = 0;
    bool clampSeen = false;
    double ranSeconds = 0;
    unsigned ranFrames = 0;
    bool reported = false;
};

State* g = nullptr;

float& At(std::uint32_t address) { return *reinterpret_cast<float*>(static_cast<std::uintptr_t>(address)); }

void __fastcall Update(std::uint8_t* timer, void*, std::uint32_t tick) {
    const bool free = reinterpret_cast<std::uintptr_t>(timer) == g->t.timer && timer[kDisabled] == 0 &&
                      *reinterpret_cast<const float*>(timer + kClamp) == 0.0f;
    if (!free) {
        if (reinterpret_cast<std::uintptr_t>(timer) == g->t.timer) {
            g->last = 0;
            At(g->t.physicsStep) = g->gameStep;
            if (timer[kDisabled] == 0 && !g->clampSeen) {
                g->clampSeen = true;
                log::Line("frame-rate: iFPSClamp is set, so the game counts its own fixed step and holds its own frame rate");
            }
        }
        g->original(timer, tick);
        return;
    }
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    if (g->last == 0) {
        // The first free frame after the game's own: the game counts it, from its own last tick.
        g->original(timer, tick);
        QueryPerformanceCounter(&now);
        g->last = now.QuadPart;
        return;
    }
    const double seconds = static_cast<double>(now.QuadPart - g->last) / g->ticksPerSecond;
    g->last = now.QuadPart;
    const double counted = Counted(seconds, g->t.capMs);
    *reinterpret_cast<std::uint32_t*>(timer + kElapsedMs) = tick - *reinterpret_cast<const std::uint32_t*>(timer + kStartTick);
    timer[kNoTimePassed] = 0;
    *reinterpret_cast<float*>(timer + kStep) = static_cast<float>(counted) * At(g->t.multiplier);
    At(g->t.physicsStep) = PhysicsStep(counted, g->gameStep);

    if (!g->reported) {
        g->ranSeconds += seconds;
        ++g->ranFrames;
        if (g->ranSeconds >= kReportAfterSeconds) {
            g->reported = true;
            log::Line("frame-rate: unlocked, the game drew %u frames in its first %.1f s (%.0f fps)", g->ranFrames, g->ranSeconds,
                      g->ranFrames / g->ranSeconds);
        }
    }
}

bool InWindows(const void* function, std::string& module) {
    HMODULE owner = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            static_cast<LPCWSTR>(function), &owner)) {
        module = "memory no module owns";
        return false;
    }
    wchar_t path[MAX_PATH]{};
    const DWORD length = GetModuleFileNameW(owner, path, MAX_PATH);
    wchar_t windows[MAX_PATH]{};
    const UINT windowsLength = GetSystemWindowsDirectoryW(windows, MAX_PATH);
    if (length == 0 || length >= MAX_PATH || windowsLength == 0 || windowsLength >= MAX_PATH)
        throw std::runtime_error("the path of a module or of Windows could not be read");
    module = uht::profile::Narrow(std::filesystem::path(path).filename().wstring());
    return _wcsnicmp(path, windows, windowsLength) == 0 && path[windowsLength] == L'\\';
}

}  // namespace

std::vector<std::string> OtherFrameRateMods(const std::wstring& gameDir, const std::vector<std::string>& mods) {
    std::vector<std::string> found;
    for (const std::string& mod : mods)
        if (std::filesystem::exists(std::filesystem::path(gameDir) / mod)) found.push_back(mod + " is beside the game");

    const auto* image = reinterpret_cast<const std::uint8_t*>(GetModuleHandleW(nullptr));
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(image);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(image + dos->e_lfanew);
    const IMAGE_DATA_DIRECTORY dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    for (const auto* d = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(image + dir.VirtualAddress); dir.VirtualAddress && d->Name;
         ++d) {
        if (!d->OriginalFirstThunk)
            throw std::runtime_error(std::string("the game's imports from ") + reinterpret_cast<const char*>(image + d->Name) +
                                     " have no name table, so what its timer functions lead into cannot be read");
        const auto* names = reinterpret_cast<const IMAGE_THUNK_DATA32*>(image + d->OriginalFirstThunk);
        const auto* slots = reinterpret_cast<const IMAGE_THUNK_DATA32*>(image + d->FirstThunk);
        for (; names->u1.AddressOfData; ++names, ++slots) {
            if (names->u1.Ordinal & IMAGE_ORDINAL_FLAG32) continue;
            const char* name = reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(image + names->u1.AddressOfData)->Name;
            if (std::strcmp(name, "GetTickCount") != 0 && std::strcmp(name, "Sleep") != 0 &&
                std::strcmp(name, "QueryPerformanceCounter") != 0)
                continue;
            std::string module;
            if (!InWindows(reinterpret_cast<const void*>(static_cast<std::uintptr_t>(slots->u1.Function)), module))
                found.push_back(std::string("the game's ") + name + " leads into " + module);
        }
    }
    return found;
}

void Install(const Timer& timer) {
    LARGE_INTEGER frequency{};
    QueryPerformanceFrequency(&frequency);
    g = new State{timer};
    g->ticksPerSecond = static_cast<double>(frequency.QuadPart);
    g->gameStep = At(timer.physicsStep);
    if (!(g->gameStep > 0.0f)) throw std::runtime_error("the physics step setting is not above 0");
    void* target = reinterpret_cast<void*>(static_cast<std::uintptr_t>(timer.update));
    cameraunlock::hooks::CreateHookOrThrow(target, &Update, &g->original, "the frame timer's update");
    cameraunlock::hooks::EnableHookOrThrow(target, "the frame timer's update");
    log::Line("frame-rate: the game's timer 0x%08X (update 0x%08X) counted a frame shorter than %u ms as %u ms and slept it out, "
              "from a clock that moves in steps of about 15.6 ms; it now counts each frame's own length, capped at %u ms as the "
              "game caps it. The physics step (%.4f s in the game's setting) follows frames shorter than it",
              timer.timer, timer.update, timer.floorMs, timer.floorMs, timer.capMs, g->gameStep);
}

}  // namespace uht::gamebryo::frame_rate
