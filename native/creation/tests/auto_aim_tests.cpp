// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// The view's and the shot's own detours over a stand-in for Fallout 4: a camera
// update, a scene graph that rebuilds the camera's worldToCam after it, an
// auto-aim solver that picks the actor nearest the middle of the screen, and a
// projectile launch. The head pose comes in over UDP, as a tracker sends it.

#include <winsock2.h>
#include <ws2tcpip.h>
#include <Windows.h>

#include <cmath>
#include <cstdint>
#include <cstring>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/memory/process_memory.h>

#include "check.h"
#include "config.h"
#include "creation_aim.h"
#include "creation_view.h"
#include "node_math.h"
#include "trackers.h"

// FindRtti looks this class up by name in the module.
class PlayerCharacter {
public:
    virtual ~PlayerCharacter() = default;
};

using namespace uht;
using namespace uht::creation;

namespace {

constexpr std::size_t kLocalAt = 0x30, kWorldAt = 0x70, kChildrenAt = 0xC0, kWorldToCamAt = 0x120, kFrustumAt = 0x160;
constexpr std::size_t kCameraRootAt = 0x20;
constexpr Orientation kO = Orientation::AxesInRows;
constexpr double kUnitsPerMetre = 70.0;
constexpr int kPort = 31883;
constexpr float kReach = 3000;

struct Node {
    alignas(16) std::uint8_t bytes[0x200] = {};
    std::uintptr_t At() { return reinterpret_cast<std::uintptr_t>(bytes); }
};

Node g_camera, g_root, g_node;
Node* g_children = &g_node;
std::uintptr_t g_cameraVtable[1], g_nodeVtable[1];
PlayerCharacter g_player;

Transform Facing(double pitch, double yaw) {
    Transform t{};
    FromShared({100, 200, 300}, {pitch, yaw, 0}, kO, kUnitsPerMetre, t);
    return t;
}

const Transform g_body = Facing(0, 40);
Transform g_ownLocal{};

void Put(Node& n, std::size_t at, const Transform& t) {
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c) {
            const float v = static_cast<float>(t.rot[r][c]);
            std::memcpy(n.bytes + at + r * RowStride(Storage::Padded) + c * 4, &v, 4);
        }
    const float tail[4] = {static_cast<float>(t.t[0]), static_cast<float>(t.t[1]), static_cast<float>(t.t[2]), 1.0f};
    std::memcpy(n.bytes + at + TranslateAt(Storage::Padded), tail, sizeof(tail));
}

Transform Get(Node& n, std::size_t at) {
    static const cameraunlock::memory::ProcessMemory mem;
    Transform t{};
    CHECK(ReadTransform(mem, n.At() + at, Storage::Padded, t));
    return t;
}

// The game's functions, each called through a volatile pointer so the
// compiler cannot inline past the detour.
volatile int g_calls = 0;

__declspec(noinline) void Update(void*, void*, void*, void*) {
    g_calls = g_calls + 1;
    Put(g_node, kLocalAt, g_ownLocal);
}

// Across and up the screen, 0 0 at its middle, through the camera's worldToCam.
__declspec(noinline) std::uintptr_t BoundToScreen(void* camera, const float* bound, float* nearPoint, float*, float) {
    g_calls = g_calls + 1;
    float m[4][4];
    std::memcpy(m, static_cast<std::uint8_t*>(camera) + kWorldToCamAt, sizeof(m));
    float v[3];
    for (int i = 0; i < 3; ++i) v[i] = m[i][0] * bound[0] + m[i][1] * bound[1] + m[i][2] * bound[2] + m[i][3];
    if (v[0] <= 0) return 0;
    nearPoint[0] = v[2] / v[0];
    nearPoint[1] = v[1] / v[0];
    return 1;
}

std::uintptr_t (*volatile g_callBound)(void*, const float*, float*, float*, float) = &BoundToScreen;

