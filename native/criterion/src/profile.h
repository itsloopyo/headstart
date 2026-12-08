// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <map>
#include <string>
#include <vector>

#include "image_scan.h"
#include "profile_shared.h"
#include "projection.h"

// A Criterion game's profile. The backend reads nothing in the game by name
// (it works on the Direct3D 9 calls), so a profile names no path; it gives the
// game's defaults.
namespace uht::criterion::profile {

// A camera constant a shader takes by name ([[camera_constant]]): the head
// pose goes on it at each draw by a shader that names it, so a pass that
// takes the camera whole draws with the same posed view as the city.
struct CameraConstant {
    enum class Shader { kVertex, kPixel };
    // into_clip: takes points into a camera's clip space (posed as M * Q,
    // only when that camera is the main view's); from_clip: its inverse,
    // out of a camera's clip space (Q^-1 * M, only when the inverse is the
    // main view's camera); from_main_clip: takes the main view's clip space
    // to somewhere of its own (a light's, say), so it is no camera itself and
    // is posed as Q^-1 * M with no check.
    enum class Maps { kIntoClip, kFromClip, kFromMainClip };
    std::string name;
    Shader shader = Shader::kVertex;
    projection::Layout layout = projection::Layout::kRows;
    Maps maps = Maps::kIntoClip;
};

// A value of the game's a gate reads ([values.<name>]), found in its code by a
// recipe, and whether it holds the pose off ([gates] <name> = true) or is only
// logged (false). It holds while (value & mask) is not 0, or, for a value
// that names an object, while the object it names is of the class the
// function naming object_made_by makes (gate_recipes::MostMadeClass).
struct GateValue {
    enum class Recipe { kPushedStringStore, kFlagWord, kFunctionStore };
    std::string name;
    bool gates = false;
    // What the log says holds the pose while the value does.
    std::string why;
    Recipe recipe = Recipe::kPushedStringStore;
    // pushed_string_store: the string pushed, the store after it, how far
    // after. function_store: the string the storing function names.
    std::string text;
    scan::Pattern store;
    std::size_t window = 0;
    std::uint32_t mask = 0xFFFFFFFFu;
    // function_store, for a value that points at an object (or is 0): the
    // string the function that makes the class names. Empty for a value of flags.
    std::string objectMadeBy;
};

// [cull]: the function that hands a view's frustum to the game's frustum test
// job, found from the job's name (cull_recipes::FrustumRecordFunction), and
// how far the main view's sides are opened past the drawn view's (degrees each
// side), since the game thread culls with the pose of the frame the render
// thread last drew.
// render_view names the constant slot the render list fills with its
// view-projection; the function that fills its camera constants from that
// matrix is found from it (cull_recipes::RenderViewFunction), and what reads
// the matrix after that function returns gets the drawn view, widened the same.
struct Cull {
    std::string frustumJob;
    std::string renderView;
    double widenDeg = 0;
};

struct Profile : uht::profile::Shared<uht::profile::NoPath> {
    std::vector<CameraConstant> cameraConstants;
    std::vector<GateValue> gateValues;
    std::optional<Cull> cull;
    // [absent]: why the game goes without a feature, by its feature line's
    // name (kAbsent in profile.cpp).
    std::map<std::string, std::string> absent;
};

// Parses one profile's text; `source` names it in errors. Throws on a key,
// section or value it does not know.
Profile Parse(const std::string& text, const std::string& source);

// The profile in `dir` whose [game] exe or also_exe names `exeName`. Throws when none does.
Profile Load(const std::wstring& dir, const std::wstring& exeName);

}  // namespace uht::criterion::profile
