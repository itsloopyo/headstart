// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>

#include "check.h"
#include "iw_math.h"
#include "profile.h"

#ifdef _WIN64
#include <Windows.h>

#include "discover.h"
#endif

using namespace uht::iw;
using uht::Rot;
using uht::Vec3;
using uht::test::Near;

namespace {

bool Same(const V3& a, const V3& b, double tol = 1e-5) { return Near(a.x, b.x, tol) && Near(a.y, b.y, tol) && Near(a.z, b.z, tol); }

void Axes(const V3& f, const V3& l, const V3& u, float* axis) {
    const V3 rows[3] = {f, l, u};
    for (int r = 0; r < 3; ++r) {
        axis[r * 3] = static_cast<float>(rows[r].x);
        axis[r * 3 + 1] = static_cast<float>(rows[r].y);
        axis[r * 3 + 2] = static_cast<float>(rows[r].z);
    }
}

// Facing +X with +Z up is the shared frame's level view straight ahead; the
// world's +Y is to the left, so it lands at shared -Y, in centimetres.
void TheViewMapsOntoTheSharedFrame() {
    float origin[3] = {100, 200, 60}, axis[9];
    Axes({1, 0, 0}, {0, 1, 0}, {0, 0, 1}, axis);
    const auto v = ReadView(origin, axis);
    CHECK(v.has_value());
    Vec3 eye{};
    Rot rot{};
    ToShared(*v, eye, rot);
    CHECK(Near(rot.pitch, 0) && Near(rot.yaw, 0) && Near(rot.roll, 0));
    CHECK(Near(eye.x, 254, 1e-4) && Near(eye.y, -508, 1e-4) && Near(eye.z, 152.4, 1e-4));
}

// Facing the world's -Y (to the right of +X) is a yaw of +90; looking up is a positive pitch.
void TurnsReadWithTheirSigns() {
    float origin[3] = {0, 0, 0}, axis[9];
    Axes({0, -1, 0}, {1, 0, 0}, {0, 0, 1}, axis);
    Vec3 eye{};
    Rot rot{};
    ToShared(*ReadView(origin, axis), eye, rot);
    CHECK(Near(rot.yaw, 90, 1e-4) && Near(rot.pitch, 0, 1e-4));
    const double s = std::sqrt(0.5);
    Axes({s, 0, s}, {0, 1, 0}, {-s, 0, s}, axis);
    ToShared(*ReadView(origin, axis), eye, rot);
    CHECK(Near(rot.pitch, 45, 1e-4) && Near(rot.yaw, 0, 1e-4) && Near(rot.roll, 0, 1e-4));
    // Rolled right: the top of the view goes right (world -Y), so the left axis rises.
    Axes({1, 0, 0}, {0, s, s}, {0, -s, s}, axis);
    ToShared(*ReadView(origin, axis), eye, rot);
    CHECK(Near(rot.roll, 45, 1e-4) && Near(rot.pitch, 0, 1e-4));
}

void AViewRoundTrips() {
    const Vec3 eye{12.5, -40, 77};
    const Rot rot{-20, 135, 10};
    const View v = FromShared(eye, rot);
    Vec3 e2{};
    Rot r2{};
    ToShared(v, e2, r2);
    CHECK(Near(e2.x, eye.x, 1e-6) && Near(e2.y, eye.y, 1e-6) && Near(e2.z, eye.z, 1e-6));
    CHECK(Near(r2.pitch, rot.pitch, 1e-6) && Near(r2.yaw, rot.yaw, 1e-6) && Near(r2.roll, rot.roll, 1e-6));
    // Right-handed: forward x left is up.
    const V3 c{v.forward.y * v.left.z - v.forward.z * v.left.y, v.forward.z * v.left.x - v.forward.x * v.left.z,
               v.forward.x * v.left.y - v.forward.y * v.left.x};
    CHECK(Same(c, v.up));
    float origin[3], axis[9];
    WriteView(v, origin, axis);
    const auto back = ReadView(origin, axis);
    CHECK(back && Same(back->forward, v.forward, 1e-6) && Same(back->origin, v.origin, 1e-5));
}

void WhatIsNotAViewIsRefused() {
    float origin[3] = {0, 0, 0}, axis[9];
    Axes({1, 0, 0}, {1, 0, 0}, {0, 0, 1}, axis);
    CHECK(!ReadView(origin, axis));
    Axes({0, 0, 0}, {0, 1, 0}, {0, 0, 1}, axis);
    CHECK(!ReadView(origin, axis));
    Axes({1, 0, 0}, {0, 1, 0}, {0, 0, 1}, axis);
    origin[1] = NAN;
    CHECK(!ReadView(origin, axis));
}

// A point dead ahead is the centre; one to the right of the view and below it
// lands right of and below the centre, scaled by the frame's tangents.
void TheAimProjectsThroughTheDrawnView() {
    View v;
    v.forward = {1, 0, 0};
    v.left = {0, 1, 0};
    v.up = {0, 0, 1};
    const auto centre = Project(v, {1000, 0, 0}, 0.8, 0.45);
    CHECK(centre && Near(centre->x, 0) && Near(centre->y, 0));
    const auto off = Project(v, {1000, -400, -225}, 0.8, 0.45);
    CHECK(off && Near(off->x, 0.4 / (2 * 0.8)) && Near(off->y, 0.225 / (2 * 0.45)));
    CHECK(!Project(v, {-10, 0, 0}, 0.8, 0.45));
}

constexpr const char* kMinimal = "schema = 1\n[game]\nname = \"G\"\nengine = \"iw\"\nexe = \"g.exe\"\nanticheat = []\n";

void TheProfileReadsWhatTheGameLacks() {
    const profile::Profile p =
        profile::Parse(std::string(kMinimal) + "[absent]\nlight-follow = \"no torch\"\nhead = \"no body\"\n[collision]\nradius_cm = 12\n", "t");
    CHECK(p.absent.at("light-follow") == "no torch" && p.absent.at("head") == "no body" && Near(p.collision.radiusCm, 12));
    CHECK(uht::test::Throws([] { profile::Parse(std::string(kMinimal) + "[absent]\nswoop = \"x\"\n", "t"); }));
    CHECK(uht::test::Throws([] { profile::Parse(std::string(kMinimal) + "[absent]\nhead = \" \"\n", "t"); }));
    CHECK(uht::test::Throws([] { profile::Parse(std::string(kMinimal) + "[[gate]]\nkind = \"while_true\"\npath = \"a.b\"\nreason = \"r\"\n", "t"); }));
    CHECK(uht::test::Throws([] { profile::Parse(std::string(kMinimal) + "[ads]\naiming = \"a.b\"\n", "t"); }));
    CHECK(uht::test::Throws([] { profile::Parse(std::string(kMinimal) + "[nonsense]\nx = 1\n", "t"); }));
}

#ifdef _WIN64
// The executable at `path` mapped as the loader maps it: each section at its
// RVA in a fresh allocation, relocated to where it lies. Its code is never run.
std::uintptr_t MapImage(const char* path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error(std::string(path) + " does not open");
    const std::string file((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (file.size() < 0x400 || file.compare(0, 2, "MZ") != 0) throw std::runtime_error(std::string(path) + " is not a PE image");
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(file.data());
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(file.data() + dos->e_lfanew);
    if (nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) throw std::runtime_error(std::string(path) + " is not a 64-bit image");
    auto* base = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, nt->OptionalHeader.SizeOfImage, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    if (!base) throw std::runtime_error("no room to map the image");
    std::memcpy(base, file.data(), nt->OptionalHeader.SizeOfHeaders);
    const IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
    for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++sec) {
        const std::size_t n = (std::min)(sec->SizeOfRawData, sec->Misc.VirtualSize ? sec->Misc.VirtualSize : sec->SizeOfRawData);
        if (sec->PointerToRawData + n > file.size()) throw std::runtime_error("a section runs past the end of the file");
        std::memcpy(base + sec->VirtualAddress, file.data() + sec->PointerToRawData, n);
    }
    const std::int64_t delta = reinterpret_cast<std::int64_t>(base) - static_cast<std::int64_t>(nt->OptionalHeader.ImageBase);
    const IMAGE_DATA_DIRECTORY& rel = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_BASERELOC];
    for (std::uint32_t o = 0; o < rel.Size;) {
        const auto* block = reinterpret_cast<const IMAGE_BASE_RELOCATION*>(base + rel.VirtualAddress + o);
        if (block->SizeOfBlock < sizeof *block) throw std::runtime_error("a relocation block is shorter than its header");
        const auto* entries = reinterpret_cast<const std::uint16_t*>(block + 1);
        for (std::size_t i = 0; i < (block->SizeOfBlock - sizeof *block) / 2; ++i) {
            const unsigned type = entries[i] >> 12;
            if (type == IMAGE_REL_BASED_ABSOLUTE) continue;
            if (type != IMAGE_REL_BASED_DIR64) throw std::runtime_error("a relocation of type " + std::to_string(type) + " in a 64-bit image");
            *reinterpret_cast<std::int64_t*>(base + block->VirtualAddress + (entries[i] & 0xFFF)) += delta;
        }
        o += block->SizeOfBlock;
    }
    return reinterpret_cast<std::uintptr_t>(base);
}

// IW_IW4SP_EXE names Modern Warfare 2's iw4sp.exe: every part the 64-bit
// discovery reads is found in it, with the shapes it was written from
// (Steam build 25374375). Each part finds nothing unless exactly one place
// matches among the functions the exception table names; leaf functions,
// which it does not name, are not searched.
void TheModernWarfare2ImageIsRead(const char* path) {
    const std::uintptr_t base = MapImage(path);
    const found::code::Code code(found::code::FromHeaders(base));
    const found::Found f = found::Discover(code);
    const auto rva = [&](std::uintptr_t a) { return static_cast<unsigned long long>(a - base); };
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
    std::printf("iw4sp: PE timestamp 0x%08lX, size of image 0x%lX\n", nt->FileHeader.TimeDateStamp, nt->OptionalHeader.SizeOfImage);
    std::printf("iw4sp: draw of the 3D view +0x%llx, refdef +0x%llx (origin +0x%X, axes +0x%X, tangents +0x%X and +0x%X), handed to +0x%llx\n",
                rva(f.scene.drawActive), rva(f.scene.refdef), f.scene.origin, f.scene.axes, f.scene.tanX, f.scene.tanY, rva(f.scene.renderScene));
    CHECK(f.scene.origin == 0x18);
    // What the backend read off the origin before the axes and the tangents were found.
    CHECK(f.scene.axes == f.scene.origin + 12 && f.scene.tanX == f.scene.origin - 8 && f.scene.tanY == f.scene.origin - 4);
    for (const auto* part : {&f.paused, &f.fov}) {
        CHECK(part->value.has_value());
        if (part->value) CHECK(part->value->current == 0x10);
    }
    CHECK(f.crosshair.value.has_value());
    if (f.crosshair.value) {
        std::printf("iw4sp: crosshair placement +0x%llx, draw +0x%llx\n", rva(f.crosshair.value->calc), rva(f.crosshair.value->draw));
        CHECK(f.crosshair.value->dynamic.current == 0x10);
    } else std::printf("iw4sp: no crosshair: %s\n", f.crosshair.why.c_str());
    CHECK(f.sights.value.has_value());
    if (f.sights.value) std::printf("iw4sp: sights at client +0x%X, fraction +0x%X\n", f.sights.value->client, f.sights.value->adsFraction);
    else std::printf("iw4sp: no sights: %s\n", f.sights.why.c_str());
    CHECK(f.life.value.has_value());
    if (f.life.value) std::printf("iw4sp: entities +0x%llx of 0x%X bytes, health +0x%X\n", rva(f.life.value->entities), f.life.value->size, f.life.value->health);
    else std::printf("iw4sp: no life: %s\n", f.life.why.c_str());
    CHECK(f.trace.value.has_value());
    if (f.trace.value) {
        std::printf("iw4sp: trace +0x%llx, mask 0x%X, results fraction +0x%X normal +0x%X\n", rva(f.trace.value->trace), f.trace.value->mask,
                    f.trace.value->fraction, f.trace.value->normal);
        // Call of Duty 4's bullet mask, characters included.
        CHECK(f.trace.value->mask == 0x280E831);
        CHECK(f.trace.value->fraction == 0 && f.trace.value->normal == 4);
    } else std::printf("iw4sp: no trace: %s\n", f.trace.why.c_str());
    CHECK(f.hud.value.has_value());
    if (f.hud.value) std::printf("iw4sp: HUD projection +0x%llx, size +0x%X\n", rva(f.hud.value->project), f.hud.value->size);
    else std::printf("iw4sp: no HUD projection: %s\n", f.hud.why.c_str());
}
#endif

}  // namespace

