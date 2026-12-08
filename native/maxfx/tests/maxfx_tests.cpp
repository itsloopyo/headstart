// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <Windows.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "check.h"
#include "decode.h"
#include "maxfx_math.h"
#include "trace_groups.h"

namespace mx = uht::maxfx;
namespace decode = uht::maxfx::decode;
using uht::test::Near;

namespace {

mx::CameraAxes Axes(mx::V3 right, mx::V3 up, mx::V3 forward, mx::V3 eye) { return {right, up, forward, eye}; }

void TheIdentityCameraLooksDownTheSharedX() {
    uht::Vec3 eye;
    uht::Rot view;
    mx::ToShared(Axes({1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {1, 2, 3}), 100, eye, view);
    CHECK(Near(view.pitch, 0) && Near(view.yaw, 0) && Near(view.roll, 0));
    CHECK(Near(eye.x, 300) && Near(eye.y, 100) && Near(eye.z, 200));
}

void TurningRightIsPositiveYawAndLookingUpPositivePitch() {
    uht::Vec3 eye;
    uht::Rot view;
    // Looking along world +x, the identity's right: right x up = forward.
    mx::ToShared(Axes({0, 0, -1}, {0, 1, 0}, {1, 0, 0}, {}), 100, eye, view);
    CHECK(Near(view.yaw, 90, 1e-4) && Near(view.pitch, 0, 1e-4) && Near(view.roll, 0, 1e-4));
    const double s = std::sin(30 * mx::kDeg), c = std::cos(30 * mx::kDeg);
    mx::ToShared(Axes({1, 0, 0}, {0, c, -s}, {0, s, c}, {}), 100, eye, view);
    CHECK(Near(view.pitch, 30, 1e-4) && Near(view.yaw, 0, 1e-4) && Near(view.roll, 0, 1e-4));
    const mx::CameraAxes right = mx::FromShared({}, {0, 90, 0}, 100);
    CHECK(Near(right.forward.x, 1, 1e-6) && Near(right.forward.z, 0, 1e-6) && Near(right.up.y, 1, 1e-6));
    const mx::CameraAxes up = mx::FromShared({}, {30, 0, 0}, 100);
    CHECK(Near(up.forward.y, s, 1e-6) && Near(up.forward.z, c, 1e-6));
}

void AnyViewComesBackAsItWent() {
    const uht::Rot views[] = {{10, 20, 30}, {-60, 170, -5}, {85, -120, 45}, {0, -179, 0}, {-30, 0, -80}};
    for (const uht::Rot& v : views) {
        const mx::CameraAxes c = mx::FromShared({120, -40, 75}, v, 100);
        CHECK(mx::OrthonormalError(c) < 1e-9);
        CHECK(mx::Handedness(c) == 1);
        uht::Vec3 eye;
        uht::Rot back;
        mx::ToShared(c, 100, eye, back);
        CHECK(Near(back.pitch, v.pitch, 1e-6) && Near(back.yaw, v.yaw, 1e-6) && Near(back.roll, v.roll, 1e-6));
        CHECK(Near(eye.x, 120, 1e-6) && Near(eye.y, -40, 1e-6) && Near(eye.z, 75, 1e-6));
        const mx::Rows rows = mx::RowsOf(c);
        const mx::CameraAxes again = mx::AxesOf(rows);
        CHECK(Near(again.forward.x, c.forward.x, 1e-6) && Near(again.eye.y, c.eye.y, 1e-6));
    }
}

void AMirroredOrScaledMatrixIsToldApart() {
    CHECK(mx::Handedness(Axes({-1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {})) == -1);
    CHECK(mx::OrthonormalError(Axes({2, 0, 0}, {0, 1, 0}, {0, 0, 1}, {})) > mx::kMostSkew);
}

void RowsCompareAndCopyOneRowAtATime() {
    mx::Rows a, b;
    b.m[10] = 5;
    CHECK(a.RowEquals(b, 0) && a.RowEquals(b, 2) && !a.RowEquals(b, 3));
    a.CopyRow(b, 3);
    CHECK(a.RowEquals(b, 3));
}

void OffsetsAreReadFromTheInstructionsThatUseThem() {
    const std::uint8_t lea8[] = {
        0x8d, 0x41, 0x44,  // lea eax, [ecx + 44h]
        0xc3,              // ret
    };
    const std::uint8_t lea32[] = {
        0x8d, 0x81, 0x44, 0x01, 0x00, 0x00,  // lea eax, [ecx + 144h]
        0xc3,                                // ret
    };
    const std::uint8_t notLea[] = {
        0x8b, 0x41, 0x44,  // mov eax, [ecx + 44h]
        0xc3,              // ret
    };
    CHECK(decode::Position(lea8, sizeof lea8) == 0x44u);
    CHECK(decode::Position(lea32, sizeof lea32) == 0x144u);
    CHECK(!decode::Position(notLea, sizeof notLea));
    const std::uint8_t parent[] = {
        0x8b, 0x8e, 0xd0, 0, 0, 0,  // mov ecx, [esi + 0D0h], not tested: a decoy
        0x51,                       // push ecx
        0x8b, 0x8e, 0xe8, 0, 0, 0,  // mov ecx, [esi + 0E8h]
        0x85, 0xc9,                 // test ecx, ecx
    };
    CHECK(decode::Parent(parent, sizeof parent) == 0xe8u);
    const std::uint8_t parentEdi[] = {
        0x8b, 0x8f, 0x20, 0x01, 0, 0,  // mov ecx, [edi + 120h]
        0x85, 0xc9,                    // test ecx, ecx
    };
    CHECK(decode::Parent(parentEdi, sizeof parentEdi) == 0x120u);
    CHECK(!decode::Parent(parent, sizeof parent - 1));
    const std::uint8_t fcom[] = {
        0xd9, 0xe8,                    // fld1
        0xd9, 0x82, 0x08, 0x01, 0, 0,  // fld dword [edx + 108h], not ecx: a decoy
        0xd8, 0x91, 0x04, 0x01, 0, 0,  // fcom dword [ecx + 104h]
    };
    const std::uint8_t fld[] = {
        0xd9, 0x81, 0x08, 0x01, 0, 0,  // fld dword [ecx + 108h]
    };
    CHECK(decode::Fov(fcom, sizeof fcom) == 0x104u);
    CHECK(decode::Fov(fld, sizeof fld) == 0x108u);
    CHECK(!decode::FrontPlane(fld, sizeof fld));
    const std::uint8_t frontFld[] = {
        0xd9, 0x81, 0xd4, 0x01, 0, 0,  // fld dword [ecx + 1D4h]
        0x8b, 0x44, 0x24, 0x04,        // mov eax, [esp + 4]
        0x89, 0x81, 0xd4, 0x01, 0, 0,  // mov [ecx + 1D4h], eax
    };
    CHECK(decode::FrontPlane(frontFld, sizeof frontFld) == 0x1d4u);
    const std::uint8_t front[] = {
        0x51,                          // push ecx
        0x8b, 0x41, 0x10,              // mov eax, [ecx + 10h]: a short form, not read
        0x8b, 0x81, 0xe0, 0x01, 0, 0,  // mov eax, [ecx + 1E0h]
        0x89, 0x91, 0xe4, 0x01, 0, 0,  // mov [ecx + 1E4h], edx: another field
        0x89, 0x81, 0xe0, 0x01, 0, 0,  // mov [ecx + 1E0h], eax
    };
    CHECK(decode::FrontPlane(front, sizeof front) == 0x1e0u);
    CHECK(!decode::FrontPlane(front, sizeof front - 1));
    const std::uint8_t member[] = {
        0x8b, 0xc1,                    // mov eax, ecx
        0x8d, 0x76, 0x10,              // lea esi, [esi + 10h]: a decoy
        0x8d, 0xb7, 0x90, 0, 0, 0,     // lea esi, [edi + 90h]
    };
    CHECK(decode::CameraMember(member, sizeof member) == 0x90u);
    CHECK(!decode::CameraMember(member, sizeof member - 1));
    // Room after the bytes, which the decoder may read ahead into.
    std::uint8_t toWorld[0x40] = {
        0x56,                          // push esi
        0x8b, 0xf1,                    // mov esi, ecx
        0x8d, 0x46, 0x60,              // lea eax, [esi + 60h]: a matrix without the position
        0x8d, 0x4b, 0x30,              // lea ecx, [ebx + 30h]: not `this`
        0xb8, 0x8d, 0x46, 0x2c, 0x00,  // mov eax, 2C468Dh: no lea [esi + 2Ch] inside an immediate
        0x8d, 0x8e, 0x30, 0x00, 0, 0,  // lea ecx, [esi + 30h]
        0xc3,                          // ret
    };
    constexpr std::size_t kToWorld = 21;
    CHECK(decode::Rows(toWorld, kToWorld, 0x54) == 0x30u);
    // The position is in the matrix, but not its fourth row.
    CHECK(!decode::Rows(toWorld, kToWorld, 0x50));
    CHECK(!decode::Rows(toWorld, kToWorld - 7, 0x54));
    // Two matrices that would hold the position.
    toWorld[13] = 0x90;
    toWorld[9] = 0x8d, toWorld[10] = 0x46, toWorld[11] = 0x2c, toWorld[12] = 0x90;  // lea eax, [esi + 2Ch]; nop
    CHECK(!decode::Rows(toWorld, kToWorld, 0x54));
}

void TheWideningFieldsAreReadFromTheCameraCode() {
    std::uint8_t prepare[0x20] = {
        0x55,                                // push ebp
        0x8b, 0xec,                          // mov ebp, esp
        0xb8, 0xe8, 0x10, 0x20, 0x30,        // mov eax, 302010E8h: no call inside an immediate
        0xe8, 0x10, 0x00, 0x00, 0x00,        // call +10h
        0xc3,                                // ret
    };
    CHECK(decode::FirstCall(prepare, sizeof prepare) == prepare + 13 + 0x10);
    const std::uint8_t nop5[] = {0x0f, 0x1f, 0x44, 0x00, 0x00};  // nop dword [eax + eax]: the ret comes first
    std::memcpy(prepare + 8, nop5, sizeof nop5);
    CHECK(decode::FirstCall(prepare, sizeof prepare) == nullptr);
    const std::uint8_t validate[] = {
        0xd9, 0x81, 0x10, 0x01, 0, 0,  // fld dword [ecx + 110h]
        0xd9, 0x99, 0xf0, 0x01, 0, 0,  // fstp dword [ecx + 1F0h]: before the fptan, a decoy
        0xd9, 0xf2,                    // fptan
        0xdd, 0xd8,                    // fstp st(0)
        0xd9, 0x91, 0x00, 0x02, 0, 0,  // fst dword [ecx + 200h]
        0xd9, 0x81, 0xd0, 0x01, 0, 0,  // fld dword [ecx + 1D0h]
        0xd9, 0x91, 0x08, 0x02, 0, 0,  // fst dword [ecx + 208h]: not popped, a decoy
        0xd9, 0x99, 0x04, 0x02, 0, 0,  // fstp dword [ecx + 204h]
    };
    const auto t = decode::HalfTangents(validate, sizeof validate);
    CHECK(t && t->width == 0x200u && t->height == 0x204u);
    CHECK(!decode::HalfTangents(validate, sizeof validate - 1));
    CHECK(!decode::HalfTangents(validate, 12));
    const std::uint8_t setFov[] = {
        0xd9, 0x44, 0x24, 0x04,                    // fld dword [esp + 4]
        0x80, 0x89, 0xe0, 0x00, 0x00, 0x00, 0x00,  // or byte [ecx + 0E0h], 0: sets nothing, a decoy
        0x80, 0x89, 0xe0, 0x00, 0x00, 0x00, 0x40,  // or byte [ecx + 0E0h], 40h
    };
    const auto f = decode::RecalculateFlag(setFov, sizeof setFov);
    CHECK(f && f->offset == 0xe0u && f->mask == 0x40);
    CHECK(!decode::RecalculateFlag(setFov, sizeof setFov - 1));
    const std::uint8_t setViewport[] = {
        0xc7, 0x05, 0x00, 0x56, 0x06, 0x10, 0x00, 0x00, 0x00, 0x00,  // mov dword [10065600h], 0.0: the smallest x
        0xc7, 0x05, 0x04, 0x56, 0x06, 0x10, 0x00, 0x00, 0x20, 0x44,  // mov dword [10065604h], 640.0
        0xc7, 0x05, 0xf8, 0x55, 0x06, 0x10, 0x00, 0x00, 0x00, 0x00,  // mov dword [100655F8h], 0.0: the smallest y
        0xc7, 0x05, 0xfc, 0x55, 0x06, 0x10, 0x00, 0x00, 0xf0, 0x43,  // mov dword [100655FCh], 480.0
    };
    const auto v = decode::ViewportScreen(setViewport, sizeof setViewport);
    CHECK(v && v->width == 640.0f && v->height == 480.0f);
    CHECK(!decode::ViewportScreen(setViewport, sizeof setViewport - 1));
    std::uint8_t huge[sizeof setViewport];
    std::memcpy(huge, setViewport, sizeof huge);
    huge[19] = 0x7f;  // 640.0 made a float far past any screen
    CHECK(!decode::ViewportScreen(huge, sizeof huge));
}

void GateFunctionsAreStaticBools() {
    CHECK(decode::StaticBoolProblem("?isRunning@X_Thing@@SI_NXZ").empty());
    CHECK(decode::StaticBoolProblem("?isRunning@X_Thing@@SA_NXZ").empty());
    CHECK(!decode::StaticBoolProblem("?isRunning@X_Thing@@QBE_NXZ").empty());
    CHECK(!decode::StaticBoolProblem("?getThing@X_Thing@@SIPAV1@XZ").empty());
    CHECK(!decode::StaticBoolProblem("isRunning").empty());
    CHECK(decode::ClassName(".?AVX_LevelRuntimeCamera@@") == "X_LevelRuntimeCamera");
    CHECK(decode::ClassName(".?AUtagRECT@@") == "tagRECT");
    CHECK(decode::ClassName(".?AW4Mode@@").empty());
}

// An installed e2mfc.dll, read off the disk: the bytes at an export's start.
struct Pe {
    std::vector<std::uint8_t> file;
    struct Section {
        std::uint32_t va, size, raw;
    };
    std::vector<Section> sections;
    std::uint32_t exportsRva = 0;

    std::uint32_t U32(std::size_t at) const {
        std::uint32_t v;
        std::memcpy(&v, file.data() + at, 4);
        return v;
    }
    std::uint16_t U16(std::size_t at) const {
        std::uint16_t v;
        std::memcpy(&v, file.data() + at, 2);
        return v;
    }
    std::optional<std::size_t> Offset(std::uint32_t rva) const {
        for (const Section& s : sections)
            if (rva >= s.va && rva < s.va + s.size) return rva - s.va + s.raw;
        return std::nullopt;
    }
    const std::uint8_t* Function(const char* name) const {
        const std::size_t dir = *Offset(exportsRva);
        const std::uint32_t names = U32(dir + 24), functions = *Offset(U32(dir + 28)), nameRvas = *Offset(U32(dir + 32)),
                            ordinals = *Offset(U32(dir + 36));
        for (std::uint32_t i = 0; i < names; ++i) {
            const char* n = reinterpret_cast<const char*>(file.data() + *Offset(U32(nameRvas + 4 * i)));
            if (std::strcmp(n, name) == 0) return file.data() + *Offset(U32(functions + 4 * U16(ordinals + 2 * i)));
        }
        return nullptr;
    }
};

std::optional<Pe> ReadPe(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return std::nullopt;
    Pe pe;
    pe.file.assign(std::istreambuf_iterator<char>(in), {});
    const std::uint32_t nt = pe.U32(0x3c);
    const std::uint16_t count = pe.U16(nt + 6), optional = pe.U16(nt + 20);
    pe.exportsRva = pe.U32(nt + 24 + 96);
    for (std::uint16_t i = 0; i < count; ++i) {
        const std::size_t s = nt + 24 + optional + 40 * i;
        pe.sections.push_back({pe.U32(s + 12), std::max(pe.U32(s + 8), pe.U32(s + 16)), pe.U32(s + 20)});
    }
    return pe;
}

// The offsets the two Steam builds' e2mfc.dll give (2026-11-17), compared
// only with a user's own installed e2mfc.dll: the position getPosition
// returns, the parent calculateObjectToWorldMatrix reads and the field of
// view setFOV reads.
// The rows are where the backend took them to start before they were read:
// 0x24 before the position. What widening reads (the tangent of half the
// width P_Camera::validate keeps, the height's 4 after it, and the flag setFOV
// sets, on a 640x480 screen) was read on Max Payne's build only (2026-12-04);
// 0 for Max Payne 2's.
struct Build {
    const char* game;
    std::uint32_t position, parent, fov, front, rows;
    std::uint32_t tanWidth = 0, flags = 0;
    std::uint8_t recalculate = 0;
};
constexpr Build kBuilds[] = {{"Max Payne", 0x50, 0xf4, 0x110, 0x1d4, 0x2c, 0x200, 0xe0, 0x40},
                             {"Max Payne 2", 0x5c, 0x100, 0x11c, 0x1e0, 0x38}};

void InstalledBuilds() {
    const char* list = std::getenv("MAXFX_E2MFC_DLLS");
    if (!list || !*list) return;
    std::string all(list);
    for (std::size_t start = 0; start <= all.size();) {
        const std::size_t end = std::min(all.find(';', start), all.size());
        const std::string path = all.substr(start, end - start);
        start = end + 1;
        if (path.empty()) continue;
        const std::optional<Pe> pe = ReadPe(path);
        CHECK(pe.has_value());
        if (!pe) continue;
        const auto at = [&](const char* name) { return pe->Function(name); };
        const std::uint8_t* position = at("?getPosition@P_BaseObject@@UBEABV?$M_Vector3Template@M@@XZ");
        const std::uint8_t* world = at("?calculateObjectToWorldMatrix@P_BaseObject@@IAEXXZ");
        const std::uint8_t* fov = at("?setFOV@P_Camera@@QAEXM@Z");
        const std::uint8_t* front = at("?setFrontPlane@P_Camera@@QAEXM@Z");
        CHECK(position && world && fov && front);
        for (const char* name : {"?invalidateMatrices@P_BaseObject@@IAEXXZ", "??1P_Camera@@UAE@XZ", "?render@P_Scene@@QAEXPAVP_Camera@@@Z",
                                 "?beginScene@P_Driver@@QAEXXZ", "?endScene@P_Driver@@QAEXXZ", "?swapScreen@P_Driver@@QAEXABUtagRECT@@@Z"})
            CHECK(at(name) != nullptr);
        if (!position || !world || !fov || !front) continue;
        const auto p = decode::Position(position, 0x40), w = decode::Parent(world, 0x40), f = decode::Fov(fov, 0x40),
                   n = decode::FrontPlane(front, 0x60);
        CHECK(p && w && f && n);
        if (!p || !w || !f || !n) continue;
        const auto r = decode::Rows(world, 0x40, *p);
        CHECK(r.has_value());
        if (!r) continue;
        std::printf("%s: PE timestamp 0x%08X, position 0x%x, matrix 0x%x\n", path.c_str(), pe->U32(pe->U32(0x3c) + 8), *p, *r);
        bool known = false;
        for (const Build& b : kBuilds)
            if (*p == b.position && *w == b.parent && *f == b.fov && *n == b.front && *r == b.rows) {
                known = true;
                std::printf("%s: %s's offsets read as recorded\n", path.c_str(), b.game);
                if (!b.tanWidth) continue;
                const std::uint8_t* prepare = at("?prepare@P_Camera@@QAEXXZ");
                const std::uint8_t* viewport = at("?setViewport@P_Camera@@QAEXMMMM@Z");
                CHECK(prepare && viewport);
                if (!prepare || !viewport) continue;
                const std::uint8_t* validate = decode::FirstCall(prepare, 0x40);
                CHECK(validate != nullptr);
                if (!validate) continue;
                const auto t = decode::HalfTangents(validate, 0x60);
                const auto flag = decode::RecalculateFlag(fov, 0x40);
                const auto screen = decode::ViewportScreen(viewport, 0xc0);
                CHECK(t && t->width == b.tanWidth && t->height == b.tanWidth + 4);
                CHECK(flag && flag->offset == b.flags && flag->mask == b.recalculate);
                CHECK(screen && screen->width == 640.0f && screen->height == 480.0f);
                std::printf("%s: %s's widening fields read as recorded\n", path.c_str(), b.game);
            }
        CHECK(known);
    }
}

// A DLL mapped as the loader maps it, each section at its RVA, relocated to
// where it lies; its imports are left unbound and its code is never run.
std::uintptr_t MapDll(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error(path + " does not open");
    const std::string file((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (file.size() < 0x400 || file.compare(0, 2, "MZ") != 0) throw std::runtime_error(path + " is not a PE image");
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(file.data() + reinterpret_cast<const IMAGE_DOS_HEADER*>(file.data())->e_lfanew);
    if (nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR32_MAGIC) throw std::runtime_error(path + " is not a 32-bit image");
    auto* base = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, nt->OptionalHeader.SizeOfImage, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    if (!base) throw std::runtime_error("no room to map " + path);
    std::memcpy(base, file.data(), nt->OptionalHeader.SizeOfHeaders);
    const IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
    for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++sec) {
        const std::size_t n = (std::min)(sec->SizeOfRawData, sec->Misc.VirtualSize ? sec->Misc.VirtualSize : sec->SizeOfRawData);
        if (sec->PointerToRawData + n > file.size()) throw std::runtime_error("a section runs past the end of " + path);
        std::memcpy(base + sec->VirtualAddress, file.data() + sec->PointerToRawData, n);
    }
    const std::uint32_t delta = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(base) - nt->OptionalHeader.ImageBase);
    const IMAGE_DATA_DIRECTORY& rel = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_BASERELOC];
    for (std::uint32_t o = 0; o < rel.Size;) {
        const auto* block = reinterpret_cast<const IMAGE_BASE_RELOCATION*>(base + rel.VirtualAddress + o);
        if (block->SizeOfBlock < sizeof *block) throw std::runtime_error("a relocation block is shorter than its header");
        const auto* entries = reinterpret_cast<const std::uint16_t*>(block + 1);
        for (std::size_t i = 0; i < (block->SizeOfBlock - sizeof *block) / 2; ++i) {
            const unsigned type = entries[i] >> 12;
            if (type == IMAGE_REL_BASED_ABSOLUTE) continue;
            if (type != IMAGE_REL_BASED_HIGHLOW) throw std::runtime_error("a relocation of type " + std::to_string(type) + " in a 32-bit image");
            *reinterpret_cast<std::uint32_t*>(base + block->VirtualAddress + (entries[i] & 0xFFF)) += delta;
        }
        o += block->SizeOfBlock;
    }
    return reinterpret_cast<std::uintptr_t>(base);
}

// A hand-made X_GameObjectsMFC.dll, laid out as the loader lays it out: an
// import of findClosestPointOfCollision and getInstance by name, an export of
// X_Crosshair::update, which calls `helper` and `other`; `stray` is called
// only from elsewhere.
class FakeObjects {
public:
    FakeObjects() {
        base_ = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, kSize, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
        if (!base_) throw std::runtime_error("no room for the fake image");
        auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base_);
        dos->e_magic = IMAGE_DOS_SIGNATURE;
        dos->e_lfanew = 0x40;
        auto* nt = reinterpret_cast<IMAGE_NT_HEADERS32*>(base_ + 0x40);
        nt->Signature = IMAGE_NT_SIGNATURE;
        nt->FileHeader.Machine = IMAGE_FILE_MACHINE_I386;
        nt->FileHeader.NumberOfSections = 3;
        nt->FileHeader.SizeOfOptionalHeader = sizeof(IMAGE_OPTIONAL_HEADER32);
        nt->OptionalHeader.Magic = IMAGE_NT_OPTIONAL_HDR32_MAGIC;
        nt->OptionalHeader.ImageBase = static_cast<DWORD>(Base());
        nt->OptionalHeader.SizeOfImage = kSize;
        nt->OptionalHeader.NumberOfRvaAndSizes = IMAGE_NUMBEROF_DIRECTORY_ENTRIES;
        nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT] = {0x2000, 0x28};
        nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT] = {0x2300, sizeof(IMAGE_EXPORT_DIRECTORY)};
        const char* names[] = {".text", ".rdata", ".data"};
        IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
        for (int i = 0; i < 3; ++i, ++sec) {
            std::memcpy(sec->Name, names[i], std::strlen(names[i]));
            sec->VirtualAddress = 0x1000 * (i + 1);
            sec->Misc.VirtualSize = 0x1000;
        }
        std::memset(base_ + 0x1000, 0xCC, 0x1000);

