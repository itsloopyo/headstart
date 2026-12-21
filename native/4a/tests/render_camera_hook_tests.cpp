// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// The Redux games' hooks (render_camera_view.cpp), made on functions of this
// exe that stand in for the engine's and do with the camera block what
// discovery.h says the engine's do. A head pose is delivered to the tracker's
// session, and what each stand-in was handed is checked.

#include <Windows.h>
#include <intrin.h>

#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <functional>
#include <iterator>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include <cameraunlock/logging/file_log.h>

#include "aim_hold.h"
#include "frame.h"
#include "view_hook.h"
#include "view_shared.h"

namespace {

using namespace uht::four_a;

constexpr float kM00 = 1.2f, kM11 = 2.1143f, kHudScale = 0.675f;
constexpr double kTargetAt = 2.0;

struct CameraObject {
    float position[4], forward[4], up[4];
};
struct HudObject {
    std::uint8_t ahead[0x20];
    float position[4];
};
struct HudHolder {
    std::uint8_t ahead[8];
    HudObject* hud;
};
struct Player {
    std::uint8_t ahead[0x320];
    float point[4];
};
struct UiContext {
    std::uint8_t ahead[0x10];
    Viewport viewport;
};

alignas(16) float g_block[80];  // rows, view, projection, view-projection, frustum
CameraObject g_cam{};
HudObject g_hud{};
HudHolder g_holderObject{{}, &g_hud};
HudHolder* g_holder = &g_holderObject;
Player g_player{};
UiContext g_ui{{}, {0, 0, 1280, 720}};
float g_hudCameraFov = 1.0f, g_hudScaleFov = kHudScale, g_hudItemFov = 1.0f;

// What the stand-ins do on their next call, and what they saw.
bool g_lookEarly = false, g_lookFromHud = false, g_throwInLook = false;
std::function<void()> g_inLook;
bool g_throwInBuild = false, g_throwInDraw = false;
const float* g_pickReads = nullptr;
std::function<void()> g_inPickBuild, g_afterPickRead, g_afterEyeRead, g_afterRightRead;
std::uintptr_t g_placeReturn = 0;
float g_placed[16];
std::vector<std::uintptr_t> g_drawReturns;
std::vector<Viewport> g_drawnIn;
Viewport g_promptIn{};

void Multiply4(const float* a, const float* b, float* out) {
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c) {
            out[4 * r + c] = 0;
            for (int k = 0; k < 4; ++k) out[4 * r + c] += a[4 * r + k] * b[4 * k + c];
        }
}

// The block's rows, view, projection and view-projection for a camera.
void BuildBlock(const CameraObject& cam, float* block) {
    const Camera c = Handed(cam.position, cam.forward, cam.up);
    const float* const rows[4] = {c.position, c.forward, c.up, c.right};
    for (int r = 0; r < 4; ++r) std::memcpy(block + 4 * r, rows[r], 16);
    float* const view = block + 16;
    const float* const axes[3] = {c.right, c.up, c.forward};
    std::memset(view, 0, 64);
    for (int a = 0; a < 3; ++a)
        for (int i = 0; i < 3; ++i) view[4 * i + a] = axes[a][i], view[12 + a] -= c.position[i] * axes[a][i];
    view[15] = 1;
    const float projection[16] = {kM00, 0, 0, 0, 0, kM11, 0, 0, 0, 0, 1.001f, 1, 0, 0, -0.05f, 0};
    std::memcpy(block + 32, projection, 64);
    Multiply4(view, projection, block + 48);
}

// Runs what a test left to happen at this point, once.
void Happen(std::function<void()>& at) {
    if (!at) return;
    const std::function<void()> run = std::move(at);
    at = nullptr;
    run();
}

__declspec(noinline) void StandInFrustumBuild(void* planes, const void* viewProjection, std::uint32_t) {
    if (planes != g_block + 64) {
        if (g_throwInBuild) throw std::runtime_error("frustum");
        Happen(g_inPickBuild);
    }
    std::memcpy(planes, viewProjection, 64);
}
__declspec(noinline) void StandInFrustumFinish(void* planes) { static_cast<volatile float*>(planes)[0] = static_cast<float*>(planes)[0]; }

