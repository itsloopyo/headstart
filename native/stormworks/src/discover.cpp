// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "discover.h"

#include <Windows.h>

#include <algorithm>
#include <cstring>
#include <initializer_list>
#include <vector>

namespace uht::stormworks::found {

namespace {

// A byte pattern: -1 matches any byte.
using Pattern = std::vector<int>;

struct Span {
    std::size_t start = 0, end = 0;  // offsets into the image
};

std::vector<Span> CodeSections(const Image& image) {
    std::vector<Span> out;
    if (image.size < sizeof(IMAGE_DOS_HEADER)) return out;
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(image.base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || static_cast<std::size_t>(dos->e_lfanew) + sizeof(IMAGE_NT_HEADERS64) > image.size) return out;
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(image.base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64) return out;
    const IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt);
    if (reinterpret_cast<const std::uint8_t*>(s + nt->FileHeader.NumberOfSections) > image.base + image.size) return out;
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++s) {
        if (!(s->Characteristics & IMAGE_SCN_MEM_EXECUTE)) continue;
        const std::size_t start = s->VirtualAddress;
        const std::size_t end = std::min<std::size_t>(start + s->Misc.VirtualSize, image.size);
        if (start < end) out.push_back({start, end});
    }
    return out;
}

bool MatchAt(const Image& image, std::size_t at, const Pattern& p) {
    for (std::size_t i = 0; i < p.size(); ++i)
        if (p[i] >= 0 && image.base[at + i] != static_cast<std::uint8_t>(p[i])) return false;
    return true;
}

// Every offset in [start, end) where `p` matches.
std::vector<std::size_t> Matches(const Image& image, Span within, const Pattern& p) {
    std::vector<std::size_t> out;
    if (within.end < within.start + p.size()) return out;
    for (std::size_t at = within.start; at + p.size() <= within.end; ++at)
        if (MatchAt(image, at, p)) out.push_back(at);
    return out;
}

std::uint32_t U32(const Image& image, std::size_t at) {
    std::uint32_t v;
    std::memcpy(&v, image.base + at, sizeof v);
    return v;
}

// The builder's prologue, up to and including its read of the FOV and the
// multiply that halves it, with the camera moved into RBX between the two.
// The frame sizes, the FOV field and the constant's displacement are left
// open; the rest is the same in the Steam builds of 2026-09-04 and
// 2026-11-05.
const Pattern kPrologue = {0x48, 0x8B, 0xC4, 0x55, 0x53, 0x57, 0x48, 0x8D, 0x68, -1,   0x48, 0x81, 0xEC, -1,   -1,   -1,   -1,
                           0xF3, 0x0F, 0x10, 0x82, -1,   -1,   -1,   -1,   0x48, 0x8B, 0xDA, 0xF3, 0x0F, 0x59, 0x05};
constexpr std::size_t kPrologueFov = 21;

// The reads below, searched for in the builder's first kBodyBytes. Each is
// one instruction on a field of the camera (RBX) and the instruction after
// it, which keeps it from matching a read of another field.
constexpr std::size_t kBodyBytes = 0x600;

// The near clip's read, then forward's x two instructions on.
const Pattern kNearForward = {0xF3, 0x0F, 0x10, 0x8B, -1, -1, -1, -1, 0x48, 0x8D, 0x4C, 0x24, -1, 0xF3, 0x44, 0x0F, 0x10, 0xA3, -1, -1, -1, -1};
// The position's x as a double at a one-byte displacement, then the far clip.
const Pattern kPositionFar = {0xF2, 0x44, 0x0F, 0x10, 0x5B, -1, 0xF3, 0x44, 0x0F, 0x10, 0x83, -1, -1, -1, -1};
// Right's x and y, then the sign flip for the left plane.
const Pattern kRight = {0xF3, 0x0F, 0x10, 0x83, -1, -1, -1, -1, 0xF3, 0x0F, 0x10, 0x8B, -1, -1, -1, -1, 0x0F, 0x57, 0xC6};
// Up's x, then both registers widened to doubles.
const Pattern kUp = {0xF3, 0x0F, 0x10, 0x8B, -1, -1, -1, -1, 0x0F, 0x5A, 0xC9, 0x0F, 0x5A, 0xC0};

// The one match of `p` in the builder's body, or nothing with `why` set.
std::optional<std::size_t> One(const Image& image, Span body, const Pattern& p, const char* what, std::string& why) {
    const std::vector<std::size_t> m = Matches(image, body, p);
    if (m.size() == 1) return m.front();
    why = std::string("the frustum builder's read of ") + what + (m.empty() ? " was not found" : " was found more than once");
    return std::nullopt;
}

// A field offset as the instructions give it: inside the camera object.
bool Plausible(std::uint32_t offset) { return offset < 0x1000; }

}  // namespace

