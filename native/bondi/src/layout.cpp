// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "layout.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <stdexcept>
#include <string>
#include <string_view>

// Addresses in the comments are virtual addresses (image base 0x400000) in
// the Steam LANoire.exe, file version 2675.1, read in the running game's
// memory, where each pattern was checked against the whole exe.
namespace uht::bondi::layout {
namespace {

using std::uint8_t;
using std::uint32_t;

uint32_t U32(const uint8_t* p) { return static_cast<uint32_t>(scan::Address(p)); }
std::int32_t I32(const uint8_t* p) { return static_cast<std::int32_t>(scan::Address(p)); }
std::int8_t I8(const uint8_t* p) { return static_cast<std::int8_t>(*p); }

std::string Hex(std::uintptr_t v) {
    char b[16];
    std::snprintf(b, sizeof b, "0x%x", static_cast<unsigned>(v));
    return b;
}

[[noreturn]] void Fail(const std::string& why) { throw std::runtime_error(why); }

// `n` bytes from `at`, which must lie in the image.
scan::Image Span(const scan::Image& image, const uint8_t* at, std::size_t n, const char* what) {
    const auto p = reinterpret_cast<std::uintptr_t>(at);
    if (!image.Holds(p, n)) Fail(std::string(what) + " is not inside LANoire.exe");
    return {p, n};
}

uint8_t* Call(const scan::Image& image, uint8_t* insn, const char* what) {
    if (*insn != 0xE8) Fail(std::string(what) + " is not a call");
    uint8_t* to = scan::RelTarget(insn);
    if (!image.Holds(reinterpret_cast<std::uintptr_t>(to), 1)) Fail(std::string(what) + " calls outside LANoire.exe");
    return to;
}

const char* VtableClass(const scan::Image& image, std::uintptr_t vtable) { return scan::ClassName(image, &vtable); }

bool Any(const scan::Image& image, const std::string& pattern) {
    uint8_t* first;
    return scan::All(image, pattern, &first, 1) > 0;
}

// The bytes of a pattern string for a 32-bit value, little endian.
std::string Bytes(std::uintptr_t v) {
    char b[16];
    std::snprintf(b, sizeof b, "%02X %02X %02X %02X", static_cast<unsigned>(v & 0xff), static_cast<unsigned>((v >> 8) & 0xff),
                  static_cast<unsigned>((v >> 16) & 0xff), static_cast<unsigned>((v >> 24) & 0xff));
    return b;
}

// SetCamera(this = source Camera, EngineCameraManager*), __thiscall, ret 4
// (0xc816b0): copies the Camera (call at +0x11), rebuilds the view (+0x18) and
// the projection (+0x1d), then multiplies projection (lea at +0x22) by view
// (lea at +0x25) and builds the frustum.
constexpr std::string_view kSetCamera =
    "55 8B EC 83 E4 F0 83 EC 44 53 8B 5D 08 56 57 8B C3 E8 ?? ?? ?? ?? 8B F3 E8 ?? ?? ?? ?? E8 ?? ?? ?? ?? 8D 43 ?? 8D 7B ??";
// The main loop's render frame (app, dt), __stdcall, ret 8 (0x9ee930). It may
// push the gameplay CameraManager's camera again (the call at +0xDC, after mov
// ecx,[CameraManager] at +0xCA), then draws.
constexpr std::string_view kRenderFrame =
    "55 8B EC 83 E4 F0 83 EC 44 A1 ?? ?? ?? ?? 53 8B 5D 08 56 57 8B 3D ?? ?? ?? ?? 8D 74 24 20 89 44 24 1C E8";
constexpr std::size_t kRenderFramePushCall = 0xDC, kRenderFrameCameraManager = 0xCA;
// Inside that camera push: the EngineCameraManager global loaded and pushed,
// then the call of SetCamera.
constexpr std::string_view kPushSetCamera = "8B 0D ?? ?? ?? ?? 8A 83 E5 00 00 00 51 8B CE 88 84 24 ?? ?? ?? ?? E8";
constexpr std::size_t kPushSetCameraCall = 22, kPushSearchBytes = 0x180;
// The view rebuild (0xd4e180, ESI = camera) loads the world rows position,
// forward, right, up in that order (+0xc, +0x1d, +0x2e, +0x3f), and its first
// store of a view row from [esp] is the view's first.
constexpr std::string_view kViewRows =
    "55 8B EC 83 E4 F0 83 EC 50 0F 28 86 ?? ?? ?? ?? ?? ?? ?? ?? ?? E8 ?? ?? ?? ?? "
    "0F 28 86 ?? ?? ?? ?? ?? ?? ?? ?? ?? E8 ?? ?? ?? ?? "
    "0F 28 86 ?? ?? ?? ?? ?? ?? ?? ?? ?? E8 ?? ?? ?? ?? "
    "0F 28 86 ?? ?? ?? ??";
constexpr std::string_view kViewStore = "0F 28 14 24 0F 29 56 ??";
// The projection rebuild (0xd4e320, ESI = camera): the screen's aspect stored
// and loaded around the orthographic test (0xd4e382), and the perspective
// tail (0xd4e50e) that loads far, the field of view and near, divides the
// field of view by the aspect, builds the projection and scales its [1][1].
constexpr std::string_view kAspect = "F3 0F 11 86 ?? ?? ?? ?? 80 BE ?? ?? ?? ?? 00 F3 0F 10 86 ?? ?? ?? ?? 0F 84";
constexpr std::string_view kPerspective =
    "D9 86 ?? ?? ?? ?? F3 0F 10 8E ?? ?? ?? ?? 83 EC 10 ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? "
    "D9 86 ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? "
    "F2 0F 5E C8 ?? ?? ?? ?? ?? ?? ?? ?? "
    "8D 4E ?? ?? ?? ?? ?? ?? ?? E8 ?? ?? ?? ?? F3 0F 10 4E ??";
constexpr std::size_t kBuilderBytes = 0x300;

// The Camera copy (0xc81700, ECX = source, EAX = destination) is a straight
// run of field copies up to its ret; what it reads is the Camera.
constexpr int kCameraCopyFields = 128;
constexpr std::size_t kCameraCopyBytes = kCameraCopyFields * 14 + 1;
std::size_t CameraExtent(const scan::Image& image, const uint8_t* p) {
    Span(image, p, kCameraCopyBytes, "the Camera copy");
    std::size_t extent = 0;
    for (int n = 0; n < kCameraCopyFields; ++n) {
        std::size_t load = 0, width = 0, len = 0;
        if (p[0] == 0xC3) return extent;
        if (p[0] == 0x0F && p[1] == 0x28 && p[2] == 0x41 && p[3] >= 0x80) Fail("the Camera copy reads a field before the Camera");
        if (p[0] == 0x0F && p[1] == 0x28 && p[2] == 0x41) load = p[3], width = 16, len = 4;
        else if (p[0] == 0x0F && p[1] == 0x28 && p[2] == 0x81) load = U32(p + 3), width = 16, len = 7;
        else if (p[0] == 0xD9 && p[1] == 0x81) load = U32(p + 2), width = 4, len = 6;
        else if (p[0] == 0x0F && p[1] == 0xB6 && p[2] == 0x91) load = U32(p + 3), width = 1, len = 7;
        else Fail("the Camera copy has an instruction other than a field copy at " + Hex(reinterpret_cast<std::uintptr_t>(p) - image.base));
        const uint8_t* store = p + len;
        std::size_t to = 0, storeLen = 0;
        if (store[0] == 0x0F && store[1] == 0x29 && store[2] == 0x40 && store[3] >= 0x80) Fail("the Camera copy writes a field before the Camera");
        if (store[0] == 0x0F && store[1] == 0x29 && store[2] == 0x40) to = store[3], storeLen = 4;
        else if (store[0] == 0x0F && store[1] == 0x29 && store[2] == 0x80) to = U32(store + 3), storeLen = 7;
        else if (store[0] == 0xD9 && store[1] == 0x98) to = U32(store + 2), storeLen = 6;
        else if (store[0] == 0x88 && store[1] == 0x90) to = U32(store + 2), storeLen = 6;
        else Fail("the Camera copy loads a field without storing it");
        if (to != load) Fail("the Camera copy stores a field somewhere other than where it read it");
        extent = std::max(extent, load + width);
        p = store + storeLen;
    }
    Fail("the Camera copy does not return within " + std::to_string(kCameraCopyFields) + " fields");
}

// Every code that takes the camera mode on top of the CameraManager's stack
// loads the global, the stack's end from it, and the pointer 4 before that
// end: each load's register is the next one's base, with no index byte.
std::size_t CameraStackEnd(const scan::Image& image, std::uintptr_t cameraManager) {
    const std::string pattern = "?? " + Bytes(cameraManager) + " 8B ?? ?? ?? ?? ?? 8B ?? FC";
    uint8_t* hits[32];
    const int n = scan::All(image, pattern, hits, 32);
    if (n > 32) Fail("more than 32 reads of the CameraManager's stack were found");
    std::uint32_t end = 0;
    int agree = 0;
    for (int i = 0; i < n; ++i) {
        const uint8_t* h = hits[i];
        if (reinterpret_cast<std::uintptr_t>(h) == image.base) continue;
        const bool load = h[0] == 0xA1 || (h[-1] == 0x8B && (h[0] & 0xC7) == 0x05);
        if (!load) continue;
        const int manager = h[0] == 0xA1 ? 0 : (h[0] >> 3) & 7, endReg = (h[6] >> 3) & 7;
        if ((h[6] & 0xC0) != 0x80 || (h[6] & 7) != manager || (h[6] & 7) == 4) continue;
        if ((h[12] & 0xC0) != 0x40 || (h[12] & 7) != endReg || (h[12] & 7) == 4) continue;
        const std::uint32_t at = U32(h + 7);
        if (agree && at != end) Fail("the code that reads the camera on top of the CameraManager's stack reads two different stack ends");
        end = at;
        ++agree;
    }
    if (agree < 3) Fail("fewer than 3 reads of the camera on top of the CameraManager's stack were found");
    return end;
}

}  // namespace

Camera FindCamera(const scan::Image& image) {
    Camera c;
    c.setCamera = scan::Unique(image, "SetCamera", kSetCamera);
    c.renderFrame = scan::Unique(image, "the render frame", kRenderFrame);
    uint8_t* push = c.renderFrame[kRenderFramePushCall] == 0xE8 ? scan::RelTarget(c.renderFrame + kRenderFramePushCall) : nullptr;
    if (!push || !image.Holds(reinterpret_cast<std::uintptr_t>(push), kPushSearchBytes))
        Fail("the render frame's camera push is not where it was");
    uint8_t* site = scan::Unique(Span(image, push, kPushSearchBytes, "the camera push"), "the camera push's SetCamera call", kPushSetCamera);
    if (scan::RelTarget(site + kPushSetCameraCall) != c.setCamera) Fail("the render frame's camera push does not call SetCamera");
    if (c.renderFrame[kRenderFrameCameraManager] != 0x8B || c.renderFrame[kRenderFrameCameraManager + 1] != 0x0D)
        Fail("the render frame does not load the CameraManager where it did");
    c.cameraManager = scan::Address(c.renderFrame + kRenderFrameCameraManager + 2);
    c.engineCameraManager = scan::Address(site + 2);
    if (!image.Holds(c.cameraManager, 4) || !image.Holds(c.engineCameraManager, 4)) Fail("the camera managers' globals are outside LANoire.exe");

    const std::size_t extent = CameraExtent(image, Call(image, c.setCamera + 0x11, "SetCamera's Camera copy"));
    c.size = (extent + 15) & ~std::size_t{15};
    if (c.size > kCameraCapacity) Fail("SetCamera reads " + Hex(extent) + " bytes of a Camera, more than the " + Hex(kCameraCapacity) + " the backend keeps");
    c.projection = c.setCamera[0x24];
    c.view = c.setCamera[0x27];

    uint8_t* view = Call(image, c.setCamera + 0x18, "SetCamera's view rebuild");
    scan::Unique(Span(image, view, kViewRows.size() / 3 + 1, "the view rebuild"), "the view rebuild's world rows", kViewRows);
    const std::uint32_t rows[4] = {U32(view + 0xC), U32(view + 0x1D), U32(view + 0x2E), U32(view + 0x3F)};
    c.world = *std::min_element(rows, rows + 4);
    if (rows[0] != c.world + 0x30 || rows[1] != c.world + 0x20 || rows[2] != c.world || rows[3] != c.world + 0x10)
        Fail("the view rebuild's world rows are not four rows apart from position, forward, right and up");
    uint8_t* viewStore;
    if (!scan::All(Span(image, view, kBuilderBytes, "the view rebuild"), kViewStore, &viewStore, 1)) Fail("the view rebuild's first row store was not found");
    if (viewStore[7] != c.view) Fail("the view rebuild stores the view somewhere other than SetCamera multiplies it from");

    uint8_t* projection = Call(image, c.setCamera + 0x1d, "SetCamera's projection rebuild");
    const scan::Image builder = Span(image, projection, kBuilderBytes + 0x100, "the projection rebuild");
    const uint8_t* aspect = scan::Unique(builder, "the projection rebuild's aspect", kAspect);
    c.aspect = U32(aspect + 4);
    if (U32(aspect + 0x13) != c.aspect) Fail("the projection rebuild loads the aspect from somewhere other than it stored it");
    const uint8_t* tail = scan::Unique(builder, "the projection rebuild's perspective", kPerspective);
    c.farPlane = U32(tail + 2);
    c.fov = U32(tail + 0xA);
    c.nearPlane = U32(tail + 0x1D);
    if (tail[0x3D] != c.projection) Fail("the projection rebuild builds the projection somewhere other than SetCamera multiplies it from");
    c.proj11 = tail[0x4D];
    if (c.proj11 != c.projection + 0x14) Fail("the projection rebuild scales a field other than the projection's [1][1]");
    for (const std::size_t f : {c.view + 0x40, c.projection + 0x40, c.world + 0x40, c.fov + 4, c.aspect + 4, c.nearPlane + 4, c.farPlane + 4})
        if (f > extent) Fail("a Camera field the backend reads lies past the " + Hex(extent) + " bytes SetCamera copies");

    c.stackEnd = CameraStackEnd(image, c.cameraManager);
    return c;
}

namespace {

// An actor's attach point, as a matrix in the actor's own frame: ESI = the
// actor's attach holder, EDI = the point, the matrix's address back in EAX.
constexpr const char* kAttach =
    "55 8B EC 83 E4 F0 83 EC 40 80 BC 37 ?? ?? ?? ?? 00 75 ?? 8D 47 02 C1 E0 06 03 C6";
// The actor's constructor taking the address of its attach holder (imm32 at +12).
constexpr const char* kHolder = "0F 57 C0 0F 29 83 30 1E 00 00 8D B3 ?? ?? ?? ?? BF 03 00 00 00";
// The render copy of the actor's world rows (source imm32 at +3, copy at +0xa; 0x543b44).
constexpr const char* kRenderCopy =
    "0F 28 87 ?? ?? ?? ?? 0F 29 87 ?? ?? ?? ?? 0F 28 87 ?? ?? ?? ?? 0F 29 87 ?? ?? ?? ?? 0F 28 87 ?? ?? ?? ?? 0F 29 87 ?? ?? ?? ?? 0F 28 87 ?? ?? ?? ?? 0F 29 87 ?? ?? ?? ??";
// The camera-stage visibility change (0x477cf0): it reads the actor flags
// (imm32 at +4), merges the hat-drawn bit (and dl,bit at +0x1f) and writes
// them back through the actor moved on by +9 (store at +0x24).
constexpr const char* kVisibility =
    "8B 06 8A 88 ?? ?? ?? ?? 05 ?? ?? ?? ?? 5B F6 C1 01 74 ?? 8A 54 24 07 02 D2 02 D2 32 D1 80 E2 ?? 32 D1 88 90 ?? ?? ?? ??";
// The function at 0x52f7f0 on the actor's drawable, ESI = drawable: its head part list
// (+2), the head-shown byte (+8), the actor data back from the drawable
// (+0x13) and the head part handle in it (+0x1a), resolved through the handle
// table (+0x2e, its entries at +0x34, an entry's object at [eax*stride+edx+
// object], SIB +0x3a, displacement +0x3b) to the part's component (+0x3e), shown
// or hidden in the attach holder (lea edi at +0x45) by SetComponentVisible
// (call at +0x49), and the face byte cleared (+0x50).
constexpr const char* kHeadPart =
    "8B 86 ?? ?? ?? ?? 8A 8E ?? ?? ?? ?? ?? ?? ?? 75 ?? 8B 86 ?? ?? ?? ?? 0F B7 80 ?? ?? ?? ?? BA FF FF 00 00 ?? ?? ?? ?? ?? ?? ?? ?? ?? "
    "8B 15 ?? ?? ?? ?? 8B 52 ?? ?? ?? ?? 8B 44 ?? ?? 8B 80 ?? ?? ?? ?? ?? 8D BE ?? ?? ?? ?? E8 ?? ?? ?? ?? "
    "C6 86 ?? ?? ?? ?? 00";
// Its other branch, where the actor's head is an override list: the jne at
// +4 goes to the list head's component load, mov ebp,[eax+c], c at +0x18.
constexpr const char* kHeadOverride = "8B 00 85 C0 75 ?? 8B 96 ?? ?? ?? ?? 0F B7 82 ?? ?? ?? ?? EB ?? 55 8B 68 ??";
// SetComponentVisible (0xdea290; EDI = holder, CL = shown, the component
// pushed): the component vector [+5, +2), the extra component (+0x26) and its
// slot (+0x2c), and the shown byte per slot (+0x30).
constexpr const char* kSetComponentVisible =
    "8B 47 ?? 2B 47 ?? 55 8B 6C 24 ?? 56 C1 F8 02 ?? ?? ?? ?? 76 ?? 8B 57 ?? 39 2A 74 ?? ?? ?? ?? ?? ?? ?? 72 ?? "
    "39 6F ?? 75 ?? 0F B6 47 ?? 88 4C 38 ??";
// The drawable in the actor (imm32 at +0x1f).
constexpr const char* kDrawable = "F6 80 ?? ?? ?? ?? 02 74 1F 0F B6 93 ?? ?? ?? ?? 8B 4D 14 52 8B 55 10 51 8B 4D 0C 52 51 8D 88 ?? ?? ?? ?? E8";
// The drawable's draw (0x52fc80): thiscall, (a, flags, b, c), ret 0x10.
constexpr const char* kDraw =
    "55 8B EC 83 E4 F0 6A FF 68 ?? ?? ?? ?? 64 A1 ?? ?? ?? ?? 50 81 EC 98 01 00 00 ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? 8B 45 08 8B F1 F6 86 ?? ?? ?? ?? 08";
// The sun shadow driver's draw of the shadow casters (0xcdf5f9) pushes the
// pass flag that marks a shadow draw (imm8 at +4); the drawable's draw tests
// that flag (test cl,flag) before its camera distance cull.
constexpr const char* kShadowDriver = "8B 3C B1 6A ?? 50 E8 ?? ?? ?? ?? 46 3B 73 08 72";
// The on-foot input context's choice of controller map (EDX = the context, the
// map back in EAX, plain ret): the strafe map's handle in the context (imm32 at
// +0x29) and the handle table global (+0x3c).
constexpr const char* kChooseMap =
    "8B 0D ?? ?? ?? ?? 8B 41 10 85 C0 74 ?? 8B 80 ?? ?? ?? ?? 85 C0 74 ?? 83 78 04 01 74 ?? F6 81 ?? ?? ?? ?? 01 74 ?? 0F B7 82 ?? ?? ?? ??";
// The animation group reselect, stdcall(actor): the forced group handle (imm32 at +0x25).
constexpr const char* kReselect =
    "55 8B EC 83 E4 F0 83 EC 54 53 8B 5D 08 56 57 8B F3 E8 ?? ?? ?? ?? 88 44 24 ?? 84 C0 0F 84 ?? ?? ?? ?? 0F B7 83 ?? ?? ?? ??";
// Inside it: the actor data (+2), its group handles (+9) and the handle table (+0x1f).
constexpr const char* kGroups = "8B 83 ?? ?? ?? ?? 0F B7 80 ?? ?? ?? ?? B9 FF FF 00 00 66 3B C1 75 04 33 F6 EB 0F 0F B7 D0 A1 ?? ?? ?? ??";
// And the group the actor plays (imm32 at +8).
constexpr const char* kCurrentGroup = "8B B3 ?? ?? ?? ?? 3B B3 ?? ?? ?? ?? 74 43 66 83 BE ?? ?? ?? ?? 00 74 39";
// The release of a forced group (the function at 0x5004f0 and two others like it): the
// forced handle (+3), the handle table (+0x18) and its entries (+0x1e); it
// takes 1 from the entry's count (add [ecx*stride+edx+count],-1, ModRM +0x23,
// SIB +0x24, with no displacement) and reads the entry's object (+0x2d).
constexpr const char* kReleaseGroup =
    "0F B7 88 ?? ?? ?? ?? 05 ?? ?? ?? ?? BA FF FF 00 00 66 3B CA 74 ?? 8B 35 ?? ?? ?? ?? 8B 56 ?? 0F B7 C9 83 ?? ?? FF 8D 0C ?? 75 ?? 8B 51 ??";
// The locomotion's read of the actor's current group (0x4f28ea; -0x9fc and
// -0xb90 from EBX, so their difference is the group), then the walk to its
// movement group (call at +0xc, the function at 0x620730): the movement group (+2), the
// handle table (+0xc) and the parent group's handle (+0x13).
constexpr const char* kGroupMovementRead =
    "8B 83 ?? ?? ?? ?? 8D B3 ?? ?? ?? ?? E8 ?? ?? ?? ?? 8B C8 8B C7 89 4C 24 14 E8 ?? ?? ?? ?? F6 43 32 08";
constexpr const char* kGroupMovement = "83 B8 ?? ?? ?? ?? 00 56 75 ?? 8B 35 ?? ?? ?? ?? 0F B7 50 ??";
// The camera's pull-around modifier update (0x753150), thiscall(dt), ret 4,
// which reads its source camera (+0x13).
constexpr const char* kPullAround = "55 8B EC 83 E4 F0 81 EC 74 02 00 00 53 56 57 8B D9 8B 83 ?? ?? ?? ?? F3 0F 10 78 68";
// Inside it: the camera manager global (+2), its follow modifier (byte at +8)
// and the follow modifier's last eye (+0xc).
constexpr const char* kCameraModifiers = "8B 35 ?? ?? ?? ?? 8B 46 ?? 0F 28 88 ?? ?? ?? ??";
// The pull-around keeps its own view direction where the follow modifier keeps
// its own: movaps [ebx+d8],xmm (0x7531d2, 0x753486).
constexpr std::size_t kPullAroundBytes = 0x600;
// The follow modifier's update (0x752cbe): its source camera (+2), the byte
// that says it has run (+0x15) and its last eye (+0x1d); then (0x752d39) the
// view direction it normalises in place (+3, stored back at +0x21).
constexpr const char* kFollowRan =
    "8B 8E ?? ?? ?? ?? 8B 01 8B 50 ?? FF D2 8B F8 84 DB 75 ?? 38 9E ?? ?? ?? ?? 74 ?? 8D 86 ?? ?? ?? ?? 50 8D 4E ?? E8";
constexpr const char* kFollowDirection =
    "0F 28 46 ?? 0F 14 CB E8 ?? ?? ?? ?? 0F 28 C8 F3 0F 10 44 24 ?? 8D 4C 24 ?? 0F C6 C0 00 51 0F 29 4E ?? 0F 59 C1";
// The actor's constructor (0x538a81) making its UnconstrainedMovementSystem
// (vtable imm32 at +8) the current movement system (+0x20).
constexpr const char* kMovementSystem = "8D 83 ?? ?? ?? ?? C7 00 ?? ?? ?? ?? C7 83 ?? ?? ?? ?? ?? ?? ?? ?? C6 44 24 ?? ?? 0F 57 C0 89 83 ?? ?? ?? ??";
// UnconstrainedMovementSystem's update (a virtual, 0x4fbae0): the dot of the
// forward row (+3) with the idle facing (+0x17), and the turn controller's
// active bit (+2), tested before it turns the body itself.
constexpr const char* kIdleFacing = "0F 28 83 ?? ?? ?? ?? 8D 44 24 ?? 50 E8 ?? ?? ?? ?? 8D 4C 24 ?? 8D B3 ?? ?? ?? ?? 51 8B CE E8";
constexpr const char* kTurning = "F6 83 ?? ?? ?? ?? 01 8D BB ?? ?? ?? ?? 89 7C 24 ?? 75";
constexpr std::size_t kMovementUpdateBytes = 0x200;
constexpr int kMovementSystemSlots = 32;
// The inlined facing store the game repeats wherever it turns an actor: test
// the movement flags (+2) for bit 1, the facing locked, and store the new
// facing (+0x17) when it is clear.
constexpr const char* kFacingStore = "F6 ?? ?? ?? ?? ?? 02 75 ?? 0F 57 C9 F3 0F 10 15 ?? ?? ?? ?? 0F 29 ?? ?? ?? ?? ??";

uint32_t Imm(const scan::Image& image, const char* what, const char* pattern, std::size_t at) {
    return U32(scan::Unique(image, what, pattern) + at);
}

// A pattern for the bytes of `s`.
std::string Text(std::string_view s) {
    std::string p;
    char b[4];
    for (const char ch : s) {
        std::snprintf(b, sizeof b, " %02X", static_cast<unsigned>(static_cast<uint8_t>(ch)));
        p += b;
    }
    return p.substr(1);
}
std::string CString(std::string_view s) { return "00 " + Text(s) + " 00"; }

// The one NUL-bounded string `s` in the image.
std::uintptr_t StringAt(const scan::Image& image, std::string_view s) {
    return reinterpret_cast<std::uintptr_t>(scan::Unique(image, std::string("the string \"" + std::string(s) + "\"").c_str(), CString(s))) + 1;
}

// The attach point names the game's reflection gives the attach enum, as
// "0=Left Hand|Right Hand|...|Eye Level|...": the eye's index is its place in
// that list. At least one call of the attach function passes it (mov edi,eye;
// call attach; 0x4481e8).
constexpr std::string_view kEyeLevel = "Eye Level";
constexpr std::string_view kAttachNamesStart = "0=Left Hand|";
int AttachEye(const scan::Image& image, const uint8_t* attach) {
    const std::uintptr_t names = reinterpret_cast<std::uintptr_t>(scan::Unique(image, "the attach point names", "00 " + Text(kAttachNamesStart))) + 1;
    const char* list = reinterpret_cast<const char*>(names);
    const std::size_t length = strnlen(list, image.base + image.size - names);
    if (names + length >= image.base + image.size) Fail("the attach point names run to the end of LANoire.exe");
    int eye = -1, index = 0;
    std::string_view rest(list + 2, length - 2);
    for (;;) {
        const std::size_t bar = rest.find('|');
        if (index > 0 && rest.substr(0, bar).find('=') != std::string_view::npos)
            Fail("the attach point names number one of their own after the first");
        if (rest.substr(0, bar) == kEyeLevel) {
            if (eye >= 0) Fail("the attach point names hold two eye levels");
            eye = index;
        }
        if (bar == std::string_view::npos) break;
        rest.remove_prefix(bar + 1);
        ++index;
    }
    if (eye < 0) Fail("the attach point names have no eye level");
    char call[24];
    std::snprintf(call, sizeof call, "BF %02X 00 00 00 E8", static_cast<unsigned>(eye));
    uint8_t* calls[64];
    const int n = scan::All(image, call, calls, 64);
    if (n > 64) Fail("more than 64 calls with the eye's attach point were found");
    bool called = false;
    for (int i = 0; i < n; ++i) called |= scan::RelTarget(calls[i] + 5) == attach;
    if (!called) Fail("no call of the attach point passes the eye level's index");
    return eye;
}

// The animation groups' reflection (the function at 0x52c9f0) registers each
// group's handle field in order, pushing its offset, name and type before a
// call. The group that strafes is Brawling (Strafe8 with PlayerAimingStrafe
// off, read in a running game); its index is its field's offset over the
// handle's size.
constexpr const char* kFieldRegistration = "6A ?? 68 %s 6A ?? E8";
uint8_t* FieldRegistration(const scan::Image& image, std::string_view name, const uint8_t* near) {
    char pattern[64];
    std::snprintf(pattern, sizeof pattern, kFieldRegistration, Bytes(StringAt(image, name)).c_str());
    uint8_t* hits[8];
    const int n = scan::All(image, pattern, hits, 8);
    if (n > 8) Fail("more than 8 registrations of the field " + std::string(name) + " were found");
    uint8_t* found = nullptr;
    for (int i = 0; i < n; ++i) {
        if (near && (hits[i] > near || near - hits[i] > 0x400)) continue;
        if (found) Fail("the field " + std::string(name) + " is registered twice");
        found = hits[i];
    }
    if (!found) Fail("the field " + std::string(name) + " is not registered");
    return found;
}

int StrafeGroupIndex(const scan::Image& image) {
    const uint8_t* brawling = FieldRegistration(image, "Brawling", nullptr);
    const uint8_t* walk = FieldRegistration(image, "BrawlingWalk", nullptr);
    const uint8_t* neutral = FieldRegistration(image, "Neutral", brawling);
    for (const uint8_t* r : {walk, neutral})
        if (r[8] != brawling[8] || scan::RelTarget(const_cast<uint8_t*>(r) + 9) != scan::RelTarget(const_cast<uint8_t*>(brawling) + 9))
            Fail("the animation groups' fields are registered by different calls or types");
    const int size = walk[1] - brawling[1];
    if (neutral[1] != 0 || size != static_cast<int>(sizeof(std::uint16_t)) || brawling[1] % size)
        Fail("the animation groups are not a run of 16-bit handles from Neutral");
    return brawling[1] / size;
}

}  // namespace

FirstPerson FindFirstPerson(const scan::Image& image) {
    FirstPerson o;
    o.actors = scan::ActorList(image);
    o.attach = scan::Unique(image, "the attach point", kAttach);
    o.attachEye = AttachEye(image, static_cast<const uint8_t*>(o.attach));
    o.holder = Imm(image, "the attach holder", kHolder, 12);
    o.rows = scan::ActorRows(image);
    uint8_t* copy = scan::Unique(image, "the actor's render copy", kRenderCopy);
    if (U32(copy + 3) != o.rows) Fail("the actor's render copy is not of its world matrix");
    o.renderRows = U32(copy + 0xa);
    const uint8_t* visibilityChange = scan::Unique(image, "the visibility change", kVisibility);
    o.flags = U32(visibilityChange + 4);
    if (U32(visibilityChange + 9) + U32(visibilityChange + 0x24) != o.flags) Fail("the visibility change writes the hat bit into another field than it read");
    o.hatDrawn = visibilityChange[0x1f];
    if (!o.hatDrawn || (o.hatDrawn & (o.hatDrawn - 1))) Fail("the visibility change's hat bit is not one bit");
    o.drawable = Imm(image, "the actor's drawable", kDrawable, 0x1f);

    uint8_t* head = scan::Unique(image, "the head's shown flag", kHeadPart);
    o.headParts = U32(head + 2);
    o.headShown = U32(head + 8);
    o.data = o.drawable + I32(head + 0x13);
    o.headPart = U32(head + 0x1a);
    o.handles = reinterpret_cast<uint8_t**>(scan::Address(head + 0x2e));
    if (!image.Holds(reinterpret_cast<std::uintptr_t>(o.handles), 4)) Fail("the handle table global is outside LANoire.exe");
    o.tableEntries = head[0x34];
    if ((head[0x3a] & 0x3F) != 0x02) Fail("the head's part is not read from a handle table entry");
    o.entryStride = 1u << (head[0x3a] >> 6);
    o.entryObject = head[0x3b];
    if (o.entryObject & 0x80 || o.entryObject + 4 > o.entryStride) Fail("a handle table entry's object lies outside its entry");
    o.partComponent = U32(head + 0x3e);
    if (o.drawable + I32(head + 0x45) != o.holder) Fail("the head's part is shown in a holder other than the actor's attach holder");
    o.faceShown = U32(head + 0x50);
    uint8_t* other = head + 0x11 + I8(head + 0x10);
    scan::Unique(Span(image, other, 0x19, "the head override branch"), "the head override branch", kHeadOverride);
    if (other + 6 + I8(other + 5) != other + 0x15) Fail("the head override branch does not reach its component load");
    o.overrideComponent = other[0x18];

    const uint8_t* visible = Call(image, head + 0x49, "the head's SetComponentVisible");
    scan::Unique(Span(image, visible, 0x31, "SetComponentVisible"), "SetComponentVisible", kSetComponentVisible);
    o.holderEnd = visible[2];
    o.holderFirst = visible[5];
    if (visible[0x17] != o.holderFirst) Fail("SetComponentVisible walks a vector other than the one it counts");
    o.holderExtra = visible[0x26];
    o.holderExtraSlot = visible[0x2c];
    o.holderVisible = visible[0x30];

    o.draw = scan::Unique(image, "the drawable's draw", kDraw);
    const uint8_t* shadow = scan::Unique(image, "the sun shadow driver", kShadowDriver);
    o.shadowPass = shadow[4];
    if (!o.shadowPass || (o.shadowPass & (o.shadowPass - 1))) Fail("the sun shadow driver's pass flag is not one bit");
    char flagTest[16];
    std::snprintf(flagTest, sizeof flagTest, "F6 C1 %02X", static_cast<unsigned>(o.shadowPass));
    if (!Any(Span(image, o.draw, 0x400, "the drawable's draw"), flagTest))
        Fail("the drawable's draw does not test the shadow driver's pass flag");

    o.reselect = scan::Unique(image, "the animation group reselect", kReselect);
    o.forced = U32(static_cast<uint8_t*>(o.reselect) + 0x25);
    uint8_t* groups = scan::Unique(image, "the animation groups", kGroups);
    if (U32(groups + 2) != o.data) Fail("the animation groups are not in the actor data the head is");
    o.groups = U32(groups + 9);
    if (reinterpret_cast<uint8_t**>(scan::Address(groups + 0x1f)) != o.handles) Fail("the animation groups resolve through another handle table");
    o.current = Imm(image, "the current animation group", kCurrentGroup, 8);
    o.strafeGroup = StrafeGroupIndex(image);
    uint8_t* releases[8];
    const int nRelease = scan::All(image, kReleaseGroup, releases, 8);
    if (nRelease > 8) Fail("more than 8 animation group releases were found");
    const uint8_t* release = nullptr;
    for (int i = 0; i < nRelease; ++i)
        if (U32(releases[i] + 3) == o.forced) {
            if (release) Fail("two releases of the forced animation group were found");
            release = releases[i];
        }
    if (!release) Fail("the release of the forced animation group was not found");
    if (reinterpret_cast<uint8_t**>(scan::Address(release + 0x18)) != o.handles || release[0x1e] != o.tableEntries)
        Fail("the forced group's release counts in another handle table");
    // add dword [base+index*stride], imm8: mod 00, a SIB byte, so no displacement.
    if ((release[0x23] & 0xC7) != 0x04 || 1u << (release[0x24] >> 6) != o.entryStride || 1u << (release[0x28] >> 6) != o.entryStride)
        Fail("the forced group's release counts in entries of another size");
    o.entryCount = 0;
    if (release[0x2d] != o.entryObject) Fail("the forced group's release reads an entry's object somewhere other than the head's part does");

    uint8_t* read = scan::Unique(image, "the locomotion's movement group", kGroupMovementRead);
    if (static_cast<uint32_t>(I32(read + 2) - I32(read + 8)) != o.current) Fail("the locomotion reads a group other than the one the actor plays");
    const uint8_t* walk = Call(image, read + 0xc, "the movement group walk");
    scan::Unique(Span(image, walk, 0x14, "the movement group walk"), "the movement group walk", kGroupMovement);
    o.groupMovement = U32(walk + 2);
    if (reinterpret_cast<uint8_t**>(scan::Address(walk + 0xc)) != o.handles) Fail("the movement group walk resolves through another handle table");
    o.groupParent = walk[0x13];

    o.chooseMap = scan::Unique(image, "the controller map choice", kChooseMap);
    if (reinterpret_cast<uint8_t**>(scan::Address(o.chooseMap + 0x3c)) != o.handles)
        Fail("the controller map choice reads another handle table");
    o.strafeMap = U32(o.chooseMap + 0x29);

    o.pullAround = scan::Unique(image, "the camera's pull-around", kPullAround);
    const scan::Image pullCode = Span(image, o.pullAround, kPullAroundBytes, "the camera's pull-around");
    const uint8_t* modifiers = scan::Unique(pullCode, "the camera modifiers", kCameraModifiers);
    o.cameraManager = reinterpret_cast<uint8_t***>(scan::Address(modifiers + 2));
    if (!image.Holds(reinterpret_cast<std::uintptr_t>(o.cameraManager), 4)) Fail("the camera manager global is outside LANoire.exe");
    o.follow = modifiers[8];
    const uint8_t* ran = scan::Unique(image, "the follow modifier's update", kFollowRan);
    o.followSource = U32(ran + 2);
    o.followRan = U32(ran + 0x15);
    if (U32(ran + 0x1d) != U32(modifiers + 0xc)) Fail("the follow modifier keeps its last eye somewhere other than the pull-around reads it");
    if (U32(o.pullAround + 0x13) != o.followSource) Fail("the pull-around reads its source camera from somewhere other than the follow modifier");
    const uint8_t* direction = scan::Unique(Span(image, ran, 0x100, "the follow modifier's update"), "the follow modifier's view direction", kFollowDirection);
    o.direction = direction[3];
    if (direction[0x21] != o.direction) Fail("the follow modifier stores its view direction somewhere other than it read it");
    uint8_t* pullStores[16];
    char pullStore[24];
    std::snprintf(pullStore, sizeof pullStore, "0F 29 ?? %02X", static_cast<unsigned>(o.direction));
    const int nPullStores = scan::All(pullCode, pullStore, pullStores, 16);
    if (nPullStores > 16) Fail("more than 16 stores of the pull-around's view direction were found");
    bool pullStoresDirection = false;
    for (int i = 0; i < nPullStores; ++i) pullStoresDirection |= (pullStores[i][2] & 0xC7) == 0x43;
    if (!pullStoresDirection) Fail("the pull-around keeps its view direction somewhere other than the follow modifier does");

    const uint8_t* system = scan::Unique(image, "the actor's movement system", kMovementSystem);
    if (std::strcmp(VtableClass(image, scan::Address(system + 8)), kOnFootClass) != 0)
        Fail("the actor's constructor does not make an UnconstrainedMovementSystem its movement system");
    o.movementSystem = U32(system + 0x20);
    // The update is the one virtual whose code tests both the idle facing and the turn controller.
    const std::uintptr_t vtable = scan::Address(system + 8);
    const uint8_t* update = nullptr;
    for (int slot = 0; slot < kMovementSystemSlots && image.Holds(vtable + 4 * slot, 4); ++slot) {
        const std::uintptr_t fn = scan::Address(reinterpret_cast<const uint8_t*>(vtable + 4 * slot));
        if (!image.Holds(fn, kMovementUpdateBytes)) break;
        const scan::Image code{fn, kMovementUpdateBytes};
        if (!Any(code, kIdleFacing) || !Any(code, kTurning)) continue;
        if (update) Fail("two of UnconstrainedMovementSystem's virtuals test the idle facing and the turn controller");
        update = reinterpret_cast<const uint8_t*>(fn);
    }
    if (!update) Fail("none of UnconstrainedMovementSystem's virtuals tests the idle facing and the turn controller");
    const scan::Image updateCode = Span(image, update, kMovementUpdateBytes, "the on-foot movement update");
    const uint8_t* facing = scan::Unique(updateCode, "the on-foot movement update's idle facing", kIdleFacing);
    if (U32(facing + 3) != o.rows + 0x20) Fail("the on-foot movement update tests the idle facing against a row other than the body's forward");
    o.idleFacing = U32(facing + 0x17);
    o.turning = U32(scan::Unique(updateCode, "the on-foot movement update's turn controller test", kTurning) + 2);
    uint8_t* stores[64];
    const int nStores = scan::All(image, kFacingStore, stores, 64);
    if (nStores > 64) Fail("more than 64 of the game's facing stores were found");
    int agree = 0;
    for (int i = 0; i < nStores; ++i) {
        const uint8_t* s = stores[i];
        if ((s[1] & 0xC0) != 0x80 || (s[0x16] & 0xC7) != (0x80 | (s[1] & 7)) || U32(s + 0x17) != o.idleFacing) continue;
        if (agree && U32(s + 2) != o.moveFlags) Fail("the game's facing stores test two different movement flags");
        o.moveFlags = U32(s + 2);
        ++agree;
    }
    if (agree < 3) Fail("fewer than 3 of the game's facing stores write the idle facing");
    return o;
}

namespace {

// The actor code that walks the actor's look-at node, whose last load is the node (imm32 at +15).
constexpr const char* kNodeOffset = "8B 81 ?? ?? 00 00 8B 91 ?? ?? 00 00 56 8B B1 ?? ?? 00 00 3B C2";
// TB::HeadLookAtNode's update (vtable slot 9, 0xde3ea0), thiscall(node, float dt).
constexpr const char* kNodeUpdate =
    "55 8B EC 83 E4 F0 B8 14 12 00 00 E8 ?? ?? ?? ?? A1 ?? ?? ?? ?? 33 C4 89 84 24 10 12 00 00 53 8B D9";
constexpr int kNodeVtableSlots = 32;
// A constructor's lea of a field (+2), push, vtable store (+6) and call; the
// look-at node's (0xde3937) passes its target to the +inf fill.
constexpr const char* kConstructor = "8D 46 ?? 50 C7 06 ?? ?? ?? ?? E8";
// The fill: every lane 0x7f800000.
constexpr const char* kInfinityFill = "66 0F 6F C8 66 0F 76 C8 66 0F 72 F1 18 66 0F 72 D1 01";
// In the update: the switch over the states but 0 (state +3, the last case
// less one +0xa, the table +0x14); state 0 leaves the update at once.
constexpr const char* kNodeSwitch = "0F B6 83 ?? ?? ?? ?? 48 83 F8 ?? 0F 87 ?? ?? ?? ?? FF 24 85 ?? ?? ?? ??";
constexpr std::size_t kNodeUpdateBytes = 0x800;

std::string StateStore(std::uint32_t state, int value) {
    char b[48];
    std::snprintf(b, sizeof b, "C6 83 %s %02X", Bytes(state).c_str(), static_cast<unsigned>(value));
    return b;
}

}  // namespace

Head FindHead(const scan::Image& image) {
    Head h;
    h.actors = scan::ActorList(image);
    h.nodeAt = Imm(image, "the actor's look-at node", kNodeOffset, 15);
    h.update = scan::Unique(image, "the look-at node's update", kNodeUpdate);

    uint8_t* ctors[32];
    const int n = scan::All(image, kConstructor, ctors, 32);
    if (n > 32) Fail("more than 32 constructors of its shape were found where the look-at node's is looked for");
    uint8_t* ctor = nullptr;
    for (int i = 0; i < n; ++i)
        if (std::strcmp(VtableClass(image, scan::Address(ctors[i] + 6)), kHeadLookAtNodeClass) == 0) {
            if (ctor) Fail("two look-at node constructors were found");
            ctor = ctors[i];
        }
    if (!ctor) Fail("the look-at node's constructor was not found");
    bool named = false;
    for (int slot = 0; slot < kNodeVtableSlots && !named; ++slot)
        named = image.Holds(scan::Address(ctor + 6) + 4 * slot, 4) &&
                reinterpret_cast<uint8_t*>(scan::Address(reinterpret_cast<const uint8_t*>(scan::Address(ctor + 6) + 4 * slot))) == h.update;
    if (!named) Fail("the look-at node's update is not in its virtual table");
    const uint8_t* fill = Call(image, ctor + 0xa, "the look-at node's target fill");
    if (!Any(Span(image, fill, 0x2c, "the target fill"), kInfinityFill))
        Fail("the look-at node's constructor does not start its target at +inf");
    h.target = ctor[2];

    const scan::Image code = Span(image, h.update, kNodeUpdateBytes, "the look-at node's update");
    const uint8_t* sw = scan::Unique(code, "the look-at node's state switch", kNodeSwitch);
    h.state = U32(sw + 3);
    const int cases = sw[0xa] + 1;
    if (cases != 4) Fail("the look-at node's update switches on " + std::to_string(cases) + " states, not 4");
    const std::uintptr_t table = scan::Address(sw + 0x14);
    if (!image.Holds(table, 4 * cases)) Fail("the look-at node's state table is outside LANoire.exe");
    std::uint8_t* entry[4];
    for (int i = 0; i < cases; ++i) {
        entry[i] = reinterpret_cast<uint8_t*>(scan::Address(reinterpret_cast<const uint8_t*>(table + 4 * i)));
        if (!image.Holds(reinterpret_cast<std::uintptr_t>(entry[i]), 0x10)) Fail("a look-at node state's code is outside LANoire.exe");
    }
    if (!Any(code, "80 BB " + Bytes(h.state) + " 00 0F 84")) Fail("the look-at node's update does not leave its state 0 alone");
    // Each case's code runs to the next case's start, or 0x200 bytes for the last.
    const auto body = [&](int i) {
        const uint8_t* end = entry[i] + 0x200;
        for (int j = 0; j < cases; ++j)
            if (entry[j] > entry[i] && entry[j] < end) end = entry[j];
        return Span(image, entry[i], static_cast<std::size_t>(end - entry[i]), "a look-at node state's code");
    };
    // The case that holds a look as it was set starts fld [node+strength]; fstp
    // [node+weight]. The case that is fully on starts by storing a constant
    // strength: movss xmm0,[k]; movss [node+strength],xmm0.
    int held = -1, on = -1;
    for (int i = 0; i < cases; ++i) {
        if (!std::memcmp(entry[i], "\xD9\x83", 2) && entry[i][6] == 0xD9 && entry[i][7] == 0x5B) {
            if (held >= 0) Fail("two look-at node states hold their strength as set");
            held = i;
        } else if (!std::memcmp(entry[i], "\xF3\x0F\x10\x05", 4) && !std::memcmp(entry[i] + 8, "\xF3\x0F\x11\x83", 4)) {
            if (on >= 0) Fail("two look-at node states take a constant strength");
            on = i;
        }
    }
    if (held < 0 || on < 0) Fail("the look-at node's held and fully-on states were not found");
    h.strength = U32(entry[held] + 2);
    if (U32(entry[on] + 0xc) != h.strength) Fail("the look-at node's fully-on state sets a strength other than the held one keeps");
    h.states.off = 0;
    h.states.held = static_cast<std::uint8_t>(held + 1);
    h.states.on = static_cast<std::uint8_t>(on + 1);
    int fadingIn = -1, fadingOut = -1;
    for (int i = 0; i < cases; ++i) {
        if (i == held || i == on) continue;
        const scan::Image b = body(i);
        const bool toOn = Any(b, StateStore(h.state, h.states.on));
        const bool toOff = Any(b, StateStore(h.state, h.states.off));
        if (toOn == toOff) Fail("a look-at node state neither or both fades in and out");
        (toOn ? fadingIn : fadingOut) = i;
    }
    if (fadingIn < 0 || fadingOut < 0) Fail("the look-at node's fading states were not found");
    h.states.fadingIn = static_cast<std::uint8_t>(fadingIn + 1);
    h.states.fadingOut = static_cast<std::uint8_t>(fadingOut + 1);
    return h;
}

namespace {

// It builds a tbCameraClosestCdPointCollector on its stack; the mov of that
// collector's vtable follows the pattern. The hit byte it returns is read off
// the result (ESI) right after the inner cast (+5 of kCastReturn, +2).
constexpr std::string_view kCast =
    "55 8B EC 83 E4 F0 6A FF 68 ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? 81 EC 84 00 00 00 "
    "?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? "
    "F3 0F 10 05 ?? ?? ?? ?? 83 C9 FF 33 C0 ?? ?? ?? ?? ?? ?? ?? ?? 8A 4D 14 "
    "?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? C7 44 24 24";
constexpr char kCameraCollector[] = ".?AVtbCameraClosestCdPointCollector@?A0xd698e0a3@@";
constexpr const char* kCastReturn = "E8 ?? ?? ?? ?? 8A 46 ?? 8B 8C 24";
// The camera's caller (0x72b4fd): push flag (+1), push filter (+6), the
// radius, the result in ESI (lea at +0x11, four pushes down), the result's
// fields set to 0 (+0x19, +0x27, +0x2e, byte +0x3c) and -1 (+0x20, +0x35), the
// call, and the hit byte read back (+0x4b, the pushes gone).
constexpr const char* kCameraCaller =
    "6A ?? 83 C9 FF 6A ?? ?? 33 C0 ?? ?? ?? ?? 8D 74 24 ?? ?? ?? ?? ?? 89 84 ?? ?? ?? ?? ?? 89 8C ?? ?? ?? ?? ?? "
    "89 84 ?? ?? ?? ?? ?? 89 84 ?? ?? ?? ?? ?? 89 8C ?? ?? ?? ?? ?? 88 84 ?? ?? ?? ?? ?? E8 ?? ?? ?? ?? 83 C4 10 80 BC ?? ?? ?? ?? ?? 00";
// A caller that places a sphere on what it hit (0x74e28c): the hit byte (+0xb),
// then the contact (+0x33) plus the normal (+0x18) times the radius.
// The second call there (+0x25) stores xmm0 through its one stack argument and
// pops it (0x401870), so the esp-relative operands after it are as before it.
constexpr const char* kStoreThrough = "55 8B EC 83 E4 F0 8B 45 08 0F 29 00 8B E5 5D C2 04 00";
constexpr const char* kContactCaller =
    "E8 ?? ?? ?? ?? 83 C4 10 80 7C 24 ?? 00 74 ?? F3 0F 10 45 0C 0F 28 4C 24 ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? E8 ?? ?? ?? ?? "
    "0F 28 44 24 ?? 0F 28 4C 24 ??";

}  // namespace

Sweep FindSweep(const scan::Image& image) {
    Sweep s;
    s.cast = scan::Unique(image, "the camera sweep", kCast);
    const std::uintptr_t vtable = scan::Address(s.cast + kCast.size() / 3 + 1);
    if (!image.Holds(vtable, 4)) Fail("the camera sweep builds a collector whose vtable is outside LANoire.exe");
    const char* name = VtableClass(image, vtable);
    if (std::strcmp(name, kCameraCollector) != 0) Fail(std::string("the camera sweep builds a ") + name + ", not the camera's collector");
    const std::uint32_t ownHit = scan::Unique(Span(image, s.cast, 0x100, "the camera sweep"), "the camera sweep's hit byte", kCastReturn)[7];

    uint8_t* caller = scan::Unique(image, "the camera's call of the sweep", kCameraCaller);
    if (scan::RelTarget(caller + 0x40) != s.cast) Fail("the camera's call of the sweep calls something else");
    s.flag = I8(caller + 1);
    s.filter = I8(caller + 6);
    const std::uint32_t result = caller[0x11];
    const auto field = [&](std::size_t at) {
        const std::uint32_t d = U32(caller + at);
        if (d < result) Fail("the camera's call of the sweep sets a field before its result");
        return d - result;
    };
    const std::uint32_t zero[] = {field(0x19), field(0x27), field(0x2e)};
    s.unset[0] = field(0x20);
    s.unset[1] = field(0x35);
    const std::uint32_t zeroByte = field(0x3c);
    s.hit = U32(caller + 0x4b) + 0x10 - result;
    if (s.hit != ownHit) Fail("the camera's call of the sweep reads its hit somewhere other than the sweep returns it from");

    uint8_t* contact = scan::Unique(image, "the sweep's contact point", kContactCaller);
    if (scan::RelTarget(contact) != s.cast) Fail("the caller that reads the sweep's contact calls something else");
    const uint8_t* store = Call(image, contact + 0x25, "the contact caller's store");
    scan::Unique(Span(image, store, 18, "the contact caller's store"), "the contact caller's store", kStoreThrough);
    const std::int32_t base = static_cast<std::int32_t>(contact[0xb]) - static_cast<std::int32_t>(s.hit);
    if (contact[0x33] < base || contact[0x18] < base) Fail("the sweep's contact or normal lies before its result");
    s.contact = contact[0x33] - base;
    const std::uint32_t normal = contact[0x18] - base;

    s.extent = std::max({s.hit + 1, s.contact + 16, normal + 16, s.unset[0] + 4, s.unset[1] + 4, zeroByte + 1});
    for (const std::uint32_t z : zero) s.extent = std::max(s.extent, z + 4);
    if (s.extent > kSweepResultCapacity)
        Fail("the sweep's result reaches " + Hex(s.extent) + " bytes, past the " + Hex(kSweepResultCapacity) + " the backend hands it");
    return s;
}

namespace {

// TorchSystem's aim (0x43e4c0), stdcall(system, float dt, vec4* target), ret
// 0xc. It returns at once without the system's constraint (+0x12), the
// TorchSettings global or the actor's (+0x2b) aim target (+0x2e).
constexpr const char* kAim =
    "55 8B EC 83 E4 F0 81 EC 94 06 00 00 53 8B 5D 08 83 7B ?? 00 56 57 0F 84 ?? ?? ?? ?? 83 3D ?? ?? ?? ?? 00 0F 84 ?? ?? ?? ?? 8B 43 ?? 8B 80 ?? ?? ?? ??";
// TorchSystem's update (the function at 0x43c970) calls the aim with the system in EBX
// (0x43cf49), after its switch over the system's state (+2, the last case
// +5, the table +0xb).
constexpr const char* kAimCall = "56 51 D9 1C 24 53 E8";
// Just before that call it hands the constraint (+2) on (0x43cf39), and just
// after it tests the system's actor (+0xb) against the player (+8) in the actor
// list (+2; 0x43cf54).
constexpr const char* kBeforeAimCall = "8B 43 ?? F3 0F 10 4D 0C E8 ?? ?? ?? ?? D9 45 0C";
constexpr const char* kAfterAimCall = "8B 0D ?? ?? ?? ?? 8B 41 ?? 3B 43 ??";
constexpr const char* kTorchSwitch = "8B 43 ?? 83 F8 ?? 77 ?? FF 24 85 ?? ?? ?? ??";
// The one case that takes the torch out starts by reading the actor's
// animation group (mov eax,[ebx+actor]; mov eax,[eax+current]; 0x43cae1) to
// play the take-out, and stores the one state it moves to, the lit one; the
// lit state's own case puts it away (the next state).
constexpr const char* kTakeOut = "8B 43 %02X 8B 80 %s";

std::string TorchStateStore(std::uint32_t state, int value) {
    char b[32];
    std::snprintf(b, sizeof b, "C7 43 %02X %02X 00 00 00", static_cast<unsigned>(state), static_cast<unsigned>(value));
    return b;
}

}  // namespace

Torch FindTorch(const scan::Image& image) {
    Torch t;
    t.actors = scan::ActorList(image);
    t.rows = scan::ActorRows(image);
    t.aim = scan::Unique(image, "the torch's aim", kAim);
    t.constraint = t.aim[0x12];
    t.actor = t.aim[0x2b];
    if (t.constraint & 0x80 || t.actor & 0x80) Fail("the torch's aim reads its system before the system");
    t.actorAimed = U32(t.aim + 0x2e);
    uint8_t* calls[8];
    const int n = scan::All(image, kAimCall, calls, 8);
    if (n > 8) Fail("more than 8 calls of the torch aim's shape were found");
    uint8_t* call = nullptr;
    for (int i = 0; i < n; ++i)
        if (scan::RelTarget(calls[i] + 6) == t.aim) {
            if (call) Fail("the torch's aim has two callers");
            call = calls[i];
        }
    if (!call) Fail("the torch's update was not found from its call of the aim");
    const uint8_t* before = scan::Unique(Span(image, call - 0x10, 0x10, "the torch's aim call"), "the torch's aim call's constraint", kBeforeAimCall);
    if (before[2] != t.constraint) Fail("the torch's update hands on a constraint other than the aim tests");
    const uint8_t* after = scan::Unique(Span(image, call + 0xb, 12, "the torch's aim call"), "the torch's player test", kAfterAimCall);
    if (reinterpret_cast<uint8_t**>(U32(after + 2)) != t.actors.list || after[8] != t.actors.player || after[0xb] != t.actor)
        Fail("the torch's update tests another actor against the player than the aim reads");
    const uint8_t* sw = scan::Unique(Span(image, call - 0x600, 0x600, "the torch's update"), "the torch's state switch", kTorchSwitch);
    t.state = sw[2];
    const int cases = sw[5] + 1;
    const std::uintptr_t table = scan::Address(sw + 0xb);
    if (!image.Holds(table, 4 * cases)) Fail("the torch's state table is outside LANoire.exe");
    uint8_t* entry[16];
    if (cases > 16) Fail("the torch's update switches on more than 16 states");
    for (int i = 0; i < cases; ++i) entry[i] = reinterpret_cast<uint8_t*>(scan::Address(reinterpret_cast<const uint8_t*>(table + 4 * i)));
    const auto body = [&](int i) {
        const uint8_t* end = entry[i] + 0x200;
        for (int j = 0; j < cases; ++j)
            if (entry[j] > entry[i] && entry[j] < end) end = entry[j];
        return Span(image, entry[i], static_cast<std::size_t>(end - entry[i]), "a torch state's code");
    };
    char takeOut[40];
    std::snprintf(takeOut, sizeof takeOut, kTakeOut, static_cast<unsigned>(t.actor), Bytes(Imm(image, "the current animation group", kCurrentGroup, 8)).c_str());
    int taking = -1;
    for (int i = 0; i < cases; ++i) {
        const scan::Image b = body(i);
        uint8_t* first;
        if (scan::All(Span(image, entry[i], 9, "a torch state's code"), takeOut, &first, 1) == 1) {
            if (taking >= 0) Fail("two of the torch's states start the take-out");
            taking = i;
        }
    }
    if (taking < 0) Fail("none of the torch's states starts the take-out");
    const scan::Image takingOut = body(taking);
    int lit = -1;
    for (int v = 0; v < cases; ++v)
        if (Any(takingOut, TorchStateStore(t.state, v))) {
            if (lit >= 0) Fail("the torch's taking-out state moves to two states");
            lit = v;
        }
    if (lit < 0 || lit + 1 >= cases) Fail("the torch's taking-out state does not move to a lit state");
    if (!Any(body(lit), TorchStateStore(t.state, lit + 1))) Fail("the torch's lit state does not put the torch away");
    t.lit = lit;
    return t;
}

namespace {

// The frame delta: EDX = app, returns ticks / rate * the app's two time
// scales, or 0 while paused.
constexpr std::string_view kDelta =
    "51 8B 42 18 3B 42 1C 74 ?? D9 EE 59 C3 80 7A 14 01 ?? ?? 80 7A 15 00 ?? ?? 80 7A 16 00 ?? ?? 52 E8";
constexpr std::size_t kDeltaTickCall = 32;
// The tick length the delta calls (0xdc23d0): reads the device global and its
// rate (+0x1b), then the app's ticks (+0x3d, loaded again by the fild at +0x40).
constexpr std::string_view kTick =
    "51 A1 ?? ?? ?? ?? F3 0F 10 05 ?? ?? ?? ?? F3 0F 11 04 24 85 C0 74 ?? "
    "F3 0F 10 80 ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? F2 0F 5E C8 ?? ?? ?? ?? ?? ?? ?? ?? ?? 8B 44 24 08 8B 48 ?? DB 40 ??";
// Every reader of the rate that falls back to the stock rate without a
// device (the tick's at 0xdc23d1, another at 0xc0dbb2): mov eax,[device]; movss xmm0,[stock]; ...;
// movss xmm0,[eax+rate].
constexpr const char* kRateRead = "A1 %s F3 0F 10 05 ?? ?? ?? ?? F3 0F 11 04 24 85 C0 74 ?? F3 0F 10 80 ?? ?? ?? ??";
// The main loop's call of the delta, once per loop, with the app in EDX; the
// result is kept on the stack and stored into the app at +0xC0.
constexpr std::string_view kLoopCall = "8B D6 E8 ?? ?? ?? ?? D9 5C 24 10 D9 44 24 10 8B 0D ?? ?? ?? ?? D9 96 C0 00 00 00";
// The pacing gate's last test: cmp [edi+15],bl; jz run.
constexpr std::string_view kGate = "38 5F 15 74 B2 57 DD 5C 24 14 E8";

}  // namespace

Clock FindClock(const scan::Image& image) {
    Clock c;
    c.delta = scan::Unique(image, "the frame delta", kDelta);
    c.tick = scan::Unique(image, "the tick length", kTick);
    c.loopCall = scan::Unique(image, "the main loop's delta call", kLoopCall);
    c.gate = scan::Unique(image, "the pacing gate", kGate);
    if (scan::RelTarget(c.delta + kDeltaTickCall) != c.tick) Fail("the frame delta does not call the tick length");
    if (scan::RelTarget(c.loopCall + 2) != c.delta) Fail("the main loop's call does not reach the frame delta");
    c.deviceGlobal = scan::Address(c.tick + 2);
    if (!image.Holds(c.deviceGlobal, 4)) Fail("the graphics device global is outside LANoire.exe");
    c.deviceRate = U32(c.tick + 0x1b);
    char rateRead[96];
    std::snprintf(rateRead, sizeof rateRead, kRateRead, Bytes(c.deviceGlobal).c_str());
    uint8_t* reads[8];
    const int nReads = scan::All(image, rateRead, reads, 8);
    if (nReads > 8) Fail("more than 8 reads of the device's rate were found");
    for (int i = 0; i < nReads; ++i)
        if (U32(reads[i] + 0x1a) != c.deviceRate) Fail("two reads of the device's rate read it from different places");
    if (nReads < 2) Fail("the device's rate has no reader besides the tick length");
    c.appTicks = c.tick[0x3d];
    if (c.tick[0x40] != c.appTicks) Fail("the tick length reads the app's ticks from two places");
    return c;
}

namespace {

// The aiming reticle's draw (0xc1d090): the UI global (+0xb, loaded again at
// +0x4d), the UI's get-size virtual (+0x13), called on a struct it fills with
// the width and height; then the reticle's sway scale (+0x37), y (+0x3f) and
// x (+0x47), which it scales into the half height and half width.
constexpr const char* kReticleDraw =
    "55 8B EC 83 E4 F0 83 EC 78 8B 0D ?? ?? ?? ?? 8B 01 8B 80 ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? "
    "?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? FF D0 ?? ?? ?? ?? "
    "F3 0F 10 86 ?? ?? ?? ?? F3 0F 10 96 ?? ?? ?? ?? F3 0F 10 8E ?? ?? ?? ?? 8B 0D ?? ?? ?? ??";

// The resolution's getter (0x92ec90): the settings list (+2), "Resolution"
// (+7), the find (+0xb), the type cast to (+0x13), then the command line's
// value when its flag (+0x29) is set, else the setting's own (+0x34).
constexpr const char* kResolutionGetter =
    "81 C1 ?? ?? ?? ?? 68 ?? ?? ?? ?? E8 ?? ?? ?? ?? 6A 00 68 ?? ?? ?? ?? 68 ?? ?? ?? ?? 6A 00 50 E8 ?? ?? ?? ?? 83 C4 14 "
    "80 78 ?? 00 74 05 83 C0 ?? EB 03 83 C0 ?? 8B 4C 24 0C";
// A text setting's add of an option (0x9306a0): its options' begin (+0x30) and end (+0x33).
constexpr const char* kAddOption =
    "6A FF 68 ?? ?? ?? ?? 64 A1 00 00 00 00 50 83 EC 18 55 56 57 A1 ?? ?? ?? ?? 33 C4 50 8D 44 24 28 64 A3 00 00 00 00 "
    "8B 6C 24 3C 8B 44 24 38 8B 78 ?? 8B 70 ?? 3B FE 74 53";
// The list's builder sorting it (0x92e5cf): the options' end (+2) and begin (+5), and the sort (+8).
constexpr const char* kSortOptions = "8B 43 ?? 8B 4B ?? 50 51 E8 ?? ?? ?? ?? 83 C4 08 80 7C 24 ?? 01 75 26";
// The options page's apply (0xbe31b0): the settings (+1, +0x11, +0x1b), the commit (+0x15), then the save.
constexpr const char* kApplySettings =
    "A1 ?? ?? ?? ?? 57 E8 ?? ?? ?? ?? 84 C0 75 16 8B 3D ?? ?? ?? ?? E8 ?? ?? ?? ?? A1 ?? ?? ?? ?? 50 E8 ?? ?? ?? ?? 5F C3";
// The options page setting what a row was changed to (0xbe0ec7): the virtual that takes it (+6).
constexpr const char* kSetPending = "8B 46 08 50 8B 42 ?? FF D0 88 5E 50 EB 0E 8B 52 ?? 8D 46 08 50 FF D2";
// The display modes read from DXGI (0xd887a8): the array (+1), and the count tested after (+0x15).
constexpr const char* kReadModes = "A3 ?? ?? ?? ?? 8B 42 20 51 FF D0 C7 03 20 03 00 00 33 DB 39 1D ?? ?? ?? ??";

}  // namespace

Reticle FindReticle(const scan::Image& image) {
    Reticle r;
    r.draw = scan::Unique(image, "the reticle draw", kReticleDraw);
    const std::uintptr_t ui = U32(r.draw + 0xb);
    if (!image.Holds(ui, 4)) Fail("the reticle's UI global is outside LANoire.exe");
    if (U32(r.draw + 0x4d) != ui) Fail("the reticle draw reloads another UI global than it sized");
    r.ui = reinterpret_cast<void**>(ui);
    r.getSize = U32(r.draw + 0x13);
    if (r.getSize % 4 || r.getSize > 0x1000) Fail("the UI's get-size is not a virtual slot");
    r.swayScale = U32(r.draw + 0x37);
    r.swayY = U32(r.draw + 0x3f);
    r.swayX = U32(r.draw + 0x47);
    if (r.swayY != r.swayX + 4) Fail("the reticle's sway is not an x and a y side by side");
    if (r.swayScale == r.swayX || r.swayScale == r.swayY) Fail("the reticle's sway scale shares a field with its sway");
    return r;
}

Resolution FindResolution(const scan::Image& image) {
    Resolution r;
    const auto held = [&](std::uintptr_t p, std::size_t n, const char* what) {
        if (!image.Holds(p, n)) Fail(std::string(what) + " is outside LANoire.exe");
        return p;
    };
    const auto code = [&](std::uint8_t* call, const char* what) {
        std::uint8_t* to = scan::RelTarget(call);
        held(reinterpret_cast<std::uintptr_t>(to), 16, what);
        return to;
    };

    // The getter of the resolution: the setting found by name, cast, and its
    // command line value taken over its own.
    std::uint8_t* getter = scan::Unique(image, "the resolution's getter", kResolutionGetter);
    r.registry = U32(getter + 2);
    r.name = reinterpret_cast<const char*>(held(U32(getter + 7), sizeof "Resolution", "the resolution setting's name"));
    if (std::memcmp(r.name, "Resolution", sizeof "Resolution") != 0) Fail("the resolution's getter asks for another setting");
    r.find = code(getter + 11, "the settings' find");
    const std::uintptr_t type = held(U32(getter + 19), 8 + sizeof kTextSettingClass, "the resolution setting's type");
    if (std::memcmp(reinterpret_cast<const char*>(type + 8), kTextSettingClass, sizeof kTextSettingClass) != 0)
        Fail("the resolution's getter casts to another type of setting");
    r.overridden = getter[41];
    r.value = getter[52];

    std::uint8_t* add = scan::Unique(image, "the setting's add of an option", kAddOption);
    r.add = add;
    r.options = add[48];
    r.optionsEnd = add[51];
    if (r.optionsEnd != r.options + 4) Fail("the setting's options are not a begin and an end side by side");

    std::uint8_t* sort = scan::Unique(image, "the sort of the resolutions", kSortOptions);
    if (sort[2] != r.optionsEnd || sort[5] != r.options) Fail("the sort of the resolutions takes other fields than the add fills");
    r.sort = code(sort + 8, "the sort of the resolutions");

    // The options page: nothing to apply, or apply and save.
    std::uint8_t* apply = scan::Unique(image, "the options page's apply", kApplySettings);
    r.settings = held(U32(apply + 1), 4, "the settings global");
    if (U32(apply + 17) != r.settings || U32(apply + 27) != r.settings) Fail("the options page applies other settings than it checks");
    r.commit = code(apply + 21, "the settings' commit");
    r.setPending = scan::Unique(image, "the options page's set of a value", kSetPending)[6];
    if (r.setPending % 4) Fail("the options page's set of a value is not a virtual slot");

    std::uint8_t* modes = scan::Unique(image, "the read of the display modes", kReadModes);
    r.modes = held(U32(modes + 1), 4, "the display modes global");
    r.modeCount = held(U32(modes + 21), 4, "the display modes' count");
    return r;
}

}  // namespace uht::bondi::layout
