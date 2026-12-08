// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "view_pick.h"

#include <Windows.h>
#include <TlHelp32.h>

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "live.h"

namespace uht::gamebryo::view::pick {
namespace {

namespace log = cameraunlock::logging;

using AimPickFn = void(__thiscall*)(void*);

constexpr int kCameraCopies = 4;

// The stand-in the pick's patched loads read: never freed, since the game's
// code points at it for the rest of the process.
struct StandIn {
    std::vector<std::uint8_t> scene;
    void* scenePointer = nullptr;
    std::vector<std::uint8_t> cameras[kCameraCopies];
    int nextCamera = 0;
};

AimPickFn g_original = nullptr;
StandIn* g_standIn = nullptr;
bool g_redirected = false;
bool g_copied = false;
bool g_loggedUndo = false;
bool g_loggedClean = false;
bool g_loggedThread = false;

void __fastcall AimPick(void* player, void*) {
    const bool turned = !live::Failed() && StillPosed(g->matrix);
    const bool leaned = !live::Failed() && PositionStillPosed(g->position);
    if (!turned && !leaned) {
        g_original(player);
        return;
    }
    if (GetCurrentThreadId() != g->poseThread) {
        if (!g_loggedThread) {
            g_loggedThread = true;
            log::Line("view: the auto-aim pick ran on thread %lu, not the render thread %lu, with the pose on the camera; "
                      "left posed rather than racing the render", GetCurrentThreadId(), g->poseThread);
        }
        g_original(player);
        return;
    }
    std::uint8_t* camera = live::Camera();
    if (turned) std::memcpy(g->matrix, g->before, sizeof(g->before));
    if (leaned) std::memcpy(g->position, g->positionBefore, sizeof(g->positionBefore));
    UpdateProjection(camera);
    g_original(player);
    if (turned) std::memcpy(g->matrix, g->after, sizeof(g->after));
    if (leaned) std::memcpy(g->position, g->positionAfter, sizeof(g->positionAfter));
    UpdateProjection(camera);
    if (!g_loggedClean) {
        g_loggedClean = true;
        log::Line("view: the auto-aim pick ran with the pose on the camera; it was handed the clean camera (turned %d, leaned %d)",
                  turned ? 1 : 0, leaned ? 1 : 0);
    }
}

// Its cached projection is rebuilt from the clean transform, as the pick's
// world-to-screen (0xC90DF0) reads that to judge which actors are on screen
// to aim at.
void CopyCamera(const std::uint8_t* camera, const float* matrix, const float* eye) {
    std::vector<std::uint8_t>& copy = g_standIn->cameras[g_standIn->nextCamera];
    if (!live::Object(camera, copy.size(), live::B().cameraVtable, "world NiCamera for the pick")) return;
    std::memcpy(copy.data(), camera, copy.size());
    std::memcpy(copy.data() + live::L().cameraTransform, matrix, 9 * sizeof(float));
    std::memcpy(copy.data() + live::L().cameraPosition, eye, 3 * sizeof(float));
    UpdateProjection(copy.data());
    InterlockedExchangePointer(reinterpret_cast<void* volatile*>(g_standIn->scene.data() + live::L().sceneCamera), copy.data());
    g_standIn->nextCamera = (g_standIn->nextCamera + 1) % kCameraCopies;
    g_copied = true;
}

// The pick's operands are rewritten with every other thread of the game
// suspended, so none runs the pick's code while it changes. A thread stops on
// an instruction boundary and reads the new operand whole when it resumes; one
// stopped between a load and its camera read takes the camera it already had
// once. Nothing is allocated while threads are suspended, as one of them may
// hold the heap's lock.
bool PointPickAt(std::uint32_t from, std::uint32_t to, std::string& why) {
    char text[160];
    const auto& loads = live::A().aimPickSceneLoads;
    for (std::uintptr_t operand : loads) {
        const std::uint32_t held = *reinterpret_cast<const std::uint32_t*>(operand);
        if (held != from) {
            std::snprintf(text, sizeof text, "the load at 0x%08X reads 0x%08X, not 0x%08X", static_cast<unsigned>(operand), held, from);
            why = text;
            return false;
        }
    }
    std::vector<DWORD> ids;
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snapshot == INVALID_HANDLE_VALUE) {
        std::snprintf(text, sizeof text, "no thread snapshot (%lu)", GetLastError());
        why = text;
        return false;
    }
    THREADENTRY32 entry{sizeof(entry)};
    for (BOOL more = Thread32First(snapshot, &entry); more; more = Thread32Next(snapshot, &entry))
        if (entry.th32OwnerProcessID == GetCurrentProcessId() && entry.th32ThreadID != GetCurrentThreadId())
            ids.push_back(entry.th32ThreadID);
    CloseHandle(snapshot);
    std::vector<HANDLE> stopped;
    stopped.reserve(ids.size());
    std::vector<DWORD> was(loads.size());
    bool failed = false;
    DWORD error = 0;
    for (DWORD id : ids) {
        // A thread that exited after the snapshot cannot be opened, or is
        // already gone when it is suspended; it runs nothing.
        HANDLE thread = OpenThread(THREAD_SUSPEND_RESUME | THREAD_QUERY_LIMITED_INFORMATION, FALSE, id);
        if (!thread) continue;
        if (SuspendThread(thread) == static_cast<DWORD>(-1)) {
            const DWORD suspendError = GetLastError();
            DWORD code = 0;
            const bool gone = GetExitCodeThread(thread, &code) && code != STILL_ACTIVE;
            if (!gone) {
                error = suspendError;
                failed = true;
            }
            CloseHandle(thread);
            if (failed) break;
            continue;
        }
        stopped.push_back(thread);
    }
    std::size_t unlocked = 0;
    if (!failed) {
        for (; unlocked < loads.size(); ++unlocked)
            if (!VirtualProtect(reinterpret_cast<void*>(loads[unlocked]), 4, PAGE_EXECUTE_READWRITE, &was[unlocked])) {
                error = GetLastError();
                break;
            }
        failed = unlocked < loads.size();
        if (!failed)
            for (std::uintptr_t operand : loads) *reinterpret_cast<volatile std::uint32_t*>(operand) = to;
        // Operands share pages, so only the first change of a page saw its own
        // protection: they are put back last to first.
        for (std::size_t n = unlocked; n-- > 0;) {
            DWORD ignored = 0;
            if (!VirtualProtect(reinterpret_cast<void*>(loads[n]), 4, was[n], &ignored) && !failed) {
                error = GetLastError();
                failed = true;
            }
        }
        FlushInstructionCache(GetCurrentProcess(), nullptr, 0);
    }
    for (HANDLE thread : stopped) {
        ResumeThread(thread);
        CloseHandle(thread);
    }
    if (failed) {
        std::snprintf(text, sizeof text, "a thread or a page could not be changed (%lu)", error);
        why = text;
        return false;
    }
    return true;
}

// After the pose came off the world camera is clean but for the rig's share
// of the lean, which its eye carries until the next frame's skeleton update.
bool CopyCameraAtPresent(const V3& rigApplied) {
    std::uint8_t* camera = live::Camera();
    if (!camera) return false;
    const auto* position = reinterpret_cast<const float*>(camera + live::L().cameraPosition);
    const float eye[3] = {position[0] - rigApplied.x, position[1] - rigApplied.y, position[2] - rigApplied.z};
    CopyCamera(camera, reinterpret_cast<const float*>(camera + live::L().cameraTransform), eye);
    return true;
}

}  // namespace