std::uint32_t CameraFields::End() const {
    return std::max({position + 24, forward + 12, up + 12, right + 12, nearClip + 4, farClip + 4, fov + 4});
}

std::optional<FrustumBuilder> FindFrustumBuilder(const Image& image, std::string& why) {
    const std::vector<Span> code = CodeSections(image);
    if (code.empty()) {
        why = "the game's image has no x64 code section to read";
        return std::nullopt;
    }
    std::vector<std::size_t> starts;
    for (const Span& s : code)
        for (std::size_t at : Matches(image, s, kPrologue)) starts.push_back(at);
    if (starts.size() != 1) {
        why = starts.empty() ? "the frustum builder's prologue was not found in the game's code"
                             : "the frustum builder's prologue was found " + std::to_string(starts.size()) + " times in the game's code";
        return std::nullopt;
    }
    const std::size_t start = starts.front();
    const auto in = std::find_if(code.begin(), code.end(), [&](const Span& s) { return start >= s.start && start < s.end; });
    const Span body{start, std::min(start + kBodyBytes, in->end)};

    FrustumBuilder out;
    out.rva = static_cast<std::uint32_t>(start);
    out.camera.fov = U32(image, start + kPrologueFov);
    const auto nearForward = One(image, body, kNearForward, "the near clip and forward", why);
    const auto positionFar = One(image, body, kPositionFar, "the position and the far clip", why);
    const auto right = One(image, body, kRight, "the right axis", why);
    const auto up = One(image, body, kUp, "the up axis", why);
    if (!nearForward || !positionFar || !right || !up) return std::nullopt;
    out.camera.nearClip = U32(image, *nearForward + 4);
    out.camera.forward = U32(image, *nearForward + kNearForward.size() - 4);
    // A signed one-byte displacement: one past 0x7f reads in front of the camera.
    if (image.base[*positionFar + 5] >= 0x80) {
        why = "the frustum builder reads the camera's position at a negative displacement";
        return std::nullopt;
    }
    out.camera.position = image.base[*positionFar + 5];
    out.camera.farClip = U32(image, *positionFar + kPositionFar.size() - 4);
    out.camera.right = U32(image, *right + 4);
    out.camera.up = U32(image, *up + 4);

    const CameraFields& c = out.camera;
    if (U32(image, *right + 12) != c.right + 4) {
        why = "the frustum builder's second read of the right axis is not its y";
        return std::nullopt;
    }
    for (std::uint32_t f : {c.position, c.forward, c.up, c.right, c.nearClip, c.farClip, c.fov})
        if (!Plausible(f)) {
            why = "a camera field the frustum builder reads lies past 0x1000 into the camera";
            return std::nullopt;
        }
    if (c.forward == c.up || c.forward == c.right || c.up == c.right) {
        why = "the frustum builder reads two of the camera's axes from one place";
        return std::nullopt;
    }
    return out;
}

std::optional<std::size_t> FlatThunkSlot(const std::uint8_t* code, std::size_t size) {
    const auto at = [&](std::size_t i, std::initializer_list<std::uint8_t> bytes) {
        return i + bytes.size() <= size && std::equal(bytes.begin(), bytes.end(), code + i);
    };
    if (!at(0, {0x48, 0x8B, 0x01})) return std::nullopt;
    // The ModRM byte after the opcode: mod 00 (no displacement), 01 (one
    // signed byte) or 10 (four), on [rax].
    std::size_t i = 3;
    std::uint8_t modrm = 0;
    bool viaR10 = false;
    if (at(i, {0x48, 0xFF}) && i + 2 < size && (code[i + 2] & 0x3F) == 0x20) {
        modrm = code[i + 2];
        i += 3;
    } else if (at(i, {0x4C, 0x8B}) && i + 2 < size && (code[i + 2] & 0x3F) == 0x10) {
        modrm = code[i + 2];
        i += 3;
        viaR10 = true;
    } else {
        return std::nullopt;
    }
    std::int64_t disp = 0;
    switch (modrm >> 6) {
        case 0: break;
        case 1:
            if (i + 1 > size) return std::nullopt;
            disp = static_cast<std::int8_t>(code[i]);
            i += 1;
            break;
        case 2: {
            if (i + 4 > size) return std::nullopt;
            std::int32_t d;
            std::memcpy(&d, code + i, sizeof d);
            disp = d;
            i += 4;
            break;
        }
        default: return std::nullopt;
    }
    if (viaR10 && !at(i, {0x49, 0xFF, 0xE2})) return std::nullopt;
    if (disp < 0 || disp % 8 != 0) return std::nullopt;
    return static_cast<std::size_t>(disp / 8);
}

}  // namespace uht::stormworks::found