enum Target { kNobody = -1, kUnderTheAim, kUnderTheView };
float g_bounds[2][4];
int g_picked = kNobody;
float g_point[3];

constexpr DWORD kGameFault = 0xE0000716;
bool g_solverThrows = false, g_launchThrows = false;

// With nobody in the way the point is on the line down the NiCamera itself.
__declspec(noinline) void* AutoAim(void*, float distance, char) {
    g_calls = g_calls + 1;
    g_picked = kNobody;
    float nearest = 1e9f;
    for (int i = 0; i < 2; ++i) {
        float at[3] = {}, far3[3] = {};
        if (!g_callBound(g_node.bytes, g_bounds[i], at, far3, 0)) continue;
        const float off = std::hypot(at[0], at[1]);
        if (off < nearest) {
            nearest = off;
            g_picked = i;
        }
    }
    if (g_solverThrows) RaiseException(kGameFault, 0, 0, nullptr);
    const Transform camera = Get(g_node, kWorldAt);
    double f[3];
    Axis(camera.rot, kO, 0, f);
    for (int k = 0; k < 3; ++k) g_point[k] = static_cast<float>(camera.t[k] + f[k] * distance);
    return nullptr;
}

void* (*volatile g_callAutoAim)(void*, float, char) = &AutoAim;

struct Launched {
    void* shooter = nullptr;
    float yaw = 0;
    float pitch = 0;
    int target = kNobody;
    Launched* another = nullptr;
};

__declspec(noinline) std::uintptr_t Launch(void* data);
std::uintptr_t (*volatile g_callLaunch)(void*) = &Launch;

std::uintptr_t Launch(void* data) {
    g_calls = g_calls + 1;
    auto& shot = *static_cast<Launched*>(data);
    const Transform camera = Get(g_node, kWorldAt);
    const double d[3] = {g_point[0] - camera.t[0], g_point[1] - camera.t[1], g_point[2] - camera.t[2]};
    shot.yaw = static_cast<float>(std::atan2(d[0], d[1]));
    shot.pitch = static_cast<float>(std::atan2(d[2], std::hypot(d[0], d[1])));
    shot.target = g_picked;
    if (shot.another) g_callLaunch(shot.another);
    if (g_launchThrows) RaiseException(kGameFault, 0, 0, nullptr);
    return 1;
}

void (*volatile g_callUpdate)(void*, void*, void*, void*) = &Update;

// The world composed from the local, and worldToCam built for that world.
void SceneGraph() {
    const Transform world = Compose(Get(g_root, kWorldAt), Get(g_node, kLocalAt), kO);
    Put(g_node, kWorldAt, world);
    double origin[3];
    RotateInverse(world.rot, kO, world.t, origin);
    float m[4][4] = {};
    for (int i = 0; i < 3; ++i) {
        double axis[3];
        Axis(world.rot, kO, i, axis);
        for (int j = 0; j < 3; ++j) m[i][j] = static_cast<float>(axis[j]);
        m[i][3] = static_cast<float>(-origin[i]);
    }
    m[3][3] = 1;
    std::memcpy(g_node.bytes + kWorldToCamAt, m, sizeof(m));
}

void Frame() {
    g_callUpdate(g_camera.bytes, nullptr, nullptr, nullptr);
    SceneGraph();
}

void Stand(Target who, const Transform& camera, double upDeg) {
    double f[3], u[3];
    Axis(camera.rot, kO, 0, f);
    Axis(camera.rot, kO, 1, u);
    const double up = std::tan(upDeg * 3.14159265358979323846 / 180);
    for (int k = 0; k < 3; ++k) g_bounds[who][k] = static_cast<float>(camera.t[k] + 700 * (f[k] + up * u[k]));
}

