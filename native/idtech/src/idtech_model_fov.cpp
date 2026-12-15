// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "idtech_model_fov.h"

#include <cstdio>
#include <optional>

namespace uht::idtech::model_fov {
namespace {

Pair& At(std::uintptr_t view, std::int32_t offset) { return *reinterpret_cast<Pair*>(view + static_cast<std::uintptr_t>(offset)); }

std::optional<std::int32_t> FloatPair(const idt::TypeInfo& types, const char* x, const char* y) {
    const idt::Field* fx = types.FindField("renderView_t", x);
    const idt::Field* fy = types.FindField("renderView_t", y);
    if (!fx || !fy || fx->type != "float" || fy->type != "float" || !fx->declarator.empty() || !fy->declarator.empty() ||
        fy->offset != fx->offset + 4)
        return std::nullopt;
    return fx->offset;
}

}  // namespace

std::string Layout::Describe() const {
    std::string out;
    for (std::size_t i = 0; i < count; ++i) {
        char buf[16];
        std::snprintf(buf, sizeof buf, "%s+0x%x", i ? ", " : "", static_cast<unsigned>(pairs[i]));
        out += buf;
    }
    return out;
}

Layout Find(const idt::TypeInfo& types) {
    Layout l;
    const std::optional<std::int32_t> world = FloatPair(types, "fov_x", "fov_y");
    if (!world) return l;
    l.world = *world;
    if (const auto weapon = FloatPair(types, "weaponFOVX", "weaponFOVY")) l.pairs[l.count++] = *weapon;
    if (const auto second = FloatPair(types, "customFOV2X", "customFOV2Y")) l.pairs[l.count++] = *second;
    return l;
}

Saved DrawAtWorlds(std::uintptr_t view, const Layout& l) {
    Saved saved{};
    for (std::size_t i = 0; i < l.count; ++i) {
        saved[i] = At(view, l.pairs[i]);
        At(view, l.pairs[i]) = At(view, l.world);
    }
    return saved;
}

void PutBack(std::uintptr_t view, const Layout& l, const Saved& saved) {
    for (std::size_t i = 0; i < l.count; ++i) At(view, l.pairs[i]) = saved[i];
}

}  // namespace uht::idtech::model_fov
