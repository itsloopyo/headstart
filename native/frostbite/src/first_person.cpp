// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "first_person.h"

#include <Windows.h>

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/memory/safe_memory.h>

#include "eye_view.h"

namespace uht::frostbite::fp {
namespace {

namespace log = ::cameraunlock::logging;

using FindPlayerFn = std::uintptr_t(__fastcall*)(std::uintptr_t manager, std::uint32_t index);
using CharacterFn = std::uintptr_t(__fastcall*)(std::uintptr_t player);
using BoneFn = bool(__fastcall*)(std::uintptr_t bones, std::uint32_t hash, float* out, bool flag);

// How far into the character an animatable is looked for, as a pointer or held in place.
constexpr std::uint32_t kAnimatableReach = 0x1000;
// How often a character whose animatable was not found is looked through again: it may be attached after the
// character is made.
constexpr double kRescanMs = 1000;
// How many supers a ClassInfo chain is followed through before it is taken to be no animatable.
constexpr int kSuperReach = 32;
// Lean stops shorter than this are not logged.
constexpr double kStopLoggedCm = 0.1;

enum class Read { Ok, NoContext, NoManager, NoPlayer, NoCharacter, NoAnimatable, NoBone, Fault };

struct State {
    std::uintptr_t module = 0, end = 0;
    found::Player player;
    const std::uint32_t* tickCount = nullptr;
    profile::FirstPerson firstPerson;
    std::atomic<bool> on{false};
    uht::eye::EyeView eye;
    // The character the animatable was last looked for in, and where it was found: its offset, and whether the
    // character holds a pointer to it there or holds it in place.
    std::uintptr_t character = 0;
    bool haveAnimatable = false;
    std::uint32_t animatableOffset = 0;
    bool animatablePointed = false;
    double scannedMs = 0;
    bool saidMissing = false;
    bool loggedBone = false;
    // The fades' branches, each with the byte it holds in the game's code; empty when none were found or one could
    // not be written.
    std::vector<std::pair<std::uint8_t*, std::uint8_t>> fades;
    bool opaque = false;
    // The head at the last ticks. Run g1 (2026-11-25) saw single frames, a few a minute in play, where the head read about
    // 74 m away, near the world's origin, while the camera stayed behind the player; those are carried over.
    HeadWatch watch;
    bool saidPassedOver = false;
    // The way the head faces as drawn, in the world, for KeepOutOfHead.
    V3 ahead{};
    bool saidStopped = false;
};
State* g = nullptr;

bool InImage(std::uintptr_t p) { return p >= g->module && p < g->end; }

// Whether `object` is a ClientAntAnimatableEntity or of a class made from one: its vtable's slot 0 is the stub
// that returns its ClassInfo (lea rax, [ClassInfo]; ret), and that class or one of its supers is the animatable's.
// Every read is of the game's image or guarded by the caller.
bool IsAnimatable(std::uintptr_t object) {
    const std::uintptr_t vtable = *reinterpret_cast<const std::uintptr_t*>(object);
    if (!InImage(vtable) || !InImage(vtable + 8)) return false;
    const std::uintptr_t getType = *reinterpret_cast<const std::uintptr_t*>(vtable);
    if (!InImage(getType) || !InImage(getType + 8)) return false;
    const auto* stub = reinterpret_cast<const std::uint8_t*>(getType);
    if (stub[0] != 0x48 || stub[1] != 0x8D || stub[2] != 0x05 || stub[7] != 0xC3) return false;
    std::int32_t rel;
    std::memcpy(&rel, stub + 3, 4);
    std::uintptr_t ci = getType + 7 + rel;
    const std::uintptr_t want = g->module + g->player.animatable;
    for (int i = 0; i < kSuperReach && InImage(ci); ++i) {
        if (ci == want) return true;
        const std::uintptr_t super = *reinterpret_cast<const std::uintptr_t*>(ci + g->player.super);
        if (super == ci) break;
        ci = super;
    }
    return false;
}

// Looks for the character's animatable; true with where it is. A fault reading the character ends the look.
bool FindAnimatable(std::uintptr_t character, std::uint32_t& offset, bool& pointed) {
    for (std::uint32_t off = 0; off < kAnimatableReach; off += 8) {
        __try {
            if (IsAnimatable(character + off)) {
                offset = off;
                pointed = false;
                return true;
            }
        } __except (cameraunlock::memory::MemoryFaultFilter(GetExceptionInformation())) {
            return false;
        }
        __try {
            const std::uintptr_t p = CU_SEH_LOAD(reinterpret_cast<const std::uintptr_t*>(character + off));
            if (p && (p & 7) == 0 && IsAnimatable(p)) {
                offset = off;
                pointed = true;
                return true;
            }
        } __except (cameraunlock::memory::MemoryFaultFilter(GetExceptionInformation())) {
        }
    }
    return false;
}

// The local player's character, by the game's own lookups (discover.h Player). The reads are guarded and the
// game's two lookups are not: each is called only on an object that reads (the player manager, the moved
// player), so a pointer the game is letting go of reads as a fault here instead of inside its code.
Read Character(std::uintptr_t& character) {
    using cameraunlock::memory::SafeRead;
    std::uintptr_t context = 0, manager = 0;
    if (!SafeRead(g->module + g->player.context, context)) return Read::Fault;
    if (!context) return Read::NoContext;
    if (!SafeRead(context + g->player.players, manager)) return Read::Fault;
    if (!manager) return Read::NoManager;
    if (!cameraunlock::memory::RangeReadable(manager, sizeof(std::uintptr_t))) return Read::Fault;
    const std::uintptr_t player = reinterpret_cast<FindPlayerFn>(g->module + g->player.findPlayer)(manager, 0);
    if (!player) return Read::NoPlayer;
    std::uint32_t add = 0, sub = 0;
    if (!SafeRead(g->module + g->player.shiftAdd, add) || !SafeRead(g->module + g->player.shiftSub, sub)) return Read::Fault;
    const std::uintptr_t moved = player + std::uint64_t{add} - std::uint64_t{sub};
    if (!cameraunlock::memory::RangeReadable(moved, sizeof(std::uintptr_t))) return Read::Fault;
    character = reinterpret_cast<CharacterFn>(g->module + g->player.character)(moved);
    return character ? Read::Ok : Read::NoCharacter;
}

// IsAnimatable with its reads guarded: false in `faulted` when one faulted.
bool AnimatableGuarded(std::uintptr_t object, bool& faulted) {
    faulted = false;
    __try {
        return IsAnimatable(object);
    } __except (cameraunlock::memory::MemoryFaultFilter(GetExceptionInformation())) {
        faulted = true;
        return false;
    }
}

// The head bone's transform from the game's getter, 16 floats into `out`. The getter is called only on an
// animatable whose class reads as one and whose bones read.
Read Bone(std::uintptr_t animatable, float* out) {
    bool faulted = false;
    if (!AnimatableGuarded(animatable, faulted)) return faulted ? Read::Fault : Read::NoAnimatable;
    if (!cameraunlock::memory::RangeReadable(animatable + g->player.boneBase, sizeof(std::uintptr_t))) return Read::Fault;
    return reinterpret_cast<BoneFn>(g->module + g->player.bone)(animatable + g->player.boneBase, found::kHeadBoneHash, out, false) ? Read::Ok
                                                                                                                                   : Read::NoBone;
}

std::uintptr_t AnimatableOf(std::uintptr_t character) {
    if (!g->animatablePointed) return character + g->animatableOffset;
    std::uintptr_t p = 0;
    return cameraunlock::memory::SafeRead(character + g->animatableOffset, p) ? p : 0;
}

// The head bone in the world: where it is, and its axes, the way the face looks and the way the top of the head
// points (rows 1 and 0 of the getter's matrix; row 2 is the head's left). Run f1 (2026-11-24) read row 1 within 2
// degrees of the game camera's heading and row 0 within 6 degrees of straight up, with Isaac standing, and the
// position (row 3) projects onto his helmet in the third-person frame.
struct Head {
    V3 at, ahead, up, left;
};

// Where the head bone is in the world, or why it is not read.
const char* ReadHead(Head& head) {
    std::uintptr_t character = 0;
    switch (Character(character)) {
        case Read::Ok: break;
        case Read::NoContext: return "the game has no client context";
        case Read::NoManager: return "the game has no player manager";
        case Read::NoPlayer: return "there is no first player";
        case Read::NoCharacter: return "the first player has no character";
        case Read::Fault: return "reading the first player's character faulted";
        default: return "the character lookup answered in a way the backend does not know";
    }
    const double now = uht::NowMs();
    if (character != g->character) {
        g->character = character;
        g->haveAnimatable = false;
        g->saidMissing = false;
        g->scannedMs = now - kRescanMs;
    }
    if (!g->haveAnimatable && now - g->scannedMs >= kRescanMs) {
        g->scannedMs = now;
        g->haveAnimatable = FindAnimatable(character, g->animatableOffset, g->animatablePointed);
        if (g->haveAnimatable)
            log::Line("first person: the player's character %p holds its animatable %s +0x%X", reinterpret_cast<void*>(character),
                      g->animatablePointed ? "by a pointer at" : "at", g->animatableOffset);
        else if (!g->saidMissing) {
            g->saidMissing = true;
            log::Line("first person: no animatable within 0x%X bytes of the player's character %p yet; looked for again each second", kAnimatableReach,
                      reinterpret_cast<void*>(character));
        }
    }
    if (!g->haveAnimatable) return "the player's character holds no animatable the backend can find";
    const std::uintptr_t animatable = AnimatableOf(character);
    if (!animatable) return "the player's character has no animatable";
    alignas(16) float m[32] = {};
    switch (Bone(animatable, m)) {
        case Read::Ok: break;
        case Read::NoAnimatable: return "the player's animatable is not one";
        case Read::NoBone: return "the player's animatable has no head bone";
        case Read::Fault: return "reading the player's head bone faulted";
        default: return "the head bone getter answered in a way the backend does not know";
    }
    if (!g->loggedBone) {
        g->loggedBone = true;
        log::Line("first person: the head bone reads %.3f %.3f %.3f %.3f | %.3f %.3f %.3f %.3f | %.3f %.3f %.3f %.3f | %.3f %.3f %.3f %.3f", m[0], m[1], m[2],
                  m[3], m[4], m[5], m[6], m[7], m[8], m[9], m[10], m[11], m[12], m[13], m[14], m[15]);
    }
    head.up = {m[0], m[1], m[2]};
    head.ahead = {m[4], m[5], m[6]};
    head.left = {m[8], m[9], m[10]};
    head.at = {m[12], m[13], m[14]};
    return nullptr;
}

// Turns the fades' branches to opaque into plain jumps, or puts them back. The game's other threads may be running
// the code; each branch is one byte, written in one store.
bool WriteCode(std::uint8_t* at, std::uint8_t value) {
    DWORD was = 0;
    if (!VirtualProtect(at, 1, PAGE_EXECUTE_READWRITE, &was)) return false;
    *at = value;
    const bool restored = VirtualProtect(at, 1, was, &was) != 0;
    FlushInstructionCache(GetCurrentProcess(), at, 1);
    return restored;
}

void KeepOpaque(bool opaque) {
    constexpr std::uint8_t kJmpShort = 0xEB;
    for (const auto& [at, original] : g->fades) {
        if (WriteCode(at, opaque ? kJmpShort : original)) continue;
        log::Line("first person: the game's code at %p could not be written (error %lu); the camera fades are left as the game has them, and "
                  "the player may fade from the eye's view",
                  static_cast<void*>(at), GetLastError());
        for (const auto& [back, byte] : g->fades) WriteCode(back, byte);
        g->fades.clear();
        g->opaque = false;
        return;
    }
    g->opaque = opaque;
    if (!g->fades.empty())
        log::Line(opaque ? "first person: the game's camera fades are off, so the player stays opaque from the eye"
                         : "first person: the game's camera fades are back");
}

using View = uht::flight::Flight::View;

// Every return that hands the view back forgets the last eye, so a later reading far from the camera is never covered
// by an eye from before the hand-back.
View HandBack(View view) {
    g->watch.Forget();
    return view;
}

// The eye where the frame draws the head, in the shared frame.
View DrawHead(const Camera& clean, const FrameTimes& times, Vec3& eye) {
    const HeadPose drawn = g->watch.Drawn(times);
    g->ahead = drawn.ahead;
    Rot unused{};
    nd::ToShared(Camera{clean.left, clean.up, clean.dir, drawn.at}, eye, unused);
    return View::Drawn;
}

View EyeView(const Camera& clean, const std::optional<FrameTimes>& times, const std::string& held, Vec3& eye) {
    if (!held.empty()) {
        g->eye.Why(held.c_str());
        return HandBack(View::Held);
    }
    if (!g->on.load()) {
        g->eye.Why("first person is off");
        return HandBack(View::SwitchedOff);
    }
    if (!times) {
        g->eye.Why("the game did not hand over the frame's times");
        return HandBack(View::Held);
    }
    Head bone;
    const char* const unread = ReadHead(bone);
    // Read after the bone, so a pose is never kept under a tick before its own. It can be kept under the one after, read
    // just before the simulation posed it: HeadTicks::Take puts that right.
    const std::uint32_t tick = ReadAcquire(reinterpret_cast<const volatile LONG*>(g->tickCount));
    if (const char* why = unread) {
        g->eye.Why(why);
        return HandBack(View::Held);
    }
    const V3& head = bone.at;
    const double away = nd::Length(clean.pos - head);
#ifdef UHT_DEV_INPUT
    {
        static std::uint64_t lastMs = 0;
        const std::uint64_t now = GetTickCount64();
        if (now - lastMs >= 500) {
            lastMs = now;
            log::Line("probe: camera at (%.2f %.2f %.2f) heading %.1f pitch %.1f; head at (%.2f %.2f %.2f), %.2f m from the camera", clean.pos.x,
                      clean.pos.y, clean.pos.z, std::atan2(clean.dir.x, -clean.dir.z) * nd::kDegPerRad,
                      std::asin(clean.dir.y < -1 ? -1 : clean.dir.y > 1 ? 1 : clean.dir.y) * nd::kDegPerRad, head.x, head.y, head.z, away);
        }
    }
#endif
    const auto& o = g->firstPerson.eyeOffsetM;
    const V3 reading = head - bone.left * o[0] + bone.up * o[1] + bone.ahead * o[2];
    using Reading = HeadWatch::Reading;
    switch (g->watch.Read(*times, tick, {reading, bone.ahead}, away > uht::eye::kPlayersCameraM, uht::NowMs())) {
        case Reading::Followed:
            g->eye.Why(nullptr);
            return DrawHead(clean, *times, eye);
        case Reading::Carried:
            if (!g->saidPassedOver) {
                g->saidPassedOver = true;
                log::Line("first person: the head bone read (%.2f %.2f %.2f), %.2f m from the game's camera at (%.2f %.2f %.2f), facing a vector "
                          "%.3f long, at tick %u with the frame at %u; the eye carries on as it was moving unless readings like it last %.0f ms "
                          "(later ones are not logged)",
                          head.x, head.y, head.z, away, clean.pos.x, clean.pos.y, clean.pos.z, nd::Length(bone.ahead), tick, times->tick,
                          HeadWatch::kHeldMs);
            }
            return DrawHead(clean, *times, eye);
        case Reading::Distant: {
            char why[160];
            std::snprintf(why, sizeof why, "the game's camera is %.1f m from the player's head, so it is not the one that follows the player", away);
            g->eye.WhyOnce("the game's camera is ", why);
            return HandBack(View::Held);
        }
        case Reading::Torn:
            g->eye.Why("the head bone's facing has not read as a rotation's for a while");
            return HandBack(View::Held);
        case Reading::Apart:
            g->eye.Why("the frame's times do not go with the game's count of its ticks");
            return HandBack(View::Held);
    }
    throw std::logic_error("the head watch returned a reading the backend does not know");
}

}  // namespace

void Install(std::uintptr_t module, std::size_t size, const found::Player& player, std::uint32_t tickCount, const std::optional<found::Fades>& fades,
             const profile::FirstPerson& firstPerson) {
    g = new State();
    g->module = module;
    g->end = module + size;
    g->player = player;
    g->tickCount = reinterpret_cast<const std::uint32_t*>(module + tickCount);
    if (fades)
        for (const std::uint32_t rva : {fades->chimera, fades->decorator}) {
            auto* at = reinterpret_cast<std::uint8_t*>(module + rva);
            g->fades.emplace_back(at, *at);
        }
    g->firstPerson = firstPerson;
}

bool Installed() { return g != nullptr; }

bool Frame(const Camera& clean, const std::optional<FrameTimes>& times, double fovDeg, const std::string& held, Vec3& location, Rot& rotation) {
    Vec3 eye{};
    const View view = EyeView(clean, times, held, eye);
    const bool fromEye = g->eye.Step(uht::NowMs(), view, eye, fovDeg, location, rotation);
    if (fromEye != g->opaque) KeepOpaque(fromEye);
    return fromEye;
}

void KeepOutOfHead(const Vec3& unleaned, Vec3& location) {
    using Way = uht::flight::Flight::Way;
    const auto& flight = g->eye.Flight();
    const double share = flight.Going() != Way::None ? flight.Share() : g->eye.FromEye() ? 1.0 : 0.0;
    if (share <= 0) return;
    const V3 lean = nd::FromSharedDir({location.x - unleaned.x, location.y - unleaned.y, location.z - unleaned.z});
    const V3 kept = NoLeanBack(lean, g->ahead, share);
    const double stoppedCm = nd::Length(lean - kept);
    if (stoppedCm == 0) return;
    if (!g->saidStopped && stoppedCm >= kStopLoggedCm) {
        g->saidStopped = true;
        log::Line("first person: a lean back stopped %.1f cm short, at the eye, so the view stays out of the head (later stops are not logged)",
                  stoppedCm);
    }
    const nd::cu::FVector e = nd::ToSharedDir(kept);
    location = {unleaned.x + e.X, unleaned.y + e.Y, unleaned.z + e.Z};
}

void Release() {
    if (g && g->opaque) KeepOpaque(false);
}

void Toggle() {
    if (!g) return;
    const bool on = !g->on.load();
    g->on.store(on);
    log::Line("first person: switched %s", on ? "on" : "off");
}

}  // namespace uht::frostbite::fp