        auto* imports = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base_ + 0x2000);
        imports->OriginalFirstThunk = 0x2040;
        imports->FirstThunk = 0x2060;
        imports->Name = 0x2200;
        std::strcpy(reinterpret_cast<char*>(base_ + 0x2200), "X_PhysicalSimulationMFC.dll");
        Put(0x2040, 0x2100), Put(0x2044, 0x2180);
        Put(0x2060, 1), Put(0x2064, 1);
        std::strcpy(reinterpret_cast<char*>(base_ + 0x2102),
                    "?findClosestPointOfCollision@X_LineSegmentTest@@QAEXPAVX_LineSegmentTestResult@@ABVX_LineSegment@@IIPBVX_RigidBody@@2@Z");
        std::strcpy(reinterpret_cast<char*>(base_ + 0x2182), "?getInstance@X_LineSegmentTest@@SIPAV1@XZ");
        find_ = Base() + 0x2060, instance_ = Base() + 0x2064;

        auto* exports = reinterpret_cast<IMAGE_EXPORT_DIRECTORY*>(base_ + 0x2300);
        exports->NumberOfFunctions = exports->NumberOfNames = 1;
        exports->AddressOfFunctions = 0x2340, exports->AddressOfNames = 0x2344, exports->AddressOfNameOrdinals = 0x2348;
        Put(0x2340, 0x1000), Put(0x2344, 0x2360);
        std::strcpy(reinterpret_cast<char*>(base_ + 0x2360), "?update@X_Crosshair@@QAEXPAVX_LevelRuntimeRoom@@@Z");

        at_ = 0x1000;  // update
        Call(kHelper), Call(kOther), Emit({0xC3});
        at_ = 0x1400;  // calls stray, so it is a function of its own
        Call(kStray), Emit({0xC3});
        At(kOther), Emit({0xC3});
        At(kStray), Emit({0xC3});
        At(kHelper);
    }
    ~FakeObjects() { VirtualFree(base_, 0, MEM_RELEASE); }
    FakeObjects(const FakeObjects&) = delete;
    FakeObjects& operator=(const FakeObjects&) = delete;

    static constexpr std::uint32_t kHelper = 0x1100, kOther = 0x1200, kStray = 0x1300;

    std::uintptr_t Base() const { return reinterpret_cast<std::uintptr_t>(base_); }
    void At(std::uint32_t rva) { at_ = rva; }
    void Emit(std::initializer_list<std::uint8_t> b) {
        for (const std::uint8_t x : b) base_[at_++] = x;
    }
    void Call(std::uint32_t rva) {
        Emit({0xE8});
        Put(at_, rva - (at_ + 4));
        at_ += 4;
    }
    void CallThrough(std::uintptr_t slot) {
        Emit({0xFF, 0x15});
        Put(at_, static_cast<std::uint32_t>(slot));
        at_ += 4;
    }
    // The crosshair's call: push ignoreToo, ignore, exclude, include, the
    // segment and the result, get the test's instance, call through the import.
    void Trace(std::uint32_t include, bool excludeInRegister = false) {
        Emit({0x6A, 0x00});  // push 0
        Emit({0x6A, 0x00});  // push 0
        if (excludeInRegister) Emit({0x50});  // push eax
        else Emit({0x6A, 0x00});              // push 0
        Emit({0x68});                         // push include
        Put(at_, include);
        at_ += 4;
        Emit({0x8D, 0x4C, 0x24, 0x48});  // lea ecx, [esp + 48h]
        Emit({0x51});                    // push ecx
        Emit({0x8D, 0x54, 0x24, 0x28});  // lea edx, [esp + 28h]
        Emit({0x52});                    // push edx
        CallThrough(instance_);
        Emit({0x8B, 0xC8});  // mov ecx, eax
        CallThrough(find_);
    }
    std::optional<mx::trace_groups::Groups> Find(std::string& why) const { return mx::trace_groups::Find(Base(), why); }

