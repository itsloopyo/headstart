// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "ray_tracing.h"

#include <MinHook.h>
#include <cameraunlock/logging/file_log.h>

#include <stdexcept>

namespace uht::re::ray_tracing {
namespace {

namespace log = cameraunlock::logging;
using Asker = bool (*)(void* ctx, void* self);
using Update = void (*)(void* ctx, void* self);
Asker g_asked = nullptr;
Update g_updated = nullptr;  // past the hook, where the update itself is hooked
Update g_update = nullptr;
int g_field = -1;
const rt::Type* g_manager = nullptr;
Held g_held;
std::atomic<bool> g_said{false};
// Game thread: a change the game has not looked at yet, and the frames until its manager is looked for again.
bool g_due = false;
int g_wait = 0;
constexpr int kSearchFrames = 60;

bool Answer(bool game) {
    const bool answer = g_held.Answer(game);
    if (game != answer && !g_said.exchange(true, std::memory_order_relaxed))
        log::Line("3d: the game's ray tracing is off for as long as 3D or VR is on. The player's setting stays as it is");
    return answer;
}

bool Asked(void* ctx, void* self) { return Answer(g_asked(ctx, self)); }

void Updated(void* ctx, void* self) {
    bool& on = *static_cast<bool*>(rt::FieldAddress(self, g_field));
    During(on, Answer(on), [&] { g_updated(ctx, self); });
}

void Hook(void* code, void* detour, void** past, const std::string& what) {
    if (MH_CreateHook(code, detour, past) != MH_OK) throw std::runtime_error(what + " could not be hooked");
    if (MH_EnableHook(code) != MH_OK) {
        MH_RemoveHook(code);
        throw std::runtime_error(what + " could not be hooked");
    }
}

}  // namespace

void Install(const std::string& setting, const std::string& update) {
    const std::size_t dot = setting.rfind('.');
    const std::string type = setting.substr(0, dot), member = setting.substr(dot + 1);
    g_manager = &rt::TypeNamed("[stereo] ray_tracing", type);
    void* const run = rt::MethodCode(type.c_str(), update.c_str(), 0, "System.Void");
    const rt::Field field = rt::Tdb::Get().FindField(*g_manager, member);
    if (field.offset < 0) {
        Hook(rt::MethodCode(type.c_str(), member.c_str(), 0, "System.Boolean"), reinterpret_cast<void*>(&Asked), reinterpret_cast<void**>(&g_asked), setting);
    } else {
        if (field.typeName != "System.Boolean") throw std::runtime_error(setting + " holds a " + field.typeName + ", not a System.Boolean");
        g_field = field.offset;
        Hook(run, reinterpret_cast<void*>(&Updated), reinterpret_cast<void**>(&g_updated), type + "." + update);
    }
    g_update = reinterpret_cast<Update>(run);
}

void Hold(bool on, rt::Scene& scene, void* ctx) {
    if (g_held.Hold(on)) {
        g_due = g_update != nullptr;
        g_wait = 0;
    }
    if (!g_due || g_wait-- > 0) return;
    g_wait = kSearchFrames;
    try {
        void* const manager = scene.FirstComponent(ctx, *g_manager);
        if (!manager) return;
        g_due = false;
        g_update(ctx, manager);
    } catch (const std::exception& e) {
        g_due = false;
        log::Line("3d: %s, so the game's ray tracing changes only once the game looks at its setting again", e.what());
    }
}

}  // namespace uht::re::ray_tracing
