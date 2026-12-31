// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "vr_calls.h"

#include <array>
#include <cstdint>
#include <exception>

#include <cameraunlock/logging/file_log.h>

#include "unity_vr_frames.h"

namespace uht::unity::vr_calls {
namespace {

namespace frames = vr_frames;
namespace log = cameraunlock::logging;

// A managed bool arrives as one byte, and nobody in Mono catches an exception of ours.

// Whether the game draws with something a headset gets its pictures from.
std::uint8_t Start(IUnknown* texture, std::uint8_t linear, std::uint8_t alphaSquared) {
    try {
        frames::Start(texture, linear != 0, alphaSquared != 0);
        return 1;
    } catch (const std::exception& e) {
        log::Line("vr: %s", e.what());
        return 0;
    }
}

int Look(std::uint8_t next, std::uint8_t centred, frames::Seen* seen) { return frames::Look(next != 0, centred != 0, seen); }

void RaisedBy(float metres) { frames::RaisedBy(metres); }

void LevelOf(const Quaternion* camera, const Vector3* up, int hasAim, Quaternion* level) { *level = frames::Body(*camera, *up, hasAim != 0); }

void Stand(int ground, const Quaternion* turned) { frames::Stand(ground, *turned); }

void Place(int eye, const Vector3* from, const Quaternion* level, const Vector3* lean, float scale, Placed* placed) {
    *placed = frames::Place(eye, *from, *level, *lean, scale);
}

void Projection(int eye, float nearPlane, float farPlane, std::array<float, 16>* matrix) { *matrix = frames::Projection(eye, nearPlane, farPlane); }

float FieldOfView(int eye, float aspect) { return frames::FieldOfView(eye, aspect); }

void SightOf(std::uint8_t hud, const Vector3* from, const Quaternion* level, float scale, float aspect, Sight* sight) {
    *sight = frames::SightOf(hud != 0, *from, *level, scale, aspect);
}

void CanvasOnPanelFor(const Vector3* eye, const Vector3* from, const Quaternion* level, float scale, float reach, float across, OnPanel* to) {
    *to = frames::CanvasOnPanel(*eye, *from, *level, scale, reach, across);
}

void LensOf(const vr::Edges* edges, float nearPlane, float farPlane, std::array<float, 16>* matrix) { *matrix = vr::Projection(*edges, nearPlane, farPlane); }

float GlassField(float field, std::uint8_t through, std::uint8_t aiming, float setting) {
    return frames::GlassField(field, through != 0, aiming != 0, setting);
}

int GlassPixels() { return frames::GlassPixels(); }

void Magnify(IUnknown* picture, const Quaternion* clean, const Vector3* aim) { frames::Magnify(picture, *clean, *aim); }

void* Events() { return reinterpret_cast<void*>(frames::Events()); }

int World(IUnknown* left, IUnknown* right, std::uint8_t aimed, const Vector3* aim) { return frames::World(left, right, aimed != 0, *aim); }

int Flat() { return frames::Flat(); }

int End() { return frames::End(); }

// Null, with the reason in the log, when Direct3D refuses it.
void* MakeGlass12(ID3D12Resource* like, int size) {
    try {
        return frames::MakeGlass12(like, size);
    } catch (const std::exception& e) {
        log::Line("vr: %s", e.what());
        return nullptr;
    }
}

void* MakeEyes12(ID3D12Resource* like, int width, int height) {
    try {
        return frames::MakeEyes12(like, width, height);
    } catch (const std::exception& e) {
        log::Line("vr: %s", e.what());
        return nullptr;
    }
}

void FreeEyes12() { frames::FreeEyes12(); }

void FreeGlass12() { frames::FreeGlass12(); }

}  // namespace

void Register(const mono::Api& api) {
    api.add_internal_call("UniversalHeadTracking.Unity.Vr::Start", reinterpret_cast<const void*>(&Start));
    api.add_internal_call("UniversalHeadTracking.Unity.Vr::Look", reinterpret_cast<const void*>(&Look));
    api.add_internal_call("UniversalHeadTracking.Unity.Vr::RaisedBy", reinterpret_cast<const void*>(&RaisedBy));
    api.add_internal_call("UniversalHeadTracking.Unity.Vr::LevelOf", reinterpret_cast<const void*>(&LevelOf));
    api.add_internal_call("UniversalHeadTracking.Unity.Vr::Stand", reinterpret_cast<const void*>(&Stand));
    api.add_internal_call("UniversalHeadTracking.Unity.Vr::Place", reinterpret_cast<const void*>(&Place));
    api.add_internal_call("UniversalHeadTracking.Unity.Vr::Projection", reinterpret_cast<const void*>(&Projection));
    api.add_internal_call("UniversalHeadTracking.Unity.Vr::FieldOfView", reinterpret_cast<const void*>(&FieldOfView));
    api.add_internal_call("UniversalHeadTracking.Unity.Vr::SightOf", reinterpret_cast<const void*>(&SightOf));
    api.add_internal_call("UniversalHeadTracking.Unity.Vr::CanvasOnPanel", reinterpret_cast<const void*>(&CanvasOnPanelFor));
    api.add_internal_call("UniversalHeadTracking.Unity.Vr::LensOf", reinterpret_cast<const void*>(&LensOf));
    api.add_internal_call("UniversalHeadTracking.Unity.Vr::GlassField", reinterpret_cast<const void*>(&GlassField));
    api.add_internal_call("UniversalHeadTracking.Unity.Vr::GlassPixels", reinterpret_cast<const void*>(&GlassPixels));
    api.add_internal_call("UniversalHeadTracking.Unity.Vr::Magnify", reinterpret_cast<const void*>(&Magnify));
    api.add_internal_call("UniversalHeadTracking.Unity.Vr::Events", reinterpret_cast<const void*>(&Events));
    api.add_internal_call("UniversalHeadTracking.Unity.Vr::World", reinterpret_cast<const void*>(&World));
    api.add_internal_call("UniversalHeadTracking.Unity.Vr::Flat", reinterpret_cast<const void*>(&Flat));
    api.add_internal_call("UniversalHeadTracking.Unity.Vr::End", reinterpret_cast<const void*>(&End));
    api.add_internal_call("UniversalHeadTracking.Unity.EyePictures::MakeEyes12", reinterpret_cast<const void*>(&MakeEyes12));
    api.add_internal_call("UniversalHeadTracking.Unity.EyePictures::FreeEyes12", reinterpret_cast<const void*>(&FreeEyes12));
    api.add_internal_call("UniversalHeadTracking.Unity.EyePictures::MakeGlass12", reinterpret_cast<const void*>(&MakeGlass12));
    api.add_internal_call("UniversalHeadTracking.Unity.EyePictures::FreeGlass12", reinterpret_cast<const void*>(&FreeGlass12));
}

}  // namespace uht::unity::vr_calls
