// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <Windows.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

#include "check.h"
#include "discover.h"
#include "session.h"
#include "sw_math.h"

namespace sw = uht::stormworks;
namespace found = uht::stormworks::found;
using uht::test::Near;

namespace {

// A camera in the game's world: right x up = forward (sw_math.h), world +Y up.
sw::Basis Camera(const double right[3], const double up[3], const double forward[3], const double eye[3]) {
    sw::Basis b;
    for (int i = 0; i < 3; ++i) b.right[i] = right[i], b.up[i] = up[i], b.forward[i] = forward[i], b.eye[i] = eye[i];
    return b;
}

double Dot(const double* a, const double* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

// An OpenGL perspective with an infinite far plane like the game's
// (P[10] = -1, P[14] = -2 * near, stormworks-headtracking's notes).
void Perspective(double verticalDeg, double aspect, double* p) {
    for (int i = 0; i < 16; ++i) p[i] = 0.0;
    p[5] = 1.0 / std::tan(verticalDeg * sw::kDeg / 2.0);
    p[0] = p[5] / aspect;
    p[10] = -1.0;
    p[11] = -1.0;
    p[14] = -0.05;
}

// Looking along world +X from 1200 m out, a little pitched down.
sw::Basis TiltedCamera() {
    const double pitch = -20.0 * sw::kDeg;
    const double forward[3] = {std::cos(pitch), std::sin(pitch), 0.0};
    const double up[3] = {-std::sin(pitch), std::cos(pitch), 0.0};
    // right = up x forward, so that right x up = forward.
    const double right[3] = {up[1] * forward[2] - up[2] * forward[1], up[2] * forward[0] - up[0] * forward[2], up[0] * forward[1] - up[1] * forward[0]};
    const double eye[3] = {1200.0, 35.0, -840.0};
    return Camera(right, up, forward, eye);
}

void AViewProjectionSplitsBackIntoItsParts() {
    const sw::Basis b = TiltedCamera();
    double v[16], p[16], m[16];
    sw::ViewOfBasis(b, v);
    Perspective(70.0, 16.0 / 9.0, p);
    p[8] = 0.0004;  // jitter
    sw::mat4::Mul(m, p, v);
    sw::PerspectiveSplit s;
    CHECK(sw::SplitViewProj(m, s));
    for (int i = 0; i < 16; ++i) CHECK(Near(s.P[i], p[i], 1e-9) && Near(s.V[i], v[i], 1e-9));
    CHECK(Near(s.aspect, 16.0 / 9.0, 1e-9));
    CHECK(sw::IsRigid(v));
    double eye[3];
    sw::EyeOf(v, eye);
    for (int i = 0; i < 3; ++i) CHECK(Near(eye[i], b.eye[i], 1e-9));
    // The world is mirrored against GL eye space: the view's rotation has determinant -1.
    const double det = v[0] * (v[5] * v[10] - v[9] * v[6]) - v[4] * (v[1] * v[10] - v[9] * v[2]) + v[8] * (v[1] * v[6] - v[5] * v[2]);
    CHECK(Near(det, -1.0, 1e-9));
    // An orthographic shadow cascade is no perspective.
    double ortho[16];
    sw::mat4::Identity(ortho);
    ortho[0] = 0.01;
    ortho[5] = 0.01;
    ortho[10] = -0.001;
    CHECK(!sw::SplitViewProj(ortho, s));
}

void TheWorldMapsOntoTheSharedFrameWithoutAMirror() {
    // The world's identity axes look down shared +X.
    const double r[3] = {1, 0, 0}, u[3] = {0, 1, 0}, f[3] = {0, 0, 1}, e[3] = {1, 2, 3};
    uht::Vec3 eye;
    uht::Rot view;
    sw::ToShared(Camera(r, u, f, e), eye, view);
    CHECK(Near(view.pitch, 0) && Near(view.yaw, 0) && Near(view.roll, 0));
    CHECK(Near(eye.x, 300) && Near(eye.y, 100) && Near(eye.z, 200));
    // Looking down world +X, whose right is then world -Z, is a turn to the right.
    const double r2[3] = {0, 0, -1}, f2[3] = {1, 0, 0};
    sw::ToShared(Camera(r2, u, f2, e), eye, view);
    CHECK(Near(view.yaw, 90) && Near(view.pitch, 0) && Near(view.roll, 0));
    sw::ToShared(TiltedCamera(), eye, view);
    CHECK(Near(view.pitch, -20, 1e-9) && Near(view.yaw, 90, 1e-9) && Near(view.roll, 0, 1e-9));
}

// The clean camera as the backend sees it: split out of a float upload of
// P * V, so its rotation is orthonormal only to float precision.
sw::PerspectiveSplit FromUpload(const sw::Basis& b, double* p) {
    double v[16], m[16];
    sw::ViewOfBasis(b, v);
    Perspective(70.0, 16.0 / 9.0, p);
    sw::mat4::Mul(m, p, v);
    for (double& x : m) x = static_cast<float>(x);
    sw::PerspectiveSplit s;
    CHECK(sw::SplitViewProj(m, s));
    return s;
}

// The drawn view, H * the clean one, for a pose of `turn` and `lean` on top
// of the clean camera's own rotator and eye.
void Pose(const sw::PerspectiveSplit& s, const uht::Rot& turn, const uht::Vec3& lean, double* h, double* drawn) {
    uht::Vec3 eye;
    uht::Rot view;
    sw::ToShared(sw::BasisOfView(s.V), eye, view);
    const uht::Rot to{view.pitch + turn.pitch, view.yaw + turn.yaw, view.roll + turn.roll};
    const uht::Vec3 at{eye.x + lean.x, eye.y + lean.y, eye.z + lean.z};
    sw::EyeDelta(view, eye, to, at, h);
    sw::mat4::Mul(drawn, h, s.V);
}

void NoPoseLeavesAFloatUploadToTheBit() {
    // 4 km out, where a float's step is about 0.5 mm.
    sw::Basis b = TiltedCamera();
    b.eye[0] = 4100.0;
    b.eye[2] = -3700.0;
    double p[16], h[16], drawn[16];
    const sw::PerspectiveSplit s = FromUpload(b, p);
    Pose(s, {0, 0, 0}, {0, 0, 0}, h, drawn);
    double id[16];
    sw::mat4::Identity(id);
    for (int i = 0; i < 16; ++i) CHECK(Near(h[i], id[i], 1e-14));
    // The forward upload the game made comes back the same in float.
    double m[16], c[16], out[16];
    sw::mat4::Mul(m, s.P, s.V);
    for (double& x : m) x = static_cast<float>(x);
    sw::Correction(s.P, h, s.P, c);
    sw::mat4::Mul(out, c, m);
    for (int i = 0; i < 16; ++i) CHECK(static_cast<float>(out[i]) == static_cast<float>(m[i]));
}

void TheHeadsTurnAndLeanGoTheWayTheSharedFrameSays() {
    double p[16], h[16], drawn[16];
    const sw::PerspectiveSplit s = FromUpload(TiltedCamera(), p);
    const sw::Basis clean = sw::BasisOfView(s.V);
    // Yaw positive to the right: the view swings towards the clean right.
    Pose(s, {0, 10, 0}, {0, 0, 0}, h, drawn);
    sw::Basis b = sw::BasisOfView(drawn);
    CHECK(Dot(b.forward, clean.right) > 0.15);
    // Pitch positive up.
    Pose(s, {10, 0, 0}, {0, 0, 0}, h, drawn);
    b = sw::BasisOfView(drawn);
    CHECK(Dot(b.forward, clean.up) > 0.15);
    // Roll positive to the right: the top of the view tips towards the right.
    Pose(s, {0, 0, 10}, {0, 0, 0}, h, drawn);
    b = sw::BasisOfView(drawn);
    CHECK(Dot(b.up, clean.right) > 0.15);
    // The eye moves in the shared frame, whose Y is world X and Z world Y:
    // 10 cm on each is 0.1 m on the world axis.
    Pose(s, {0, 0, 0}, {0, 10, 0}, h, drawn);
    double eye[3];
    sw::EyeOf(drawn, eye);
    CHECK(Near(eye[0] - clean.eye[0], 0.1, 1e-5) && Near(eye[1] - clean.eye[1], 0, 1e-5) && Near(eye[2] - clean.eye[2], 0, 1e-5));
    Pose(s, {0, 0, 0}, {0, 0, 10}, h, drawn);
    sw::EyeOf(drawn, eye);
    CHECK(Near(eye[0] - clean.eye[0], 0, 1e-5) && Near(eye[1] - clean.eye[1], 0.1, 1e-5) && Near(eye[2] - clean.eye[2], 0, 1e-5));
    // The eye and forward Drawn gives for the posed rotator are the drawn view's.
    uht::Vec3 cleanEye;
    uht::Rot view;
    sw::ToShared(clean, cleanEye, view);
    double de[3], df[3];
    sw::Drawn({cleanEye.x, cleanEye.y + 10, cleanEye.z}, {view.pitch, view.yaw + 10, view.roll}, de, df);
    Pose(s, {0, 10, 0}, {0, 10, 0}, h, drawn);
    sw::EyeOf(drawn, eye);
    b = sw::BasisOfView(drawn);
    for (int i = 0; i < 3; ++i) CHECK(Near(de[i], eye[i], 1e-4) && Near(df[i], b.forward[i], 1e-6));
    // Turned right, the clean aim shows left of the centre.
    Pose(s, {0, 10, 0}, {0, 0, 0}, h, drawn);
    double x = 0, y = 0;
    CHECK(sw::ProjectCleanForward(p, h, x, y));
    // A rotator's yaw turns about world up, so on this pitched camera the
    // clean aim also shows a little off the horizontal centre line.
    CHECK(x < -0.1);
    // Turned right round, it is behind the view.
    Pose(s, {0, 120, 0}, {0, 0, 0}, h, drawn);
    CHECK(!sw::ProjectCleanForward(p, h, x, y));
}

// A general matrix, neither rigid nor a projection, times its inverse is the
// identity, either way round and with the inverse written over its input.
void AMatrixTimesItsInverseIsTheIdentity() {
    const double m[16] = {2, 0.5, -1, 0.25, 3, 4, 0.5, -2, -1, 1.5, 5, 0.75, 7, -3, 2, 1};
    double inv[16], product[16], id[16];
    sw::mat4::Identity(id);
    CHECK(sw::mat4::Invert(inv, m));
    sw::mat4::Mul(product, m, inv);
    for (int i = 0; i < 16; ++i) CHECK(Near(product[i], id[i], 1e-12));
    sw::mat4::Mul(product, inv, m);
    for (int i = 0; i < 16; ++i) CHECK(Near(product[i], id[i], 1e-12));
    double same[16];
    sw::mat4::Copy(same, m);
    CHECK(sw::mat4::Invert(same, same));
    for (int i = 0; i < 16; ++i) CHECK(same[i] == inv[i]);
    // Zero on the first diagonal entry needs a row swap.
    const double swap[16] = {0, 1, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0, 3, 4, 5, 1};
    CHECK(sw::mat4::Invert(inv, swap));
    sw::mat4::Mul(product, swap, inv);
    for (int i = 0; i < 16; ++i) CHECK(Near(product[i], id[i], 1e-12));
    // Two equal rows: singular.
    const double singular[16] = {1, 2, 3, 4, 1, 2, 3, 4, 0, 1, 0, 0, 0, 0, 0, 1};
    CHECK(!sw::mat4::Invert(inv, singular));
}

void TheInverseUploadUndoesTheForwardOne() {
    double p[16], h[16], drawn[16], hInverse[16], drawnP[16];
    const sw::PerspectiveSplit s = FromUpload(TiltedCamera(), p);
    Pose(s, {-7, 15, 3}, {2, -4, 6}, h, drawn);
    CHECK(sw::mat4::Invert(hInverse, h));
    sw::Refov(s.P, 70.0, 95.0, drawnP);
    double m[16], mInverse[16], c[16], cInverse[16], forward[16], inverse[16], product[16];
    sw::mat4::Mul(m, s.P, s.V);
    CHECK(sw::mat4::Invert(mInverse, m));
    sw::Correction(drawnP, h, s.P, c);
    sw::mat4::Mul(forward, c, m);
    sw::Correction(s.P, hInverse, drawnP, cInverse);
    sw::mat4::Mul(inverse, mInverse, cInverse);
    sw::mat4::Mul(product, forward, inverse);
    double id[16];
    sw::mat4::Identity(id);
    for (int i = 0; i < 16; ++i) CHECK(Near(product[i], id[i], 1e-9));
    // And the forward one is drawnP * H * V.
    double hv[16], want[16];
    sw::mat4::Mul(hv, h, s.V);
    sw::mat4::Mul(want, drawnP, hv);
    for (int i = 0; i < 16; ++i) CHECK(Near(forward[i], want[i], 1e-9));
}

void TheCullCameraIsTheDrawnView() {
    double p[16], h[16], drawn[16];
    const sw::PerspectiveSplit s = FromUpload(TiltedCamera(), p);
    const sw::Basis clean = sw::BasisOfView(s.V);
    Pose(s, {5, -20, 0}, {0, 8, 0}, h, drawn);
    float right[3], up[3], forward[3];
    double eye[3];
    for (int i = 0; i < 3; ++i) {
        right[i] = static_cast<float>(clean.right[i]);
        up[i] = static_cast<float>(clean.up[i]);
        forward[i] = static_cast<float>(clean.forward[i]);
        eye[i] = clean.eye[i];
    }
    sw::TurnCameraFields(h, right, up, forward, eye);
    // Against the drawn rotator's own forward and eye, not H * V again.
    uht::Vec3 cleanEye;
    uht::Rot view;
    sw::ToShared(clean, cleanEye, view);
    double de[3], df[3];
    sw::Drawn({cleanEye.x, cleanEye.y + 8, cleanEye.z}, {view.pitch + 5, view.yaw - 20, view.roll}, de, df);
    for (int i = 0; i < 3; ++i) CHECK(Near(forward[i], df[i], 1e-5) && Near(eye[i], de[i], 1e-3));
    // The axes stay a right-handed set the game's way: right x up = forward.
    const double cross[3] = {right[1] * up[2] - right[2] * up[1], right[2] * up[0] - right[0] * up[2], right[0] * up[1] - right[1] * up[0]};
    for (int i = 0; i < 3; ++i) CHECK(Near(cross[i], forward[i], 1e-5));
}

void TheCorrectionIsTheIdentityWithNothingToChange() {
    double p[16], id[16], c[16];
    Perspective(70.0, 16.0 / 9.0, p);
    sw::mat4::Identity(id);
    sw::Correction(p, id, p, c);
    for (int i = 0; i < 16; ++i) CHECK(Near(c[i], id[i], 1e-12));
}

void ADrawnFovKeepsTheAspectAndTheDepth() {
    double p[16], q[16];
    Perspective(70.0, 16.0 / 9.0, p);
    p[9] = 0.0003;
    sw::Refov(p, 70.0, 90.0, q);
    CHECK(Near(sw::VerticalFovDeg(q[5]), 90.0, 1e-9));
    CHECK(Near(q[5] / q[0], p[5] / p[0], 1e-12));
    for (int i : {8, 9, 10, 11, 14}) CHECK(q[i] == p[i]);
    // A zoom keeps its ratio to the setting: half the tangent stays half.
    Perspective(2.0 * std::atan(0.5 * std::tan(35.0 * sw::kDeg)) / sw::kDeg, 16.0 / 9.0, p);
    sw::Refov(p, 70.0, 90.0, q);
    CHECK(Near(1.0 / q[5], 0.5 * std::tan(45.0 * sw::kDeg), 1e-12));
}

void TheUnzoomedFovIsASteadyWholeDegreeInTheSettingsRange() {
    sw::UnzoomedFov u;
    const double p70 = 1.0 / std::tan(35.0 * sw::kDeg);
    CHECK(!u.Observe(p70) && !u.Observe(p70));
    CHECK(u.Observe(p70) && u.Known() && Near(u.Degrees(), 70.0));
    // The Zoom action's 0.4 rad never becomes the reference.
    const double zoom = 1.0 / std::tan(0.2);
    for (int i = 0; i < 5; ++i) CHECK(!u.Observe(zoom));
    CHECK(Near(u.Degrees(), 70.0));
    // Nor the menu's 1 rad, which the menu test knows.
    CHECK(sw::IsMenuFov(180.0 / uht::kPi) && !sw::IsMenuFov(60.0) && !sw::IsMenuFov(22.918));
    const double menu = 1.0 / std::tan(0.5);
    for (int i = 0; i < 5; ++i) CHECK(!u.Observe(menu));
}

void TheHudAndItsCrosshairAreKnown() {
    double m[16], sx = 0, sy = 0;
    sw::mat4::Identity(m);
    m[0] = 9.0 / 16.0;
    CHECK(sw::HudProjectionScale(m, sx, sy) && Near(sx, 9.0 / 16.0) && Near(sy, 1.0));
    m[12] = 0.1;
    CHECK(!sw::HudProjectionScale(m, sx, sy) && sx == 0 && sy == 0);
    // The crosshair the game draws: scale 0.03, translated by -0.015 (stormworks-headtracking's notes "Reticle").
    float q[16] = {0.03f, 0, 0, 0, 0, 0.03f, 0, 0, 0, 0, 1, 0, -0.015f, -0.015f, 0, 1};
    CHECK(sw::IsCentredReticleQuad(q));
    q[12] = 0.2f;
    CHECK(!sw::IsCentredReticleQuad(q));
}

void APixelMapIsKnownFromAnotherMatrix() {
    double x[16];
    sw::mat4::Identity(x);
    x[0] = 960;
    x[5] = 540;
    x[12] = 960;
    x[13] = 540;
    CHECK(sw::IsViewportMap(x));
    x[4] = 3;
    CHECK(!sw::IsViewportMap(x));
}

// A PE image in memory with one code section at 0x1000 holding `code`.
std::vector<std::uint8_t> Image(const std::vector<std::uint8_t>& code) {
    std::vector<std::uint8_t> img(0x1000 + 0x1000, 0xCC);
    std::memset(img.data(), 0, 0x400);
    auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(img.data());
    dos->e_magic = IMAGE_DOS_SIGNATURE;
    dos->e_lfanew = 0x40;
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(img.data() + 0x40);
    nt->Signature = IMAGE_NT_SIGNATURE;
    nt->FileHeader.Machine = IMAGE_FILE_MACHINE_AMD64;
    nt->FileHeader.NumberOfSections = 1;
    nt->FileHeader.SizeOfOptionalHeader = sizeof(IMAGE_OPTIONAL_HEADER64);
    nt->OptionalHeader.SizeOfImage = static_cast<DWORD>(img.size());
    IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt);
    std::memcpy(s->Name, ".text", 5);
    s->VirtualAddress = 0x1000;
    s->Misc.VirtualSize = 0x1000;
    s->Characteristics = IMAGE_SCN_MEM_EXECUTE | IMAGE_SCN_CNT_CODE | IMAGE_SCN_MEM_READ;
    std::memcpy(img.data() + 0x1000, code.data(), code.size());
    return img;
}

void Put(std::vector<std::uint8_t>& out, std::initializer_list<int> bytes) {
    for (int b : bytes) out.push_back(static_cast<std::uint8_t>(b));
}

void Put32(std::vector<std::uint8_t>& out, std::uint32_t v) {
    for (int i = 0; i < 4; ++i) out.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
}

void Nops(std::vector<std::uint8_t>& out, int n) { out.insert(out.end(), n, 0x90); }

// The builder's shape as the discovery reads it, with the fields given. The
// frame sizes, the constant's displacement and the stack slot are the test's
// own: the finder leaves them open.
std::vector<std::uint8_t> Builder(const found::CameraFields& f, bool withUp = true, bool twice = false) {
    std::vector<std::uint8_t> c;
    Nops(c, 16);
    for (int copy = 0; copy < (twice ? 2 : 1); ++copy) {
        Put(c, {0x48, 0x8B, 0xC4});              // mov rax, rsp
        Put(c, {0x55});                          // push rbp
        Put(c, {0x53});                          // push rbx
        Put(c, {0x57});                          // push rdi
        Put(c, {0x48, 0x8D, 0x68, 0xA0});        // lea rbp, [rax - 0x60]
        Put(c, {0x48, 0x81, 0xEC});              // sub rsp, 0x1F0
        Put32(c, 0x1F0);
        Put(c, {0xF3, 0x0F, 0x10, 0x82});        // movss xmm0, [rdx + fov]
        Put32(c, f.fov);
        Put(c, {0x48, 0x8B, 0xDA});              // mov rbx, rdx
        Put(c, {0xF3, 0x0F, 0x59, 0x05});        // mulss xmm0, [rip + 0x123450]
        Put32(c, 0x123450);
        Nops(c, 8);
    }
    Put(c, {0xF3, 0x0F, 0x10, 0x8B});            // movss xmm1, [rbx + near]
    Put32(c, f.nearClip);
    Put(c, {0x48, 0x8D, 0x4C, 0x24, 0x40});      // lea rcx, [rsp + 0x40]
    Put(c, {0xF3, 0x44, 0x0F, 0x10, 0xA3});      // movss xmm12, [rbx + forward]
    Put32(c, f.forward);
    Nops(c, 8);
    Put(c, {0xF2, 0x44, 0x0F, 0x10, 0x5B, static_cast<int>(f.position)});  // movsd xmm11, [rbx + position]
    Put(c, {0xF3, 0x44, 0x0F, 0x10, 0x83});      // movss xmm8, [rbx + far]
    Put32(c, f.farClip);
    Nops(c, 8);
    Put(c, {0xF3, 0x0F, 0x10, 0x83});            // movss xmm0, [rbx + right]
    Put32(c, f.right);
    Put(c, {0xF3, 0x0F, 0x10, 0x8B});            // movss xmm1, [rbx + right + 4]
    Put32(c, f.right + 4);
    Put(c, {0x0F, 0x57, 0xC6});                  // xorps xmm0, xmm6
    Nops(c, 8);
    if (withUp) {
        Put(c, {0xF3, 0x0F, 0x10, 0x8B});        // movss xmm1, [rbx + up]
        Put32(c, f.up);
        Put(c, {0x0F, 0x5A, 0xC9});              // cvtps2pd xmm1, xmm1
        Put(c, {0x0F, 0x5A, 0xC0});              // cvtps2pd xmm0, xmm0
    }
    Put(c, {0xC3});                              // ret
    return c;
}

// Camera fields of the test's own for the synthetic builder.
found::CameraFields Made() {
    found::CameraFields f;
    f.position = 0x30;
    f.forward = 0x100;
    f.up = 0x110;
    f.right = 0x120;
    f.nearClip = 0x140;
    f.farClip = 0x144;
    f.fov = 0x150;
    return f;
}

// The fields stormworks-headtracking src/StormworksHeadTracking/builds/steam_offsets.cpp
// pinned, which the installed builds are checked against.
found::CameraFields Pinned() {
    found::CameraFields f;
    f.position = 0x68;
    f.forward = 0x248;
    f.up = 0x254;
    f.right = 0x260;
    f.nearClip = 0x26c;
    f.farClip = 0x270;
    f.fov = 0x278;
    return f;
}

bool Same(const found::CameraFields& a, const found::CameraFields& b) {
    return a.position == b.position && a.forward == b.forward && a.up == b.up && a.right == b.right && a.nearClip == b.nearClip &&
           a.farClip == b.farClip && a.fov == b.fov;
}

void TheFrustumBuilderIsFoundByItsShape() {
    const found::CameraFields f = Made();
    std::vector<std::uint8_t> img = Image(Builder(f));
    std::string why;
    const auto b = found::FindFrustumBuilder({img.data(), img.size()}, why);
    CHECK(b.has_value());
    if (b) CHECK(b->rva == 0x1010 && Same(b->camera, f) && b->camera.End() == 0x154);

    img = Image(Builder(f, false));
    CHECK(!found::FindFrustumBuilder({img.data(), img.size()}, why) && why.find("up axis") != std::string::npos);
    img = Image(Builder(f, true, true));
    CHECK(!found::FindFrustumBuilder({img.data(), img.size()}, why) && why.find("2 times") != std::string::npos);
    std::vector<std::uint8_t> none(0x200, 0);
    CHECK(!found::FindFrustumBuilder({none.data(), none.size()}, why));
}

// Both forms, jumping through the slot directly or by way of r10, with each
// displacement size.
void ASteamFlatExportGivesItsVtableSlot() {
    const auto slot = [](std::initializer_list<std::uint8_t> code) {
        const std::vector<std::uint8_t> c(code);
        return found::FlatThunkSlot(c.data(), c.size());
    };
    CHECK(slot({
              0x48, 0x8B, 0x01,  // mov rax, [rcx]
              0x4C, 0x8B, 0x10,  // mov r10, [rax]
              0x49, 0xFF, 0xE2,  // jmp r10
              0xCC,              // int3
          }) == std::optional<std::size_t>(0));
    CHECK(slot({
              0x48, 0x8B, 0x01,        // mov rax, [rcx]
              0x48, 0xFF, 0x60, 0x08,  // jmp qword [rax + 8]
              0xCC,                    // int3
          }) == std::optional<std::size_t>(1));
    CHECK(slot({
              0x48, 0x8B, 0x01,        // mov rax, [rcx]
              0x4C, 0x8B, 0x50, 0x28,  // mov r10, [rax + 0x28]
              0x49, 0xFF, 0xE2,        // jmp r10
          }) == std::optional<std::size_t>(5));
    CHECK(slot({
              0x48, 0x8B, 0x01,  // mov rax, [rcx]
              0x48, 0xFF, 0x20,  // jmp qword [rax]
          }) == std::optional<std::size_t>(0));
    CHECK(slot({
              0x48, 0x8B, 0x01,                          // mov rax, [rcx]
              0x48, 0xFF, 0xA0, 0x00, 0x01, 0x00, 0x00,  // jmp qword [rax + 0x100]
          }) == std::optional<std::size_t>(32));
    CHECK(slot({
              0x48, 0x8B, 0x01,                          // mov rax, [rcx]
              0x4C, 0x8B, 0x90, 0x10, 0x00, 0x00, 0x00,  // mov r10, [rax + 0x10]
              0x49, 0xFF, 0xE2,                          // jmp r10
          }) == std::optional<std::size_t>(2));
    // Not a call through the vtable: a jump to RAX itself, a negative or
    // unaligned displacement, a load into r10 that is not then jumped to, a
    // displacement cut off by the end of the bytes, another first instruction.
    CHECK(!slot({
        0x48, 0x8B, 0x01,  // mov rax, [rcx]
        0x48, 0xFF, 0xE0,  // jmp rax
    }));
    CHECK(!slot({
        0x48, 0x8B, 0x01,        // mov rax, [rcx]
        0x48, 0xFF, 0x60, 0xF8,  // jmp qword [rax - 8]
    }));
    CHECK(!slot({
        0x48, 0x8B, 0x01,        // mov rax, [rcx]
        0x48, 0xFF, 0x60, 0x0C,  // jmp qword [rax + 0xC]
    }));
    CHECK(!slot({
        0x48, 0x8B, 0x01,        // mov rax, [rcx]
        0x4C, 0x8B, 0x50, 0x28,  // mov r10, [rax + 0x28]
        0xC3,                    // ret
    }));
    CHECK(!slot({
        0x48, 0x8B, 0x01,              // mov rax, [rcx]
        0x48, 0xFF, 0xA0, 0x00, 0x01,  // jmp qword [rax + ...], cut off
    }));
    CHECK(!slot({
        0x48, 0x83, 0xEC, 0x28,  // sub rsp, 0x28
        0x48, 0x8D, 0x0D,        // lea rcx, [rip + ...], cut off
    }));
}

void AMessageInTheLastTenSecondsIsAnOnlineSession() {
    using sw::session::State;
    using sw::session::StateOf;
    const std::uint64_t t = 1000000;
    CHECK(StateOf(t, t, 0) == State::Watching);
    CHECK(StateOf(t + 9999, t, 0) == State::Watching);
    CHECK(StateOf(t + 10000, t, 0) == State::Alone);
    CHECK(StateOf(t + 20000, t, t + 15000) == State::Online);
    CHECK(StateOf(t + 25000, t, t + 15000) == State::Alone);
    CHECK(StateOf(t + 1000, t, t + 500) == State::Online);
    // Stamped on the network thread after the render thread read the clock.
    CHECK(StateOf(t + 20000, t, t + 20001) == State::Online);
}

// The file at `path` laid out as the loader maps it.
std::vector<std::uint8_t> MapFile(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    const std::vector<std::uint8_t> file((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (file.size() < 0x400) return {};
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(file.data());
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(file.data() + dos->e_lfanew);
    std::vector<std::uint8_t> img(nt->OptionalHeader.SizeOfImage, 0);
    std::memcpy(img.data(), file.data(), std::min<std::size_t>(nt->OptionalHeader.SizeOfHeaders, img.size()));
    const IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt);
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++s) {
        const std::size_t n = std::min<std::size_t>(s->SizeOfRawData, s->Misc.VirtualSize);
        if (s->PointerToRawData + n <= file.size() && s->VirtualAddress + n <= img.size())
            std::memcpy(img.data() + s->VirtualAddress, file.data() + s->PointerToRawData, n);
    }
    return img;
}

// Every build named in STORMWORKS_GAME_EXES reads the camera where
// stormworks-headtracking pinned it for the build of 2026-09-04: discovery
// gives the Steam builds of 2026-09-04 and 2026-11-05 the same fields.
void InstalledBuildsGiveThePinnedFields() {
    const char* exes = std::getenv("STORMWORKS_GAME_EXES");
    if (!exes || !*exes) {
        std::printf("No exe named in STORMWORKS_GAME_EXES: the installed-game check did not run.\n");
        return;
    }
    std::stringstream list(exes);
    std::string path;
    while (std::getline(list, path, ';')) {
        if (path.empty()) continue;
        const std::vector<std::uint8_t> img = MapFile(path);
        CHECK(!img.empty());
        std::string why;
        const auto b = found::FindFrustumBuilder({img.data(), img.size()}, why);
        CHECK(b.has_value());
        if (!b) {
            std::printf("%s: %s\n", path.c_str(), why.c_str());
            continue;
        }
        CHECK(Same(b->camera, Pinned()));
        std::printf("%s: the frustum builder at +%X\n", path.c_str(), b->rva);
    }
}

// The steam_api64.dll named in STORMWORKS_STEAM_API (the game's, beside
// stormworks64.exe) sends through slot 0 and receives through slot 1, read as
// session.cpp reads them.
void InstalledSteamApiGivesTheSlots() {
    const char* dll = std::getenv("STORMWORKS_STEAM_API");
    if (!dll || !*dll) {
        std::printf("No dll named in STORMWORKS_STEAM_API: the installed steam_api64.dll check did not run.\n");
        return;
    }
    const std::vector<std::uint8_t> img = MapFile(dll);
    CHECK(!img.empty());
    if (img.empty()) {
        std::printf("%s: not read\n", dll);
        return;
    }
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(img.data() + reinterpret_cast<const IMAGE_DOS_HEADER*>(img.data())->e_lfanew);
    const IMAGE_DATA_DIRECTORY dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
    const auto* ex = reinterpret_cast<const IMAGE_EXPORT_DIRECTORY*>(img.data() + dir.VirtualAddress);
    const auto* names = reinterpret_cast<const std::uint32_t*>(img.data() + ex->AddressOfNames);
    const auto* ordinals = reinterpret_cast<const std::uint16_t*>(img.data() + ex->AddressOfNameOrdinals);
    const auto* functions = reinterpret_cast<const std::uint32_t*>(img.data() + ex->AddressOfFunctions);
    const auto slotOf = [&](const char* want) -> std::optional<std::size_t> {
        for (std::uint32_t i = 0; i < ex->NumberOfNames; ++i)
            if (std::strcmp(reinterpret_cast<const char*>(img.data() + names[i]), want) == 0)
                return found::FlatThunkSlot(img.data() + functions[ordinals[i]], 16);
        return std::nullopt;
    };
    CHECK(slotOf("SteamAPI_ISteamNetworkingMessages_SendMessageToUser") == std::optional<std::size_t>(0));
    CHECK(slotOf("SteamAPI_ISteamNetworkingMessages_ReceiveMessagesOnChannel") == std::optional<std::size_t>(1));
    std::printf("%s: SteamNetworkingMessages send and receive slots read\n", dll);
}

}  // namespace

