// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "iv_first_person.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include <cameraunlock/logging/file_log.h>

#include "iv_game.h"
#include "steady_clock.h"

namespace uht::rage::iv::first_person {
namespace {

namespace log = ::cameraunlock::logging;

// __thiscall(CPed*, float* out, int tag), reached as __fastcall with edx unused.
using BoneMatrix = unsigned(__fastcall*)(void* ped, void* edx, float* out, int tag);

// The game camera's heading, level: right and ahead in the world (Z up,
// right x ahead = up, camera_matrix.h).
void Level(const float camera[kMatrixFloats], float right[3], float ahead[3]) {
    const float len = std::sqrt(camera[0] * camera[0] + camera[1] * camera[1]);
    right[0] = camera[0] / len;
    right[1] = camera[1] / len;
    right[2] = 0.0f;
    ahead[0] = -right[1];
    ahead[1] = right[0];
    ahead[2] = 0.0f;
}

// Longer than this since the eye was drawn, and the view's heading is not this frame's.
constexpr double kHeadingFreshMs = 500.0;
// A frame's ride this far or more is logged once, so a log shows which frame the head bone belongs to.
constexpr float kCarryLoggedM = 0.2f;

}  // namespace

void CarryAlong(const float was[kMatrixFloats], const float now[kMatrixFloats], float point[3]) {
    const float d[3] = {point[0] - was[12], point[1] - was[13], point[2] - was[14]};
    float local[3];
    for (int r = 0; r < 3; ++r) local[r] = d[0] * was[r * 4] + d[1] * was[r * 4 + 1] + d[2] * was[r * 4 + 2];
    for (int i = 0; i < 3; ++i) point[i] = now[12 + i] + local[0] * now[i] + local[1] * now[4 + i] + local[2] * now[8 + i];
}

float HeadingOf(const float camera[kMatrixFloats]) { return std::atan2(camera[1], camera[0]); }

void EyeAt(const float camera[kMatrixFloats], const float head[3], const double offsetM[3], float out[3]) {
    float right[3], ahead[3];
    Level(camera, right, ahead);
    for (int i = 0; i < 3; ++i)
        out[i] = static_cast<float>(head[i] + right[i] * offsetM[0] + ahead[i] * offsetM[2]);
    out[2] += static_cast<float>(offsetM[1]);
}

Switch::Switch(const profile::FirstPerson& section, const Game& game)
    : section_(section), game_(game), on_(section.startOn) {}

void Switch::Flip() {
    const bool now = !on_.load();
    on_ = now;
    log::Line("first person: %s (the first-person key)", now ? "on" : "off");
}

void Switch::Reset() {
    flight_ = flight::Flight{};
    carrier_ = nullptr;
    nearClip_ = 0.0f;
    drawnAtMs_ = 0.0;
}

std::optional<float> Switch::BodyHeading() const {
    const double at = drawnAtMs_.load();
    if (at == 0.0 || NowMs() - at > kHeadingFreshMs) return std::nullopt;
    return heading_.load();
}

void Switch::KeepOut(const float head[3], const float ahead[3], float eye[3]) const {
    const float nearM = static_cast<float>(section_.nearClipM);
    const float reach[3] = {eye[0] + ahead[0] * nearM, eye[1] + ahead[1] * nearM, eye[2] + ahead[2] * nearM};
    float hit;
    if (!game_.trace(head, reach, hit)) return;
    const float off[3] = {eye[0] - head[0], eye[1] - head[1], eye[2] - head[2]};
    const float length = std::sqrt(off[0] * off[0] + off[1] * off[1] + off[2] * off[2]);
    const float keep = std::min(1.0f, std::max(0.0f, hit - nearM) / length);
    for (int i = 0; i < 3; ++i) eye[i] = head[i] + off[i] * keep;
}

void* Switch::Carried(float matrix[kMatrixFloats]) const {
    if (!game_.carrier) return nullptr;
    void* entity = game_.carrier();
    if (!entity) return nullptr;
    const float* at;
    std::memcpy(&at, static_cast<const std::uint8_t*>(entity) + game_.entityMatrix, sizeof(at));
    if (!at) return nullptr;
    std::memcpy(matrix, at, kMatrixFloats * sizeof(float));
    return entity;
}

void Switch::NoteCarry(const float now[kMatrixFloats], const float bone[3]) {
    const float moved[3] = {now[12] - carrierAt_[12], now[13] - carrierAt_[13], now[14] - carrierAt_[14]};
    const float m = std::sqrt(moved[0] * moved[0] + moved[1] * moved[1] + moved[2] * moved[2]);
    if (carryLogged_ || m < kCarryLoggedM) return;
    carryLogged_ = true;
    const auto local = [&bone](const float* at, float out[3]) {
        const float d[3] = {bone[0] - at[12], bone[1] - at[13], bone[2] - at[14]};
        for (int r = 0; r < 3; ++r) out[r] = d[0] * at[r * 4] + d[1] * at[r * 4 + 1] + d[2] * at[r * 4 + 2];
    };
    float was[3], is[3];
    local(carrierAt_, was);
    local(now, is);
    log::Line("first person: the ride moved %.2f m in a frame; the head bone read sits at %.2f %.2f %.2f m (right, "
              "ahead, up) of where it was last frame and %.2f %.2f %.2f m of where it is now",
              m, was[0], was[1], was[2], is[0], is[1], is[2]);
}

void Switch::Blocked(float head[3], std::string& why) const {
    why.clear();
    if (game_.cameraRoot) {
        void* root = CameraRoot(game_.cameraRoot);
        if (!root) {
            why = "the game has no camera yet";
            return;
        }
        for (void* cam = root; cam; cam = DrawnChild(game_.links, cam)) {
            const std::uint32_t type = CameraType(game_.links, cam);
            if (std::find(section_.yieldTo.begin(), section_.yieldTo.end(), type) != section_.yieldTo.end()) {
                why.append("the game draws its own camera of type ").append(std::to_string(type));
                return;
            }
        }
        const bool player = std::any_of(section_.drawUnder.begin(), section_.drawUnder.end(),
                                        [&](std::uint32_t type) { return HasCamera(game_.cameraFind, root, type); });
        if (!player) {
            why = "no camera that follows the player is up";
            return;
        }
    }
    for (const auto& [name, handler] : game_.yieldWhile) {
        if (game_.read(handler)) {
            why.append(name).append(" reads true");
            return;
        }
    }
    void* ped = PlayerPed(game_.playerPed);
    if (!ped) {
        why = "there is no player";
        return;
    }
    alignas(16) float m[kMatrixFloats] = {};
    reinterpret_cast<BoneMatrix>(game_.boneMatrix)(ped, nullptr, m, static_cast<int>(section_.headBone));
    if (!std::isfinite(m[12]) || !std::isfinite(m[13]) || !std::isfinite(m[14])) {
        why = "the player's head bone reads no position";
        return;
    }
    head[0] = m[12];
    head[1] = m[13];
    head[2] = m[14];
}

void Switch::Note(std::string_view why) {
    if (why == lastWhy_) return;
    lastWhy_ = why;
    if (why.empty()) log::Line("first person: the view is at the player's eye");
    else log::Line("first person: the game's camera, since %.*s", static_cast<int>(why.size()), why.data());
}

bool Switch::Frame(const float clean[kMatrixFloats], const std::string& held, double fovDeg, SharedView& view) {
    const SharedView game = FromMatrix(clean);
    flight::Flight::View state = flight::Flight::View::SwitchedOff;
    SharedView eyeView = game;
    alignas(16) float carriedAt[kMatrixFloats];
    void* const carried = Carried(carriedAt);
    if (on_.load()) {
        float head[3];
        if (held.empty()) Blocked(head, blocked_);
        const std::string& why = held.empty() ? blocked_ : held;
        if (why.empty()) {
            if (carried && carried == carrier_) {
                const float bone[3] = {head[0], head[1], head[2]};
                CarryAlong(carrierAt_, carriedAt, head);
                NoteCarry(carriedAt, bone);
            }
            alignas(16) float eye[kMatrixFloats];
            std::memcpy(eye, clean, sizeof(eye));
            EyeAt(clean, head, section_.eyeM, eye + 12);
            if (game_.trace) {
                float right[3], ahead[3];
                Level(clean, right, ahead);
                KeepOut(head, ahead, eye + 12);
            }
            eyeView = FromMatrix(eye);
            state = flight::Flight::View::Drawn;
        } else {
            state = flight::Flight::View::Held;
        }
        Note(why);
    } else {
        Note("first person is off");
    }
    carrier_ = carried;
    if (carried) std::memcpy(carrierAt_, carriedAt, sizeof(carrierAt_));
    if (state == flight::Flight::View::Drawn) {
        heading_ = HeadingOf(clean);
        drawnAtMs_ = NowMs();
    } else {
        drawnAtMs_ = 0.0;
    }
    const flight::Flown from{game.location, game.rotation, fovDeg};
    const flight::Flown to{eyeView.location, eyeView.rotation, fovDeg};
    flight::Flown flown;
    const bool flying = flight_.Step(NowMs(), state, from, to, flown);
    const bool moved = flying || state == flight::Flight::View::Drawn;
    if (flying) view = {flown.location, flown.rotation};
    else view = moved ? eyeView : game;
    nearClip_ = moved ? static_cast<float>(section_.nearClipM) : 0.0f;
    return moved;
}

}  // namespace uht::rage::iv::first_person
