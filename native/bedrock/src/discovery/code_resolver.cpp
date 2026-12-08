// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "code_resolver.h"

#include <windows.h>

#include <cstring>
#include <vector>

#include "cameraunlock/logging/file_log.h"
#include "cameraunlock/memory/safe_memory.h"
#include "code_bytes.h"
#include "component_hashes.h"
#include "image_scan.h"

namespace uht::bedrock::discovery {
namespace {


// InGamePlayScreen::_renderLevelPrep, spelled exactly as Bedrock's assert
// macros bake __FUNCSIG__ into .rdata. This is the one address found purely by
// name, and everything else hangs off it.
//
// The string is matched whole and must be NUL-terminated and NUL-preceded, so a
// longer signature that merely contains this one cannot answer for it.
constexpr char kRenderLevelPrepSignature[] =
    "virtual void __cdecl InGamePlayScreen::_renderLevelPrep(ScreenContext &, LevelRenderer &, "
    "Actor &)";

// kRenderCameraComponentHash is what makes the render camera's getter
// findable, as kCameraComponentHash tells the camera functions apart from the
// rest of the binary. There are several functions that
// return "a CameraComponent"; only one looks the component up on the entity
// tagged as the RENDER camera, and that is the one setupCamera agrees with.
// Getting this wrong does not fail loudly: an earlier rule picked a getter that
// resolves a different camera entity, so the mod wrote a real transform into a
// real component every frame, the crosshair moved with it, and the view did not
// budge.
// The inner accessor walks the registry and returns the component, so it stays
// small. Its callers are wrappers.
constexpr std::uint32_t kMaxAccessorSize = 0x200;

// The crosshair pair, found together by the shape below. The renderer packs a
// hardcoded 16x16 into the rect it is about to blit, then hands that rect to
// the blit as its fourth argument:
//
//   movabs rax, 0x1000000010     48 B8 10 00 00 00 10 00 00 00
//   mov    [rbp + D], rax        48 89 85 <D>       ; rect.width / rect.height
//   ...
//   lea    r9,  [rbp + D-8]      4C 8D 8D <D-8>     ; &rect, fourth argument
//   call   <blit>                E8 <rel32>
//
// Both halves are needed: eleven functions in this image carry the constant,
// and it is the rect's USE that picks the renderer out of them. r9 is the
// fourth integer argument in the x64 calling convention, so that half does not
// depend on how the compiler allocated anything.
constexpr unsigned char kMovabs16x16[] = {0x48, 0xB8, 0x10, 0x00, 0x00, 0x00,
                                          0x10, 0x00, 0x00, 0x00};
constexpr unsigned char kMovRbpRax[] = {0x48, 0x89, 0x85};
constexpr unsigned char kLeaR9Rbp[] = {0x4C, 0x8D, 0x8D};

// The renderer sets up the other three arguments between the lea and the call,
// which is four or five instructions.
constexpr std::uint32_t kMaxLeaToCall = 0x30;

// Where rect.x sits relative to the packed width/height the movabs stores.
constexpr std::int32_t kRectOriginFromExtent = 8;

// A function that at least one of the scans flagged. Only a few hundred of the
// image's 900k functions ever land here.
struct Flagged {
    std::uint32_t Begin;
    std::uint32_t End;
    bool HasHash;
    bool HasRenderHash;
};

// REX.W-prefixed lea/mov whose ModRM selects [rip + disp32]. This is how
// Bedrock reaches every string and static it references.
bool IsRipRelativeLoad(const unsigned char* p) {
    return p[0] >= 0x48 && p[0] <= 0x4F && (p[1] == 0x8D || p[1] == 0x8B) &&
           (p[2] & 0xC7) == 0x05;
}

const unsigned char* FindBytes(const unsigned char* haystack, std::size_t haystackSize,
                               const void* needle, std::size_t needleSize) {
    if (needleSize == 0 || haystackSize < needleSize) {
        return nullptr;
    }
    const auto first = *static_cast<const unsigned char*>(needle);
    const unsigned char* cursor = haystack;
    std::size_t remaining = haystackSize - needleSize + 1;
    while (remaining > 0) {
        const auto hit = static_cast<const unsigned char*>(std::memchr(cursor, first, remaining));
        if (hit == nullptr) {
            return nullptr;
        }
        if (std::memcmp(hit, needle, needleSize) == 0) {
            return hit;
        }
        remaining -= static_cast<std::size_t>(hit - cursor) + 1;
        cursor = hit + 1;
    }
    return nullptr;
}

// Every .rdata address a reference to the signature could point at: the string
// itself, and any assert descriptor {const char* file, const char* funcsig}
// holding it.
//
// The descriptor indirection is not an optimisation. Virtual functions load the
// descriptor's address and never the string's, so a scan that only followed
// direct references would miss _renderLevelPrep entirely.
std::vector<std::uint32_t> SignatureTargets(const ModuleImage& image) {
    std::vector<std::uint32_t> targets;

    const unsigned char* const rdata = image.Base + image.RdataRva;
    const std::size_t length = std::strlen(kRenderLevelPrepSignature);

    const unsigned char* found = nullptr;
    std::size_t searched = 0;
    while (searched < image.RdataSize) {
        const unsigned char* const hit =
            FindBytes(rdata + searched, image.RdataSize - searched, kRenderLevelPrepSignature,
                      length);
        if (hit == nullptr) {
            break;
        }
        searched = static_cast<std::size_t>(hit - rdata) + 1;
        const bool startsHere = hit == rdata || hit[-1] == 0;
        const bool endsHere = hit + length < rdata + image.RdataSize && hit[length] == 0;
        if (!startsHere || !endsHere) {
            continue;
        }
        if (found != nullptr) {
            cameraunlock::logging::Line(
                "  the _renderLevelPrep signature appears more than once; not guessing.");
            return {};
        }
        found = hit;
    }
    if (found == nullptr) {
        return {};
    }

    const auto stringRva = static_cast<std::uint32_t>(found - image.Base);
    targets.push_back(stringRva);

    // The descriptor holds absolute addresses, which the loader has already
    // relocated, so what sits in memory is the string's runtime address.
    const auto stringAddress = image.Loaded + stringRva;
    for (std::size_t offset = 8; offset + 8 <= image.RdataSize; offset += 8) {
        std::uintptr_t candidate = 0;
        std::memcpy(&candidate, rdata + offset, sizeof(candidate));
        if (candidate != stringAddress) {
            continue;
        }
        // The slot before it is the __FILE__ pointer. Requiring it to point
        // into .rdata is what separates a descriptor from an ordinary pointer
        // table that happens to mention the string.
        std::uintptr_t file = 0;
        std::memcpy(&file, rdata + offset - 8, sizeof(file));
        const auto fileRva = static_cast<std::uintptr_t>(file - image.Loaded);
        if (fileRva >= image.RdataRva && fileRva < image.RdataRva + image.RdataSize) {
            targets.push_back(static_cast<std::uint32_t>(image.RdataRva + offset - 8));
        }
    }
    return targets;
}

bool IsTarget(const std::vector<std::uint32_t>& targets, std::uint32_t rva) {
    for (const std::uint32_t target : targets) {
        if (target == rva) {
            return true;
        }
    }
    return false;
}

Flagged* FlaggedFor(std::vector<Flagged>& flagged, const ModuleImage& image, std::uint32_t rva) {
    FunctionBounds bounds;
    if (!FunctionContaining(image, rva, bounds)) {
        return nullptr;
    }
    for (Flagged& entry : flagged) {
        if (entry.Begin == bounds.Begin) {
            return &entry;
        }
    }
    flagged.push_back({bounds.Begin, bounds.End, false, false});
    return &flagged.back();
}

// Does this function index an element of sizeof(MinecraftCamera::CameraComponent),
// as `camera` builds it? Used to confirm the getter, never to find it.
//
// Matched without pinning registers. The 20260806 build wrote 0x120 as
// `lea rax, [rdx + rdx*8]` / `shl eax, 5` and 20260812 writes the same thing as
// `lea rdi, [rcx + rcx*8]` / `shl edi, 5`; a byte pattern taken from one of
// them silently fails on the other, and picks a different function instead.
bool ComputesComponentStride(const ModuleImage& image, const FunctionBounds& bounds, const LeaShift& camera) {
    const unsigned char* const base = image.Base;
    bool sawLea = false;
    bool sawShift = false;

    for (std::uint32_t rva = bounds.Begin; rva + 4 <= bounds.End; ++rva) {
        const unsigned char* const p = base + rva;

        // lea r64, [rX + rX*s]: REX.W, 8D, ModRM(mod=00, rm=100 -> SIB),
        // SIB(scale, index == base).
        if (p[0] >= 0x48 && p[0] <= 0x4F && p[1] == 0x8D && (p[2] & 0xC7) == 0x04) {
            const unsigned char sib = p[3];
            if (static_cast<unsigned>(sib >> 6) == camera.SibScale && ((sib >> 3) & 7) == (sib & 7)) {
                sawLea = true;
            }
        }

        // shl r32, n: C1 /4 ib with a register operand.
        if (p[0] == 0xC1 && (p[1] & 0xC0) == 0xC0 && (p[1] & 0x38) == 0x20 &&
            p[2] == static_cast<unsigned char>(camera.Shift)) {
            sawShift = true;
        }
    }
    return sawLea && sawShift;
}

// One pass over .text answering all three questions at once. .text is 240 MB
// here, so a second pass is a second few hundred milliseconds of startup.
void ScanText(const ModuleImage& image, const std::vector<std::uint32_t>& targets,
              std::vector<std::uint32_t>& referencingOut, std::vector<Flagged>& flaggedOut,
              std::vector<std::uint32_t>& rectHitsOut) {
    const unsigned char* const text = image.Base + image.TextRva;
    std::vector<std::uint32_t> hashHits;
    std::vector<std::uint32_t> renderHashHits;
    std::vector<std::uint32_t> referenceHits;

    // Every candidate is discriminated by its first byte before anything wider
    // is loaded. At 240 MB the difference between one byte compare and three
    // unaligned loads per position is most of this function's cost.
    constexpr auto kHashFirstByte = static_cast<unsigned char>(kCameraComponentHash & 0xFF);
    constexpr auto kRenderHashFirstByte =
        static_cast<unsigned char>(kRenderCameraComponentHash & 0xFF);

    for (std::uint32_t i = 0; i + sizeof(kMovabs16x16) <= image.TextSize; ++i) {
        const unsigned char* const p = text + i;
        const unsigned char lead = p[0];

        if (lead == kHashFirstByte || lead == kRenderHashFirstByte) {
            std::uint32_t immediate = 0;
            std::memcpy(&immediate, p, sizeof(immediate));
            if (immediate == kCameraComponentHash) {
                hashHits.push_back(image.TextRva + i);
            } else if (immediate == kRenderCameraComponentHash) {
                renderHashHits.push_back(image.TextRva + i);
            }
            continue;
        }

        if (lead < 0x48 || lead > 0x4F) {
            continue;
        }

        if (IsRipRelativeLoad(p)) {
            const auto target = static_cast<std::uint32_t>(image.TextRva + i + 7 + ReadInt32(p + 3));
            if (IsTarget(targets, target)) {
                referenceHits.push_back(image.TextRva + i);
            }
        }

        if (lead == kMovabs16x16[0] &&
            std::memcmp(p, kMovabs16x16, sizeof(kMovabs16x16)) == 0) {
            rectHitsOut.push_back(image.TextRva + i);
        }
    }

    // Attributing hits to functions is a binary search each, so it is done here
    // on a few hundred hits rather than inside the loop on 240 million bytes.
    for (const std::uint32_t hit : hashHits) {
        if (Flagged* const entry = FlaggedFor(flaggedOut, image, hit)) {
            entry->HasHash = true;
        }
    }
    for (const std::uint32_t hit : renderHashHits) {
        if (Flagged* const entry = FlaggedFor(flaggedOut, image, hit)) {
            entry->HasRenderHash = true;
        }
    }
    for (const std::uint32_t hit : referenceHits) {
        FunctionBounds bounds;
        if (!FunctionContaining(image, hit, bounds)) {
            continue;
        }
        bool seen = false;
        for (const std::uint32_t existing : referencingOut) {
            seen = seen || existing == bounds.Begin;
        }
        if (!seen) {
            referencingOut.push_back(bounds.Begin);
        }
    }
}

const Flagged* FindFlagged(const std::vector<Flagged>& flagged, std::uint32_t begin) {
    for (const Flagged& entry : flagged) {
        if (entry.Begin == begin) {
            return &entry;
        }
    }
    return nullptr;
}

// setupCamera is the first thing _renderLevelPrep does with the camera, and the
// earliest function it calls that carries the CameraComponent type hash.
std::uint32_t FindCameraSetup(const ModuleImage& image, std::uint32_t renderLevelPrep,
                              const std::vector<Flagged>& flagged) {
    FunctionBounds bounds;
    if (!FunctionContaining(image, renderLevelPrep, bounds)) {
        return 0;
    }
    const unsigned char* const base = image.Base;
    for (std::uint32_t rva = bounds.Begin; rva + kCallRel32Length <= bounds.End; ++rva) {
        if (base[rva] != kCallRel32) {
            continue;
        }
        const std::uint32_t target = CallRel32Target(base + rva, rva);
        const Flagged* const entry = FindFlagged(flagged, target);
        if (entry != nullptr && entry->HasHash) {
            cameraunlock::logging::Line("  setupCamera called from _renderLevelPrep+0x%X.",
                                        rva - bounds.Begin);
            return target;
        }
    }
    return 0;
}

// The one function that looks a CameraComponent up on the entity tagged as the
// RENDER camera: it carries both type hashes and indexes a CameraComponent.
// It takes the registry, so the mod cannot call it directly.
std::uint32_t FindRenderCameraAccessor(const ModuleImage& image, const std::vector<Flagged>& flagged,
                                       const LeaShift& camera) {
    std::uint32_t found = 0;
    for (const Flagged& entry : flagged) {
        if (!entry.HasHash || !entry.HasRenderHash ||
            entry.End - entry.Begin >= kMaxAccessorSize) {
            continue;
        }
        const FunctionBounds bounds{entry.Begin, entry.End};
        if (!ComputesComponentStride(image, bounds, camera)) {
            continue;
        }
        if (found != 0) {
            cameraunlock::logging::Line(
                "  more than one render-camera accessor matched; not guessing.");
            return 0;
        }
        found = entry.Begin;
    }
    return found;
}

// The register a `mov r64, rax` at `p` copies the result into, or -1.
int CopiesRax(const unsigned char* p) {
    const unsigned char rex = p[0];
    if ((rex & 0xF8) != 0x48 || (p[2] & 0xC0) != 0xC0) {
        return -1;
    }
    // 8B /r: mov reg, r/m with r/m = rax.
    if (p[1] == 0x8B && (p[2] & 7) == 0 && (rex & 1) == 0) {
        return static_cast<int>(((p[2] >> 3) & 7) | ((rex & 4) ? 8u : 0u));
    }
    // 89 /r: mov r/m, reg with reg = rax.
    if (p[1] == 0x89 && ((p[2] >> 3) & 7) == 0 && (rex & 4) == 0) {
        return static_cast<int>((p[2] & 7) | ((rex & 1) ? 8u : 0u));
    }
    return -1;
}

// Whether `mov rax, reg` at `p` hands back `reg`.
bool MovesToRax(const unsigned char* p, int reg) {
    const unsigned char rex = p[0];
    if ((rex & 0xF8) != 0x48 || (p[2] & 0xC0) != 0xC0) {
        return false;
    }
    if (p[1] == 0x8B && ((p[2] >> 3) & 7) == 0 && (rex & 4) == 0) {
        return static_cast<int>((p[2] & 7) | ((rex & 1) ? 8u : 0u)) == reg;
    }
    if (p[1] == 0x89 && (p[2] & 7) == 0 && (rex & 1) == 0) {
        return static_cast<int>(((p[2] >> 3) & 7) | ((rex & 4) ? 8u : 0u)) == reg;
    }
    return false;
}

// From `p`, an epilogue: add rsp, imm and pops, then ret.
bool EpilogueFollows(const unsigned char* p, const unsigned char* end) {
    while (p < end) {
        if (p[0] == 0xC3) {
            return true;
        }
        if (p + 4 <= end && p[0] == 0x48 && p[1] == 0x83 && p[2] == 0xC4) {
            p += 4;
        } else if (p + 7 <= end && p[0] == 0x48 && p[1] == 0x81 && p[2] == 0xC4) {
            p += 7;
        } else if (p[0] >= 0x58 && p[0] <= 0x5F) {
            p += 1;
        } else if (p + 2 <= end && p[0] == 0x41 && p[1] >= 0x58 && p[1] <= 0x5F) {
            p += 2;
        } else {
            return false;
        }
    }
    return false;
}

// Whether the function returns what the call ending at `afterCall` returned:
// the result is copied into a register straight after the call (past the nop
// newer compilers leave there), and that register is moved back into rax just
// ahead of an epilogue. The getter hands the accessor's component back; the
// accessor's other caller reads two floats out of it and returns nothing.
bool ReturnsCallResult(const ModuleImage& image, const FunctionBounds& bounds, std::uint32_t afterCall) {
    const unsigned char* const base = image.Base;
    std::uint32_t at = afterCall;
    if (at < bounds.End && base[at] == 0x90) {
        ++at;
    }
    if (at + 3 > bounds.End) {
        return false;
    }
    const int reg = CopiesRax(base + at);
    if (reg <= 0) {
        return false;
    }
    for (std::uint32_t rva = at + 3; rva + 3 <= bounds.End; ++rva) {
        if (MovesToRax(base + rva, reg) && EpilogueFollows(base + rva + 3, base + bounds.End)) {
            return true;
        }
    }
    return false;
}

std::uint32_t FindRenderCameraGetter(const ModuleImage& image, std::uint32_t accessor) {
    const unsigned char* const text = image.Base + image.TextRva;
    std::uint32_t found = 0;

    bool ambiguous = false;
    ForEachByte(text, 0, image.TextSize, kCallRel32Length, kCallRel32, [&](std::size_t at) {
        const auto call = image.TextRva + static_cast<std::uint32_t>(at);
        FunctionBounds bounds;
        if (ambiguous || CallRel32Target(text + at, call) != accessor || !FunctionContaining(image, call, bounds) ||
            !ReturnsCallResult(image, bounds, call + kCallRel32Length)) {
            return;
        }
        if (found != 0 && found != bounds.Begin) {
            cameraunlock::logging::Line(
                "  more than one IClientInstance wrapper matched; not guessing.");
            ambiguous = true;
            return;
        }
        found = bounds.Begin;
    });
    return ambiguous ? 0 : found;
}

// Both crosshair addresses, or neither. Best-effort by contract: the caller
// carries on without them, and the crosshair simply stays centred.
void FindCrosshairPair(const ModuleImage& image, const std::vector<std::uint32_t>& rectHits,
                       ResolvedCode& out) {
    const unsigned char* const base = image.Base;
    std::uint32_t renderer = 0;
    std::uint32_t blit = 0;

    for (const std::uint32_t hit : rectHits) {
        const std::uint32_t store = hit + sizeof(kMovabs16x16);
        if (std::memcmp(base + store, kMovRbpRax, sizeof(kMovRbpRax)) != 0) {
            continue;
        }
        const std::int32_t rectSlot =
            ReadInt32(base + store + sizeof(kMovRbpRax)) - kRectOriginFromExtent;

        FunctionBounds bounds;
        if (!FunctionContaining(image, hit, bounds)) {
            continue;
        }

        for (std::uint32_t rva = bounds.Begin; rva + 7 <= bounds.End; ++rva) {
            if (std::memcmp(base + rva, kLeaR9Rbp, sizeof(kLeaR9Rbp)) != 0 ||
                ReadInt32(base + rva + sizeof(kLeaR9Rbp)) != rectSlot) {
                continue;
            }
            const std::uint32_t limit = rva + 7 + kMaxLeaToCall;
            for (std::uint32_t probe = rva + 7; probe + kCallRel32Length <= bounds.End && probe < limit;
                 ++probe) {
                if (base[probe] != kCallRel32) {
                    continue;
                }
                const std::uint32_t target = CallRel32Target(base + probe, probe);
                if (renderer != 0 && (renderer != bounds.Begin || blit != target)) {
                    cameraunlock::logging::Line(
                        "  more than one crosshair renderer matched; leaving it centred.");
                    return;
                }
                renderer = bounds.Begin;
                blit = target;
                break;
            }
            break;
        }
    }

    if (renderer == 0 || blit == 0) {
        return;
    }
    out.HudCursorRender = renderer;
    out.UiBlit = blit;
}

// [F3|F2] [REX] 0F 10 /r - movss (one float) or movsd (two) from [base + disp].
bool ScalarLoad(const unsigned char* p, unsigned char mandatory, unsigned& base,
                std::int32_t& displacement) {
    if (p[0] != mandatory) {
        return false;
    }
    const bool rex = p[1] >= 0x40 && p[1] <= 0x4F;
    const unsigned char* const op = p + 1 + (rex ? 1 : 0);
    if (op[0] != 0x0F || op[1] != 0x10) {
        return false;
    }
    const unsigned mod = op[2] >> 6;
    const unsigned rm = op[2] & 7;
    if (mod == 0 || mod == 3 || rm == 4) {
        return false;
    }
    base = rm | ((rex && (p[1] & 1)) ? 8u : 0u);
    if (mod == 1) {
        displacement = static_cast<std::int8_t>(op[3]);
    } else {
        std::memcpy(&displacement, op + 3, sizeof(displacement));
    }
    return true;
}

// REX.W [8B|89] /r with an [rbp + disp] operand: a 64-bit register loaded from
// or stored to a frame slot.
bool FrameSlotMove(const unsigned char* p, unsigned char opcode, unsigned& reg, std::int32_t& slot) {
    if ((p[0] & 0xF8) != 0x48 || (p[0] & 2) != 0 || (p[0] & 1) != 0 || p[1] != opcode) {
        return false;
    }
    const unsigned mod = p[2] >> 6;
    if ((p[2] & 7) != 5 || (mod != 1 && mod != 2)) {
        return false;
    }
    reg = ((p[2] >> 3) & 7) | ((p[0] & 4) ? 8u : 0u);
    if (mod == 1) {
        slot = static_cast<std::int8_t>(p[3]);
    } else {
        std::memcpy(&slot, p + 3, sizeof(slot));
    }
    return true;
}

// The renderer centres the crosshair as x = (screen - mSize.x) / 2 with the
// size of the control it is handed in r9, so mSize is the one offset it reads
// as a pair of floats, x then y: two movss or (from 1.26) one movsd, through r9,
// the register it parks r9 in, or a register reloaded from the frame slot that
// one is spilled to.
std::uint32_t FindCursorControlSize(const ModuleImage& image, std::uint32_t renderer) {
    FunctionBounds bounds;
    if (!FunctionContaining(image, renderer, bounds)) {
        return 0;
    }
    const unsigned char* const base = image.Base;
    constexpr unsigned kR9 = 9;
    constexpr std::size_t kMaxSlots = 8;
    constexpr std::size_t kMaxReads = 64;
    bool holdsOwner[16] = {};
    holdsOwner[kR9] = true;
    std::int32_t slots[kMaxSlots];
    std::size_t slotCount = 0;
    std::int32_t singles[kMaxReads];
    std::size_t singleCount = 0;
    std::int32_t pairs[kMaxReads];
    std::size_t pairCount = 0;
    for (std::uint32_t rva = bounds.Begin; rva + 8 <= bounds.End; ++rva) {
        const unsigned char* const p = base + rva;
        // mov r64, r9: REX.W with REX.R (r9 is the source), 89, register ModRM.
        if ((p[0] & 0xFC) == 0x4C && p[1] == 0x89 && (p[2] & 0xC0) == 0xC0 && ((p[2] >> 3) & 7) == 1) {
            holdsOwner[(p[2] & 7) | ((p[0] & 1) ? 8u : 0u)] = true;
            continue;
        }
        unsigned reg = 0;
        std::int32_t displacement = 0;
        if (FrameSlotMove(p, 0x89, reg, displacement) && holdsOwner[reg] && slotCount < kMaxSlots) {
            slots[slotCount++] = displacement;
            continue;
        }
        if (FrameSlotMove(p, 0x8B, reg, displacement)) {
            for (std::size_t i = 0; i < slotCount; ++i) {
                holdsOwner[reg] = holdsOwner[reg] || slots[i] == displacement;
            }
            continue;
        }
        if (ScalarLoad(p, 0xF3, reg, displacement) && holdsOwner[reg] && singleCount < kMaxReads) {
            singles[singleCount++] = displacement;
        }
        if (ScalarLoad(p, 0xF2, reg, displacement) && holdsOwner[reg] && pairCount < kMaxReads) {
            pairs[pairCount++] = displacement;
        }
    }
    for (std::size_t i = 0; i < singleCount; ++i) {
        for (std::size_t j = 0; j < singleCount; ++j) {
            if (singles[j] == singles[i] + 4 && pairCount < kMaxReads) {
                pairs[pairCount++] = singles[i];
            }
        }
    }
    std::uint32_t found = 0;
    for (std::size_t i = 0; i < pairCount; ++i) {
        if (pairs[i] <= 0) {
            continue;
        }
        if (found != 0 && found != static_cast<std::uint32_t>(pairs[i])) {
            cameraunlock::logging::Line(
                "  the crosshair renderer reads two float pairs from its control; not guessing.");
            return 0;
        }
        found = static_cast<std::uint32_t>(pairs[i]);
    }
    return found;
}

bool Resolve(const ModuleImage& image, ResolvedCode& out) {
    const std::vector<std::uint32_t> targets = SignatureTargets(image);
    if (targets.empty()) {
        cameraunlock::logging::Line(
            "  could not find InGamePlayScreen::_renderLevelPrep by name in this build.");
        return false;
    }

    std::vector<std::uint32_t> referencing;
    std::vector<Flagged> flagged;
    std::vector<std::uint32_t> rectHits;
    ScanText(image, targets, referencing, flagged, rectHits);

    if (referencing.size() != 1) {
        cameraunlock::logging::Line(
            "  %zu functions reference the _renderLevelPrep signature; expected exactly one.",
            referencing.size());
        return false;
    }
    out.RenderLevelPrep = referencing[0];
    out.CameraSetup = FindCameraSetup(image, out.RenderLevelPrep, flagged);
    if (out.CameraSetup == 0) {
        cameraunlock::logging::Line("  _renderLevelPrep calls nothing that carries CameraComponent's hash.");
        return false;
    }
    LookupRead lookup;
    if (!ReadCameraLookup(image, out.CameraSetup, lookup)) {
        return false;
    }
    const auto camera = AsLeaShift(lookup.Bytes);
    if (!camera) {
        cameraunlock::logging::Line(
            "  CameraComponent's %u bytes are not 3, 5 or 9 shifted, the lea and shl the accessor is matched by.",
            lookup.Bytes);
        return false;
    }
    out.Registry = lookup.Walk;
    out.CameraBytes = lookup.Bytes;
    out.Camera = *camera;

    const std::uint32_t accessor = FindRenderCameraAccessor(image, flagged, *camera);
    if (accessor != 0) {
        out.GetRenderCameraComponent = FindRenderCameraGetter(image, accessor);
        cameraunlock::logging::Line("  render-camera accessor at 0x%08X.", accessor);
    }
    FindCrosshairPair(image, rectHits, out);
    if (out.HudCursorRender != 0) {
        out.CursorControlSize = FindCursorControlSize(image, out.HudCursorRender);
    }

    cameraunlock::logging::Line(
        "  _renderLevelPrep=0x%08X setupCamera=0x%08X getRenderCameraComponent=0x%08X",
        out.RenderLevelPrep, out.CameraSetup, out.GetRenderCameraComponent);
    cameraunlock::logging::Line("  hudCursorRender=0x%08X uiBlit=0x%08X cursor control size at +0x%X",
                                out.HudCursorRender, out.UiBlit, out.CursorControlSize);
    return out.Complete();
}

}  // namespace

bool ResolveCode(const ModuleImage& image, ResolvedCode& out) {
    cameraunlock::logging::Line("Recovering camera addresses from the running image...");
    ResolvedCode resolved;
    bool ok = false;
    // The scan walks section headers and .pdata that the loader owns. A fault
    // there means the image is not the shape this reads, which is a reason to
    // leave the game unmodified rather than to take the process down.
    __try {
        ok = Resolve(image, resolved);
    } __except (cameraunlock::memory::MemoryFaultFilter(GetExceptionInformation())) {
        cameraunlock::logging::Line("  faulted while scanning the image.");
        return false;
    }
    if (!ok) {
        return false;
    }
    out = resolved;
    return true;
}

}  // namespace uht::bedrock::discovery