int main() {
    uht::test::Run("AViewProjectionSplitsBackIntoItsParts", [] { AViewProjectionSplitsBackIntoItsParts(); });
    uht::test::Run("TheWorldMapsOntoTheSharedFrameWithoutAMirror", [] { TheWorldMapsOntoTheSharedFrameWithoutAMirror(); });
    uht::test::Run("NoPoseLeavesAFloatUploadToTheBit", [] { NoPoseLeavesAFloatUploadToTheBit(); });
    uht::test::Run("TheHeadsTurnAndLeanGoTheWayTheSharedFrameSays", [] { TheHeadsTurnAndLeanGoTheWayTheSharedFrameSays(); });
    uht::test::Run("AMatrixTimesItsInverseIsTheIdentity", [] { AMatrixTimesItsInverseIsTheIdentity(); });
    uht::test::Run("TheInverseUploadUndoesTheForwardOne", [] { TheInverseUploadUndoesTheForwardOne(); });
    uht::test::Run("TheCullCameraIsTheDrawnView", [] { TheCullCameraIsTheDrawnView(); });
    uht::test::Run("TheCorrectionIsTheIdentityWithNothingToChange", [] { TheCorrectionIsTheIdentityWithNothingToChange(); });
    uht::test::Run("ADrawnFovKeepsTheAspectAndTheDepth", [] { ADrawnFovKeepsTheAspectAndTheDepth(); });
    uht::test::Run("TheUnzoomedFovIsASteadyWholeDegreeInTheSettingsRange", [] { TheUnzoomedFovIsASteadyWholeDegreeInTheSettingsRange(); });
    uht::test::Run("TheHudAndItsCrosshairAreKnown", [] { TheHudAndItsCrosshairAreKnown(); });
    uht::test::Run("APixelMapIsKnownFromAnotherMatrix", [] { APixelMapIsKnownFromAnotherMatrix(); });
    uht::test::Run("TheFrustumBuilderIsFoundByItsShape", [] { TheFrustumBuilderIsFoundByItsShape(); });
    uht::test::Run("ASteamFlatExportGivesItsVtableSlot", [] { ASteamFlatExportGivesItsVtableSlot(); });
    uht::test::Run("AMessageInTheLastTenSecondsIsAnOnlineSession", [] { AMessageInTheLastTenSecondsIsAnOnlineSession(); });
    uht::test::Run("InstalledBuildsGiveThePinnedFields", [] { InstalledBuildsGiveThePinnedFields(); });
    uht::test::Run("InstalledSteamApiGivesTheSlots", [] { InstalledSteamApiGivesTheSlots(); });
    return uht::test::Tally();
}