private:
    static constexpr std::uint32_t kSize = 0x4000;
    void Put(std::uint32_t rva, std::uint32_t v) { std::memcpy(base_ + rva, &v, 4); }
    std::uint8_t* base_ = nullptr;
    std::uint32_t at_ = 0;
    std::uintptr_t find_ = 0, instance_ = 0;
};

void TheCrosshairTraceIsReadFromItsUpdate() {
    std::string why;
    {
        FakeObjects f;
        f.Trace(0x2A0), f.Emit({0xC3});
        f.At(FakeObjects::kStray), f.Trace(0x10), f.Emit({0xC3});
        const auto g = f.Find(why);
        CHECK(g && g->include == 0x2A0 && g->exclude == 0);
    }
    {
        // A group pushed from a register is not read as a value.
        FakeObjects f;
        f.Trace(0x2A0, true), f.Emit({0xC3});
        CHECK(!f.Find(why));
    }
    {
        // Another call's pushes are not taken as the trace's.
        FakeObjects f;
        f.Emit({0x6A, 0x00});                    // push 0
        f.Emit({0x6A, 0x00});                    // push 0
        f.Emit({0x6A, 0x00});                    // push 0
        f.Emit({0x68, 0xA0, 0x02, 0x00, 0x00});  // push 2A0h
        f.Call(FakeObjects::kStray);
        f.Emit({0x51});  // push ecx
        f.Emit({0x52});  // push edx
        f.CallThrough(f.Base() + 0x2060), f.Emit({0xC3});
        CHECK(!f.Find(why));
    }
    {
        // Two traces in what the update calls, with different groups.
        FakeObjects f;
        f.Trace(0x2A0), f.Emit({0xC3});
        f.At(FakeObjects::kOther), f.Trace(0x1), f.Emit({0xC3});
        CHECK(!f.Find(why));
    }
    {
        // A jump back into the pushes from after the call: another path's arguments.
        FakeObjects f;
        f.Emit({0x90});
        f.Trace(0x2A0);
        // The trace is 35 bytes from 0x1101; the jmp's 2 bytes end at 0x1126.
        f.Emit({0xEB, static_cast<std::uint8_t>(0x1103 - 0x1126)});  // jmp to the second push
        f.Emit({0xC3});
        CHECK(!f.Find(why));
    }
    {
        // Only a function the update does not reach traces.
        FakeObjects f;
        f.Emit({0xC3});
        f.At(FakeObjects::kStray), f.Trace(0x2A0), f.Emit({0xC3});
        CHECK(!f.Find(why));
    }
}

