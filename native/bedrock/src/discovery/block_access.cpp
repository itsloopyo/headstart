// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "block_access.h"

#include <algorithm>
#include <cstdint>

#include "cameraunlock/logging/file_log.h"
#include "code_bytes.h"
#include "code_contract.h"

namespace uht::bedrock::discovery {
namespace {

// Each function is found by a short run of its own bytes and then matched over
// its opening, with the security cookie, branch and call displacements masked.

// movsx ecx,word [rcx+0x3a]: the build height check on the BlockPos's y. The
// contract runs on through the sub-chunk's block storage at +0x30, which is
// what tells the main layer's getter from the extra layer's (+0x38). Masked
// too: the vtable slot it gets the chunk through and the chunk's sub-chunk
// vector, begin and end, all of which move between builds.
constexpr unsigned char kGetBlockAnchor[] = {0x0F, 0xBF, 0x49, 0x3A};
const AnchoredContract kGetBlock{"BlockSource::getBlock", kGetBlockAnchor, sizeof(kGetBlockAnchor), 0x1B,
                         {0xAC, 0xc56c9aaa92b462c8ULL,
                          {{0x0C, 4}, {0x23, 4}, {0x2F, 4}, {0x4F, 4}, {0x5D, 4}, {0x7E, 4}, {0x85, 4}}}};

// mov rdx,[r8+0x80]: the block's shape list, whose boxes the function folds
// into one AABB before moving it to the BlockPos.
constexpr unsigned char kShapeAnchor[] = {0x49, 0x8B, 0x90, 0x80, 0x00, 0x00, 0x00};
const AnchoredContract kBaseShape{"BlockLegacy::getCollisionShape", kShapeAnchor, sizeof(kShapeAnchor), 0x2D,
                          {0x60, 0xdca4e14ac1049f97ULL, {{0x21, 4}, {0x39, 4}, {0x42, 4}, {0x51, 4}, {0x58, 4}}}};

}  // namespace

bool DecodeBlockRead(const unsigned char* code, std::size_t available, std::size_t at, std::uint32_t& disp) {
    if (at < available && code[at] == 0x90) ++at;
    // REX.W with any REX.R, 8B, ModRM mod 01 rm rax, a positive disp8.
    if (at + 4 > available || (code[at] & 0xFB) != 0x48 || code[at + 1] != 0x8B || (code[at + 2] & 0xC7) != 0x40 ||
        code[at + 3] == 0 || code[at + 3] >= 0x80) {
        return false;
    }
    disp = code[at + 3];
    return true;
}

std::uint32_t FindBlockLegacy(const ModuleImage& image, std::uint32_t getBlock, const HitEvidence& hits) {
    const unsigned char* const text = image.Base + image.TextRva;
    std::uint32_t found = 0;
    std::size_t callers = 0;
    bool disagree = false;
    ForEachByte(text, 0, image.TextSize, kCallRel32Length, kCallRel32, [&](std::size_t i) {
        // Widened, so a displacement reaching below the image cannot wrap onto getBlock.
        if (disagree || static_cast<std::int64_t>(image.TextRva) + static_cast<std::int64_t>(i) + kCallRel32Length +
                                ReadInt32(text + i + 1) !=
                            getBlock) {
            return;
        }
        std::uint32_t disp = 0;
        if (!DecodeBlockRead(text, image.TextSize, i + kCallRel32Length, disp)) return;
        if (found != 0 && disp != found) {
            cameraunlock::logging::Line("  getBlock's callers read the Block at +0x%X and at +0x%X; not guessing.",
                                        found, disp);
            disagree = true;
            return;
        }
        found = disp;
        ++callers;
    });
    if (disagree) return 0;
    if (found == 0) {
        cameraunlock::logging::Line("  no caller of getBlock reads the Block it returns straight after the call.");
        return 0;
    }
    if (!hits.Layout) {
        cameraunlock::logging::Line("  getBlock's callers read the Block at +0x%X, but with no HitResult layout "
                                    "there is no hit result block lookup to check it against; not guessing.",
                                    found);
        return 0;
    }
    const HitLayout& layout = *hits.Layout;
    // The hit result getter is known only by its vtable slot at level time, so
    // a lookup counts when a caller of the same slot also clears the kind.
    const auto clearsKind = [&](std::uint32_t slot) {
        return std::any_of(hits.Uses.begin(), hits.Uses.end(), [&](const HitUse& use) {
            return use.Slot == slot && use.Use == HitUse::What::Kind && use.Field == layout.Kind &&
                   static_cast<std::int32_t>(use.Value) == layout.Nothing;
        });
    };
    std::size_t lookups = 0;
    for (const HitUse& use : hits.Uses) {
        if (use.Use != HitUse::What::Block || use.Field != layout.Block || !clearsKind(use.Slot)) continue;
        if (use.Value != found) {
            cameraunlock::logging::Line("  getBlock's callers read the Block at +0x%X, a hit result's block lookup "
                                        "at +0x%X; not guessing.",
                                        found, use.Value);
            return 0;
        }
        ++lookups;
    }
    if (lookups == 0) {
        cameraunlock::logging::Line("  getBlock's callers read the Block at +0x%X, but no hit result block lookup "
                                    "reads it to check against; not guessing.",
                                    found);
        return 0;
    }
    cameraunlock::logging::Line("  a Block keeps its BlockLegacy at +0x%X, by %zu getBlock callers and %zu hit "
                                "result block lookups.",
                                found, callers, lookups);
    return found;
}

bool ResolveBlockAccess(const ModuleImage& image, const HitEvidence& hits, BlockAccess& out) {
    out.GetBlock = FindUnique(image, kGetBlock).value_or(0);
    out.BaseCollisionShape = FindUnique(image, kBaseShape).value_or(0);
    if (out.GetBlock != 0) out.BlockLegacy = FindBlockLegacy(image, out.GetBlock, hits);
    return out.Complete();
}

}  // namespace uht::bedrock::discovery
