// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "lean.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include <cameraunlock/logging/file_log.h>

#include "hooks.h"

namespace uht::exported {
namespace {

namespace cam = ::cameraunlock::camera;
namespace math = ::cameraunlock::math;
namespace log = ::cameraunlock::logging;

// How recent the game's aim trace must be for its objects to be called
// through, and the window the longest is kept over: the game casts a short
// ray along the view with one filter and a long one with the shot's, and
// keeping the longest stops the filter flipping between them
// (dying-light-headtracking src/world_query.cpp kMaxContextAgeMs,
// RecordAimResult).
constexpr std::uint64_t kKeptMs = 250;
// A trace that starts this near the clean eye, in metres, and runs along the
// clean look to this cosine is the game's aim trace: the metre covers a muzzle
// some weapons start the shot at (world_query.cpp kCameraOriginTolerance,
// kMinForwardAlignment).
constexpr double kFromEyeM = 1.0;
constexpr double kAlongLook = 0.999;
// The near plane's corners are its furthest reach from the eye; the standoff
// keeps a little past them (dying-light-headtracking src/camera_hook.cpp
// kNearPlaneSafety).
constexpr double kPastCorners = 1.1;

Lean* g_watching = nullptr;

}  // namespace

Lean::Lean(const BoundCollision& c, const frame::Map& map, std::function<std::uint64_t()> nowMs)
    : c_(c), map_(map), nowMs_(std::move(nowMs)) {
    shape_ = hooks::ShapeOf(c.params, c.call.sig.type, c.call.undecorated, hooks::kCallArgs);
    callAt_ = c.call.address;
    pathValues_.assign(c.args.size(), 0);
    gameValues_.assign(c.args.size(), 0);
    sweep_.cast = &Lean::Cast;
    sweep_.cast_context = this;
    sweep_.settings.radius = static_cast<float>(c.radiusCm);
    withholds_ = c.watched || c.nearClip.has_value();
}

int Lean::Install(int slot) {
    if (!c_.watched) return slot;
    hooks::Reserve(slot, 1);
    g_watching = this;
    if (c_.params.size() <= static_cast<std::size_t>(hooks::kArgs)) {
        hooks::Detour(slot, c_.call.address, hooks::ShapeOf(c_.params, c_.call.sig.type, c_.call.undecorated), &Lean::Watched,
                      c_.call.undecorated);
    } else {
#if defined(_WIN64)
        hooks::DetourWide(slot, c_.call.address, shape_, &Lean::Watched, c_.call.undecorated);
#else
        throw std::logic_error("Bind refuses a watched [collision] call of more than hooks::kArgs arguments on x86");
#endif
    }
    callAt_ = hooks::Original(slot);
    log::Line("lean: %s watched for the game's own aim trace, whose object and filters the lean's casts are made with",
              c_.call.undecorated.c_str());
    return slot + 1;
}

void Lean::Watch(std::uint64_t camera, const double eye[3], const double look[3]) {
    const double length = std::sqrt(look[0] * look[0] + look[1] * look[1] + look[2] * look[2]);
    AcquireSRWLockExclusive(&lock_);
    if (camera != camera_) kept_.have = false;
    camera_ = camera;
    std::copy(eye, eye + 3, eye_);
    for (int i = 0; i < 3; ++i) look_[i] = look[i] / length;
    haveView_ = true;
    ReleaseSRWLockExclusive(&lock_);
}

std::uint64_t Lean::Watched(int slot, std::uint64_t* args) {
    Lean& t = *g_watching;
    float length = 0;
    const bool aim = t.IsAimTrace(args, length);
    // The end point is the call's to move, so the ray is read before it runs.
    const std::uint64_t result = hooks::CallOriginal(slot, args);
    if (aim) t.Keep(args, length);
    return result;
}

bool Lean::IsAimTrace(const std::uint64_t* args, float& length) {
    const auto* from = reinterpret_cast<const float*>(args[c_.fromArg]);
    const auto* to = reinterpret_cast<const float*>(args[c_.toArg]);
    // A member call on no object is none to call through again.
    if (!from || !to || (hooks::IsMember(c_.params) && args[0] == 0)) return false;
    AcquireSRWLockShared(&lock_);
    const bool haveView = haveView_;
    double eye[3], look[3];
    std::copy(eye_, eye_ + 3, eye);
    std::copy(look_, look_ + 3, look);
    ReleaseSRWLockShared(&lock_);
    if (!haveView) return false;
    double off = 0, len = 0, along = 0;
    for (int i = 0; i < 3; ++i) {
        const double o = from[i] - eye[i], d = static_cast<double>(to[i]) - from[i];
        off += o * o;
        len += d * d;
        along += d * look[i];
    }
    const double reach = kFromEyeM * map_.unitsPerMetre;
    len = std::sqrt(len);
    if (!(off < reach * reach) || !(len > 1e-3 * map_.unitsPerMetre) || !(along / len >= kAlongLook)) return false;
    length = static_cast<float>(len);
    return true;
}

void Lean::Keep(const std::uint64_t* args, float length) {
    const std::uint64_t now = nowMs_();
    AcquireSRWLockExclusive(&lock_);
    const bool fresh = kept_.have && now - kept_.atMs <= kKeptMs;
    const bool take = !fresh || length >= kept_.length * 0.99f;
    if (take) {
        kept_.have = true;
        kept_.args.assign(args, args + c_.args.size());
        kept_.length = length;
        kept_.atMs = now;
    }
    ReleaseSRWLockExclusive(&lock_);
    if (take && !loggedKept_.exchange(true))
        log::Line("lean: the game's own aim trace along the view (%.1f m) gives %s its object and filters",
                  length / map_.unitsPerMetre, c_.call.undecorated.c_str());
}

double Lean::StandoffFor(const Runtime& rt, const Frustum& frustum) {
    if (!c_.nearClip) return c_.radiusCm;
    const auto nearClip = c_.nearClip->Number(rt);
    if (!nearClip || !(*nearClip > 0) || !std::isfinite(*nearClip) || !(frustum.fovDeg > 0 && frustum.fovDeg < 180) ||
        !(frustum.aspect > 0)) {
        if (!loggedNoNear_) {
            loggedNoNear_ = true;
            log::Line("lean: no near plane to size the standoff from (near clip %s, FOV %.1f, window %.3f wide to 1 high), so such a "
                      "frame gets no lean (logged once)",
                      nearClip ? std::to_string(*nearClip).c_str() : "unread", frustum.fovDeg, frustum.aspect);
        }
        return 0;
    }
    const double tangent = std::tan(frustum.fovDeg * 3.14159265358979323846 / 360.0);
    const double tanV = frustum.vertical ? tangent : tangent / frustum.aspect;
    const double tanH = frustum.vertical ? tangent * frustum.aspect : tangent;
    const double cornerCm = *nearClip / map_.unitsPerMetre * 100.0 * std::sqrt(1 + tanH * tanH + tanV * tanV);
    const double standoff = cornerCm * kPastCorners;
    if (standoff > c_.radiusCm && !loggedNearRadius_) {
        loggedNearRadius_ = true;
        log::Line("lean: the near plane's corners reach %.1f cm from the eye, past radius_cm %.1f, so the eye is held %.1f cm off surfaces",
                  cornerCm, c_.radiusCm, standoff);
    }
    return std::max(c_.radiusCm, standoff);
}

void Lean::Begin(const Runtime& rt, const Frustum& frustum) {
    ready_ = false;
    leanReady_ = false;
    const double standoff = StandoffFor(rt, frustum);
    if (standoff > 0) sweep_.settings.radius = static_cast<float>(standoff);
    if (c_.onlyWhile) {
        const auto v = c_.onlyWhile->Number(rt);
        if (!v || *v == 0) return;
    }
    for (std::size_t i = 0; i < c_.args.size(); ++i) {
        if (c_.args[i].kind != BoundArg::Kind::Path) continue;
        const auto v = c_.args[i].path->Evaluate(rt);
        if (!v || v->bits == 0) return;
        pathValues_[i] = v->bits;
    }
    if (c_.watched) {
        AcquireSRWLockShared(&lock_);
        const bool fresh = kept_.have && nowMs_() - kept_.atMs <= kKeptMs;
        if (fresh) gameValues_ = kept_.args;
        ReleaseSRWLockShared(&lock_);
        if (!fresh) {
            if (!loggedStale_) {
                loggedStale_ = true;
                log::Line("lean: the game has made no aim trace along the view in the last %llu ms, so %s is not called and the "
                          "lean is held back until it does (logged once)",
                          static_cast<unsigned long long>(kKeptMs), c_.call.undecorated.c_str());
            }
            return;
        }
    }
    ready_ = true;
    leanReady_ = standoff > 0;
}

cam::LeanObstruction Lean::Sweep(void* self, const math::Vec3& start, const math::Vec3& direction, float length) {
    Lean& t = *static_cast<Lean*>(self);
    if (!t.leanReady_ && t.withholds_) {
        if (!t.loggedWithheld_) {
            t.loggedWithheld_ = true;
            log::Line("lean: held back on a frame the walls cannot be asked about (logged once)");
        }
        cam::LeanObstruction none;
        none.queried = true;
        none.blocked = true;
        none.distance = 0;
        return none;
    }
    return cam::LineSweepTravelQuery(&t.sweep_, start, direction, length);
}

cam::LineHit Lean::Cast(void* self, const math::Vec3& start, const math::Vec3& direction, float length) {
    Lean& t = *static_cast<Lean*>(self);
    return t.CastFor(start, direction, length, t.loggedFault_, "lean", "the lean runs without collision");
}

cam::LineHit Lean::AimCast(void* self, const math::Vec3& start, const math::Vec3& direction, float length) {
    Lean& t = *static_cast<Lean*>(self);
    return t.CastFor(start, direction, length, t.loggedAimFault_, "marker", "the free look marker sits on the aim's direction");
}

cam::LineHit Lean::CrosshairCast(void* self, const math::Vec3& start, const math::Vec3& direction, float length) {
    Lean& t = *static_cast<Lean*>(self);
    return t.CastFor(start, direction, length, t.loggedCrosshairFault_, "reticle",
                     "the crosshair is placed [reticle] distance_m down the aim");
}

cam::LineHit Lean::CastFor(const math::Vec3& start, const math::Vec3& direction, float length, bool& loggedFault, const char* who,
                           const char* without) {
    cam::LineHit hit;
    if (!ready_) return hit;
    const double units = map_.unitsPerMetre / 100.0;
    double fromD[3], dirD[3];
    frame::FromSharedCm(map_, {start.x, start.y, start.z}, fromD);
    frame::FromShared(map_, {direction.x, direction.y, direction.z}, dirD);
    const double reach = length * units;
    // Four floats each: an engine may move a vector with one 16-byte load or
    // store.
    float from[4] = {}, dir[4] = {};
    for (int i = 0; i < 3; ++i) {
        from[i] = static_cast<float>(fromD[i]);
        dir[i] = static_cast<float>(dirD[i]);
    }
    float range = static_cast<float>(reach);
    float to[4] = {};
    for (int i = 0; i < 3; ++i) to[i] = static_cast<float>(fromD[i] + dirD[i] * reach);
    constexpr std::size_t kScratch = 256;
    alignas(16) std::uint8_t scratch[hooks::kCallArgs][kScratch];
    std::uint64_t args[hooks::kCallArgs] = {};
    bool byRange = false;
    for (std::size_t i = 0; i < c_.args.size(); ++i) {
        const BoundArg& a = c_.args[i];
        switch (a.kind) {
            case BoundArg::Kind::From: args[i] = reinterpret_cast<std::uint64_t>(from); break;
            case BoundArg::Kind::Direction: args[i] = reinterpret_cast<std::uint64_t>(dir); break;
            case BoundArg::Kind::Range:
                args[i] = reinterpret_cast<std::uint64_t>(&range);
                byRange = true;
                break;
            case BoundArg::Kind::To: args[i] = reinterpret_cast<std::uint64_t>(to); break;
            case BoundArg::Kind::Scratch:
                std::memset(scratch[i], 0, kScratch);
                args[i] = reinterpret_cast<std::uint64_t>(scratch[i]);
                break;
            case BoundArg::Kind::Null: args[i] = 0; break;
            case BoundArg::Kind::Integer: args[i] = static_cast<std::uint64_t>(a.value); break;
            case BoundArg::Kind::Path: args[i] = pathValues_[i]; break;
            case BoundArg::Kind::Game: args[i] = gameValues_[i]; break;
        }
    }
    const auto result = hooks::CallFor(callAt_, c_.params, shape_, args, c_.args.size());
    if (!result) {
        if (!loggedFault) {
            loggedFault = true;
            log::Line("%s: %s is not called, as the object it is called on does not read; %s while it does not", who, c_.call.undecorated.c_str(),
                      without);
        }
        return hit;
    }
    const std::uint64_t mask = c_.call.sig.type.size >= 8 ? ~0ull : (1ull << (8 * c_.call.sig.type.size)) - 1;
    hit.queried = true;
    hit.hit = (*result & mask) != 0;
    if (!hit.hit) return hit;
    if (!byRange) {
        // How far along the cast the end point was moved back to, from the
        // start the call was given. A contact puts it back on the start, and
        // the call's own rounding can leave it a hair behind.
        double along = 0;
        for (int i = 0; i < 3; ++i) along += (static_cast<double>(to[i]) - from[i]) * dirD[i];
        if (along < 0 && along > -reach * 0.001) along = 0;
        range = static_cast<float>(along);
    }
    if (!(range >= 0) || range > reach * 1.001) {
        // A distance the cast could not have reached: the call does not give
        // the hit where the profile says. Counted as a cast that did not run.
        if (!loggedFault) {
            loggedFault = true;
            log::Line("%s: %s reported a hit %.3f units out on a %.3f unit cast; the call does not shorten `%s` to the hit",
                      who, c_.call.undecorated.c_str(), range, reach, byRange ? "range" : "to");
        }
        return cam::LineHit{};
    }
    hit.distance = static_cast<float>(range / units);
    return hit;
}

}  // namespace uht::exported
