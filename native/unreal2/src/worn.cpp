// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "worn.h"

#include <cstring>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include <cameraunlock/logging/file_log.h>

#include "session.h"

namespace uht::ue2::worn {
namespace {

namespace log = cameraunlock::logging;

// How many posed frames in, how often the game placed the actor again is logged.
constexpr int kReplacedLoggedAt = 600;

// An actor and where it was last left. A placement still where this backend
// put it was not placed again by the game, so the next frame works from the
// game's own placement, `base`.
struct Worn {
    std::uintptr_t actor = 0, cls = 0;
    std::optional<Property> location, rotation, collides;
    std::uint32_t collidesMask = 0;
    bool placed = false;
    Placement base, put;
    std::string why;
    bool logged = false;
    // Posed frames, and of those the ones the game had placed it again on.
    int frames = 0, replaced = 0;
};
std::vector<Worn> g;

void Learn(Worn& w, const Path& path, std::uintptr_t actor, std::uintptr_t cls) {
    const Reflection& r = session::Refl();
    w.cls = cls;
    w.location = r.FindProperty(cls, "Location");
    w.rotation = r.FindProperty(cls, "Rotation");
    w.collides = r.FindProperty(cls, "bCollideActors");
    const auto twelve = [](const std::optional<Property>& p) { return p && p->type == "StructProperty" && p->elementSize == 12; };
    if (!twelve(w.location) || !twelve(w.rotation))
        throw std::runtime_error("[[worn]] " + path.text + " is a " + r.ClassName(actor) + ", which has no Location vector and Rotation rotator");
    if (!w.collides || w.collides->type != "BoolProperty") throw std::runtime_error("[[worn]] " + path.text + " has no bCollideActors");
    w.collidesMask = r.BoolMask(*w.collides);
}

// Location and Rotation are written as they are, because BioShock 2's helmet
// answered false to SetLocation and SetRotation called through ProcessEvent
// and did not move.
void PlaceOne(Worn& w, const Path& path, const PosedView& view, const scene::Mat4* keep) {
    const Reflection& r = session::Refl();
    std::string why;
    const std::uintptr_t actor = session::ReadObject(path, "[[worn]]", why);
    if (why != w.why) {
        w.why = why;
        log::Line("worn: %s", why.empty() ? (path.text + " is back").c_str() : ("no " + path.text + ": " + why).c_str());
    }
    if (actor != w.actor) {
        w.actor = actor;
        w.placed = false;
    }
    if (!actor) return;
    if (const std::uintptr_t cls = r.Class(actor); cls != w.cls) Learn(w, path, actor, cls);
    // Location is written as it is, which leaves the collision hash where
    // the game last put the actor: only an actor outside it can be worn.
    if (Or0<std::uint32_t>(actor + w.collides->offset) & w.collidesMask)
        throw std::runtime_error("[[worn]] " + path.text + " collides with actors, so it cannot be moved without the engine");
    void* location = reinterpret_cast<void*>(actor + w.location->offset);
    void* rotation = reinterpret_cast<void*>(actor + w.rotation->offset);
    Placement now;
    std::memcpy(&now.location, location, sizeof(FVector));
    std::memcpy(&now.rotation, rotation, sizeof(FRotator));
    // The game may place one and not the other; each is taken from it when it did.
    const bool moved = !w.placed || now.location != w.put.location, turned = !w.placed || now.rotation != w.put.rotation;
    if (moved) w.base.location = now.location;
    if (turned) w.base.rotation = now.rotation;
    if (w.placed) {
        ++w.frames;
        if (moved || turned) ++w.replaced;
        if (w.frames == kReplacedLoggedAt)
            log::Line("worn: the game placed %s again on %d of the first %d posed frames", path.text.c_str(), w.replaced, kReplacedLoggedAt);
    }
    w.put = Wear(w.base.location, w.base.rotation, view.cleanEye, view.clean, view.eye, view.drawn);
    if (keep) w.put = scene::Keep(w.put, *keep);
    std::memcpy(location, &w.put.location, sizeof(FVector));
    std::memcpy(rotation, &w.put.rotation, sizeof(FRotator));
    w.placed = true;
    if (!w.logged && w.put.location != w.base.location) {
        w.logged = true;
        log::Line("worn: %s (%s) first moved with the head, from %.1f, %.1f, %.1f to %.1f, %.1f, %.1f", path.text.c_str(), r.PathName(actor).c_str(),
                  w.base.location.x, w.base.location.y, w.base.location.z, w.put.location.x, w.put.location.y, w.put.location.z);
    }
}

void PlaceAll(const PosedView& view, bool weaponPass, const scene::Mat4* keep) {
    const std::vector<Profile::Worn>& worn = session::GameProfile().worn;
    g.resize(worn.size());
    for (std::size_t i = 0; i < worn.size(); ++i)
        if (worn[i].weaponPass == weaponPass) PlaceOne(g[i], worn[i].actor, view, keep);
}

}  // namespace

void Place(const PosedView& view) { PlaceAll(view, false, nullptr); }

void PlaceInWeaponPass(const PosedView& view, const scene::Mat4* keep) { PlaceAll(view, true, keep); }

void Forget() { g.clear(); }

}  // namespace uht::ue2::worn