#ifdef UHT_PRERELEASE_PROFILES_DIR
#include "iw_tests.prerelease.inc"
#endif

int main() {
    uht::test::Run("TheViewMapsOntoTheSharedFrame", [] { TheViewMapsOntoTheSharedFrame(); });
    uht::test::Run("TurnsReadWithTheirSigns", [] { TurnsReadWithTheirSigns(); });
    uht::test::Run("AViewRoundTrips", [] { AViewRoundTrips(); });
    uht::test::Run("WhatIsNotAViewIsRefused", [] { WhatIsNotAViewIsRefused(); });
    uht::test::Run("TheAimProjectsThroughTheDrawnView", [] { TheAimProjectsThroughTheDrawnView(); });
    uht::test::Run("TheProfileReadsWhatTheGameLacks", [] { TheProfileReadsWhatTheGameLacks(); });
#ifdef _WIN64
    if (const char* path = std::getenv("IW_IW4SP_EXE"); path && *path) {
        try {
            TheModernWarfare2ImageIsRead(path);
        } catch (const std::exception& e) {
            CHECK(false);
            std::printf("TheModernWarfare2ImageIsRead: %s\n", e.what());
        }
    } else {
        std::printf("No executable named in IW_IW4SP_EXE: the Modern Warfare 2 discovery check did not run.\n");
    }
#endif
#ifdef UHT_PRERELEASE_PROFILES_DIR
    uht::test::Run("PrereleaseTests", [] { PrereleaseTests(); });
#endif
    return uht::test::Tally();
}
