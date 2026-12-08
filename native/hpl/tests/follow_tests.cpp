// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// follow.cpp's Apply and Restore over held models of the test's own, with a
// SetMatrix that copies the matrix in as the game's does.

#include <cstring>
#include <utility>

#include "check.h"
#include "follow.h"
#include "held.h"
#include "live_light.h"

using namespace uht;
using namespace uht::hpl;
using uht::test::Near;

namespace {

struct Entity {
    float local[16];
};

// A model a little ahead of, right of and below an eye at (1, 2, 3).
constexpr Entity kAtRest{{1, 0, 0, 1.2f, 0, 1, 0, 1.7f, 0, 0, 1, 2.5f, 0, 0, 0, 1}};
Entity g_lantern = kAtRest, g_torch = kAtRest, g_other = kAtRest;

void __fastcall SetMatrix(std::uintptr_t entity, void*, const float* m) {
    std::memcpy(reinterpret_cast<Entity*>(entity)->local, m, sizeof(Entity::local));
}

bool Same(const Entity& a, const Entity& b) { return std::memcmp(&a, &b, sizeof(Entity)) == 0; }

void AppliesAndRestores() {
    found::Found f;
    f.hands.value.emplace();
    f.hands.value->setMatrix = reinterpret_cast<std::uintptr_t>(&SetMatrix);
    found::Install(std::move(f));
    view::SetLightMultiplier(1.5f);
    uht::profile::BasicFollow<hpl::profile::Path> torch;
    torch.component.text = "torch";
    follow::Install({torch}, {"lantern"});

    const game::CameraPose clean{0, 0, 0, {1, 2, 3}};
    const game::CameraPose drawn{0, 20 * hpl3::kDeg, 0, {1.1, 2.05, 2.9}};
    follow::Apply(clean, drawn);

    const double lean[3] = {0.1, 0.05, -0.1};
    for (int row = 0; row < 3; ++row) {
        for (int col = 0; col < 3; ++col) CHECK(Near(g_lantern.local[row * 4 + col], kAtRest.local[row * 4 + col]));
        CHECK(Near(g_lantern.local[row * 4 + 3], kAtRest.local[row * 4 + 3] + lean[row], 1e-5));
    }
    CHECK(Near(held::Angle(hpl3::RotationOf(g_torch.local)), 30 * hpl3::kDeg, 1e-4));
    CHECK(Same(g_other, kAtRest));

    const Entity once = g_lantern;
    follow::Apply(clean, drawn);
    CHECK(Same(g_lantern, once));

    follow::Restore();
    CHECK(Same(g_lantern, kAtRest) && Same(g_torch, kAtRest));
}

}  // namespace

namespace uht::hpl::game {

void HeldModels(std::vector<HeldModel>& out) {
    out = {{reinterpret_cast<std::uintptr_t>(&g_torch), "torch"},
           {reinterpret_cast<std::uintptr_t>(&g_lantern), "lantern"},
           {reinterpret_cast<std::uintptr_t>(&g_other), "other"}};
}

bool ReadMatrix(std::uintptr_t entity, std::int32_t offset, float out[16]) {
    std::memcpy(out, reinterpret_cast<const std::uint8_t*>(entity) + offset, 16 * sizeof(float));
    return true;
}

}  // namespace uht::hpl::game

int main() {
    test::Run("applies and restores", AppliesAndRestores);
    return test::Tally();
}
