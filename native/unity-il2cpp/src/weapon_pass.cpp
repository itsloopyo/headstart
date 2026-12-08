// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "weapon_pass.h"

#include <atomic>
#include <cstdint>
#include <stdexcept>
#include <utility>

#include <Windows.h>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

namespace uht::unity {
namespace {

namespace log = ::cameraunlock::logging;

using ExecuteFn = void (*)(il::Object*, std::uintptr_t, void*, const il::Method*);
using PerspectiveFn = Matrix4x4 (*)(float, float, float, float, const il::Method*);

ExecuteFn g_execute = nullptr;
PerspectiveFn g_perspective = nullptr;
HeldProjectionOf g_held;
// The thread the pass is running on, 0 outside it.
std::atomic<DWORD> g_inPass{0};

void OnExecute(il::Object* self, std::uintptr_t context, void* renderingData, const il::Method* m) {
    struct Inside {
        Inside() { g_inPass = GetCurrentThreadId(); }
        ~Inside() { g_inPass = 0; }
    } inside;
    g_execute(self, context, renderingData, m);
}

Matrix4x4 OnPerspective(float fov, float aspect, float zNear, float zFar, const il::Method* m) {
    const Matrix4x4 own = g_perspective(fov, aspect, zNear, zFar, m);
    return g_inPass == GetCurrentThreadId() ? g_held(own) : own;
}

}  // namespace

void InstallWeaponPass(Runtime& rt, const std::string& type, const std::string& method, HeldProjectionOf held) {
    il::Class* pass = rt.Find(type);
    if (!pass) throw std::runtime_error("[weapon] pass: this game's build has no single type " + type);
    const il::Method* execute = rt.RequireMethod(
        pass, method.c_str(), {"UnityEngine.Rendering.ScriptableRenderContext", "UnityEngine.Rendering.Universal.RenderingData"}, false);
    const il::Method* perspective =
        rt.RequireMethod(rt.Require("UnityEngine.CoreModule.dll", "UnityEngine", "Matrix4x4"), "Perspective",
                         {"System.Single", "System.Single", "System.Single", "System.Single"}, true);
    if (!execute->pointer || !perspective->pointer)
        throw std::runtime_error("[weapon] pass: " + type + "." + method + " or Matrix4x4.Perspective has no compiled code in this build");
    g_held = std::move(held);
    cameraunlock::hooks::InstallHookOrThrow(perspective->pointer, reinterpret_cast<void*>(&OnPerspective),
                                            reinterpret_cast<void**>(&g_perspective), "Matrix4x4.Perspective");
    cameraunlock::hooks::InstallHookOrThrow(execute->pointer, reinterpret_cast<void*>(&OnExecute),
                                            reinterpret_cast<void**>(&g_execute), "[weapon] pass");
    log::Line("weapon: %s.%s is to draw what the player holds through the head pose", type.c_str(), method.c_str());
}

}  // namespace uht::unity
