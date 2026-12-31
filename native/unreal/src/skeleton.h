// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <atomic>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <Windows.h>

#include <cameraunlock/camera/head_bones.h>

#include "discovery.h"
#include <cameraunlock/unreal/ue_call.h>
#include <cameraunlock/unreal/ue_reflection.h>

// A character mesh's bones, posed by the backend right after the game's
// animation has been evaluated into the mesh's component-space transforms (a
// ProcessEvent callback on AnimInstance::BlueprintPostEvaluateAnimation), so
// the game's own animation is what is changed each frame and nothing
// compounds. Each feature that poses bones is a Job; one pass reads the pose
// once, hands it to every job that wants the mesh and writes back what they
// moved.
namespace uht::skeleton {

namespace cu = ::cameraunlock::unreal;
using ::cameraunlock::camera::head_bones::Xf;

// Whether an engine swaps a mesh's two bone arrays before it says that the animation is done, or after. Most do after: the
// new pose is in the editable array. What Remains of Edith Finch's does before: the new pose is in the array that is read,
// and the editable one is as the last pass left it, turned, so what is turned from there turns further every frame. It is
// told by which of the two the engine has written since.
class SwapOrder {
public:
    // The arrays as this pass found them, before it writes.
    void See(int editable, const std::vector<std::uint8_t> (&now)[2]);
    // The arrays as this pass leaves them.
    void Leave(const std::vector<std::uint8_t> (&now)[2]) {
        if (!settled_)
            for (int k = 0; k < 2; ++k) left_[k] = now[k];
    }
    bool Settled() const { return settled_; }
    bool SwapsFirst() const { return settled_ && first_; }

private:
    std::vector<std::uint8_t> left_[2];
    int seen_ = 0;
    bool settled_ = false, first_ = false;
};

inline void SwapOrder::See(int editable, const std::vector<std::uint8_t> (&now)[2]) {
    constexpr int kSure = 3;
    if (settled_ || left_[0].size() != now[0].size() || left_[1].size() != now[1].size()) return;
    const bool wroteEditable = now[editable] != left_[editable], wroteRead = now[1 - editable] != left_[1 - editable];
    if (wroteEditable == wroteRead) {
        seen_ = 0;
        return;
    }
    if (seen_ == 0 || first_ != wroteRead) seen_ = 0, first_ = wroteRead;
    settled_ = ++seen_ == kSure;
}

// One mesh's skeleton as read through the engine's functions.
struct Skeleton {
    std::uintptr_t mesh = 0;
    std::int32_t meshIndex = -1;                   // the mesh's object index, so a new mesh at the same address is not taken for it
    int bones = 0;
    std::vector<int> parent;                       // -1 for the root; a parent comes before its children
    std::vector<std::string> names;
    std::vector<std::vector<std::uint8_t>> fnames;  // each bone's FName, as the engine passes it
    std::size_t arrays = 0;                        // ComponentSpaceTransformsArray[0], from the mesh
    std::size_t indices = 0;                       // CurrentEditable/CurrentReadComponentTransforms, from the mesh
    std::vector<std::size_t> indexCandidates;      // int32 pairs that have read 0 and 1 on every pass so far
    std::vector<std::uint8_t> indexSeen;           // per candidate, bit k once its read index has been k
    int indexPasses = 0;
    bool indexChecked = false;
    SwapOrder order;
    int probe = -1;                                // the bone the arrays and their indices are checked on
    // PoseFromView: the first bone it last wrote and that bone's bytes, so a
    // pose the game has not evaluated again is not turned twice.
    int viewMarkBone = -1;
    std::vector<std::uint8_t> viewMark;
    // The pass under way or last made over this mesh, numbered across every
    // mesh so a new skeleton's passes are never taken for an old one's; the
    // pose the last pass that moved a bone wrote, which bones it moved, and
    // that pass.
    std::uint64_t pass = 0, writtenPass = 0;
    std::vector<Xf> written;
    std::vector<bool> writtenMoved;
    // The mesh's world scale, read with its transform at the start of a pass.
    cu::FVector scale{1, 1, 1};

    // The bone's index, by name without case as the engine compares them; -1
    // when the mesh has none.
    int Find(const std::string& name) const;
    // Whether `bone` is `ancestor` or below it.
    bool Under(int bone, int ancestor) const;
};

inline int Skeleton::Find(const std::string& name) const {
    for (int i = 0; i < bones; ++i)
        if (_stricmp(names[static_cast<std::size_t>(i)].c_str(), name.c_str()) == 0) return i;
    return -1;
}

inline bool Skeleton::Under(int bone, int ancestor) const {
    for (int at = bone; at >= 0; at = parent[static_cast<std::size_t>(at)])
        if (at == ancestor) return true;
    return false;
}

class Job {
public:
    virtual ~Job() = default;
    // Whether this job poses `mesh` on this pass.
    virtual bool Wants(std::uintptr_t mesh) = 0;
    // Changes `pose` (component space) in place and marks what it moved;
    // `meshToWorld` is the mesh's own transform and `anim` the animation
    // instance that just ran. Moving a bone moves nothing below it: a job
    // carries its change down the skeleton itself.
    virtual void Pose(const Skeleton& s, std::uintptr_t anim, const Xf& meshToWorld, std::vector<Xf>& pose,
                      std::vector<bool>& moved) = 0;
};

class Animator {
public:
    // `probeBone`'s parent is the bone the bone arrays are found and checked
    // by (AddProbe adds more; a mesh is checked by the first it has). Throws when the build lacks a function or field this needs, or
    // ProcessEvent cannot be detoured.
    Animator(const ue::Discovery& discovery, const cu::Reflection& refl, const std::string& probeBone);

