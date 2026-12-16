// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include <cameraunlock/memory/memory_view.h>

// DOOM Eternal flattens its Flash transforms: idSWF::RenderSprite draws each
// shape and text of a sprite with the global matrix of the entry its display
// entry's flatIndex names in the tree's flat transform list, not with the
// render state it is handed, so moving that state's matrix moves nothing.
// Read in DOOMEternalx64vk.exe 1.0.56.0: the child draw (0x183d840) takes
// [[[swf + mainspriteInstance] + rootData] + flatTransformList] and indexes it
// with swfDisplayEntry_t.flatIndex, and a child sprite is drawn through
// RenderSprite again. A sprite is moved by shifting the global translation of
// every entry under it for the length of its draw.
namespace uht::idtech::swf {

// Whether a [reticle] sprites entry is the sprite named `sprite`. "file.swf:name" is that sprite
// of that SWF only, for a name several HUD files use; `file` gives the SWF's name, asked for
// only once the sprite's own name fits.
template <typename File>
bool EntryNames(std::string_view entry, std::string_view sprite, const File& file) {
    const std::size_t colon = entry.rfind(':');
    if (colon == std::string_view::npos) return entry == sprite;
    return entry.substr(colon + 1) == sprite && entry.substr(0, colon) == file();
}

// Where it is all read, from the type tables.
struct FlatLayout {
    std::int32_t mainSprite = 0;   // idSWF.mainspriteInstance
    std::int32_t rootData = 0;     // idSWFSpriteInstance.rootData
    std::int32_t flatList = 0;     // idSWFSpriteInstance::treeRootData.flatTransformList, an idList
    std::int32_t flatSize = 0;     // sizeof(swfFlatTransformEntry_t)
    std::int32_t flatTx = 0;       // swfFlatTransformEntry_t.global plus swfMatrix_t.tx
    std::int32_t flatTy = 0;       // swfFlatTransformEntry_t.global plus swfMatrix_t.ty
    std::int32_t displayList = 0;  // idSWFSpriteInstance.displayList, an idList
    std::int32_t entrySize = 0;    // sizeof(swfDisplayEntry_t)
    std::int32_t entryFlat = 0;    // swfDisplayEntry_t.flatIndex
    std::int32_t entrySprite = 0;  // swfDisplayEntry_t.spriteInstance
    std::int32_t listData = 0;     // an idList's storage pointer (idt::ListLayoutOf)
    std::int32_t listNum = 0;      // an idList's count
};

// More than any HUD sprite holds; a walk past it is reading something else.
constexpr int kMaxFlatDepth = 32;
constexpr std::size_t kMaxFlatEntries = 4096;

// The flat transform list the entries were taken from: where the tree holds
// the idList, and its storage pointer then.
struct FlatList {
    std::uintptr_t at = 0;
    std::uintptr_t list = 0;
};

// The flat transform entries every shape, text and sprite under `sprite` is
// drawn with, in `out`, each once, in address order. False with `why` when the
// tree does not read or holds an index outside the flat list.
bool FlatEntriesUnder(const cameraunlock::memory::Memory& mem, const FlatLayout& l, std::uintptr_t swf, std::uintptr_t sprite, std::vector<std::uintptr_t>& out,
                      FlatList& from, std::string& why);

// Each entry's global translation moved by (dx, dy), with the two values it
// had in `was`.
inline void ShiftFlat(const std::uintptr_t* entries, std::size_t n, const FlatLayout& l, float dx, float dy, float* was) {
    for (std::size_t i = 0; i < n; ++i) {
        float* tx = reinterpret_cast<float*>(entries[i] + static_cast<std::uintptr_t>(l.flatTx));
        float* ty = reinterpret_cast<float*>(entries[i] + static_cast<std::uintptr_t>(l.flatTy));
        was[2 * i] = *tx;
        was[2 * i + 1] = *ty;
        *tx = was[2 * i] + dx;
        *ty = was[2 * i + 1] + dy;
    }
}

// Where the list the entries were in is now: the tree's pointer and count
// read after the draw.
struct FlatNow {
    std::uintptr_t list = 0;
    std::int32_t count = 0;
};

// Whether entries taken from `from` are in the list `now` holds, at the same
// indices: false when the list is gone or shorter than the last of them.
inline bool FlatStillHolds(const std::uintptr_t* entries, std::size_t n, const FlatLayout& l, const FlatList& from, const FlatNow& now) {
    if (!now.list || now.count <= 0) return false;
    for (std::size_t i = 0; i < n; ++i)
        if ((entries[i] - from.list) / static_cast<std::uintptr_t>(l.flatSize) >= static_cast<std::uintptr_t>(now.count)) return false;
    return true;
}

// Put back what ShiftFlat moved, leaving any value the game wrote meanwhile.
// The list may have been moved during the draw (`now.list` is not
// `from.list`), with the shifted values copied along; they are put back where
// the same entries are now. Only call when FlatStillHolds.
inline void RestoreFlat(const std::uintptr_t* entries, std::size_t n, const FlatLayout& l, const FlatList& from, const FlatNow& now, float dx,
                        float dy, const float* was) {
    for (std::size_t i = 0; i < n; ++i) {
        const std::uintptr_t entry = entries[i] - from.list + now.list;
        float* tx = reinterpret_cast<float*>(entry + static_cast<std::uintptr_t>(l.flatTx));
        float* ty = reinterpret_cast<float*>(entry + static_cast<std::uintptr_t>(l.flatTy));
        if (*tx == was[2 * i] + dx) *tx = was[2 * i];
        if (*ty == was[2 * i + 1] + dy) *ty = was[2 * i + 1];
    }
}

}  // namespace uht::idtech::swf
