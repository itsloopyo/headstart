// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "head.h"

#include <Windows.h>

#include <algorithm>
#include <functional>
#include <stdexcept>
#include <string>

#include <cameraunlock/camera/head_bones.h>
#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/re_engine/app_entries.h>

#include "rt/rt.h"

namespace uht::re::head {

namespace head_bones = ::cameraunlock::camera::head_bones;
namespace {

namespace log = cameraunlock::logging;

Turner* g_turner = nullptr;

// How deep under the player root a copy is looked for.
constexpr int kCopyDepth = 4;

using rt::Narrow;
using rt::Wide;

}  // namespace

Turner::Turner(Player& player, const profile::Head& head, const view::PoseApplier& applier)
    : profile_(head), player_(&player), applier_(&applier) {
    getJoints_ = reinterpret_cast<Getter>(rt::MethodCode("via.Transform", "get_Joints", 0));
    child_ = reinterpret_cast<Getter>(rt::MethodCode("via.Transform", "get_Child", 0));
    next_ = reinterpret_cast<Getter>(rt::MethodCode("via.Transform", "get_Next", 0));
    gameObject_ = reinterpret_cast<Getter>(rt::MethodCode("via.Component", "get_GameObject", 0));
    objectName_ = reinterpret_cast<Getter>(rt::MethodCode("via.GameObject", "get_Name", 0, "System.String"));
    draw_ = reinterpret_cast<BoolGetter>(rt::MethodCode("via.GameObject", "get_Draw", 0, "System.Boolean"));
    transformRotation_ = reinterpret_cast<QuatGetter>(rt::MethodCode("via.Transform", "get_Rotation", 0, "via.Quaternion"));
    jointName_ = reinterpret_cast<Getter>(rt::MethodCode("via.Joint", "get_Name", 0, "System.String"));
    jointParent_ = reinterpret_cast<Getter>(rt::MethodCode("via.Joint", "get_Parent", 0));
    jointRotation_ = reinterpret_cast<QuatGetter>(rt::MethodCode("via.Joint", "get_Rotation", 0, "via.Quaternion"));
    jointLocalRotation_ = reinterpret_cast<QuatGetter>(rt::MethodCode("via.Joint", "get_LocalRotation", 0, "via.Quaternion"));
    const rt::Tdb& tdb = rt::Tdb::Get();
    setJointLocalRotation_ = reinterpret_cast<QuatSetter>(rt::MethodCodeTaking("head", "via.Joint", "set_LocalRotation", "via.Quaternion"));
    tdb.RequireFloats(*tdb.FindType("via.Quaternion"), {"x", "y", "z", "w"}, sizeof(EngineQuat));
    transformType_ = tdb.FindType("via.Transform");
    jointType_ = tdb.FindType("via.Joint");
    if (!profile_.copiesComponent.empty()) {
        gameObjectType_ = tdb.FindType("via.GameObject");
        meshType_ = tdb.FindType("via.render.Mesh");
        if (!meshType_) throw std::runtime_error("head: the type database has no via.render.Mesh");
        getComponent_ = reinterpret_cast<Find>(rt::MethodCodeTaking("head", "via.GameObject", "getComponent", "System.Type"));
        copiesType_ = &rt::TypeNamed("head", profile_.copiesComponent);
        for (const std::vector<std::string>& fields : profile_.copiesFields) copyChains_.emplace_back(*copiesType_, fields, "head", player.Scene());
    }
    std::vector<rt::StageHook> hooks{{profile_.after, nullptr, &AfterAnimation}};
    if (!profile_.shadowChild.empty()) hooks.push_back({profile_.shadowAfter, nullptr, &AfterShadow});
    hooks.push_back({"EndRendering", nullptr, &AfterRendering});
    g_turner = this;
    rt::AppEntries::Get().Hook(hooks);
    log::Line("head: %s's %s and %s turn with the tracked head after %s%s%s, %.0f%% of the turn in the neck",
              rt::Tdb::Get().FullName(player_->Type()).c_str(), profile_.neck.c_str(), profile_.head.c_str(), profile_.after.c_str(),
              profile_.shadowChild.empty() ? "" : ", and its first person body's after ",
              profile_.shadowChild.empty() ? "" : profile_.shadowAfter.c_str(), head_bones::kNeckShare * 100);
}

void Turner::AfterAnimation() {
    // EndRendering did not come since the last turn.
    g_turner->Restore();
    g_turner->Turn(Seen::Player);
}

void Turner::AfterShadow() { g_turner->Turn(Seen::Shadow); }

void Turner::AfterRendering() { g_turner->Restore(); }

bool Turner::Joints(void* ctx, void* transform, Skeleton& out) const {
    out = {};
    out.transform = transform;
    const rt::Scene& scene = player_->Scene();
    const std::wstring neck = Wide(profile_.neck), head = Wide(profile_.head);
    for (void* joint : scene.Elements(ctx, getJoints_(ctx, transform))) {
        if (!joint) continue;
        const std::wstring name = scene.Text(jointName_(ctx, joint));
        if (name == neck) out.neck = joint;
        if (name == head) out.head = joint;
    }
    if (out.neck && out.head) {
        out.neckParent = jointParent_(ctx, out.neck);
        out.headParent = jointParent_(ctx, out.head);
        if (out.neckParent && out.headParent) return true;
    }
    // FindSkeleton reads a neck as a whole skeleton, so a part of one is not kept.
    out = {};
    out.transform = transform;
    return false;
}

void* Turner::ShadowChild(void* ctx, void* root) const {
    void* at = root;
    std::string parent = "the player";
    std::size_t from = 0;
    while (true) {
        const std::size_t cut = profile_.shadowChild.find('/', from);
        const std::string step = profile_.shadowChild.substr(from, cut == std::string::npos ? std::string::npos : cut - from);
        const std::wstring wanted = Wide(step);
        void* found = nullptr;
        for (void* child = child_(ctx, at); child && !found; child = next_(ctx, child)) {
            void* object = gameObject_(ctx, child);
            if (object && player_->Scene().Text(objectName_(ctx, object)) == wanted) found = child;
        }
        if (!found) {
            log::Line("head: %s has no child named %s, so %s is not found", parent.c_str(), step.c_str(), profile_.shadowChild.c_str());
            return nullptr;
        }
        if (cut == std::string::npos) return found;
        at = found;
        parent = step;
        from = cut + 1;
    }
}

void* Turner::CopyField(void* ctx, std::size_t i) {
    void* object = player_->Object(ctx);
    if (!object) return nullptr;
    void* component = getComponent_(ctx, object, player_->Scene().RuntimeType(ctx, *copiesType_));
    if (!component) {
        if (!saidNoCopiesComponent_)
            log::Line("head: the player's GameObject has no %s, so the meshes it holds are not turned",
                      rt::Tdb::Get().FullName(*copiesType_).c_str());
        saidNoCopiesComponent_ = true;
        return nullptr;
    }
    FieldChain& chain = copyChains_[i];
    chain.Prepare(ctx);
    void* held = nullptr;
    const rt::Type* stray = nullptr;
    int strayStep = -1;
    if (!chain.Follow(ctx, component, held, stray, strayStep)) held = nullptr;
    void* transform = nullptr;
    if (rt::Scene::Is(held, meshType_) || rt::Scene::Is(held, gameObjectType_)) transform = player_->Scene().TransformOf(ctx, held);
    if (!transform && copyLogsLeft_ > 0) {
        --copyLogsLeft_;
        if (stray)
            log::Line("head: %s is a %s, which has no %s, so it holds no mesh to turn", chain.At(strayStep).c_str(),
                      rt::Tdb::Get().FullName(*stray).c_str(), chain.Name(strayStep).c_str());
        else
            log::Line("head: %s holds %s, so there is no mesh to turn", chain.Path().c_str(),
                      held ? "neither a via.render.Mesh nor a GameObject" : "nothing");
    }
    return transform;
}

void Turner::FindCopies(void* ctx, void* root) {
    std::vector<void*> transforms;
    if (profile_.copiesUnderRoot) {
        const std::function<void(void*, int)> walk = [&](void* t, int depth) {
            for (void* c = child_(ctx, t); c; c = next_(ctx, c)) {
                if (c == shadow_.transform) continue;
                transforms.push_back(c);
                if (depth + 1 < kCopyDepth) walk(c, depth + 1);
            }
        };
        walk(root, 0);
    }
    for (std::size_t i = 0; i < copyChains_.size(); ++i)
        if (void* t = CopyField(ctx, i)) transforms.push_back(t);
    // Read afresh on each search: a mesh swapped on the same transform brings
    // joints of its own.
    std::vector<Skeleton> found;
    for (void* t : transforms) {
        if (t == root || std::any_of(found.begin(), found.end(), [t](const Skeleton& k) { return k.transform == t; })) continue;
        Skeleton k;
        if (Joints(ctx, t, k)) found.push_back(k);
    }
    const bool changed = found.size() != copies_.size() ||
                         !std::equal(found.begin(), found.end(), copies_.begin(), [](const Skeleton& a, const Skeleton& b) { return a.transform == b.transform; });
    copies_ = std::move(found);
    if (!changed) return;
    std::string names;
    for (const Skeleton& k : copies_) {
        void* object = gameObject_(ctx, k.transform);
        names += (names.empty() ? "" : ", ") + (object ? Narrow(player_->Scene().Text(objectName_(ctx, object))) : std::string("?"));
    }
    log::Line("head: %zu meshes keep a copy of the player's %s and %s and turn with them%s%s", copies_.size(), profile_.neck.c_str(),
              profile_.head.c_str(), names.empty() ? "" : ": ", names.c_str());
}

bool Turner::Live(const Skeleton& k) const {
    return rt::Scene::Is(k.transform, transformType_) && rt::Scene::Is(k.neck, jointType_) && rt::Scene::Is(k.head, jointType_) &&
           rt::Scene::Is(k.neckParent, jointType_) && rt::Scene::Is(k.headParent, jointType_);
}

bool Turner::FindSkeleton(void* ctx, Seen& seen, Skeleton*& skeleton) {
    void* root = player_->Root(ctx);
    if (!root) return false;
    // A skeleton rebuilt on the same root leaves the joints kept here freed.
    if (own_.transform != root || (own_.neck && !Live(own_)) || (shadow_.neck && !Live(shadow_))) {
        shadow_ = {};
        copies_.clear();
        framesToSearch_ = 0;
        if (!Joints(ctx, root, own_) && !saidNoJoints_[0]) {
            saidNoJoints_[0] = true;
            log::Line("head: the player's skeleton has no %s and %s under parents; its head is not turned", profile_.neck.c_str(),
                      profile_.head.c_str());
        }
        own_.transform = root;
        if (!profile_.shadowChild.empty()) {
            void* shadow = ShadowChild(ctx, root);
            if (shadow && !Joints(ctx, shadow, shadow_) && !saidNoJoints_[1]) {
                saidNoJoints_[1] = true;
                log::Line("head: %s has no %s and %s under parents; its head is not turned", profile_.shadowChild.c_str(),
                          profile_.neck.c_str(), profile_.head.c_str());
            }
        }
    }
    seen = Seen::Player;
    skeleton = &own_;
    if (shadow_.neck) {
        void* object = gameObject_(ctx, shadow_.transform);
        if (object && draw_(ctx, object)) seen = Seen::Shadow, skeleton = &shadow_;
    }
    return skeleton->neck != nullptr;
}

void Turner::Plan(void* ctx, const Skeleton& s, const pose::HeadPose& pose, Planned& out) const {
    EngineQuat body{}, neckParent{}, neckLocal{}, headParent{}, headLocal{};
    transformRotation_(&body, ctx, s.transform);
    jointRotation_(&neckParent, ctx, s.neckParent);
    jointLocalRotation_(&neckLocal, ctx, s.neck);
    jointRotation_(&headParent, ctx, s.headParent);
    jointLocalRotation_(&headLocal, ctx, s.head);
    out.facing = FacingYaw(FromEngine(body));
    const Quat turn = EngineTurn(head_bones::WorldTurn(out.facing, pose.yaw, pose.pitch, pose.roll, 1.0));
    out.was = {s.neck, s.head, FromEngine(neckLocal), FromEngine(headLocal)};
    TurnNeckAndHead({FromEngine(neckParent), out.was.neckLocal, FromEngine(headParent), out.was.headLocal}, turn, head_bones::kNeckShare,
                    out.neck, out.head);
}

void Turner::Turn(Seen stage) {
    pose::HeadPose pose;
    if (!applier_->Last(pose) || !turned_.empty()) return;
    if (pose.yaw == 0 && pose.pitch == 0 && pose.roll == 0) return;
    void* ctx = rt::Tdb::Get().ThreadContext();
    Seen seen = Seen::Player;
    Skeleton* s = nullptr;
    if (!FindSkeleton(ctx, seen, s) || seen != stage) return;

    // The first person body draws in place of the player's meshes, so their
    // copies are turned only with the player's own skeleton.
    planned_.assign(1, Planned{});
    if (seen == Seen::Player && (profile_.copiesUnderRoot || !copyChains_.empty())) {
        if (--framesToSearch_ <= 0) {
            framesToSearch_ = rt::kSearchEveryFrames;
            FindCopies(ctx, own_.transform);
        }
        // A mesh freed under us, or its memory handed to something else, no
        // longer reads as a transform with joints.
        std::erase_if(copies_, [this](const Skeleton& k) { return !Live(k); });
    }
    // Every skeleton is read before any is written: a copy that reads its
    // joints from the player's when asked would otherwise be turned twice.
    Plan(ctx, *s, pose, planned_[0]);
    if (seen == Seen::Player)
        for (const Skeleton& k : copies_) Plan(ctx, k, pose, planned_.emplace_back());
    for (const Planned& p : planned_) {
        turned_.push_back(p.was);
        const EngineQuat n = ToEngine(p.neck), h = ToEngine(p.head);
        setJointLocalRotation_(ctx, p.was.neck, &n);
        setJointLocalRotation_(ctx, p.was.head, &h);
    }

    if (!loggedAny_ || seen != loggedSeen_) {
        loggedAny_ = true;
        loggedSeen_ = seen;
        log::Line("head: turning the %s and %zu copies of it, facing %.1f, for head yaw %.1f pitch %.1f roll %.1f",
                  seen == Seen::Shadow ? "first person body's head" : "player's own head", planned_.size() - 1, planned_[0].facing, pose.yaw,
                  pose.pitch, pose.roll);
    }
}

void Turner::Restore() {
    if (turned_.empty()) return;
    void* ctx = rt::Tdb::Get().ThreadContext();
    for (const Turned& t : turned_) {
        const EngineQuat n = ToEngine(t.neckLocal), h = ToEngine(t.headLocal);
        setJointLocalRotation_(ctx, t.neck, &n);
        setJointLocalRotation_(ctx, t.head, &h);
    }
    turned_.clear();
}

}  // namespace uht::re::head
