// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "sight.h"

#include <algorithm>
#include <cstring>
#include <iterator>
#include <map>
#include <set>
#include <vector>

namespace uht::saber::gs {
namespace {

using namespace x64;

constexpr int kRcx = 1;
constexpr unsigned char kLoad = 0x10, kAdd = 0x58, kMultiply = 0x59, kSubtract = 0x5c, kDivide = 0x5e;
// Of a camera: where it is, and the last of what turns the world its way.
constexpr unsigned kEye = 0x30, kTurnEnd = 0x6c;

using Uses = std::map<unsigned char, std::vector<unsigned>>;  // by operation, the camera's floats in the order they are used

Uses UsesOf(const Function& f) {
    Uses uses;
    for (const auto& [at, i] : f.code)
        if (i.h.opcode == 0x0f && i.h.p_rep == 0xf3 && (i.h.flags & F_MODRM) && i.h.modrm_mod != 3 && i.Base() == kRcx && i.Disp() >= 0)
            uses[i.h.opcode2].push_back(static_cast<unsigned>(i.Disp()));
    return uses;
}

std::vector<unsigned> Past(const std::vector<unsigned>& all, unsigned end) {
    std::vector<unsigned> past;
    std::ranges::copy_if(all, std::back_inserter(past), [&](unsigned v) { return v >= end; });
    return past;
}

bool Has(const std::vector<unsigned>& all, unsigned one) { return std::ranges::find(all, one) != all.end(); }

// Takes the camera's place off the point, turns it, and then brings it from the window on the near plane to the screen.
bool PutsOnScreen(const Function& f, SightCode& out) {
    if (!f.complete) return false;
    Uses u = UsesOf(f);
    const auto off = u[kSubtract], scale = Past(u[kMultiply], kTurnEnd), add = Past(u[kAdd], kTurnEnd), load = Past(u[kLoad], kTurnEnd);
    const auto window = Past(off, kTurnEnd);
    if (!Has(off, kEye) || !Has(off, kEye + 4) || !Has(off, kEye + 8) || window.size() != 1 || scale.size() != 2 || add.size() != 3 || load.size() != 6) return false;
    out.nearPlane = load[0], out.left = window[0], out.bottom = load[1], out.tall = add[0], out.scaleX = scale[0], out.scaleY = scale[1];
    out.width = load[2], out.height = load[4];
    // Where the screen begins, each added once and then looked at again.
    return load[3] == add[1] && load[5] == add[2];
}

// The other way round: it takes where the screen begins off, and adds where the window does.
bool ComesFromScreen(const Function& f, const SightCode& code) {
    if (!f.complete) return false;
    Uses u = UsesOf(f);
    return Has(u[kDivide], code.scaleX) && Has(u[kDivide], code.scaleY) && Has(u[kAdd], code.left) && Has(u[kAdd], code.bottom) && Has(u[kAdd], code.height) &&
           Has(u[kLoad], code.nearPlane) && Past(u[kSubtract], kTurnEnd).size() == 1;
}

}  // namespace

bool DiscoverSight(ImageView view, SightCode& result) {
    result = {};
    try {
        const Image image(view);
        const auto each = [&](unsigned least, unsigned most, const auto& sign, const auto& is) {
            std::set<unsigned> found;
            for (const auto& [root, ranges] : image.Functions()) {
                if (ranges.size() != 1 || ranges[0].end - ranges[0].begin < least || ranges[0].end - ranges[0].begin > most) continue;
                const std::uint8_t *const from = image.Bytes() + ranges[0].begin, *const to = image.Bytes() + ranges[0].end;
                if (sign(from, to) && is(image.Code(root))) found.insert(root);
            }
            return found;
        };
        // subss xmm, [rcx + eye]
        const auto takesEye = [](const std::uint8_t* from, const std::uint8_t* to) {
            for (; from + 5 <= to; ++from)
                if (from[0] == 0xf3 && from[1] == 0x0f && from[2] == kSubtract && (from[3] & 0xc7) == 0x41 && from[4] == kEye) return true;
            return false;
        };
        SightCode out, tried;
        const auto put = each(0xc0, 0x300, takesEye, [&](const Function& f) { return PutsOnScreen(f, tried) && (out = tried, true); });
        if (put.size() != 1) throw Rejected(put.empty() ? "what puts a place on the screen was not found" : "what puts a place on the screen is ambiguous");
        out.toScreen = *put.begin();
        const auto window = [&](const std::uint8_t* from, const std::uint8_t* to) {
            std::uint8_t wanted[4];
            std::memcpy(wanted, &out.left, sizeof wanted);
            return std::search(from, to, std::begin(wanted), std::end(wanted)) != to;
        };
        const auto back = each(0x80, 0x300, window, [&](const Function& f) { return ComesFromScreen(f, out); });
        if (back.size() != 2) throw Rejected("what finds a place under the screen was found " + std::to_string(back.size()) + " times");
        std::ranges::copy(back, out.fromScreen.begin());
        result = out;
        return true;
    } catch (const Rejected& e) {
        result = {};
        result.error = e.what();
        return false;
    }
}

void LookThrough(std::uint8_t* camera, const SightCode& code, const vr::Edges& edges) {
    const auto read = [&](unsigned at) {
        float v;
        std::memcpy(&v, camera + at, sizeof v);
        return v;
    };
    const auto write = [&](unsigned at, float v) { std::memcpy(camera + at, &v, sizeof v); };
    const float away = read(code.nearPlane), across = (edges.right - edges.left) * away, tall = (edges.up - edges.down) * away;
    write(code.left, edges.left * away), write(code.bottom, edges.down * away), write(code.tall, tall);
    write(code.scaleX, read(code.width) / across), write(code.scaleY, read(code.height) / tall);
}

}  // namespace uht::saber::gs
