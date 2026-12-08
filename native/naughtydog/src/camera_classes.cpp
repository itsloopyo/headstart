// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "camera_classes.h"

#include <stdexcept>

namespace uht::nd::view {
namespace {

// Cameras that are not the player's: cutscenes and other animated cameras (photo mode among them), the
// death cameras, and the engine's cinematic, spline and debug cameras.
constexpr const char* kNotThePlayers[] = {"CameraControlAnimated", "Death", "CameraControlCinema", "CameraControlSpline",
                                          "CameraControlScreenShot", "CameraControlModelViewer", "CameraControlRewind",
                                          "CameraControlSnorricam", "CameraControlManual"};

}  // namespace

std::string CameraName(Top top, std::uint64_t classes) {
    switch (top) {
        case Top::NoManager: return "no camera manager";
        case Top::NoStack: return "no camera stack";
        case Top::Empty: return "an empty camera stack";
        case Top::NoCamera: return "no top camera";
        case Top::Gone: return "a top camera that has gone";
        case Top::Fault: throw std::runtime_error("reading the top of the camera stack faulted");
        case Top::Classes: break;
    }
    std::string names;
    for (std::size_t i = 0; i < std::size(kCameraClasses); ++i)
        if (classes & (std::uint64_t{1} << i)) names += (names.empty() ? "" : " ") + std::string(kCameraClasses[i]);
    return names.empty() ? "a camera of no class named here" : names;
}

std::string HeldReason(const std::string& camera, bool clockRead, bool clockStopped) {
    if (camera.empty()) return "the game has not finished a frame's camera yet";
    if (camera.find("CameraControl") == std::string::npos) return "there is " + camera;
    for (const char* name : kNotThePlayers)
        if (camera.find(name) != std::string::npos) return "the camera is " + camera;
    if (!clockRead) return "the game clock cannot be read";
    if (clockStopped) return "the game clock is stopped (paused, a menu or loading)";
    return {};
}

}  // namespace uht::nd::view
