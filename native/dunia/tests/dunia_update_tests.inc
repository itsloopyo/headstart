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
// A wall across Dunia's Y, this far along it; 0 for nothing in the way.
float g_wallM = 0;
struct Hit {
    float point[3], normal[3];
} g_hit;
std::uintptr_t __fastcall Cast(void*, const float* start, const float* segment, void* hits, const void*, void* ignored, std::uint32_t, bool) {
    ++g_casts;
    g_ignored = ignored;
    if (g_wallM == 0 || start[1] + segment[1] < g_wallM) return 0;
    g_hit = {{start[0], g_wallM, start[2]}, {0, -1, 0}};
    const Hit* list = &g_hit;
    const std::uint32_t count = 1;
    std::memcpy(hits, &list, sizeof(list));
    std::memcpy(static_cast<std::uint8_t*>(hits) + 8, &count, sizeof(count));
    return 1;
}

template <class Fn>
void RunUpdate(Fn fn, Camera& camera) {
    volatile auto call = fn;
    call(&camera, 0.016f, 0, nullptr);
}
void PawnUpdateNow(Camera& camera) { RunUpdate(&PawnUpdate, camera); }
void BaseUpdateNow(Camera& camera) { RunUpdate(&BaseUpdate, camera); }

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
    const auto run = [](auto fn, fake::Camera& camera) { fake::RunUpdate(fn, camera); };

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
    view::SetTrackingEnabled(true);
    const view::LeanQuery lean = up::Lean();
    const auto ask = [&](float distance = 20.0f) { return lean.query(lean.context, {0, 0, 0}, {1, 0, 0}, distance); };

    // On foot the lean and the shot are answered from the pawn's camera.
    ask();
    up::AskAim({0, 0, 0}, {0, 1, 0}, 500);
    run(&fake::PawnUpdate, pawn);
    CHECK(fake::g_casts > 0 && fake::g_ignored == fake::g_collider);
    CHECK(ask().queried && !ask().blocked);
    CHECK(up::AimDistance().has_value());

    // A vehicle's camera out of use changes nothing.
    vehicle.bytes[fake::kActive] = 0;
    run(&fake::BaseUpdate, vehicle);
    CHECK(!ask().blocked && up::AimDistance().has_value());

    // In use, it holds the game's eye tracker, drops what the pawn's camera
    // answered, casts nothing and brings the lean back to nothing.
    vehicle.bytes[fake::kActive] = 1;
    fake::g_eyeTracker[0x18] = fake::g_eyeTracker[0x19] = 1;
    const int casts = fake::g_casts;
    run(&fake::BaseUpdate, vehicle);
    CHECK(fake::g_base == 14);
    CHECK(fake::g_eyeTracker[0x18] == 0);
    CHECK(!up::AimDistance());
    CHECK(ask().queried && ask().blocked);
    Sleep(300);
    run(&fake::BaseUpdate, vehicle);
    CHECK(up::PlayerCameraUpdating());
    CHECK(ask().blocked && ask().distance == 0);
    cameraunlock::camera::LeanClamp clamp;
    CHECK(clamp.Apply({0, 0, 0}, {15, 0, 0}, 0.016f, lean.query, lean.context).Magnitude() == 0);
    CHECK(fake::g_casts == casts);

    // The eye tracker goes back from a vehicle as well.
    view::SetTrackingEnabled(false);
    run(&fake::BaseUpdate, vehicle);
    CHECK(fake::g_eyeTracker[0x19] == 0);
    view::SetTrackingEnabled(true);

    // On foot again the lean stays held until that camera has cast one from its
    // own eye, and then eases out.
    run(&fake::PawnUpdate, pawn);
    CHECK(fake::g_casts == casts);
    CHECK(ask().blocked && ask().distance == 0);
    run(&fake::PawnUpdate, pawn);
    CHECK(ask().queried && !ask().blocked);
    const float eased = clamp.Apply({0, 0, 0}, {15, 0, 0}, 0.016f, lean.query, lean.context).Magnitude();
    CHECK(eased > 0 && eased < 5);
}