void Install() {
    cameraunlock::hooks::InitializeHooksOrThrow();
    static cameraunlock::memory::LoadedModule module(reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr)));

    Transform lens{};
    for (int i = 0; i < 3; ++i) lens.rot[i][i] = 1;
    lens.t[0] = 5;
    g_ownLocal = lens;
    Put(g_root, kWorldAt, g_body);
    Put(g_node, kLocalAt, lens);
    const std::uintptr_t cameraVtable = reinterpret_cast<std::uintptr_t>(g_cameraVtable);
    const std::uintptr_t nodeVtable = reinterpret_cast<std::uintptr_t>(g_nodeVtable);
    const std::uintptr_t root = g_root.At(), children = reinterpret_cast<std::uintptr_t>(&g_children);
    std::memcpy(g_camera.bytes, &cameraVtable, 8);
    std::memcpy(g_camera.bytes + kCameraRootAt, &root, 8);
    std::memcpy(g_root.bytes + kChildrenAt, &children, 8);
    std::memcpy(g_node.bytes, &nodeVtable, 8);
    const float frustum[4] = {-0.8f, 0.8f, 0.45f, -0.45f};
    std::memcpy(g_node.bytes + kFrustumAt, frustum, sizeof(frustum));

    Discovery d;
    d.orientation = kO;
    d.playerCameraVtable = cameraVtable;
    d.niCameraVtable = nodeVtable;
    d.update = reinterpret_cast<std::uintptr_t>(&Update);
    Layout& L = d.layout;
    L.cameraRoot = kCameraRootAt;
    L.unitsPerMetre = kUnitsPerMetre;
    L.storage = Storage::Padded;
    L.transformSize = 0x40;
    L.local = kLocalAt;
    L.world = kWorldAt;
    L.children = kChildrenAt;
    L.worldToCam = kWorldToCamAt;
    L.frustum = kFrustumAt;
    L.frustumRight = kFrustumAt + 4;
    L.frustumTop = kFrustumAt + 8;

    Config config;
    config.udp_port = kPort;
    static uht::view::Trackers trackers(config);
    creation::profile::Profile game;
    game.cursorGate = false;
    creation::view::Install(d, module.Map(), trackers, config, std::move(game), 0, 0, {}, false);

    code::Fire fire;
    const auto rva = [&](auto* fn) { return static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(fn) - module.Map().base); };
    fire.launch = rva(&Launch);
    fire.autoAim = rva(&AutoAim);
    fire.boundToScreen = rva(&BoundToScreen);
    fire.shooterAt = offsetof(Launched, shooter);
    fire.yawAt = offsetof(Launched, yaw);
    fire.pitchAt = offsetof(Launched, pitch);
    aim::InstallFire(cameraunlock::memory::ProcessMemory(), module.Map(), fire, true);
    uht::view::SetTrackingEnabled(true);
}

// Frames until the head's turn is on the camera, a packet before each.
void TurnTheHead() {
    WSADATA wsa;
    CHECK(WSAStartup(MAKEWORD(2, 2), &wsa) == 0);
    const SOCKET sender = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    CHECK(sender != INVALID_SOCKET);
    sockaddr_in to{};
    to.sin_family = AF_INET;
    to.sin_port = htons(static_cast<u_short>(kPort));
    to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    const double packet[6] = {8, 0, 0, 30, 5, 0};
    const auto turned = [] {
        const creation::view::Shot s = creation::view::LastShot();
        return s.valid && TurnBetween(s.clean.rot, s.view.rot) > 25;
    };
    for (int i = 0; i < 500 && !turned(); ++i) {
        sendto(sender, reinterpret_cast<const char*>(packet), sizeof packet, 0, reinterpret_cast<const sockaddr*>(&to), sizeof to);
        Sleep(10);
        Frame();
    }
    CHECK(turned());
    closesocket(sender);
    WSACleanup();

    const creation::view::Shot s = creation::view::LastShot();
    CHECK(TurnBetween(Get(g_node, kWorldAt).rot, s.view.rot) < 0.1);
    // One actor two degrees above the clean aim, one two above the middle of the drawn view.
    Stand(kUnderTheAim, s.clean, 2);
    Stand(kUnderTheView, s.view, 2);
}

