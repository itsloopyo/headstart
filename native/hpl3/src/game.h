// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "discovery.h"
#include "frame.h"
#include "profile.h"

// The running game, through what discovery found: the engine's own script
// functions called natively, and the camera's members read and written in
// place. Game thread only.
namespace uht::hpl3 {

class Game {
public:
    explicit Game(const Discovery& d) : d_(d) {}

    std::uintptr_t Player() const;
    bool PlayerActive(std::uintptr_t player) const;
    bool Paused() const;
    std::uintptr_t Viewport() const;
    std::uintptr_t CurrentMap() const;
    std::uintptr_t PlayerCamera(std::uintptr_t player) const;
    std::uintptr_t ViewportCamera(std::uintptr_t viewport) const;

    CameraPose ReadPose(std::uintptr_t camera) const;
    // Writes the angles, or the rotation matrix while the camera draws through
    // it, and the position, then raises the bytes that make the camera rebuild
    // its matrices and frustums from them.
    void WritePose(std::uintptr_t camera, const CameraPose& pose) const;
    bool DrawsThroughMatrix(std::uintptr_t camera) const;
    double FovRadians(std::uintptr_t camera) const;
    // Whether WriteFov can put a FOV on the camera (cCamera::SetFOV's rebuild bytes were found).
    bool WritesFov() const { return !d_.camera.fovDirty.empty(); }
    // The vertical FOV in radians, and the bytes that rebuild the projection from it.
    void WriteFov(std::uintptr_t camera, double radians) const;
    double Aspect(std::uintptr_t camera) const;

    // The first solid body along `dir` (a unit vector) from `start`, in metres;
    // nothing when the line reaches `length` clear.
    struct Hit {
        double distance;
        float normal[3];
    };
    std::optional<Hit> ClosestBody(const double start[3], const double dir[3], double length) const;

    const Discovery& Found() const { return d_; }

private:
    Discovery d_;
};

// The cMatrixf (row-major, translation in the last column) at `offset` in `object`.
inline const float* MatrixAt(std::uintptr_t object, std::uint32_t offset) {
    return reinterpret_cast<const float*>(object + offset);
}

// The characters of a tString (MSVC's std::string) the game hands out a
// reference to, valid while the game leaves the string alone.
std::string_view TStringView(const void* s);

// A tString to hand the game by const reference: MSVC's std::string laid out
// over `text`'s characters, which must outlive it. The game only reads it.
class TStringArg {
public:
    explicit TStringArg(const std::string& text);
    const void* Get() const { return bytes_; }

private:
    alignas(8) unsigned char bytes_[32];
};

// An MSVC x64 object's class, as its RTTI type descriptor names it
// (".?AVcLightSpot@hpl@@"), read through the complete object locator that sits
// before its vtable.
std::string RttiClassName(std::uintptr_t object);
// The offset from that object to its base class `mangled`, the base's member
// displacement in the class hierarchy; none when the class has no such base.
std::optional<std::uint32_t> RttiBaseOffset(std::uintptr_t object, const std::string& mangled);

// A script function a profile path names: a zero-argument method of a root
// object, a zero-argument global, or a setting in the player's config file,
// returning a number or a bool; with "== <number>", whether it equals that.
class Getter {
public:
    // Throws, naming the path, when the game does not register it or it takes
    // arguments or returns something else.
    Getter(const Registry& registry, const Path& path);

    const Path& Of() const { return path_; }
    // The value, called on `object` (ignored for a global); nothing when the
    // object is null.
    std::optional<double> Read(std::uintptr_t object) const;

private:
    enum class Returns { Bool, Int32, UInt32, Int8, UInt8, Int16, UInt16, Int64, UInt64, Float, Double };
    std::optional<double> Value(std::uintptr_t object) const;
    Path path_;
    std::uintptr_t fn_ = 0;
    std::uintptr_t userConfig_ = 0;  // cLux GetUserConfig, for a config path
    Returns returns_ = Returns::Bool;
    bool method_ = true;
};

}  // namespace uht::hpl3
