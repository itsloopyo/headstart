// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <array>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

#include "check.h"
#include "dawn_math.h"
#include "discover.h"

using namespace uht;
using namespace uht::dawn;

namespace {

using uht::test::Near;

// A camera at (1, 2, 3) m looking down world +Y (the world is right-handed,
// +Z up): its right is +X, its up +Z, its back -Y.
const float kLookingDownY[12] = {1, 0, 0, 0, 0, 1, 0, -1, 0, 1, 2, 3};

void TheCamerasRowsReadAsAView() {
    const auto t = ReadTransform(kLookingDownY);
    CHECK(t.has_value());
    Vec3 eye;
    Rot view;
    ToShared(*t, eye, view);
    // World +Y is the shared frame's -Y: looking left of the shared X axis.
    CHECK(Near(view.yaw, -90, 1e-9) && Near(view.pitch, 0, 1e-9) && Near(view.roll, 0, 1e-9));
    CHECK(Near(eye.x, 100) && Near(eye.y, -200) && Near(eye.z, 300));
}

void AViewWrittenBackIsTheSameRows() {
    const auto t = ReadTransform(kLookingDownY);
    Vec3 eye;
    Rot view;
    ToShared(*t, eye, view);
    float out[12];
    WriteTransform(FromShared(*t, eye, view), out);
    for (int i = 0; i < 12; ++i) CHECK(Near(out[i], kLookingDownY[i], 1e-5));
    // Pitched up 30 degrees: the forward climbs, the up leans back.
    Rot up = view;
    up.pitch = 30;
    WriteTransform(FromShared(*t, eye, up), out);
    const auto turned = ReadTransform(out);
    CHECK(turned && Near(turned->Forward().z, 0.5, 1e-6) && Near(turned->up.y, -0.5, 1e-6));
}

void RowsThatAreNoCameraAreRefused() {
    float m[12];
    std::memcpy(m, kLookingDownY, sizeof m);
    m[0] = 0;  // a zero axis
    CHECK(!ReadTransform(m));
    std::memcpy(m, kLookingDownY, sizeof m);
    m[4] = 1;  // up no longer square to right
    CHECK(!ReadTransform(m));
}

// An image with one class's RTTI and a vtable whose slots point at code.
struct Fake {
    std::vector<std::uint8_t> bytes = std::vector<std::uint8_t>(0x4000, 0xCC);
    std::uint64_t base = 0x140000000;

    void Put(std::size_t at, const void* p, std::size_t n) { std::memcpy(bytes.data() + at, p, n); }
    void U32(std::size_t at, std::uint32_t v) { Put(at, &v, 4); }
    void U64(std::size_t at, std::uint64_t v) { Put(at, &v, 8); }
    found::Image View() const { return {bytes.data(), bytes.size(), base}; }

    // Type descriptor at 0x100, its COL at 0x200, the vtable at 0x308 with
    // `slots` functions at 0x1000 + 0x100 * i.
    Fake(const std::string& name, const std::vector<std::vector<std::uint8_t>>& slots) {
        Put(0x110, name.c_str(), name.size() + 1);
        U32(0x200, 1);
        U32(0x204, 0);
        U32(0x20C, 0x100);
        U32(0x214, 0x200);
        U64(0x300, base + 0x200);
        for (std::size_t i = 0; i < slots.size(); ++i) {
            U64(0x308 + 8 * i, base + 0x1000 + 0x100 * i);
            Put(0x1000 + 0x100 * i, slots[i].data(), slots[i].size());
        }
    }
};

// A render call in the shape FindCameraNode matches: `this` kept in rbp across a
// call that copies the projection out of the node (four movaps from
// [rcx+0x100]), then three movups rows at +0x40.
const std::vector<std::uint8_t> kRender = {
    0x48, 0x8B, 0xE9,                    // mov rbp, rcx
    0xE8, 0x0D, 0x00, 0x00, 0x00,        // call the copy below
    0x0F, 0x10, 0x4D, 0x40,              // movups xmm1, [rbp+0x40]
    0x0F, 0x10, 0x45, 0x50,              // movups xmm0, [rbp+0x50]
    0x0F, 0x10, 0x65, 0x60,              // movups xmm4, [rbp+0x60]
    0xC3,                                // ret
    0x0F, 0x28, 0x81, 0x00, 0x01, 0, 0,  // movaps xmm0, [rcx+0x100]
    0x0F, 0x28, 0x89, 0x10, 0x01, 0, 0,  // movaps xmm1, [rcx+0x110]
    0x0F, 0x28, 0x91, 0x20, 0x01, 0, 0,  // movaps xmm2, [rcx+0x120]
    0x0F, 0x28, 0x99, 0x30, 0x01, 0, 0,  // movaps xmm3, [rcx+0x130]
    0xC3};                               // ret
// A slot that reads a field of `this` first.
const std::vector<std::uint8_t> kGetter = {
    0x8B, 0x41, 0x10,  // mov eax, [rcx+0x10]
    0xC3};             // ret
// `this` in rcx is lost across a call, so a read through rcx after it is not `this`'s.
const std::vector<std::uint8_t> kLostAcrossCall = {
    0xE8, 0, 0, 0, 0,        // call
    0x0F, 0x10, 0x41, 0x40,  // movups xmm0, [rcx+0x40]
    0x0F, 0x10, 0x41, 0x50,  // movups xmm0, [rcx+0x50]
    0x0F, 0x10, 0x41, 0x60,  // movups xmm0, [rcx+0x60]
    0xC3};                   // ret

void TheCameraNodesRenderCallIsFoundByItsShape() {
    const Fake img(".?AVZRenderGraphNodeCamera@@", {kGetter, kLostAcrossCall, kRender, kGetter});
    const found::Found f = found::Discover(img.View());
    CHECK(f.cameraNode.has_value());
    if (f.cameraNode)
        CHECK(f.cameraNode->vtable == 0x308 && f.cameraNode->slot == 2 && f.cameraNode->matrix == 0x40 && f.cameraNode->projection == 0x100);
}

void ARenderCallThatCopiesNoProjectionIsRefused() {
    std::vector<std::uint8_t> render = kRender;
    render[22] = 0x10;  // the copy's first load a movups, not a movaps
    const Fake img(".?AVZRenderGraphNodeCamera@@", {render});
    const found::Found f = found::Discover(img.View());
    CHECK(!f.cameraNode && f.cameraNodeWhy.find("projection") != std::string::npos);
}

// An image built up of several classes, their code and strings, laid out as
// an MSVC x64 build lays them out: RTTI type descriptors and complete object
// locators, vtables of absolute pointers, code that reaches strings through rip.
struct Built {
    std::vector<std::uint8_t> bytes = std::vector<std::uint8_t>(0x20000, 0xCC);
    std::uint64_t base = 0x140000000;
    std::uint32_t rtti = 0x100, data = 0x8000, code = 0x10000;

    void Put(std::size_t at, const void* p, std::size_t n) { std::memcpy(bytes.data() + at, p, n); }
    void U32(std::size_t at, std::uint32_t v) { Put(at, &v, 4); }
    void U64(std::size_t at, std::uint64_t v) { Put(at, &v, 8); }
    found::Image View() const { return {bytes.data(), bytes.size(), base}; }

