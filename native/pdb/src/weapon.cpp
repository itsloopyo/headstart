// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <cmath>
#include <cstring>
#include <numbers>
#include <stdexcept>

#include <cameraunlock/logging/file_log.h>

#include <cameraunlock/memory/process_memory.h>
#include "view_features.h"
#include "view_state.h"

namespace uht::pdb::view {
namespace {

namespace log = ::cameraunlock::logging;

const cameraunlock::memory::ProcessMemory g_mem;

constexpr std::size_t kMatrixFloats = 16;
constexpr std::uint64_t kMatrixBytes = kMatrixFloats * sizeof(float);

viewmodel_matrix::Mat ReadMatrix(std::uintptr_t at) {
    float f[kMatrixFloats];
    std::memcpy(f, reinterpret_cast<const void*>(at), sizeof(f));
    viewmodel_matrix::Mat m;
    for (std::size_t i = 0; i < kMatrixFloats; ++i) m[i] = f[i];
    return m;
}

void WriteMatrix(std::uintptr_t at, const viewmodel_matrix::Mat& m) {
    for (std::size_t i = 0; i < kMatrixFloats; ++i) reinterpret_cast<float*>(at)[i] = static_cast<float>(m[i]);
}

std::uintptr_t MatrixAt() { return g.derived[g.weapon->matrix].address; }
viewmodel_matrix::Mat CleanMatrix() { return ReadMatrix(reinterpret_cast<std::uintptr_t>(g.derived[g.weapon->matrix].clean.data())); }

}  // namespace

WeaponTargets BindWeapon(const Symbols& s, const profile::Profile& p, bool wait, std::vector<std::string>& notes) {
    const profile::Weapon& pw = *p.weapon;
    if (p.view.frame && p.view.frame->IsArgRooted())
        throw std::runtime_error("[weapon] cannot use a [view] frame read from the view hook's arguments, which the weapon's hooks do not have");
    Weapon w;
    for (std::size_t i = 0; i < g.derived.size(); ++i)
        if (g.derived[i].name == pw.matrix) w.matrix = i;
    if (g.derived[w.matrix].clean.size() != kMatrixBytes)
        throw std::runtime_error("[weapon] matrix " + pw.matrix + " is " + std::to_string(g.derived[w.matrix].clean.size()) +
                                 " bytes, not the 64 of 16 floats");
    const Symbol inverse = s.Find(pw.inverse);
    if (inverse.function || inverse.type.size != kMatrixBytes)
        throw std::runtime_error("[weapon] inverse " + pw.inverse + " is not 64 bytes of data, the size of 16 floats");
    w.inverse = inverse.address;
    w.worldFov = BindNumber(s, pw.worldFov, {});
    WeaponTargets out{ResolveHook(s, pw.draw, wait), ResolveHook(s, pw.pass, wait), {}};
    w.passFov = BindNumber(s, pw.passFov, out.pass.params);
    out.tags = ResolveHook(s, pw.tags, wait);
    w.muzzle = BindTriple(s, pw.muzzle, out.tags.params);
    notes.push_back("weapon drawn by " + pw.draw + " through " + pw.matrix + ", each pass started by " + pw.pass + " at " +
                    Describe(w.passFov) + ", the world at " + Describe(w.worldFov) + ", the muzzle " + Describe(w.muzzle->base) +
                    " read back by " + pw.tags + " through " + pw.inverse);
    g.weapon = std::move(w);
    return out;
}

// The function that draws the held weapon: its passes see the weapon's own
// view, and the drawn view is back when it returns.
std::uint64_t WeaponDrawHook(int slot, std::uint64_t* args) {
    if (!g.pose || !g.haveClean) return detour::CallOriginal(slot, args);
    if (g.frame && g.frame->Number(g_mem, nullptr) != g.pose->frame) return detour::CallOriginal(slot, args);
    Weapon& w = *g.weapon;
    w.drawn = ReadMatrix(MatrixAt());
    w.drawing = true;
    const std::uint64_t result = detour::CallOriginal(slot, args);
    w.drawing = false;
    WriteMatrix(MatrixAt(), w.drawn);
    return result;
}

std::uint64_t WeaponPassHook(int slot, std::uint64_t* args) {
    Weapon& w = *g.weapon;
    if (!w.drawing) return detour::CallOriginal(slot, args);
    const auto world = w.worldFov.Number(g_mem, nullptr), fov = w.passFov.Number(g_mem, args);
    if (!world || !IsFov(*world)) {
        if (!w.loggedUnread) {
            w.loggedUnread = true;
            log::Line("weapon: %s does not read as a field of view; the weapon is drawn through the drawn view", w.worldFov.Text().c_str());
        }
        WriteMatrix(MatrixAt(), w.drawn);
        return detour::CallOriginal(slot, args);
    }
    // A pass at no FOV draws nothing (a full zoom).
    if (!fov || !IsFov(*fov)) {
        WriteMatrix(MatrixAt(), w.drawn);
        return detour::CallOriginal(slot, args);
    }
    constexpr double kHalfDegToRad = std::numbers::pi / 360.0;
    const double k = std::tan(*world * kHalfDegToRad) / std::tan(*fov * kHalfDegToRad);
    WriteMatrix(MatrixAt(), viewmodel_matrix::WeaponView(CleanMatrix(), w.drawn, k, w.eyeShare));
    if (!w.loggedPass) {
        w.loggedPass = true;
        log::Line("weapon: first pass drawn from the weapon's own view, world over pass half-angle tangent %.4f", k);
    }
    return detour::CallOriginal(slot, args);
}

// Reads the muzzle back off the weapon through the clean view and the inverse
// view-projection the clean view would have had, so it comes back where the
// clean aim holds the gun.
std::uint64_t WeaponTagsHook(int slot, std::uint64_t* args) {
    Weapon& w = *g.weapon;
    if (!w.drawing) return detour::CallOriginal(slot, args);
    const viewmodel_matrix::Mat held = ReadMatrix(MatrixAt()), heldInverse = ReadMatrix(w.inverse);
    const viewmodel_matrix::Mat clean = CleanMatrix();
    double raw[3] = {};
    const bool placed = ReadTriple(*w.muzzle, args, raw);
    WriteMatrix(MatrixAt(), clean);
    WriteMatrix(w.inverse, viewmodel_matrix::CleanInverse(clean, w.drawn, heldInverse));
    const std::uint64_t result = detour::CallOriginal(slot, args);
    WriteMatrix(w.inverse, heldInverse);
    WriteMatrix(MatrixAt(), held);
    double back[3] = {};
    if (placed && ReadTriple(*w.muzzle, args, back)) {
        const viewmodel_matrix::Vec before{raw[0], raw[1], raw[2]}, after{back[0], back[1], back[2]};
        const bool stale = w.lastBack && *w.lastBack == before;
        w.lastBack = after;
        const std::optional<double> share = stale ? std::nullopt : viewmodel_matrix::MuzzleShare(clean, before, after);
        if (share) w.eyeShare = *share;
        if (share && !w.loggedTags) {
            w.loggedTags = true;
            log::Line("weapon: first muzzle read back through the clean view at (%.2f, %.2f, %.2f); the passes draw from %.3f of the "
                      "way to the drawn eye",
                      back[0], back[1], back[2], *share);
        }
    }
    return result;
}

}  // namespace uht::pdb::view
