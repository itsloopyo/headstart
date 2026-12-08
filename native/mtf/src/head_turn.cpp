// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "head_turn.h"

#include <set>
#include <stdexcept>
#include <utility>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/memory/safe_memory.h>

#include <cameraunlock/camera/head_bones.h>
#include "head_turn_math.h"
#include "mem.h"
#include "props.h"

namespace uht::mtf::view {

namespace head_bones = ::cameraunlock::camera::head_bones;
namespace {

namespace log = ::cameraunlock::logging;

const char* NameOr(const dti::Class* cls, const char* otherwise) { return cls ? cls->name.c_str() : otherwise; }

}  // namespace

HeadTurn::HeadTurn(const image::Image& img, const dti::Registry& reg, const profile::Head& section, state::Singletons& singletons,
                   FirstPerson& firstPerson)
    : reg_(&reg), singletons_(&singletons), firstPerson_(&firstPerson), section_(section) {
    const dti::Class* coord = reg.Named("uCoord");
    const auto quat = coord ? props::Find(img, reg, *coord, "mQuat") : std::nullopt;
    if (!quat) throw std::runtime_error("[head] needs uCoord.mQuat, the model's facing");
    quatAt_ = quat->offset;
    log::Line("view: [head] turns joint numbers %d (neck, %.0f%%) and %d (head) of the followed player; uCoord.mQuat at +0x%X", section.neck,
              head_bones::kNeckShare * 100, section.head, quat->offset);
    if (section.models.empty()) return;
    const dti::Class* models = reg.Named(section.models);
    const dti::Class* model = reg.Named("uModel");
    if (!models) throw std::runtime_error("[head] models: the game has no class " + section.models);
    if (!model || !reg.DerivesFrom(models->dti, model->dti) || !singletons.IsUnit(*models))
        throw std::runtime_error("[head] models: " + models->name + " is not a unit with a model");
    // Offset 0 is what a field read through an accessor registers.
    const auto parent = props::Find(img, reg, *coord, "mpParent", props::Moved::Read);
    if (!parent || !parent->offset) throw std::runtime_error("[head] models needs uCoord.mpParent held in the object");
    models_ = models;
    parentAt_ = parent->offset;
    log::Line("view: [head] turns the same joint numbers of the %s attached to the player (uCoord.mpParent at +0x%X)", models->name.c_str(),
              parent->offset);
}

// The model's facing as a yaw in the shared frame, from uCoord.mQuat.
bool HeadTurn::FacingYaw(std::uintptr_t model, double& yaw) const {
    std::array<float, 4> q{};
    if (!cameraunlock::memory::SafeCopy(q.data(), model + quatAt_, sizeof q)) return false;
    const std::optional<double> facing = head_turn::FacingYaw(q);
    if (!facing) return false;
    yaw = *facing;
    return true;
}

// The joints of `sk` under its joint `neck` turned by `neckTurn` about the
// neck's pivot, then those under its joint `headJoint` by `headTurn` about the
// head's, each matrix written recorded in `written_`. A joint under the head
// is carried by the neck too, whether or not the skeleton holds a neck above
// it: an attached model may hold the head's joints alone. `given` null: the
// pivots are this skeleton's own neck joint and its head joint after the
// neck's turn, handed back in `used`. How many matrices were written; 0, with
// nothing written, when one could not be read.
std::size_t HeadTurn::TurnJoints(const skeleton::Skeleton& sk, const std::vector<int>& parent, std::optional<std::uint32_t> neck,
                                 std::uint32_t headJoint, const cu::FQuat4d& neckTurn, const cu::FQuat4d& headTurn, const Pivots* given,
                                 Pivots& used) {
    const std::uint32_t n = sk.count;
    const std::vector<char> underHead = head_turn::Under(parent, headJoint);
    std::vector<char> underNeck = neck ? head_turn::Under(parent, *neck) : std::vector<char>(n, 0);
    for (std::uint32_t i = 0; i < n; ++i) underNeck[i] = underNeck[i] || underHead[i];
    std::vector<std::array<float, 16>>& m = matrices_;
    std::vector<std::array<float, 16>>& before = before_;
    m.resize(n);
    for (std::uint32_t i = 0; i < n; ++i)
        if (underNeck[i] && !mem::ReadMatrix(skeleton::Joint(sk, i) + sk.matrixAt, m[i])) return 0;
    before.assign(m.begin(), m.end());
    if (given) used = *given;
    else used.neck = V3{m[*neck][12], m[*neck][13], m[*neck][14]};
    for (std::uint32_t i = 0; i < n; ++i)
        if (underNeck[i]) head_turn::TurnMatrix(m[i], neckTurn, used.neck);
    if (!given) used.head = V3{m[headJoint][12], m[headJoint][13], m[headJoint][14]};
    for (std::uint32_t i = 0; i < n; ++i)
        if (underHead[i]) head_turn::TurnMatrix(m[i], headTurn, used.head);
    std::size_t written = 0;
    for (std::uint32_t i = 0; i < n; ++i) {
        if (!underNeck[i]) continue;
        const std::uintptr_t at = skeleton::Joint(sk, i) + sk.matrixAt;
        if (mem::WriteMatrix(at, m[i])) {
            written_.push_back({at, before[i], m[i]});
            ++written;
        }
    }
    return written;
}

// The live models of the profile's [head] models class attached to `body`
// turned as the body's neck and head were, about the body's pivots: Resident
// Evil 6's face is a model of its own (uPl00HeadLeonAsia), holding the body as
// its uCoord.mpParent and joints numbered as the body's neck and head of its
// own, with the face's under them (BH6.exe, seen 2026-11-08).
void HeadTurn::TurnAttached(std::uintptr_t body, const cu::FQuat4d& neckTurn, const cu::FQuat4d& headTurn, const Pivots& pivots) {
    const std::set<std::uintptr_t>& jointVtables = firstPerson_->JointVtables();
    std::unordered_map<std::uintptr_t, Attached> seen;
    for (const std::uintptr_t model : singletons_->LiveUnits(*models_)) {
        std::uintptr_t parent = 0;
        if (!mem::ReadPtr(model + parentAt_, parent) || parent != body) continue;
        Attached a;
        if (const auto it = attached_.find(model); it != attached_.end()) a = std::move(it->second);
        std::uintptr_t vt = 0;
        if (!a.looked || (a.skeleton && (!mem::ReadPtr(a.skeleton->joints, vt) || !jointVtables.count(vt)))) {
            a.looked = true;
            a.saidOff = false;
            a.skeleton = skeleton::Find(model, jointVtables);
            a.parents.reset();
        }
        if (a.skeleton && !a.parents) {
            a.parents = skeleton::Parents(*a.skeleton);
            if (a.parents && a.parents->size() != a.skeleton->count) a.parents.reset();
        }
        const auto neck = a.skeleton ? skeleton::IndexOf(*a.skeleton, section_.neck) : std::nullopt;
        const auto headJoint = a.skeleton ? skeleton::IndexOf(*a.skeleton, section_.head) : std::nullopt;
        if (!a.skeleton || !a.parents || !headJoint) {
            if (!a.saidOff) {
                a.saidOff = true;
                log::Line("head: the %s attached to the player %s, so it does not turn", NameOr(reg_->OfObject(model), "model"),
                          !a.skeleton  ? "holds no skeleton of its own"
                          : !a.parents ? "has no byte in its joints that reads as their parents"
                                       : "has no joint with the head's number");
            }
        } else {
            Pivots used;
            const std::size_t turned = TurnJoints(*a.skeleton, *a.parents, neck, *headJoint, neckTurn, headTurn, &pivots, used);
            if (turned && !a.saidOn) {
                a.saidOn = true;
                log::Line("head: turning %zu joints of the %s attached to the player with its neck and head", turned,
                          NameOr(reg_->OfObject(model), "model"));
            }
        }
        seen.emplace(model, std::move(a));
    }
    attached_ = std::move(seen);
}

void HeadTurn::Turn(std::uintptr_t camera, bool posed, const uht::view::PoseApplier& applier) {
    // A frame that turns no attached model forgets them: one freed meanwhile
    // can come back at the same address holding other joints.
    struct ForgetAttached {
        std::unordered_map<std::uintptr_t, Attached>& attached;
        bool kept = false;
        ~ForgetAttached() {
            if (!kept) attached.clear();
        }
    } forget{attached_};
    for (const auto& w : written_) {
        std::array<float, 16> now{};
        if (mem::ReadMatrix(w.at, now) && now == w.after) mem::WriteMatrix(w.at, w.before);
    }
    written_.clear();
    // From the eye the head is hidden; on the way there it is the camera's.
    if (!camera || !posed || firstPerson_->FromEye() || firstPerson_->Flying()) return;
    pose::HeadPose pose;
    if (!applier.Last(pose) || (pose.yaw == 0 && pose.pitch == 0 && pose.roll == 0)) return;
    const skeleton::Skeleton* sk = firstPerson_->SkeletonOf(camera);
    if (!sk) return;
    if (!parents_ || parentsModel_ != sk->model || parentsOf_ != sk->joints || parentsCount_ != sk->count) {
        parentsModel_ = sk->model;
        parentsOf_ = sk->joints;
        parentsCount_ = sk->count;
        parents_ = skeleton::Parents(*sk);
        if (parents_ && parents_->size() != sk->count) parents_.reset();
        if (!parents_ && !saidNoParents_) {
            saidNoParents_ = true;
            log::Line("head: no byte of the joints reads as their parents, so the head does not turn");
        }
    }
    if (!parents_) return;
    const auto neck = skeleton::IndexOf(*sk, section_.neck), headJoint = skeleton::IndexOf(*sk, section_.head);
    if (!neck || !headJoint) {
        if (!saidNoJoints_) {
            saidNoJoints_ = true;
            log::Line("head: the followed model has no joint number %d or %d, so the head does not turn", section_.neck, section_.head);
        }
        return;
    }
    double facing = 0;
    if (!FacingYaw(sk->model, facing)) return;
    const cu::FQuat4d turn = head_bones::WorldTurn(facing, pose.yaw, pose.pitch, pose.roll, 1.0);
    const cu::FQuat4d neckTurn = cu::QuatScaleTurn(turn, head_bones::kNeckShare);
    const cu::FQuat4d headTurn = cu::QuatNormalized(cu::QuatMul(turn, cu::QuatInv(neckTurn)));
    if (!head_turn::Under(*parents_, *neck)[*headJoint]) {
        if (!saidNoJoints_) {
            saidNoJoints_ = true;
            log::Line("head: joint number %d is not under joint number %d, so the head does not turn", section_.head, section_.neck);
        }
        return;
    }
    Pivots pivots;
    const std::size_t turned = TurnJoints(*sk, *parents_, *neck, *headJoint, neckTurn, headTurn, nullptr, pivots);
    if (!turned) return;
    if (!said_) {
        said_ = true;
        log::Line("head: turning %zu of the followed player's joints, from joints %u (neck) and %u (head), facing %.1f, for head yaw %.1f "
                  "pitch %.1f roll %.1f",
                  turned, *neck, *headJoint, facing, pose.yaw, pose.pitch, pose.roll);
    }
    if (models_) {
        TurnAttached(sk->model, neckTurn, headTurn, pivots);
        forget.kept = true;
    }
}

}  // namespace uht::mtf::view
