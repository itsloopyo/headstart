// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "character_head.h"

#include <Windows.h>

#include <cmath>
#include <cstring>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/memory/safe_memory.h>

#include "bone_math.h"
#include "player.h"

namespace uht::frostbite::character_head {
namespace {

namespace log = ::cameraunlock::logging;
using cameraunlock::memory::SafeRead;

using PublishFn = void(__fastcall*)(std::uintptr_t published, std::uintptr_t pose);
// (hash, where the pointer to the map is), the bone's index or -1.
using FindBoneFn = std::int32_t(__fastcall*)(std::uint32_t hash, const std::uintptr_t* map);

constexpr std::uint32_t kBoneBytes = 0x30;
constexpr std::uint32_t kTurnAt = 0x10;
// More bones than any skeleton has, and more than any chain from the root to a head.
constexpr std::uint32_t kMostBones = 4096;
constexpr int kDeepest = 64;
// A list the game keeps holds its length in the word before it, the top bit its own.
constexpr std::uint32_t kLengthBits = 0x7FFFFFFF;

constexpr cu::FQuat4d kNoTurn{0, 0, 0, 1};

// Bytes that are no turn have no such length.
bool IsTurn(const Quat& q) { return std::fabs(std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w) - 1.0f) < 0.01f; }

struct State {
    std::uintptr_t module = 0;
    found::Bones bones;
    PublishFn publish = nullptr;
    // What the view asks for; the thread that finishes the pose takes it as the pose comes by.
    SRWLOCK lock = SRWLOCK_INIT;
    std::uintptr_t player = 0;
    uht::pose::HeadPose pose;
    double share = 0;
    Written neck, head;
    cu::FQuat4d unturned = kNoTurn;
    bool saidOn = false;
    const char* why = nullptr;
};
State* g = nullptr;

class Exclusive {
public:
    explicit Exclusive(SRWLOCK& lock) : lock_(lock) { AcquireSRWLockExclusive(&lock_); }
    ~Exclusive() { ReleaseSRWLockExclusive(&lock_); }
    Exclusive(const Exclusive&) = delete;
    Exclusive& operator=(const Exclusive&) = delete;

private:
    SRWLOCK& lock_;
};

// A pose's skeleton: which bone hangs from which, and where the pose keeps each one's turn.
class Skeleton {
public:
    // Why the pose's bones are not read, or nullptr.
    const char* Read(std::uintptr_t pose) {
        const found::Bones& b = g->bones;
        std::uintptr_t skeleton = 0, definition = 0;
        std::uint32_t listed = 0;
        if (!SafeRead(pose + b.skeleton, skeleton) || !SafeRead(pose + b.locals, locals_) || !skeleton || !locals_) return "the pose has no skeleton";
        if (!SafeRead(skeleton, definition) || !SafeRead(skeleton + b.bones, bones_) || !SafeRead(skeleton + b.remap, remap_) || !definition || !remap_)
            return "the skeleton has no definition";
        if (!bones_ || bones_ > kMostBones) return "the skeleton has no believable number of bones";
        if (!SafeRead(definition + b.parentsLevel, parents_) || !parents_ || !SafeRead(parents_ - 4, listed)) return "the skeleton lists no parents";
        if ((listed & kLengthBits) != bones_ && (!SafeRead(definition + b.parentsFull, parents_) || !parents_)) return "the skeleton lists no parents";
        return nullptr;
    }
    bool Holds(std::int32_t bone) const { return bone >= 0 && static_cast<std::uint32_t>(bone) < bones_; }
    // A parent comes before its children, and the root's is below 0.
    bool Parent(std::int32_t bone, std::int32_t& parent) const { return SafeRead(parents_ + At(bone, 4), parent) && parent < bone; }
    // Where the pose keeps a bone's turn; 0 for a bone the pose leaves as the skeleton has it.
    std::uintptr_t TurnOf(std::int32_t bone) const {
        std::int32_t place = -1;
        if (!SafeRead(remap_ + At(bone, 4), place) || !Holds(place)) return 0;
        return locals_ + At(place, kBoneBytes) + kTurnAt;
    }

private:
    static std::uintptr_t At(std::int32_t index, std::uint32_t bytes) { return std::uintptr_t{static_cast<std::uint32_t>(index)} * bytes; }

