// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <Windows.h>

#include <GL/gl.h>

#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>

#define HEADSTART_VR_NO_DECLARATIONS
#include "gl.h"
#include "headstart_vr.h"

// A mod in small: it finds HeadStart's functions as one does, and draws a room of coloured squares from where they say the
// player's eyes are, by nothing but what headstart_vr.h says.
namespace uht::test {

struct VrFunctions {
    std::int32_t (*version)() = nullptr;
    std::int32_t (*state)() = nullptr;
    std::int32_t (*begin)(HeadStartVrFrame*) = nullptr;
    std::int32_t (*show)(const HeadStartVrPictures*) = nullptr;
    void (*end)() = nullptr;
    void (*cannotBe)(const char*) = nullptr;

    explicit VrFunctions(HMODULE dll) {
        const auto get = [&](auto& f, const char* name) {
            f = reinterpret_cast<std::decay_t<decltype(f)>>(reinterpret_cast<void*>(GetProcAddress(dll, name)));
            if (!f) throw std::runtime_error(std::string("the DLL has no ") + name);
        };
        get(version, "HeadStartVr_Version");
        get(state, "HeadStartVr_State");
        get(begin, "HeadStartVr_Begin");
        get(show, "HeadStartVr_Show");
        get(end, "HeadStartVr_End");
        get(cannotBe, "HeadStartVr_CannotBe");
    }
};

// Loads a copy of the backend that keeps its log and reads the VR switch in a folder of its own, as a rig's does, so that
// nothing of the player's is touched.
inline HMODULE LoadApart(const std::filesystem::path& dll, const std::filesystem::path& folder) {
    std::filesystem::create_directories(folder);
    const std::filesystem::path copy = folder / dll.filename();
    std::filesystem::copy_file(dll, copy, std::filesystem::copy_options::overwrite_existing);
    const std::u8string at = std::filesystem::absolute(folder).u8string();
    std::ofstream(folder / "UniversalHeadTracking.data-dir", std::ios::binary) << std::string(at.begin(), at.end());
    const HMODULE loaded = LoadLibraryW(copy.c_str());
    if (!loaded) throw std::runtime_error("the backend did not load, error " + std::to_string(GetLastError()));
    return loaded;
}

inline void SwitchVr(const std::filesystem::path& folder, bool on) {
    std::ofstream(folder / "stereo.settings", std::ios::binary | std::ios::trunc) << "[Stereo]\nHeadset=" << (on ? "true" : "false") << "\n";
}

using V3 = std::array<float, 3>;

inline V3 Turn(const float (&q)[4], const V3& v) {
    const auto cross = [](const V3& a, const V3& b) { return V3{a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]}; };
    const V3 u{q[0], q[1], q[2]}, once = cross(u, v), twice = cross(u, once);
    return {v[0] + 2 * (q[3] * once[0] + twice[0]), v[1] + 2 * (q[3] * once[1] + twice[1]), v[2] + 2 * (q[3] * once[2] + twice[2])};
}

// A square of the room, 12 cm across, facing the origin's z axis.
struct Marker {
    V3 at;
    Px colour;
};
inline constexpr float kMarkerHalf = 0.06f;
inline const Marker kMarkers[] = {
    {{0, 0, -3}, {255, 0, 0}}, {{-1, 0, -3}, {0, 255, 0}}, {{1, 0, -3}, {0, 0, 255}}, {{0, 0.8f, -3}, {255, 255, 0}}, {{0.5f, -0.5f, -1.5f}, {0, 255, 255}},
};
inline const Px kSky{40, 50, 60};
inline constexpr V3 kAim{0.4f, 0.3f, -2};

class Scene {
public:
    static constexpr int kHudWidth = 1280, kHudHeight = 720;

    explicit Scene(const GlContext& game) : game_(game) {
        game.genFramebuffers(1, &framebuffer_);
        hud_ = GlContext::Texture(Image(kHudWidth, kHudHeight, {0, 0, 0, 0}));
        Hud();
    }

