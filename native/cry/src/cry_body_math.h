// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>

// Turning a camera-space body with the head (cry_body.h), in CryEngine's terms:
// a camera matrix is row-major 3x4 with columns right, forward, up and
// position; the body's offset from the eye is a Vec3 in the camera's own axes
// (right, forward, up). After prey-headtracking
// src/PreyHeadTracking/mods/CryEngineCamera.cpp EntityRenderDetour, which turns
// both by the head's rotation: the offset so the body swings about the eye, the
// world matrix so it faces the same way.
namespace uht::cry::body {

// Below this the offset is a frame the game has not written yet, which reads
// as zeroes (CryEngineCamera.cpp kBodyOriginFloorMetres).
inline constexpr float kUnwrittenM = 0.20f;

// Whether the body turns with the head, judged by how far below the eye its
// origin hangs: it starts below `nearM`, stops beyond `farM`, and in between
// keeps what it had. In Prey the space suit hangs 0.46 m below the eye in the
// airlock and 0.69 m floating outside, and the body on foot 1.00 m crouched
// and 1.70 m standing (CryEngineCamera.cpp:78-98).
inline bool Turns(bool was, float belowM, float nearM, float farM) {
    if (!(belowM > kUnwrittenM)) return was;
    if (belowM < nearM) return true;
    if (belowM > farM) return false;
    return was;
}

inline float Length(const float v[3]) { return std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); }

// The head's turn as one 3x3 matrix in world axes, tracked * clean^T, so that
// it takes each clean camera axis to the tracked one.
inline void HeadTurn(const float clean[12], const float tracked[12], float out[9]) {
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) {
            float s = 0;
            for (int k = 0; k < 3; ++k) s += tracked[i * 4 + k] * clean[j * 4 + k];
            out[i * 3 + j] = s;
        }
}

// The offset turned by the head, still in the clean camera's axes: laid out
// along the tracked axes, then read back along the clean ones. The lean needs
// nothing here: the engine resolves the offset against the camera it draws
// through, so a head that has moved carries the body already.
inline void TurnOffset(const float clean[12], const float tracked[12], const float in[3], float out[3]) {
    float world[3];
    for (int i = 0; i < 3; ++i) world[i] = tracked[i * 4] * in[0] + tracked[i * 4 + 1] * in[1] + tracked[i * 4 + 2] * in[2];
    for (int j = 0; j < 3; ++j) out[j] = clean[j] * world[0] + clean[4 + j] * world[1] + clean[8 + j] * world[2];
}

// The world matrix's axes turned by the head; its position stays.
inline void TurnWorld(const float turn[9], const float in[12], float out[12]) {
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j)
            out[i * 4 + j] = turn[i * 3] * in[j] + turn[i * 3 + 1] * in[4 + j] + turn[i * 3 + 2] * in[8 + j];
        out[i * 4 + 3] = in[i * 4 + 3];
    }
}

}  // namespace uht::cry::body
