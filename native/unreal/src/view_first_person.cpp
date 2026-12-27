// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "view_first_person.h"

#include <algorithm>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/unreal/ue_params.h>

#include "abzu_steering.h"
#include "ascent_coop.h"
#include "ascent_steering.h"
#include "first_person_hide.h"
#include "profile_shared.h"
#include "swoop.h"
#include "ue_engine.h"
#include <cameraunlock/unreal/ue_object_sweep.h>
#include "gta_trilogy_steering.h"
#include "weird_west_steering.h"

#include "game_math.h"

namespace uht::view {
namespace {

namespace log = ::cameraunlock::logging;

constexpr const char* kSwitchedOff = "switched off";
const std::vector<std::string> kPrimitiveComponent{"PrimitiveComponent"};

}  // namespace

FirstPersonCamera::FirstPersonCamera(Scene& scene, Gates& gates, const ue::Discovery& discovery, const cu::Reflection& refl,
                                     const cameraunlock::memory::LoadedModule& code, const profile::FirstPerson& section,
                                     std::ptrdiff_t fovAfterLocation, const std::atomic<HWND>& window)
    : scene_(scene),
      gates_(gates),
      d_(discovery),
      refl_(refl),
      section_(section),
      eye_(discovery, refl, section),
      fovAfterLocation_(fovAfterLocation),
      window_(window),
      thirdPersonWhile_(refl, scene.Paths(), section.thirdPersonWhile) {
    on_.store(section.startOn);
    if (!section.hideComponents.empty()) {
        try {
            playerHidden_.emplace(discovery, refl);
        } catch (const std::exception& e) {
            log::Line("first person: hide_components hide from every view, mirrors included: %s", e.what());
        }
    }
    if (section.keepOffWalls) {
        pawnLocation_ = cu::ScriptFunction(refl, discovery.processEvent, "/Script/Engine.Actor:K2_GetActorLocation");
        pawnLocation_.Param("ReturnValue", static_cast<std::size_t>(discovery.layout.realSize) * 3);
    }
    if (!section.spareBone.empty()) {
        try {
            bodyCopy_.emplace(discovery, refl, section.bone, section.spareBone);
        } catch (const std::exception& e) {
            log::Line("first person: %s is hidden on the body, in its shadow and every view, as the player cannot be shown a "
                      "copy without it: %s", section.bone.c_str(), e.what());
        }
    }
    for (auto& why : holdWhy_) why.assign(section.hold.size(), std::string{});
    for (const profile::FirstPerson::HoldWrite& h : section.hold)
        log::Line("first person: holds %s at %g while the view is at the eye", h.path.text.c_str(), h.value);
    const std::uintptr_t info = discovery.objects.FindPath("/Script/Engine.MinimalViewInfo");
    if (const auto nearClip = info ? refl.Find(info, "PerspectiveNearClipPlane") : std::nullopt) {
        nearClipAfterLocation_ = nearClip->offset - discovery.viewInfo.location;
        log::Line("first person: near clip %.1f cm, through MinimalViewInfo.PerspectiveNearClipPlane",
                  section.nearClipM * kCmPerMetre);
    } else if (std::string why;
               (nearClippingPlane_ = ue::FindNearClippingPlane(*discovery.objects.mem, code, code.Map(), why))) {
        log::Line("first person: this build's MinimalViewInfo has no PerspectiveNearClipPlane; near clip %.1f cm "
                  "through GNearClippingPlane at +0x%llx, now %.2f cm",
                  section.nearClipM * kCmPerMetre, static_cast<unsigned long long>(nearClippingPlane_ - code.Map().base),
                  *reinterpret_cast<const float*>(nearClippingPlane_));
    } else {
        log::Line("first person: the near clip stays the engine's: this build's MinimalViewInfo has no "
                  "PerspectiveNearClipPlane, and %s", why.c_str());
    }
}

void FirstPersonCamera::Toggle() {
    const bool on = !on_.load();
    on_.store(on);
    log::Line("hotkey: first person %s", on ? "on" : "off");
}

FirstPersonCamera::View FirstPersonCamera::Last(int player) const {
    AcquireSRWLockShared(&viewsLock_);
    const View v = views_[static_cast<std::size_t>(player)];
    ReleaseSRWLockShared(&viewsLock_);
    return v;
}

void FirstPersonCamera::DrawFrom(const View& v, cu::FVector& location, cu::FRotator& rotation, std::uintptr_t viewInfo) const {
    float* const fov = reinterpret_cast<float*>(viewInfo + fovAfterLocation_);
    if (v.flying) {
        location = v.flown.location;
        rotation = v.flown.rotation;
        *fov = static_cast<float>(v.flown.fov);
    } else {
        location = v.eye;
        rotation = v.facing;
        if (v.fov > 0) *fov = v.fov;
    }
    if (v.drawn && nearClipAfterLocation_) *reinterpret_cast<float*>(viewInfo + nearClipAfterLocation_) = v.nearClip;
}

// Game thread. GNearClippingPlane takes the profile's near clip while any
// player's view is drawn from the eye, and the game's value back once none is.
void FirstPersonCamera::HoldNearClip() {
    bool anyDrawn = false;
    AcquireSRWLockShared(&viewsLock_);
    for (const View& v : views_) anyDrawn = anyDrawn || v.drawn;
    ReleaseSRWLockShared(&viewsLock_);
    float& plane = *reinterpret_cast<float*>(nearClippingPlane_);
    if (anyDrawn == gameNearClip_.has_value()) return;
    if (anyDrawn) {
        gameNearClip_ = plane;
        plane = static_cast<float>(section_.nearClipM * kCmPerMetre);
        log::Line("first person: GNearClippingPlane %.2f cm, the game's %.2f kept for later", plane, *gameNearClip_);
    } else {
        plane = *gameNearClip_;
        gameNearClip_.reset();
        log::Line("first person: GNearClippingPlane back to the game's %.2f cm", plane);
    }
}

// The profile's vertical FOV as the view info's FOV: unchanged where the engine
// measures it vertically, else horizontal at the aspect ratio it is measured at; 0 keeps the game's, as
// does a window with no area (minimised).
float FirstPersonCamera::OwnFov(int player, std::uintptr_t controller, const std::optional<FovMeasure>& measure) const {
    const double vertical = section_.fov;
    if (vertical <= 0) return 0;
    if (measure && measure->axis == ::cameraunlock::camera::FovAxis::Vertical) return static_cast<float>(vertical);
    if (measure) return static_cast<float>(::cameraunlock::camera::fov::FromVertical(vertical, ::cameraunlock::camera::FovAxis::Horizontal, measure->aspect));
    if (!measure) {
        static bool said = false;
        if (!said)
            log::Line("first person: what the view's FOV measures does not read (LocalPlayer.AspectRatioAxisConstraint or the "
                      "game window), so the [first_person] fov is drawn as a horizontal FOV across the window");
        said = true;
    }
    RECT rc{};
    const HWND window = window_.load();
    if (!window || !GetClientRect(window, &rc) || rc.right <= 0 || rc.bottom <= 0) return 0;
    const cu::split::Part part = PartOf(player, controller);
    const double width = rc.right * part.w, height = rc.bottom * part.h;
    return static_cast<float>(::cameraunlock::camera::fov::FromVertical(vertical, ::cameraunlock::camera::FovAxis::Horizontal, width / height));
}

cu::split::Part FirstPersonCamera::PartOf(int player, std::uintptr_t controller) const {
    if (steering_ != Steering::Ascent) return {};
    return ascent::coop::PartOf(player, controller).value_or(cu::split::Part{});
}

std::uintptr_t FirstPersonCamera::BodyOf(std::uintptr_t controller, std::uintptr_t pawn, std::string& why) {
    if (!pawn) {
        why = "no pawn";
        return 0;
    }
    const auto v = scene_.Read(section_.body, scene_.RootsOf(controller), why);
    const bool object = v && v->kind == ue::Value::Kind::Object && v->object;
    if (object && scene_.ClassMatches(v->object, kSkinnedMeshComponent)) return v->object;
    if (v)
        why = section_.body.text + " is no skinned mesh" + (object ? " but a " + d_.objects.ClassName(v->object) : std::string{});
    else
        why = section_.body.text + " does not read: " + why;
    return 0;
}

bool FirstPersonCamera::PlaceEye(int player, std::uintptr_t controller, std::uintptr_t mesh, const cu::FRotator& facing, cu::FVector& location) {
    if (!eye_.Place(mesh, facing, location)) return false;
    if (headLean_) {
        const cu::FVector leaned = headLean_->Leaned(mesh);
        location = {location.X - leaned.X, location.Y - leaned.Y, location.Z - leaned.Z};
    }
    if (offWalls_) {
        cu::ScriptFunction::Frame at(pawnLocation_);
        at.Call(scene_.RootsOf(controller).pawn);
        location = offWalls_(player, controller, cu::GetVector(at, "ReturnValue", static_cast<std::size_t>(d_.layout.realSize)), location);
    }
    return true;
}

bool FirstPersonCamera::Place(std::uintptr_t controller, int player, cu::FVector& location, cu::FRotator& rotation,
                              std::uintptr_t viewInfo, const std::optional<FovMeasure>& measure, std::optional<std::string>& held) {
    const std::size_t p = static_cast<std::size_t>(player);
    const std::uintptr_t pawn = scene_.RootsOf(controller).pawn;
    std::string why;
    const std::uintptr_t mesh = BodyOf(controller, pawn, why);
    View view;
    Flight& flight = flights_[p];
    std::optional<std::string>& logged = why_[p];
    // Steering takes the mouse from the frame after the camera reaches the eye,
    // so it starts from where the camera flew in to: the way the character faces.
    const bool wasFlownOut = flownOut_[p];
    const bool flyingIn = wasFlownOut || flight.way == Flight::Way::In;
    // The game's camera, rolled level, with facing = "camera": a game whose
    // controller never turns (a racer's chase camera follows the car), where a
    // roll at the eye would tip the horizon.
    const auto ownFacing = [&] {
        return section_.facing == profile::FirstPerson::Facing::Camera ? cu::FRotator{rotation.Pitch, rotation.Yaw, 0.0}
                                                                        : eye_.ControlRotation(controller);
    };
    std::optional<std::pair<cu::FVector, cu::FRotator>> eyeNow;
    bool turned = false;
    bool flownOut = false;
    const ue::Path* thirdPersonFor = nullptr;
    thirdPersonWhile_.Sweep(cu::SweepNowUs);
    // Asked switched off too: a death in the move ends it either way.
    const ue::Path* const ownMove =
        pawn ? thirdPersonWhile_.Holding(
                   pawn, [&](const ue::Path& path) { return scene_.RootOf(path, scene_.RootsOf(controller)); },
                   [&] { return gates_.HeldFor(section_.thirdPersonUntil, controller, location, rotation); })
             : nullptr;
    // The camera is the game's by a flight, not a cut: switched off, or given back by the profile.
    const auto flyOut = [&](std::string because) {
        flownOut = true;
        why = std::move(because);
        // Flying out, or about to: drawn last frame, or still flying in.
        if (mesh && (flight.way != Flight::Way::None || (logged && logged->empty()))) {
            // A steering module's facing is its own; the flight keeps the last one it drew.
            const cu::FRotator facing = steering_ == Steering::None ? ownFacing() : flight.eye.rotation;
            if (cu::FVector at; PlaceEye(player, controller, mesh, facing, at)) eyeNow.emplace(at, facing);
        }
    };
    if (!on_.load()) {
        flyOut(kSwitchedOff);
    } else if (mesh) {
        const ::uht::profile::FirstPersonAnswer asked =
            ::uht::profile::AskForFirstPerson([&] { return gates_.HeldBy(controller, location, rotation); });
        if (asked.standsForPose) held = asked.held;
        // Before the gates, which cut: the move may also hold one of them.
        if (ownMove) {
            thirdPersonFor = ownMove;
            flyOut("third person while " + thirdPersonFor->text);
        } else if (!asked.held.empty()) {
            why = asked.held;
        } else if (!refused_.empty()) {
            why = refused_;
        } else if (steering_ == Steering::Ascent && ascent::Rejected()) {
            why = "The Ascent's movement function takes other than the camera here, so the steering cannot follow the view";
        } else if (steering_ == Steering::WeirdWest && !weird_west::Rejected().empty()) {
            why = weird_west::Rejected();
        } else if (steering_ == Steering::Abzu && !abzu::Rejected().empty()) {
            why = abzu::Rejected();
        } else {
            bool steered = true;
            switch (steering_) {
            case Steering::None:
                view.facing = ownFacing();
                if (bodyTurner_ && flight.way == Flight::Way::None && !flyingIn) {
                    TurnBody(pawn, mesh, view.facing.Yaw);
                    turned = true;
                }
                break;
            case Steering::Ascent:
                view.facing = flyingIn ? ascent::CharacterFacing(player, controller, pawn) : ascent::Facing(player, controller, pawn);
                break;
            case Steering::WeirdWest:
                view.facing = flyingIn ? weird_west::CharacterFacing(pawn) : weird_west::Facing(player, controller, pawn);
                break;
            case Steering::Abzu:
                if (flyingIn) view.facing = abzu::CharacterFacing(pawn);
                else if (const auto facing = abzu::Facing(controller, pawn, window_.load(), why)) view.facing = *facing;
                else steered = false;
                break;
            case Steering::GtaTrilogy:
                // The camera flies in to where the game's own camera faces, and the view is held from there.
                if (flyingIn) {
                    view.facing = ownFacing();
                } else {
                    std::string unread;
                    const auto on = scene_.Read(gta_trilogy::Interface(), scene_.RootsOf(controller), unread);
                    const bool object = on && on->kind == ue::Value::Kind::Object;
                    if (on && !object) unread = "it is not an object";
                    view.facing = gta_trilogy::Facing({pawn, object ? on->object : 0, unread, ownFacing(), window_.load()});
                }
                break;
            }
            if (steered && !(view.drawn = PlaceEye(player, controller, mesh, view.facing, view.eye))) why = "the mesh has no " + section_.bone + " bone";
        }
    }
    if (view.drawn) {
        why.clear();
        view.fov = OwnFov(player, controller, measure);
        view.nearClip = static_cast<float>(section_.nearClipM * kCmPerMetre);
    }

    const first_person::Flown game{location, rotation, *reinterpret_cast<const float*>(viewInfo + fovAfterLocation_)};
    const DrawnEye drawnEye{view.eye, view.facing, view.fov};
    const Flight::Way began = StepFlight(flight, NowMs(), view.drawn ? &drawnEye : nullptr, game.fov, flownOut, wasFlownOut,
                                         logged && logged->empty(), eyeNow);
    flownOut_[p] = flownOut;
    if (const ue::Path* was = std::exchange(thirdPersonFor_[p], thirdPersonFor); was && view.drawn)
        log::Line("first person: player %d's view goes back to the eye: %s has ended", player + 1, was->text.c_str());
    if (began == Flight::Way::In) log::Line("first person: player %d's camera flies in to the eye", player + 1);
    if (began == Flight::Way::Out) log::Line("first person: player %d's camera flies out to the game's", player + 1);
    view.flying = flight.way != Flight::Way::None;
    if (view.flying) {
        view.flown = first_person::Fly(game, flight.eye, flight.at);
        view.share = flight::Share(flight.at);
        view.flownToOwnFov = flight.eyeOwnFov;
        view.ownFov = flight.eyeOwnFov ? flight.eye.fov : 0.0;
    }

    HoldBody(player, pawn, view.drawn && !view.flying);
    if (bodyTurner_ && mesh && !turned) bodyTurner_->LetGo(mesh);
    const bool atEye = view.drawn && !view.flying;
    const std::int32_t localPlayers = scene_.LocalPlayerCount(controller);
    const bool ownListHides = !section_.hideComponents.empty() && HideComponents(controller, player, atEye, localPlayers);
    const bool ownCopy = bodyCopy_ && bodyCopy_->Update(player, controller, pawn, mesh, scene_.RootsOf(controller).viewTarget, atEye);
    const bool hideBone = first_person::HideBoneOnBody(localPlayers, ownListHides, ownCopy);
    if (atEye && !ownCopy) {
        const std::int32_t by = (first_person::AloneOnScreen(localPlayers) ? 1 : localPlayers) * (hideBone ? 1 : -1);
        if (by != headHiddenBy_[p]) {
            headHiddenBy_[p] = by;
            if (!hideBone)
                log::Line("first person: %d local players, so %s stays on player %d's body for the others' views; the parts in "
                          "hide_components are kept out of the player's own view",
                          localPlayers, section_.bone.c_str(), player + 1);
            else if (!first_person::AloneOnScreen(localPlayers))
                log::Line("first person: %d local players, but no part of player %d's head is kept out of the player's own "
                          "view alone, so %s is hidden on the body, in the other players' views too: the profile lists no "
                          "hide_components, or none of them could go on the player's own list (the lines above say why)",
                          localPlayers, player + 1, section_.bone.c_str());
            else
                log::Line("first person: one local player, so %s is hidden on player %d's body", section_.bone.c_str(),
                          player + 1);
        }
    }
    // The head shows until the camera is at the eye.
    eye_.Hide(player, mesh, atEye && hideBone);
    if (view.drawn || view.flying) DrawFrom(view, location, rotation, viewInfo);
    const bool settled = view.settled = view.drawn && !view.flying && !flyingIn;
    if (steering_ == Steering::Ascent)
        ascent::KeepFacing(player, controller,
                           view.flying ? std::optional(flight.eye.rotation.Yaw)
                                       : view.drawn && !settled ? std::optional(view.facing.Yaw) : std::nullopt);
    AcquireSRWLockExclusive(&viewsLock_);
    views_[p] = view;
    ReleaseSRWLockExclusive(&viewsLock_);
    if (nearClippingPlane_) HoldNearClip();
    if (logged == why) return settled;
    logged = why;
    if (view.drawn)
        log::Line("first person: player %d's view is drawn from the eye (%.0f %.0f %.0f), facing pitch %.1f yaw %.1f, FOV %.1f",
                  player + 1, view.eye.X, view.eye.Y, view.eye.Z, view.facing.Pitch, view.facing.Yaw, view.fov);
    else
        log::Line("first person: player %d's view is the game's: %s", player + 1, why.c_str());
    return settled;
}

bool FirstPersonCamera::HideComponents(std::uintptr_t controller, int player, bool atEye, std::int32_t localPlayers) {
    std::vector<std::uintptr_t> components;
    std::vector<std::string>& whys = hideWhy_[static_cast<std::size_t>(player)];
    whys.resize(section_.hideComponents.size());
    for (std::size_t i = 0; atEye && i < section_.hideComponents.size(); ++i) {
        const ue::Path& path = section_.hideComponents[i];
        std::string why;
        const auto v = scene_.Read(path, scene_.RootsOf(controller), why);
        if (v && v->kind == ue::Value::Kind::Object && v->object && scene_.ClassMatches(v->object, kPrimitiveComponent))
            components.push_back(v->object);
        else if (v && v->kind == ue::Value::Kind::Object && !v->object)
            why = "it is null";
        else if (v)
            why = "it is no primitive component";
        if (why != whys[i] && !why.empty())
            log::Line("first person: %s stays in view: %s", path.text.c_str(), why.c_str());
        whys[i] = why;
    }
    const std::size_t p = static_cast<std::size_t>(player);
    std::vector<std::uintptr_t> everyView, ownView;
    for (const std::uintptr_t c : components) {
        std::string why = "this build has no list of what a player does not see";
        const bool taken = playerHidden_ && playerHidden_->Hide(controller, c, why);
        const first_person::HideBy by = first_person::HideComponent(taken, localPlayers);
        if (by == first_person::HideBy::OwnView) {
            ownView.push_back(c);
            continue;
        }
        const std::string said = why + (by == first_person::HideBy::EveryView ? " (every view)" : " (no view)");
        if (std::string& was = everyViewWhy_[p][c]; said != was) {
            was = said;
            if (by == first_person::HideBy::EveryView)
                log::Line("first person: %s is hidden from every view, mirrors included, as the player's own list cannot "
                          "take it: %s", d_.objects.Name(c).c_str(), why.c_str());
            else
                log::Line("first person: %s stays in player %d's view, as the player's own list cannot take it and %d "
                          "local players would lose it from theirs: %s",
                          d_.objects.Name(c).c_str(), player + 1, localPlayers, why.c_str());
        }
        if (by == first_person::HideBy::EveryView) everyView.push_back(c);
    }
    std::vector<Listed>& listed = listed_[p];
    for (auto it = listed.begin(); it != listed.end();) {
        if (it->controller == controller && cu::Live(d_.objects, it->component, it->componentIndex) &&
            std::find(ownView.begin(), ownView.end(), it->component) != ownView.end()) {
            ++it;
            continue;
        }
        if (cu::Live(d_.objects, it->controller, it->controllerIndex) && cu::Live(d_.objects, it->component, it->componentIndex)) {
            playerHidden_->Show(it->controller, it->component);
            log::Line("first person: showed %s to player %d again", d_.objects.Name(it->component).c_str(), player + 1);
        }
        it = listed.erase(it);
    }
    for (const std::uintptr_t c : ownView) {
        if (std::any_of(listed.begin(), listed.end(), [&](const Listed& l) { return l.component == c; })) continue;
        listed.push_back({controller, *reinterpret_cast<const std::int32_t*>(controller + cu::kUObjectIndex), c,
                          *reinterpret_cast<const std::int32_t*>(c + cu::kUObjectIndex)});
        log::Line("first person: hid %s from player %d's own view; mirrors and its shadow keep it", d_.objects.Name(c).c_str(),
                  player + 1);
    }
    eye_.HideComponents(player, everyView, atEye);
    return !ownView.empty();
}

std::optional<FirstPersonCamera::HeldAt> FirstPersonCamera::Resolve(std::uintptr_t pawn, const ue::Path& path,
                                                                    std::string& why) {
    const cu::Objects& objects = d_.objects;
    std::uintptr_t container = pawn;
    std::uintptr_t type = objects.Class(pawn);
    holdWalk_.clear();
    const auto walked = [&] {
        std::string text = "pawn";
        for (const cu::Field* walkedField : holdWalk_) text += "." + walkedField->name;
        return text;
    };
    for (std::size_t i = 0; i < path.segments.size(); ++i) {
        const std::string& name = path.segments[i].names[0];
        const auto key = std::make_pair(type, &name);
        auto it = holdFields_.find(key);
        if (it == holdFields_.end()) it = holdFields_.emplace(key, refl_.Find(type, name)).first;
        const std::optional<cu::Field>& f = it->second;
        if (!f) {
            why = walked() + " (" + objects.Name(type) + ") has no property " + name;
            return std::nullopt;
        }
        holdWalk_.push_back(&*f);
        if (i + 1 == path.segments.size()) {
            const std::optional<first_person::HeldType> held = first_person::HeldTypeOf(f->type);
            if (!held) {
                why = walked() + " is a " + f->type + ", not a bool, integer or real";
                return std::nullopt;
            }
            HeldAt h{reinterpret_cast<std::uint8_t*>(container + static_cast<std::uintptr_t>(f->offset)), *held, 0};
            if (held->kind == first_person::HeldType::Kind::Bool) {
                std::int32_t byte = 0;
                if (!refl_.BoolBit(*f, byte, h.mask)) {
                    why = walked() + " has no bool layout";
                    return std::nullopt;
                }
                h.at = reinterpret_cast<std::uint8_t*>(container + static_cast<std::uintptr_t>(byte));
            } else if (f->size != held->width) {
                why = walked() + " is " + std::to_string(f->size) + " bytes, not a single " + f->type;
                return std::nullopt;
            }
            return h;
        }
        if (f->type == "StructProperty") {
            container += static_cast<std::uintptr_t>(f->offset);
            type = refl_.PropertyStruct(*f);
            continue;
        }
        if (f->type != "ObjectProperty" && f->type != "ObjectPtrProperty") {
            why = walked() + " is a " + f->type + ", not an object or struct to walk into";
            return std::nullopt;
        }
        container = objects.mem->Ptr(container + static_cast<std::uintptr_t>(f->offset));
        if (!container) {
            why = walked() + " is null";
            return std::nullopt;
        }
        type = objects.Class(container);
    }
    why = "the path names nothing";
    return std::nullopt;
}

void FirstPersonCamera::TurnBody(std::uintptr_t pawn, std::uintptr_t mesh, double viewYaw) {
    // Only a pawn the body is part of: a vehicle or a mount the character rides is the game's to turn.
    if (d_.objects.Outer(mesh) != pawn) {
        if (!bodyTurnLogged_ || *bodyTurnLogged_) {
            bodyTurnLogged_ = false;
            log::Line("first person: the body is not turned to the view: %s is not %s's own",
                      d_.objects.Name(mesh).c_str(), d_.objects.Name(pawn).c_str());
        }
        return;
    }
    bodyTurner_->Want(mesh, pawn, viewYaw + *section_.turnBodyYaw);
    bodyTurner_->DrawNow(mesh);
    if (!bodyTurnLogged_ || !*bodyTurnLogged_) {
        bodyTurnLogged_ = true;
        log::Line("first person: the body is asked to turn to the view's yaw%+.0f", *section_.turnBodyYaw);
    }
}

void FirstPersonCamera::HoldBody(int player, std::uintptr_t pawn, bool atEye) {
    if (section_.hold.empty()) return;
    const std::size_t p = static_cast<std::size_t>(player);
    HeldPawn& h = held_[p];
    const std::int32_t index = pawn ? *reinterpret_cast<const std::int32_t*>(pawn + cu::kUObjectIndex) : -1;
    const bool same = h.pawn && h.pawn == pawn && h.index == index;
    if (h.pawn && (!atEye || !same)) {
        if (cu::Live(d_.objects, h.pawn, h.index)) {
            for (std::size_t i = 0; i < section_.hold.size(); ++i) {
                const std::string& text = section_.hold[i].path.text;
                const bool held = h.fields[i].held;
                if (!held) continue;
                std::string why;
                const auto at = Resolve(h.pawn, section_.hold[i].path, why);
                if (!at) {
                    log::Line("first person: %s is not put back: %s", text.c_str(), why.c_str());
                    continue;
                }
                if (at->at != h.at[i]) {
                    log::Line("first person: %s is not put back: it is on another object than the one held", text.c_str());
                    continue;
                }
                if (const auto back = first_person::LetGo(h.fields[i], first_person::ReadHeld(at->at, at->type, at->mask))) {
                    first_person::WriteHeld(at->at, at->type, at->mask, *back);
                    log::Line("first person: %s back to the game's %g", text.c_str(), *back);
                } else {
                    log::Line("first person: %s left at the game's own %g", text.c_str(),
                              first_person::ReadHeld(at->at, at->type, at->mask));
                }
            }
        } else {
            log::Line("first person: the pawn the hold was on is gone, nothing was put back");
        }
        h = HeldPawn{};
    }
    if (!atEye || !pawn) return;
    if (!h.pawn) {
        // A class unloaded with its level can leave another at its address, so
        // a looked-up field is trusted only while the pawn it was found on lives.
        holdFields_.clear();
        h = HeldPawn{pawn, index, std::vector<first_person::HeldField>(section_.hold.size()),
                     std::vector<std::uint8_t*>(section_.hold.size(), nullptr)};
    }
    for (std::size_t i = 0; i < section_.hold.size(); ++i) {
        const profile::FirstPerson::HoldWrite& w = section_.hold[i];
        std::string why;
        const auto at = Resolve(pawn, w.path, why);
        if (at) first_person::Fits(at->type, w.value, why);
        if (!why.empty()) {
            if (why != holdWhy_[p][i]) log::Line("first person: %s is left to the game: %s", w.path.text.c_str(), why.c_str());
            holdWhy_[p][i] = why;
            continue;
        }
        holdWhy_[p][i].clear();
        first_person::HeldField& f = h.fields[i];
        if (f.held && at->at != h.at[i]) {
            log::Line("first person: %s is on another object now, the one held keeps what it has", w.path.text.c_str());
            f = first_person::HeldField{};
        }
        h.at[i] = at->at;
        const bool began = !f.held;
        first_person::Hold(f, first_person::ReadHeld(at->at, at->type, at->mask));
        if (began) log::Line("first person: %s held at %g, the game's %g", w.path.text.c_str(), w.value, f.game);
        first_person::WriteHeld(at->at, at->type, at->mask, w.value);
        f.wrote = first_person::ReadHeld(at->at, at->type, at->mask);
    }
}

void FirstPersonCamera::Settled(const Settling& f, const Trace& trace) const {
    const bool switchedOff = !on_.load();
    const HWND window = window_.load();
    if (steering_ == Steering::GtaTrilogy && !f.drawn) gta_trilogy::LetGo(switchedOff);
    if (steering_ == Steering::Abzu && !f.drawn) abzu::LetGo(flownOut_[static_cast<std::size_t>(f.player)]);
    // Unread, the FOV is horizontal, as OwnFov draws it then.
    const ::cameraunlock::camera::FovAxis axis = f.fovAxis.value_or(::cameraunlock::camera::FovAxis::Horizontal);
    if (steering_ == Steering::WeirdWest)
        weird_west::Settled({f.player, f.controller, f.pawn, f.drawn, switchedOff, f.eye, f.facing, f.view, f.viewRotation,
                             f.fov, axis, window},
                            trace);
    if (steering_ == Steering::Ascent)
        ascent::Settled({f.player, f.controller, f.pawn, f.drawn, switchedOff, f.eye, f.facing, f.view, f.viewRotation, f.fov,
                         axis, window, f.inside},
                        trace, [&] { return gates_.HeldBy(f.controller, f.eye, f.facing).empty(); });
}

}  // namespace uht::view