    // What a frame that begun as `f` shows.
    HeadStartVrPictures Draw(const HeadStartVrFrame& f) {
        const int width = static_cast<int>(f.width), height = static_cast<int>(f.height);
        if (width != width_ || height != height_) {
            width_ = width;
            height_ = height;
            for (GLuint& eye : eyes_) eye = GlContext::Texture(Image(width, height), GL_RGBA8, eye);
        }
        for (int eye = 0; eye < 2; ++eye) {
            Into(eyes_[eye], width, height);
            glClearColor(static_cast<float>(kSky.r) / 255, static_cast<float>(kSky.g) / 255, static_cast<float>(kSky.b) / 255, 1);
            glClear(GL_COLOR_BUFFER_BIT);
            Look(f, f.eyes[eye]);
            for (const Marker& m : kMarkers) {
                glColor3ub(static_cast<GLubyte>(m.colour.r), static_cast<GLubyte>(m.colour.g), static_cast<GLubyte>(m.colour.b));
                Square(m.at, kMarkerHalf);
            }
        }
        game_.bindFramebuffer(gl::kFramebuffer, 0);
        HeadStartVrPictures p{};
        p.frame = f.frame;
        for (int eye = 0; eye < 2; ++eye) p.eyes[eye] = eyes_[eye];
        p.eye_width = f.width;
        p.eye_height = f.height;
        Screen(p);
        p.flags = HEADSTART_VR_AIM | HEADSTART_VR_HUD_ALPHA_SQUARED;
        std::copy(kAim.begin(), kAim.end(), p.aim);
        return p;
    }

    HeadStartVrPictures Flat() const {
        HeadStartVrPictures p{};
        Screen(p);
        return p;
    }

private:
    void Into(GLuint texture, int width, int height) const {
        game_.bindFramebuffer(gl::kFramebuffer, framebuffer_);
        game_.framebufferTexture2D(gl::kFramebuffer, gl::kColour0, GL_TEXTURE_2D, texture, 0);
        glViewport(0, 0, width, height);
        glMatrixMode(GL_PROJECTION);
        glLoadIdentity();
        glMatrixMode(GL_MODELVIEW);
        glLoadIdentity();
    }

    static void Square(const V3& at, float half) {
        glBegin(GL_QUADS);
        glVertex3f(at[0] - half, at[1] - half, at[2]);
        glVertex3f(at[0] + half, at[1] - half, at[2]);
        glVertex3f(at[0] + half, at[1] + half, at[2]);
        glVertex3f(at[0] - half, at[1] + half, at[2]);
        glEnd();
    }

    // The two matrices, written out from the header.
    static void Look(const HeadStartVrFrame& f, const HeadStartVrEye& e) {
        const float n = 0.05f, end = 100;
        const float p[16] = {2 / (e.right - e.left), 0, 0, 0,
                             0, 2 / (e.up - e.down), 0, 0,
                             (e.right + e.left) / (e.right - e.left), (e.up + e.down) / (e.up - e.down), -(end + n) / (end - n), -1,
                             0, 0, -2 * end * n / (end - n), 0};
        glMatrixMode(GL_PROJECTION);
        glLoadMatrixf(p);
        const V3 lean = Turn(f.head_turn, {e.at[0], e.at[1], e.at[2]});
        const V3 at{f.head_at[0] + lean[0], f.head_at[1] + lean[1], f.head_at[2] + lean[2]};
        std::array<V3, 3> axes{V3{1, 0, 0}, V3{0, 1, 0}, V3{0, 0, 1}};
        for (V3& a : axes) a = Turn(f.head_turn, Turn(e.turn, a));
        float view[16]{};
        for (std::size_t row = 0; row < 3; ++row) {
            for (std::size_t column = 0; column < 3; ++column) view[column * 4 + row] = axes[row][column];
            view[12 + row] = -(axes[row][0] * at[0] + axes[row][1] * at[1] + axes[row][2] * at[2]);
        }
        view[15] = 1;
        glMatrixMode(GL_MODELVIEW);
        glLoadMatrixf(view);
    }

    // As a game's UI draws, with alpha blended like the colours: a white square with half its cover to the left and above
    // the middle, and an orange one in the lower right corner.
    void Hud() const {
        Into(hud_, kHudWidth, kHudHeight);
        glClearColor(0, 0, 0, 0);
        glClear(GL_COLOR_BUFFER_BIT);
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glColor4f(1, 1, 1, 0.5f);
        Square({-0.5f, 0.5f, 0}, 0.1f);
        glColor4f(1, 0.5f, 0, 1);
        Square({0.8f, -0.8f, 0}, 0.1f);
        glDisable(GL_BLEND);
        game_.bindFramebuffer(gl::kFramebuffer, 0);
    }

    void Screen(HeadStartVrPictures& p) const {
        p.screen = hud_;
        p.screen_width = kHudWidth;
        p.screen_height = kHudHeight;
    }

    const GlContext& game_;
    GLuint framebuffer_ = 0, eyes_[2]{}, hud_ = 0;
    int width_ = 0, height_ = 0;
};

}  // namespace uht::test
