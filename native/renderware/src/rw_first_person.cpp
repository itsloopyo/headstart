// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "rw_first_person.h"

#include <chrono>
#include <cmath>
#include <cstring>
#include <mutex>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/memory/safe_memory.h>

#include "memory.h"
#include "rw_live.h"

namespace uht::rw::first_person {
namespace {

namespace log = cameraunlock::logging;

// Slower than this the player stands still, and the body turns to the view.
constexpr double kStillMetresPerSecond = 0.3;
// How fast a still body turns to the view, and how far off it may stay.
constexpr double kTurnRadiansPerSecond = 300.0 * kPi / 180.0;
constexpr double kTurnDeadbandRadians = 0.5 * kPi / 180.0;
// A head read longer ago than this was not last frame's, so how far the
// player moved since says nothing about this frame's skeleton.
constexpr std::int64_t kPreviousFreshMs = 200;
// How long Face leaves the body alone after the game turned it itself.
constexpr std::int64_t kGameTurnsMs = 1000;
// The head goes once the camera is all but at the eye, and comes back as it leaves.
constexpr double kHeadGoesAt = 0.85;

void LogChange(std::string& last, const std::string& now, const char* doing) {
    if (now == last) return;
    if (now.empty())
        log::Line("first person: %s again", doing);
    else
        log::Line("first person: cannot %s: %s", doing, now.c_str());
    last = now;
}

double SteadyMs() {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

std::atomic<double (*)()> g_clock{SteadyMs};

std::int64_t NowMs() { return static_cast<std::int64_t>(std::floor(g_clock.load()())); }

double NowMsFine() { return g_clock.load()(); }

using FaceFn = void(__cdecl*)(std::uint32_t ped, std::int32_t gradually, float radians);

}  // namespace

void SetClock(double (*nowMs)()) { g_clock = nowMs ? nowMs : SteadyMs; }

V3 Heading(const CameraAxes& view) {
    const V3 ahead = Ground(view.forward);
    const V3 forward = Flat(ahead);
    if (Length(forward) > 1e-3) return Ground(Normalized(forward));
    const V3 up = Flat(Ground(view.up)) * (ahead.z < 0 ? 1.0 : -1.0);
    if (Length(up) > 1e-3) return Ground(Normalized(up));
    return Ground({0, 1, 0});
}

double HeadingRadians(const V3& along) {
    const V3 g = Ground(along);
    return std::atan2(-g.x, g.y);
}

double TurnToward(double from, double to, double most) {
    const double off = std::remainder(to - from, 2 * kPi);
    return from + std::fmax(-most, std::fmin(most, off));
}

V3 EyeAt(const V3& head, const CameraAxes& view, const double offsetM[3], double unitsPerMetre) {
    const V3 ahead = Ground(Heading(view));
    // Right of the heading with z up: the heading turned a quarter clockwise seen from above.
    const V3 right{ahead.y, -ahead.x, 0};
    return head + Ground(right * (offsetM[0] * unitsPerMetre)) + Ground(V3{0, 0, offsetM[1] * unitsPerMetre}) +
           Ground(ahead * (offsetM[2] * unitsPerMetre));
}

Affine TurnAboutZ(const Affine& a, double radians, const V3& pivot) {
    const double c = std::cos(radians), s = std::sin(radians);
    const auto turn = [c, s](const V3& v) { return V3{v.x * c - v.y * s, v.x * s + v.y * c, v.z}; };
    return {turn(a.x), turn(a.y), turn(a.z), pivot + turn(a.t - pivot)};
}

Affine Collapsed(const Affine& a) { return {{0, 0, 0}, {0, 0, 0}, {0, 0, 0}, a.t}; }

namespace {
double ClampPitch(double p) {
    const double limit = profile::kLookPitchLimitDeg * kPi / 180.0;
    return std::fmax(-limit, std::fmin(limit, p));
}
}  // namespace

Look LookAlong(const CameraAxes& view) {
    const double z = std::fmax(-1.0, std::fmin(1.0, Normalized(view.forward).z));
    return {HeadingRadians(Heading(view)), ClampPitch(std::asin(z))};
}

Look Turned(const Look& look, double dx, double dy, double degreesPerCount, bool invert) {
    const double perCount = degreesPerCount * kPi / 180.0;
    return {std::remainder(look.heading - dx * perCount, 2 * kPi), ClampPitch(look.pitch + (invert ? dy : -dy) * perCount)};
}

CameraAxes AxesOf(const Look& look, const V3& eye) {
    const double sh = std::sin(look.heading), ch = std::cos(look.heading), sp = std::sin(look.pitch), cp = std::cos(look.pitch);
    const V3 forward{-sh * cp, ch * cp, sp};
    const V3 right{ch, sh, 0};
    return {forward, Cross(right, forward), right, eye};
}

std::string WriteBehind(const profile::FirstPerson& s, const CameraAxes& view) {
    if (s.lookBehind.empty()) return {};
    const auto object = static_cast<std::uintptr_t>(live::Number(s.lookBehindObject).value_or(0));
    if (!object) return s.lookBehindObject + " holds no object";
    const std::optional<std::uint32_t> vtable = mem::Read<std::uint32_t>(object);
    if (!vtable || *vtable != live::Capture(s.lookBehindVtable))
        return s.lookBehindObject + " does not hold an object with the vtable " + s.lookBehindVtable;
    const double level = std::hypot(view.forward.x, view.forward.y);
    const float behind[2] = {static_cast<float>(-view.forward.x / level), static_cast<float>(-view.forward.y / level)};
    // All checked before any is written, so the game's camera never holds half the direction.
    for (const std::string& field : s.lookBehind) {
        const std::optional<std::uint32_t> offset = live::Capture(field);
        if (!offset || !cameraunlock::memory::RangeWritable(object + *offset, sizeof behind)) return field + " in " + s.lookBehindObject + " cannot be written";
    }
    for (const std::string& field : s.lookBehind)
        std::memcpy(reinterpret_cast<void*>(object + *live::Capture(field)), behind, sizeof behind);
    return {};
}

Player::Player(const profile::FirstPerson& section, double unitsPerMetre)
    : section_(section), unitsPerMetre_(unitsPerMetre), skeleton_(MakeSkeleton(section_)) {
    std::string when;
    for (const profile::Path& p : section_.onlyWhile) when += (when.empty() ? "" : " and ") + p.text;
    std::string out;
    for (const profile::Path& p : section_.outWhile) out += (out.empty() ? "" : " or ") + p.text;
    const char* head = section_.kind == profile::HeadKind::Packed  ? section_.head.c_str()
                       : section_.kind == profile::HeadKind::Frame ? section_.headFrame.c_str()
                                                                   : section_.clump.c_str();
    const char* body = !section_.face.empty() && !section_.turnBodyWhile.empty()
                           ? "turns to the view while the player stands still, and is drawn turned to it"
                       : !section_.face.empty()            ? "turns to the view while the player stands still"
                       : !section_.turnBodyWhile.empty() ? "is drawn turned to the view"
                                                         : "is left to the game";
    log::Line("first person: the eye sits %.2f m right, %.2f m up and %.2f m ahead of the head (%s), while %s%s%s; the body %s; %s at start",
              section_.eyeOffsetM[0], section_.eyeOffsetM[1], section_.eyeOffsetM[2], head, when.c_str(),
              out.empty() ? "" : ", out at the game's camera while ", out.c_str(), body, section_.startOn ? "on" : "off");
}

bool Player::Allowed() const { return live::AllTruthy(section_.onlyWhile); }

bool Player::Out() const { return live::AnyTruthy(section_.outWhile); }

bool Player::Position(V3& out) const {
    const std::uintptr_t at = live::AddressOf(section_.position);
    if (!at || !cameraunlock::memory::RangeReadable(at, 3 * sizeof(float))) return false;
    out = Load(reinterpret_cast<const float*>(at));
    return Finite(out);
}

bool Player::Eye(const CameraAxes& view, V3& eye) {
    V3 head{};
    const std::string why = skeleton_->Head(head);
    LogChange(eyeWhy_, why, "put the eye at the head");
    if (!why.empty()) return false;
    V3 now{};
    const bool havePosition = Position(now);
    const std::int64_t ms = NowMs();
    // The skeleton was posed for the last frame drawn, from where the player stood then.
    V3 moved{};
    if (havePosition && havePrevious_ && ms - previousAtMs_ <= kPreviousFreshMs) moved = now - previous_;
    havePrevious_ = havePosition;
    previous_ = now;
    previousAtMs_ = ms;
    eye = EyeAt(head + moved, view, section_.eyeOffsetM, unitsPerMetre_);
    return true;
}

bool Player::Dress(const CameraAxes& view, bool hide, double share) {
    if (dressed_) return true;
    double turn = 0;
    if (!section_.walk && !section_.turnBodyWhile.empty() && share > 0 && live::AllTruthy(section_.turnBodyWhile)) {
        double heading = 0;
        const std::string why = skeleton_->Body(heading);
        LogChange(turnWhy_, why, "turn the body to the view");
        if (why.empty()) {
            turn = std::remainder(HeadingRadians(Heading(view)) - heading, 2 * kPi) * share;
            if (!loggedTurned_ && std::fabs(turn) > 0.1) {
                loggedTurned_ = true;
                log::Line("first person: the body is drawn turned %.1f deg from its heading %.1f to the view", turn * 180.0 / kPi,
                          heading * 180.0 / kPi);
            }
        }
    }
    if (!hide && turn == 0) return false;
    const std::string why = skeleton_->Dress(hide, turn);
    LogChange(dressWhy_, why, hide ? "hide the player's head" : "turn the body to the view");
    dressed_ = why.empty();
    return dressed_;
}

void Player::Undress() {
    if (!dressed_) return;
    skeleton_->Undress();
    dressed_ = false;
}

void Player::Face(const CameraAxes& view, double seconds) {
    if (section_.face.empty()) return;
    V3 at{};
    if (!Position(at)) {
        haveStood_ = false;
        return;
    }
    const bool had = haveStood_;
    const V3 was = stood_;
    haveStood_ = true;
    stood_ = at;
    const bool wrote = wrote_;
    wrote_ = false;
    if (!had || !(seconds > 0)) return;
    const std::optional<double> heading = live::Number(section_.heading);
    if (!heading) return;
    const std::int64_t ms = NowMs();
    if (wrote && std::fabs(std::remainder(*heading - wroteHeading_, 2 * kPi)) > 1e-4) {
        gameTurnsUntilMs_ = ms + kGameTurnsMs;
        if (!loggedGameTurns_) {
            loggedGameTurns_ = true;
            log::Line("first person: the game turned the body from %.1f to %.1f deg itself; it is left to the game while it does", wroteHeading_ * 180.0 / kPi,
                      *heading * 180.0 / kPi);
        }
    }
    if (ms < gameTurnsUntilMs_) return;
    const double speed = Length(Flat(at - was)) / unitsPerMetre_ / seconds;
    if (speed >= kStillMetresPerSecond || live::AnyTruthy(section_.faceUnless)) return;
    const auto ped = static_cast<std::uint32_t>(live::Number(section_.player).value_or(0));
    if (!ped) return;
    const double want = HeadingRadians(Heading(view));
    if (std::fabs(std::remainder(want - *heading, 2 * kPi)) <= kTurnDeadbandRadians) return;
    const float to = static_cast<float>(std::remainder(TurnToward(*heading, want, kTurnRadiansPerSecond * seconds), 2 * kPi));
    if (!loggedFace_) {
        loggedFace_ = true;
        log::Line("first person: the body turns from heading %.1f to the view's %.1f deg while the player stands still", *heading * 180.0 / kPi,
                  want * 180.0 / kPi);
    }
    reinterpret_cast<FaceFn>(live::FunctionAddress(section_.face))(ped, 0, to);
    wrote_ = true;
    wroteHeading_ = to;
}

Switch::Switch(const profile::FirstPerson& section, double unitsPerMetre)
    : player_(section, unitsPerMetre), cmPerUnit_(100.0 / unitsPerMetre), on_(section.startOn) {}

void Switch::Flip() {
    const bool on = !on_.load();
    on_ = on;
    log::Line("hotkey: first person %s", on ? "on" : "off");
}

void Switch::StopLook() {
    if (looking_) log::Line("first person: the view turns as the game's camera does");
    looking_ = false;
}

void Switch::Hold(bool on) {
    const std::vector<profile::HeldValue>& hold = player_.Section().hold;
    const std::lock_guard<std::mutex> lock(holdLock_);
    atEye_.store(on);
    if (hold.empty() || on == !held_.empty()) return;
    if (!on) {
        for (std::size_t i = 0; i < hold.size(); ++i) {
            const std::uint8_t now = *held_[i].at;
            if (now == hold[i].set) {
                *held_[i].at = held_[i].before;
                if (!loggedPutBack_)
                    log::Line("first person: %s is back at %u", hold[i].value.c_str(),
                              static_cast<unsigned>(held_[i].before));
            } else if (!loggedKept_) {
                loggedKept_ = true;
                log::Line("first person: the game set %s to %u while it was held at %u; it stays there", hold[i].value.c_str(),
                          static_cast<unsigned>(now), static_cast<unsigned>(hold[i].set));
            }
        }
        loggedPutBack_ = true;
        held_.clear();
        return;
    }
    // All checked before any is set, so the game is never left with some of them.
    std::string why;
    std::vector<Held> found;
    for (const profile::HeldValue& h : hold) {
        const std::uintptr_t at = live::AddressOf(h.value);
        if (!at || !cameraunlock::memory::RangeWritable(at, 1)) {
            why = h.value + " cannot be written";
            break;
        }
        auto* value = reinterpret_cast<std::uint8_t*>(at);
        found.push_back({value, *value});
    }
    LogChange(holdWhy_, why, "hold the game's settings");
    if (!why.empty()) return;
    held_ = std::move(found);
    for (std::size_t i = 0; i < hold.size(); ++i) {
        *held_[i].at = hold[i].set;
        if (!loggedHold_)
            log::Line("first person: %s is held at %u while the eye is where the view is going (the game had it at %u)", hold[i].value.c_str(),
                      static_cast<unsigned>(hold[i].set), static_cast<unsigned>(held_[i].before));
    }
    loggedHold_ = true;
}

bool Switch::StepLook(const CameraAxes& game) {
    const profile::FirstPerson& s = player_.Section();
    if (s.lookX.empty()) return false;
    std::string why;
    for (const profile::Path& p : s.lookUnless)
        if (!live::Truth(p)) why = p.value + " cannot be read";
    if (!why.empty()) LogChange(lookWhy_, why, "turn the view with the mouse");
    if (!why.empty() || live::AnyTruthy(s.lookUnless)) {
        StopLook();
        return false;
    }
    if (!looking_) {
        look_ = LookAlong(game);
        looking_ = true;
        log::Line("first person: the mouse turns the view itself (%.3f deg a count%s%s), from heading %.1f and pitch %.1f", s.lookDegreesPerCount,
                  s.lookSensitivity.empty() ? "" : " times ", s.lookSensitivity.c_str(), look_.heading * 180.0 / kPi, look_.pitch * 180.0 / kPi);
        return true;
    }
    for (const profile::Path& p : s.lookStillWhile)
        if (why.empty() && !live::Truth(p)) why = p.value + " cannot be read";
    const bool still = why.empty() && live::AnyTruthy(s.lookStillWhile);
    const std::uintptr_t xAt = live::AddressOf(s.lookX), yAt = live::AddressOf(s.lookY);
    if (why.empty() && (!xAt || !yAt || !cameraunlock::memory::RangeWritable(xAt, 4) || !cameraunlock::memory::RangeWritable(yAt, 4))) why = s.lookX + " or " + s.lookY + " cannot be written";
    double sensitivity = 1.0;
    if (why.empty() && !s.lookSensitivity.empty()) {
        const std::optional<double> read = live::Number(s.lookSensitivity);
        if (!read || !(*read > 0) || !std::isfinite(*read)) why = s.lookSensitivity + " does not read as a sensitivity";
        else sensitivity = *read;
    }
    std::optional<bool> invert = false;
    if (why.empty() && s.lookInvert && !(invert = live::Truth(*s.lookInvert))) why = s.lookInvert->value + " cannot be read";
    LogChange(lookWhy_, why, "turn the view with the mouse");
    if (!why.empty() || still) return true;
    auto* x = reinterpret_cast<std::int32_t*>(xAt);
    auto* y = reinterpret_cast<std::int32_t*>(yAt);
    look_ = Turned(look_, *x, *y, s.lookDegreesPerCount * sensitivity, *invert);
    *x = 0;
    *y = 0;
    return true;
}

bool Switch::Steers(CameraAxes& clean) const {
    if (!steers_) return false;
    clean = AxesOf(look_, gameEye_);
    return true;
}

bool Switch::Frame(const CameraAxes& game, const std::string& held, double fov, Vec3& eye, Rot& rot) {
    using View = flight::Flight::View;
    View view = View::Held;
    V3 at{};
    view_ = game;
    if (!held.empty() || !(fov > 0) || !player_.Allowed()) {
        view = View::Held;
    } else if (!on_.load() || player_.Out()) {
        view = View::SwitchedOff;
        StopLook();
    } else {
        if (StepLook(game)) view_ = AxesOf(look_, game.eye);
        if (player_.Eye(view_, at)) view = View::Drawn;
    }
    const double now = NowMsFine();
    if (view == View::Held) {
        if (heldSinceMs_ == 0) heldSinceMs_ = now;
        if (now - heldSinceMs_ > profile::kLookHeldMs) StopLook();
    } else {
        heldSinceMs_ = 0;
    }
    if (view != View::Drawn) view_ = game;
    CameraAxes eyeAxes = view_;
    eyeAxes.eye = at;
    Vec3 eyeAt{};
    Rot eyeRot{};
    ToShared(eyeAxes, cmPerUnit_, eyeAt, eyeRot);
    const flight::Flight::Way was = flight_.Going();
    flight::Flown flown;
    const bool flying = flight_.Step(now, view, {eye, rot, fov}, {eyeAt, eyeRot, fov}, flown);
    if (flight_.Going() != was && flight_.Going() != flight::Flight::Way::None)
        log::Line(flight_.Going() == flight::Flight::Way::In ? "first person: the camera flies in to the eye"
                                                            : "first person: the camera flies out to the game's");
    const bool drawn = !flying && view == View::Drawn;
    if (drawn != fromEye_ && !flying) {
        fromEye_ = drawn;
        if (drawn)
            log::Line("first person: the game's camera is at %.2f %.2f %.2f, the eye at %.2f %.2f %.2f", game.eye.x, game.eye.y, game.eye.z, at.x,
                      at.y, at.z);
        log::Line(drawn ? "first person: the view is from the player's eyes" : "first person: the game's own view");
    }
    gameEye_ = game.eye;
    steers_ = drawn && looking_;
    moved_ = flying || drawn;
    eyeHeading_.store(static_cast<float>(HeadingRadians(Heading(view_))));
    Hold(view == View::Drawn);
    hideHead_ = drawn || (flying && flight_.At() >= kHeadGoesAt);
    share_ = drawn ? 1.0 : flying ? flight_.Share() : 0.0;
    if (drawn) {
        player_.Face(view_, facedAtMs_ > 0 ? (now - facedAtMs_) / 1000.0 : 0.0);
        facedAtMs_ = now;
    } else {
        facedAtMs_ = 0;
    }
    if (flying) {
        eye = flown.location;
        rot = flown.rotation;
    } else if (drawn) {
        eye = eyeAt;
        rot = eyeRot;
    }
    return moved_;
}

bool Switch::Dress() { return moved_ && player_.Dress(view_, hideHead_, share_); }

void Switch::Undress() { player_.Undress(); }

}  // namespace uht::rw::first_person
