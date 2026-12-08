// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "first_person.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <string>
#include <utility>

#include <cameraunlock/logging/file_log.h>

#ifndef _WIN64
#include "fps_controls.h"
#endif
#include "fps_look.h"
#include "head_turn_math.h"
#include "mem.h"
#include "props.h"

namespace uht::mtf::view {
namespace {

namespace log = ::cameraunlock::logging;

// How far off the line of sight a unit looked past may be, and how much
// nearer the eye another must be to be followed instead.
constexpr double kOffLineCm = 200, kNearerCm = 100;
// How far into a camera the unit it belongs to is looked for.
constexpr std::uint32_t kOwnerSpan = 0x40 * sizeof(void*);
// How far a hidden joint is shrunk.
constexpr double kShrunk = 0.001;
// The head goes once the camera is all but at the eye, and comes back as it leaves.
constexpr double kHeadGoesAt = 0.85;
constexpr double kLookAgainMs = 1000;

const char* NameOr(const dti::Class* cls, const char* otherwise) { return cls ? cls->name.c_str() : otherwise; }

}  // namespace

FirstPerson::FirstPerson(const image::Image& img, const dti::Registry& reg, const profile::FirstPerson& section, state::Singletons& singletons,
                         std::uint32_t eyeAt, std::uint32_t targetAt, std::uint32_t upAt, int player)
    : reg_(&reg), singletons_(&singletons), section_(section), eyeAt_(eyeAt), targetAt_(targetAt) {
    // Monster Hunter: World has no uCameraBase (its play cameras derive from uCamera; registry read
    // 2026-11-11), so there any camera is followed from, by the unit `follow` names.
    const dti::Class* base = reg.Named("uCameraBase");
    if (!base && !section.follow.empty()) base = reg.Named("uCamera");
    const dti::Class* model = reg.Named("uModel");
    const dti::Class* joint = reg.Named("uModel::Joint");
    if (!base || !model || !joint) throw std::runtime_error("first person needs uCameraBase (or uCamera with [first_person] follow), uModel and uModel::Joint in the registry");
    const auto target = props::Find(img, reg, *base, "mpTarget");
    // Resident Evil 6's uCameraBase registers no fields of its own (its createProperty is uCamera's;
    // BH6.exe read 2026-11-08), so its camera's target cannot be read: the followed unit is the one.
    if (!target && section.follow.empty())
        throw std::runtime_error("first person needs uCameraBase.mpTarget, or a [first_person] follow class where the game registers none");
    if (section.controls) {
        const dti::Class* play = reg.Named(section.controls->camera);
        if (!play) throw std::runtime_error("[first_person.controls] camera: the game has no class " + section.controls->camera);
        playCameraDti_ = play->dti;
    }
    if (player > 0) section_.controls.reset();
    on_ = player == 0 && section.startOn;
    cameraBaseDti_ = base->dti;
    modelDti_ = model->dti;
    mpTargetAt_ = target ? target->offset : 0;
    if (!section.follow.empty()) {
        const dti::Class* follow = reg.Named(section.follow);
        if (!follow) throw std::runtime_error("[first_person] follow: the game has no class " + section.follow);
        if (!reg.DerivesFrom(follow->dti, model->dti) || !singletons.IsUnit(*follow))
            throw std::runtime_error("[first_person] follow: " + follow->name + " is not a unit with a model");
        const dti::Class* coord = reg.Named("uCoord");
        const auto pos = coord ? props::Find(img, reg, *coord, "mPos") : std::nullopt;
        if (!pos) throw std::runtime_error("[first_person] follow needs uCoord.mPos");
        follow_ = follow;
        posAt_ = pos->offset;
        const auto parent = props::Find(img, reg, *base, "mpParent");
        parentAt_ = parent ? parent->offset : 0;
        if (player == 0)
            log::Line("view: first person follows the %s the camera belongs to, else the one nearest the line of sight, when the camera "
                  "holds no target (uCameraBase.mpParent at +0x%X, 0: not registered; uCoord.mPos at +0x%X)",
                  follow->name.c_str(), parentAt_, pos->offset);
    }
    jointVtables_ = reg.VtablesUnder(*joint);
    if (jointVtables_.empty()) throw std::runtime_error("uModel::Joint has no vtable");
    if (player > 0) {
        log::Line("view: player %d has no first person; the key is player one's", player + 1);
        return;
    }
    log::Line("view: first person on joint number %d, uCameraBase.mpTarget at +0x%X (0: not registered), %s", section.bone, mpTargetAt_,
              section.startOn ? "on" : "off until its key");
    if (section.controls) {
#ifdef _WIN64
        static_cast<void>(upAt);
        throw std::runtime_error("[first_person.controls] reads the play camera's 32-bit move code, which the 64-bit backend does not read");
#else
        std::uint32_t quatAt = 0;
        if (section.controls->turnBody) {
            const dti::Class* coord = reg.Named("uCoord");
            const auto quat = coord ? props::Find(img, reg, *coord, "mQuat") : std::nullopt;
            if (!quat || !quat->offset) throw std::runtime_error("[first_person.controls] turn_body needs uCoord.mQuat");
            quatAt = quat->offset;
        }
        fps::Install(img, reg, *section.controls, eyeAt, targetAt, upAt, follow_->dti, jointVtables_, posAt_, quatAt);
#endif
    }
}

bool FirstPerson::DerivesFrom(std::uintptr_t object, std::uintptr_t dti) const {
    const dti::Class* cls = reg_->OfObject(object);
    return cls && reg_->DerivesFrom(cls->dti, dti);
}

// The live unit of the profile's `follow` class an over-the-shoulder camera
// looks past: of those ahead of the eye and near its line of sight (eye to
// target), the one nearest the eye. The one followed stays until another is
// clearly nearer, so a partner walking across the line of sight is not taken.
// 0 when none is.
std::uintptr_t FirstPerson::NearestFollowed(std::uintptr_t camera) {
    V3 eye, target;
    if (!follow_ || !mem::ReadV3(camera + eyeAt_, eye) || !mem::ReadV3(camera + targetAt_, target)) return 0;
    const V3 d = target - eye;
    const double len = Length(d);
    if (!(len > 0)) return 0;
    std::uintptr_t best = 0;
    double bestAway = 0, bestOff = 0, keptAway = -1, keptOff = 0;
    for (std::uintptr_t u : singletons_->LiveUnits(*follow_)) {
        V3 p;
        if (!DerivesFrom(u, modelDti_) || !mem::ReadV3(u + posAt_, p)) continue;
        const V3 v = p - eye;
        const double along = Dot(v, d) / len;
        if (along <= 0) continue;
        const double away = Length(v);
        const double off = std::sqrt(std::max(0.0, away * away - along * along));
        if (off > kOffLineCm) continue;
        if (u == followed_) keptAway = away, keptOff = off;
        if (!best || away < bestAway) {
            best = u;
            bestAway = away;
            bestOff = off;
        }
    }
    if (keptAway >= 0 && !(bestAway < keptAway - kNearerCm)) {
        best = followed_;
        bestOff = keptOff;
    }
    if (best && best != followed_)
        log::Line("first person: the camera holds no target, so it follows the %s nearest its line of sight, %.0f cm off it",
                  NameOr(reg_->OfObject(best), "unit"), bestOff);
    followed_ = best;
    return best;
}

// The live unit of the profile's `follow` class the camera belongs to: the
// one its registered mpParent points to (Resident Evil 5's uCameraCtrl,
// Chris's in play; re5dx9.exe seen 2026-11-09), else the one it holds a
// pointer to in its first kOwnerSpan bytes, where each player has a camera of
// their own (Resident Evil 6's uCameraCtrl holds its player at +0x80, and its
// partner has another; BH6.exe seen 2026-11-08). That offset is taken from
// the first camera that holds exactly one live player in the span, and kept.
// 0 when the camera holds none.
std::uintptr_t FirstPerson::CameraOwner(std::uintptr_t camera) {
    if (!follow_) return 0;
    const std::vector<std::uintptr_t> live = singletons_->LiveUnits(*follow_);
    const auto isLive = [&](std::uintptr_t u) { return u && std::find(live.begin(), live.end(), u) != live.end(); };
    std::uintptr_t u = 0;
    if (parentAt_) {
        if (!mem::ReadPtr(camera + parentAt_, u) || !isLive(u)) return 0;
        if (u != followed_) log::Line("first person: the camera's mpParent is the %s it belongs to", NameOr(reg_->OfObject(u), "unit"));
        followed_ = u;
        return u;
    }
    // A cutscene's camera may hold a player at another offset.
    if (playCameraDti_ && !DerivesFrom(camera, playCameraDti_)) return 0;
    if (ownerAt_) return mem::ReadPtr(camera + ownerAt_, u) && isLive(u) ? u : 0;
    std::vector<std::pair<std::uint32_t, std::uintptr_t>> held;
    for (std::uint32_t off = mem::kPtr; off < kOwnerSpan; off += mem::kPtr)
        if (mem::ReadPtr(camera + off, u) && isLive(u)) held.push_back({off, u});
    if (held.size() > 1) {
        if (!saidOwnerAmbiguous_) {
            saidOwnerAmbiguous_ = true;
            log::Line("first person: the camera holds %zu live players in its first 0x%X bytes, so which it belongs to is not taken from it (said once)",
                      held.size(), kOwnerSpan);
        }
        return 0;
    }
    if (held.empty()) return 0;
    ownerAt_ = held.front().first;
    log::Line("first person: the camera holds the %s it belongs to at +0x%X", NameOr(reg_->OfObject(held.front().second), "unit"), ownerAt_);
    return held.front().second;
}

const skeleton::Skeleton* FirstPerson::SkeletonOf(std::uintptr_t camera) {
    std::uintptr_t model = 0;
    if (!DerivesFrom(camera, cameraBaseDti_)) return nullptr;
    // The camera's target, else the player the camera belongs to, else the one it looks past.
    if (!mpTargetAt_ || !mem::ReadPtr(camera + mpTargetAt_, model) || !DerivesFrom(model, modelDti_)) {
        model = CameraOwner(camera);
        if (!DerivesFrom(model, modelDti_)) model = NearestFollowed(camera);
    }
    if (!model) return nullptr;
    std::uintptr_t vt = 0;
    if (skeleton_ && skeleton_->model == model && mem::ReadPtr(skeleton_->joints, vt) && jointVtables_.count(vt)) return &*skeleton_;
    // A model still being loaded holds no skeleton yet (Monster Hunter: World's player while the
    // area loads, 2026-11-12), so one that held none is looked at again a second later.
    if (model == lookedAt_ && !skeleton_ && mem::NowMs() - lookedAtMs_ < kLookAgainMs) return nullptr;
    // The skeleton followed until now gets its head back (HideHead hides the new one's next).
    HideHead(false);
    lookedAt_ = model;
    lookedAtMs_ = mem::NowMs();
    skeleton_ = skeleton::Find(model, jointVtables_);
    hideOf_ = 0;
    hideTriedMs_ = -kLookAgainMs;
    const char* name = NameOr(reg_->OfObject(model), "model");
    if (skeleton_) {
        log::Line("first person: the followed %s has %u joints 0x%X apart, their world matrix 0x%X in", name, skeleton_->count, skeleton_->stride,
                  skeleton_->matrixAt);
#ifdef UHT_DEV_INPUT
        // Joints have numbers, not names: where each numbered one is tells the profile's.
        for (int number = 0; number < 256; ++number) {
            const auto index = skeleton::IndexOf(*skeleton_, number);
            double p[3];
            if (index && skeleton::WorldPosition(*skeleton_, *index, p))
                log::Line("first person: joint number %d (index %u) at (%.1f %.1f %.1f)", number, *index, p[0], p[1], p[2]);
        }
#endif
    } else if (!saidNoSkeleton_) {
        saidNoSkeleton_ = true;
        log::Line("first person: the followed %s holds no skeleton of the shape looked for, so the view stays the game's", name);
    }
    return skeleton_ ? &*skeleton_ : nullptr;
}

// The eye in the shared frame for the camera, looking `game`; false while the
// camera follows no model with the joint.
bool FirstPerson::Eye(std::uintptr_t camera, const Rot& game, Vec3& eye) {
    const skeleton::Skeleton* sk = SkeletonOf(camera);
    if (!sk) return false;
    const auto index = skeleton::IndexOf(*sk, section_.bone);
    if (!index) {
        if (!saidNoJoint_) {
            saidNoJoint_ = true;
            log::Line("first person: the followed model has no joint number %d, so the view stays the game's", section_.bone);
        }
        return false;
    }
    double w[3];
    if (!skeleton::WorldPosition(*sk, *index, w)) return false;
    eye = fps::EyeAt(V3{w[0], w[1], w[2]}, game.yaw, section_.eyeOffsetM);
    eyeMatrix_ = skeleton::Joint(*sk, *index) + sk->matrixAt;
    eyeModel_ = sk->model;
    eyeJoints_ = sk->joints;
    if (!saidPlaces_) {
        saidPlaces_ = true;
        log::Line("first person: joint number %d is joint %u, at %.1f %.1f %.1f cm in the world", section_.bone, *index, w[0], w[1], w[2]);
    }
    return true;
}

// The profile's joints, and every joint under them, shrunk to nothing about
// the joint hidden while `hidden`. The shrink goes on their world matrices,
// which the game poses afresh each frame from the joints' own state and draws
// from after the camera update, as [head]'s turn does, so nothing the game
// keeps from frame to frame is written. What was shrunk last frame and not
// posed again by the game since (a paused game poses nothing) is put back
// first, so a shrink never lands on a shrink.
void FirstPerson::HideHead(bool hidden) {
    for (const auto& w : written_) {
        std::array<float, 16> now{};
        if (mem::ReadMatrix(w.at, now) && now == w.after) mem::WriteMatrix(w.at, w.before);
    }
    written_.clear();
    std::uintptr_t vt = 0;
    const bool live = skeleton_ && mem::ReadPtr(skeleton_->joints, vt) && jointVtables_.count(vt);
    if (hidden && live && hideOf_ != skeleton_->joints && mem::NowMs() - hideTriedMs_ >= kLookAgainMs) {
        hideTriedMs_ = mem::NowMs();
        shrunk_.clear();
        const auto parents = skeleton::Parents(*skeleton_);
        if (parents && parents->size() == skeleton_->count) {
            hideOf_ = skeleton_->joints;
            std::vector<char> taken(skeleton_->count, 0);
            for (int number : section_.hide) {
                const auto index = skeleton::IndexOf(*skeleton_, number);
                if (!index) continue;
                const std::vector<char> under = head_turn::Under(*parents, *index);
                for (std::uint32_t i = 0; i < skeleton_->count; ++i)
                    if (under[i] && !taken[i]) {
                        taken[i] = 1;
                        shrunk_.push_back({i, *index});
                    }
            }
            if (shrunk_.empty())
                log::Line("first person: the followed model has none of the joint numbers [first_person] hide names, so the head is not hidden "
                          "from the eye");
        } else if (!saidNoParents_) {
            saidNoParents_ = true;
            log::Line("first person: no byte of the followed model's joints reads as their parents, so the head is not hidden from the eye");
        }
    }
    if (hidden && live && hideOf_ == skeleton_->joints && !shrunk_.empty()) {
        std::size_t done = 0;
        for (const Shrunk& j : shrunk_) {
            const std::uintptr_t at = skeleton::Joint(*skeleton_, j.joint) + skeleton_->matrixAt;
            V3 about;
            std::array<float, 16> before{};
            if (!mem::ReadV3(skeleton::Joint(*skeleton_, j.about) + skeleton_->matrixAt + skeleton::kTranslationAt, about) ||
                !mem::ReadMatrix(at, before))
                continue;
            std::array<float, 16> after = before;
            for (int k = 0; k < 12; ++k) after[k] = static_cast<float>(after[k] * kShrunk);
            after[12] = static_cast<float>(about.x + (before[12] - about.x) * kShrunk);
            after[13] = static_cast<float>(about.y + (before[13] - about.y) * kShrunk);
            after[14] = static_cast<float>(about.z + (before[14] - about.z) * kShrunk);
            if (mem::WriteMatrix(at, after)) {
                written_.push_back({at, before, after});
                ++done;
            }
        }
        if (done) {
            if (!headHidden_) log::Line("first person: the head is hidden, %zu of its %zu joints shrunk in their world matrices", done, shrunk_.size());
            headHidden_ = true;
            return;
        }
    }
    if (headHidden_) log::Line("first person: the head is shown again, its joints left to the game's own pose");
    headHidden_ = false;
}

uht::view::DrawnFov FirstPerson::Frame(std::uintptr_t camera, bool held, Vec3& location, Rot& rotation, double& fovY) {
    using View = uht::flight::Flight::View;
    View view = View::Held;
    Vec3 eye{};
    // [first_person.controls]: the eye looks along the angles the mouse turns, while the camera uses them.
    Rot eyeRotation = rotation;
#ifndef _WIN64
    if (section_.controls) fps::View(camera, eyeRotation);
#endif
    if (!held) {
        if (!on_.load()) view = View::SwitchedOff;
        else if (Eye(camera, eyeRotation, eye)) view = View::Drawn;
    }
    const double eyeFov = section_.fov > 0 ? section_.fov : fovY;
    const auto was = flight_.Going();
    uht::flight::Flown flown;
    const bool flying = flight_.Step(mem::NowMs(), view, {location, rotation, fovY}, {eye, eyeRotation, eyeFov}, flown);
    if (flight_.Going() != was && flight_.Going() != uht::flight::Flight::Way::None)
        log::Line(flight_.Going() == uht::flight::Flight::Way::In ? "first person: the camera flies in to the eye"
                                                                  : "first person: the camera flies out to the game's");
    const bool drawn = !flying && view == View::Drawn;
    if (flying) {
        location = flown.location;
        rotation = flown.rotation;
        fovY = flown.fov;
    } else if (drawn) {
        location = eye;
        rotation = eyeRotation;
        fovY = eyeFov;
    }
    HideHead(drawn || (flying && flight_.At() >= kHeadGoesAt));
    if (drawn != fromEye_ && !flying) {
        fromEye_ = drawn;
        log::Line(drawn ? "first person: the view is from the player's eyes" : "first person: the game's own view");
    }
    // A first person that keeps the game's FOV flies at it too, so both are the game camera's.
    if (section_.fov > 0 && flying) return uht::view::DrawnFov::Flown(fovY, flight_.Share());
    if (section_.fov > 0 && drawn) return uht::view::DrawnFov::FirstPerson(fovY);
    return fovY;
}

void FirstPerson::Publish(std::uintptr_t camera, bool posed) const {
#ifdef _WIN64
    (void)camera;
    (void)posed;
#else
    const bool fromEye = posed && fromEye_ && !Flying();
    fps::Publish({fromEye ? camera : 0, eyeModel_, eyeJoints_, eyeMatrix_, section_.eyeOffsetM});
#endif
}

void FirstPerson::Toggle() {
    bool was = on_.load();
    while (!on_.compare_exchange_weak(was, !was)) {
    }
}

}  // namespace uht::mtf::view
