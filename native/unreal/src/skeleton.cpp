// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "skeleton.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <stdexcept>

#include <cameraunlock/logging/file_log.h>

#include <cameraunlock/memory/memory_view.h>
#include "process_event_hook.h"

namespace uht::skeleton {
namespace {

namespace log = ::cameraunlock::logging;

Animator* g_animator = nullptr;

// How far apart, in cm, the engine's own answer for a bone and a bone array
// may be and still be the same bone, and how near 1 the dot of their turns
// must be.
constexpr double kSameBoneCm = 0.05;
constexpr double kSameTurnDot = 0.99999;

// An FTransform is twelve reals: its rotation is read from the first four and
// its translation from the three after them.
constexpr std::size_t kTransformReals = 12;

constexpr std::int32_t kMostBones = 2048;

// Where on a mesh component the bone arrays are looked for, and how far past
// them their read and write indices.
constexpr std::size_t kArraysFrom = 0x200, kArraysTo = 0xC00;
constexpr std::size_t kIndicesFrom = 0x20, kIndicesTo = 0x80;

// An unreflected TArray: data pointer, then Num and Max.
struct ArrayHeader {
    std::uintptr_t data = 0;
    std::int32_t num = 0, max = 0;
};

double Distance(const cu::FVector& a, const cu::FVector& b) {
    const double x = a.X - b.X, y = a.Y - b.Y, z = a.Z - b.Z;
    return std::sqrt(x * x + y * y + z * z);
}

// Post-evaluate calls missing this long are a game that does not send them.
constexpr std::uint64_t kPostEvaluateLapsedMs = 2000;

// The same bone transform, place and turn.
bool Same(const Xf& a, const Xf& b) {
    const double dot = a.q.X * b.q.X + a.q.Y * b.q.Y + a.q.Z * b.q.Z + a.q.W * b.q.W;
    return Distance(a.t, b.t) <= kSameBoneCm && std::fabs(dot) > kSameTurnDot;
}

// What the read and write indices of two arrays hold: 0 and 1, either way round.
bool ZeroAndOne(std::int32_t a, std::int32_t b) { return (a == 0 && b == 1) || (a == 1 && b == 0); }

}  // namespace

Animator::Animator(const ue::Discovery& discovery, const cu::Reflection& refl, const std::string& probeBone)
    : d_(discovery), probes_{probeBone} {
    const std::uintptr_t pe = discovery.processEvent;
    // What Remains of Edith Finch's engine does not reflect it.
    if (discovery.objects.FindPath("/Script/Engine.SkinnedMeshComponent:GetNumBones"))
        numBones_.emplace(refl, pe, "/Script/Engine.SkinnedMeshComponent:GetNumBones");
    boneName_ = cu::ScriptFunction(refl, pe, "/Script/Engine.SkinnedMeshComponent:GetBoneName");
    parentBone_ = cu::ScriptFunction(refl, pe, "/Script/Engine.SkinnedMeshComponent:GetParentBone");
    socketBone_ = cu::ScriptFunction(refl, pe, "/Script/Engine.SkinnedMeshComponent:GetSocketBoneName");
    socketTransform_ = cu::ScriptFunction(refl, pe, "/Script/Engine.SceneComponent:GetSocketTransform");
    componentToWorld_ = cu::ScriptFunction(refl, pe, "/Script/Engine.SceneComponent:K2_GetComponentToWorld");
    const std::int32_t transform = socketTransform_.Param("ReturnValue").size;
    if (transform != 48 && transform != 96)
        throw std::runtime_error("FTransform is " + std::to_string(transform) + " bytes, not 48 or 96");
    real_ = static_cast<std::size_t>(transform) / kTransformReals;
    nameSize_ = static_cast<std::size_t>(boneName_.Param("ReturnValue").size);
    if (numBones_) numBones_->Param("ReturnValue", sizeof(std::int32_t));
    boneName_.Param("BoneIndex", sizeof(std::int32_t));
    parentBone_.Param("BoneName", nameSize_);
    parentBone_.Param("ReturnValue", nameSize_);
    socketBone_.Param("InSocketName", nameSize_);
    socketBone_.Param("ReturnValue", nameSize_);
    socketTransform_.Param("InSocketName", nameSize_);
    socketTransform_.Param("TransformSpace", sizeof(std::uint8_t));
    componentSpace_ = cu::EnumByte(discovery.objects, "/Script/Engine.ERelativeTransformSpace", "RTS_Component");
    componentToWorld_.Param("ReturnValue", static_cast<std::size_t>(transform));
    const std::uintptr_t meshClass = discovery.objects.FindPath("/Script/Engine.SkeletalMeshComponent");
    if (!meshClass) throw std::runtime_error("SkeletalMeshComponent is not loaded");
    const auto instance = refl.Find(meshClass, "AnimScriptInstance");
    if (!instance || instance->type != "ObjectProperty")
        throw std::runtime_error("SkeletalMeshComponent.AnimScriptInstance is not a reflected object");
    animScriptInstance_ = static_cast<std::size_t>(instance->offset);
    const std::uintptr_t postEvaluate =
        discovery.objects.FindPath("/Script/Engine.AnimInstance:BlueprintPostEvaluateAnimation");
    if (!postEvaluate) throw std::runtime_error("AnimInstance:BlueprintPostEvaluateAnimation is not loaded");
    g_animator = this;
    process_event::CallAfter(pe, postEvaluate, &Animator::OnPostEvaluate);
}

void Animator::Add(Job& job) {
    AcquireSRWLockExclusive(&setup_);
    jobs_.push_back(&job);
    ReleaseSRWLockExclusive(&setup_);
}

void Animator::AddProbe(const std::string& bone) {
    AcquireSRWLockExclusive(&setup_);
    probes_.push_back(bone);
    ReleaseSRWLockExclusive(&setup_);
}

void Animator::OnPostEvaluate(std::uintptr_t animInstance, void*) {
    Animator& a = *g_animator;
    const std::uintptr_t mesh = a.d_.objects.Outer(animInstance);
    if (!mesh) return;
    // Linked and post-process animation instances finish into the same mesh;
    // only the mesh's own instance's finish is the end of its evaluation.
    std::uintptr_t own = 0;
    if (!a.d_.objects.mem->Get(mesh + a.animScriptInstance_, own) || own != animInstance) return;
    a.lastPostEvaluateMs_.store(GetTickCount64(), std::memory_order_relaxed);
    // Jobs and probes are added while the game runs, from the install thread.
    AcquireSRWLockShared(&a.setup_);
    struct Held {
        SRWLOCK& lock;
        ~Held() { ReleaseSRWLockShared(&lock); }
    } held{a.setup_};
    std::vector<Job*> wanted;
    for (Job* job : a.jobs_)
        if (job->Wants(mesh)) wanted.push_back(job);
    if (!wanted.empty()) a.Pass(mesh, animInstance, wanted);
}

Xf Animator::ReadTransform(const std::uint8_t* at) const {
    Xf x;
    if (real_ == 4) {
        float v[7];
        std::memcpy(v, at, 4 * sizeof(float));
        std::memcpy(v + 4, at + 16, 3 * sizeof(float));
        x.q = {v[0], v[1], v[2], v[3]};
        x.t = {v[4], v[5], v[6]};
    } else {
        double v[7];
        std::memcpy(v, at, 4 * sizeof(double));
        std::memcpy(v + 4, at + 32, 3 * sizeof(double));
        x.q = {v[0], v[1], v[2], v[3]};
        x.t = {v[4], v[5], v[6]};
    }
    x.q = cu::QuatNormalized(x.q);
    return x;
}

cu::FVector Animator::ReadScale(const std::uint8_t* at) const {
    if (real_ == 4) {
        float v[3];
        std::memcpy(v, at + 32, sizeof v);
        return {v[0], v[1], v[2]};
    }
    double v[3];
    std::memcpy(v, at + 64, sizeof v);
    return {v[0], v[1], v[2]};
}

void Animator::WriteTransform(std::uint8_t* at, const Xf& x) const {
    if (real_ == 4) {
        const float q[4] = {static_cast<float>(x.q.X), static_cast<float>(x.q.Y), static_cast<float>(x.q.Z),
                            static_cast<float>(x.q.W)};
        const float t[3] = {static_cast<float>(x.t.X), static_cast<float>(x.t.Y), static_cast<float>(x.t.Z)};
        std::memcpy(at, q, sizeof q);
        std::memcpy(at + 16, t, sizeof t);
    } else {
        const double q[4] = {x.q.X, x.q.Y, x.q.Z, x.q.W};
        const double t[3] = {x.t.X, x.t.Y, x.t.Z};
        std::memcpy(at, q, sizeof q);
        std::memcpy(at + 32, t, sizeof t);
    }
}

Xf Animator::Socket(std::uintptr_t mesh, const std::vector<std::uint8_t>& name, std::uint8_t space) const {
    cu::ScriptFunction::Frame f(socketTransform_);
    f.SetBytes("InSocketName", name.data(), name.size());
    f.Set("TransformSpace", space);
    f.Call(mesh);
    return ReadTransform(f.Bytes("ReturnValue"));
}

std::optional<std::uint64_t> Animator::ShownPass(std::uintptr_t mesh, int bone) const {
    const auto it = skeletons_.find(mesh);
    if (it == skeletons_.end()) return std::nullopt;
    const Skeleton& s = it->second;
    const auto b = static_cast<std::size_t>(bone);
    if (s.meshIndex != IndexOf(mesh) || bone < 0 || b >= s.writtenMoved.size() || !s.writtenMoved[b]) return std::nullopt;
    if (!Same(Socket(mesh, s.fnames[b], componentSpace_), s.written[b])) return std::nullopt;
    return s.writtenPass;
}

std::vector<std::uint8_t> Animator::SocketBone(std::uintptr_t mesh, const std::vector<std::uint8_t>& socket) const {
    cu::ScriptFunction::Frame f(socketBone_);
    f.SetBytes("InSocketName", socket.data(), socket.size());
    f.Call(mesh);
    const std::uint8_t* name = f.Bytes("ReturnValue");
    return {name, name + nameSize_};
}

bool Animator::FindArrays(Skeleton& s, int probe) {
    const cameraunlock::memory::Memory& mem = *d_.objects.mem;
    const Xf at = Socket(s.mesh, s.fnames[static_cast<std::size_t>(probe)], componentSpace_);
    const std::size_t stride = kTransformReals * real_;
    // ComponentSpaceTransformsArray[2] is not reflected: found by its shape, two
    // arrays of one transform per bone, and by its contents, the probe bone
    // where the engine says it is.
    for (std::size_t offset = kArraysFrom; offset < kArraysTo && !s.arrays; offset += 8) {
        ArrayHeader a, b;
        if (!mem.Get(s.mesh + offset, a) || !mem.Get(s.mesh + offset + 16, b)) continue;
        if (a.num != s.bones || a.max < a.num || !cameraunlock::memory::PlausiblePtr(a.data)) continue;
        if (b.num != 0 && (b.num != s.bones || b.max < b.num || !cameraunlock::memory::PlausiblePtr(b.data))) continue;
        for (const ArrayHeader& each : {a, b}) {
            std::vector<std::uint8_t> bone(stride);
            if (each.num != s.bones || !mem.Read(each.data + static_cast<std::size_t>(probe) * stride, bone.data(), stride))
                continue;
            if (Distance(ReadTransform(bone.data()).t, at.t) > kSameBoneCm) continue;
            s.arrays = offset;
            break;
        }
    }
    if (!s.arrays) return false;
    // CurrentEditableComponentTransforms and CurrentReadComponentTransforms:
    // two int32s a little past the arrays, one 0 and the other 1. The Ascent
    // (UE 4.26) has them 0x20 past the second array, and an int32 just before
    // them that is often 0 or 1 too, so every pair that reads 0 and 1 is kept
    // until the frames have ruled out all but one (SettleIndices).
    for (std::size_t offset = s.arrays + kIndicesFrom; offset < s.arrays + kIndicesTo; offset += 4) {
        std::int32_t pair[2]{};
        if (!mem.Read(s.mesh + offset, pair, sizeof pair)) continue;
        if (ZeroAndOne(pair[0], pair[1])) {
            s.indexCandidates.push_back(offset);
            s.indexSeen.push_back(static_cast<std::uint8_t>(1u << pair[1]));
        }
    }
    return !s.indexCandidates.empty();
}

Animator::Indices Animator::SettleIndices(Skeleton& s) {
    const cameraunlock::memory::Memory& mem = *d_.objects.mem;
    for (std::size_t c = 0; c < s.indexCandidates.size();) {
        std::int32_t pair[2]{};
        if (!mem.Read(s.mesh + s.indexCandidates[c], pair, sizeof pair) || !ZeroAndOne(pair[0], pair[1])) {
            s.indexCandidates.erase(s.indexCandidates.begin() + static_cast<std::ptrdiff_t>(c));
            s.indexSeen.erase(s.indexSeen.begin() + static_cast<std::ptrdiff_t>(c));
            continue;
        }
        s.indexSeen[c] |= static_cast<std::uint8_t>(1u << pair[1]);
        ++c;
    }
    if (s.indexCandidates.empty()) {
        log::Line("bones: no pair of int32s past the bone arrays of %s kept reading 0 and 1, so which array the engine "
                  "reads is unknown",
                  d_.objects.Name(s.mesh).c_str());
        return Indices::Missing;
    }
    // A pair that has not swapped cannot be the indices of arrays that swap
    // each frame, so one that has, alone, is taken.
    std::size_t swapped = 0, which = 0;
    for (std::size_t c = 0; c < s.indexCandidates.size(); ++c)
        if (s.indexSeen[c] == 3) ++swapped, which = c;
    if (swapped == 1) {
        s.indices = s.indexCandidates[which];
        log::Line("bones: %s's read and write indices are at +0x%zx, the one pair past its bone arrays that swapped 0 and "
                  "1 as the frames went",
                  d_.objects.Name(s.mesh).c_str(), s.indices);
        return Indices::Found;
    }
    if (++s.indexPasses == 600) {
        std::string offsets;
        char at[24];
        for (const std::size_t o : s.indexCandidates) {
            std::snprintf(at, sizeof at, "%s+0x%zx", offsets.empty() ? "" : ", ", o);
            offsets += at;
        }
        log::Line("bones: after 600 passes the read and write indices of %s could still be at any of %s; it is posed "
                  "by the game until one alone has swapped",
                  d_.objects.Name(s.mesh).c_str(), offsets.c_str());
    }
    return Indices::Unknown;
}

int Animator::CountBones(std::uintptr_t mesh) const {
    if (numBones_) {
        cu::ScriptFunction::Frame count(*numBones_);
        count.Call(mesh);
        return count.Get<std::int32_t>("ReturnValue");
    }
    // The engine answers None, whose name index is 0, for an index past the last bone.
    int bones = 0;
    for (; bones <= kMostBones; ++bones) {
        cu::ScriptFunction::Frame f(boneName_);
        f.Set("BoneIndex", static_cast<std::int32_t>(bones));
        f.Call(mesh);
        std::int32_t name = 0;
        std::memcpy(&name, f.Bytes("ReturnValue"), sizeof name);
        if (name == 0) break;
    }
    return bones;
}

bool Animator::ReadBones(Skeleton& s) {
    const std::uintptr_t mesh = s.mesh;
    s.bones = CountBones(mesh);
    if (s.bones == 0) return false;
    if (s.bones < 0 || s.bones > kMostBones) {
        log::Line("bones: %s has %d bones", d_.objects.Name(mesh).c_str(), s.bones);
        return false;
    }
    s.names.resize(static_cast<std::size_t>(s.bones));
    s.fnames.resize(s.names.size());
    std::unordered_map<std::string, int> index;
    for (int i = 0; i < s.bones; ++i) {
        cu::ScriptFunction::Frame f(boneName_);
        f.Set("BoneIndex", static_cast<std::int32_t>(i));
        f.Call(mesh);
        const std::uint8_t* name = f.Bytes("ReturnValue");
        s.fnames[static_cast<std::size_t>(i)].assign(name, name + nameSize_);
        s.names[static_cast<std::size_t>(i)] =
            FNameToString(*d_.objects.mem, d_.objects.names, reinterpret_cast<std::uintptr_t>(name));
        index.emplace(s.names[static_cast<std::size_t>(i)], i);
    }
    s.parent.assign(s.names.size(), -1);
    for (int i = 0; i < s.bones; ++i) {
        cu::ScriptFunction::Frame f(parentBone_);
        f.SetBytes("BoneName", s.fnames[static_cast<std::size_t>(i)].data(), nameSize_);
        f.Call(mesh);
        const std::string parent =
            FNameToString(*d_.objects.mem, d_.objects.names, reinterpret_cast<std::uintptr_t>(f.Bytes("ReturnValue")));
        const auto it = index.find(parent);
        s.parent[static_cast<std::size_t>(i)] = it == index.end() ? -1 : it->second;
        // A parent comes before its children, which is what lets a change be
        // carried down the skeleton in one pass.
        if (s.parent[static_cast<std::size_t>(i)] >= i) {
            log::Line("bones: bone %s comes before its parent %s", s.names[static_cast<std::size_t>(i)].c_str(), parent.c_str());
            return false;
        }
    }
    return true;
}

bool Animator::Resolve(std::uintptr_t mesh, Skeleton& s) {
    s = Skeleton{};
    s.mesh = mesh;
    s.meshIndex = IndexOf(mesh);
    if (!ReadBones(s)) return false;
    int named = -1;
    std::string tried;
    for (const std::string& probe : probes_) {
        if (named < 0) named = s.Find(probe);
        tried += (tried.empty() ? "" : " or ") + probe;
    }
    if (named < 0) {
        std::string all;
        for (const std::string& n : s.names) all += (all.empty() ? "" : ", ") + n;
        log::Line("bones: no %s bone in %s; its bones are %s", tried.c_str(), d_.objects.Name(mesh).c_str(), all.c_str());
        return false;
    }
    // The named bone's parent, so that no check rests on a bone first person
    // hides; hiding a bone hides those below it, not the one above.
    s.probe = s.parent[static_cast<std::size_t>(named)] < 0 ? named : s.parent[static_cast<std::size_t>(named)];
    if (!FindArrays(s, s.probe)) {
        if (!s.arrays)
            log::Line("bones: the component-space bone arrays of %s were not found", d_.objects.Name(mesh).c_str());
        else
            log::Line("bones: %s's component-space bone arrays are at +0x%zx, but no pair of int32s past them reads 0 "
                      "and 1 for its read and write indices",
                      d_.objects.Name(mesh).c_str(), s.arrays);
        return false;
    }
    log::Line("bones: %s has %d bones, component-space transforms at +0x%zx", d_.objects.Name(mesh).c_str(), s.bones,
              s.arrays);
    return true;
}

std::int32_t Animator::IndexOf(std::uintptr_t object) const {
    std::int32_t index = -1;
    d_.objects.mem->Get(object + cu::kUObjectIndex, index);
    return index;
}

void Animator::Refuse(std::uintptr_t mesh, std::int32_t meshIndex) {
    refused_[mesh] = meshIndex;
    skeletons_.erase(mesh);
    boneless_.erase(mesh);
}

Skeleton* Animator::Known(std::uintptr_t mesh, std::int32_t meshIndex) {
    if (const auto no = refused_.find(mesh); no != refused_.end()) {
        if (no->second == meshIndex) return nullptr;
        refused_.erase(no);
    }
    auto found = skeletons_.find(mesh);
    if (found != skeletons_.end() && found->second.meshIndex != meshIndex) {
        skeletons_.erase(found);
        found = skeletons_.end();
    }
    if (found == skeletons_.end()) {
        Skeleton s;
        if (!Resolve(mesh, s)) {
            // A mesh asked during a load can have no bones yet (Hogwarts Legacy, run h3): ask again next pass.
            if (s.bones == 0) {
                if (boneless_.insert(mesh).second)
                    log::Line("bones: %s has no bones yet", d_.objects.Name(mesh).c_str());
                return nullptr;
            }
            refused_[mesh] = meshIndex;
            boneless_.erase(mesh);
            log::Line("bones: %s is posed by the game alone", d_.objects.Name(mesh).c_str());
            return nullptr;
        }
        boneless_.erase(mesh);
        found = skeletons_.emplace(mesh, std::move(s)).first;
    }
    return &found->second;
}

// The animation has just gone into the editable array; the one read holds
// last frame's pose with last frame's changes in it, so the pose is taken
// from the editable one. Which that is, is checked once against the engine's
// own answer, on a frame where the probe bone differs between the two. With
// the probe the same in both, the engine may have copied one into the other,
// and the posed bones are written to both.
std::optional<Animator::Targets> Animator::DoubledTargets(Skeleton& s, std::int32_t meshIndex, const std::uint8_t* array0,
                                                          const std::uint8_t* array1) {
    const std::uintptr_t mesh = s.mesh;
    const cameraunlock::memory::Memory& mem = *d_.objects.mem;
    if (!s.indices) {
        const Indices settled = SettleIndices(s);
        if (settled == Indices::Missing) Refuse(mesh, meshIndex);
        if (settled != Indices::Found) return std::nullopt;
    }
    std::int32_t indices[2]{};
    if (!mem.Read(mesh + s.indices, indices, sizeof indices)) return std::nullopt;
    const std::int32_t editable = indices[0], read = indices[1];
    if (!ZeroAndOne(editable, read)) {
        log::Line("bones: %s's read and write indices at +0x%zx read %d and %d, not 0 and 1; it is posed by the game "
                  "alone",
                  d_.objects.Name(mesh).c_str(), s.indices, editable, read);
        Refuse(mesh, meshIndex);
        return std::nullopt;
    }
    const auto probe = static_cast<std::size_t>(s.probe);
    const Xf p0 = ReadTransform(array0 + probe * kTransformReals * real_);
    const Xf p1 = ReadTransform(array1 + probe * kTransformReals * real_);
    Targets targets;
    targets.from = editable;
    targets.to[editable] = true;
    targets.to[read] = Same(p0, p1);
    if (!targets.to[read] && !s.indexChecked) {
        const Xf engine = Socket(mesh, s.fnames[probe], componentSpace_);
        if (!Same(read == 0 ? p0 : p1, engine)) {
            log::Line("bones: the engine has %s at (%.2f %.2f %.2f), array 0 has it at (%.2f %.2f %.2f) and "
                      "array 1 at (%.2f %.2f %.2f), and the read index says %d; %s is posed by the game alone",
                      s.names[probe].c_str(), engine.t.X, engine.t.Y, engine.t.Z, p0.t.X, p0.t.Y, p0.t.Z, p1.t.X, p1.t.Y,
                      p1.t.Z, read, d_.objects.Name(mesh).c_str());
            Refuse(mesh, meshIndex);
            return std::nullopt;
        }
        s.indexChecked = true;
        log::Line("bones: the animation goes into bone array %d and the engine reads %d, as their indices say", editable,
                  read);
    }
    return targets;
}

// Whether the game has not posed these bones again since they were last written here.
bool Animator::AsWritten(const Skeleton& s, const std::vector<std::uint8_t>& bones) const {
    const std::size_t stride = kTransformReals * real_;
    return s.viewMarkBone >= 0 && std::memcmp(bones.data() + static_cast<std::size_t>(s.viewMarkBone) * stride, s.viewMark.data(), stride) == 0;
}

void Animator::Pass(std::uintptr_t mesh, std::uintptr_t anim, const std::vector<Job*>& jobs) {
    const std::int32_t meshIndex = IndexOf(mesh);
    Skeleton* const known = Known(mesh, meshIndex);
    if (!known) return;
    Skeleton& s = *known;
    const cameraunlock::memory::Memory& mem = *d_.objects.mem;
    const std::size_t stride = kTransformReals * real_;
    ArrayHeader arrays[2];
    if (!mem.Get(mesh + s.arrays, arrays[0]) || !mem.Get(mesh + s.arrays + 16, arrays[1])) return;
    // The mesh may have been destroyed and its memory given to another.
    if (arrays[0].num != s.bones) {
        skeletons_.erase(mesh);
        return;
    }
    const std::size_t bytes = stride * static_cast<std::size_t>(s.bones);
    const bool doubled = arrays[1].num == s.bones;
    for (int k = 0; k < (doubled ? 2 : 1); ++k) {
        data_[k].resize(bytes);
        if (!mem.Read(arrays[k].data, data_[k].data(), bytes)) return;
    }
    Targets targets;
    if (doubled) {
        const auto both = DoubledTargets(s, meshIndex, data_[0].data(), data_[1].data());
        if (!both) return;
        targets = *both;
        const bool before = s.order.SwapsFirst();
        s.order.See(targets.from, data_);
        if (s.order.SwapsFirst()) {
            if (!before)
                log::Line("bones: the engine swaps %s's bone arrays before it says the animation is done, so the pose is taken from the one it reads",
                          d_.objects.Name(mesh).c_str());
            targets.from = 1 - targets.from;
            targets.to[targets.from] = true;
            targets.to[1 - targets.from] = false;
            if (AsWritten(s, data_[targets.from])) return;
        }
    }
    cu::ScriptFunction::Frame world(componentToWorld_);
    world.Call(mesh);
    const Xf meshToWorld = ReadTransform(world.Bytes("ReturnValue"));
    s.scale = ReadScale(world.Bytes("ReturnValue"));
    s.pass = ++passes_;
    pose_.resize(static_cast<std::size_t>(s.bones));
    for (std::size_t i = 0; i < pose_.size(); ++i) pose_[i] = ReadTransform(data_[targets.from].data() + i * stride);
    moved_.assign(pose_.size(), false);
    for (Job* job : jobs) job->Pose(s, anim, meshToWorld, pose_, moved_);
    WritePose(s, arrays[0].data, arrays[1].data, targets);
    if (!doubled || s.order.Settled() || !mem.Read(arrays[0].data, data_[0].data(), bytes) || !mem.Read(arrays[1].data, data_[1].data(), bytes)) return;
    s.order.Leave(data_);
}

void Animator::WritePose(Skeleton& s, std::uintptr_t array0, std::uintptr_t array1, const Targets& targets) {
    const std::size_t stride = kTransformReals * real_;
    s.viewMarkBone = -1;
    if (std::find(moved_.begin(), moved_.end(), true) != moved_.end()) {
        s.written = pose_;
        s.writtenMoved = moved_;
        s.writtenPass = s.pass;
    }
    for (int a = 0; a < 2; ++a) {
        if (!targets.to[a]) continue;
        auto* out = reinterpret_cast<std::uint8_t*>(a == 0 ? array0 : array1);
        for (std::size_t i = 0; i < pose_.size(); ++i) {
            if (!moved_[i]) continue;
            WriteTransform(out + i * stride, pose_[i]);
            if (s.viewMarkBone < 0) {
                s.viewMarkBone = static_cast<int>(i);
                s.viewMark.assign(out + i * stride, out + (i + 1) * stride);
            }
        }
    }
}

void Animator::PoseFromView(std::uintptr_t mesh) {
    // A game that sends post-evaluate calls is posed by them, where nothing evaluated since can undo it.
    if (GetTickCount64() - lastPostEvaluateMs_.load(std::memory_order_relaxed) < kPostEvaluateLapsedMs) return;
    // Jobs and probes are added while the game runs, from the install thread.
    AcquireSRWLockShared(&setup_);
    struct Held {
        SRWLOCK& lock;
        ~Held() { ReleaseSRWLockShared(&lock); }
    } held{setup_};
    std::vector<Job*> wanted;
    for (Job* job : jobs_)
        if (job->Wants(mesh)) wanted.push_back(job);
    if (wanted.empty()) return;
    if (!viewPassLogged_) {
        viewPassLogged_ = true;
        log::Line("bones: no animation instance has sent BlueprintPostEvaluateAnimation through ProcessEvent; "
                  "bones are posed from the view, before the engine hands them to the renderer");
    }
    std::uintptr_t anim = 0;
    d_.objects.mem->Get(mesh + animScriptInstance_, anim);
    ViewPass(mesh, anim, wanted);
}

// After the engine has finished the frame's animation: both arrays are posed
// that hold the bone where the engine says it is, as the engine reads one of
// them and may have copied it into the other.
void Animator::ViewPass(std::uintptr_t mesh, std::uintptr_t anim, const std::vector<Job*>& jobs) {
    Skeleton* const known = Known(mesh, IndexOf(mesh));
    if (!known) return;
    Skeleton& s = *known;
    const cameraunlock::memory::Memory& mem = *d_.objects.mem;
    const std::size_t stride = kTransformReals * real_;
    ArrayHeader arrays[2];
    if (!mem.Get(mesh + s.arrays, arrays[0]) || !mem.Get(mesh + s.arrays + 16, arrays[1])) return;
    if (arrays[0].num != s.bones) {
        skeletons_.erase(mesh);
        return;
    }
    const std::size_t bytes = stride * static_cast<std::size_t>(s.bones);
    const int count = arrays[1].num == s.bones ? 2 : 1;
    for (int k = 0; k < count; ++k) {
        data_[k].resize(bytes);
        if (!mem.Read(arrays[k].data, data_[k].data(), bytes)) return;
    }
    const auto probe = static_cast<std::size_t>(s.probe);
    const Xf engine = Socket(mesh, s.fnames[probe], componentSpace_);
    Targets targets;
    targets.from = -1;
    for (int k = 0; k < 2; ++k) {
        targets.to[k] = k < count && Same(ReadTransform(data_[k].data() + probe * stride), engine);
        if (targets.to[k] && targets.from < 0) targets.from = k;
    }
    if (targets.from < 0) {
        if (!viewUnmatchedLogged_) {
            viewUnmatchedLogged_ = true;
            log::Line("bones: neither bone array of %s holds %s where the engine has it; posed by the game alone this frame",
                      d_.objects.Name(mesh).c_str(), s.names[probe].c_str());
        }
        return;
    }
    if (AsWritten(s, data_[targets.from])) return;
    cu::ScriptFunction::Frame world(componentToWorld_);
    world.Call(mesh);
    const Xf meshToWorld = ReadTransform(world.Bytes("ReturnValue"));
    s.scale = ReadScale(world.Bytes("ReturnValue"));
    s.pass = ++passes_;
    pose_.resize(static_cast<std::size_t>(s.bones));
    for (std::size_t i = 0; i < pose_.size(); ++i) pose_[i] = ReadTransform(data_[targets.from].data() + i * stride);
    moved_.assign(pose_.size(), false);
    for (Job* job : jobs) job->Pose(s, anim, meshToWorld, pose_, moved_);
    WritePose(s, arrays[0].data, arrays[1].data, targets);
}

}  // namespace uht::skeleton