    std::uintptr_t locals_ = 0, remap_ = 0, parents_ = 0;
    std::uint32_t bones_ = 0;
};

bool ReadTurn(std::uintptr_t at, Quat& q) { return at && SafeRead(at, q) && IsTurn(q); }

// The bone's turn as the game posed it.
bool ReadPosed(std::uintptr_t at, const Written& kept, Quat& q) {
    if (!ReadTurn(at, q)) return false;
    q = PosedTurn(kept, at, q);
    return true;
}

bool Put(std::uintptr_t at, Written& kept, const Quat& posed, const Quat& turned) {
    if (!cameraunlock::memory::SafeWrite(at, turned)) return false;
    kept = {at, posed, turned};
    return true;
}

// The head bone's index, by the game's own lookup in the map the head bone getter uses; -1 for none.
std::int32_t HeadIndex() {
    const found::Bones& b = g->bones;
    std::uintptr_t maps = 0, map = 0;
    std::uint8_t full = 0;
    std::int32_t level = 0;
    std::uint32_t entries = 0;
    if (!SafeRead(g->player + b.maps, maps) || !maps || !SafeRead(g->player + b.useFull, full) || !SafeRead(g->player + b.level, level)) return -1;
    if (!SafeRead(maps + (full && level != 1 ? b.mapFull : b.mapLevel), map) || !map || !SafeRead(map - 4, entries)) return -1;
    if (!cameraunlock::memory::RangeReadable(map, std::size_t{entries & kLengthBits} * 8)) return -1;
    return reinterpret_cast<FindBoneFn>(g->module + b.findBone)(found::kHeadBoneHash, &map);
}

// Turns the neck and the head in the player's `pose`, or says why not.
const char* Turn(std::uintptr_t pose) {
    Skeleton s;
    if (const char* why = s.Read(pose)) return why;
    const std::int32_t head = HeadIndex();
    std::int32_t neck = -1, above = -1;
    if (!s.Holds(head) || !s.Parent(head, neck) || neck < 0 || !s.Parent(neck, above)) return "the skeleton has no neck and head";
    const std::uintptr_t neckAt = s.TurnOf(neck), headAt = s.TurnOf(head);
    Quat neckPosed, headPosed;
    if (!ReadPosed(neckAt, g->neck, neckPosed) || !ReadPosed(headAt, g->head, headPosed)) return "the neck and head are not posed";
    cu::FQuat4d world = kNoTurn;
    for (int depth = 0; above >= 0; ++depth) {
        Quat q;
        if (depth == kDeepest || !ReadTurn(s.TurnOf(above), q)) return "a bone above the neck is not posed";
        world = cu::QuatMul(Wide(q), world);
        if (!s.Parent(above, above)) return "the skeleton's parents do not read";
    }
    world = cu::QuatNormalized(world);
    const NeckAndHead posed{Wide(neckPosed), Wide(headPosed)};
    // The bone's second axis is the way the face looks (first_person.cpp Head).
    const V3 ahead = InGame(cu::QuatMul(cu::QuatMul(world, posed.neck), posed.head), {0, 1, 0});
    const std::optional<cu::FQuat4d> turn = g->share > 0 ? HeadTurn(ahead, g->pose.yaw, g->pose.pitch, g->pose.roll, g->share) : std::nullopt;
    Quat neckLeft = neckPosed, headLeft = headPosed;
    if (turn) {
        const NeckAndHead turned = TurnNeckAndHead(world, posed, *turn);
        neckLeft = Narrow(turned.neck);
        headLeft = Narrow(turned.head);
    }
    if (!Put(neckAt, g->neck, neckPosed, neckLeft) || !Put(headAt, g->head, headPosed, headLeft)) return "the neck and head could not be written";
    g->unturned = turn ? cu::QuatInv(*turn) : kNoTurn;
    return nullptr;
}

void __fastcall Publish(std::uintptr_t published, std::uintptr_t pose) {
    {
        Exclusive hold(g->lock);
        if (g->player && published == g->player + g->bones.published) {
            const char* const why = Turn(pose);
            if (why) {
                g->unturned = kNoTurn;
                if (why != g->why) log::Line("head: the character's head is not turned: %s", why);
            } else if (!g->saidOn) {
                g->saidOn = true;
                log::Line("head: the character's neck and head turn with the tracked head");
            }
            g->why = why;
        }
    }
    g->publish(published, pose);
}

}  // namespace

void Install(std::uintptr_t module, const found::Bones& bones) {
    g = new State();
    g->module = module;
    g->bones = bones;
    try {
        ::cameraunlock::hooks::InitializeHooksOrThrow();
        ::cameraunlock::hooks::InstallHookOrThrow(reinterpret_cast<void*>(module + bones.publish), reinterpret_cast<void*>(&Publish),
                                                  reinterpret_cast<void**>(&g->publish), "the function that copies a finished pose");
    } catch (...) {
        g = nullptr;
        throw;
    }
}

bool Installed() { return g != nullptr; }

void Frame(const uht::pose::HeadPose* head, double eyeShare) {
    if (!g) return;
    std::uintptr_t bones = 0;
    const bool missing = player::Bones(bones) != nullptr;
    Exclusive hold(g->lock);
    g->player = missing ? 0 : bones;
    if (missing) g->unturned = kNoTurn;
    g->share = head ? 1.0 - eyeShare : 0.0;
    if (head) g->pose = *head;
}

void Still() {
    if (!g) return;
    Exclusive hold(g->lock);
    g->share = 0;
}

cu::FQuat4d Unturned() {
    if (!g) return kNoTurn;
    Exclusive hold(g->lock);
    return g->unturned;
}

}  // namespace uht::frostbite::character_head
