// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "id_rig.h"

#include <atomic>
#include <memory>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/logging/log_limit.h>

#include "id_frame.h"
#include "id_hook.h"
#include <cameraunlock/memory/process_memory.h>

namespace uht::idt::rig {
namespace {

namespace log = ::cameraunlock::logging;
using CalcFn = void(__fastcall*)(void*);

const cameraunlock::memory::ProcessMemory g_mem;

struct State {
    Setup setup;
    view::PoseApplier* applier = nullptr;
    double cmPerUnit = 0;
};
std::unique_ptr<State> g;
std::atomic<CalcFn> g_original{nullptr};

// How many changes of report are logged; it changes each time the sights go up
// or down.
constexpr unsigned kReportsLogged = 24;

enum class Report { None, Carries, Not, Unreadable };

void Note(Report now, double value) {
    static Report last = Report::None;
    static log::LogLimit limit(kReportsLogged);
    if (now == last) return;
    last = now;
    const char* end = limit.Take();
    if (!end) return;
    switch (now) {
        case Report::Carries: log::Line("rig: %s reads %g, so the first-person origin can carry the lean%s",
                                        g->setup.onlyWhile ? g->setup.onlyWhile->path.text.c_str() : "nothing to check", value, end);
            break;
        case Report::Not:
            log::Line("rig: %s reads %g, not %g, so the first-person origin is left where the game puts it%s",
                      g->setup.onlyWhile->path.text.c_str(), value, g->setup.onlyWhileEquals, end);
            break;
        case Report::Unreadable: log::Line("rig: the first-person origin does not read, so it is left alone%s", end); break;
        case Report::None: break;
    }
}

void Post(void* player) {
    const State& s = *g;
    const auto root = reinterpret_cast<std::uintptr_t>(player);
    double value = 0;
    if (s.setup.onlyWhile) {
        const std::optional<double> v = Read(g_mem, *s.setup.onlyWhile, root);
        if (!v || *v != s.setup.onlyWhileEquals) {
            Note(v ? Report::Not : Report::Unreadable, v.value_or(0));
            return;
        }
        value = *v;
    }
    const std::optional<std::uintptr_t> at = Address(g_mem, s.setup.origin, root);
    Vec3 origin;
    if (!at || !g_mem.Get(*at, origin) || !Finite(origin)) {
        Note(Report::Unreadable, 0);
        return;
    }
    Note(Report::Carries, value);
    const uht::Vec3 offset = s.applier->RigOffset();
    if (offset.x == 0 && offset.y == 0 && offset.z == 0) return;
    const Vec3 delta = FromShared(offset, s.cmPerUnit);
    const Vec3 moved{origin.x + delta.x, origin.y + delta.y, origin.z + delta.z};
    if (Finite(moved)) *reinterpret_cast<Vec3*>(*at) = moved;
}

void __fastcall Detour(void* player) {
    g_original.load(std::memory_order_acquire)(player);
    if (player) Post(player);
}

}  // namespace

void Install(Setup setup, view::PoseApplier& applier, double cmPerUnit) {
    const std::uintptr_t function = setup.function;
    g = std::make_unique<State>(State{std::move(setup), &applier, cmPerUnit});
    HookFunction(function, reinterpret_cast<void*>(&Detour), g_original, "the first-person origin's builder");
    applier.SetAdsRig(true);
}

}  // namespace uht::idt::rig
