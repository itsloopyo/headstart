// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <stdexcept>
#include <string>

#include "view_types.h"

// How a game lays out its view, against the shared frame the pose applier works
// in (view_types.h: centimetres, X forward, Y right, Z up; pitch up and yaw
// right positive, degrees). Each convention is a fixed change of
// axes, checked against the engine's own basis code in pdb_tests.cpp.
namespace uht::pdb {

enum class Convention {
    // Quake and its descendants (id Tech 2, Q2PRO, Source's AngleVectors):
    // x forward, y left, z up; angles [pitch down +, yaw left +, roll right +].
    Quake,
    // Cube 2 and Tesseract: yaw 0 faces +y, yaw and pitch turn right and up,
    // z up (shared/geom.h vec(yaw, pitch), engine/rendergl.cpp setcammatrix).
    Cube,
};

inline Convention ParseConvention(const std::string& name) {
    if (name == "quake") return Convention::Quake;
    if (name == "cube") return Convention::Cube;
    throw std::runtime_error("unknown view convention \"" + name + "\" (quake, cube)");
}

// A view as the game stores it: a position in its units, angles in its degrees.
struct GameView {
    double pos[3] = {};
    double pitch = 0, yaw = 0, roll = 0;
};

inline void ToUnreal(Convention c, const GameView& in, double cmPerUnit, Vec3& location, Rot& rotation) {
    switch (c) {
        case Convention::Quake:
            location = {in.pos[0] * cmPerUnit, -in.pos[1] * cmPerUnit, in.pos[2] * cmPerUnit};
            rotation = {-in.pitch, -in.yaw, in.roll};
            return;
        case Convention::Cube:
            location = {in.pos[1] * cmPerUnit, -in.pos[0] * cmPerUnit, in.pos[2] * cmPerUnit};
            rotation = {in.pitch, in.yaw, in.roll};
            return;
    }
}

inline GameView FromUnreal(Convention c, const Vec3& location, const Rot& rotation, double cmPerUnit) {
    GameView out;
    switch (c) {
        case Convention::Quake:
            out.pos[0] = location.x / cmPerUnit, out.pos[1] = -location.y / cmPerUnit, out.pos[2] = location.z / cmPerUnit;
            out.pitch = -rotation.pitch, out.yaw = -rotation.yaw, out.roll = rotation.roll;
            break;
        case Convention::Cube:
            out.pos[0] = -location.y / cmPerUnit, out.pos[1] = location.x / cmPerUnit, out.pos[2] = location.z / cmPerUnit;
            out.pitch = rotation.pitch, out.yaw = rotation.yaw, out.roll = rotation.roll;
            break;
    }
    return out;
}

}  // namespace uht::pdb
