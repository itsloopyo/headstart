// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "creation_first_person.h"

#include <Windows.h>

#include <atomic>
#include <cmath>
#include <stdexcept>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/memory/process_memory.h>

#include "aim_hold.h"
#include "creation_detour.h"
#include "creation_eyes.h"
#include "creation_view.h"
#include "first_person_pass.h"
#include "node_math.h"
#include "ship_math.h"

namespace uht::creation::first_person {
namespace {

namespace log = cameraunlock::logging;

const cameraunlock::memory::ProcessMemory g_mem;
Layout g_layout{};
Orientation g_orientation = Orientation::AxesInRows;
Code g_code{};

using SetupFn = void (*)();
SetupFn g_setup = nullptr;

// What a setup did with the pass, each logged the first time it happens.
enum class Outcome { Turned, SameFov, SameFrustum, CleanCamera, NoPose, NoCamera, Unsymmetric, NotTheView, AimBehind, Unwritten };
std::atomic<std::uint32_t> g_seen{0};

// The most a pass's rotation may differ from a kept frame's view, summed over
// its nine entries squared, to be that frame: float rounding of a copy.
constexpr double kSameRotation = 1e-8;

// How many setups in a row must say the arms slide with the world, or must fail
// the same way, before weapon-view is reported on or off: a stray frame, or two
// kinds of frame taking turns, reports nothing.
constexpr int kSettledSetups = 120;
enum class Verdict { None, Slides, Unsymmetric, NotTheView };
// Touched only by the setup, which one function calls.
Verdict g_verdict = Verdict::None;
int g_inARow = 0;

void Report(Outcome o) {
    Verdict v;
    switch (o) {
        case Outcome::Turned:
        case Outcome::SameFov:
        case Outcome::SameFrustum:
            v = Verdict::Slides;
            break;
        case Outcome::Unsymmetric:
            v = Verdict::Unsymmetric;
            break;
        case Outcome::NotTheView:
            v = Verdict::NotTheView;
            break;
        default:
            return;
    }
    if (v != g_verdict) {
        g_verdict = v;
        g_inARow = 0;
    }
    if (g_inARow >= kSettledSetups || ++g_inARow < kSettledSetups) return;
    if (v == Verdict::Slides)
        uht::hold::Ready("weapon-view");
    else if (v == Verdict::Unsymmetric)
        uht::hold::Missing("weapon-view", "the arms' or the world's frustum is off centre, or the two differ in shape");
    else
        uht::hold::Missing("weapon-view", "the arms' camera holds no recent frame's view while its FOV differs from the world's");
}

void Note(Outcome o, double ratio) {
    Report(o);
    const std::uint32_t bit = 1u << static_cast<int>(o);
    if (g_seen.fetch_or(bit) & bit) return;
    switch (o) {
        case Outcome::Turned:
            log::Line("first person: the arms and the weapon are drawn %.3f times as wide as the world, so their camera is turned to slide "
                      "them with the world as the head turns",
                      ratio);
            break;
        case Outcome::SameFov:
            log::Line("first person: the arms and the weapon are drawn at the world's FOV, so they slide with the world as drawn");
            break;
        case Outcome::SameFrustum:
            log::Line("first person: the game hands the arms' camera the world's frustum after the setup, so they slide with the world "
                      "as drawn");
            break;
        case Outcome::CleanCamera:
            log::Line("first person: the arms' camera holds the clean camera, with no head pose to slide them by");
            break;
        case Outcome::NoPose:
            log::Line("first person: no recent frame was drawn with a head pose, so there is nothing to slide the arms by");
            break;
        case Outcome::NoCamera:
            log::Line("first person: the world's or the arms' camera is not there, so the arms are left as the game draws them");
            break;
        case Outcome::Unsymmetric:
            log::Line("first person: a frustum is off centre or the two differ in shape (%.3f across over top to bottom), so the arms are "
                      "left as the game draws them and do not slide with the world",
                      ratio);
            break;
        case Outcome::NotTheView:
            log::Line("first person: the arms' camera holds no recent frame's view, so the arms are left as the game draws them");
            break;
        case Outcome::AimBehind:
            log::Line("first person: the clean aim is not in front of the drawn view, so the arms are left as the game draws them");
            break;
        case Outcome::Unwritten:
            log::Line("first person: the arms' camera could not be written, so the arms are left as the game draws them");
            break;
    }
}

bool ReadFrustum(std::uintptr_t camera, float f[4]) {
    if (!g_mem.Read(camera + g_layout.frustum, f, 4 * sizeof(float))) return false;
    for (int i = 0; i < 4; ++i)
        if (!std::isfinite(f[i])) return false;
    return true;
}

bool Centred(const float f[4]) { return f[1] > 0 && f[2] > 0 && std::abs(f[0] + f[1]) <= 1e-4f * f[1] && std::abs(f[2] + f[3]) <= 1e-4f * f[2]; }

void Turn() {
    // The arms are drawn as wide as the world there.
    if (eyes::ThroughLens()) return;
    std::uintptr_t world = 0, pass = 0;
    std::uint8_t same = 0;
    if (!g_mem.Read(g_code.world, &world, sizeof(world)) || !g_mem.Read(g_code.pass, &pass, sizeof(pass)) || !world || !pass ||
        !g_mem.Read(g_code.sameFrustum, &same, sizeof(same)))
        return Note(Outcome::NoCamera, 1);
    if (same) return Note(Outcome::SameFrustum, 1);
    float w[4], p[4];
    if (!ReadFrustum(world, w) || !ReadFrustum(pass, p)) return Note(Outcome::NoCamera, 1);
    if (!Centred(w) || !Centred(p)) return Note(Outcome::Unsymmetric, 1);
    const double across = static_cast<double>(p[1]) / w[1], upDown = static_cast<double>(p[2]) / w[2];
    if (std::abs(across / upDown - 1) > 0.01) return Note(Outcome::Unsymmetric, across / upDown);
    if (std::abs(upDown - 1) < 1e-4) return Note(Outcome::SameFov, 1);
    Transform held{};
    if (!ReadTransform(g_mem, pass + g_layout.world, g_layout.storage, held)) return Note(Outcome::NoCamera, 1);
    // The setup may run after the next frame's camera update, so the pass is
    // matched to the kept frame whose view it holds, not to the last one.
    const ship::Match m = view::MatchOf(held.rot);
    if (!m.any) return Note(Outcome::NoPose, upDown);
    if (m.error > kSameRotation) return Note(Outcome::NotTheView, upDown);
    if (m.clean) return Note(Outcome::CleanCamera, upDown);
    double turned[3][3];
    if (!PassRotation(m.pair.clean.rot, held.rot, g_orientation, upDown, turned)) return Note(Outcome::AimBehind, upDown);
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c) held.rot[r][c] = turned[r][c];
    if (!view::WriteTransform(pass + g_layout.world, held, g_layout.storage)) return Note(Outcome::Unwritten, upDown);
    Note(Outcome::Turned, upDown);
}

void SetupDetour() {
    g_setup();
    Turn();
}

}  // namespace

void Install(const Layout& layout, Orientation orientation, const Code& code) {
    if (!layout.frustum || layout.frustumRight != layout.frustum + 4 || layout.frustumTop != layout.frustum + 8)
        throw std::runtime_error("the NiCamera frustum is not laid out left, right, top, bottom");
    g_layout = layout;
    g_orientation = orientation;
    g_code = code;
    Hook(code.setup, reinterpret_cast<void*>(&SetupDetour), &g_setup, "the first-person pass's render setup");
}

}  // namespace uht::creation::first_person
