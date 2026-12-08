// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "ue3_carry.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include <cameraunlock/camera/viewmodel_fov.h>

namespace uht::ue3carry {

namespace head_bones = ::cameraunlock::camera::head_bones;
namespace viewmodel = ::cameraunlock::camera::viewmodel;
namespace {

bool Same(const cu::FVector& a, const cu::FVector& b) { return a.X == b.X && a.Y == b.Y && a.Z == b.Z; }

double Distance(const cu::FVector& a, const cu::FVector& b) { return std::hypot(a.X - b.X, a.Y - b.Y, a.Z - b.Z); }

template <class T>
void Put(std::uint8_t* params, std::int32_t at, const T& v) {
    std::memcpy(params + at, &v, sizeof(T));
}

// A struct property of the named struct (Vector, Rotator, Matrix).
bool StructIs(const ue3::Reflection& refl, const std::optional<ue3::Property>& p, const char* name) {
    return p && p->type == "StructProperty" && refl.Name(refl.Extra(*p)) == name;
}

constexpr std::int32_t kIndexNone = -1;
constexpr std::int32_t kNotAsked = 0x7fffffff;
// GetBoneQuaternion's and GetBoneLocation's Space, an int the natives take
// rather than an enum: 0 the world, 1 the mesh's own.
constexpr std::uint8_t kWorldSpace = 0, kComponentSpace = 1;
// A control whose bone misses its turn this many frames running is left.
constexpr int kMissesToRefuse = 3;
// A class has no more classes above it than this.
constexpr int kMaxSuper = 64;

bool SameQuat(const cu::FQuat4d& a, const cu::FQuat4d& b) { return a.X == b.X && a.Y == b.Y && a.Z == b.Z && a.W == b.W; }

}  // namespace

std::uintptr_t BonesFrom(const ue3::Reflection& refl, std::uintptr_t mesh) {
    const auto parent = refl.FindProperty(refl.Class(mesh), "ParentAnimComponent");
    if (!parent || parent->type != "ObjectProperty") return 0;
    return refl.Mem().Ptr(mesh + static_cast<std::uintptr_t>(parent->offset));
}

std::optional<Hanger> HangerOf(const ue3::Reflection& refl, std::uintptr_t component, std::string& why) {
    const cameraunlock::memory::Memory& m = refl.Mem();
    const auto owner = refl.FindProperty(refl.Class(component), "Owner");
    if (!owner || owner->type != "ObjectProperty") {
        why = refl.Name(component) + " has no Owner";
        return std::nullopt;
    }
    const std::uintptr_t actor = m.Ptr(component + static_cast<std::uintptr_t>(owner->offset));
    if (!actor) {
        why = refl.Name(component) + " has no owner actor";
        return std::nullopt;
    }
    const auto components = refl.FindProperty(refl.Class(actor), "Components");
    if (!components || components->type != "ArrayProperty") {
        why = refl.Name(actor) + " has no Components array";
        return std::nullopt;
    }
    const std::uintptr_t list = m.Ptr(actor + static_cast<std::uintptr_t>(components->offset));
    const std::int32_t count = m.Or0<std::int32_t>(actor + static_cast<std::uintptr_t>(components->offset) + sizeof(std::uintptr_t));
    if (count < 0 || count > 1024) {
        why = refl.Name(actor) + " has " + std::to_string(count) + " components";
        return std::nullopt;
    }
    for (std::int32_t i = 0; list && i < count; ++i) {
        const std::uintptr_t mesh = m.Ptr(list + static_cast<std::uintptr_t>(i) * sizeof(std::uintptr_t));
        if (!mesh || mesh == component || !refl.IsA(mesh, "SkeletalMeshComponent")) continue;
        const auto attachments = refl.FindProperty(refl.Class(mesh), "Attachments");
        if (!attachments || attachments->type != "ArrayProperty") continue;
        const std::uintptr_t inner = refl.Extra(*attachments);
        if (!inner || refl.ClassName(inner) != "StructProperty") continue;
        ue3::Property innerProp;
        innerProp.at = inner;
        const std::uintptr_t element = refl.Extra(innerProp);
        const auto held = refl.FindProperty(element, "Component");
        const auto bone = refl.FindProperty(element, "BoneName");
        const std::int32_t size = refl.Size(inner + refl.Offsets().elementSize);
        if (!held || !bone || bone->type != "NameProperty" || size <= 0) continue;
        const std::uintptr_t data = m.Ptr(mesh + static_cast<std::uintptr_t>(attachments->offset));
        const std::int32_t n = m.Or0<std::int32_t>(mesh + static_cast<std::uintptr_t>(attachments->offset) + sizeof(std::uintptr_t));
        for (std::int32_t k = 0; data && k < n && k < 256; ++k) {
            const std::uintptr_t e = data + static_cast<std::uintptr_t>(k) * static_cast<std::uintptr_t>(size);
            if (m.Ptr(e + static_cast<std::uintptr_t>(held->offset)) != component) continue;
            if (m.Or0<std::int32_t>(e + static_cast<std::uintptr_t>(bone->offset) + 4) != 0) {
                why = refl.Name(component) + " hangs from a numbered bone name of " + refl.Name(mesh);
                return std::nullopt;
            }
            return Hanger{mesh, refl.NameOf(m.Or0<std::int32_t>(e + static_cast<std::uintptr_t>(bone->offset)))};
        }
    }
    why = refl.Name(component) + " hangs from no bone of " + refl.Name(actor) + "'s skeletal meshes";
    return std::nullopt;
}

std::vector<FovPart> FovPartsOf(const ue3::Reflection& refl, const std::vector<std::uintptr_t>& actors) {
    const cameraunlock::memory::Memory& m = refl.Mem();
    std::vector<FovPart> parts;
    const auto add = [&](std::uintptr_t component, std::uintptr_t attachedTo) {
        if (!component || !refl.IsA(component, "MeshComponent")) return;
        for (const FovPart& p : parts)
            if (p.component == component) return;
        const auto fov = refl.FindProperty(refl.Class(component), "FOV");
        const double value = fov && fov->type == "FloatProperty"
                                 ? m.Or0<float>(component + static_cast<std::uintptr_t>(fov->offset))
                                 : 0.0;
        parts.push_back({component, attachedTo, std::isfinite(value) ? value : 0.0});
    };
    for (const std::uintptr_t actor : actors) {
        if (!actor) continue;
        const auto components = refl.FindProperty(refl.Class(actor), "Components");
        if (!components || components->type != "ArrayProperty") continue;
        const std::uintptr_t list = m.Ptr(actor + static_cast<std::uintptr_t>(components->offset));
        const std::int32_t count =
            m.Or0<std::int32_t>(actor + static_cast<std::uintptr_t>(components->offset) + sizeof(std::uintptr_t));
        for (std::int32_t i = 0; list && i < count && i < 1024; ++i)
            add(m.Ptr(list + static_cast<std::uintptr_t>(i) * sizeof(std::uintptr_t)), 0);
    }
    // What hangs from a skeletal mesh, and from what hangs from that.
    for (std::size_t next = 0; next < parts.size() && parts.size() < 256; ++next) {
        const std::uintptr_t mesh = parts[next].component;
        if (!refl.IsA(mesh, "SkeletalMeshComponent")) continue;
        const auto attachments = refl.FindProperty(refl.Class(mesh), "Attachments");
        if (!attachments || attachments->type != "ArrayProperty") continue;
        const std::uintptr_t inner = refl.Extra(*attachments);
        if (!inner || refl.ClassName(inner) != "StructProperty") continue;
        ue3::Property innerProp;
        innerProp.at = inner;
        const auto held = refl.FindProperty(refl.Extra(innerProp), "Component");
        const std::int32_t size = refl.Size(inner + refl.Offsets().elementSize);
        if (!held || size <= 0) continue;
        const std::uintptr_t data = m.Ptr(mesh + static_cast<std::uintptr_t>(attachments->offset));
        const std::int32_t n =
            m.Or0<std::int32_t>(mesh + static_cast<std::uintptr_t>(attachments->offset) + sizeof(std::uintptr_t));
        for (std::int32_t k = 0; data && k < n && k < 256; ++k) {
            const std::uintptr_t c = m.Ptr(data + static_cast<std::uintptr_t>(k) * static_cast<std::uintptr_t>(size) +
                                           static_cast<std::uintptr_t>(held->offset));
            const auto it = std::find_if(parts.begin(), parts.end(), [&](const FovPart& p) { return p.component == c; });
            if (it != parts.end()) {
                if (!it->attachedTo && it->component != mesh) it->attachedTo = mesh;
                continue;
            }
            add(c, mesh);
        }
    }
    return parts;
}

HeadTurner::HeadTurner(const ue3::Reflection& refl, Invoke invoke, std::string bone, double multiplier)
    : refl_(refl), invoke_(std::move(invoke)), bone_(std::move(bone)), multiplier_(multiplier) {}

std::string HeadTurner::LayoutOf(std::uintptr_t cls, Layout& out) {
    if (const auto it = layouts_.find(cls); it != layouts_.end()) {
        out = it->second;
        return {};
    }
    const auto attachments = refl_.FindProperty(cls, "Attachments");
    if (!attachments || attachments->type != "ArrayProperty") return refl_.Name(cls) + " has no Attachments array";
    ue3::Property array = *attachments;
    const std::uintptr_t inner = refl_.Extra(array);
    if (!inner || refl_.ClassName(inner) != "StructProperty") return refl_.Name(cls) + ".Attachments does not hold structs";
    ue3::Property innerProp;
    innerProp.at = inner;
    const std::uintptr_t element = refl_.Extra(innerProp);
    const auto component = refl_.FindProperty(element, "Component");
    const auto name = refl_.FindProperty(element, "BoneName");
    const auto location = refl_.FindProperty(element, "RelativeLocation");
    const auto rotation = refl_.FindProperty(element, "RelativeRotation");
    if (!component || (component->type != "ObjectProperty" && component->type != "ComponentProperty") || !name || name->type != "NameProperty" ||
        !StructIs(refl_, location, "Vector") || !StructIs(refl_, rotation, "Rotator"))
        return refl_.Name(element) + " has no Component (" + (component ? component->type : "none") + "), BoneName (" +
               (name ? name->type : "none") + "), RelativeLocation vector and RelativeRotation rotator";
    std::string why;
    const std::uintptr_t fn = refl_.FindCallable(cls, "GetBoneQuaternion", why);
    if (!fn) return why;
    const auto paramBone = refl_.FindProperty(fn, "BoneName");
    const auto paramReturn = refl_.FindProperty(fn, "ReturnValue");
    if (!paramBone || !StructIs(refl_, paramReturn, "Quat")) return "GetBoneQuaternion takes no BoneName or returns no Quat";
    const std::uintptr_t match = refl_.FindCallable(cls, "MatchRefBone", why);
    if (!match) return why + ", to say whether it has the bone";
    const auto matchBone = refl_.FindProperty(match, "BoneName");
    const auto matchReturn = refl_.FindProperty(match, "ReturnValue");
    if (!matchBone || !matchReturn || matchReturn->type != "IntProperty") return "MatchRefBone takes no BoneName or returns no int";
    Layout l;
    l.attachments = attachments->offset;
    l.elementSize = refl_.Size(inner + refl_.Offsets().elementSize);
    l.component = component->offset;
    l.boneName = name->offset;
    l.location = location->offset;
    l.rotation = rotation->offset;
    l.getBoneQuaternion = fn;
    l.paramBone = paramBone->offset;
    const auto space = refl_.FindProperty(fn, "Space");
    if (!space) return "GetBoneQuaternion takes no Space to ask for the bone in world space";
    l.paramSpace = space->offset;
    l.paramReturn = paramReturn->offset;
    l.paramsSize = refl_.PropertiesSize(fn);
    l.matchRefBone = match;
    l.matchBone = matchBone->offset;
    l.matchReturn = matchReturn->offset;
    l.matchSize = refl_.PropertiesSize(match);
    if (l.elementSize <= 0) return refl_.Name(element) + " has no size";
    if (l.component + static_cast<std::int32_t>(sizeof(std::uintptr_t)) > l.elementSize || l.boneName + 8 > l.elementSize ||
        l.location + 12 > l.elementSize || l.rotation + 12 > l.elementSize)
        return refl_.Name(element) + "'s BoneName, RelativeLocation or RelativeRotation runs past its " +
               std::to_string(l.elementSize) + " bytes";
    if (l.paramBone + 8 > l.paramsSize || l.paramSpace + 1 > l.paramsSize || l.paramReturn + 16 > l.paramsSize ||
        l.matchBone + 8 > l.matchSize || l.matchReturn + 4 > l.matchSize)
        return "GetBoneQuaternion's or MatchRefBone's parameters run past their size";
    layouts_.emplace(cls, l);
    out = l;
    return {};
}

// Asked each frame: the mesh may be given another skeleton, and
// GetBoneQuaternion answers a bone it does not have with no turn at all.
const std::string& HeadTurner::HasBone(Reasons::For whose, std::uintptr_t mesh, const Layout& l) {
    std::vector<std::uint8_t> params(static_cast<std::size_t>(l.matchSize) + 16, 0);
    Put(params.data(), l.matchBone, std::array<std::int32_t, 2>{boneName_, 0});
    // A value no skeleton has, so a call that did not run is told from bone 0.
    Put(params.data(), l.matchReturn, kNotAsked);
    invoke_(mesh, l.matchRefBone, params.data());
    std::int32_t index = kNotAsked;
    std::memcpy(&index, params.data() + l.matchReturn, sizeof(index));
    if (index == kNotAsked)
        return reasons_.Say(whose, __LINE__, 0, [&] { return "MatchRefBone(" + bone_ + ") on " + refl_.Name(mesh) + " did not run"; }, mesh);
    if (index == kIndexNone)
        return reasons_.Say(whose, __LINE__, 0, [&] { return refl_.Name(mesh) + "'s skeleton has no bone " + bone_; }, mesh);
    return Reasons::None();
}

const std::string& HeadTurner::Apply(std::uintptr_t mesh, const std::optional<cu::FQuat4d>& turn, std::uintptr_t only) {
    const Reasons::For whose{mesh, only};
    if (boneName_ < 0) {
        boneName_ = refl_.FindName(bone_);
        if (boneName_ < 0) return reasons_.Say(whose, __LINE__, 0, [&] { return "the build has no name " + bone_; });
    }
    Layout l;
    const std::uintptr_t cls = refl_.Class(mesh);
    if (const std::string& why = reasons_.OfClass(whose, 0, cls, [&] { return LayoutOf(cls, l); }); !why.empty()) return why;
    const cameraunlock::memory::Memory& m = refl_.Mem();
    const std::uintptr_t data = m.Ptr(mesh + l.attachments);
    const std::int32_t count = m.Or0<std::int32_t>(mesh + l.attachments + sizeof(std::uintptr_t));
    if (count > 256)
        return reasons_.Say(whose, __LINE__, count, [&] {
            return refl_.Name(mesh) + " has " + std::to_string(count) + " attachments, more than a mesh carries";
        }, mesh);
    struct On {
        std::uintptr_t element, component;
    };
    std::vector<On> on;
    for (std::int32_t i = 0; data && i < count; ++i) {
        const std::uintptr_t e = data + static_cast<std::uintptr_t>(i) * static_cast<std::uintptr_t>(l.elementSize);
        // The whole FName: its index and a number of 0, so Hero-Head_1 is not Hero-Head.
        if (m.Or0<std::int32_t>(e + l.boneName) == boneName_ && m.Or0<std::int32_t>(e + l.boneName + 4) == 0 &&
            (!only || m.Ptr(e + l.component) == only))
            on.push_back({e, m.Ptr(e + l.component)});
    }
    const auto at = [&](std::uintptr_t e) {
        return std::pair{reinterpret_cast<float*>(e + l.location), reinterpret_cast<std::int32_t*>(e + l.rotation)};
    };
    const auto read = [&](std::uintptr_t e) {
        const auto [loc, rot] = at(e);
        return Hung{{loc[0], loc[1], loc[2]}, {rot[0], rot[1], rot[2]}};
    };
    const auto write = [&](std::uintptr_t e, const Hung& h) {
        const auto [loc, rot] = at(e);
        loc[0] = static_cast<float>(h.location.X);
        loc[1] = static_cast<float>(h.location.Y);
        loc[2] = static_cast<float>(h.location.Z);
        rot[0] = h.rotation[0];
        rot[1] = h.rotation[1];
        rot[2] = h.rotation[2];
    };

    // What the game set, field by field: a field still holding what was
    // written last frame is ours and keeps the game's from before, one the
    // game changed is taken as the game's now.
    std::unordered_map<std::uintptr_t, Kept>& kept = kept_[mesh];
    std::vector<Hung> own(on.size());
    std::vector<bool> ours(on.size());
    for (std::size_t i = 0; i < on.size(); ++i) {
        const Hung now = read(on[i].element);
        own[i] = now;
        const auto k = kept.find(on[i].component);
        if (k == kept.end()) continue;
        const bool location = Same(now.location, k->second.written.location);
        const bool rotation = now.rotation == k->second.written.rotation;
        if (location) own[i].location = k->second.own.location;
        if (rotation) own[i].rotation = k->second.own.rotation;
        ours[i] = location || rotation;
    }
    // With `only`, the other components hung from the bone keep their own
    // records: another light on it is carried by its own call.
    const auto putBack = [&](const std::string& why) -> const std::string& {
        for (std::size_t i = 0; i < on.size(); ++i)
            if (ours[i]) write(on[i].element, own[i]);
        if (only) {
            kept.erase(only);
            if (kept.empty()) kept_.erase(mesh);
        } else {
            kept_.erase(mesh);
        }
        return why;
    };
    // Its attachments are put back first: a mesh given a parent since its
    // last turn (a costume swap) keeps none of the turn.
    if (const std::uintptr_t parent = BonesFrom(refl_, mesh))
        return putBack(reasons_.Say(whose, __LINE__, 0, [&] {
            return refl_.Name(mesh) + " takes its bones from " + refl_.Name(parent) + ", so it is not asked; [head] mesh names that one";
        }, mesh, parent));
    if (on.empty())
        return putBack(reasons_.Say(whose, __LINE__, 0, [&] { return refl_.Name(mesh) + " has nothing attached to " + bone_; }, mesh));
    if (!turn) return putBack(Reasons::None());
    if (const std::string& why = HasBone(whose, mesh, l); !why.empty()) return putBack(why);

    std::vector<std::uint8_t> params(static_cast<std::size_t>(l.paramsSize) + 16, 0);
    Put(params.data(), l.paramBone, std::array<std::int32_t, 2>{boneName_, 0});
    Put(params.data(), l.paramSpace, std::uint8_t{0});  // world space
    // NaN, so a call that did not run is caught by the length check.
    const float unset[4] = {NAN, NAN, NAN, NAN};
    std::memcpy(params.data() + l.paramReturn, unset, sizeof(unset));
    invoke_(mesh, l.getBoneQuaternion, params.data());
    float q[4];
    std::memcpy(q, params.data() + l.paramReturn, sizeof(q));
    const double n = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    if (!(std::abs(n - 1) < 0.01))
        return putBack(reasons_.Say(whose, __LINE__, 0, [&] { return "GetBoneQuaternion(" + bone_ + ") gave no rotation"; }));
    std::unordered_map<std::uintptr_t, Kept> next;
    for (std::size_t i = 0; i < on.size(); ++i) {
        write(on[i].element, Turned(own[i], {q[0], q[1], q[2], q[3]}, *turn));
        // As read back, floats and all, so the next frame knows it for its own.
        next[on[i].component] = {own[i], read(on[i].element)};
    }
    if (only) {
        // Just this component's record: the others' are theirs.
        for (auto& [component, k] : next) kept[component] = k;
    } else {
        kept = std::move(next);
    }
    return Reasons::None();
}

BoneTurner::BoneTurner(const ue3::Reflection& refl, Invoke invoke, std::string bone, double multiplier)
    : refl_(refl), invoke_(std::move(invoke)), bone_(std::move(bone)), multiplier_(multiplier) {}

std::string BoneTurner::MeshLayoutOf(std::uintptr_t cls, MeshLayout& out) {
    if (const auto it = meshes_.find(cls); it != meshes_.end()) {
        out = it->second;
        return {};
    }
    const auto animations = refl_.FindProperty(cls, "Animations");
    if (!animations || animations->type != "ObjectProperty") return refl_.Name(cls) + " has no Animations tree";
    std::string why;
    const std::uintptr_t fn = refl_.FindCallable(cls, "GetBoneQuaternion", why);
    if (!fn) return why;
    const auto paramBone = refl_.FindProperty(fn, "BoneName");
    const auto space = refl_.FindProperty(fn, "Space");
    const auto paramReturn = refl_.FindProperty(fn, "ReturnValue");
    if (!paramBone || !space || !StructIs(refl_, paramReturn, "Quat"))
        return "GetBoneQuaternion takes no BoneName and Space or returns no Quat";
    const std::uintptr_t update = refl_.FindCallable(cls, "ForceSkelUpdate", why);
    if (!update) return why + ", to pose it again this frame";
    MeshLayout l;
    l.animations = animations->offset;
    l.getBoneQuaternion = fn;
    l.paramBone = paramBone->offset;
    l.paramSpace = space->offset;
    l.paramReturn = paramReturn->offset;
    l.paramsSize = refl_.PropertiesSize(fn);
    l.forceSkelUpdate = update;
    l.updateSize = refl_.PropertiesSize(update);
    if (const std::uintptr_t loc = refl_.FindCallable(cls, "GetBoneLocation", l.locWhy)) {
        const auto locBone = refl_.FindProperty(loc, "BoneName");
        const auto locSpace = refl_.FindProperty(loc, "Space");
        const auto locReturn = refl_.FindProperty(loc, "ReturnValue");
        if (locBone && StructIs(refl_, locReturn, "Vector") && (!locSpace || locSpace->type == "IntProperty")) {
            l.locSize = refl_.PropertiesSize(loc);
            l.locBone = locBone->offset;
            l.locSpace = locSpace ? locSpace->offset : -1;
            l.locReturn = locReturn->offset;
            if (l.locBone + 8 <= l.locSize && l.locSpace + 4 <= l.locSize && l.locReturn + 12 <= l.locSize)
                l.getBoneLocation = loc;
            else
                l.locWhy = "GetBoneLocation's parameters run past their size";
        } else {
            l.locWhy = "GetBoneLocation takes no BoneName or returns no Vector";
        }
    }
    if (l.paramBone + 8 > l.paramsSize || l.paramSpace + 1 > l.paramsSize || l.paramReturn + 16 > l.paramsSize)
        return "GetBoneQuaternion's parameters run past their size";
    meshes_.emplace(cls, l);
    out = l;
    return {};
}

std::string BoneTurner::TreeLayoutOf(std::uintptr_t cls, TreeLayout& out) {
    if (const auto it = trees_.find(cls); it != trees_.end()) {
        out = it->second;
        return {};
    }
    const auto lists = refl_.FindProperty(cls, "SkelControlLists");
    if (!lists || lists->type != "ArrayProperty") return refl_.Name(cls) + " has no SkelControlLists";
    const std::uintptr_t inner = refl_.Extra(*lists);
    if (!inner || refl_.ClassName(inner) != "StructProperty") return refl_.Name(cls) + ".SkelControlLists does not hold structs";
    ue3::Property innerProp;
    innerProp.at = inner;
    const std::uintptr_t element = refl_.Extra(innerProp);
    const auto boneName = refl_.FindProperty(element, "BoneName");
    const auto head = refl_.FindProperty(element, "ControlHead");
    if (!boneName || boneName->type != "NameProperty" || !head || head->type != "ObjectProperty")
        return refl_.Name(element) + " has no BoneName name and ControlHead";
    TreeLayout l;
    l.lists = lists->offset;
    l.elementSize = refl_.Size(inner + refl_.Offsets().elementSize);
    l.boneName = boneName->offset;
    l.controlHead = head->offset;
    if (l.elementSize <= 0 || l.boneName + 8 > l.elementSize ||
        l.controlHead + static_cast<std::int32_t>(sizeof(std::uintptr_t)) > l.elementSize)
        return refl_.Name(element) + "'s BoneName or ControlHead runs past its size";
    trees_.emplace(cls, l);
    out = l;
    return {};
}

std::string BoneTurner::ControlLayoutOf(std::uintptr_t cls, ControlLayout& out) {
    if (const auto it = controls_.find(cls); it != controls_.end()) {
        out = it->second;
        return {};
    }
    const auto apply = refl_.FindProperty(cls, "bApplyRotation");
    const auto rotation = refl_.FindProperty(cls, "BoneRotation");
    const auto space = refl_.FindProperty(cls, "BoneRotationSpace");
    const auto strength = refl_.FindProperty(cls, "ControlStrength");
    const auto mask = apply ? refl_.BoolMask(*apply) : std::nullopt;
    if (!mask || !StructIs(refl_, rotation, "Rotator") || !space || space->type != "ByteProperty" || !strength ||
        strength->type != "FloatProperty")
        return refl_.Name(cls) + " has no bApplyRotation, BoneRotation, BoneRotationSpace and ControlStrength";
    std::string why;
    const std::optional<std::uint8_t> boneSpace = refl_.EnumValue(*space, "BCS_BoneSpace", why);
    if (!boneSpace) return refl_.Name(cls) + ".BoneRotationSpace: " + why;
    ControlLayout l;
    l.boneSpace = *boneSpace;
    l.applyRotation = apply->offset;
    l.applyRotationMask = *mask;
    l.rotation = rotation->offset;
    l.space = space->offset;
    l.strength = strength->offset;
    controls_.emplace(cls, l);
    out = l;
    return {};
}

std::string BoneTurner::LookAtLayoutOf(std::uintptr_t cls, LookAtLayout& out) {
    if (const auto it = lookAts_.find(cls); it != lookAts_.end()) {
        out = it->second;
        return {};
    }
    const auto target = refl_.FindProperty(cls, "TargetLocation");
    const auto space = refl_.FindProperty(cls, "TargetLocationSpace");
    const auto strength = refl_.FindProperty(cls, "ControlStrength");
    const auto disable = refl_.FindProperty(cls, "bDisableBeyondLimit");
    const auto mask = disable ? refl_.BoolMask(*disable) : std::nullopt;
    if (!StructIs(refl_, target, "Vector") || !space || space->type != "ByteProperty" || !strength ||
        strength->type != "FloatProperty" || !mask)
        return refl_.Name(cls) + " has no TargetLocation, TargetLocationSpace, ControlStrength and bDisableBeyondLimit";
    std::string why;
    const std::optional<std::uint8_t> worldSpace = refl_.EnumValue(*space, "BCS_WorldSpace", why);
    if (!worldSpace) return refl_.Name(cls) + ".TargetLocationSpace: " + why;
    LookAtLayout l;
    l.worldSpace = *worldSpace;
    l.target = target->offset;
    l.targetSpace = space->offset;
    l.strength = strength->offset;
    l.disableBeyond = disable->offset;
    l.disableBeyondMask = *mask;
    lookAts_.emplace(cls, l);
    out = l;
    return {};
}

std::optional<cu::FVector> BoneTurner::BoneAt(std::uintptr_t mesh, const MeshLayout& l) const {
    std::vector<std::uint8_t> params(static_cast<std::size_t>(l.locSize) + 16, 0);
    Put(params.data(), l.locBone, std::array<std::int32_t, 2>{boneName_, 0});
    if (l.locSpace >= 0) Put(params.data(), l.locSpace, std::int32_t{kWorldSpace});
    const float unset[3] = {NAN, NAN, NAN};
    std::memcpy(params.data() + l.locReturn, unset, sizeof(unset));
    invoke_(mesh, l.getBoneLocation, params.data());
    float v[3];
    std::memcpy(v, params.data() + l.locReturn, sizeof(v));
    if (!std::isfinite(v[0]) || !std::isfinite(v[1]) || !std::isfinite(v[2])) return std::nullopt;
    return cu::FVector{v[0], v[1], v[2]};
}

const std::string& BoneTurner::ApplyLookAt(std::uintptr_t mesh, const MeshLayout& ml, std::uintptr_t control,
                                           std::int32_t meshIndex, std::int32_t controlIndex,
                                           const std::optional<cu::FQuat4d>& turn) {
    const Reasons::For whose{mesh, 0};
    LookAtLayout ll;
    const std::uintptr_t controlClass = refl_.Class(control);
    if (const std::string& why =
            reasons_.OfClass(whose, kLookAtKind, controlClass, [&] { return LookAtLayoutOf(controlClass, ll); });
        !why.empty())
        return why;
    const cameraunlock::memory::Memory& m = refl_.Mem();
    const auto pose = [&] {
        std::vector<std::uint8_t> params(static_cast<std::size_t>(ml.updateSize) + 16, 0);
        invoke_(mesh, ml.forceSkelUpdate, params.data());
    };
    // The bone posed last by this, not by the game since, is posed again with
    // the game's own target, so the turn does not stay on.
    const auto putBack = [&](const std::string& why) -> const std::string& {
        if (posed_.erase(control)) pose();
        return why;
    };
    if (!turn) return putBack(Reasons::None());
    if (!ml.getBoneLocation)
        return putBack(reasons_.Say(whose, __LINE__, 0, [&] {
            return refl_.Name(mesh) + " gives no GetBoneLocation to turn " + refl_.Name(control) + "'s target about (" +
                   ml.locWhy + ")";
        }, mesh, control));
    if (const std::uint8_t space = m.Or0<std::uint8_t>(control + ll.targetSpace); space != ll.worldSpace)
        return putBack(reasons_.Say(whose, __LINE__, space, [&] {
            return refl_.Name(control) + " on " + bone_ + " looks at a target in space " + std::to_string(space) +
                   ", not the world";
        }, control));
    // Off in the game (Walker's while he aims): nothing to turn.
    if (!(m.Or0<float>(control + ll.strength) > 0.0f)) return putBack(Reasons::None());
    std::array<float, 3> own{};
    if (!m.Get(control + ll.target, own))
        return putBack(reasons_.Say(whose, __LINE__, 0, [&] { return refl_.Name(control) + "'s TargetLocation does not read"; }, control));
    const std::optional<cu::FVector> pivot = BoneAt(mesh, ml);
    if (!pivot)
        return putBack(reasons_.Say(whose, __LINE__, 0, [&] {
            return "GetBoneLocation(" + bone_ + ") on " + refl_.Name(mesh) + " gave no location";
        }, mesh));
    // The control's own fields (from SkelControlBase's first on, past the
    // UObject header) are kept and put back after the pose, whatever the pose
    // did to them (its alpha blend, its beyond-limit state), so the game's
    // next tick finds it as it left it; an exception puts them back too. A
    // pose does not resize a control's arrays, so their headers go back as
    // they were.
    std::uintptr_t base = 0;
    const std::int32_t controlClassIndex = refl_.Mem().Or0<std::int32_t>(controlClass + refl_.Offsets().objectIndex);
    if (const auto known = controlBases_.find(controlClass); known != controlBases_.end() && known->second.first == controlClassIndex) {
        base = known->second.second;
    } else {
        base = controlClass;
        for (int depth = 0; base && refl_.Name(base) != "SkelControlBase"; ++depth)
            base = depth < kMaxSuper ? refl_.Super(base) : 0;
        if (base) controlBases_.insert_or_assign(controlClass, std::make_pair(controlClassIndex, base));
    }
    if (!base)
        return putBack(reasons_.Say(whose, __LINE__, 0, [&] {
            return refl_.Name(control) + " is a SkelControlLookAt with no SkelControlBase above it";
        }, control));
    const std::int32_t from = refl_.PropertiesSize(refl_.Super(base));
    const std::int32_t size = refl_.PropertiesSize(refl_.Class(control));
    if (from <= 0 || from > ll.target || size <= ll.target || size > 0x4000)
        return putBack(reasons_.Say(whose, __LINE__, static_cast<std::int64_t>(std::uint64_t{static_cast<std::uint32_t>(from)} << 32 | static_cast<std::uint32_t>(size)), [&] {
            return refl_.Name(control) + "'s fields, " + std::to_string(from) + " to " + std::to_string(size) +
                   " bytes, are not a control's";
        }, control));
    std::vector<std::uint8_t> kept(static_cast<std::size_t>(size - from));
    if (!m.Read(control + static_cast<std::uintptr_t>(from), kept.data(), kept.size()))
        return putBack(reasons_.Say(whose, __LINE__, 0, [&] { return refl_.Name(control) + " does not read whole"; }, control));
    struct PutBack {
        std::uintptr_t at;
        const std::vector<std::uint8_t>& bytes;
        ~PutBack() { std::memcpy(reinterpret_cast<void*>(at), bytes.data(), bytes.size()); }
    };
    std::optional<cu::FQuat4d> landed;
    bool held = true;
    {
        const PutBack restore{control + static_cast<std::uintptr_t>(from), kept};
        const cu::FVector to = LookTargetTurned({own[0], own[1], own[2]}, *pivot, *turn);
        auto* target = reinterpret_cast<float*>(control + ll.target);
        const float wrote[3] = {static_cast<float>(to.X), static_cast<float>(to.Y), static_cast<float>(to.Z)};
        std::memcpy(target, wrote, sizeof(wrote));
        // A look past MaxAngle is held at the limit, not let switch the control off.
        auto* flags = reinterpret_cast<std::uint32_t*>(control + ll.disableBeyond);
        *flags &= ~ll.disableBeyondMask;
        pose();
        // A control whose native sets its own target while posing (from an
        // actor it follows) never looked where it was told.
        held = std::memcmp(target, wrote, sizeof(wrote)) == 0;
        if (held) landed = BoneQuat(mesh, ml, kWorldSpace);
    }
    if (!held) {
        pose();
        posed_.erase(control);
        Refusal& refusal = refused_[control];
        refusal = {mesh, meshIndex, controlIndex,
                   refl_.Name(control) + " set its own TargetLocation again while posed, so " + bone_ + " is not turned through it"};
        return refusal.why;
    }
    // How far the head turns is the control's to say (its limit, its blend),
    // so a turn that lands short is not a failure; a bone that cannot be read
    // back is.
    if (!landed) {
        pose();
        posed_.erase(control);
        return reasons_.Say(whose, __LINE__, 0, [&] {
            return "GetBoneQuaternion(" + bone_ + ") gave no rotation once posed through " + refl_.Name(control);
        }, control);
    }
    posed_[control] = {mesh, meshIndex, controlIndex, Units{0, 0, 0}, *landed};
    return Reasons::None();
}

std::optional<cu::FQuat4d> BoneTurner::BoneQuat(std::uintptr_t mesh, const MeshLayout& l, std::uint8_t space) const {
    std::vector<std::uint8_t> params(static_cast<std::size_t>(l.paramsSize) + 16, 0);
    Put(params.data(), l.paramBone, std::array<std::int32_t, 2>{boneName_, 0});
    Put(params.data(), l.paramSpace, space);
    const float unset[4] = {NAN, NAN, NAN, NAN};
    std::memcpy(params.data() + l.paramReturn, unset, sizeof(unset));
    invoke_(mesh, l.getBoneQuaternion, params.data());
    float q[4];
    std::memcpy(q, params.data() + l.paramReturn, sizeof(q));
    const double n = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    if (!(std::abs(n - 1) < 0.01)) return std::nullopt;
    return cu::FQuat4d{q[0], q[1], q[2], q[3]};
}

const std::string& BoneTurner::Apply(std::uintptr_t mesh, const std::optional<cu::FQuat4d>& turn) {
    const Reasons::For whose{mesh, 0};
    if (boneName_ < 0) {
        boneName_ = refl_.FindName(bone_);
        if (boneName_ < 0) return reasons_.Say(whose, __LINE__, 0, [&] { return "the build has no name " + bone_; });
    }
    if (const std::uintptr_t parent = BonesFrom(refl_, mesh))
        return reasons_.Say(whose, __LINE__, 0, [&] {
            return refl_.Name(mesh) + " takes its bones from " + refl_.Name(parent) + ", so it is not posed; [head] mesh names that one";
        }, mesh, parent);
    MeshLayout ml;
    const std::uintptr_t meshClass = refl_.Class(mesh);
    if (const std::string& why = reasons_.OfClass(whose, kMeshKind, meshClass, [&] { return MeshLayoutOf(meshClass, ml); });
        !why.empty())
        return why;
    const cameraunlock::memory::Memory& m = refl_.Mem();
    const std::uintptr_t tree = m.Ptr(mesh + ml.animations);
    if (!tree) return reasons_.Say(whose, __LINE__, 0, [&] { return refl_.Name(mesh) + " has no anim tree"; }, mesh);
    TreeLayout tl;
    const std::uintptr_t treeClass = refl_.Class(tree);
    if (const std::string& why = reasons_.OfClass(whose, kTreeKind, treeClass, [&] { return TreeLayoutOf(treeClass, tl); });
        !why.empty())
        return why;
    const std::uintptr_t data = m.Ptr(tree + tl.lists);
    const std::int32_t count = m.Or0<std::int32_t>(tree + tl.lists + sizeof(std::uintptr_t));
    if (count > 256)
        return reasons_.Say(whose, __LINE__, count, [&] {
            return refl_.Name(tree) + " has " + std::to_string(count) + " skel control lists, more than a tree holds";
        }, tree);
    std::uintptr_t control = 0;
    for (std::int32_t i = 0; data && i < count && !control; ++i) {
        const std::uintptr_t e = data + static_cast<std::uintptr_t>(i) * static_cast<std::uintptr_t>(tl.elementSize);
        if (m.Or0<std::int32_t>(e + tl.boneName) == boneName_ && m.Or0<std::int32_t>(e + tl.boneName + 4) == 0)
            control = m.Ptr(e + tl.controlHead);
    }
    if (!control)
        return reasons_.Say(whose, __LINE__, 0, [&] {
            return refl_.Name(tree) + " of " + refl_.Name(mesh) + " has no skel control on " + bone_;
        }, tree, mesh);
    // The bone's chain, through NextControl, to the first control that turns
    // it: a look-at, or a single-bone control that rotates. One that does not
    // (Colonial Marines' ShrinkHead, a scale at strength 0, before its
    // HeadLookAt) is passed over.
    {
        constexpr int kMostControls = 16;
        std::array<std::uintptr_t, kMostControls> passed{};
        int passedCount = 0;
        std::uintptr_t c = control;
        bool found = false;
        for (int depth = 0; c && depth < kMostControls && !found; ++depth) {
            if (refl_.IsA(c, "SkelControlLookAt")) {
                found = true;
                break;
            }
            if (refl_.IsA(c, "SkelControlSingleBone")) {
                ControlLayout cl;
                const std::uintptr_t cClass = refl_.Class(c);
                if (const std::string& why =
                        reasons_.OfClass(whose, kControlKind, cClass, [&] { return ControlLayoutOf(cClass, cl); });
                    !why.empty())
                    return why;
                if (m.Or0<std::uint32_t>(c + cl.applyRotation) & cl.applyRotationMask) {
                    found = true;
                    break;
                }
            }
            passed[static_cast<std::size_t>(passedCount++)] = c;
            const auto next = refl_.FindProperty(refl_.Class(c), "NextControl");
            if (!next || next->type != "ObjectProperty")
                return reasons_.Say(whose, __LINE__, 0, [&] {
                    return refl_.ClassName(c) + " has no NextControl to follow " + bone_ + "'s controls by";
                }, c);
            c = m.Ptr(c + next->offset);
        }
        if (!found) {
            // A control this turned before (one the game has since stopped
            // rotating through) has its bone posed again with the game's own.
            bool repose = false;
            for (auto it = posed_.begin(); it != posed_.end();) {
                if (it->second.mesh == mesh) {
                    repose = true;
                    it = posed_.erase(it);
                } else {
                    ++it;
                }
            }
            if (repose) {
                std::vector<std::uint8_t> params(static_cast<std::size_t>(ml.updateSize) + 16, 0);
                invoke_(mesh, ml.forceSkelUpdate, params.data());
            }
            // The controls passed over, as one number, so a change in them is said again.
            std::uint64_t chain = 1469598103934665603ull;
            for (int i = 0; i < passedCount; ++i) {
                const std::uintptr_t p = passed[static_cast<std::size_t>(i)];
                chain = (chain ^ p) * 1099511628211ull;
                chain = (chain ^ m.Or0<std::uint32_t>(p + refl_.Offsets().objectIndex)) * 1099511628211ull;
            }
            return reasons_.Say(whose, __LINE__, static_cast<std::int64_t>(chain), [&] {
                std::string names;
                for (int i = 0; i < passedCount; ++i) names += (names.empty() ? "" : ", ") + refl_.Name(passed[static_cast<std::size_t>(i)]);
                return "no skel control on " + bone_ + " of " + refl_.Name(mesh) + " turns it (" + names +
                       " neither look at a point nor rotate the bone)";
            }, mesh, control);
        }
        control = c;
    }
    // An address freed and given to a new object (a new pawn after a reload)
    // is not the old one: its object index tells them apart.
    const std::int32_t controlIndex = m.Or0<std::int32_t>(control + refl_.Offsets().objectIndex);
    const std::int32_t meshIndex = m.Or0<std::int32_t>(mesh + refl_.Offsets().objectIndex);
    if (const auto it = refused_.find(control); it != refused_.end()) {
        if (it->second.mesh == mesh && it->second.meshIndex == meshIndex && it->second.controlIndex == controlIndex)
            return it->second.why;
        refused_.erase(it);
    }
    if (const auto it = posed_.find(control); it != posed_.end() && (it->second.mesh != mesh ||
        it->second.meshIndex != meshIndex || it->second.controlIndex != controlIndex))
        posed_.erase(it);
    if (const auto it = misses_.find(control); it != misses_.end() && it->second.controlIndex != controlIndex)
        misses_.erase(it);
    if (refl_.IsA(control, "SkelControlLookAt")) return ApplyLookAt(mesh, ml, control, meshIndex, controlIndex, turn);
    if (!refl_.IsA(control, "SkelControlSingleBone"))
        return reasons_.Say(whose, __LINE__, 0, [&] {
            return refl_.Name(control) + " on " + bone_ + " is a " + refl_.ClassName(control) + ", not a SkelControlSingleBone";
        }, control);
    ControlLayout cl;
    const std::uintptr_t controlClass = refl_.Class(control);
    if (const std::string& why =
            reasons_.OfClass(whose, kControlKind, controlClass, [&] { return ControlLayoutOf(controlClass, cl); });
        !why.empty())
        return why;

    // BoneRotation only ever holds the game's own rotation outside this call:
    // what is written is posed at once and the game's value put straight back,
    // so the game's tick never builds on the head's turn.
    std::array<std::int32_t, 3> raw{};
    if (!m.Get(control + cl.rotation, raw))
        return reasons_.Say(whose, __LINE__, 0, [&] { return refl_.Name(control) + "'s BoneRotation does not read"; }, control);
    const Units own{raw[0], raw[1], raw[2]};
    auto* rot = reinterpret_cast<std::int32_t*>(control + cl.rotation);
    const auto write = [&](const Units& u) {
        rot[0] = u[0];
        rot[1] = u[1];
        rot[2] = u[2];
    };
    const auto pose = [&] {
        std::vector<std::uint8_t> params(static_cast<std::size_t>(ml.updateSize) + 16, 0);
        invoke_(mesh, ml.forceSkelUpdate, params.data());
    };
    // The bone posed last by this, not by the game since (no tick while
    // paused, or one that did not pose the mesh), is posed again with the
    // game's rotation, so the turn does not stay on.
    const auto putBack = [&](const std::string& why) -> const std::string& {
        if (posed_.erase(control)) pose();
        return why;
    };
    if (!turn) return putBack(Reasons::None());
    // The turn goes on in the bone's own space, at full strength, or it would
    // land scaled or in some other frame.
    if (!(m.Or0<std::uint32_t>(control + cl.applyRotation) & cl.applyRotationMask))
        return putBack(reasons_.Say(whose, __LINE__, 0, [&] {
            return refl_.Name(control) + " on " + bone_ + " does not rotate its bone";
        }, control));
    if (const std::uint8_t space = m.Or0<std::uint8_t>(control + cl.space); space != cl.boneSpace)
        return putBack(reasons_.Say(whose, __LINE__, space, [&] {
            return refl_.Name(control) + " on " + bone_ + " rotates in space " + std::to_string(space) + ", not the bone's own";
        }, control));
    if (const float strength = m.Or0<float>(control + cl.strength); !(std::abs(strength - 1.0f) < 1e-3f))
        return putBack(reasons_.Say(whose, __LINE__, 0, [&] {
            return refl_.Name(control) + " on " + bone_ + " is not at full strength";
        }, control));
    // In the mesh's own space, which the pawn turning between two reads does
    // not move; the world turn is taken into it by the mesh's rotation.
    const std::optional<cu::FQuat4d> bone = BoneQuat(mesh, ml, kComponentSpace);
    const std::optional<cu::FQuat4d> boneWorld = BoneQuat(mesh, ml, kWorldSpace);
    if (!bone || !boneWorld)
        return putBack(reasons_.Say(whose, __LINE__, 0, [&] { return "GetBoneQuaternion(" + bone_ + ") gave no rotation"; }));
    const cu::FQuat4d meshRotation = cu::QuatNormalized(cu::QuatMul(*boneWorld, cu::QuatInv(*bone)));
    const cu::FQuat4d meshTurn = head_bones::InComponent(*turn, meshRotation);
    // The bone still as this posed it, to the bit, was posed with what this
    // wrote; any other was posed by the game with its own.
    const auto last = posed_.find(control);
    const Units posedWith = last != posed_.end() && SameQuat(last->second.landed, *bone) ? last->second.with : own;

    const Units to = ControlTurned(own, posedWith, *bone, meshTurn);
    write(to);
    pose();
    std::array<std::int32_t, 3> afterRaw{};
    const bool read = m.Get(control + cl.rotation, afterRaw);
    const std::optional<cu::FQuat4d> landed = BoneQuat(mesh, ml, kComponentSpace);
    write(own);
    // Posed with what was written, and turned as asked: else the game's pose
    // is put back, and a control that sets its own rotation, or one that
    // misses again and again, is left to the game while it is on this mesh.
    const std::string* why = nullptr;
    bool structural = false;
    if (!read || Units{afterRaw[0], afterRaw[1], afterRaw[2]} != to) {
        why = &reasons_.Say(whose, __LINE__, 0, [&] {
            return refl_.Name(control) + " set its own rotation again when " + refl_.Name(mesh) + " was posed";
        }, control, mesh);
        structural = true;
    } else if (!landed) {
        why = &reasons_.Say(whose, __LINE__, 0, [&] { return "GetBoneQuaternion(" + bone_ + ") gave no rotation once posed"; });
        structural = true;
    } else {
        const cu::FQuat4d want = cu::QuatMul(meshTurn, ControlPosed(own, posedWith, *bone));
        const double dot = std::abs(landed->X * want.X + landed->Y * want.Y + landed->Z * want.Z + landed->W * want.W);
        if (dot < std::cos(0.5 * 3.14159265358979323846 / 180))  // half the angle: one degree off
            why = &reasons_.Say(whose, __LINE__, 0, [&] {
                return bone_ + " of " + refl_.Name(mesh) + " did not turn when posed through " + refl_.Name(control);
            }, mesh, control);
    }
    if (why) {
        pose();
        posed_.erase(control);
        Miss& miss = misses_[control];
        miss.controlIndex = controlIndex;
        if (structural || ++miss.count >= kMissesToRefuse) {
            misses_.erase(control);
            Refusal& refusal = refused_[control];
            refusal = {mesh, meshIndex, controlIndex, *why + ", so it is left to the game"};
            return refusal.why;
        }
        return *why;
    }
    misses_.erase(control);
    posed_[control] = {mesh, meshIndex, controlIndex, to, *landed};
    return Reasons::None();
}

LightCarrier::LightCarrier(const ue3::Reflection& refl, Invoke invoke) : refl_(refl), invoke_(std::move(invoke)) {}

std::string LightCarrier::LayoutOf(std::uintptr_t cls, Layout& out) {
    if (const auto it = layouts_.find(cls); it != layouts_.end()) {
        out = it->second;
        return {};
    }
    const auto translation = refl_.FindProperty(cls, "Translation");
    const auto lightToWorld = refl_.FindProperty(cls, "LightToWorld");
    const auto owner = refl_.FindProperty(cls, "Owner");
    if (!StructIs(refl_, translation, "Vector") || !StructIs(refl_, lightToWorld, "Matrix") || !owner ||
        owner->type != "ObjectProperty")
        return refl_.Name(cls) + " is not a light placed from its owner (no Translation vector, LightToWorld matrix or Owner)";
    const auto rotation = refl_.FindProperty(cls, "Rotation");
    if (rotation && !StructIs(refl_, rotation, "Rotator")) return refl_.Name(cls) + ".Rotation is not a rotator";
    const auto attached = refl_.FindProperty(cls, "bAttached");
    const auto attachedMask = attached ? refl_.BoolMask(*attached) : std::nullopt;
    if (!attachedMask) return refl_.Name(cls) + " has no bAttached to say whether it is in the scene";
    Layout l;
    l.attached = attached->offset;
    l.attachedMask = *attachedMask;
    l.translation = translation->offset;
    if (rotation) l.rotation = rotation->offset;
    l.lightToWorld = lightToWorld->offset;
    l.owner = owner->offset;
    layouts_.emplace(cls, l);
    out = l;
    return {};
}

std::string LightCarrier::UpdaterOf(std::uintptr_t cls, Updater& out) {
    if (const auto it = updaters_.find(cls); it != updaters_.end()) {
        out = it->second;
        return {};
    }
    std::string why;
    const std::uintptr_t fn = refl_.FindCallable(cls, "ForceUpdateComponents", why);
    if (!fn) return why + ", to place its lights with";
    const auto collision = refl_.FindProperty(fn, "bCollisionUpdate");
    const auto transformOnly = refl_.FindProperty(fn, "bTransformOnly");
    if (!collision || !transformOnly) return "ForceUpdateComponents takes no bCollisionUpdate and bTransformOnly";
    const auto collisionMask = refl_.BoolMask(*collision);
    const auto transformMask = refl_.BoolMask(*transformOnly);
    if (!collisionMask || !transformMask) return "ForceUpdateComponents' bools are not single bits";
    const auto deleteMe = refl_.FindProperty(cls, "bDeleteMe");
    const auto deleteMeMask = deleteMe ? refl_.BoolMask(*deleteMe) : std::nullopt;
    if (!deleteMeMask) return refl_.Name(cls) + " has no bDeleteMe to say whether it is being destroyed";
    const std::int32_t size = refl_.PropertiesSize(fn);
    if (collision->offset + 4 > size || transformOnly->offset + 4 > size)
        return "ForceUpdateComponents' parameters run past their size";
    Updater u;
    u.function = fn;
    u.paramTransformOnly = transformOnly->offset;
    u.transformOnlyMask = *transformMask;
    u.paramsSize = size;
    u.deleteMe = deleteMe->offset;
    u.deleteMeMask = *deleteMeMask;
    updaters_.emplace(cls, u);
    out = u;
    return {};
}

std::optional<Owner> LightCarrier::OwnerOf(std::uintptr_t light, std::uintptr_t actor, const std::string*& why) {
    const Reasons::For whose{light, 0};
    const std::uintptr_t cls = refl_.Class(actor);
    const auto location = refl_.FindProperty(cls, "Location");
    const auto rotation = refl_.FindProperty(cls, "Rotation");
    const auto drawScale = refl_.FindProperty(cls, "DrawScale");
    const auto drawScale3D = refl_.FindProperty(cls, "DrawScale3D");
    const auto prePivot = refl_.FindProperty(cls, "PrePivot");
    if (!StructIs(refl_, location, "Vector") || !StructIs(refl_, rotation, "Rotator") || !drawScale ||
        drawScale->type != "FloatProperty" || !StructIs(refl_, drawScale3D, "Vector") || !StructIs(refl_, prePivot, "Vector")) {
        why = &reasons_.Say(whose, __LINE__, 0, [&] {
            return refl_.Name(cls) + " has no Location, Rotation, DrawScale, DrawScale3D and PrePivot";
        }, cls);
        return std::nullopt;
    }
    const cameraunlock::memory::Memory& m = refl_.Mem();
    Owner o;
    float v[3], s3[3], pp[3], s = 0;
    for (int i = 0; i < 3; ++i) {
        if (!m.Get(actor + location->offset + i * 4, v[i]) || !m.Get(actor + rotation->offset + i * 4, o.rotation[i]) ||
            !m.Get(actor + drawScale3D->offset + i * 4, s3[i]) || !m.Get(actor + prePivot->offset + i * 4, pp[i])) {
            why = &reasons_.Say(whose, __LINE__, 0, [] { return std::string("its owner's place does not read"); });
            return std::nullopt;
        }
    }
    if (!m.Get(actor + drawScale->offset, s)) {
        why = &reasons_.Say(whose, __LINE__, 0, [] { return std::string("its owner's DrawScale does not read"); });
        return std::nullopt;
    }
    o.location = {v[0], v[1], v[2]};
    o.scale = {s * s3[0], s * s3[1], s * s3[2]};
    o.prePivot = {pp[0], pp[1], pp[2]};
    if (o.scale.X == 0 || o.scale.Y == 0 || o.scale.Z == 0) {
        why = &reasons_.Say(whose, __LINE__, 0, [] { return std::string("its owner is drawn at scale 0"); });
        return std::nullopt;
    }
    return o;
}

Placed LightCarrier::Read(std::uintptr_t light, const Layout& l) const {
    const auto* t = reinterpret_cast<const float*>(light + l.translation);
    Placed p;
    p.translation = {t[0], t[1], t[2]};
    if (l.rotation >= 0) {
        const auto* r = reinterpret_cast<const std::int32_t*>(light + l.rotation);
        p.rotation = Units{r[0], r[1], r[2]};
    }
    return p;
}

void LightCarrier::Write(std::uintptr_t light, const Layout& l, const Placed& p) {
    auto* t = reinterpret_cast<float*>(light + l.translation);
    t[0] = static_cast<float>(p.translation.X);
    t[1] = static_cast<float>(p.translation.Y);
    t[2] = static_cast<float>(p.translation.Z);
    if (l.rotation >= 0 && p.rotation) std::memcpy(reinterpret_cast<void*>(light + l.rotation), p.rotation->data(), 12);
}

const std::string& LightCarrier::Leave(std::uintptr_t light, const Layout& l, bool ours, const Placed& own,
                                       const std::string& why) {
    // Its own place back in its properties; it is placed from them when it is
    // next attached or updated, so no update is asked for here.
    if (ours) Write(light, l, own);
    kept_.erase(light);
    return why;
}

cu::FVector LightCarrier::Origin(std::uintptr_t light, const Layout& l) const {
    // Row-major, the origin in the last row.
    const auto* m = reinterpret_cast<const float*>(light + l.lightToWorld);
    return {m[12], m[13], m[14]};
}

const std::string& LightCarrier::Apply(std::uintptr_t light, const std::optional<cu::FQuat4d>& turn,
                                       const cu::FVector& cleanEye, const cu::FVector& drawnEye) {
    const Reasons::For whose{light, 0};
    Layout l;
    const std::uintptr_t lightClass = refl_.Class(light);
    if (const std::string& why = reasons_.OfClass(whose, kLayoutKind, lightClass, [&] { return LayoutOf(lightClass, l); });
        !why.empty())
        return why;
    const cameraunlock::memory::Memory& m = refl_.Mem();
    const std::uintptr_t actor = m.Ptr(light + l.owner);
    if (const auto it = refused_.find(light); it != refused_.end()) {
        if (it->second.owner == actor) return it->second.why;
        refused_.erase(it);  // another owner: a light of a new pawn at the same address
    }
    // What the game set, field by field, as for the head.
    const Placed now = Read(light, l);
    Placed own = now;
    bool ours = false;
    if (const auto it = kept_.find(light); it != kept_.end()) {
        const bool translation = Same(now.translation, it->second.written.translation);
        const bool rotation = now.rotation == it->second.written.rotation;
        if (translation) own.translation = it->second.own.translation;
        if (rotation) own.rotation = it->second.own.rotation;
        ours = translation || rotation;
    }
    if (!actor)
        return Leave(light, l, ours, own, reasons_.Say(whose, __LINE__, 0, [&] { return refl_.Name(light) + " has no owner"; }, light));
    if (!(m.Or0<std::uint32_t>(light + l.attached) & l.attachedMask))
        return Leave(light, l, ours, own, reasons_.Say(whose, __LINE__, 0, [&] {
            return refl_.Name(light) + " is not attached to " + refl_.Name(actor);
        }, light, actor));
    Updater u;
    const std::uintptr_t actorClass = refl_.Class(actor);
    if (const std::string& why = reasons_.OfClass(whose, kUpdaterKind, actorClass, [&] { return UpdaterOf(actorClass, u); });
        !why.empty())
        return Leave(light, l, ours, own, why);
    if (m.Or0<std::uint32_t>(actor + u.deleteMe) & u.deleteMeMask)
        return Leave(light, l, ours, own, reasons_.Say(whose, __LINE__, 0, [&] { return refl_.Name(actor) + " is being destroyed"; }, actor));
    if (!turn) {
        if (ours) {
            Write(light, l, own);
            pending_.push_back({light, actor, l, own, Origin(light, l), {}, true});
        }
        kept_.erase(light);
        return Reasons::None();
    }
    const std::string* why = nullptr;
    const std::optional<Owner> owner = OwnerOf(light, actor, why);
    if (!owner) {
        if (ours) {
            Write(light, l, own);
            pending_.push_back({light, actor, l, own, Origin(light, l), {}, true});
        }
        kept_.erase(light);
        return *why;
    }
    const Placed to = Carried(own, *owner, cleanEye, drawnEye, *turn);
    const cu::FVector before = Origin(light, l);
    Write(light, l, to);
    kept_[light] = {own, Read(light, l)};
    pending_.push_back({light, actor, l, own, before, WorldOf(*owner, to.translation), false});
    return Reasons::None();
}

std::unordered_map<std::uintptr_t, std::string> LightCarrier::Place() {
    std::unordered_map<std::uintptr_t, std::string> failed;
    const auto update = [&](const std::vector<std::uintptr_t>& actors) {
        for (const std::uintptr_t actor : actors) {
            Updater u;
            if (!UpdaterOf(refl_.Class(actor), u).empty()) continue;  // Apply did not set a light of it
            std::vector<std::uint8_t> params(static_cast<std::size_t>(u.paramsSize) + 16, 0);
            // A transform only, and no collision: placed for the draw, the game's physics left alone.
            Put(params.data(), u.paramTransformOnly, u.transformOnlyMask);
            invoke_(actor, u.function, params.data());
        }
    };
    std::vector<std::uintptr_t> actors;
    for (const Pending& p : pending_)
        if (std::find(actors.begin(), actors.end(), p.actor) == actors.end()) actors.push_back(p.actor);
    update(actors);

    std::vector<std::uintptr_t> again;
    for (const Pending& p : pending_) {
        if (p.restoring) continue;
        const cu::FVector landed = Origin(p.light, p.layout);
        const double off = Distance(landed, p.expected);
        // Only the origin is matched: a light's matrix has its own axes
        // (UE3's swaps X and Z, so a spot light shines down its third row).
        if (off <= 1.0) continue;
        std::string why;
        if (Distance(landed, p.before) < 0.01 && Distance(p.expected, p.before) > 1.0)
            why = refl_.Name(p.light) + " did not move when ForceUpdateComponents placed " + refl_.Name(p.actor) +
                  "'s components, so it cannot be carried in this frame's draw";
        else
            why = refl_.Name(p.light) + " is not placed from its owner " + refl_.Name(p.actor) + ": it landed " +
                  std::to_string(static_cast<int>(off)) + " units from where its Translation puts it";
        why += ", so it is left where the game puts it while " + refl_.Name(p.actor) + " owns it";
        Write(p.light, p.layout, p.own);
        kept_.erase(p.light);
        refused_[p.light] = {p.actor, why};
        failed[p.light] = why;
        if (std::find(again.begin(), again.end(), p.actor) == again.end()) again.push_back(p.actor);
    }
    pending_.clear();
    update(again);
    return failed;
}


WeaponTurner::WeaponTurner(const ue3::Reflection& refl, Invoke invoke) : refl_(refl), invoke_(std::move(invoke)) {}

std::string WeaponTurner::LayoutOf(std::uintptr_t cls, Layout& out) {
    if (const auto it = layouts_.find(cls); it != layouts_.end()) {
        out = it->second;
        return {};
    }
    const std::string name = refl_.Name(cls);
    const auto translation = refl_.FindProperty(cls, "Translation");
    const auto owner = refl_.FindProperty(cls, "Owner");
    if (!StructIs(refl_, translation, "Vector") || !owner || owner->type != "ObjectProperty")
        return name + " is not a component placed by its owner (no Translation vector or Owner)";
    // UE3 names it LocalToWorld; Colonial Marines' build _LocalToWorld.
    auto localToWorld = refl_.FindProperty(cls, "LocalToWorld");
    if (!localToWorld) localToWorld = refl_.FindProperty(cls, "_LocalToWorld");
    if (!StructIs(refl_, localToWorld, "Matrix")) return name + " has no LocalToWorld matrix to read where it landed";
    const auto absT = refl_.FindProperty(cls, "AbsoluteTranslation");
    const auto absR = refl_.FindProperty(cls, "AbsoluteRotation");
    const auto absTMask = absT ? refl_.BoolMask(*absT) : std::nullopt;
    const auto absRMask = absR ? refl_.BoolMask(*absR) : std::nullopt;
    if (!absTMask || !absRMask) return name + " has no AbsoluteTranslation and AbsoluteRotation";
    Layout l;
    if (const auto quat = refl_.FindProperty(cls, "QuatRotation")) {
        if (!StructIs(refl_, quat, "Quat")) return name + ".QuatRotation is not a quaternion";
        l.quat = quat->offset;
    } else {
        const auto rotation = refl_.FindProperty(cls, "Rotation");
        if (!StructIs(refl_, rotation, "Rotator")) return name + " has no QuatRotation or Rotation to turn it by";
        l.rotation = rotation->offset;
    }
    l.translation = translation->offset;
    l.localToWorld = localToWorld->offset;
    l.owner = owner->offset;
    const auto parentToWorld = refl_.FindProperty(cls, "CachedParentToWorld");
    if (parentToWorld) {
        if (!StructIs(refl_, parentToWorld, "Matrix")) return name + ".CachedParentToWorld is not a matrix";
        l.parentToWorld = parentToWorld->offset;
    }
    absMasks_[cls] = {absT->offset, *absTMask, absR->offset, *absRMask};
    layouts_.emplace(cls, l);
    out = l;
    return {};
}

std::string WeaponTurner::UpdaterOf(std::uintptr_t cls, Updater& out) {
    if (const auto it = updaters_.find(cls); it != updaters_.end()) {
        out = it->second;
        return {};
    }
    std::string why;
    const std::uintptr_t fn = refl_.FindCallable(cls, "ForceUpdateComponents", why);
    if (!fn) return why + ", to place the weapon with";
    const auto transformOnly = refl_.FindProperty(fn, "bTransformOnly");
    if (!transformOnly) return "ForceUpdateComponents takes no bTransformOnly";
    const auto transformMask = refl_.BoolMask(*transformOnly);
    if (!transformMask) return "ForceUpdateComponents' bTransformOnly is not a single bit";
    const auto deleteMe = refl_.FindProperty(cls, "bDeleteMe");
    const auto deleteMeMask = deleteMe ? refl_.BoolMask(*deleteMe) : std::nullopt;
    if (!deleteMeMask) return refl_.Name(cls) + " has no bDeleteMe to say whether it is being destroyed";
    const std::int32_t size = refl_.PropertiesSize(fn);
    if (transformOnly->offset + 4 > size) return "ForceUpdateComponents' parameters run past their size";
    Updater u;
    u.function = fn;
    u.paramTransformOnly = transformOnly->offset;
    u.transformOnlyMask = *transformMask;
    u.paramsSize = size;
    u.deleteMe = deleteMe->offset;
    u.deleteMeMask = *deleteMeMask;
    updaters_.emplace(cls, u);
    out = u;
    return {};
}

WeaponTurner::Place WeaponTurner::Read(std::uintptr_t part, const Layout& l) const {
    Place p;
    const auto* t = reinterpret_cast<const float*>(part + l.translation);
    p.translation = {t[0], t[1], t[2]};
    if (l.quat >= 0) {
        const auto* q = reinterpret_cast<const float*>(part + l.quat);
        p.rotation = {q[0], q[1], q[2], q[3]};
    } else {
        const auto* r = reinterpret_cast<const std::int32_t*>(part + l.rotation);
        p.rotation = QuatOf(Units{r[0], r[1], r[2]});
    }
    return p;
}

void WeaponTurner::Write(std::uintptr_t part, const Layout& l, const Place& p) {
    auto* t = reinterpret_cast<float*>(part + l.translation);
    t[0] = static_cast<float>(p.translation.X);
    t[1] = static_cast<float>(p.translation.Y);
    t[2] = static_cast<float>(p.translation.Z);
    if (l.quat >= 0) {
        auto* q = reinterpret_cast<float*>(part + l.quat);
        q[0] = static_cast<float>(p.rotation.X);
        q[1] = static_cast<float>(p.rotation.Y);
        q[2] = static_cast<float>(p.rotation.Z);
        q[3] = static_cast<float>(p.rotation.W);
    } else {
        const Units u = UnitsOf(p.rotation);
        std::memcpy(reinterpret_cast<void*>(part + l.rotation), u.data(), 12);
    }
}

cu::FVector WeaponTurner::Origin(std::uintptr_t part, const Layout& l) const {
    // Row-major, the origin in the last row.
    const auto* m = reinterpret_cast<const float*>(part + l.localToWorld);
    return {m[12], m[13], m[14]};
}

ParentFrame WeaponTurner::Parent(std::uintptr_t part, const Layout& l) const {
    const auto* m = reinterpret_cast<const float*>(part + l.parentToWorld);
    return {{m[0], m[1], m[2]}, {m[4], m[5], m[6]}, {m[8], m[9], m[10]}, {m[12], m[13], m[14]}};
}

cu::FVector WeaponTurner::Forward(std::uintptr_t part, const Layout& l) const {
    const auto* m = reinterpret_cast<const float*>(part + l.localToWorld);
    cu::FVector x{};
    return gun::Unit({m[0], m[1], m[2]}, x) ? x : cu::FVector{0, 0, 0};
}

void WeaponTurner::Update(std::uintptr_t actor, const Updater& u) {
    std::vector<std::uint8_t> params(static_cast<std::size_t>(u.paramsSize) + 16, 0);
    // A transform only, and no collision: placed for the draw, the game's physics left alone.
    Put(params.data(), u.paramTransformOnly, u.transformOnlyMask);
    invoke_(actor, u.function, params.data());
}

#ifdef UHT_DEV_INPUT
namespace {
std::string DevV(const cu::FVector& v) {
    char b[96];
    std::snprintf(b, sizeof b, "(%.3f %.3f %.3f)", v.X, v.Y, v.Z);
    return b;
}
}  // namespace
#define WT_TRACE(expr)     do {                        if (trace) trace(expr);     } while (0)
#else
#define WT_TRACE(expr)     do {                    } while (0)
#endif

const std::string& WeaponTurner::Apply(std::uintptr_t part, const std::optional<cu::FQuat4d>& turn,
                                       const cu::FVector& drawnEye, const cu::FVector& shift) {
    const Reasons::For whose{part, 0};
    Layout l;
    const std::uintptr_t partClass = refl_.Class(part);
    if (const std::string& why = reasons_.OfClass(whose, kLayoutKind, partClass, [&] { return LayoutOf(partClass, l); });
        !why.empty())
        return why;
    const cameraunlock::memory::Memory& m = refl_.Mem();
    const std::uintptr_t actor = m.Ptr(part + l.owner);
    if (const auto it = refused_.find(part); it != refused_.end()) {
        if (it->second.owner == actor && std::chrono::steady_clock::now() - it->second.at < kRetry) return it->second.why;
        refused_.erase(it);  // tried again, or another owner: a part of a new pawn at the same address
    }
    // What the game set, as for the lights: a place still as this wrote it was
    // not set again by the game since, so the game's own is the one kept.
    const Place now = Read(part, l);
    Place own = now;
    cu::FVector ownOrigin = Origin(part, l), ownForward = Forward(part, l);
    bool ours = false, partly = false;
    if (const auto it = kept_.find(part); it != kept_.end()) {
        const GameSet set = GameSetOf(now.translation, now.rotation, it->second.written.translation,
                                      it->second.written.rotation, it->second.own.translation, it->second.own.rotation);
        own = {set.translation, set.rotation};
        ours = set.rotationOurs || set.translationOurs;
        partly = set.rotationOurs != set.translationOurs;
        if (!partly && ours) {
            ownOrigin = it->second.ownOrigin;
            ownForward = it->second.ownForward;
        }
    }
    Updater u;
    const std::string* why = &Reasons::None();
    const std::uintptr_t actorClass = actor ? refl_.Class(actor) : 0;
    bool absolute = false;
    if (!actor) {
        why = &reasons_.Say(whose, __LINE__, 0, [&] { return refl_.Name(part) + " has no owner"; }, part);
    } else if (const std::string& w =
                   reasons_.OfClass(whose, kUpdaterKind, actorClass, [&] { return UpdaterOf(actorClass, u); });
               !w.empty()) {
        why = &w;
    } else if (m.Or0<std::uint32_t>(actor + u.deleteMe) & u.deleteMeMask) {
        why = &reasons_.Say(whose, __LINE__, 0, [&] { return refl_.Name(actor) + " is being destroyed"; }, actor);
    } else {
        const AbsMasks& a = absMasks_.at(partClass);
        const bool absT = (m.Or0<std::uint32_t>(part + a.translation) & a.translationMask) != 0;
        const bool absR = (m.Or0<std::uint32_t>(part + a.rotation) & a.rotationMask) != 0;
        absolute = absT && absR;
        if (absT != absR)
            why = &reasons_.Say(whose, __LINE__, 0, [&] {
                return refl_.Name(part) + " is placed absolutely in only one of translation and rotation, so it is "
                                          "not turned about the eye";
            }, part);
    }
    if (!why->empty() || !turn) {
        // The game's own place back; placed at once only with an owner to place it.
        if (ours) {
            Write(part, l, own);
            if (why->empty()) Update(actor, u);
        }
        kept_.erase(part);
        return *why;
    }
    // A relative part is placed from its parent, which may have moved since
    // it was turned: the game's own values go back in, and its world place is
    // read with them.
    if ((!absolute && ours) || partly) {
        Write(part, l, own);
        Update(actor, u);
        ownOrigin = Origin(part, l);
        ownForward = Forward(part, l);
    }
    ParentFrame parent;
    std::optional<cu::FQuat4d> parentQ;
    if (!absolute) {
        if (l.parentToWorld < 0) {
            kept_.erase(part);
            return reasons_.Say(whose, __LINE__, 0, [&] {
                return refl_.Name(part) + " is placed relative to its parent and has no CachedParentToWorld to "
                                          "read that parent's frame from, so it is not turned about the eye";
            }, part);
        }
        parent = Parent(part, l);
        parentQ = ParentRotation(parent);
        if (!parentQ) {
            kept_.erase(part);
            return reasons_.Say(whose, __LINE__, 0, [&] {
                return refl_.Name(part) + "'s CachedParentToWorld is not a scaled rotation, so it is not turned about "
                                          "the eye";
            }, part);
        }
    }
    WT_TRACE(refl_.Name(part) + " ours=" + std::to_string(ours) + " partly=" + std::to_string(partly) + " nowT=" +
             DevV(now.translation) + " nowR=" + DevV(cu::QuatRotateVec(now.rotation, {1, 0, 0})) + " ownT=" +
             DevV(own.translation) + " ownR=" + DevV(cu::QuatRotateVec(own.rotation, {1, 0, 0})) + " ownOrigin=" +
             DevV(ownOrigin) + " ownForward=" + DevV(ownForward) + " turnW=" + std::to_string(turn->W) + " eye=" +
             DevV(drawnEye));
    // Turned first, then moved so the turn is about the eye: where the origin
    // lands for a Translation is read back, as a component may set itself off
    // it (the arms' origin sits at the feet, under where they are placed).
    const cu::FVector wantOrigin = gun::Add(viewmodel::TurnedAbout(ownOrigin, drawnEye, *turn), shift);
    Place to{own.translation, absolute ? cu::QuatNormalized(cu::QuatMul(*turn, own.rotation))
                                       : RelativeTurned(own.rotation, *parentQ, *turn)};
    Write(part, l, to);
    Update(actor, u);
    const cu::FVector landed = Origin(part, l);
    const cu::FVector miss = gun::Sub(wantOrigin, landed);
    const std::optional<cu::FVector> step = absolute ? std::optional<cu::FVector>(miss) : RelativeMove(parent, miss);
    if (step) {
        to.translation = gun::Add(own.translation, *step);
        Write(part, l, to);
        Update(actor, u);
    }
    const cu::FVector origin = Origin(part, l);
    const cu::FVector forward = Forward(part, l);
    const cu::FVector wantForward = cu::QuatRotateVec(*turn, ownForward);
    const double offDeg = LandedOffDeg(drawnEye, wantOrigin, origin);
    const double turnOffDeg =
        std::acos(std::clamp(gun::Dot(forward, wantForward), -1.0, 1.0)) * 180.0 / 3.14159265358979323846;
    WT_TRACE(refl_.Name(part) + " want=" + DevV(wantOrigin) + " landed=" + DevV(origin) + " off=" +
             std::to_string(offDeg) + " deg, forward off=" + std::to_string(turnOffDeg) + " deg, forward=" + DevV(forward) +
             " T=" + DevV(to.translation) + " R=" + DevV(cu::QuatRotateVec(to.rotation, {1, 0, 0})));
    if (step && offDeg <= kLandedDeg && turnOffDeg <= kTurnedDeg) {
        kept_[part] = {own, Read(part, l), ownOrigin, ownForward, l, actor, u};
        return Reasons::None();
    }
    char off[160];
    if (!step)
        std::snprintf(off, sizeof off, " has a CachedParentToWorld whose axes span no volume, so no Translation moves it");
    else if (offDeg > kLandedDeg)
        std::snprintf(off, sizeof off, " landed %.2f degrees from where it was set, seen from the eye,", offDeg);
    else
        std::snprintf(off, sizeof off, " turned %.2f degrees off the turn it was set,", turnOffDeg);
    std::string landedWhy = refl_.Name(part) + off + " when ForceUpdateComponents placed " + refl_.Name(actor) +
                            "'s components, left where the game puts it for 5 s and then tried again";
    Write(part, l, own);
    Update(actor, u);
    kept_.erase(part);
    Refusal& refusal = refused_[part];
    refusal = {actor, std::move(landedWhy), std::chrono::steady_clock::now()};
    return refusal.why;
}

#undef WT_TRACE

void WeaponTurner::PutBack() {
    const cameraunlock::memory::Memory& m = refl_.Mem();
    std::vector<std::pair<std::uintptr_t, Updater>> owners;
    for (const auto& [part, k] : kept_) {
        // A part or owner destroyed since it was turned is the game's to free, not to place.
        if (refl_.Object(m.Or0<std::int32_t>(part + refl_.Offsets().objectIndex)) != part ||
            m.Ptr(part + k.layout.owner) != k.actor || (m.Or0<std::uint32_t>(k.actor + k.updater.deleteMe) & k.updater.deleteMeMask))
            continue;
        const Place now = Read(part, k.layout);
        const GameSet set = GameSetOf(now.translation, now.rotation, k.written.translation, k.written.rotation,
                                      k.own.translation, k.own.rotation);
        if (!set.rotationOurs && !set.translationOurs) continue;
        Write(part, k.layout, {set.translation, set.rotation});
        if (std::none_of(owners.begin(), owners.end(), [&](const auto& o) { return o.first == k.actor; }))
            owners.emplace_back(k.actor, k.updater);
    }
    kept_.clear();
    for (const auto& [actor, u] : owners) Update(actor, u);
}

}  // namespace uht::ue3carry
