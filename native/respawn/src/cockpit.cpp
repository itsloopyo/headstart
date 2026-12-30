// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "cockpit.h"

#include <cstring>

#include "view_setup.h"

namespace uht::respawn {
namespace {

constexpr std::size_t kVectorBytes = 3 * sizeof(float);

}  // namespace

void TurnCockpit(const FramePose& frame, Vec3& origin, Rot& angles) {
    source::CarryPose(frame.cleanOrigin, frame.cleanAngles, frame.cleanOrigin, frame.posedAngles, origin, angles);
}

void TurnCockpitInside(const Vec3& eye, const Rot& aim, const Rot& head, Vec3& origin, Rot& angles) {
    angles.pitch = 0;
    source::CarryPose(eye, {0, aim.yaw, aim.roll}, eye, head, origin, angles);
}

void CockpitPlacement::Place(std::uint8_t* setup, const std::optional<FramePose>& frame) {
    PutBack(setup);
    if (frame) Put(setup, [&](Vec3& origin, Rot& angles) { TurnCockpit(*frame, origin, angles); });
}

void CockpitPlacement::PlaceInside(std::uint8_t* setup, const Vec3& eye, const Rot& aim, const Rot& head) {
    PutBack(setup);
    Put(setup, [&](Vec3& origin, Rot& angles) { TurnCockpitInside(eye, aim, head, origin, angles); });
}

void CockpitPlacement::PutBack(std::uint8_t* setup) {
    if (last_ && last_->setup == setup && Read(setup) == last_->turned) Write(setup, last_->clean);
    last_.reset();
}

template <typename Turn>
void CockpitPlacement::Put(std::uint8_t* setup, const Turn& turn) {
    const Bytes clean = Read(setup);
    float f[6];
    static_assert(sizeof(f) == sizeof(Bytes));
    std::memcpy(f, clean.data(), sizeof(f));
    Vec3 origin{f[0], f[1], f[2]};
    Rot angles{f[3], f[4], f[5]};
    turn(origin, angles);
    const float t[6] = {static_cast<float>(origin.x),     static_cast<float>(origin.y),   static_cast<float>(origin.z),
                        static_cast<float>(angles.pitch), static_cast<float>(angles.yaw), static_cast<float>(angles.roll)};
    Bytes turned;
    std::memcpy(turned.data(), t, sizeof(t));
    Write(setup, turned);
    last_ = Turned{setup, clean, turned};
}

bool CockpitPlacement::Unturn(std::uint8_t* setup) const {
    if (!last_ || Read(setup) != last_->turned) return false;
    Write(setup, last_->clean);
    return true;
}

CockpitPlacement::Bytes CockpitPlacement::Read(const std::uint8_t* setup) const {
    Bytes b;
    std::memcpy(b.data(), setup + at_.origin, kVectorBytes);
    std::memcpy(b.data() + kVectorBytes, setup + at_.angles, kVectorBytes);
    return b;
}

void CockpitPlacement::Write(std::uint8_t* setup, const Bytes& bytes) const {
    std::memcpy(setup + at_.origin, bytes.data(), kVectorBytes);
    std::memcpy(setup + at_.angles, bytes.data() + kVectorBytes, kVectorBytes);
}

}  // namespace uht::respawn
