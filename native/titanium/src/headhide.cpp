// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "headhide.h"

#include <Windows.h>

#include <atomic>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "game.h"

namespace uht::titanium::headhide {
namespace {

namespace log = ::cameraunlock::logging;

using RebuildFn = void(__fastcall*)(void* core, void* edx);
using JointIndexFn = std::uint32_t(__cdecl*)(void* object, const std::uint64_t* name);
using HashFn = std::uint64_t(__cdecl*)(const char* text, std::uint32_t seedLow, std::uint32_t seedHigh);
using ComponentFn = void*(__fastcall*)(void* object, void* edx, const std::uint64_t* name);
using LocalFn = std::uint32_t*(__cdecl*)(std::uint32_t* out);
using DestroyFn = void(__fastcall*)(void* pose, void* edx);

// A skeleton has some 100 joints; a count above this is not one.
constexpr std::uint32_t kMostJoints = 1024;
// Not 0: a zero scale would leave the joints' matrices singular.
constexpr float kHidden = 0.01f;
// How long after the player's pose is destroyed no pose is published: the
// player's component may still name the freed one for a while (how long is
// not known).
constexpr unsigned long long kAfterDestroyMs = 500;
// How long a pose that stopped being the player's stays published for the
// build to put its head back, before it is let go all the same.
constexpr unsigned long long kPutBackMs = 500;

found::HeadHide g_h;
LocalFn g_local = nullptr;
RebuildFn g_rebuild = nullptr;
DestroyFn g_destroy = nullptr;
#ifdef UHT_DEV_INPUT
std::atomic<unsigned> g_destroysSeen{0}, g_destroysAll{0};
#endif
// Under g_lock: the player's pose the game's thread last read, whether it has
// been destroyed since (so it is not published), and when the player's pose
// was last destroyed.
std::uintptr_t g_seenPose = 0;
bool g_seenDied = false;
// Every pose destroyed counts here, so a pose read while another thread
// destroyed it is not taken for a live one.
std::uint32_t g_destroys = 0;
std::atomic<unsigned long long> g_destroyedMs{0};
std::vector<std::string> g_names;
std::vector<std::uint64_t> g_hashes;
bool g_installed = false;

// What the build writes: set on the game's thread under g_lock held
// exclusively, read in the build (any thread) under it shared. g_core lets
// every other pose's build past with one compare. The skeleton and joint count
// the pose was published with must still be its own, or the address now holds
// another pose and nothing is written.
SRWLOCK g_lock = SRWLOCK_INIT;
std::atomic<std::uintptr_t> g_core{0};
std::uintptr_t g_pose = 0, g_skeleton = 0;
std::uint32_t g_count = 0;
std::vector<std::uint16_t> g_joints;
float g_factor = 1.0f;
// Set by the build once it has written the rest scales back after the head is
// shown again (whether the animation refills the scales each frame is not
// known); the game's thread then lets the pose go.
std::atomic<bool> g_putBack{false};

// Game-thread state: the player's object the pose was published for, the pose
// last looked at (so a pose that does not read is logged once), and whether
// the head is hidden.
std::uintptr_t g_object = 0, g_sayPose = 0;
bool g_hidden = false;

std::uint32_t CountOf(std::uintptr_t pose) { return *reinterpret_cast<const std::uint32_t*>(pose + g_h.core + g_h.coreCount); }
std::uintptr_t SkeletonOf(std::uintptr_t pose) { return *reinterpret_cast<const std::uintptr_t*>(pose + g_h.skeleton); }

void WriteScales() {
    const float* rest = *reinterpret_cast<float* const*>(g_skeleton + g_h.restScales);
    float* scales = *reinterpret_cast<float**>(g_pose + g_h.scales);
    bool changed = false;
    for (const std::uint16_t j : g_joints)
        for (int k = 0; k < 3; ++k) {
            const float want = rest[j * 4 + k] * g_factor;
            if (scales[j * 4 + k] != want) {
                scales[j * 4 + k] = want;
                changed = true;
            }
        }
    if (!changed) return;
    // As the consume marks it: the local matrices, and the world ones the
    // layout keeps.
    auto& dirty = *reinterpret_cast<std::uint8_t*>(g_pose + g_h.dirty);
    const std::uint8_t layout = *reinterpret_cast<const std::uint8_t*>(g_pose + g_h.layout);
    dirty |= 0x09;
    if ((layout & 3) == 3) dirty |= 0x02;
    if ((layout & 6) == 6) dirty |= 0x04;
}

void __fastcall Rebuild(void* core, void* edx) {
    if (reinterpret_cast<std::uintptr_t>(core) == g_core.load(std::memory_order_acquire)) {
        AcquireSRWLockShared(&g_lock);
        if (reinterpret_cast<std::uintptr_t>(core) == g_core.load(std::memory_order_relaxed) && SkeletonOf(g_pose) == g_skeleton &&
            CountOf(g_pose) == g_count) {
            WriteScales();
            if (g_factor == 1.0f) g_putBack = true;
        }
        ReleaseSRWLockShared(&g_lock);
    }
    g_rebuild(core, edx);
}

// A pose being destroyed is let go before its memory can hold another
// character's: the build holds the lock shared while it writes, so this waits
// for any write in flight.
void __fastcall Destroy(void* posePtr, void* edx) {
    const auto pose = reinterpret_cast<std::uintptr_t>(posePtr);
    AcquireSRWLockExclusive(&g_lock);
#ifdef UHT_DEV_INPUT
    ++g_destroysAll;
    if (pose == g_seenPose) ++g_destroysSeen;
#endif
    ++g_destroys;
    const bool published = pose + g_h.core == g_core.load(std::memory_order_relaxed);
    if (published) g_core.store(0, std::memory_order_release);
    if (published || pose == g_seenPose) {
        g_seenDied = g_seenDied || pose == g_seenPose;
        g_destroyedMs = GetTickCount64();
    }
    ReleaseSRWLockExclusive(&g_lock);
    g_destroy(posePtr, edx);
}

// The player's object, from its handle, or 0.
std::uintptr_t PlayerObject() {
    std::uint32_t handle = 0xFFFF;
    g_local(&handle);
    if ((handle & 0xFFFF) == 0xFFFF) return 0;
    const std::uintptr_t table = game::Read<std::uintptr_t>(game::Read<std::uintptr_t>(game::At(g_h.handles)).value_or(0)).value_or(0);
    if (!table) return 0;
    const std::uintptr_t slot = table + (handle & 0xFFFF) * 8;
    if (game::Read<std::uint16_t>(slot + g_h.generation).value_or(0) != (handle >> 16)) return 0;
    return game::Read<std::uintptr_t>(slot).value_or(0);
}

// The player's pose object, or 0.
std::uintptr_t PlayerPose(std::uintptr_t object) {
    if (!object) return 0;
    void* const component = reinterpret_cast<ComponentFn>(game::At(g_h.component))(reinterpret_cast<void*>(object), nullptr,
                                                                                  reinterpret_cast<const std::uint64_t*>(game::At(g_h.poseName)));
    return component ? game::Read<std::uintptr_t>(reinterpret_cast<std::uintptr_t>(component) + g_h.poseInComponent).value_or(0) : 0;
}

// The joints named and every joint below them in `pose`, or none when the
// pose does not read as one yet (just after a load), which is asked again the
// next frame. `say` logs what is wrong or found. Every read is checked: the
// layout comes from the game's code, and a pose that reads otherwise is left
// alone rather than written.
std::vector<std::uint16_t> JointsOf(std::uintptr_t object, std::uintptr_t pose, bool say) {
    const auto notYet = [&](const char* what) {
        if (say) log::Line("first person: the player's pose at %p does not read as one yet (%s); the head is shown until it does", reinterpret_cast<void*>(pose), what);
        return std::vector<std::uint16_t>{};
    };
    const std::uint32_t count = game::Read<std::uint32_t>(pose + g_h.core + g_h.coreCount).value_or(0);
    if (count == 0 || count > kMostJoints) return notYet("its joint count is out of range");
    const std::uintptr_t skeletonCore = game::Read<std::uintptr_t>(pose + g_h.core).value_or(0);
    if (!skeletonCore || game::Read<std::uint32_t>(skeletonCore).value_or(0) != count)
        return notYet("its skeleton's joint count differs or does not read");
    const std::uintptr_t skeleton = game::Read<std::uintptr_t>(pose + g_h.skeleton).value_or(0);
    if (!skeleton) return notYet("its skeleton does not read");
    std::vector<std::uint16_t> parents(count);
    std::vector<float> probe(count * 4);
    if (!cameraunlock::memory::SafeCopy(parents.data(), game::Read<std::uintptr_t>(skeleton + g_h.parents).value_or(0), count * sizeof(std::uint16_t)))
        return notYet("its skeleton's parents do not read");
    if (!cameraunlock::memory::SafeCopy(probe.data(), game::Read<std::uintptr_t>(skeleton + g_h.restScales).value_or(0), count * 16))
        return notYet("its skeleton's rest scales do not read");
    if (!cameraunlock::memory::SafeCopy(probe.data(), game::Read<std::uintptr_t>(pose + g_h.scales).value_or(0), count * 16)) return notYet("its scales do not read");
    const auto jointIndex = reinterpret_cast<JointIndexFn>(game::At(g_h.jointIndex));
    std::vector<std::uint16_t> named;
    for (std::size_t i = 0; i < g_hashes.size(); ++i) {
        const std::uint32_t at = jointIndex(reinterpret_cast<void*>(object), &g_hashes[i]) & 0xFFFF;
        if (at == 0xFFFF || at >= count) {
            if (say) log::Line("first person: the player's skeleton has no joint %s to hide", g_names[i].c_str());
            continue;
        }
        named.push_back(static_cast<std::uint16_t>(at));
    }
    // Parents come before their children, and the root's parent reads 0.
    std::vector<std::uint16_t> out;
    for (std::uint32_t j = 0; j < count; ++j) {
        for (std::uint32_t at = j;;) {
            bool hit = false;
            for (const std::uint16_t n : named) hit = hit || at == n;
            if (hit) {
                out.push_back(static_cast<std::uint16_t>(j));
                break;
            }
            if (at == 0) break;
            const std::uint32_t up = parents[at];
            if (up >= at) break;
            at = up;
        }
    }
    if (say) log::Line("first person: %zu of the player's %u joints are hidden while the view is at the eyes", out.size(), count);
    return out;
}

// False, publishing nothing, when `pose` is not the player's pose last seen
// or has been destroyed since.
bool Publish(std::uintptr_t pose, std::vector<std::uint16_t> joints, float factor) {
    AcquireSRWLockExclusive(&g_lock);
    if (pose && (pose != g_seenPose || g_seenDied)) {
        ReleaseSRWLockExclusive(&g_lock);
        return false;
    }
    g_pose = pose;
    g_skeleton = pose ? SkeletonOf(pose) : 0;
    g_count = pose ? CountOf(pose) : 0;
    g_joints.swap(joints);
    g_factor = factor;
    g_putBack = false;
    g_core.store(pose && !g_joints.empty() ? pose + g_h.core : 0, std::memory_order_release);
    ReleaseSRWLockExclusive(&g_lock);
    return true;
}

void Unpublish() { Publish(0, {}, 1.0f); }

std::uint32_t Destroys() {
    AcquireSRWLockShared(&g_lock);
    const std::uint32_t n = g_destroys;
    ReleaseSRWLockShared(&g_lock);
    return n;
}

// The player's pose this frame, noted so its destruction is seen from now on.
// False for a new pose read while any pose was destroyed (`destroys` read
// before it): it may have been the one, so it is read again next frame.
bool See(std::uintptr_t pose, std::uint32_t destroys) {
    AcquireSRWLockExclusive(&g_lock);
    const bool fresh = pose == g_seenPose || g_destroys == destroys;
    if (pose != g_seenPose && fresh) {
        g_seenPose = pose;
        g_seenDied = false;
    }
    ReleaseSRWLockExclusive(&g_lock);
    return fresh;
}

void SetFactor(float factor) {
    AcquireSRWLockExclusive(&g_lock);
    g_factor = factor;
    g_putBack = false;
    ReleaseSRWLockExclusive(&g_lock);
}

}  // namespace

void Install(const found::HeadHide& hide, const found::Player& player, const std::vector<std::string>& joints) {
    g_h = hide;
    g_local = reinterpret_cast<LocalFn>(game::At(player.local));
    g_names = joints;
    const auto hash = reinterpret_cast<HashFn>(game::At(hide.hash));
    for (const std::string& n : joints) g_hashes.push_back(hash(n.c_str(), 0, 0));
    cameraunlock::hooks::InitializeHooksOrThrow();
    void* target = reinterpret_cast<void*>(game::At(hide.rebuild));
    void* destroy = reinterpret_cast<void*>(game::At(hide.destroy));
    cameraunlock::hooks::CreateHookOrThrow(target, reinterpret_cast<void*>(&Rebuild), reinterpret_cast<void**>(&g_rebuild), "the pose's matrix build");
    cameraunlock::hooks::CreateHookOrThrow(destroy, reinterpret_cast<void*>(&Destroy), reinterpret_cast<void**>(&g_destroy), "~Pose");
    cameraunlock::hooks::EnableHookOrThrow(target, "the pose's matrix build");
    cameraunlock::hooks::EnableHookOrThrow(destroy, "~Pose");
    g_installed = true;
    log::Line("first person: the pose's matrix build (%p) and ~Pose (%p) lead through the backend, to hide the player's head at the eyes and never write a destroyed pose",
              target, destroy);
}

void Hide(bool on) {
    if (!g_installed) return;
    const std::uint32_t destroys = Destroys();
    const std::uintptr_t object = PlayerObject();
    const std::uintptr_t pose = PlayerPose(object);
    if (!See(pose, destroys)) return;
    // A pose that is no longer the player's is still alive (Destroy lets a
    // destroyed one go), so its head is shown again before it is let go.
    // One the game no longer builds is let go after a while all the same.
    static unsigned long long changedMs = 0;
    static bool changing = false;
    if (g_core.load(std::memory_order_relaxed) && (pose != g_pose || object != g_object)) {
        if (!changing) {
            changing = true;
            changedMs = GetTickCount64();
        }
        if (g_hidden) {
            g_hidden = false;
            SetFactor(1.0f);
            log::Line("first person: the player's pose changed while the head was hidden; the old one's head is shown, and it is hidden again on the new one");
        }
        if (!g_putBack.load() && GetTickCount64() - changedMs < kPutBackMs) return;
        Unpublish();
    }
    changing = false;
#ifdef UHT_DEV_INPUT
    static unsigned long long probeMs = 0;
    if (pose && GetTickCount64() - probeMs >= 1000) {
        probeMs = GetTickCount64();
        const std::vector<std::uint16_t> joints = JointsOf(object, pose, false);
        const std::uintptr_t scales = game::Read<std::uintptr_t>(pose + g_h.scales).value_or(0);
        float lo = 0, hi = 0;
        for (std::size_t i = 0; i < joints.size(); ++i) {
            const float x = game::Read<float>(scales + joints[i] * 16).value_or(-1.0f);
            lo = i == 0 || x < lo ? x : lo;
            hi = i == 0 || x > hi ? x : hi;
        }
        log::Line("probe: hide: player object %p pose %p skeleton %p, published pose %p for object %p, %zu head joints scaled %.3f to %.3f; "
                  "%u poses destroyed in the last second, %u of them the player's",
                  reinterpret_cast<void*>(object), reinterpret_cast<void*>(pose),
                  reinterpret_cast<void*>(game::Read<std::uintptr_t>(pose + g_h.skeleton).value_or(0)),
                  reinterpret_cast<void*>(g_core.load() ? g_pose : 0), reinterpret_cast<void*>(g_object), joints.size(), lo, hi,
                  g_destroysAll.exchange(0), g_destroysSeen.exchange(0));
    }
#endif
    if (!on || !pose) {
        if (g_hidden) {
            g_hidden = false;
            SetFactor(1.0f);
            log::Line("first person: the player's head is shown again");
        } else if (g_core.load(std::memory_order_relaxed) && g_putBack.load()) {
            Unpublish();
        }
        return;
    }
    if (!g_core.load(std::memory_order_relaxed)) {
        const bool say = pose != g_sayPose;
        g_sayPose = pose;
        if (GetTickCount64() - g_destroyedMs.load() < kAfterDestroyMs) {
            g_sayPose = 0;
            return;
        }
        if (game::Read<std::uintptr_t>(pose).value_or(0) != game::At(g_h.poseVtable)) {
            if (say) log::Line("first person: the player's pose is not a plain Pose, so its destructor may not be the ~Pose the backend leads, and its head is not hidden");
            return;
        }
        std::vector<std::uint16_t> joints = JointsOf(object, pose, say);
        if (joints.empty()) return;
        g_object = object;
        if (!Publish(pose, std::move(joints), kHidden)) {
            if (say) log::Line("first person: the player's pose was destroyed after it was read, so its head is not hidden until the player has another");
            return;
        }
    } else if (!g_hidden) {
        SetFactor(kHidden);
    }
    if (!g_hidden) log::Line("first person: the player's head is hidden");
    g_hidden = true;
}

}  // namespace uht::titanium::headhide
