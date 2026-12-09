// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "layout_resolver.h"

#include <windows.h>

#include <cstring>
#include <optional>
#include <vector>

#include "cameraunlock/logging/file_log.h"
#include "cameraunlock/memory/safe_memory.h"
#include "code_bytes.h"
#include "image_scan.h"

namespace uht::bedrock::discovery {
namespace {


// The first two integer argument registers. The client instance is loaded
// straight into one of them on its way to the getter.
constexpr unsigned kRcx = 1;
constexpr unsigned kRdx = 2;
// The frame register, which locals are read through.
constexpr unsigned kRbp = 5;

// The most a CameraComponent is taken to hold when its size was not read.
constexpr std::uint32_t kMaxComponentBytes = 0x400;

// How far into the function the prologue may park `this`.
constexpr std::uint32_t kPrologueWindow = 0x60;

// The half-angle the projection multiplies the field of view by before taking
// its tangent. Matching the constant is what identifies which of the four
// floats read together is the field of view.
constexpr float kHalfAngle = 0.5f;

// How far past the tangent call the aspect ratio's multiply may sit.
constexpr std::uint32_t kMaxCallToScale = 0x30;

bool IsRex(unsigned char b) { return b >= 0x40 && b <= 0x4F; }
bool IsRexW(unsigned char b) { return IsRex(b) && (b & 0x08) != 0; }

// REX.R and REX.B each supply the high bit of a register number, so a register
// is four bits wide and xmm10 is not xmm2 with a prefix ignored.
unsigned RexR(unsigned char b) { return IsRex(b) ? (b >> 2) & 1 : 0; }
unsigned RexB(unsigned char b) { return IsRex(b) ? b & 1 : 0; }

// A [base + displacement] operand. Every read this file matches takes that
// form, so the SIB, rip-relative and register-direct encodings are rejected
// rather than decoded: matching them would mean reading a displacement that is
// not a struct offset.
struct MemOperand {
    unsigned Reg;
    unsigned Base;
    std::int32_t Displacement;
    std::uint32_t Length;  // ModRM byte through the end of the operand
};

bool DecodeMemOperand(const unsigned char* modrm, unsigned rexR, unsigned rexB, MemOperand& out) {
    const unsigned mod = modrm[0] >> 6;
    const unsigned rm = modrm[0] & 7;
    if (mod == 3 || rm == 4 || (mod == 0 && rm == 5)) {
        return false;
    }
    out.Reg = ((modrm[0] >> 3) & 7) | (rexR << 3);
    out.Base = rm | (rexB << 3);
    if (mod == 0) {
        out.Displacement = 0;
        out.Length = 1;
    } else if (mod == 1) {
        out.Displacement = static_cast<std::int8_t>(modrm[1]);
        out.Length = 2;
    } else {
        std::memcpy(&out.Displacement, modrm + 1, sizeof(std::int32_t));
        out.Length = 5;
    }
    return true;
}

// One field read, and where the instruction after it starts. The follow-on
// address is what lets the projection reads be told apart by what is done with
// them rather than by which offset they happen to carry.
struct Access {
    std::uint32_t Site;
    std::int32_t Displacement;
    unsigned Reg;
    unsigned Base;
    std::uint32_t Next;
};

// F3 [REX] 0F 10 /r - movss xmm, [base + disp], or with F2, movsd (two floats).
bool MatchScalarLoad(const unsigned char* base, std::uint32_t rva, unsigned char mandatory,
                     Access& out) {
    const unsigned char* const p = base + rva;
    if (p[0] != mandatory) {
        return false;
    }
    const unsigned prefix = IsRex(p[1]) ? 1u : 0u;
    const unsigned char rex = prefix ? p[1] : 0;
    const unsigned char* const opcode = p + 1 + prefix;
    if (opcode[0] != 0x0F || opcode[1] != 0x10) {
        return false;
    }
    MemOperand mem;
    if (!DecodeMemOperand(opcode + 2, RexR(rex), RexB(rex), mem)) {
        return false;
    }
    out = {rva, mem.Displacement, mem.Reg, mem.Base, rva + 3 + prefix + mem.Length};
    return true;
}

// REX.W 8D /r - lea r64, [base + disp]
bool MatchLea(const unsigned char* base, std::uint32_t rva, Access& out) {
    const unsigned char* const p = base + rva;
    if (!IsRexW(p[0]) || p[1] != 0x8D) {
        return false;
    }
    MemOperand mem;
    if (!DecodeMemOperand(p + 2, RexR(p[0]), RexB(p[0]), mem)) {
        return false;
    }
    out = {rva, mem.Displacement, mem.Reg, mem.Base, rva + 2 + mem.Length};
    return true;
}

// REX.W 8B /r - mov r64, [base + disp]
bool MatchMovLoad(const unsigned char* base, std::uint32_t rva, Access& out) {
    const unsigned char* const p = base + rva;
    if (!IsRexW(p[0]) || p[1] != 0x8B) {
        return false;
    }
    MemOperand mem;
    if (!DecodeMemOperand(p + 2, RexR(p[0]), RexB(p[0]), mem)) {
        return false;
    }
    out = {rva, mem.Displacement, mem.Reg, mem.Base, rva + 2 + mem.Length};
    return true;
}

// The register the prologue parks `this` in, which is where the client
// instance is loaded from. Callers that never move it keep it in rcx.
unsigned FindThisRegister(const ModuleImage& image, const FunctionBounds& bounds) {
    const unsigned char* const base = image.Base;
    const std::uint32_t limit =
        bounds.End < bounds.Begin + kPrologueWindow ? bounds.End : bounds.Begin + kPrologueWindow;
    for (std::uint32_t rva = bounds.Begin; rva + 3 <= limit; ++rva) {
        const unsigned char* const p = base + rva;
        // REX.W 89 /r with a register destination - mov r64, rcx.
        if (!IsRexW(p[0]) || p[1] != 0x89 || (p[2] & 0xC0) != 0xC0) {
            continue;
        }
        if ((((p[2] >> 3) & 7) | (RexR(p[0]) << 3)) != kRcx) {
            continue;
        }
        return (p[2] & 7) | (RexB(p[0]) << 3);
    }
    return kRcx;
}

// The client instance's offset within LevelRendererPlayer: a pointer member
// loaded out of `this` into an argument register and handed straight to a
// call. setupCamera does this twice, at both of the points it needs the
// camera, and the two must agree - a build where they do not is one where this
// rule no longer identifies the member.
std::uint32_t FindClientInstanceOffset(const ModuleImage& image, const FunctionBounds& bounds,
                                       unsigned thisRegister) {
    const unsigned char* const base = image.Base;
    std::uint32_t found = 0;
    unsigned sites = 0;

    for (std::uint32_t rva = bounds.Begin; rva + 12 <= bounds.End; ++rva) {
        Access access;
        if (!MatchMovLoad(base, rva, access) || access.Base != thisRegister ||
            (access.Reg != kRcx && access.Reg != kRdx)) {
            continue;
        }
        if (base[access.Next] != kCallRel32) {
            continue;
        }
        if (found != 0 && found != static_cast<std::uint32_t>(access.Displacement)) {
            cameraunlock::logging::Line(
                "  the renderer's client instance is loaded from two different offsets; not "
                "guessing.");
            return 0;
        }
        found = static_cast<std::uint32_t>(access.Displacement);
        ++sites;
    }

    if (found != 0) {
        cameraunlock::logging::Line(
            "  client instance at renderer +0x%X, from %u call site%s.", found, sites,
            sites == 1 ? "" : "s that agree");
    }
    return found;
}

// Every float, float pair and address the function takes off a register, in
// address order.
struct Accesses {
    std::vector<Access> Floats;
    std::vector<Access> Pairs;
    std::vector<Access> Addresses;
};

Accesses CollectAccesses(const ModuleImage& image, const FunctionBounds& bounds) {
    Accesses out;
    for (std::uint32_t rva = bounds.Begin; rva + 8 <= bounds.End; ++rva) {
        Access access;
        if (MatchScalarLoad(image.Base, rva, 0xF3, access)) out.Floats.push_back(access);
        if (MatchScalarLoad(image.Base, rva, 0xF2, access)) out.Pairs.push_back(access);
        if (MatchLea(image.Base, rva, access)) out.Addresses.push_back(access);
    }
    return out;
}

void KeepBase(std::vector<Access>& accesses, unsigned base) {
    std::erase_if(accesses, [base](const Access& access) { return access.Base != base; });
}

// The orientation quaternion: the lowest offset whose four float lanes are all
// read, singly or (since 1.26) a pair at a time with movsd. Reading all four is
// what separates the pose from the loose floats beside it. The projection block
// (near, aspect, fov, far) is read whole as well, so a block holding either
// projection input is not the pose.
std::uint32_t FindOrientation(const std::vector<Access>& floats, const std::vector<Access>& pairs,
                              std::uint32_t aspect, std::uint32_t fov) {
    const auto read = [&](std::int32_t offset) {
        for (std::size_t j = 0; j < floats.size(); ++j) {
            if (floats[j].Displacement == offset) return true;
        }
        for (std::size_t j = 0; j < pairs.size(); ++j) {
            const std::int32_t d = pairs[j].Displacement;
            if (d == offset || d + 4 == offset) return true;
        }
        return false;
    };
    const auto inBlock = [](std::uint32_t field, std::uint32_t start) {
        return field >= start && field < start + 16;
    };
    std::uint32_t found = 0;
    const auto consider = [&](std::int32_t candidate) {
        if (candidate <= 0 || !read(candidate + 4) || !read(candidate + 8) || !read(candidate + 12)) {
            return;
        }
        const auto offset = static_cast<std::uint32_t>(candidate);
        if (inBlock(aspect, offset) || inBlock(fov, offset)) {
            return;
        }
        if (found == 0 || offset < found) {
            found = offset;
        }
    };
    for (std::size_t i = 0; i < floats.size(); ++i) consider(floats[i].Displacement);
    for (std::size_t i = 0; i < pairs.size(); ++i) consider(pairs[i].Displacement);
    return found;
}

// F3 [REX] 0F 59 /r with a rip-relative operand - mulss xmm, [rip + disp32].
// Returns the constant's address and where the instruction ends.
bool MatchMulssRipConstant(const unsigned char* base, std::uint32_t rva, unsigned reg,
                           std::uint32_t& constantOut, std::uint32_t& nextOut) {
    const unsigned char* const p = base + rva;
    if (p[0] != 0xF3) {
        return false;
    }
    const unsigned prefix = IsRex(p[1]) ? 1u : 0u;
    const unsigned char rex = prefix ? p[1] : 0;
    const unsigned char* const opcode = p + 1 + prefix;
    if (opcode[0] != 0x0F || opcode[1] != 0x59 || (opcode[2] & 0xC7) != 0x05) {
        return false;
    }
    if ((((opcode[2] >> 3) & 7) | (RexR(rex) << 3)) != reg) {
        return false;
    }
    std::int32_t displacement = 0;
    std::memcpy(&displacement, opcode + 3, sizeof(displacement));
    nextOut = rva + 3 + prefix + 5;
    constantOut = static_cast<std::uint32_t>(nextOut + displacement);
    return true;
}

// F3 [REX] 0F 59 /r between two registers - mulss xmmDest, xmmSource.
bool MatchMulssRegisters(const unsigned char* base, std::uint32_t rva, unsigned& destOut,
                         unsigned& sourceOut) {
    const unsigned char* const p = base + rva;
    if (p[0] != 0xF3) {
        return false;
    }
    const unsigned prefix = IsRex(p[1]) ? 1u : 0u;
    const unsigned char rex = prefix ? p[1] : 0;
    const unsigned char* const opcode = p + 1 + prefix;
    if (opcode[0] != 0x0F || opcode[1] != 0x59 || (opcode[2] & 0xC0) != 0xC0) {
        return false;
    }
    destOut = ((opcode[2] >> 3) & 7) | (RexR(rex) << 3);
    sourceOut = (opcode[2] & 7) | (RexB(rex) << 3);
    return true;
}

// Where setupCamera keeps the CameraComponent and the two projection inputs in
// it, told apart by what the code does with them rather than by where they sit.
struct Projection {
    unsigned Component;
    std::uint32_t Aspect;
    std::uint32_t Fov;

