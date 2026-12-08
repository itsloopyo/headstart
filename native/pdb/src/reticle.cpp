// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <algorithm>
#include <cctype>
#include <optional>
#include <stdexcept>
#include <string>

#include <cameraunlock/logging/file_log.h>

#include <cameraunlock/memory/process_memory.h>
#include "screen.h"
#include "view_features.h"
#include "view_state.h"

namespace uht::pdb::view {
namespace {

namespace log = ::cameraunlock::logging;

const cameraunlock::memory::ProcessMemory g_mem;

// Where the crosshair goes: a float argument, or a global float, or with
// `relative` a global integer too.
Bound BindPlace(const Symbols& s, const Path& path, const std::vector<Type>& params, bool relative, const std::string& where) {
    Bound b = path.Bind(s, params);
    if (b.IsValue() && !b.IsBareArg())
        throw std::runtime_error(where + " " + path.Text() + " is a call's return; the crosshair goes in an argument or a global");
    const Kind k = b.Leaf().kind;
    const bool integer = (k == Kind::Int || k == Kind::UInt) && !b.IsBitfield() && !b.IsBareArg() && relative;
    if (k != Kind::Float && !integer)
        throw std::runtime_error(where + " " + path.Text() + " is a " + b.Leaf().name +
                                 (relative ? ", not a float or a whole integer outside the arguments" : ", not a float"));
    return b;
}

Condition BindCondition(const Symbols& s, const profile::Condition& c, const std::vector<Type>& params, const std::string& where) {
    Condition out{BindNumber(s, c.path, params), 0, c.equal};
    const std::string& v = c.value;
    const bool number = std::isdigit(static_cast<unsigned char>(v.front())) || v.front() == '-' || v.front() == '+';
    if (number) {
        std::size_t used = 0;
        long long n = 0;
        try {
            n = std::stoll(v, &used, 0);
        } catch (const std::exception&) {
            used = 0;
        }
        if (used != v.size()) throw std::runtime_error(where + ": " + v + " is not a whole number");
        out.value = static_cast<double>(n);
    } else {
        out.value = static_cast<double>(s.Constant(v));
    }
    return out;
}

std::string DescribeCondition(const Condition& c, const profile::Condition& spec) {
    return Describe(c.path) + (c.equal ? " is " : " is not ") + spec.value + " = " + std::to_string(static_cast<long long>(c.value));
}

// Whether the condition holds; nothing when its path does not read.
std::optional<bool> Holds(const Condition& c, const std::uint64_t* args) {
    const auto v = c.path.Number(g_mem, args);
    if (!v) return std::nullopt;
    return (*v == c.value) == c.equal;
}

// Where the clean aim is: the profile's world point, or `distanceCm` down the
// clean view. Nothing when the point does not read.
std::optional<Vec3> AimPoint(const Reticle& r, const Pose& pose, const std::uint64_t* args) {
    if (r.aim) {
        GameView point;
        if (!ReadTriple(*r.aim, args, point.pos)) return std::nullopt;
        Vec3 aim;
        Rot unused;
        ToUnreal(g.convention, point, g.cmPerUnit, aim, unused);
        return aim;
    }
    const Vec3 f = Forward(pose.cleanRotation);
    return Vec3{pose.cleanLocation.x + f.x * r.distanceCm, pose.cleanLocation.y + f.y * r.distanceCm,
                pose.cleanLocation.z + f.z * r.distanceCm};
}

// The pose the HUD drawn now is drawn over: the frame's, once the view hook
// has run in it.
const Pose* FramePose() {
    if (!g.pose) return nullptr;
    if (g.frame && g.frame->Number(g_mem, nullptr) != g.pose->frame) return nullptr;
    return &*g.pose;
}

}  // namespace

detour::Target BindReticle(const Symbols& s, const profile::Profile& p, bool wait, std::vector<std::string>& notes) {
    const profile::Reticle& pr = *p.reticle;
    if (p.view.frame && p.view.frame->IsArgRooted())
        throw std::runtime_error("[reticle] needs [view] frame outside the view hook's arguments, to know the frame it draws in");
    detour::Target target = ResolveHook(s, pr.hook, wait);
    const std::vector<Type>& rp = target.params;
    Reticle r{BindPlace(s, pr.x, rp, pr.relative, "[reticle]"), BindPlace(s, pr.y, rp, pr.relative, "[reticle]")};
    r.relative = pr.relative;
    if (pr.aspect) r.aspect = BindNumber(s, *pr.aspect, rp);
    if (pr.width) r.width = BindNumber(s, *pr.width, rp);
    if (pr.height) r.height = BindNumber(s, *pr.height, rp);
    if (pr.fov) r.fov = BindNumber(s, *pr.fov, rp);
    if (pr.aim) r.aim = BindTriple(s, *pr.aim, rp);
    r.distanceCm = pr.shared.distanceCm;
    if (pr.when) r.when = BindCondition(s, *pr.when, rp, "[reticle] when");
    notes.push_back("reticle in " + pr.hook + " at " + Describe(r.x) + ", " + Describe(r.y) +
                    (r.relative ? " across " + Describe(*r.width) + " by " + Describe(*r.height)
                                : ", aspect " + Describe(*r.aspect)) +
                    (r.fov ? ", fov " + Describe(*r.fov) : "") +
                    (r.aim ? ", aim " + Describe(r.aim->base) : ", aim " + std::to_string(pr.shared.distanceCm / 100.0) + " m out") +
                    (r.when ? ", when " + DescribeCondition(*r.when, *pr.when) : ""));
    g.reticle = std::move(r);
    return target;
}

// The game's crosshair drawn where the clean aim lands in the tracked view, or
// not drawn while the aim is behind it.
std::uint64_t ReticleHook(int slot, std::uint64_t* args) {
    const Pose* framePose = FramePose();
    if (!framePose) return detour::CallOriginal(slot, args);
    const Pose& pose = *framePose;
    Reticle& r = *g.reticle;
    const auto unread = [&](const Bound& b, const char* as) {
        if (!r.loggedUnread) {
            r.loggedUnread = true;
            log::Line("reticle: %s does not read as %s; the crosshair stays where the game puts it", b.Text().c_str(), as);
        }
        return detour::CallOriginal(slot, args);
    };
    if (r.when) {
        const std::optional<bool> holds = Holds(*r.when, args);
        if (!holds) return unread(r.when->path, "a number");
        if (!*holds) return detour::CallOriginal(slot, args);
    }
    const std::optional<Vec3> aim = AimPoint(r, pose, args);
    if (!aim) return detour::CallOriginal(slot, args);
    double fov = pose.fov;
    if (r.fov) {
        const auto f = r.fov->Number(g_mem, args);
        if (!f || !IsFov(*f)) return unread(*r.fov, "a field of view");
        fov = *f;
    }
    if (!(fov > 0)) return detour::CallOriginal(slot, args);
    double aspect = 0, width = 0, height = 0;
    if (r.relative) {
        const auto w = r.width->Number(g_mem, args), h = r.height->Number(g_mem, args);
        if (!w || !(*w > 0)) return unread(*r.width, "a width");
        if (!h || !(*h > 0)) return unread(*r.height, "a height");
        width = *w, height = *h, aspect = width / height;
    } else {
        const auto a = r.aspect->Number(g_mem, args);
        if (!a || !(*a > 0)) return unread(*r.aspect, "a width / height");
        aspect = *a;
    }
    const std::optional<ScreenPoint> at = ProjectToScreen(*aim, pose.location, pose.rotation, fov, aspect);
    if (!at) return 0;
    double toX = at->x, toY = at->y;
    if (r.relative) {
        const std::optional<ScreenPoint> from = ProjectToScreen(*aim, pose.cleanLocation, pose.cleanRotation, fov, aspect);
        if (!from) return detour::CallOriginal(slot, args);
        const auto heldX = r.x.Number(g_mem, args), heldY = r.y.Number(g_mem, args);
        if (!heldX) return unread(r.x, "a number");
        if (!heldY) return unread(r.y, "a number");
        toX = *heldX + (at->x - from->x) * width;
        toY = *heldY + (at->y - from->y) * height;
    }
    if (!r.loggedMove) {
        r.loggedMove = true;
        log::Line("reticle: first crosshair moved to (%.3f, %.3f) of the screen%s", at->x, at->y,
                  r.relative ? (", " + std::to_string(toX) + ", " + std::to_string(toY) + " in the game's units").c_str() : "");
    }
    const Placed x = Place(r.x, args, toX), y = Place(r.y, args, toY);
    const std::uint64_t result = detour::CallOriginal(slot, args);
    Restore(y, args);
    Restore(x, args);
    return result;
}

ReticleFollowTargets BindReticleFollows(const Symbols& s, const profile::Profile& p, bool wait, std::vector<std::string>& notes) {
    ReticleFollowTargets out;
    for (const profile::ReticleFollow& pf : p.reticleFollows) {
        const std::string where = "[[reticle_follow]] " + pf.hook;
        detour::Target target = ResolveHook(s, pf.hook, wait);
        const std::vector<Type>& params = target.params;
        ReticleFollow f{pf.hook,
                        BindPlace(s, pf.x, params, true, where),
                        BindPlace(s, pf.y, params, true, where),
                        BindNumber(s, pf.width, params),
                        BindNumber(s, pf.height, params)};
        std::string note = "reticle follow in " + pf.hook + " at " + Describe(f.x) + ", " + Describe(f.y) + " across " +
                           Describe(f.width) + " by " + Describe(f.height);
        for (const profile::Condition& c : pf.when) {
            f.when.push_back(BindCondition(s, c, params, where + " when"));
            note += ", when " + DescribeCondition(f.when.back(), c);
        }
        for (const std::string& function : pf.unlessInside) {
            const auto known = std::find_if(g.insides.begin(), g.insides.end(), [&](const Inside& in) { return in.function == function; });
            const std::size_t index = static_cast<std::size_t>(known - g.insides.begin());
            if (index == g.insides.size()) {
                out.insides.push_back(ResolveHook(s, function, wait));
                g.insides.push_back({function});
            }
            f.unlessInside.push_back(index);
            note += ", not inside " + function;
        }
        if (pf.pincushion) {
            f.pincushion = BindNumber(s, *pf.pincushion, {});
            note += ", through a pincushion of " + Describe(*f.pincushion);
            if (pf.pincushionWhen) {
                f.pincushionWhen = BindCondition(s, *pf.pincushionWhen, params, where + " pincushion_when");
                note += " while " + DescribeCondition(*f.pincushionWhen, *pf.pincushionWhen);
            }
        }
        notes.push_back(note);
        out.follows.push_back(std::move(target));
        g.reticleFollows.push_back(std::move(f));
    }
    return out;
}

// Not drawn while the aim is behind the tracked view, as the crosshair is not.
std::uint64_t ReticleFollowHook(int slot, std::uint64_t* args) {
    ReticleFollow& f = g.reticleFollows[slot - g.reticleFollowSlot];
    const Pose* framePose = FramePose();
    if (!framePose) return detour::CallOriginal(slot, args);
    for (const std::size_t i : f.unlessInside)
        if (g.insides[i].depth > 0) return detour::CallOriginal(slot, args);
    const auto unread = [&](const Bound& b, const char* as) {
        if (!f.loggedUnread) {
            f.loggedUnread = true;
            log::Line("reticle follow: %s does not read as %s; what %s draws stays where the game puts it", b.Text().c_str(), as,
                      f.hook.c_str());
        }
        return detour::CallOriginal(slot, args);
    };
    for (const Condition& c : f.when) {
        const std::optional<bool> holds = Holds(c, args);
        if (!holds) return unread(c.path, "a number");
        if (!*holds) return detour::CallOriginal(slot, args);
    }
    const Pose& pose = *framePose;
    const Reticle& r = *g.reticle;
    const std::optional<Vec3> aim = AimPoint(r, pose, nullptr);
    if (!aim) return detour::CallOriginal(slot, args);
    double fov = pose.fov;
    if (r.fov) {
        const auto v = r.fov->Number(g_mem, nullptr);
        if (!v || !IsFov(*v)) return unread(*r.fov, "a field of view");
        fov = *v;
    }
    if (!(fov > 0)) return detour::CallOriginal(slot, args);
    const auto w = f.width.Number(g_mem, args), h = f.height.Number(g_mem, args);
    if (!w || !(*w > 0)) return unread(f.width, "a width");
    if (!h || !(*h > 0)) return unread(f.height, "a height");
    const double aspect = *w / *h;
    std::optional<ScreenPoint> at = ProjectToScreen(*aim, pose.location, pose.rotation, fov, aspect);
    std::optional<ScreenPoint> from = ProjectToScreen(*aim, pose.cleanLocation, pose.cleanRotation, fov, aspect);
    if (!at) return 0;
    if (!from) return detour::CallOriginal(slot, args);
    if (f.pincushion) {
        bool warped = true;
        if (f.pincushionWhen) {
            const std::optional<bool> holds = Holds(*f.pincushionWhen, args);
            if (!holds) return unread(f.pincushionWhen->path, "a number");
            warped = *holds;
        }
        if (warped) {
            const auto curve = f.pincushion->Number(g_mem, nullptr);
            if (!curve) return unread(*f.pincushion, "a number");
            at = ThroughPincushion(*at, *curve, aspect);
            from = ThroughPincushion(*from, *curve, aspect);
        }
    }
    const auto heldX = f.x.Number(g_mem, args), heldY = f.y.Number(g_mem, args);
    if (!heldX) return unread(f.x, "a number");
    if (!heldY) return unread(f.y, "a number");
    const double toX = *heldX + (at->x - from->x) * *w, toY = *heldY + (at->y - from->y) * *h;
    if (!f.loggedMove && (toX != *heldX || toY != *heldY)) {
        f.loggedMove = true;
        log::Line("reticle follow: first moved what %s draws by (%.4f, %.4f) in the game's units", f.hook.c_str(), toX - *heldX,
                  toY - *heldY);
    }
    const Placed x = Place(f.x, args, toX), y = Place(f.y, args, toY);
    const std::uint64_t result = detour::CallOriginal(slot, args);
    Restore(y, args);
    Restore(x, args);
    return result;
}

// Counts the game into and out of a function that holds reticle follows off.
std::uint64_t InsideHook(int slot, std::uint64_t* args) {
    Inside& in = g.insides[slot - g.insideSlot];
    ++in.depth;
    const std::uint64_t result = detour::CallOriginal(slot, args);
    --in.depth;
    return result;
}

}  // namespace uht::pdb::view
