// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "idtech_swf_flat.h"

#include <algorithm>
#include <cstdio>
#include <utility>

namespace uht::idtech::swf {

namespace {

std::string Hex(std::uintptr_t v) {
    char buf[24];
    std::snprintf(buf, sizeof buf, "0x%llx", static_cast<unsigned long long>(v));
    return buf;
}

}  // namespace

bool FlatEntriesUnder(const cameraunlock::memory::Memory& mem, const FlatLayout& l, std::uintptr_t swf, std::uintptr_t sprite, std::vector<std::uintptr_t>& out,
                      FlatList& from, std::string& why) {
    out.clear();
    const auto at = [](std::uintptr_t base, std::int32_t offset) { return base + static_cast<std::uintptr_t>(offset); };
    const std::uintptr_t main = mem.Ptr(at(swf, l.mainSprite));
    const std::uintptr_t root = main ? mem.Ptr(at(main, l.rootData)) : 0;
    std::uintptr_t flat = 0;
    std::int32_t flatCount = 0;
    const std::uintptr_t flatList = root ? at(root, l.flatList) : 0;
    if (!root || !mem.Get(at(flatList, l.listData), flat) || !mem.Get(at(flatList, l.listNum), flatCount) || !flat || flatCount <= 0) {
        why = "the SWF " + Hex(swf) + " has no flat transform list that reads (main sprite " + Hex(main) + ", tree " + Hex(root) + ")";
        return false;
    }
    from = {flatList, flat};
    std::vector<std::pair<std::uintptr_t, int>> todo{{sprite, 0}};
    while (!todo.empty()) {
        const auto [s, depth] = todo.back();
        todo.pop_back();
        std::uintptr_t list = 0;
        std::int32_t count = 0;
        const std::uintptr_t display = at(s, l.displayList);
        if (!mem.Get(at(display, l.listData), list) || !mem.Get(at(display, l.listNum), count) || count < 0 || (count > 0 && !list)) {
            why = "the display list of sprite " + Hex(s) + " does not read";
            return false;
        }
        for (std::int32_t i = 0; i < count; ++i) {
            const std::uintptr_t entry = list + static_cast<std::uintptr_t>(i) * static_cast<std::uintptr_t>(l.entrySize);
            std::int32_t index = 0;
            std::uintptr_t child = 0;
            if (!mem.Get(at(entry, l.entryFlat), index) || !mem.Get(at(entry, l.entrySprite), child)) {
                why = "display entry " + std::to_string(i) + " of sprite " + Hex(s) + " does not read";
                return false;
            }
            if (index < 0 || index >= flatCount) {
                why = "display entry " + std::to_string(i) + " of sprite " + Hex(s) + " names flat transform " + std::to_string(index) +
                      " of " + std::to_string(flatCount);
                return false;
            }
            if (out.size() == kMaxFlatEntries) {
                why = "sprite " + Hex(sprite) + " holds more than " + std::to_string(kMaxFlatEntries) + " entries";
                return false;
            }
            out.push_back(flat + static_cast<std::uintptr_t>(index) * static_cast<std::uintptr_t>(l.flatSize));
            if (!child) continue;
            if (depth + 1 > kMaxFlatDepth) {
                why = "sprite " + Hex(sprite) + " nests deeper than " + std::to_string(kMaxFlatDepth);
                return false;
            }
            todo.push_back({child, depth + 1});
        }
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return true;
}

}  // namespace uht::idtech::swf
