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
#include <cameraunlock/logging/log_limit.h>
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
// How long the head bone may read far from the game's camera before the view goes back to that camera.
constexpr double kFarHeldMs = 250;
// The time constant of the followed eye's pull toward each reading (State::followed), and how long without a reading
// starts it afresh. At 60 frames a second and a 1.5 m/s walk, a reading a frame ahead every other frame moves the
// eye 0 and 5 cm a frame by turns; followed at 30 ms, 1.9 to 3.1 cm, and a stop from that walk carries the eye about
// 2 cm on before it settles back.
constexpr double kFollowMs = 30;
constexpr double kFollowAfreshMs = 250;
// A near reading further than this from where the followed eye was going, or whose facing is not one long to within
// kUnitSlack, is held like a far one: neither a walk nor a turn of the head moves the bone that far in a frame.
constexpr double kJumpM = 0.3;
constexpr double kUnitSlack = 1e-3;
// Lean stops shorter than this are not logged.
constexpr double kStopLoggedCm = 0.1;
// How the readings came while the frame was drawn from the eye is logged this often, a few times a session: how far
// apart in time, and while the head moved, how far it moved a reading and how much that step changed from one
// reading to the next. A head read in step with the frame drawn walks in even steps; one read a frame ahead now and
// then steps by none and by two frames' walk by turns.
constexpr double kReadingsReportMs = 10000;
constexpr double kMovingM = 0.002;

enum class Read { Ok, NoContext, NoManager, NoPlayer, NoCharacter, NoAnimatable, NoBone, Fault };