__declspec(noinline) std::uintptr_t StandInUpdate(void* camera, std::uintptr_t flag) {
    BuildBlock(*static_cast<CameraObject*>(camera), g_block);
    StandInFrustumBuild(g_block + 64, g_block + 48, 0);
    return flag + 1;
}

__declspec(noinline) std::uintptr_t StandInEye(void*, float* position, float* forward) {
    std::memcpy(position, g_block, 16);
    std::memcpy(forward, g_block + 4, 16);
    Happen(g_afterEyeRead);
    return 1;
}
__declspec(noinline) std::uintptr_t StandInEyeFrame(void* entity, float* position, float* forward, float* right) {
    StandInEye(entity, position, forward);
    std::memcpy(right, g_block + 12, 16);
    Happen(g_afterRightRead);
    return 2;
}

__declspec(noinline) std::uintptr_t StandInPick(void*, void* planes, float* position, float* forward) {
    const float* const block = g_pickReads ? g_pickReads : g_block;
    g_pickReads = nullptr;
    std::memcpy(position, block, 16);
    std::memcpy(forward, block + 4, 16);
    Happen(g_afterPickRead);
    StandInFrustumBuild(planes, block + 48, 0);
    return 1;
}

__declspec(noinline) std::uintptr_t StandInPlace(void*, float* matrix, float) {
    if (!g_placeReturn) g_placeReturn = reinterpret_cast<std::uintptr_t>(_ReturnAddress());
    std::memcpy(g_placed, matrix, sizeof(g_placed));
    return 1;
}
__declspec(noinline) std::uintptr_t StandInHudManager(void* manager, std::uintptr_t, std::uintptr_t, std::uintptr_t) {
    float matrix[16];
    std::memcpy(matrix, g_block + 12, 16);
    std::memcpy(matrix + 4, g_block + 8, 16);
    std::memcpy(matrix + 8, g_block + 4, 16);
    std::memcpy(matrix + 12, g_block, 16);
    const std::uintptr_t result = StandInPlace(manager, matrix, 0);
    std::memcpy(static_cast<HudObject*>(manager)->position, g_block, 16);
    return result + 1;
}

__declspec(noinline) void StandInSetViewport(void* context, std::int32_t x, std::int32_t y, std::int32_t width, std::int32_t height, float, float) {
    static_cast<UiContext*>(context)->viewport = {x, y, width, height};
}
__declspec(noinline) std::uintptr_t StandInElementDraw(void*, float, std::uintptr_t, float, std::uintptr_t, std::uintptr_t, std::uintptr_t) {
    g_drawReturns.push_back(reinterpret_cast<std::uintptr_t>(_ReturnAddress()));
    g_drawnIn.push_back(g_ui.viewport);
    if (g_throwInDraw) throw std::runtime_error("draw");
    return 7;
}
__declspec(noinline) std::uintptr_t StandInPromptDraw(void*, float alpha, std::uintptr_t held, std::uintptr_t) {
    g_promptIn = g_ui.viewport;
    return held + static_cast<std::uintptr_t>(alpha);
}
// Two ticks of the crosshair, then an element that is not one.
__declspec(noinline) std::uintptr_t StandInHudDraw() {
    std::uintptr_t sum = StandInElementDraw(&g_ui, 1, 0, 0, 0, 0, 0);
    sum += StandInElementDraw(&g_ui, 1, 1, 0, 0, 0, 0);
    sum += StandInElementDraw(&g_ui, 1, 2, 0, 0, 0, 0);
    return sum;
}

__declspec(noinline) std::uintptr_t StandInLook(void* player, std::uintptr_t, std::uintptr_t, std::uintptr_t) {
    if (g_lookEarly) return 0;
    const float* const from = g_lookFromHud ? g_holder->hud->position : g_cam.position;
    float point[4] = {};
    Happen(g_inLook);
    if (g_throwInLook) throw std::runtime_error("look");
    for (int i = 0; i < 3; ++i) point[i] = from[i] + static_cast<float>(kTargetAt) * g_cam.forward[i];
    std::memcpy(static_cast<Player*>(player)->point, point, 16);
    return 1;
}