    bool operator==(const Projection&) const = default;
};

// setupCamera builds the projection as 1/(aspect * tan(fov/2)) and 1/tan(fov/2),
// so the field of view is the float halved and handed to the tangent, and the
// aspect ratio is the float that tangent's result is then multiplied by. The
// four floats read in that block are otherwise indistinguishable: two of them
// are the near and far planes, read the same way, one instruction apart. The
// register all of them are read through holds the component.
//
// This is how the component is found, not by how its address is computed: that
// turns on the component's size, so an update that adds a field to it changes
// the instructions.
//
// The half-angle constant is checked rather than assumed, because it is what
// makes "this float is an angle" evidence instead of a guess. Nothing when no
// read is one, or when two are and differ.
std::optional<Projection> FindProjection(const ModuleImage& image, const FunctionBounds& bounds,
                                         const std::vector<Access>& floats) {
    const unsigned char* const base = image.Base;
    std::optional<Projection> found;

    for (const Access& fov : floats) {
        std::uint32_t constant = 0;
        std::uint32_t afterMultiply = 0;
        if (!MatchMulssRipConstant(base, fov.Next, fov.Reg, constant, afterMultiply)) {
            continue;
        }
        if (constant < image.RdataRva ||
            constant + sizeof(float) > image.RdataRva + image.RdataSize) {
            continue;
        }
        float half = 0.0f;
        std::memcpy(&half, base + constant, sizeof(half));
        if (half != kHalfAngle) {
            continue;
        }
        // call qword ptr [rip + disp32] - the tangent, reached through the
        // import table, so there is no name to match and the surrounding
        // arithmetic is the identification.
        if (base[afterMultiply] != 0xFF || base[afterMultiply + 1] != 0x15) {
            continue;
        }

        const std::uint32_t limit = afterMultiply + 6 + kMaxCallToScale;
        for (std::uint32_t rva = afterMultiply + 6; rva + 5 <= bounds.End && rva < limit; ++rva) {
            unsigned dest = 0;
            unsigned source = 0;
            if (!MatchMulssRegisters(base, rva, dest, source) || source != fov.Reg) {
                continue;
            }
            // The aspect ratio is whatever was last loaded into the register
            // the tangent is being scaled into.
            const Access* aspect = nullptr;
            for (const Access& candidate : floats) {
                if (candidate.Reg == dest && candidate.Site < rva) aspect = &candidate;
            }
            if (aspect == nullptr || aspect->Base != fov.Base) {
                break;
            }
            const Projection read{fov.Base, static_cast<std::uint32_t>(aspect->Displacement),
                                  static_cast<std::uint32_t>(fov.Displacement)};
            if (found && !(*found == read)) {
                cameraunlock::logging::Line("  setupCamera builds two projections; not guessing.");
                return std::nullopt;
            }
            found = read;
            break;
        }
    }
    return found;
}

bool Resolve(const ModuleImage& image, std::uint32_t cameraSetupRva, std::uint32_t componentBytes,
                   ResolvedLayout& out) {
    FunctionBounds bounds;
    if (!FunctionContaining(image, cameraSetupRva, bounds)) {
        cameraunlock::logging::Line("  setupCamera has no .pdata entry; cannot read its code.");
        return false;
    }

    const unsigned thisRegister = FindThisRegister(image, bounds);
    out.ClientInstance = FindClientInstanceOffset(image, bounds, thisRegister);

    Accesses accesses = CollectAccesses(image, bounds);
    const std::optional<Projection> projection = FindProjection(image, bounds, accesses.Floats);
    if (!projection) {
        cameraunlock::logging::Line(
            "  setupCamera's projection does not read as one field of view halved, its tangent taken and scaled by "
            "an aspect ratio beside it; nothing read.");
        return false;
    }
    if (projection->Component == kRbp || projection->Component == thisRegister) {
        cameraunlock::logging::Line("  setupCamera's projection is read off its frame or the renderer, not the camera component.");
        return false;
    }
    out.AspectRatio = projection->Aspect;
    out.FieldOfView = projection->Fov;
    KeepBase(accesses.Floats, projection->Component);
    KeepBase(accesses.Pairs, projection->Component);
    KeepBase(accesses.Addresses, projection->Component);
    out.Orientation = FindOrientation(accesses.Floats, accesses.Pairs, out.AspectRatio, out.FieldOfView);

    // The post-view transform is the only field setupCamera takes the ADDRESS
    // of, because it is the only one handed to the matrix helpers rather than
    // loaded. More than one would mean that is no longer true.
    if (accesses.Addresses.size() == 1) {
        out.PostViewTransform = static_cast<std::uint32_t>(accesses.Addresses.front().Displacement);
    } else if (accesses.Addresses.size() > 1) {
        cameraunlock::logging::Line(
            "  setupCamera takes the address of %zu camera fields; expected exactly one.",
            accesses.Addresses.size());
    }

    cameraunlock::logging::Line(
        "  camera layout: clientInstance=0x%X orientation=0x%X aspect=0x%X fov=0x%X "
        "postViewTransform=0x%X",
        out.ClientInstance, out.Orientation, out.AspectRatio, out.FieldOfView,
        out.PostViewTransform);
    if (!out.Complete()) {
        return false;
    }
    // A negative displacement reads as a huge offset here.
    const std::uint64_t limit = componentBytes != 0 ? componentBytes : kMaxComponentBytes;
    const auto fits = [limit](std::uint32_t offset, std::uint64_t bytes) { return offset + bytes <= limit; };
    if (!fits(out.Orientation, 16) || !fits(out.AspectRatio, 4) || !fits(out.FieldOfView, 4) ||
        !fits(out.PostViewTransform, 64)) {
        cameraunlock::logging::Line("  a camera field runs past the component's %llu bytes; not guessing.",
                                    static_cast<unsigned long long>(limit));
        return false;
    }
    return true;
}

}  // namespace

bool ResolveLayout(const ModuleImage& image, std::uint32_t cameraSetupRva, std::uint32_t componentBytes,
                   ResolvedLayout& out) {
    cameraunlock::logging::Line("Recovering the camera layout from setupCamera...");
    ResolvedLayout resolved;
    bool ok = false;
    // The walk reads .pdata and instruction bytes the loader owns. A fault
    // there means the image is not the shape this reads, which is a reason to
    // leave the game unmodified rather than to take the process down.
    __try {
        ok = Resolve(image, cameraSetupRva, componentBytes, resolved);
    } __except (cameraunlock::memory::MemoryFaultFilter(GetExceptionInformation())) {
        cameraunlock::logging::Line("  faulted while reading setupCamera.");
        return false;
    }
    if (!ok) {
        return false;
    }
    out = resolved;
    return true;
}

}  // namespace uht::bedrock::discovery
