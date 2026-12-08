// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "hud_panel.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>

namespace uht::source {

PaintShift ShiftTo(double x, double y, int width, int height) {
    return {static_cast<int>(std::lround(x - width / 2.0)), static_cast<int>(std::lround(y - height / 2.0))};
}

std::optional<PanelRect> GrownToScreen(const PanelRect& panel, int screenWide, int screenTall) {
    const PanelRect grown{panel.x, panel.y, (std::max)(panel.wide, screenWide - panel.x), (std::max)(panel.tall, screenTall - panel.y)};
    if (grown.wide == panel.wide && grown.tall == panel.tall) return std::nullopt;
    return grown;
}

std::vector<std::int32_t> FieldGetters(const Image& image, const std::vector<Va>& methods) {
#ifdef _WIN64
    constexpr std::size_t kRex = 1;  // REX.W
#else
    constexpr std::size_t kRex = 0;
#endif
    std::vector<std::int32_t> out;
    for (const Va m : methods) {
        if (!image.InCode(m) || !image.InImage(m, static_cast<std::uint32_t>(kRex + 7))) continue;
        const auto* b = static_cast<const std::uint8_t*>(image.Ptr(m));
        if (kRex && b[0] != 0x48) continue;
        const std::uint8_t* op = b + kRex;
        // mov eax/rax, [ecx/rcx + disp8] or [ecx/rcx + disp32], then ret.
        std::int32_t field = 0;
        if (op[0] != 0x8B) continue;
        if (op[1] == 0x41 && op[3] == 0xC3) {
            field = static_cast<std::int8_t>(op[2]);
        } else if (op[1] == 0x81 && op[6] == 0xC3) {
            std::memcpy(&field, op + 2, sizeof(field));
        } else {
            continue;
        }
        if (std::find(out.begin(), out.end(), field) == out.end()) out.push_back(field);
    }
    return out;
}

HeldVPanel VPanelOf(const void* panel, const std::vector<std::int32_t>& fields, const std::set<Va>& vpanelVtables, std::string& why) {
    std::map<Va, std::int32_t> found;
    for (const std::int32_t field : fields) {
        const auto* at = static_cast<const std::uint8_t*>(panel) + field;
        if (field < 0 || !Readable(at, sizeof(Va))) continue;
        Va held = 0;
        std::memcpy(&held, at, sizeof(held));
        const auto* object = reinterpret_cast<const Va*>(held);
        if (!held || !Readable(object, sizeof(Va) * (1 + kVPanelFieldsSearched)) || !vpanelVtables.count(object[0])) continue;
        for (std::size_t i = 1; i <= kVPanelFieldsSearched; ++i)
            if (object[i] == reinterpret_cast<Va>(panel)) found.emplace(held, field);
    }
    if (found.size() == 1) return {found.begin()->first, found.begin()->second};
    why = found.empty() ? "none of the " + std::to_string(fields.size()) + " fields its getters return holds a VPanel that holds it back"
                        : std::to_string(found.size()) + " of the fields its getters return hold a VPanel that holds it back, not one";
    return {};
}

}  // namespace uht::source