// Calls that the compiler cannot see through, since each entry is hooked.
template <class Fn>
Fn* Entry(Fn* fn) {
    Fn* volatile held = fn;
    return held;
}

std::string ReadFile(const std::wstring& path) {
    std::ifstream in(path.c_str());
    return {std::istreambuf_iterator<char>(in), {}};
}

}  // namespace

void RenderCameraHooks(bool (*check)(bool, const std::string&)) {
    std::printf("The Redux games' hooks\n");
    const std::uintptr_t base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    const auto rva = [base](const auto* at) { return static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(at) - base); };
    const auto same = [](const float* a, const float* b, int n, double tolerance) {
        for (int i = 0; i < n; ++i)
            if (!(std::fabs(double(a[i]) - b[i]) <= tolerance)) return false;
        return true;
    };

    wchar_t temp[MAX_PATH];
    GetTempPathW(MAX_PATH, temp);
    const std::wstring logFile = std::wstring(temp) + L"uht-4a-hooks-" + std::to_wstring(GetCurrentProcessId()) + L".log";
    cameraunlock::logging::Open(logFile);

    // The game's own camera: pitched and yawed, away from the world's middle.
    const float level[3] = {0, 0, 1}, up[3] = {0, 1, 0}, at[3] = {2, 3, 4};
    const auto put = [&](double yaw) {
        const Camera c = ToEngine({{350, -120, 160}, {-6, yaw, 0}}, Handed(at, level, up));
        std::memcpy(g_cam.position, c.position, 16);
        std::memcpy(g_cam.forward, c.forward, 16);
        std::memcpy(g_cam.up, c.up, 16);
    };
    put(40);

    // The return addresses the hooks go by, read before there are any.
    Entry(StandInUpdate)(&g_cam, 0);
    Entry(StandInHudManager)(&g_hud, 0, 0, 0);
    Entry(StandInHudDraw)();

    Resolved found;
    found.pipeline.kind = BuilderKind::RenderCamera;
    found.pipeline.viewBuilder = rva(&StandInUpdate);
    found.pipeline.cameraBlock = rva(g_block);
    found.pipeline.cameraPosition = 0, found.pipeline.cameraForward = 0x10, found.pipeline.cameraUp = 0x20;
    found.pipeline.frustum = 0x100;
    found.pipeline.frustumBuild = rva(&StandInFrustumBuild), found.pipeline.frustumFinish = rva(&StandInFrustumFinish);
    found.rows = {0, 0x10, 0x20, 0x30};
    found.eye = {rva(&StandInEye), rva(&StandInEyeFrame)};
    found.projectionM11 = kBlockProjection + kM11FromM00;
    found.pick = {rva(&StandInPick)};
    found.hud = {rva(&StandInHudManager), rva(&StandInPlace), static_cast<std::uint32_t>(g_placeReturn - base)};
    found.hudFov = {rva(&g_hudCameraFov), rva(&g_hudScaleFov), rva(&g_hudItemFov)};
    found.crosshair = {rva(&StandInElementDraw),
                       {static_cast<std::uint32_t>(g_drawReturns[0] - base), static_cast<std::uint32_t>(g_drawReturns[1] - base)},
                       rva(&StandInSetViewport), rva(&g_ui), offsetof(UiContext, viewport), rva(&StandInHudDraw)};
    found.prompt = {rva(&StandInPromptDraw)};
    found.look = {rva(&StandInLook), offsetof(Player, point), rva(&g_holder), offsetof(HudHolder, hud), offsetof(HudObject, position)};
    profile::Profile prof;
    prof.crosshair = prof.weapon = "backend: the stand-ins";

    cameraunlock::UdpReceiver receiver;
    uht::view::Session session(receiver);
    session.SetLocalSmoothing(0.0f);
    uht::hold::ResetForTest();
    view::Install(found, base, session, prof, 1.0);

    // A clock the test steps, so the pose is settled after a set number of frames.
    std::int64_t nowUs = 1'000'000'000;
    uht::view::PoseApplier applier(session, [&] { return nowUs; });
    view::g_context.applier = &applier;
    sockaddr_in tracker{};
    tracker.sin_family = AF_INET;
    tracker.sin_port = htons(4242);
    tracker.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    const double packet[6] = {-15.0, 4.0, 0.0, 20.0, -5.0, 0.0};
    const auto update = [&] {
        nowUs += 5000;
        cameraunlock::detail::UdpReceiverTestAccess::Deliver(receiver, packet, sizeof(packet), tracker, nowUs);
        return Entry(StandInUpdate)(&g_cam, 0);
    };
    // The aim's depth is eased on the real clock.
    const auto look = [&] { return Entry(StandInLook)(&g_player, 0, 0, 0); };
    const auto settleDepth = [&] {
        for (int i = 0; i < 4; ++i) {
            look();
            update();
            Sleep(150);
        }
        look();
        update();
    };
    for (int i = 0; i < 200; ++i) update();

    float clean[80];
    BuildBlock(g_cam, clean);
    const float* const cleanVp = clean + 48;
    check(!same(g_block + 4, clean + 4, 3, 0.05) && !same(g_block, clean, 3, 0.05), "the update leaves the head's turn and lean on the block");
    check(uht::hold::NotInPlace().empty(), "with every part found none is reported out of place: " + uht::hold::NotInPlace());

    // The use pick.
    float planes[16], position[4], forward[4];
    const auto pickIsClean = [&](const float* block) {
        return same(position, block, 3, 1e-4) && same(forward, block + 4, 3, 1e-4) && same(planes, block + 48, 16, 2e-3);
    };
    check(Entry(StandInPick)(&g_player, planes, position, forward) == 1 && same(planes, cleanVp, 16, 2e-3), "the pick's frustum is the clean camera's");
    check(same(position, clean, 3, 1e-4) && same(forward, clean + 4, 3, 1e-4), "and its position and forward are the clean camera's");
    float direct[16];
    Entry(StandInFrustumBuild)(direct, g_block + 48, 0);
    check(same(direct, g_block + 48, 16, 0), "a frustum built outside the pick is left as it was asked for");

    // An update that writes the rows the pick reads and publishes them only
    // once the pick has built its frustum.
    put(43);
    update();
    float next[80], nextClean[80];
    std::memcpy(next, g_block, sizeof(next));
    BuildBlock(g_cam, nextClean);
    put(40);
    update();
    g_pickReads = next;
    g_inPickBuild = [&] {
        put(43);
        std::thread(update).join();
    };
    Entry(StandInPick)(&g_player, planes, position, forward);
    check(same(next, g_block, 16, 0), "the update raced here leaves the rows the pick had read");
    check(pickIsClean(nextClean), "a pick whose update published behind its frustum is run again, off the clean camera");
    put(40);
    update();
    // One that read the last frame's rows just before the next was published.
    g_afterPickRead = [&] {
        put(43);
        std::thread(update).join();
    };
    Entry(StandInPick)(&g_player, planes, position, forward);
    check(pickIsClean(nextClean), "and so is one whose rows were a frame old by the time its frustum was built");
    put(40);
    update();

    // The eye the shot is fired from, off the clean camera whichever side of its read an update publishes.
    float right[4];
    const auto next43 = [&] {
        put(43);
        std::thread(update).join();
    };
    check(Entry(StandInEye)(&g_player, position, forward) == 1 && same(position, clean, 3, 1e-4) && same(forward, clean + 4, 3, 1e-4),
          "the player's eye is the clean camera's");
    g_afterEyeRead = next43;
    Entry(StandInEye)(&g_player, position, forward);
    check(same(position, nextClean, 3, 1e-4) && same(forward, nextClean + 4, 3, 1e-4), "and so is one read just before the next frame was published");
    put(40);
    update();
    check(Entry(StandInEyeFrame)(&g_player, position, forward, right) == 2 && same(right, clean + 12, 3, 1e-4), "its right is the clean camera's too");
    g_afterRightRead = next43;
    Entry(StandInEyeFrame)(&g_player, position, forward, right);
    check(same(position, nextClean, 3, 1e-4) && same(forward, nextClean + 4, 3, 1e-4) && same(right, nextClean + 12, 3, 1e-4),
          "and one read just before the next frame was published is that frame's, all of it");
    put(40);
    update();

    g_throwInBuild = true;
    bool threw = false;
    try {
        Entry(StandInPick)(&g_player, planes, position, forward);
    } catch (const std::runtime_error&) {
        threw = true;
    }
    g_throwInBuild = false;
    Entry(StandInFrustumBuild)(direct, g_block + 48, 0);
    check(threw && same(direct, g_block + 48, 16, 0), "a pick that throws leaves no turn behind for the next frustum");

    // The crosshair, the prompt and the gun, on what the aim meets.
    settleDepth();
    float target[4] = {0, 0, 0, 1}, clip[4] = {};
    for (int i = 0; i < 3; ++i) target[i] = g_cam.position[i] + static_cast<float>(kTargetAt) * g_cam.forward[i];
    for (int c = 0; c < 4; ++c)
        for (int k = 0; k < 4; ++k) clip[c] += target[k] * g_block[48 + 4 * k + c];
    const double x = clip[0] / clip[3], y = clip[1] / clip[3];
    const Viewport ui = g_ui.viewport;
    const auto onTarget = [&](const Viewport& v) {
        return std::fabs(v.x - x * 640) <= 1.5 && std::fabs(v.y + y * 360) <= 1.5 && v.width == 1280 && v.height == 720;
    };
    const auto isUi = [&](const Viewport& v) { return std::memcmp(&v, &ui, sizeof(v)) == 0; };
    // Where the clean aim is as a direction, which the lean puts it off by.
    double along = 0, across = 0;
    for (int i = 0; i < 3; ++i) along += double(g_cam.forward[i]) * g_block[4 + i], across += double(g_cam.forward[i]) * g_block[12 + i];
    check(std::fabs(kM00 * across / along - x) * 640 > 20, "the lean's parallax on the target is over 20 pixels");
    g_drawnIn.clear();
    const std::uintptr_t drew = Entry(StandInHudDraw)();
    check(drew == 21 && g_drawnIn.size() == 3 && onTarget(g_drawnIn[0]) && onTarget(g_drawnIn[1]), "the crosshair's ticks are drawn on what the shot hits");
    check(g_drawnIn.size() == 3 && isUi(g_drawnIn[2]) && isUi(g_ui.viewport), "another element is not, and the viewport is put back");
    check(Entry(StandInPromptDraw)(&g_ui, 1.0f, 4, 0) == 5 && onTarget(g_promptIn) && isUi(g_ui.viewport), "the use prompt is drawn there too");
    g_throwInDraw = true;
    threw = false;
    try {
        Entry(StandInHudDraw)();
    } catch (const std::runtime_error&) {
        threw = true;
    }
    g_throwInDraw = false;
    check(threw && isUi(g_ui.viewport), "a draw that throws leaves the viewport where it was");

    const auto gunAt = [&](double& gx, double& gy) {
        Entry(StandInHudManager)(&g_hud, 0, 0, 0);
        const double hudM11 = 1.0 / std::tan(kHudScale * std::atan(1.0 / kM11));
        double a = 0, r = 0, u = 0;
        for (int i = 0; i < 3; ++i)
            a += double(g_placed[8 + i]) * g_block[4 + i], r += double(g_placed[8 + i]) * g_block[12 + i], u += double(g_placed[8 + i]) * g_block[8 + i];
        gx = hudM11 * kM00 / kM11 * r / a, gy = hudM11 * u / a;
    };
    double gx = 0, gy = 0;
    gunAt(gx, gy);
    check(std::fabs(gx - x) < 2e-3 && std::fabs(gy - y) < 2e-3, "the gun points at what the shot hits");

    // A ray that starts from the hud manager's position, which is head-posed.
    std::memset(g_player.point, 0, sizeof(g_player.point));
    g_lookFromHud = true;
    look();
    g_lookFromHud = false;
    check(same(g_player.point, target, 3, 1e-4), "a look ray cast from the hud manager's position starts at the clean camera's");
    check(same(g_hud.position, g_block, 3, 0), "and the hud manager's position is as it left it after");

    // The manager moving on while the ray is out keeps what it wrote.
    const float movedTo[4] = {5, 6, 7, 0};
    g_inLook = [&] { std::memcpy(g_hud.position, movedTo, sizeof(movedTo)); };
    look();
    check(same(g_hud.position, movedTo, 3, 0), "a position the hud manager writes while the ray is out stays");
    Entry(StandInHudManager)(&g_hud, 0, 0, 0);

    float before[4];
    std::memcpy(before, g_player.point, sizeof(before));
    g_throwInLook = true;
    threw = false;
    try {
        look();
    } catch (const std::runtime_error&) {
        threw = true;
    }
    g_throwInLook = false;
    check(threw && same(g_hud.position, g_block, 3, 0), "a look ray that throws leaves the hud manager's position as it was");
    check(std::memcmp(before, g_player.point, sizeof(before)) == 0, "and the player's point");

    // No hud manager, and nothing that holds one.
    const auto lookAlone = [&] {
        std::memset(g_player.point, 0, sizeof(g_player.point));
        return look() == 1 && same(g_player.point, target, 3, 1e-4);
    };
    g_holderObject.hud = nullptr;
    check(lookAlone(), "a look ray cast with no hud manager is the game's own");
    g_holderObject.hud = &g_hud;
    g_holder = nullptr;
    check(lookAlone(), "and so is one with nothing that holds a hud manager");
    g_holder = &g_holderObject;

    // A ray that returns early writes nothing, so its old point ages.
    std::memcpy(before, g_player.point, sizeof(before));
    g_lookEarly = true;
    look();
    check(std::memcmp(before, g_player.point, sizeof(before)) == 0, "a look ray that returns early leaves the player's point as it was");
    Sleep(300);
    settleDepth();
    g_lookEarly = false;
    g_drawnIn.clear();
    Entry(StandInHudDraw)();
    check(std::fabs(g_drawnIn[0].x - kM00 * across / along * 640) <= 1.5, "and with none written for a while the aim has no depth");

    // The parts that were not found.
    const auto says = [&](Resolved r) {
        uht::hold::ResetForTest();
        view::SayFeatures(r, prof, false);
        return uht::hold::NotInPlace();
    };
    const auto has = [](const std::string& in, const char* what) { return in.find(what) != std::string::npos; };
    Resolved without = found;
    without.pick = {};
    std::string missing = says(without);
    check(has(missing, "the pick is not in place") && !has(missing, "crosshair") && !has(missing, "weapon-view"), "a pick not found is out of place alone: " + missing);
    without = found;
    without.look = {};
    missing = says(without);
    check(has(missing, "the crosshair is not in place") && has(missing, "the weapon-view is not in place") && has(missing, "look ray") && !has(missing, "pick"),
          "with no look ray the crosshair and the gun are out of place: " + missing);
    without = found;
    without.prompt = {};
    missing = says(without);
    check(missing.empty(), "a prompt not found is no part of the aim: " + missing);
    check(says(found).empty(), "and with everything found again nothing is");
    cameraunlock::logging::Close();
    const std::string log = ReadFile(logFile);
    const std::size_t off = log.rfind("feature: use-prompt off: discovery did not find the use prompt's draw");
    check(off != std::string::npos && log.find("feature: use-prompt on") < off && log.rfind("feature: use-prompt on") > off,
          "the prompt has a feature line of its own, on and off");
    DeleteFileW(logFile.c_str());
}