double OffTheCleanAim(const Launched& shot) {
    const creation::view::Shot s = creation::view::LastShot();
    double f[3];
    Axis(s.clean.rot, kO, 0, f);
    const double pitch = shot.pitch, yaw = shot.yaw;
    const double went[3] = {std::cos(pitch) * std::sin(yaw), std::cos(pitch) * std::cos(yaw), std::sin(pitch)};
    const double dot = f[0] * went[0] + f[1] * went[1] + f[2] * went[2];
    return std::acos(std::fmin(1.0, dot)) * 180 / 3.14159265358979323846;
}

void TheFramesSolvePicksUnderTheCleanAim() {
    g_callAutoAim(&g_player, kReach, 0);
    CHECK(g_picked == kUnderTheAim);
}

void AShotPicksAndFliesAlongTheCleanAim() {
    g_callAutoAim(&g_player, kReach, 0);
    const Node before = g_node;
    Launched shot;
    shot.shooter = &g_player;
    g_picked = kNobody;
    CHECK(g_callLaunch(&shot) == 1);
    CHECK(shot.target == kUnderTheAim);
    CHECK(OffTheCleanAim(shot) < 0.1);
    CHECK(std::memcmp(before.bytes, g_node.bytes, sizeof(before.bytes)) == 0);
    TheFramesSolvePicksUnderTheCleanAim();
}

void AShotThatLaunchesAnotherKeepsBoth() {
    const Node before = g_node;
    Launched second, first;
    first.shooter = second.shooter = &g_player;
    first.another = &second;
    g_callLaunch(&first);
    CHECK(first.target == kUnderTheAim && second.target == kUnderTheAim);
    CHECK(OffTheCleanAim(first) < 0.1 && OffTheCleanAim(second) < 0.1);
    CHECK(std::memcmp(before.bytes, g_node.bytes, sizeof(before.bytes)) == 0);
    TheFramesSolvePicksUnderTheCleanAim();
}

bool LaunchFaults(Launched& shot) {
    __try {
        g_callLaunch(&shot);
        return false;
    } __except (GetExceptionCode() == kGameFault ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) {
        return true;
    }
}

// A projection outside any solve is of the drawn view, where this actor stands
// in the middle of the screen from side to side and two degrees up.
void AProjectionOutsideASolveIsDrawn() {
    float at[3] = {}, far3[3] = {};
    CHECK(g_callBound(g_node.bytes, g_bounds[kUnderTheView], at, far3, 0) == 1);
    CHECK(std::hypot(at[0], at[1]) < 0.05);
}

void AFaultInTheGamePutsEverythingBack(bool& throws) {
    const Node before = g_node;
    Launched second, first;
    first.shooter = second.shooter = &g_player;
    first.another = &second;
    throws = true;
    CHECK(LaunchFaults(first));
    throws = false;
    CHECK(std::memcmp(before.bytes, g_node.bytes, sizeof(before.bytes)) == 0);
    AProjectionOutsideASolveIsDrawn();
    AShotPicksAndFliesAlongTheCleanAim();
}

void ASolverThatThrows() { AFaultInTheGamePutsEverythingBack(g_solverThrows); }
void ALaunchThatThrows() { AFaultInTheGamePutsEverythingBack(g_launchThrows); }

}  // namespace

int main() {
    test::Run("install", Install);
    test::Run("turn the head", TurnTheHead);
    test::Run("the frame's solve picks under the clean aim", TheFramesSolvePicksUnderTheCleanAim);
    test::Run("a shot picks and flies along the clean aim", AShotPicksAndFliesAlongTheCleanAim);
    test::Run("a shot that launches another keeps both", AShotThatLaunchesAnotherKeepsBoth);
    test::Run("a projection outside a solve is of the drawn view", AProjectionOutsideASolveIsDrawn);
    test::Run("a solver that throws puts everything back", ASolverThatThrows);
    test::Run("a launch that throws puts everything back", ALaunchThatThrows);
    return test::Tally();
}