void Install() {
    if (live::A().aimPickSceneLoads.empty()) {
        cameraunlock::hooks::CreateHookOrThrow(live::A().aimPick, &AimPick, &g_original, "the player's auto-aim pick");
        return;
    }
    g_standIn = new StandIn;
    g_standIn->scene.assign(live::L().sceneCamera + sizeof(void*), 0);
    g_standIn->scenePointer = g_standIn->scene.data();
    for (auto& copy : g_standIn->cameras) copy.assign(live::L().cameraSize, 0);
}

void AtFirstCull(const std::uint8_t* camera, const float* matrix, const float* eye) {
    if (g_redirected && !g_copied) CopyCamera(camera, matrix, eye);
}

void AtPresent(const V3& rigApplied) {
    if (!g_standIn) return;
    const auto global = static_cast<std::uint32_t>(live::A().sceneGraphBase);
    const auto standIn = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&g_standIn->scenePointer));
    std::string why;
    if (live::Failed()) {
        // Until it is undone the pick reads the last copy, so it is tried
        // again at every Present.
        if (!g_redirected) return;
        if (!PointPickAt(standIn, global, why)) {
            if (!g_loggedUndo) log::Line("view: the auto-aim pick could not be pointed back at the game's SceneGraph: %s; "
                                         "it reads the last clean camera until it is", why.c_str());
            g_loggedUndo = true;
            return;
        }
        g_redirected = false;
        log::Line("view: the auto-aim pick reads the game's SceneGraph again");
        return;
    }
    if (!g_redirected) {
        if (!CopyCameraAtPresent(rigApplied) || live::Failed()) return;
        if (!PointPickAt(global, standIn, why)) {
            live::Reject(("the auto-aim pick's SceneGraph loads could not be pointed at the clean camera: " + why).c_str());
            return;
        }
        g_redirected = true;
        log::Line("view: the auto-aim pick's %zu SceneGraph loads read a stand-in whose camera is a clean copy made at each "
                  "frame's first cull", live::A().aimPickSceneLoads.size());
    } else if (!g_copied) {
        CopyCameraAtPresent(rigApplied);
    }
    g_copied = false;
}

}  // namespace uht::gamebryo::view::pick
