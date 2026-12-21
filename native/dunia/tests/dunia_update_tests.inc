// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// dunia_update.cpp's own detours, over functions of this program that stand in
// for the game's: a pawn camera's update, the cameras' base update and the ray
// query.
namespace fake {

struct Camera {
    std::uintptr_t vtable = 0;
    std::uint8_t bytes[0x40] = {};
};
constexpr std::uint32_t kActive = 0x19, kLive = 0x1A;
constexpr std::uintptr_t kVehicleVtable = 0x1000, kPawnVtable = 0x2000;

volatile int g_firstPawn = 0, g_pawn = 0, g_base = 0;
int g_casts = 0;
void* g_ignored = nullptr;
std::uint8_t g_owner[0x20] = {}, g_body[0x20] = {}, g_collider[0x20] = {}, g_world[0x20] = {};
void* g_worldAt = g_world;
std::uint8_t g_eyeTracker[0x40] = {};
void* g_eyeTrackerAt = g_eyeTracker;

__declspec(noinline) void __fastcall FirstPawnUpdate(void*, float, std::uint32_t, void*) { for (int i = 0; i < 3; ++i) g_firstPawn = g_firstPawn + 1; }
__declspec(noinline) void __fastcall PawnUpdate(void*, float, std::uint32_t, void*) { for (int i = 0; i < 5; ++i) g_pawn = g_pawn + 1; }
__declspec(noinline) void* __fastcall BaseUpdate(void* camera, float, std::uint32_t, void*) {
    for (int i = 0; i < 7; ++i) g_base = g_base + 1;
    return camera;
}
void* __fastcall Owner(void*) { return g_owner; }
void* __fastcall Body(void*, std::uint32_t) { return g_body; }
void* __fastcall Collider(void*) { return g_collider; }
void __fastcall Construct(void*, std::uint32_t, std::uint32_t) {}
void __fastcall Destroy(void*) {}
// Nothing in the way.
std::uintptr_t __fastcall Cast(void*, const void*, const void*, void*, const void*, void* ignored, std::uint32_t, bool) {
    ++g_casts;
    g_ignored = ignored;
    return 0;
}

template <class Fn>
std::uintptr_t At(Fn fn) { return reinterpret_cast<std::uintptr_t>(fn); }

}  // namespace fake

void CameraInUse() {
    namespace up = duniaupdate;
    dunia::ray::Query q;
    q.query = fake::At(&fake::Cast);
    q.filterConstruct = fake::At(&fake::Construct);
    q.filterDestroy = q.hitsDestroy = fake::At(&fake::Destroy);
    q.world = fake::At(&fake::g_worldAt);
    q.countAt = 8;
    q.stride = 0x18;
    q.owner = fake::At(&fake::Owner);
    q.body = fake::At(&fake::Body);
    q.collider = fake::At(&fake::Collider);
    q.live = 8 + fake::kLive;
    q.eyeTracker = dunia::ray::EyeTracker{fake::At(&fake::g_eyeTrackerAt), 0x18};
    up::Options options;
    options.leanRadiusCm = 10.0;
    options.aim = true;
    options.vehicles.emplace();
    options.vehicles->vtables.fill(fake::kVehicleVtable);
    options.vehicles->pawn = fake::kPawnVtable;
    options.vehicles->active = 8 + fake::kActive;

    fake::Camera pawn, vehicle;
    pawn.vtable = fake::kPawnVtable;
    vehicle.vtable = fake::kVehicleVtable;
    pawn.bytes[fake::kLive] = pawn.bytes[fake::kActive] = vehicle.bytes[fake::kActive] = 1;
    const auto run = [](auto fn, fake::Camera& camera) {
        volatile auto call = fn;
        call(&camera, 0.016f, 0, nullptr);
    };

    // The hook on the vehicle cameras' update does not take: it says why, and
    // the player's own camera still counts as play.
    q.update = fake::At(&fake::FirstPawnUpdate);
    options.vehicles->update = fake::At(&fake::g_worldAt);
    CHECK(up::Install(q, options).find("the cameras' own update") != std::string::npos);
    CHECK(!up::PlayerCameraUpdating());
    run(&fake::FirstPawnUpdate, pawn);
    CHECK(fake::g_firstPawn == 3 && up::PlayerCameraUpdating());

    q.update = fake::At(&fake::PawnUpdate);
    options.vehicles->update = fake::At(&fake::BaseUpdate);
    CHECK(up::Install(q, options).empty());
    vehicle.bytes[fake::kActive] = 0;
    Sleep(1100);
    run(&fake::BaseUpdate, vehicle);
    CHECK(!up::PlayerCameraUpdating());
    vehicle.bytes[fake::kActive] = 1;
    run(&fake::BaseUpdate, vehicle);
    CHECK(up::PlayerCameraUpdating());
}
