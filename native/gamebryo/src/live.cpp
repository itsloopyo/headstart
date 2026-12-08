// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "live.h"

#include <Windows.h>
#include <psapi.h>

#include <algorithm>
#include <cmath>
#include <utility>

#include <cameraunlock/logging/file_log.h>

namespace uht::gamebryo::live {
namespace {

namespace log = cameraunlock::logging;

Bindings g_bindings;
bool g_failed = false;

}  // namespace

void Set(Bindings bindings) { g_bindings = std::move(bindings); }
const Bindings& B() { return g_bindings; }
bool Failed() { return g_failed; }

void Reject(const char* reason) {
    if (!g_failed) log::Line("live: %s; the backend writes nothing more this session", reason);
    g_failed = true;
}

// VirtualQuery walks forward from the page to the end of the run of pages that
// share its state, which in the game's heaps made each call cost about 0.2 ms:
// 30 to 45 ms of a Fallout 3 frame went on these checks (measured in game).
// QueryWorkingSetEx answers for the page alone; VirtualQuery is asked only
// about a page that is not resident.
std::uint32_t Protection(std::uintptr_t address) {
    // The head search follows pointers the game holds; one past the process's
    // own range is not memory to read, not a failure.
    static const auto range = [] {
        SYSTEM_INFO info{};
        GetSystemInfo(&info);
        return std::pair{reinterpret_cast<std::uintptr_t>(info.lpMinimumApplicationAddress),
                         reinterpret_cast<std::uintptr_t>(info.lpMaximumApplicationAddress)};
    }();
    if (address < range.first || address > range.second) return 0;
    PSAPI_WORKING_SET_EX_INFORMATION page{};
    page.VirtualAddress = reinterpret_cast<void*>(address & ~std::uintptr_t{0xFFF});
    if (!QueryWorkingSetEx(GetCurrentProcess(), &page, sizeof(page))) {
        log::Line("live: QueryWorkingSetEx failed (error %lu)", GetLastError());
        Reject("a page's state could not be read");
        return 0;
    }
    DWORD protect = 0;
    if (page.VirtualAttributes.Valid) {
        protect = static_cast<DWORD>(page.VirtualAttributes.Win32Protection);
    } else {
        MEMORY_BASIC_INFORMATION memory{};
        if (!VirtualQuery(page.VirtualAddress, &memory, sizeof(memory)) || memory.State != MEM_COMMIT) return 0;
        protect = memory.Protect;
    }
    return protect & (PAGE_NOACCESS | PAGE_GUARD) ? 0 : protect;
}

bool Object(const void* object, std::size_t size, std::uint32_t vtable, const char* identity, bool restoring) {
    if (!object || (g_failed && !restoring)) return false;
    const auto address = reinterpret_cast<std::uintptr_t>(object);
    bool valid = address % 4 == 0 && size >= 4 && size <= UINT32_MAX - address;
    const std::uintptr_t first = address & ~std::uintptr_t{0xFFF};
    const std::uintptr_t pages = valid ? (((address + size - 1) & ~std::uintptr_t{0xFFF}) - first) / 0x1000 + 1 : 0;
    for (std::uintptr_t n = 0; valid && n < pages; ++n)
        valid = (Protection(first + n * 0x1000) &
                 (PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)) != 0;
    if (valid && vtable) valid = *reinterpret_cast<const std::uint32_t*>(object) == vtable;
    if (!valid) {
        if (!g_failed) log::Line("live: %s at %p is not what discovery found", identity, object);
        Reject("a live object failed its check");
    }
    return valid;
}

bool Object(const void* object, std::size_t size, const std::vector<std::uint32_t>& vtables, const char* identity,
            bool restoring) {
    if (!Object(object, size, 0, identity, restoring)) return false;
    const auto table = *reinterpret_cast<const std::uint32_t*>(object);
    if (std::find(vtables.begin(), vtables.end(), table) != vtables.end()) return true;
    return Object(object, size, vtables.front(), identity, restoring);
}

std::uint8_t* Player() {
    auto* player = *reinterpret_cast<std::uint8_t**>(A().playerBase);
    const Layout& l = L();
    const std::size_t extent = std::max({l.playerCombat + 1, l.playerFirstPersonRoot + 4, l.playerProcess + 4,
                                         l.playerCell + 4, l.playerThirdPerson + 1,
                                         l.playerThirdPersonBody + 1, l.playerRenderState + 4});
    return Object(player, extent, B().playerVtables.front(), "PlayerCharacter") ? player : nullptr;
}

std::uint8_t* Camera(bool restoring) {
    auto* scene = *reinterpret_cast<std::uint8_t**>(A().sceneGraphBase);
    const Layout& l = L();
    if (!Object(scene, l.sceneCamera + 4, B().sceneVtable, "SceneGraph", restoring)) return nullptr;
    auto* camera = *reinterpret_cast<std::uint8_t**>(scene + l.sceneCamera);
    return IsCamera(camera, "world NiCamera", restoring) ? camera : nullptr;
}

bool IsCamera(const void* object, const char* identity, bool restoring) {
    return Object(object, L().cameraFrustum + L().frustumBytes, B().cameraVtable, identity, restoring);
}

std::optional<void*> WeaponCamera() {
    auto* main = *reinterpret_cast<std::uint8_t**>(A().gameMain);
    if (!Object(main, L().mainWeaponCamera + 4, 0, "main weapon camera owner")) return std::nullopt;
    return *reinterpret_cast<void**>(main + L().mainWeaponCamera);
}

std::uint8_t* Interface() {
    auto* ui = *reinterpret_cast<std::uint8_t**>(A().interfaceManager);
    return Object(ui, L().uiMode + 4, 0, "InterfaceManager") ? ui : nullptr;
}

bool FirstPerson() {
    const std::uint8_t* player = Player();
    return player && player[L().playerThirdPersonBody] == 0;
}

bool Aiming() {
    std::uint8_t* player = Player();
    if (!player) return false;
    auto* process = *reinterpret_cast<std::uint8_t**>(player + L().playerProcess);
    return Object(process, L().processAds + 1, B().processVtable, "HighProcess") && process[L().processAds] != 0;
}

std::optional<bool> Truth(const profile::Path& path) {
    using K = profile::Path::Kind;
    switch (path.kind) {
        case K::MenuMode: {
            const std::uint8_t* ui = Interface();
            if (!ui) return std::nullopt;
            return *reinterpret_cast<const std::uint32_t*>(ui + L().uiMode) != L().uiGameplayMode;
        }
        case K::Console:
            return *reinterpret_cast<const std::uint8_t*>(A().consoleOpen) != 0;
        case K::Menu:
            return reinterpret_cast<const std::uint8_t*>(A().menuVisibility)[B().menus.at(path.name)] != 0;
        case K::ThirdPerson:
        case K::InCombat: {
            const std::uint8_t* player = Player();
            if (!player) return std::nullopt;
            return player[path.kind == K::ThirdPerson ? L().playerThirdPerson : L().playerCombat] != 0;
        }
        case K::Aiming:
            return Aiming();
        case K::InWorld: {
            std::uint8_t* player = Player();
            return player && *reinterpret_cast<void**>(player + L().playerCell) != nullptr;
        }
        case K::Setting:
            break;
    }
    return std::nullopt;
}

std::optional<double> Number(const profile::Path& path) {
    if (path.kind != profile::Path::Kind::Setting) return std::nullopt;
    const float value = *reinterpret_cast<const float*>(A().fovSetting);
    if (!std::isfinite(value)) return std::nullopt;
    return value;
}

}  // namespace uht::gamebryo::live