// MAXFX_GAME_OBJECTS_DLL names Max Payne 2's X_GameObjectsMFC.dll: the
// crosshair's trace is found in it, with the groups the lean used to be given
// as numbers (include 0x408, exclude 0, Steam build of 2026-11-17).
void TheCrosshairTraceGroupsAreRead() {
    const char* path = std::getenv("MAXFX_GAME_OBJECTS_DLL");
    if (!path || !*path) {
        std::printf("No DLL named in MAXFX_GAME_OBJECTS_DLL: the crosshair trace's groups were not read.\n");
        return;
    }
    try {
        const std::uintptr_t base = MapDll(path);
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
        std::string why;
        const auto groups = uht::maxfx::trace_groups::Find(base, why);
        CHECK(groups.has_value());
        if (!groups) {
            std::printf("%s: %s\n", path, why.c_str());
            return;
        }
        std::printf("%s: PE timestamp 0x%08lX, the crosshair traces groups 0x%X less 0x%X\n", path, nt->FileHeader.TimeDateStamp, groups->include,
                    groups->exclude);
        CHECK(groups->include == 0x408 && groups->exclude == 0);
    } catch (const std::exception& e) {
        CHECK(false);
        std::printf("TheCrosshairTraceGroupsAreRead: %s\n", e.what());
    }
}

}  // namespace

