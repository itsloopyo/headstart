// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "config.h"
#include "profile.h"
#include "trackers.h"

// The head pose on what Stormworks draws, and nowhere else. The camera
// reaches the GPU only as named shader uniforms, so the backend rewrites those
// uploads as they are made: the game's own camera, its aim, its interaction
// rays and its physics never see the pose (stormworks-headtracking
// src/StormworksHeadTracking/gl_proxy.cpp, which did the same from a proxy
// opengl32.dll beside the game).
//
// Here nothing is put beside the game. opengl32.dll's wglSwapBuffers is hooked
// where it is. The game presents through gdi32's SwapBuffers (its import
// table), which reaches wglSwapBuffers: the standalone's proxy opengl32.dll
// exported it and saw every present (gl_proxy.cpp wglSwapBuffers). On its
// first call, on the render
// thread with the game's context current, the driver's own glUseProgram,
// glLinkProgram, glDeleteProgram, glUniformMatrix4fv, glUniform3fv and
// glUniform3f are asked of wglGetProcAddress and hooked in turn, so the
// pointers the game fetched before the backend loaded reach the hooks too. A
// program's camera uniforms are asked of glGetUniformLocation by name the first
// time it is used after a link.
namespace uht::stormworks::view {

// Hooks wglSwapBuffers and keeps what the rest is set up with.
// `watchSession` has the first present hook the game's Steam networking
// (session.h) and the pose held while another player may be in the game.
// Throws when opengl32.dll is not loaded or the hook cannot be made.
void Install(uht::view::Trackers& trackers, const Config& config, const profile::Profile& profile, bool watchSession);

}  // namespace uht::stormworks::view