void VehicleLeanHold() {
    using dunia::vehicle::kEaseMs;
    using V = cameraunlock::math::Vec3;
    const V eye{0, 0, 0}, beside{0, 30, 0}, away{0, 500, 0};
    {
        dunia::vehicle::LeanHold h;
        CHECK(!h.Use(false, 1000) && !h.Allowed(eye, 20, 1000));
        // Leaning 12 of the 20 cm asked for: down from the 12, whatever is asked.
        h.Leaned(12, 1000);
        CHECK(h.Use(true, 1000) && !h.Use(true, 1010));
        CHECK(Near(*h.Allowed(eye, 20, 1000), 12.0f) && Near(*h.Allowed(beside, 40, 1000 + kEaseMs / 2), 6.0f));
        CHECK(*h.Allowed(beside, 3, 1000 + kEaseMs / 2) == 3);
        CHECK(*h.Allowed(beside, 20, 1000 + kEaseMs) == 0);
        // An answer in flight as the vehicle's camera came in does not let go of it.
        h.Answered();
        CHECK(*h.Allowed(beside, 20, 5000) == 0);
        // Back and forth before the pawn's camera answers: held at zero throughout.
        CHECK(h.Use(false, 6000) && *h.Allowed(beside, 20, 6000) == 0);
        CHECK(h.Use(true, 6010) && *h.Allowed(beside, 20, 6010) == 0);
        CHECK(h.Use(false, 6020));
        h.Answered();
        CHECK(!h.Allowed(beside, 20, 6030));
    }
    // Back on foot inside the ease, and in again: down from where it was.
    {
        dunia::vehicle::LeanHold h;
        h.Allowed(eye, 20, 1000);
        h.Leaned(20, 1000);
        h.Use(true, 1000);
        h.Use(false, 1000 + kEaseMs / 4);
        CHECK(Near(*h.Allowed(eye, 20, 1000 + kEaseMs / 4), 15.0f, 0.2f));
        h.Use(true, 1000 + kEaseMs / 2);
        CHECK(Near(*h.Allowed(eye, 20, 1000 + kEaseMs / 2), 10.0f));
    }
    // A cut to an eye no lean was checked at, on the first view or a later one.
    {
        dunia::vehicle::LeanHold h;
        h.Allowed(eye, 20, 1000);
        h.Leaned(20, 1000);
        h.Use(true, 1000);
        CHECK(*h.Allowed(eye, 20, 1010) > 0);
        CHECK(*h.Allowed(away, 20, 1020) == 0 && *h.Allowed(away, 20, 1030) == 0);
    }
    // A lean from a view long gone is not eased from.
    {
        dunia::vehicle::LeanHold h;
        h.Leaned(20, 1000);
        h.Use(true, 9000);
        CHECK(*h.Allowed(eye, 20, 9000) == 0);
    }
}

// On foot at a wall that leaves no lean, then a vehicle's camera comes in, near
// the eye or cut to another place, with the clamp run as PoseApplier runs it.
void ALeanAtAWallDoesNotGrowInAVehicle() {
    namespace up = duniaupdate;
    using V = cameraunlock::math::Vec3;
    const view::LeanQuery lean = up::Lean();
    fake::Camera pawn, vehicle;
    pawn.vtable = fake::kPawnVtable;
    vehicle.vtable = fake::kVehicleVtable;
    pawn.bytes[fake::kLive] = pawn.bytes[fake::kActive] = vehicle.bytes[fake::kActive] = 1;
    for (const bool cut : {false, true}) {
        cameraunlock::camera::LeanClamp clamp;
        clamp.SetSettings({0.0f, 0.9f});
        V eye{0, 0, 0};
        const auto draw = [&] {
            const float cm = clamp.Apply(eye, {20, 0, 0}, 0.016f, lean.query, lean.context).Magnitude();
            up::NoteLean(cm);
            return cm;
        };
        fake::g_wallM = 0.05f;
        for (int i = 0; i < 3; ++i) {
            draw();
            fake::PawnUpdateNow(pawn);
        }
        const float atWall = draw();
        CHECK(atWall < 1);
        fake::BaseUpdateNow(vehicle);
        if (cut) eye = {0, 500, 0}, clamp.Reset();
        for (int i = 0; i < 20; ++i) {
            const float cm = draw();
            CHECK(cm <= atWall + 1e-3f && (!cut || cm == 0));
            Sleep(15);
        }
        // Out again with nothing in the way, for the next round.
        fake::g_wallM = 0;
        fake::PawnUpdateNow(pawn);
        draw();
        fake::PawnUpdateNow(pawn);
    }
}