    // Any thread; a pass takes the jobs under the setup lock.
    void Add(Job& job);

    // Another bone a mesh may be checked by, for a job whose meshes lack the
    // first one; each mesh is checked by the first of them it has.
    void AddProbe(const std::string& bone);

    // Game thread, from a render call of the view: poses `mesh` with the jobs
    // that want it, in the bone arrays the engine now reads, for a game that
    // never sends AnimInstance:BlueprintPostEvaluateAnimation through
    // ProcessEvent (Hogwarts Legacy, runs h6 to h8). The engine hands the
    // bones to the renderer after the views are worked out, so the pose drawn
    // is this one. Does nothing while post-evaluate calls arrive, and for a
    // pose the game has not evaluated since the last one this wrote.
    void PoseFromView(std::uintptr_t mesh);

    // Game thread: the pass (Skeleton::pass) whose `bone` the engine has for
    // `mesh` now, or nothing when its `bone` is not where the last pass that
    // moved it wrote it (the game evaluated the mesh again since).
    std::optional<std::uint64_t> ShownPass(std::uintptr_t mesh, int bone) const;

    // A socket or bone's transform on `mesh`, in `space` (ERelativeTransformSpace).
    Xf Socket(std::uintptr_t mesh, const std::vector<std::uint8_t>& name, std::uint8_t space) const;
    // The bone a socket on `mesh` is on, by FName.
    std::vector<std::uint8_t> SocketBone(std::uintptr_t mesh, const std::vector<std::uint8_t>& socket) const;
    std::size_t NameSize() const { return nameSize_; }

private:
    static void OnPostEvaluate(std::uintptr_t animInstance, void* params);
    void Pass(std::uintptr_t mesh, std::uintptr_t anim, const std::vector<Job*>& jobs);
    void ViewPass(std::uintptr_t mesh, std::uintptr_t anim, const std::vector<Job*>& jobs);
    // The skeleton of `mesh`, read on the first pass that sees it; null for a
    // mesh that does not read as one.
    Skeleton* Known(std::uintptr_t mesh, std::int32_t meshIndex);
    bool Resolve(std::uintptr_t mesh, Skeleton& s);
    // The bones of `s.mesh`, their names and parents.
    int CountBones(std::uintptr_t mesh) const;
    bool ReadBones(Skeleton& s);
    // The mesh is posed by the game alone until another takes its address.
    void Refuse(std::uintptr_t mesh, std::int32_t meshIndex);
    // Which bone array the pose is taken from and which are written.
    struct Targets {
        int from = 0;
        bool to[2] = {true, false};
    };
    // Writes the moved bones of pose_ into the target arrays, and marks the
    // first so the view pass can tell a pose not evaluated again.
    void WritePose(Skeleton& s, std::uintptr_t array0, std::uintptr_t array1, const Targets& targets);
    // The targets of a mesh with both arrays in use, `array0` and `array1`
    // holding what they hold now; nothing when it is not posed on this pass.
    bool AsWritten(const Skeleton& s, const std::vector<std::uint8_t>& bones) const;
    std::optional<Targets> DoubledTargets(Skeleton& s, std::int32_t meshIndex, const std::uint8_t* array0,
                                          const std::uint8_t* array1);
    bool FindArrays(Skeleton& s, int probe);
    enum class Indices { Unknown, Found, Missing };
    Indices SettleIndices(Skeleton& s);
    std::int32_t IndexOf(std::uintptr_t object) const;
    Xf ReadTransform(const std::uint8_t* at) const;
    cu::FVector ReadScale(const std::uint8_t* at) const;
    void WriteTransform(std::uint8_t* at, const Xf& x) const;

    const ue::Discovery& d_;
    std::vector<std::string> probes_;
    std::optional<cu::ScriptFunction> numBones_;
    cu::ScriptFunction boneName_, parentBone_, socketTransform_, componentToWorld_, socketBone_;
    std::size_t real_ = 4;  // float or double, from FTransform's size
    std::size_t nameSize_ = 8;
    // ERelativeTransformSpace's RTS_Component.
    std::uint8_t componentSpace_ = 0;
    SRWLOCK setup_ = SRWLOCK_INIT;
    std::vector<Job*> jobs_;
    std::uint64_t passes_ = 0;
    std::size_t animScriptInstance_ = 0;  // SkeletalMeshComponent.AnimScriptInstance
    std::unordered_map<std::uintptr_t, Skeleton> skeletons_;
    std::unordered_map<std::uintptr_t, std::int32_t> refused_;  // meshes that did not read as a skeleton, by object index
    std::unordered_set<std::uintptr_t> boneless_;  // meshes asked while they had no bones yet, asked again each pass
    // When a mesh's own animation instance last sent a post-evaluate call.
    std::atomic<std::uint64_t> lastPostEvaluateMs_{0};
    bool viewPassLogged_ = false;
    bool viewUnmatchedLogged_ = false;
    // A pass's bone arrays as read, the pose handed to the jobs and what they
    // moved, kept between passes so a pass reuses the last one's memory.
    // A pass takes it that no other runs at once, as its use of skeletons_ does.
    std::vector<std::uint8_t> data_[2];
    std::vector<Xf> pose_;
    std::vector<bool> moved_;
};

}  // namespace uht::skeleton
