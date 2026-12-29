// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// The edges on the world's camera while a menu has the game frozen in VR, as VATS does in Fallout 4: the game sets its own
// again in each frame, and the menu's labels are placed by them.

#include <Windows.h>

#include <array>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/memory/process_memory.h>

#include "check.h"
#include "config.h"
#include "creation_eyes.h"
#include "creation_menus.h"
#include "creation_view.h"
#include "trackers.h"

using namespace uht;
using namespace uht::creation;
using Edges = std::array<float, 4>;

namespace {
bool g_vr = false, g_frozen = false;
}  // namespace

// The headset's picture is half as wide for its height as the window.
namespace uht::creation::eyes {
const vr::View* FrameBegins() { return nullptr; }
void Stand(const Standing&) {}
bool HeadsetUp() { return g_vr; }
double Shape() { return 1; }
std::optional<Edges> WindowsEdges(const Edges& e) {
    const float half = 2 * e[2];
    return g_vr ? std::optional(Edges{-half, half, e[2], e[3]}) : std::nullopt;
}
}  // namespace uht::creation::eyes

namespace uht::creation::menus {
std::string HeldBy() { return g_frozen ? "VATS is up" : ""; }
bool Frozen() { return g_frozen; }
std::string_view StockSights() { return {}; }
}  // namespace uht::creation::menus

namespace {

constexpr std::size_t kLocalAt = 0x30, kWorldAt = 0x70, kChildrenAt = 0xC0, kFrustumAt = 0x160, kCameraRootAt = 0x20;
constexpr Edges kOwn{-0.5f, 0.5f, 0.5f, -0.5f}, kWindows{-1, 1, 0.5f, -0.5f}, kZoomed{-0.25f, 0.25f, 0.25f, -0.25f}, kZoomedWindows{-0.5f, 0.5f, 0.25f, -0.25f};

struct Node {
    alignas(16) std::uint8_t bytes[0x200] = {};
    std::uintptr_t At() { return reinterpret_cast<std::uintptr_t>(bytes); }
};
Node g_camera, g_root, g_node, g_arms;
Node* g_children = &g_node;
std::uintptr_t g_cameraVtable[1], g_nodeVtable[1];
volatile int g_calls = 0;

Edges Of(const Node& n) {
    Edges e;
    std::memcpy(e.data(), n.bytes + kFrustumAt, sizeof e);
    return e;
}
void Set(Node& n, const Edges& e) { std::memcpy(n.bytes + kFrustumAt, e.data(), sizeof e); }

__declspec(noinline) void Update(void*, void*, void*, void*) { g_calls = g_calls + 1; }
void (*volatile g_callUpdate)(void*, void*, void*, void*) = &Update;
void Place() { g_callUpdate(g_camera.bytes, nullptr, nullptr, nullptr); }

void Install() {
    cameraunlock::hooks::InitializeHooksOrThrow();
    static cameraunlock::memory::LoadedModule module(reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr)));
    Transform still{};
    for (int i = 0; i < 3; ++i) still.rot[i][i] = 1;
    CHECK(creation::view::WriteTransform(g_root.At() + kWorldAt, still, Storage::Padded) && creation::view::WriteTransform(g_node.At() + kLocalAt, still, Storage::Padded));
    const std::uintptr_t cameraVtable = reinterpret_cast<std::uintptr_t>(g_cameraVtable), nodeVtable = reinterpret_cast<std::uintptr_t>(g_nodeVtable);
    const std::uintptr_t root = g_root.At(), children = reinterpret_cast<std::uintptr_t>(&g_children);
    std::memcpy(g_camera.bytes, &cameraVtable, 8);
    std::memcpy(g_camera.bytes + kCameraRootAt, &root, 8);
    std::memcpy(g_root.bytes + kChildrenAt, &children, 8);
    std::memcpy(g_node.bytes, &nodeVtable, 8);

    Discovery d;
    d.orientation = Orientation::AxesInRows;
    d.playerCameraVtable = cameraVtable;
    d.niCameraVtable = nodeVtable;
    d.update = reinterpret_cast<std::uintptr_t>(&Update);
    Layout& L = d.layout;
    L.cameraRoot = kCameraRootAt;
    L.unitsPerMetre = 70;
    L.storage = Storage::Padded;
    L.transformSize = 0x40;
    L.local = kLocalAt;
    L.world = kWorldAt;
    L.children = kChildrenAt;
    L.frustum = kFrustumAt;
    L.frustumRight = kFrustumAt + 4;
    L.frustumTop = kFrustumAt + 8;
    static Config config;
    config.udp_port = 31884;
    static uht::view::Trackers trackers(config);
    creation::profile::Profile game;
    game.cursorGate = false;
    creation::view::Install(d, module.Map(), trackers, config, std::move(game), 0, 0, {}, false);
}

void AFrozenGamesEdgesAreTheWindows() {
    Set(g_node, kOwn), Set(g_arms, kOwn);
    Place();
    CHECK(Of(g_node) == kOwn && !creation::view::EdgesAreSet(g_node.At()) && Of(g_node) == kOwn);

    g_vr = true;
    Place();
    CHECK(Of(g_node) == kWindows);
    // In any other frame the camera is placed after they are set.
    Set(g_node, kOwn);
    CHECK(!creation::view::EdgesAreSet(g_node.At()) && Of(g_node) == kOwn);
    Place();

    g_frozen = true;
    creation::view::DropPose("VATSMenu");
    CHECK(Of(g_node) == kWindows);
    // The game places the camera once more in the frame that the menu opens in.
    Place();
    for (const auto& [set, want] : {std::pair{kOwn, kWindows}, std::pair{kZoomed, kZoomedWindows}, std::pair{kZoomed, kZoomedWindows}}) {
        Set(g_node, set);
        CHECK(creation::view::EdgesAreSet(g_node.At()) && Of(g_node) == want);
    }
    CHECK(!creation::view::EdgesAreSet(g_arms.At()) && Of(g_arms) == kOwn);
    // Asked again of edges that are the window's already, it leaves them, and still knows the game's own.
    CHECK(!creation::view::EdgesAreSet(g_node.At()) && Of(g_node) == kZoomedWindows);

    // The game's own are back once VR is off, though it has set none since.
    g_vr = false;
    Place();
    CHECK(Of(g_node) == kZoomed);
    CHECK(!creation::view::EdgesAreSet(g_node.At()) && Of(g_node) == kZoomed);
    // Those it sets as VR goes off stay, also where they are what the window's were.
    g_vr = true;
    Place();
    CHECK(Of(g_node) == kZoomedWindows);
    g_vr = false;
    CHECK(!creation::view::EdgesAreSet(g_node.At()) && Of(g_node) == kZoomedWindows);
    Place();
    CHECK(Of(g_node) == kZoomedWindows);
    g_frozen = false;
}

}  // namespace

int main() {
    test::Run("install", Install);
    test::Run("a frozen game's edges are the window's", AFrozenGamesEdgesAreTheWindows);
    return test::Tally();
}
