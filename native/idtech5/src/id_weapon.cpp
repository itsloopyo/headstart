// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// The held gun under a tracked view: the model MVP builder's detour. id_weapon.h
// says why and does the arithmetic.

#include <Windows.h>

#include <array>
#include <atomic>
#include <cstring>
#include <algorithm>
#include <map>
#include <memory>
#include <mutex>
#include <shared_mutex>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/logging/log_limit.h>

#include "aim_hold.h"
#include "id_hook.h"
#include "id_weapon.h"

namespace uht::idt::weapon {
namespace {

namespace log = ::cameraunlock::logging;

// (out MVP, idRenderModelParms*, model matrix, idRenderView*) and the stack
// arguments after them, passed on whole (Wolfenstein's reads three).
using MvpFn = void(__fastcall*)(float*, const void*, const float*, void*, std::uintptr_t, std::uintptr_t, std::uintptr_t,
                                std::uintptr_t);

// How many changes of the scale a gun is drawn at are logged. The hands'
// scale blends with the sights, so it changes each frame they come up or go
// down; the first few are enough to read the scale off a log.
constexpr unsigned kScalesLogged = 16;
// The last few poses each view was given, so a model still drawn from the
// frame before finds its own when Setup has already moved on.
constexpr std::size_t kPosesKept = 3;
// More idRenderViews than this posed at once would be a surprise; the one
// noted longest ago goes.
constexpr std::size_t kViewsKept = 16;
constexpr unsigned kMissesLogged = 8;

struct Pose {
    Vec3 cleanOrg, drawnOrg;
    Mat3 cleanAxis, drawnAxis;
};

struct View {
    std::array<Pose, kPosesKept> poses{};
    std::size_t count = 0, next = 0;
    std::uint64_t noted = 0;
};

struct State {
    Layout layout;
    double cmPerUnit = 0;
    std::shared_mutex lock;
    std::uint64_t notes = 0;
    // What the last Setups of each idRenderView drew, by the view's address.
    std::map<std::uintptr_t, View> views;
};
std::unique_ptr<State> g;
std::atomic<MvpFn> g_original{nullptr};

bool Same(const Vec3& a, const Vec3& b) { return std::memcmp(&a, &b, sizeof a) == 0; }
bool Same(const Mat3& a, const Mat3& b) { return std::memcmp(&a, &b, sizeof a) == 0; }

void Once(std::atomic<bool>& said, const char* line) {
    if (!said.exchange(true)) log::Line("%s", line);
}

void NoteScale(float scale, double ratio) {
    static std::atomic<float> last{0.0f};
    static log::LogLimit limit(kScalesLogged);
    if (last.exchange(scale) == scale) return;
    if (const char* end = limit.Take())
        log::Line("weapon: a model drawn at fovScale %.4f (%.4f times the world's width) is turned onto the clean aim%s", scale, ratio, end);
}

// `model` moved onto the clean aim for the view at `view`, into `out`; false
// when the view is not posed, or the gun cannot be put on the aim.
bool Moved(std::uintptr_t view, float scale, const float* model, float* out) {
    const Layout& l = g->layout;
    const std::uintptr_t rv = view + static_cast<std::uintptr_t>(l.render);
    const auto* org = reinterpret_cast<const Vec3*>(rv + static_cast<std::uintptr_t>(l.vieworg));
    const auto* axis = reinterpret_cast<const Mat3*>(rv + static_cast<std::uintptr_t>(l.viewaxis));
    Pose pose;
    {
        std::shared_lock<std::shared_mutex> guard(g->lock);
        const auto it = g->views.find(view);
        if (it == g->views.end() || !it->second.count) return false;
        const View& v = it->second;
        std::size_t k = 0;
        for (; k < v.count; ++k)
            if (Same(*org, v.poses[k].drawnOrg) && Same(*axis, v.poses[k].drawnAxis)) break;
        if (k == v.count) {
            static log::LogLimit limit(kMissesLogged);
            if (const char* end = limit.Take())
                log::Line("weapon: a model is drawn from a view none of the last %zu posed Setups of it gave, so the held gun is left where "
                          "the game put it for that draw%s",
                          v.count, end);
            return false;
        }
        pose = v.poses[k];
    }
    if (l.explicitProjection >= 0 && *reinterpret_cast<const std::uint8_t*>(rv + static_cast<std::uintptr_t>(l.explicitProjection))) {
        static std::atomic<bool> said{false};
        Once(said, "weapon: the world is drawn through an explicit projection, whose FOV is not fov_y, so the held gun is left where the game put it");
        return false;
    }
    const double fovY = *reinterpret_cast<const float*>(rv + static_cast<std::uintptr_t>(l.fovY));
    const double gunFov = fovY * scale * (l.fovRadians ? 1.0 : kRadPerDeg);
    if (!(scale > 0.0f) || !(gunFov < 3.14159265358979323846)) {
        static std::atomic<bool> said{false};
        Once(said, "weapon: a model's fovScale puts its FOV outside 0 to 180 degrees, so it is left where the game put it");
        return false;
    }
    const double ratio = FovRatio(fovY, scale, l.fovRadians);
    const std::optional<Move> move = GunMove(pose.cleanOrg, pose.cleanAxis, pose.drawnOrg, pose.drawnAxis, ratio, g->cmPerUnit);
    if (!move) {
        static std::atomic<bool> said{false};
        Once(said, "weapon: the clean aim is not ahead of the drawn view, so the held gun is left where the game put it");
        return false;
    }
    MoveModel(*move, model, out);
    NoteScale(scale, ratio);
    return true;
}

void __fastcall Detour(float* out, const void* parms, const float* model, void* view, std::uintptr_t a, std::uintptr_t b, std::uintptr_t c,
                       std::uintptr_t d) {
    const MvpFn original = g_original.load(std::memory_order_acquire);
    if (!parms || !model || !view) {
        original(out, parms, model, view, a, b, c, d);
        return;
    }
    const Layout& l = g->layout;
    const auto v = reinterpret_cast<std::uintptr_t>(view);
    const float scale = *reinterpret_cast<const float*>(reinterpret_cast<std::uintptr_t>(parms) + static_cast<std::uintptr_t>(l.modelFovScale));
    const bool inhibited =
        *reinterpret_cast<const std::uint8_t*>(v + static_cast<std::uintptr_t>(l.render + l.inhibitModelFovScale)) != 0;
    float moved[16];
    if (scale == 1.0f || inhibited || !Moved(v, scale, model, moved)) {
        original(out, parms, model, view, a, b, c, d);
        return;
    }
    original(out, parms, moved, view, a, b, c, d);
}

}  // namespace

void Install(const Discovery& d, const cameraunlock::memory::ModuleMap& map, double cmPerUnit) {
    const Layout& l = d.layout;
    if (l.inhibitModelFovScale < 0) {
        log::Line("weapon: %s, so a held gun is taken to be drawn with the world's projection", l.modelFovWhy.c_str());
        return;
    }
    if (!d.modelMvp) {
        hold::Missing("weapon-view", "no single function asks renderView_t.inhibitModelFovScale and reads fov_y, so a held gun drawn at a FOV "
                                     "of its own is not turned onto the aim");
        return;
    }
    g = std::make_unique<State>();
    g->layout = l;
    g->cmPerUnit = cmPerUnit;
    HookFunction(d.modelMvp, reinterpret_cast<void*>(&Detour), g_original, "the model MVP builder");
    log::Line("weapon: hooked the model MVP builder at RVA 0x%llx; a model drawn at its own FOV is turned about the drawn eye onto the clean aim",
              static_cast<unsigned long long>(d.modelMvp - map.base));
    hold::Installed("weapon-view");
}

void NoteUnposed(std::uintptr_t view) {
    if (!g) return;
    std::unique_lock<std::shared_mutex> guard(g->lock);
    const auto it = g->views.find(view);
    if (it != g->views.end()) g->views.erase(it);
}

void NotePosed(std::uintptr_t view, const Vec3& cleanOrg, const Mat3& cleanAxis, const Vec3& drawnOrg, const Mat3& drawnAxis) {
    if (!g) return;
    std::unique_lock<std::shared_mutex> guard(g->lock);
    if (!g->views.count(view) && g->views.size() >= kViewsKept) {
        auto oldest = g->views.begin();
        for (auto it = g->views.begin(); it != g->views.end(); ++it)
            if (it->second.noted < oldest->second.noted) oldest = it;
        g->views.erase(oldest);
    }
    View& v = g->views[view];
    v.poses[v.next] = {cleanOrg, drawnOrg, cleanAxis, drawnAxis};
    v.next = (v.next + 1) % kPosesKept;
    v.count = std::min(v.count + 1, kPosesKept);
    v.noted = ++g->notes;
}

}  // namespace uht::idt::weapon