    std::uint32_t Code(const std::vector<std::uint8_t>& b) {
        const std::uint32_t at = code;
        Put(at, b.data(), b.size());
        code += static_cast<std::uint32_t>((b.size() + 0x1F) & ~std::size_t{0xF});
        return at;
    }
    std::uint32_t Ret() { return Code({0xC3}); }
    // `lea rdx, [rip+target]` for code that starts at `at`, then ret.
    std::uint32_t LeaThenRet(std::uint32_t target) {
        const std::uint32_t at = code;
        const auto rel = static_cast<std::int32_t>(static_cast<std::int64_t>(target) - (at + 7));
        std::vector<std::uint8_t> b = {0x48, 0x8D, 0x15, 0, 0, 0, 0,  // lea rdx, [rip+target]
                                       0xC3};                         // ret
        std::memcpy(b.data() + 3, &rel, 4);
        return Code(b);
    }
    std::uint32_t Str(const std::string& text) {
        bytes[data] = 0;
        Put(data + 1, text.c_str(), text.size() + 1);
        const std::uint32_t at = data + 1;
        data += static_cast<std::uint32_t>((text.size() + 0x11) & ~std::size_t{0xF});
        return at;
    }
    // The class's primary vtable, as an RVA.
    std::uint32_t Class(const std::string& mangled, const std::vector<std::uint32_t>& slots) {
        const std::uint32_t td = rtti, col = rtti + 0x80, vt = rtti + 0x108;
        Put(td + 0x10, mangled.c_str(), mangled.size() + 1);
        U32(col, 1);
        U32(col + 4, 0);
        U32(col + 12, td);
        U32(col + 20, col);
        U64(vt - 8, base + col);
        for (std::size_t i = 0; i < slots.size(); ++i) U64(vt + 8 * i, base + slots[i]);
        rtti += static_cast<std::uint32_t>(0x110 + 8 * slots.size() + 0xF) & ~0xFu;
        return vt;
    }
    std::uint32_t Object(std::uint32_t vtable) {
        const std::uint32_t at = (data + 7) & ~7u;
        U64(at, base + vtable);
        data = at + 0x10;
        return at;
    }
};

// A ZGameState_* enter (`set`) or exit call in the shape StateBitCall matches,
// for the bit `mask` of byte `byte`.
std::vector<std::uint8_t> StateCall(bool set, std::uint8_t byte, std::uint8_t mask) {
    // or byte [rax+byte], mask to set; and byte [rax+byte], ~mask to clear.
    const std::uint8_t opBit = set ? 0x48 : 0x60, imm = static_cast<std::uint8_t>(set ? mask : ~mask);
    return {0x48, 0x8B, 0x41, 0x30,              // mov rax, [rcx+0x30]
            0x48, 0x8D, 0x80, 0x00, 0x01, 0, 0,  // lea rax, [rax+0x100]
            0xF7, 0x40, 0x14, 0, 0, 0, 0x40,     // test dword [rax+0x14], 0x40000000
            0x75, 0x03,                          // jne +3
            0x48, 0x8B, 0x00,                    // mov rax, [rax]
            0x80, opBit, byte, imm,              // or/and byte [rax+byte], imm
            0xC3};                               // ret
}

void State(Built& b, const char* name, std::uint8_t byte, std::uint8_t mask) {
    b.Class(std::string(".?AVZGameState_") + name + "@@", {b.Ret(), b.Ret(), b.Ret(), b.Code(StateCall(true, byte, mask)), b.Code(StateCall(false, byte, mask))});
}

void TheGameStateBitsAreReadOffEachStatesEntryAndExit() {
    Built b;
    State(b, "Play", 1, 0x01);
    State(b, "PlayerCam", 1, 0x02);
    State(b, "Pause", 0, 0x01);
    State(b, "PlayerState_Dead", 1, 0x04);
    State(b, "Loading", 3, 0x10);
    const std::uint32_t context = b.Class(".?AVZGameStateContext@@", {b.Ret()});
    // Before the game builds its state manager there is no context object.
    found::Found f = found::Discover(b.View());
    CHECK(f.states && f.states->context == 0);
    const std::uint32_t object = b.Object(context);
    f = found::Discover(b.View());
    CHECK(f.states.has_value());
    if (!f.states) return;
    CHECK(f.states->context == object && f.states->array == 0x100 && f.states->inlineAt == 0x14 && f.states->inlineBit == 0x40000000u);
    CHECK(f.states->play.byte == 1 && f.states->play.mask == 0x01 && f.states->pause.byte == 0 && f.states->pause.mask == 0x01);
    CHECK(f.states->playerCam.mask == 0x02 && f.states->dead.mask == 0x04 && f.states->loading.byte == 3 && f.states->loading.mask == 0x10);
}

void AStateThatClearsAnotherBitThanItSetsIsRefused() {
    Built b;
    b.Class(".?AVZGameState_Play@@", {b.Ret(), b.Code(StateCall(true, 1, 0x01)), b.Code(StateCall(false, 1, 0x02))});
    b.Class(".?AVZGameStateContext@@", {b.Ret()});
    const found::Found f = found::Discover(b.View());
    CHECK(!f.states && f.statesWhy.find("sets one state bit and clears another") != std::string::npos);
}

// A camera at the origin looking down world +Y, turned `yawDeg` to its right
// (about world +Z, clockwise seen from above).
Transform Turned(double yawDeg) {
    const double s = std::sin(yawDeg * kDeg), c = std::cos(yawDeg * kDeg);
    Transform t;
    t.right = {c, -s, 0};
    t.up = {0, 0, 1};
    t.back = {-s, -c, 0};
    return t;
}

void TheAimShowsWhereTheCleanViewLooks() {
    const double m11 = 1.0 / std::tan(30 * kDeg);
    const auto same = AimOnScreen(Turned(0), Turned(0), m11, std::nullopt);
    CHECK(Near(same.right, 0, 1e-12) && Near(same.up, 0, 1e-12));
    // The head turned 10 degrees right: the aim shows left of the centre.
    const auto right = AimOnScreen(Turned(0), Turned(10), m11, std::nullopt);
    CHECK(Near(right.right, -std::tan(10 * kDeg) * m11, 1e-9) && Near(right.up, 0, 1e-12));
    // Pitched 10 degrees up about the camera's right: the aim shows below.
    Transform up = Turned(0);
    const double s = std::sin(10 * kDeg), c = std::cos(10 * kDeg);
    up.up = {0, -s, c};
    up.back = {0, -c, -s};
    const auto pitched = AimOnScreen(Turned(0), up, m11, std::nullopt);
    CHECK(Near(pitched.up, -std::tan(10 * kDeg) * m11, 1e-9) && Near(pitched.right, 0, 1e-12));
    // Turned 120 degrees right the aim is behind the view, off to its left:
    // on the left edge of the middle square.
    const auto behind = AimOnScreen(Turned(0), Turned(120), m11, std::nullopt);
    CHECK(Near(behind.right, -1, 1e-12) && Near(behind.up, 0, 1e-12));
}

// Where the first-person pass puts a view-space point, in NDC.
ScreenPoint FirstPersonNdc(const Transform& drawn, double m00, double m11, const FirstPersonTerms& t, const V3& world) {
    const V3 v = Sub(world, drawn.position);
    const double r = Dot(v, drawn.right), u = Dot(v, drawn.up), b = Dot(v, drawn.back);
    const double x = r * m00 + b * t.m8 + t.m12, y = u * m11 + b * t.m9 + t.m13, w = -b + t.m15;
    return {x / w, y / w};
}

void TheWeaponIsHeldOnTheCrosshair() {
    const double m00 = 1.2176, m11 = 2.1798;
    // Unturned and unleant the pass is drawn as the game built it.
    const auto none = FitFirstPerson(Turned(0), Turned(0), m00, m11, {});
    CHECK(none && Near(none->m8, 0, 1e-12) && Near(none->m9, 0, 1e-12) && Near(none->m12, 0, 1e-12) && Near(none->m13, 0, 1e-12) &&
          Near(none->m15, 0, 1e-12));
    // Turned 20 degrees right with the crosshair at -0.3: a point far down
    // the clean aim, as the weapon points, lands on the crosshair.
    const auto turned = FitFirstPerson(Turned(0), Turned(20), m00, m11, {-0.3, 0.05});
    CHECK(turned.has_value());
    const auto far = FirstPersonNdc(Turned(20), m00, m11, *turned, Scale(Turned(0).Forward(), 1e6));
    CHECK(Near(far.right, -0.3, 1e-5) && Near(far.up, 0.05, 1e-5));
    // Leant 0.3 m left: the weapon 0.4 m in front of the clean eye is drawn
    // where it would be from the clean eye, on the crosshair at the centre.
    Transform leant = Turned(0);
    leant.position = {-0.3, 0, 0};
    const auto lean = FitFirstPerson(Turned(0), leant, m00, m11, {});
    CHECK(lean.has_value());
    const auto gun = FirstPersonNdc(leant, m00, m11, *lean, Scale(Turned(0).Forward(), 0.4));
    CHECK(Near(gun.right, 0, 1e-9) && Near(gun.up, 0, 1e-9));
    // Turned 15 degrees and leant 0.2 m left and 0.1 m forward, with the aim
    // meeting a wall 3 m out: the weapon's far axis lands where AimOnScreen
    // puts that wall point, and the weapon itself keeps the clean eye's view.
    const double worldM00 = 0.8255, worldM11 = 1.4778;
    Transform both = Turned(15);
    both.position = {-0.2, 0.1, 0};
    const ScreenPoint half = AimOnScreen(Turned(0), both, worldM11, 3.0);
    const ScreenPoint ndc{half.right * worldM00 / worldM11, half.up};
    const auto fit = FitFirstPerson(Turned(0), both, m00, m11, ndc);
    CHECK(fit.has_value());
    const auto axis = FirstPersonNdc(both, m00, m11, *fit, Scale(Turned(0).Forward(), 1e6));
    CHECK(Near(axis.right, ndc.right, 1e-4) && Near(axis.up, ndc.up, 1e-4));
    const V3 muzzle = Scale(Turned(0).Forward(), 0.4);
    const auto fromBoth = FirstPersonNdc(both, m00, m11, *fit, muzzle);
    FirstPersonTerms centreOnly = *fit;
    centreOnly.m12 = centreOnly.m13 = centreOnly.m15 = 0;
    const auto fromCleanEye = FirstPersonNdc(Turned(15), m00, m11, centreOnly, muzzle);
    CHECK(Near(fromBoth.right, fromCleanEye.right, 1e-9) && Near(fromBoth.up, fromCleanEye.up, 1e-9));
    // Turned past ninety degrees there is nowhere to hold it.
    CHECK(!FitFirstPerson(Turned(0), Turned(100), m00, m11, {}));
}

void ALeanMovesTheAimByWhatItMeets() {
    const double m11 = 1.0 / std::tan(30 * kDeg);
    // The eye leant 0.3 m to the left: a wall 2 m down the clean aim shows
    // right of the centre by the lean over the distance.
    Transform leant = Turned(0);
    leant.position = {-0.3, 0, 0};
    const auto wall = AimOnScreen(Turned(0), leant, m11, 2.0);
    CHECK(Near(wall.right, 0.3 / 2.0 * m11, 1e-9) && Near(wall.up, 0, 1e-12));
    // Nothing met: the aim is far away, and a lean does not move it.
    const auto far = AimOnScreen(Turned(0), leant, m11, std::nullopt);
    CHECK(Near(far.right, 0, 1e-12));
    // Up 0.1 m and turned 10 degrees right, a point 4 m out: the turn alone
    // moves it across (the height is along the drawn up axis and drops out),
    // and the 0.1 m up shows it below by 0.1 over its depth.
    Transform both = Turned(10);
    both.position = {0, 0, 0.1};
    const auto turned = AimOnScreen(Turned(0), both, m11, 4.0);
    CHECK(Near(turned.right, -std::tan(10 * kDeg) * m11, 1e-9) && Near(turned.up, -0.1 / (4 * std::cos(10 * kDeg)) * m11, 1e-9));
    // A point 3 m out seen from an eye 3 m forward and 1 m right of the clean
    // one: beside the drawn eye, so on the left edge.
    Transform beside = Turned(0);
    beside.position = {1, 3.005, 0};
    const auto side = AimOnScreen(Turned(0), beside, m11, 3.0);
    CHECK(Near(side.right, -1, 1e-12) && Near(side.up, 0, 1e-12));
    // Behind the drawn eye and below it: on the bottom edge.
    Transform past = Turned(0);
    past.position = {0, 3, 0.5};
    const auto below = AimOnScreen(Turned(0), past, m11, 1.0);
    CHECK(Near(below.right, 0, 1e-12) && Near(below.up, -1, 1e-12));
    // At the drawn eye itself: the centre.
    Transform there = Turned(0);
    there.position = {0, 3, 0};
    const auto at = AimOnScreen(Turned(0), there, m11, 3.0);
    CHECK(Near(at.right, 0, 1e-12) && Near(at.up, 0, 1e-12));
}

void TwoSlotsOfThatShapeAreRefused() {
    const Fake img(".?AVZRenderGraphNodeCamera@@", {kRender, kRender});
    const found::Found f = found::Discover(img.View());
    CHECK(!f.cameraNode && f.cameraNodeWhy.find("2 slots") != std::string::npos);
}

void NoClassNoNode() {
    const Fake img(".?AVZSomethingElse@@", {kRender});
    const found::Found f = found::Discover(img.View());
    CHECK(!f.cameraNode && f.cameraNodeWhy.find("no vtable") != std::string::npos);
}

// The HUD's reticle, its update and its container all found, and ZDisplayObject's accessors
// none of which reaches the clip's display info: no crosshair, and why.
void DisplayObjectAccessorsThatReachNoInfoAreNoCrosshair() {
    Built b;
    const std::uint32_t empty = b.Ret();
    std::vector<std::uint8_t> callEmpty = {0xE8, 0, 0, 0, 0,  // call empty
                                           0xC3};             // ret
    const auto toEmpty = static_cast<std::int32_t>(static_cast<std::int64_t>(empty) - (b.code + 5));
    std::memcpy(callEmpty.data() + 1, &toEmpty, 4);
    const std::uint32_t update = b.Code(callEmpty);
    b.Class(".?AVZUIElement@@", {empty});
    b.Class(".?AVZUIElement_Reticle@@", {update});
    const std::uint32_t name = b.Str("reticleContainer_mc");
    std::vector<std::uint8_t> container = {
        0x48, 0x8D, 0x15, 0, 0, 0, 0,     // lea rdx, [rip+"reticleContainer_mc"]
        0x48, 0x89, 0x81, 0x00, 0x01, 0, 0,  // mov [rcx+0x100], rax
        0x48, 0x89, 0x91, 0x08, 0x01, 0, 0,  // mov [rcx+0x108], rdx
        0xC3};                            // ret
    const auto toName = static_cast<std::int32_t>(static_cast<std::int64_t>(name) - (b.code + 7));
    std::memcpy(container.data() + 3, &toName, 4);
    b.Code(container);
    b.Class(".?AVZDisplayObject@flash@gfx@@", {b.Ret(), b.Ret()});
    const found::Found f = found::Discover(b.View());
    CHECK(!f.reticle && f.reticleWhy == "no ZDisplayObject accessor reaches the clip's display info");
}

// A stance state's entry or exit in the shape ChainOf matches: down to the
// character through rax and rdx, each a level further than the last.
std::vector<std::uint8_t> ToCharacter(std::uint8_t character) {
    return {0x48, 0x8B, 0x41, 0x30,                   // mov rax, [rcx+0x30]
            0x48, 0x8B, 0x50, 0x10,                   // mov rdx, [rax+0x10]
            0x48, 0x8B, 0x8A, character, 0x02, 0, 0,  // mov rcx, [rdx+0x200+character]
            0xC3};                                    // ret
}

void Stances(Built& b, std::uint8_t goingCharacter) {
    b.Class(".?AV?$TCharacterState@VIronSight@Stance@Armed@@@@", {b.Ret(), b.Code(ToCharacter(0x00)), b.Code(kLostAcrossCall), b.Code(ToCharacter(0x00))});
    b.Class(".?AV?$TCharacterState@VGoingToIronSight@Stance@Armed@@@@", {b.Code(ToCharacter(goingCharacter)), b.Ret()});
    b.Class(".?AVZPlayerCharacter@@", {b.Ret()});
}

void TheSightsAreTheStanceStatesThatReachTheirCharacter() {
    Built b;
    Stances(b, 0x00);
    const found::Found f = found::Discover(b.View());
    CHECK(f.sights.has_value());
    if (!f.sights) return;
    CHECK(f.sights->context == 0x30 && f.sights->data == 0x10 && f.sights->character == 0x200);
    CHECK(f.sights->slots.size() == 3);
    if (f.sights->slots.size() != 3) return;
    CHECK(f.sights->slots[0] == std::make_pair(f.sights->ironSight, 1) && f.sights->slots[1] == std::make_pair(f.sights->ironSight, 3));
    CHECK(f.sights->slots[2] == std::make_pair(f.sights->goingToIronSight, 0));
}

void StancesThatReachTheirCharacterTwoWaysAreRefused() {
    Built b;
    Stances(b, 0x08);
    const found::Found f = found::Discover(b.View());
    CHECK(!f.sights && f.sightsWhy.find("more than one way") != std::string::npos);
}

void AChainThatReadsThisTwiceIsNoChain() {
    Built b;
    const std::vector<std::uint8_t> mixed = {0x48, 0x8B, 0x41, 0x30,              // mov rax, [rcx+0x30]
                                             0x48, 0x8B, 0x50, 0x10,              // mov rdx, [rax+0x10]
                                             0x4C, 0x8B, 0x41, 0x38,              // mov r8, [rcx+0x38]
                                             0x48, 0x8B, 0x8A, 0x00, 0x02, 0, 0,  // mov rcx, [rdx+0x200]
                                             0xC3};                               // ret
    b.Class(".?AV?$TCharacterState@VIronSight@Stance@Armed@@@@", {b.Code(mixed)});
    b.Class(".?AV?$TCharacterState@VGoingToIronSight@Stance@Armed@@@@", {b.Code(ToCharacter(0x00))});
    b.Class(".?AVZPlayerCharacter@@", {b.Ret()});
    const found::Found f = found::Discover(b.View());
    CHECK(!f.sights && f.sightsWhy.find("IronSight's vtable has no slot") != std::string::npos);
}

void TheSameLoadAgainIsACopy() {
    Built b;
    const std::vector<std::uint8_t> twice = {0x48, 0x8B, 0x41, 0x30,              // mov rax, [rcx+0x30]
                                             0x4C, 0x8B, 0x41, 0x30,              // mov r8, [rcx+0x30]
                                             0x49, 0x8B, 0x50, 0x10,              // mov rdx, [r8+0x10]
                                             0x48, 0x8B, 0x8A, 0x00, 0x02, 0, 0,  // mov rcx, [rdx+0x200]
                                             0xC3};                               // ret
    b.Class(".?AV?$TCharacterState@VIronSight@Stance@Armed@@@@", {b.Code(twice)});
    b.Class(".?AV?$TCharacterState@VGoingToIronSight@Stance@Armed@@@@", {b.Code(ToCharacter(0x00))});
    b.Class(".?AVZPlayerCharacter@@", {b.Ret()});
    const found::Found f = found::Discover(b.View());
    CHECK(f.sights && f.sights->context == 0x30 && f.sights->data == 0x10 && f.sights->character == 0x200 && f.sights->slots.size() == 2);
}

void NoPlayerClassNoSights() {
    Built b;
    b.Class(".?AV?$TCharacterState@VIronSight@Stance@Armed@@@@", {b.Code(ToCharacter(0x00))});
    b.Class(".?AV?$TCharacterState@VGoingToIronSight@Stance@Armed@@@@", {b.Code(ToCharacter(0x00))});
    const found::Found f = found::Discover(b.View());
    CHECK(!f.sights && f.sightsWhy.find("ZPlayerCharacter") != std::string::npos);
}

// The layer mask, in the shape IsLayerMask matches.
const std::vector<std::uint8_t> kLayerMask = {
    0x8B, 0xCA,           // mov ecx, edx
    0xB8, 0x01, 0, 0, 0,  // mov eax, 1
    0xD3, 0xE0,           // shl eax, cl
    0xC3};                // ret
// The same with the move's other encoding and the 1 made in two steps.
const std::vector<std::uint8_t> kLayerMaskSplit = {
    0x89, 0xD1,  // mov ecx, edx
    0x31, 0xC0,  // xor eax, eax
    0xFF, 0xC0,  // inc eax
    0xD3, 0xE0,  // shl eax, cl
    0xC3};       // ret

// Code that loads the manager through the pointer at `pointer` and calls each
// of `slots` through it in turn.
std::uint32_t Queries(Built& b, std::uint32_t pointer, const std::vector<int>& slots) {
    const std::uint32_t start = b.code;
    std::vector<std::uint8_t> code;
    for (const int slot : slots) {
        const auto at = static_cast<std::int64_t>(start + code.size());
        const auto rel = static_cast<std::int32_t>(static_cast<std::int64_t>(pointer) - (at + 7));
        code.insert(code.end(), {0x48, 0x8B, 0x05});  // mov rax, [rip+pointer]
        code.insert(code.end(), reinterpret_cast<const std::uint8_t*>(&rel), reinterpret_cast<const std::uint8_t*>(&rel) + 4);
        code.insert(code.end(), {0x48, 0x8B, 0x10});  // mov rdx, [rax]
        code.insert(code.end(), {0xFF, 0x52, static_cast<std::uint8_t>(slot * 8)});  // call [rdx+slot*8]
    }
    code.push_back(0xC3);  // ret
    return b.Code(code);
}

// `objects` ZCollisionManager objects (its slot 1 the layer mask) and a
// pointer to the last, as the RVA of the pointer.
std::uint32_t ManagerObjects(Built& b, std::uint32_t vt, int objects) {
    std::uint32_t object = 0;
    for (int i = 0; i < objects; ++i) object = b.Object(vt);
    const std::uint32_t pointer = (b.data + 7) & ~7u;
    b.U64(pointer, b.base + object);
    b.data = pointer + 8;
    return pointer;
}

std::uint32_t Manager(Built& b, int objects) {
    return ManagerObjects(b, b.Class(".?AVZCollisionManager@@", {b.Ret(), b.Code(kLayerMask), b.Ret(), b.Ret()}), objects);
}

void AMaskThatIsNotThirtyTwoBitsIsNone() {
    Built b;
    b.Class(".?AVZCollisionManager@@", {b.Ret(),
                                        b.Code({0x8B, 0xCA,           // mov ecx, edx
                                                0xB8, 0x01, 0, 0, 0,  // mov eax, 1
                                                0x48, 0xD3, 0xE0,     // shl rax, cl
                                                0xC3}),               // ret
                                        b.Ret()});
    const found::Found f = found::Discover(b.View());
    CHECK(!f.rays && f.raysWhy.find("0 slots") != std::string::npos);
}

void ACallBetweenTheLoadAndTheSlotIsNotTheManagers() {
    Built b;
    const std::uint32_t pointer = Manager(b, 1);
    // As Queries, with a call in between: mov rax, [rip+pointer]; call; mov rdx, [rax]; call [rdx+0x10]
    for (int i = 0; i < 3; ++i) {
        Queries(b, pointer, {1});
        const std::uint32_t at = b.code;
        const auto rel = static_cast<std::int32_t>(static_cast<std::int64_t>(pointer) - (at + 7));
        std::vector<std::uint8_t> code = {0x48, 0x8B, 0x05};
        code.insert(code.end(), reinterpret_cast<const std::uint8_t*>(&rel), reinterpret_cast<const std::uint8_t*>(&rel) + 4);
        code.insert(code.end(), {0xE8, 0, 0, 0, 0,  // call
                                 0x48, 0x8B, 0x10,  // mov rdx, [rax]
                                 0xFF, 0x52, 0x10,  // call [rdx+0x10]
                                 0xC3});            // ret
        b.Code(code);
    }
    const found::Found f = found::Discover(b.View());
    CHECK(!f.rays && f.raysWhy.find("most often after the layer mask") != std::string::npos);
}

void AManagerNothingUsesYetIsNotBuilt() {
    Built b;
    const std::uint32_t vt = b.Class(".?AVZCollisionManager@@", {b.Ret(), b.Code(kLayerMask), b.Ret()});
    const std::uint32_t object = b.Object(vt);
    found::Found f = found::Discover(b.View());
    CHECK(f.rays && f.rays->manager == 0);
    // A pointer to it that no code loads.
    b.U64((b.data + 7) & ~7u, b.base + object);
    b.data = ((b.data + 7) & ~7u) + 8;
    f = found::Discover(b.View());
    CHECK(f.rays && f.rays->manager == 0);
}

void TheCollisionManagerIsLookedForAgainUntilBuilt() {
    Built b;
    const std::uint32_t vt = b.Class(".?AVZCollisionManager@@", {b.Ret(), b.Code(kLayerMaskSplit), b.Ret(), b.Ret()});
    found::Found f = found::Discover(b.View());
    CHECK(f.rays && f.rays->vtable == vt && f.rays->layerMask == 1 && f.rays->manager == 0);
    const std::uint32_t pointer = ManagerObjects(b, vt, 1);
    for (int i = 0; i < 3; ++i) Queries(b, pointer, {1, 2});
    if (!f.rays) return;
    std::string why;
    CHECK(found::FindCollisionManager(b.View(), *f.rays, why));
    CHECK(f.rays->manager == pointer - 0x10 && f.rays->closestHit == 2);
}

// A function as ZRenderPipelineCamera's first call: the node's projection
// rows read through rcx (out of order), `this` kept in rdi across a call, then
// four more rows through it, at `rows` (0x10 apart unless `gap` says not).
std::uint32_t PipelineRows(Built& b, std::uint8_t rows, std::uint8_t gap = 0x10) {
    std::vector<std::uint8_t> code = {0x0F, 0x28, 0x91, 0x20, 0x01, 0, 0,  // movaps xmm2, [rcx+0x120]
                                      0x0F, 0x28, 0x81, 0x00, 0x01, 0, 0,  // movaps xmm0, [rcx+0x100]
                                      0x0F, 0x28, 0x99, 0x30, 0x01, 0, 0,  // movaps xmm3, [rcx+0x130]
                                      0x0F, 0x28, 0x89, 0x10, 0x01, 0, 0,  // movaps xmm1, [rcx+0x110]
                                      0x48, 0x89, 0xCF,                    // mov rdi, rcx
                                      0xE8, 0, 0, 0, 0};                   // call
    for (int i = 0; i < 4; ++i) {
        const auto at = static_cast<std::uint8_t>(rows + (i == 3 ? 2 * 0x10 + gap : i * 0x10));
        code.insert(code.end(), {0x0F, 0x28, 0x87, at, 0x01, 0, 0});  // movaps xmm0, [rdi+0x100+at]
    }
    code.push_back(0xC3);  // ret
    return b.Code(code);
}

// A slot whose first call is to `target`.
std::uint32_t CallsFirst(Built& b, std::uint32_t target) {
    const std::uint32_t at = b.code;
    const auto rel = static_cast<std::int32_t>(static_cast<std::int64_t>(target) - (at + 5));
    std::vector<std::uint8_t> code = {0xE8, 0, 0, 0, 0, 0xC3};  // call target; ret
    std::memcpy(code.data() + 1, &rel, 4);
    return b.Code(code);
}

void TheFirstPersonProjectionIsTheRowsReadAfterTheNodesProjection() {
    Built b;
    b.Class(".?AVZRenderGraphNodeCamera@@", {b.Code(kRender)});
    b.Class(".?AVZRenderPipelineCamera@@", {b.Ret(), CallsFirst(b, PipelineRows(b, 0x40))});
    const found::Found f = found::Discover(b.View());
    CHECK(f.cameraNode && f.firstPersonProjection == 0x140);
}

void RowsThatAreNotAProjectionAreNoFirstPersonProjection() {
    Built b;
    b.Class(".?AVZRenderGraphNodeCamera@@", {b.Code(kRender)});
    b.Class(".?AVZRenderPipelineCamera@@", {CallsFirst(b, PipelineRows(b, 0x40, 0x20))});
    const found::Found f = found::Discover(b.View());
    CHECK(f.cameraNode && !f.firstPersonProjection && f.firstPersonProjectionWhy.find("0 places") != std::string::npos);
}

void TheRayQueryIsTheSlotCalledMostAfterTheMask() {
    Built b;
    const std::uint32_t pointer = Manager(b, 1);
    for (int i = 0; i < 3; ++i) Queries(b, pointer, {1, 2});
    Queries(b, pointer, {1, 3});
    Queries(b, pointer, {3, 3, 3, 3});
    const found::Found f = found::Discover(b.View());
    CHECK(f.rays.has_value());
    if (f.rays) CHECK(f.rays->layerMask == 1 && f.rays->closestHit == 2 && f.rays->manager == pointer - 0x10 && f.rays->vtable != 0);
}

void ATieAfterTheMaskIsRefused() {
    Built b;
    const std::uint32_t pointer = Manager(b, 1);
    for (int i = 0; i < 3; ++i) Queries(b, pointer, {1, 2});
    for (int i = 0; i < 3; ++i) Queries(b, pointer, {1, 3});
    const found::Found f = found::Discover(b.View());
    CHECK(!f.rays && f.raysWhy.find("most often after the layer mask") != std::string::npos);
}

void TwoCollisionManagersAreRefused() {
    Built b;
    const std::uint32_t pointer = Manager(b, 2);
    for (int i = 0; i < 3; ++i) Queries(b, pointer, {1, 2});
    const found::Found f = found::Discover(b.View());
    CHECK(!f.rays && f.raysWhy.find("2 ZCollisionManager objects") != std::string::npos);
}

// A crosshair clip whose parent is `scale` stage units a unit, unturned.
HudView Hud(double bufferW, double viewportW, double visibleW, double scale) {
    HudView h;
    h.bufferWidth = bufferW;
    h.viewportWidth = viewportW;
    h.visibleWidth = visibleW;
    h.parentX = {scale, 0};
    h.parentY = {0, scale};
    return h;
}

void TheCrosshairMovesByThePicturesHeightOnTheHud() {
    // A 1280x720 window the picture fills, the stage shown 1:1, the parent
    // two thirds of a stage unit a unit: half the picture's height is 540
    // units, the place run d6 measured (150 units moved it 100 pixels).
    const auto full = CrosshairShift({1, 0}, 16.0 / 9, Hud(1280, 1280, 1280, 2.0 / 3));
    CHECK(full && Near(full->x, 540, 1e-9) && Near(full->y, 0, 1e-9));
    // Up on the picture is up the stage, which is -y.
    const auto up = CrosshairShift({0, 0.5}, 16.0 / 9, Hud(1280, 1280, 1280, 2.0 / 3));
    CHECK(up && Near(up->x, 0, 1e-9) && Near(up->y, -270, 1e-9));
}

void ALetterboxedHudUsesThePictureWidthOnBothAxes() {
    // Rig run g5 (2026-11-12): a 1280x720 window the game letterboxed to a
    // strip 1280x516, a 1.25 projection, the HUD through a viewport 1280 wide
    // showing 1280 of the stage across, the parent 0.8746 a unit. Half the
    // projection's height is 640 / 1.25 stage units on both axes.
    const auto across = CrosshairShift({1, 0}, 1.25, Hud(1280, 1280, 1280, 0.8746));
    CHECK(across && Near(across->x, 512 / 0.8746, 1e-6) && Near(across->y, 0, 1e-9));
    const auto up = CrosshairShift({0, 1}, 1.25, Hud(1280, 1280, 1280, 0.8746));
    CHECK(up && Near(up->x, 0, 1e-9) && Near(up->y, -512 / 0.8746, 1e-6));
    // Rig run g3: the window shrunk to 960 wide, the parent 0.656 a unit.
    const auto small = CrosshairShift({1, 1}, 1.25, Hud(960, 960, 960, 0.656));
    CHECK(small && Near(small->x, 384 / 0.656, 1e-6) && Near(small->y, -384 / 0.656, 1e-6));
}

void ASuperWidePictureScalesItsStageToTheViewport() {
    // 32:9 at 5120x1440 with a 32:9 projection, the stage shown at two pixels
    // a unit (2560x720 of it in the 5120x1440 viewport), the parent one stage
    // unit a unit: half the height is 720 pixels, 360 stage units, 360 units;
    // a point half a height right of the centre is 180 units right.
    const auto right = CrosshairShift({0.5, 0}, 32.0 / 9, Hud(5120, 5120, 2560, 1));
    CHECK(right && Near(right->x, 180, 1e-9) && Near(right->y, 0, 1e-9));
    // The edge of the picture is 32/9 half heights out.
    const auto edge = CrosshairShift({32.0 / 9, 0}, 32.0 / 9, Hud(5120, 5120, 2560, 1));
    CHECK(edge && Near(edge->x, 1280, 1e-9));
}

void AHudWithNoSizeIsNotUsed() {
    // A target, viewport or stage with no size, a parent with no area, or no
    // projection.
    CHECK(!CrosshairShift({1, 0}, 16.0 / 9, Hud(0, 1280, 1280, 1)));
    CHECK(!CrosshairShift({1, 0}, 16.0 / 9, Hud(1280, 0, 1280, 1)));
    CHECK(!CrosshairShift({1, 0}, 16.0 / 9, Hud(1280, 1280, 0, 1)));
    CHECK(!CrosshairShift({1, 0}, 16.0 / 9, Hud(1280, 1280, 1280, 0)));
    CHECK(!CrosshairShift({1, 0}, 0, Hud(1280, 1280, 1280, 1)));
}

void ATurnedParentIsSolvedForItsOwnAxes() {
    // The parent turned a quarter: its x runs down the stage (+y), its y runs
    // left (-x). Right on the picture is +x on the stage, which is -1 of the
    // parent's y per stage unit.
    HudView h = Hud(1280, 1280, 1280, 1);
    h.parentX = {0, 1};
    h.parentY = {-1, 0};
    const auto p = CrosshairShift({1, 0}, 16.0 / 9, h);
    CHECK(p && Near(p->x, 0, 1e-9) && Near(p->y, -360, 1e-9));
}

// GetViewport's shape: `ints` pairs of mov eax, [rcx+at+4k]; mov [rdx+4k], eax; ret.
std::vector<std::uint8_t> ViewportCopyCode(std::uint32_t at, int ints) {
    std::vector<std::uint8_t> b;
    for (int k = 0; k < ints; ++k) {
        const std::uint32_t from = at + 4 * k;
        b.insert(b.end(), {0x8B, 0x81});
        for (int i = 0; i < 4; ++i) b.push_back(static_cast<std::uint8_t>(from >> (8 * i)));
        if (k == 0) b.insert(b.end(), {0x89, 0x02});
        else b.insert(b.end(), {0x89, 0x42, static_cast<std::uint8_t>(4 * k)});
    }
    b.push_back(0xC3);
    return b;
}

// GetVisibleFrameRect's shape: movss xmm2, [rip+scale]; the rect's four
// floats from [rcx+at..] each mulss'd by it and stored out; ret.
std::uint32_t VisibleRectCode(Built& b, std::uint32_t at, std::uint32_t scale, std::uint32_t lastAt = 0) {
    if (lastAt == 0) lastAt = at + 12;
    auto load = [&](std::vector<std::uint8_t>& c, std::uint8_t modrm, std::uint32_t disp) {
        c.insert(c.end(), {0xF3, 0x0F, 0x10, modrm});
        for (int i = 0; i < 4; ++i) c.push_back(static_cast<std::uint8_t>(disp >> (8 * i)));
    };
    const std::uint32_t start = b.code;
    std::vector<std::uint8_t> c = {0xF3, 0x0F, 0x10, 0x15, 0, 0, 0, 0};  // movss xmm2, [rip+scale]
    const auto rel = static_cast<std::int32_t>(static_cast<std::int64_t>(scale) - (start + 8));
    std::memcpy(c.data() + 4, &rel, 4);
    load(c, 0x81, at);         // movss xmm0, [rcx+at]
    load(c, 0x89, at + 8);     // movss xmm1, [rcx+at+8]
    c.insert(c.end(), {0x48, 0x8B, 0xC2,          // mov rax, rdx
                       0xF3, 0x0F, 0x59, 0xC2,    // mulss xmm0, xmm2
                       0xF3, 0x0F, 0x59, 0xCA,    // mulss xmm1, xmm2
                       0xF3, 0x0F, 0x11, 0x02});  // movss [rdx], xmm0
    load(c, 0x81, at + 4);     // movss xmm0, [rcx+at+4]
    c.insert(c.end(), {0xF3, 0x0F, 0x11, 0x4A, 0x08,    // movss [rdx+8], xmm1
                       0xF3, 0x0F, 0x59, 0xC2,          // mulss xmm0, xmm2
                       0xF3, 0x0F, 0x11, 0x42, 0x04});  // movss [rdx+4], xmm0
    load(c, 0x81, lastAt);     // movss xmm0, [rcx+at+12]
    c.insert(c.end(), {0xF3, 0x0F, 0x59, 0xC2,        // mulss xmm0, xmm2
                       0xF3, 0x0F, 0x11, 0x42, 0x0C,  // movss [rdx+0xC], xmm0
                       0xC3});                        // ret
    return b.Code(c);
}

std::uint32_t Quarter(Built& b) {
    const std::uint32_t at = (b.data + 3) & ~3u;
    const float v = 0.25f;
    b.Put(at, &v, 4);
    b.data = at + 0x10;
    return at;
}

void TheMoviesViewIsReadOffItsVtable() {
    Built b;
    const std::uint32_t scale = Quarter(b);
    const std::uint32_t vt = b.Class(".?AVMovie@@", {b.Ret(), b.Code(ViewportCopyCode(0x100, 13)), b.Ret(), VisibleRectCode(b, 0x140, scale), b.Ret()});
    std::string why;
    const auto v = found::FindMovieView(b.View(), vt, why);
    CHECK(v && v->viewport == 0x100 && v->visible == 0x140 && Near(v->visibleScale, 0.25, 1e-7));
}

void AMovieViewIsOneViewportAndOneVisibleRect() {
    std::string why;
    // Two viewports.
    Built two;
    const std::uint32_t s1 = Quarter(two);
    const std::uint32_t vt1 = two.Class(".?AVMovie@@", {two.Code(ViewportCopyCode(0x100, 13)), two.Code(ViewportCopyCode(0x300, 8)), VisibleRectCode(two, 0x140, s1)});
    CHECK(!found::FindMovieView(two.View(), vt1, why) && !why.empty());
    // Five ints is not a viewport.
    Built five;
    const std::uint32_t s2 = Quarter(five);
    const std::uint32_t vt2 = five.Class(".?AVMovie@@", {five.Code(ViewportCopyCode(0x100, 5)), VisibleRectCode(five, 0x140, s2)});
    CHECK(!found::FindMovieView(five.View(), vt2, why));
    // No visible rect, and two.
    Built none;
    const std::uint32_t vt3 = none.Class(".?AVMovie@@", {none.Code(ViewportCopyCode(0x100, 13)), none.Ret()});
    CHECK(!found::FindMovieView(none.View(), vt3, why));
    Built rects;
    const std::uint32_t s4 = Quarter(rects);
    const std::uint32_t vt4 = rects.Class(".?AVMovie@@", {rects.Code(ViewportCopyCode(0x100, 13)), VisibleRectCode(rects, 0x140, s4), VisibleRectCode(rects, 0x180, s4)});
    CHECK(!found::FindMovieView(rects.View(), vt4, why));
    // A rect whose four floats are not side by side.
    Built gap;
    const std::uint32_t s5 = Quarter(gap);
    const std::uint32_t vt5 = gap.Class(".?AVMovie@@", {gap.Code(ViewportCopyCode(0x100, 13)), VisibleRectCode(gap, 0x140, s5, 0x150)});
    CHECK(!found::FindMovieView(gap.View(), vt5, why));
}

void TheGamesPlaceIsKeptAndTheBackendsIsNot() {
    ClipTrack t;
    // The game's place, first seen.
    CHECK(ReadPlace(t, 1, {50, 50}) && Near(t.base.x, 50) && Near(t.base.y, 50) && !t.moved);
    // Moved by the backend, read back as written: still the backend's.
    auto to = PlaceFor(t, StagePoint{10, -5});
    CHECK(to && Near(to->x, 60) && Near(to->y, 45));
    Wrote(t, true, {60, 45});
    CHECK(!ReadPlace(t, 1, {60, 45}) && Near(t.base.x, 50) && t.moved);
    // Scaleform keeps the place in its own precision, so what reads back
    // after a write is not what was asked for; that is still the backend's.
    to = PlaceFor(t, StagePoint{10.012, -5});
    CHECK(to && Near(to->x, 60.012));
    Wrote(t, true, {60.0, 45});
    CHECK(!ReadPlace(t, 1, {60.0, 45}) && Near(t.base.x, 50) && t.moved);
    // The pose ends: back to the base, then left alone.
    to = PlaceFor(t, std::nullopt);
    CHECK(to && Near(to->x, 50) && Near(to->y, 50));
    Wrote(t, false, {50, 50});
    CHECK(!ReadPlace(t, 1, {50, 50}) && !PlaceFor(t, std::nullopt));
    // The game moves the clip while the backend has it moved: the game's
    // place is the new base, and the shift goes on from there.
    Wrote(t, true, {60, 45});
    CHECK(ReadPlace(t, 1, {70, 80}) && Near(t.base.x, 70) && Near(t.base.y, 80) && !t.moved);
    to = PlaceFor(t, StagePoint{10, -5});
    CHECK(to && Near(to->x, 80) && Near(to->y, 75));
    // Another clip's place is its own base, even where the last clip was put.
    Wrote(t, true, {80, 75});
    CHECK(ReadPlace(t, 2, {80, 75}) && Near(t.base.x, 80) && !t.moved);
}

// A PE header whose exception directory lists `entries` (begin, end, unwind).
void ExceptionDirectory(Built& b, const std::vector<std::array<std::uint32_t, 3>>& entries) {
    constexpr std::uint32_t nt = 0x40, table = 0x7000;
    b.U32(0x3C, nt);
    b.U32(nt + 0x18 + 0x70 + 3 * 8, table);
    b.U32(nt + 0x18 + 0x70 + 3 * 8 + 4, static_cast<std::uint32_t>(12 * entries.size()));
    for (std::size_t i = 0; i < entries.size(); ++i)
        for (int k = 0; k < 3; ++k) b.U32(table + 12 * i + 4 * k, entries[i][k]);
}

// localToGlobal in the shape FindLocalToGlobal matches.
std::vector<std::uint8_t> LocalToGlobalCode(std::uint32_t at, std::uint32_t name, std::uint8_t root) {
    std::vector<std::uint8_t> c = {0x4C, 0x8B, 0xF1,              // mov r14, rcx
                                   0x4C, 0x8D, 0x05, 0, 0, 0, 0,  // lea r8, [rip+name]
                                   0x48, 0x8B, 0x41, 0x40,        // mov rax, [rcx+0x40]
                                   0x48, 0x8B, 0x48, 0x50,        // mov rcx, [rax+0x50]
                                   0x48, 0x8B, 0x49, root,        // mov rcx, [rcx+root]
                                   0xE8, 0, 0, 0, 0,              // call
                                   0xC3};                         // ret
    const auto rel = static_cast<std::int32_t>(static_cast<std::int64_t>(name) - (at + 10));
    std::memcpy(c.data() + 6, &rel, 4);
    return c;
}

void LocalToGlobalIsTheFunctionNamingIt() {
    Built b;
    const std::uint32_t name = b.Str("localToGlobal");
    const std::uint32_t fn = b.code;
    b.Code(LocalToGlobalCode(fn, name, 0x10));
    // The lea sits in a chained piece of the function, whose unwind info
    // points back to the function's own entry.
    constexpr std::uint32_t own = 0x7800, piece = 0x7810;
    b.bytes[own] = 1;
    b.bytes[own + 2] = 0;
    b.bytes[piece] = 1 | (4 << 3);
    b.bytes[piece + 2] = 0;
    b.U32(piece + 4, fn);
    b.U32(piece + 8, fn + 3);
    b.U32(piece + 12, own);
    ExceptionDirectory(b, {{fn, fn + 3, own}, {fn + 3, fn + 28, piece}});
    found::Reticle r;
    r.value = 0x40;
    r.valueInterface = 0x50;
    std::string why;
    CHECK(found::FindLocalToGlobal(b.View(), r, why) && r.localToGlobal == fn && r.movieRoot == 0x10);
    // A clip reached another way is not this code's.
    found::Reticle other;
    other.value = 0x48;
    other.valueInterface = 0x50;
    CHECK(!found::FindLocalToGlobal(b.View(), other, why) && !why.empty());
}

void AChainAfterAnOddCountOfUnwindCodesIsFollowed() {
    Built b;
    const std::uint32_t name = b.Str("localToGlobal");
    const std::uint32_t fn = b.code;
    b.Code(LocalToGlobalCode(fn, name, 0x18));
    // One unwind code, padded to two: the parent's entry is 8 bytes in. Two
    // pieces chained one after the other lead back to the function.
    constexpr std::uint32_t own = 0x7800, first = 0x7810, second = 0x7830;
    b.bytes[own] = 1;
    b.bytes[own + 2] = 0;
    b.bytes[first] = 1 | (4 << 3);
    b.bytes[first + 2] = 1;
    b.U32(first + 8, fn);
    b.U32(first + 12, fn + 2);
    b.U32(first + 16, own);
    b.bytes[second] = 1 | (4 << 3);
    b.bytes[second + 2] = 0;
    b.U32(second + 4, fn + 2);
    b.U32(second + 8, fn + 3);
    b.U32(second + 12, first);
    ExceptionDirectory(b, {{fn, fn + 2, own}, {fn + 2, fn + 3, first}, {fn + 3, fn + 28, second}});
    found::Reticle r;
    r.value = 0x40;
    r.valueInterface = 0x50;
    std::string why;
    CHECK(found::FindLocalToGlobal(b.View(), r, why) && r.localToGlobal == fn && r.movieRoot == 0x18);
}

void LocalToGlobalInNoListedFunctionIsRefused() {
    Built b;
    const std::uint32_t name = b.Str("localToGlobal");
    const std::uint32_t fn = b.code;
    b.Code(LocalToGlobalCode(fn, name, 0x10));
    ExceptionDirectory(b, {});
    found::Reticle r;
    r.value = 0x40;
    r.valueInterface = 0x50;
    std::string why;
    CHECK(!found::FindLocalToGlobal(b.View(), r, why) && !why.empty());
}

// A ZDisplayObject accessor in the shape InfoCallOf reads, at `at`: the
// fields-set word stored at [rsp+flagsAt], a call to `target`, then, for a
// getter, a read of the info back.
std::vector<std::uint8_t> InfoAccessor(std::uint32_t at, std::uint32_t target, std::uint32_t flagsAt, bool getter) {
    std::vector<std::uint8_t> c = {0x48, 0x8B, 0x41, 0x40,              // mov rax, [rcx+0x40]
                                   0x48, 0x8B, 0x50, 0x58,              // mov rdx, [rax+0x58]
                                   0x48, 0x8B, 0x48, 0x50,              // mov rcx, [rax+0x50]
                                   0x4C, 0x8D, 0x44, 0x24, 0x20,        // lea r8, [rsp+0x20]
                                   0x66, 0x89, 0x84, 0x24, 0, 0, 0, 0,  // mov [rsp+flagsAt], ax
                                   0xE8, 0, 0, 0, 0};                   // call target
    std::memcpy(c.data() + 21, &flagsAt, 4);
    const auto rel = static_cast<std::int32_t>(static_cast<std::int64_t>(target) - (at + 30));
    std::memcpy(c.data() + 26, &rel, 4);
    if (getter) c.insert(c.end(), {0x8B, 0x44, 0x24, 0x20});  // mov eax, [rsp+0x20]
    c.push_back(0xC3);                                         // ret
    return c;
}

// Scaleform's SetDisplayInfo in the shape ReadInfoFields reads: bit 0 of the
// fields-set word at +`flags` tested in memory, bits 1 to 4 loaded, shifted
// and tested, each guarding a read of the double at 0x100 + 8 * bit. No read
// for bit `skip`.
std::vector<std::uint8_t> SetInfoCode(std::uint32_t flags, int skip) {
    std::vector<std::uint8_t> c = {0x4C, 0x89, 0xC6};  // mov rsi, r8
    const auto add32 = [&](std::uint32_t v) {
        for (int k = 0; k < 4; ++k) c.push_back(static_cast<std::uint8_t>(v >> (8 * k)));
    };
    for (int bit = 0; bit < 5; ++bit) {
        if (bit == 0) {
            c.insert(c.end(), {0xF6, 0x86});  // test byte [rsi+flags], 1
            add32(flags);
            c.push_back(0x01);
        } else {
            c.insert(c.end(), {0x0F, 0xB6, 0x86});  // movzx eax, byte [rsi+flags]
            add32(flags);
            c.insert(c.end(), {0xC0, 0xE8, static_cast<std::uint8_t>(bit), 0xA8, 0x01});  // shr al, bit; test al, 1
        }
        if (bit == skip) {
            c.insert(c.end(), {0x74, 0x00});  // je +0
            continue;
        }
        c.insert(c.end(), {0x74, 0x08, 0xF2, 0x0F, 0x10, 0x86});  // je +8; movsd xmm0, [rsi+field]
        add32(0x100 + 8 * bit);
    }
    c.push_back(0xC3);  // ret
    return c;
}

// The HUD's reticle with its update, its container, a getter and a setter of
// the clip's display info whose fields-set word is `flags` into the info,
// SetDisplayInfo reading no field for bit `skip`, and localToGlobal reaching
// the movie at +0x28.
found::Found ReticleImage(std::uint32_t flags, std::uint32_t& get, std::uint32_t& set, std::uint32_t& toGlobal, int skip = -1) {
    Built b;
    const std::uint32_t empty = b.Ret();
    std::vector<std::uint8_t> callEmpty = {0xE8, 0, 0, 0, 0,  // call empty
                                           0xC3};             // ret
    const auto toEmpty = static_cast<std::int32_t>(static_cast<std::int64_t>(empty) - (b.code + 5));
    std::memcpy(callEmpty.data() + 1, &toEmpty, 4);
    const std::uint32_t update = b.Code(callEmpty);
    b.Class(".?AVZUIElement@@", {empty});
    b.Class(".?AVZUIElement_Reticle@@", {update});
    const std::uint32_t name = b.Str("reticleContainer_mc");
    std::vector<std::uint8_t> container = {
        0x48, 0x8D, 0x15, 0, 0, 0, 0,     // lea rdx, [rip+"reticleContainer_mc"]
        0x48, 0x89, 0x81, 0x00, 0x01, 0, 0,  // mov [rcx+0x100], rax
        0x48, 0x89, 0x91, 0x08, 0x01, 0, 0,  // mov [rcx+0x108], rdx
        0xC3};                            // ret
    const auto toName = static_cast<std::int32_t>(static_cast<std::int64_t>(name) - (b.code + 7));
    std::memcpy(container.data() + 3, &toName, 4);
    b.Code(container);
    get = b.Ret();
    set = b.code;
    b.Code(SetInfoCode(flags, skip));
    const std::uint32_t setEnd = b.code;
    const std::uint32_t getter = b.code;
    b.Code(InfoAccessor(getter, get, 0x20 + flags, true));
    const std::uint32_t setter = b.code;
    b.Code(InfoAccessor(setter, set, 0x20 + flags, false));
    b.Class(".?AVZDisplayObject@flash@gfx@@", {getter, setter});
    const std::uint32_t l2g = b.Str("localToGlobal");
    toGlobal = b.code;
    b.Code(LocalToGlobalCode(toGlobal, l2g, 0x28));
    constexpr std::uint32_t own = 0x7800;
    b.bytes[own] = 1;
    b.bytes[own + 2] = 0;
    ExceptionDirectory(b, {{set, setEnd, own}, {toGlobal, toGlobal + 28, own}});
    return found::Discover(b.View());
}

void TheCrosshairIsReachedThroughZDisplayObjectsAccessors() {
    std::uint32_t get = 0, set = 0, toGlobal = 0;
    const found::Found f = ReticleImage(0x40, get, set, toGlobal);
    CHECK(f.reticle.has_value());
    if (!f.reticle) return;
    const found::Reticle& r = *f.reticle;
    CHECK(r.update == 0 && r.container == 0x100);
    CHECK(r.value == 0x40 && r.valueData == 0x58 && r.valueInterface == 0x50 && r.infoFlags == 0x40);
    CHECK(r.getInfo == get && r.setInfo == set && r.localToGlobal == toGlobal && r.movieRoot == 0x28);
    CHECK(r.infoKnown && r.infoX == 0x100 && r.infoY == 0x108 && r.infoRotation == 0x110 && r.infoXScale == 0x118 && r.infoYScale == 0x120);
}

// A SetDisplayInfo that reads nothing for the rotation's bit leaves the
// crosshair unplaced, and the reticle's update still found.
void AnInfoFieldSetDisplayInfoDoesNotReadIsRefused() {
    std::uint32_t get = 0, set = 0, toGlobal = 0;
    const found::Found f = ReticleImage(0x40, get, set, toGlobal, 2);
    CHECK(f.reticle && !f.reticle->infoKnown && f.reticle->infoWhy.find("for bit 2") != std::string::npos);
}

// The fields-set word's two bytes must fit in the backend's 0x200 bytes of info.
void AFieldsWordPastTheBackendsInfoIsRefused() {
    std::uint32_t get = 0, set = 0, toGlobal = 0;
    CHECK(ReticleImage(0x1FE, get, set, toGlobal).reticle.has_value());
    const found::Found f = ReticleImage(0x1FF, get, set, toGlobal);
    CHECK(!f.reticle && f.reticleWhy == "the clip's display info is larger than the backend allows for");
}

// How the synthetic closest-hit query below is laid out and called.
struct QueryShape {
    std::uint32_t owned = 0x30;
    std::uint8_t firstRow = 0x30;
    std::uint8_t secondRow = 0x10;
    bool twoReleases = false;
    bool normal = true;
};

// A ZCollisionManager-like vtable whose slot 0 is a closest hit reading its
// input's ends at +0x30 and +0x30+secondRow and its mask at +8, with its
// output reset storing the fraction (1.0) at +0x14 and the list's end (-1) at
// +0x60; and three callers, each in its own exception directory entry, filling
// the input at rsp+0x20 (mask +8 from slot 5, flag word 0x100 at +0x5A) and
// reading the output at rsp+0xA0 after the call (list word +0x74, list +0x68,
// normal +0x40 dotted with the up axis, the reference at +owned let go of).
// Every offset is the test's own.
found::Rays QueryImage(Built& b, const QueryShape& shape) {
    std::vector<std::uint8_t> reset = {0xC7, 0x41, 0x14, 0x00, 0x00, 0x80, 0x3F,                    // mov dword [rcx+0x14], 1.0
                                       0x48, 0xC7, 0x81, 0x60, 0, 0, 0, 0xFF, 0xFF, 0xFF, 0xFF,  // mov qword [rcx+0x60], -1
                                       0xC3};                                                    // ret
    const std::uint32_t resetAt = b.Code(reset);
    const std::uint32_t hitAt = b.code;
    std::vector<std::uint8_t> hit = {0x49, 0x89, 0xD6,        // mov r14, rdx
                                     0x4C, 0x89, 0xC1,        // mov rcx, r8
                                     0xE8, 0, 0, 0, 0,        // call reset
                                     0x41, 0x0F, 0x28, 0x46, shape.firstRow,  // movaps xmm0, [r14+0x30]
                                     0x41, 0x0F, 0x28, 0x4E, static_cast<std::uint8_t>(shape.firstRow + shape.secondRow),  // movaps xmm1, [r14+0x30+row]
                                     0x41, 0x8B, 0x46, 0x08,  // mov eax, [r14+8]
                                     0xC3};                   // ret
    const auto toReset = static_cast<std::int32_t>(static_cast<std::int64_t>(resetAt) - (hitAt + 11));
    std::memcpy(hit.data() + 7, &toReset, 4);
    b.Code(hit);
    const std::uint32_t release = b.Ret(), otherRelease = b.Ret();
    const std::uint32_t up = (b.data + 0xF) & ~0xFu;
    const float axis[4] = {0.f, 0.f, 1.f, 0.f};
    b.Put(up, axis, sizeof axis);
    b.data = up + 0x10;
    found::Rays r;
    r.vtable = b.Class(".?AVZQueryTest@@", {hitAt});
    r.closestHit = 0;
    r.layerMask = 5;
    std::vector<std::array<std::uint32_t, 3>> entries;
    constexpr std::uint32_t own = 0x7800;
    b.bytes[own] = 1;
    b.bytes[own + 2] = 0;
    for (int i = 0; i < 3; ++i) {
        const std::uint32_t at = b.code;
        std::vector<std::uint8_t> c;
        const auto u32 = [&](std::uint32_t v) {
            for (int k = 0; k < 4; ++k) c.push_back(static_cast<std::uint8_t>(v >> (8 * k)));
        };
        const auto rel = [&](std::uint32_t target) { u32(static_cast<std::uint32_t>(static_cast<std::int64_t>(target) - (at + c.size() + 4))); };
        c.insert(c.end(), {0xFF, 0x50, 0x28});                                            // call [rax+0x28]
        c.insert(c.end(), {0x89, 0x44, 0x24, 0x28});                                      // mov [rsp+0x28], eax
        c.insert(c.end(), {0x66, 0xC7, 0x84, 0x24, 0x7A, 0, 0, 0, 0x00, 0x01});           // mov word [rsp+0x7A], 0x100
        c.insert(c.end(), {0x48, 0x8D, 0x54, 0x24, 0x20});                                // lea rdx, [rsp+0x20]
        c.insert(c.end(), {0x4C, 0x8D, 0x84, 0x24, 0xA0, 0, 0, 0});                       // lea r8, [rsp+0xA0]
        const std::uint32_t call = at + static_cast<std::uint32_t>(c.size());
        c.insert(c.end(), {0xFF, 0x10});                                                  // call [rax]
        c.insert(c.end(), {0xF7, 0x84, 0x24, 0x14, 0x01, 0, 0, 0, 0, 0, 0x40});           // test dword [rsp+0x114], 0x40000000
        c.insert(c.end(), {0x48, 0x39, 0xBC, 0x24, 0x08, 0x01, 0, 0});                    // cmp [rsp+0x108], rdi
        if (shape.normal) {
            c.insert(c.end(), {0x0F, 0x28, 0x84, 0x24, 0xE0, 0, 0, 0});                   // movaps xmm0, [rsp+0xE0]
            c.insert(c.end(), {0x0F, 0x59, 0x05});                                        // mulps xmm0, [rip+up]
            rel(up);
        }
        c.insert(c.end(), {0x48, 0x8B, 0x94, 0x24});                                      // mov rdx, [rsp+0xA0+owned]
        u32(0xA0 + shape.owned);
        c.insert(c.end(), {0x48, 0x85, 0xD2});                                            // test rdx, rdx
        c.insert(c.end(), {0x48, 0x8D, 0x8C, 0x24});                                      // lea rcx, [rsp+0xA0+owned]
        u32(0xA0 + shape.owned);
        c.push_back(0xE8);                                                                // call release
        rel(shape.twoReleases && i == 2 ? otherRelease : release);
        c.push_back(0xC3);                                                                // ret
        b.Code(c);
        entries.push_back({at, at + static_cast<std::uint32_t>(c.size()), own});
        r.closestHitCalls.push_back(call);
    }
    ExceptionDirectory(b, entries);
    return r;
}

void TheQueryLayoutIsReadOffTheCallsAndTheClosestHit() {
    Built b;
    found::Rays r = QueryImage(b, {});
    std::string why;
    CHECK(found::FindQueryLayout(b.View(), r, why));
    const found::QueryLayout& q = r.layout;
    CHECK(q.ends == 0x30 && q.mask == 8 && q.flags == 0x5A && q.fraction == 0x14 && q.listEnd == 0x60 && q.list == 0x68 && q.listWord == 0x74);
    CHECK(q.listInline == 0x40000000u && q.owned == 0x30 && q.normal == 0x40 && q.release != 0);
}

void AQueryWithoutANormalReadStillHasItsLayout() {
    Built b;
    QueryShape shape;
    shape.normal = false;
    found::Rays r = QueryImage(b, shape);
    std::string why;
    CHECK(found::FindQueryLayout(b.View(), r, why) && !r.layout.normal && !r.layout.normalWhy.empty());
}

void EndsNotOneRowApartAreRefused() {
    Built b;
    QueryShape shape;
    shape.secondRow = 0x20;
    found::Rays r = QueryImage(b, shape);
    std::string why;
    CHECK(!found::FindQueryLayout(b.View(), r, why) && why.find("one row after the other") != std::string::npos);
}

void EndsPastTheInputAreRefused() {
    Built b;
    QueryShape shape;
    shape.firstRow = 0x68;
    found::Rays r = QueryImage(b, shape);
    std::string why;
    CHECK(!found::FindQueryLayout(b.View(), r, why) && why.find("past the input") != std::string::npos);
}

void TwoWaysOfLettingGoAreRefused() {
    Built b;
    QueryShape shape;
    shape.twoReleases = true;
    found::Rays r = QueryImage(b, shape);
    std::string why;
    CHECK(!found::FindQueryLayout(b.View(), r, why) && why.find("2 different functions") != std::string::npos);
}

void AReferenceOverTheListIsRefused() {
    Built b;
    QueryShape shape;
    shape.owned = 0x68;
    found::Rays r = QueryImage(b, shape);
    std::string why;
    CHECK(!found::FindQueryLayout(b.View(), r, why) && why.find("overlapping") != std::string::npos);
}

}  // namespace