int main() {
    uht::test::Run("TheIdentityCameraLooksDownTheSharedX", [] { TheIdentityCameraLooksDownTheSharedX(); });
    uht::test::Run("TurningRightIsPositiveYawAndLookingUpPositivePitch", [] { TurningRightIsPositiveYawAndLookingUpPositivePitch(); });
    uht::test::Run("AnyViewComesBackAsItWent", [] { AnyViewComesBackAsItWent(); });
    uht::test::Run("AMirroredOrScaledMatrixIsToldApart", [] { AMirroredOrScaledMatrixIsToldApart(); });
    uht::test::Run("RowsCompareAndCopyOneRowAtATime", [] { RowsCompareAndCopyOneRowAtATime(); });
    uht::test::Run("OffsetsAreReadFromTheInstructionsThatUseThem", [] { OffsetsAreReadFromTheInstructionsThatUseThem(); });
    uht::test::Run("TheWideningFieldsAreReadFromTheCameraCode", [] { TheWideningFieldsAreReadFromTheCameraCode(); });
    uht::test::Run("GateFunctionsAreStaticBools", [] { GateFunctionsAreStaticBools(); });
    uht::test::Run("InstalledBuilds", [] { InstalledBuilds(); });
    uht::test::Run("TheCrosshairTraceIsReadFromItsUpdate", [] { TheCrosshairTraceIsReadFromItsUpdate(); });
    uht::test::Run("TheCrosshairTraceGroupsAreRead", [] { TheCrosshairTraceGroupsAreRead(); });
    return uht::test::Tally();
}