struct State {
    std::uintptr_t module = 0, end = 0;
    found::Player player;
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
    // Since when the head bone has read far from the game's camera (0 while it reads near). Run g1 (2026-11-25) saw
    // single frames, a few a minute in play, where the head read about 74 m away, near the world's origin, while the
    // camera stayed behind the player; each cut to the game's camera and back.
    double farSinceMs = 0;
    bool saidPassedOver = false;
    // The eye in the world, followed through the readings, and when it was last read. The head bone is read on
    // the render's job threads, with nothing ordering the read after the game's animation of the frame drawn; the
    // far readings above, where the head reads near the world's origin for one frame, look like its pose read while
    // it is being written. So a reading may be of the frame being drawn or of the one after, and an eye taken
    // straight from it would jump by a frame's walk against the body and gun drawn. Not yet seen in a run.
    Followed followed{};
    bool haveEye = false;
    double followedMs = 0;
    // The smoothed time from one reading to the next (NextFrameMs), 0 until the first gap after the eye starts afresh;
    // the eye steps by whole numbers of it (StepMs).
    double frameMs = 0;
    // How the readings came since the last report (kReadingsReportMs).
    struct Readings {
        double sinceMs = 0;
        unsigned gaps = 0, moving = 0;
        double gapSum = 0, gapSquares = 0, stepSum = 0, changeSum = 0;
        V3 last{};
        double lastStep = -1;
        // A reading was passed over (held) since the last one counted, so the next is not a step from it.
        bool held = false;
    } readings;
    log::LogLimit readingsLogged{6};
    // The way the head faced at the last reading, in the world, for KeepOutOfHead.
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

// Counts a reading the eye followed, `gapMs` after the one before, and logs how they came every kReadingsReportMs.
void NoteReading(const V3& reading, double gapMs, double now) {
    auto& r = g->readings;
    if (!r.sinceMs) {
        r.sinceMs = now;
        r.last = reading;
        return;
    }
    if (r.held) {
        r.held = false;
        r.last = reading;
        r.lastStep = -1;
        return;
    }
    ++r.gaps;
    r.gapSum += gapMs;
    r.gapSquares += gapMs * gapMs;
    const double step = nd::Length(reading - r.last);
    r.last = reading;
    if (step >= kMovingM && r.lastStep >= kMovingM) {
        ++r.moving;
        r.stepSum += step;
        r.changeSum += std::fabs(step - r.lastStep);
    }
    r.lastStep = step;
    if (now - r.sinceMs < kReadingsReportMs) return;
    const double meanGap = r.gapSum / r.gaps;
    const double spread = std::sqrt(std::fmax(0.0, r.gapSquares / r.gaps - meanGap * meanGap));
    if (const char* tail = g->readingsLogged.Take()) {
        if (r.moving)
            log::Line("first person: %u head readings in %.0f ms, %.1f ms apart (spread %.1f ms), the eye stepped by %.1f ms; in %u of them the head "
                      "moved, %.2f cm a reading on average, and the step changed by %.2f cm from one reading to the next%s",
                      r.gaps, now - r.sinceMs, meanGap, spread, g->frameMs, r.moving, r.stepSum / r.moving * 100, r.changeSum / r.moving * 100, tail);
        else
            log::Line("first person: %u head readings in %.0f ms, %.1f ms apart (spread %.1f ms), the eye stepped by %.1f ms; the head did not move%s",
                      r.gaps, now - r.sinceMs, meanGap, spread, g->frameMs, tail);
    }
    r = {};
    r.sinceMs = now;
    r.last = reading;
}

using View = uht::flight::Flight::View;

// Every return that hands the view back forgets the last eye, so a later reading far from the camera is never covered
// by an eye from before the hand-back, and the next eye is not smoothed from it.
View HandBack(View view) {
    g->haveEye = false;
    g->farSinceMs = 0;
    return view;
}

// The eye in the shared frame, at `at` in the world.
void DrawEye(const Camera& clean, const V3& at, Vec3& eye) {
    Rot unused{};
    nd::ToShared(Camera{clean.left, clean.up, clean.dir, at}, eye, unused);
}

View EyeView(const Camera& clean, const std::string& held, Vec3& eye) {
    if (!held.empty()) {
        g->eye.Why(held.c_str());
        return HandBack(View::Held);
    }
    if (!g->on.load()) {
        g->eye.Why("first person is off");
        return HandBack(View::SwitchedOff);
    }
    Head bone;
    if (const char* why = ReadHead(bone)) {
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
    const double now = uht::NowMs();
    const auto& o = g->firstPerson.eyeOffsetM;
    const V3 reading = head - bone.left * o[0] + bone.up * o[1] + bone.ahead * o[2];
    const bool afresh = !g->haveEye || now - g->followedMs >= kFollowAfreshMs;
    const double gapMs = now - g->followedMs;
    const double frameMs = NextFrameMs(g->frameMs, gapMs);
    const double stepMs = StepMs(frameMs, gapMs);
    // Where the eye goes from the last reading, the frames since it on.
    const V3 going = g->followed.at + g->followed.velocity * stepMs;
    const bool distant = away > uht::eye::kPlayersCameraM;
    // The getter's rows are a rotation's (run f1 read them), so a facing that is not one long was read torn.
    const bool torn = std::fabs(nd::Length(bone.ahead) - 1.0) > kUnitSlack;
    const bool jumped = !afresh && nd::Length(reading - going) > kJumpM;
    if (distant || torn || jumped) {
        if (!g->farSinceMs) g->farSinceMs = now;
        if (!afresh && now - g->farSinceMs < kFarHeldMs) {
            if (!g->saidPassedOver) {
                g->saidPassedOver = true;
                log::Line("first person: the head bone read (%.2f %.2f %.2f), %.2f m from the game's camera at (%.2f %.2f %.2f) and %.2f m from where "
                          "the eye was going, facing a vector %.3f long; the eye carries on as it was moving unless readings like it last %.0f ms "
                          "(later ones are not logged)",
                          head.x, head.y, head.z, away, clean.pos.x, clean.pos.y, clean.pos.z, nd::Length(reading - going), nd::Length(bone.ahead),
                          kFarHeldMs);
            }
            g->followed.at = going;
            g->followedMs = now;
            g->readings.held = true;
            DrawEye(clean, g->followed.at, eye);
            return View::Drawn;
        }
        if (distant) {
            char why[160];
            std::snprintf(why, sizeof why, "the game's camera is %.1f m from the player's head, so it is not the one that follows the player", away);
            g->eye.WhyOnce("the game's camera is ", why);
            return HandBack(View::Held);
        }
        if (torn) {
            g->eye.Why("the head bone's facing has not read as a rotation's for a while");
            return HandBack(View::Held);
        }
    }
    g->farSinceMs = 0;
    g->eye.Why(nullptr);
    if (afresh || jumped) {
        // A jump that lasted past the hold is where the head now is (a teleport, a cut): the eye starts afresh there.
        g->followed = Followed{reading, {}};
        g->frameMs = 0;
        g->readings = {};
    } else {
        g->frameMs = frameMs;
        g->followed = Follow(g->followed, reading, stepMs, kFollowMs);
        NoteReading(reading, gapMs, now);
    }
    g->followedMs = now;
    g->haveEye = true;
    g->ahead = bone.ahead;
    DrawEye(clean, g->followed.at, eye);
    return View::Drawn;
}

}  // namespace

void Install(std::uintptr_t module, std::size_t size, const found::Player& player, const std::optional<found::Fades>& fades,
             const profile::FirstPerson& firstPerson) {
    g = new State();
    g->module = module;
    g->end = module + size;
    g->player = player;
    if (fades)
        for (const std::uint32_t rva : {fades->chimera, fades->decorator}) {
            auto* at = reinterpret_cast<std::uint8_t*>(module + rva);
            g->fades.emplace_back(at, *at);
        }
    g->firstPerson = firstPerson;
}

bool Installed() { return g != nullptr; }

bool Frame(const Camera& clean, double fovDeg, const std::string& held, Vec3& location, Rot& rotation) {
    Vec3 eye{};
    const View view = EyeView(clean, held, eye);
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