int main() {
    uht::test::Run("TheCamerasRowsReadAsAView", [] { TheCamerasRowsReadAsAView(); });
    uht::test::Run("AViewWrittenBackIsTheSameRows", [] { AViewWrittenBackIsTheSameRows(); });
    uht::test::Run("RowsThatAreNoCameraAreRefused", [] { RowsThatAreNoCameraAreRefused(); });
    uht::test::Run("TheCameraNodesRenderCallIsFoundByItsShape", [] { TheCameraNodesRenderCallIsFoundByItsShape(); });
    uht::test::Run("TwoSlotsOfThatShapeAreRefused", [] { TwoSlotsOfThatShapeAreRefused(); });
    uht::test::Run("ARenderCallThatCopiesNoProjectionIsRefused", [] { ARenderCallThatCopiesNoProjectionIsRefused(); });
    uht::test::Run("NoClassNoNode", [] { NoClassNoNode(); });
    uht::test::Run("TheAimShowsWhereTheCleanViewLooks", [] { TheAimShowsWhereTheCleanViewLooks(); });
    uht::test::Run("ALeanMovesTheAimByWhatItMeets", [] { ALeanMovesTheAimByWhatItMeets(); });
    uht::test::Run("TheWeaponIsHeldOnTheCrosshair", [] { TheWeaponIsHeldOnTheCrosshair(); });
    uht::test::Run("TheGameStateBitsAreReadOffEachStatesEntryAndExit", [] { TheGameStateBitsAreReadOffEachStatesEntryAndExit(); });
    uht::test::Run("AStateThatClearsAnotherBitThanItSetsIsRefused", [] { AStateThatClearsAnotherBitThanItSetsIsRefused(); });
    uht::test::Run("DisplayObjectAccessorsThatReachNoInfoAreNoCrosshair", [] { DisplayObjectAccessorsThatReachNoInfoAreNoCrosshair(); });
    uht::test::Run("TheSightsAreTheStanceStatesThatReachTheirCharacter", [] { TheSightsAreTheStanceStatesThatReachTheirCharacter(); });
    uht::test::Run("StancesThatReachTheirCharacterTwoWaysAreRefused", [] { StancesThatReachTheirCharacterTwoWaysAreRefused(); });
    uht::test::Run("NoPlayerClassNoSights", [] { NoPlayerClassNoSights(); });
    uht::test::Run("AChainThatReadsThisTwiceIsNoChain", [] { AChainThatReadsThisTwiceIsNoChain(); });
    uht::test::Run("TheSameLoadAgainIsACopy", [] { TheSameLoadAgainIsACopy(); });
    uht::test::Run("TheFirstPersonProjectionIsTheRowsReadAfterTheNodesProjection", [] { TheFirstPersonProjectionIsTheRowsReadAfterTheNodesProjection(); });
    uht::test::Run("RowsThatAreNotAProjectionAreNoFirstPersonProjection", [] { RowsThatAreNotAProjectionAreNoFirstPersonProjection(); });
    uht::test::Run("TheRayQueryIsTheSlotCalledMostAfterTheMask", [] { TheRayQueryIsTheSlotCalledMostAfterTheMask(); });
    uht::test::Run("ATieAfterTheMaskIsRefused", [] { ATieAfterTheMaskIsRefused(); });
    uht::test::Run("TwoCollisionManagersAreRefused", [] { TwoCollisionManagersAreRefused(); });
    uht::test::Run("TheCollisionManagerIsLookedForAgainUntilBuilt", [] { TheCollisionManagerIsLookedForAgainUntilBuilt(); });
    uht::test::Run("AMaskThatIsNotThirtyTwoBitsIsNone", [] { AMaskThatIsNotThirtyTwoBitsIsNone(); });
    uht::test::Run("ACallBetweenTheLoadAndTheSlotIsNotTheManagers", [] { ACallBetweenTheLoadAndTheSlotIsNotTheManagers(); });
    uht::test::Run("AManagerNothingUsesYetIsNotBuilt", [] { AManagerNothingUsesYetIsNotBuilt(); });
    uht::test::Run("TheCrosshairMovesByThePicturesHeightOnTheHud", [] { TheCrosshairMovesByThePicturesHeightOnTheHud(); });
    uht::test::Run("ALetterboxedHudUsesThePictureWidthOnBothAxes", [] { ALetterboxedHudUsesThePictureWidthOnBothAxes(); });
    uht::test::Run("ASuperWidePictureScalesItsStageToTheViewport", [] { ASuperWidePictureScalesItsStageToTheViewport(); });
    uht::test::Run("AHudWithNoSizeIsNotUsed", [] { AHudWithNoSizeIsNotUsed(); });
    uht::test::Run("ATurnedParentIsSolvedForItsOwnAxes", [] { ATurnedParentIsSolvedForItsOwnAxes(); });
    uht::test::Run("TheMoviesViewIsReadOffItsVtable", [] { TheMoviesViewIsReadOffItsVtable(); });
    uht::test::Run("AMovieViewIsOneViewportAndOneVisibleRect", [] { AMovieViewIsOneViewportAndOneVisibleRect(); });
    uht::test::Run("TheGamesPlaceIsKeptAndTheBackendsIsNot", [] { TheGamesPlaceIsKeptAndTheBackendsIsNot(); });
    uht::test::Run("LocalToGlobalIsTheFunctionNamingIt", [] { LocalToGlobalIsTheFunctionNamingIt(); });
    uht::test::Run("AChainAfterAnOddCountOfUnwindCodesIsFollowed", [] { AChainAfterAnOddCountOfUnwindCodesIsFollowed(); });
    uht::test::Run("LocalToGlobalInNoListedFunctionIsRefused", [] { LocalToGlobalInNoListedFunctionIsRefused(); });
    uht::test::Run("TheCrosshairIsReachedThroughZDisplayObjectsAccessors", [] { TheCrosshairIsReachedThroughZDisplayObjectsAccessors(); });
    uht::test::Run("AnInfoFieldSetDisplayInfoDoesNotReadIsRefused", [] { AnInfoFieldSetDisplayInfoDoesNotReadIsRefused(); });
    uht::test::Run("TheQueryLayoutIsReadOffTheCallsAndTheClosestHit", [] { TheQueryLayoutIsReadOffTheCallsAndTheClosestHit(); });
    uht::test::Run("EndsPastTheInputAreRefused", [] { EndsPastTheInputAreRefused(); });
    uht::test::Run("AQueryWithoutANormalReadStillHasItsLayout", [] { AQueryWithoutANormalReadStillHasItsLayout(); });
    uht::test::Run("EndsNotOneRowApartAreRefused", [] { EndsNotOneRowApartAreRefused(); });
    uht::test::Run("TwoWaysOfLettingGoAreRefused", [] { TwoWaysOfLettingGoAreRefused(); });
    uht::test::Run("AReferenceOverTheListIsRefused", [] { AReferenceOverTheListIsRefused(); });
    uht::test::Run("AFieldsWordPastTheBackendsInfoIsRefused", [] { AFieldsWordPastTheBackendsInfoIsRefused(); });
    return uht::test::Tally();
}
