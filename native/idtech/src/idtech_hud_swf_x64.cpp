// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <Windows.h>

#include <atomic>
#include <cmath>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "idtech_world_parts.h"
#include <cameraunlock/memory/process_memory.h>

// The Flash HUD crosshair of a 64-bit game (idtech_world.h, hud::InstallSwf).
namespace uht::idtech::world {

using namespace parts;

namespace {

namespace log = ::cameraunlock::logging;

const cameraunlock::memory::ProcessMemory g_mem;

// The profile's sprites, and the game's own idSWF::RenderSprite.
std::vector<std::string> g_sprites;
void* g_original = nullptr;

// Room for the render state copy; Wolfenstein II's swfRenderState_t is 0x68.
constexpr std::size_t kMaxSwfState = 0x100;
hud::SwfLayout g_swf;
// Set while a moved sprite draws, so a named sprite inside it is not moved
// twice, and so the one copy of its render state is free again once it is
// clear. RenderSprite draws child sprites through itself, so the copy is not
// kept on the stack of every level.
thread_local bool t_inMovedSprite = false;
alignas(16) thread_local std::uint8_t t_swfState[kMaxSwfState];
std::atomic<bool> g_swfMatched{false};
std::atomic<std::uint64_t> g_swfUnmatchedCalls{0};
// What has been said about each of the profile's sprites, by its place in
// g_sprites: kSaidDrawn, kSaidStill, kSaidMoved.
std::unique_ptr<std::atomic<std::uint8_t>[]> g_swfSaid;
constexpr std::uint8_t kSaidDrawn = 1, kSaidStill = 2, kSaidMoved = 4;

// True the first time `what` is said of `name`.
bool FirstSaid(const std::string& name, std::uint8_t what) {
    return (g_swfSaid[static_cast<std::size_t>(&name - g_sprites.data())].fetch_or(what, std::memory_order_relaxed) & what) == 0;
}

// The SWF's name.
std::string SwfFile(std::uintptr_t swf) {
    const std::uintptr_t named = g_swf.swfResource >= 0 ? g_mem.Ptr(swf + static_cast<std::uintptr_t>(g_swf.swfResource)) : swf;
    if (!named) return "an SWF with no resource";
    return g_mem.Ascii(g_mem.Ptr(named + static_cast<std::uintptr_t>(g_swf.swfName)), 256);
}

// The profile's entry for `sprite` of `swf`, or nothing when it is not one of them.
const std::string* SwfName(std::uintptr_t swf, std::uintptr_t sprite) {
    const std::string name = g_mem.Ascii(g_mem.Ptr(sprite + static_cast<std::uintptr_t>(g_swf.spriteName)), kNameMax);
    if (name.empty()) return nullptr;
    for (const std::string& s : g_sprites)
        if (swf::EntryNames(s, name, [swf] { return SwfFile(swf); })) return &s;
    return nullptr;
}

// The gui's size in the units of the sprite's matrix; false when it does not
// read, said once with what was read.
bool SwfGui(std::uintptr_t gui, float& width, float& height) {
    if (g_swf.drawSize >= 0) {
        float size[2] = {};
        const bool read = g_mem.Read(gui + static_cast<std::uintptr_t>(g_swf.drawSize), size, sizeof size);
        if (read && DrawContextSize(size[0], size[1], width, height)) return true;
        static std::atomic<bool> reported{false};
        if (!reported.exchange(true))
            log::Line("hud: the draw context 0x%llx a crosshair sprite is drawn into has no size that reads (%s: %g by %g), so it was drawn where the game put it",
                      static_cast<unsigned long long>(gui), read ? "read" : "not readable", size[0], size[1]);
        return false;
    }
    std::int32_t viewport[4] = {};
    std::uint8_t flags = 0;
    float virtualWidth = 0, virtualHeight = 0, scale[2] = {};
    const auto at = [gui](std::int32_t offset) { return gui + static_cast<std::uintptr_t>(offset); };
    const bool read = g_mem.Read(at(g_swf.guiViewport), viewport, sizeof viewport) && g_mem.Read(at(g_swf.guiUseVirtual.byte), &flags, 1) &&
                      g_mem.Read(at(g_swf.guiVirtualWidth), &virtualWidth, 4) && g_mem.Read(at(g_swf.guiVirtualHeight), &virtualHeight, 4) &&
                      g_mem.Read(at(g_swf.guiScale), scale, sizeof scale);
    if (read && SwfGuiSize((flags & g_swf.guiUseVirtual.mask) != 0, virtualWidth, virtualHeight, scale[0], scale[1], viewport, width, height))
        return true;
    static std::atomic<bool> reported{false};
    if (!reported.exchange(true))
        log::Line("hud: the gui 0x%llx a crosshair sprite is drawn into has no size that reads (%s: viewport %d %d %d %d, flags 0x%02x, virtual size %g %g, scale %g %g), so it was drawn where the game put it",
                  static_cast<unsigned long long>(gui), read ? "read" : "not readable", viewport[0], viewport[1], viewport[2], viewport[3], flags,
                  virtualWidth, virtualHeight, scale[0], scale[1]);
    return false;
}

// Where the clean aim lands less the centre, in the draw context's units;
// false when the sprite is drawn where the game put it.
bool AimShift(std::uintptr_t gui, float& width, float& height, float& dx, float& dy) {
    const AimPlace aim = AimNow();
    if (!aim.shown || GetTickCount64() - aim.at > kAimStaleMs) return false;
    if (!SwfGui(gui, width, height)) return false;
    CursorShift(aim.x, aim.y, width, height, dx, dy);
    return true;
}

// `copy` is the sprite's render state with its matrix moved to where the
// clean aim lands; false when it is drawn where the game put it.
bool PlaceSwfSprite(std::uintptr_t swf, std::uintptr_t gui, const void* state, const std::string& name, std::uint8_t* copy) {
    float width = 0, height = 0, dx = 0, dy = 0;
    if (!AimShift(gui, width, height, dx, dy)) return false;
    if (!g_mem.Read(reinterpret_cast<std::uintptr_t>(state), copy, static_cast<std::size_t>(g_swf.stateSize))) {
        static std::atomic<bool> reported{false};
        if (!reported.exchange(true)) log::Line("hud: a crosshair sprite's render state could not be read, so it was drawn where the game put it");
        return false;
    }
    float tx, ty;
    std::memcpy(&tx, copy + g_swf.stateTx, 4);
    std::memcpy(&ty, copy + g_swf.stateTy, 4);
    const bool moved = std::fabs(dx) > 0.004f * width || std::fabs(dy) > 0.004f * height;
    if (FirstSaid(name, moved ? kSaidMoved : kSaidStill))
        log::Line("hud: sprite %s of %s drawn at (%.1f, %.1f) in a %.0fx%.0f gui, moved by (%.1f, %.1f)", name.c_str(),
                  SwfFile(swf).c_str(), tx, ty, width, height, dx, dy);
    tx += dx;
    ty += dy;
    std::memcpy(copy + g_swf.stateTx, &tx, 4);
    std::memcpy(copy + g_swf.stateTy, &ty, 4);
    return true;
}

// swf, gui, sprite, state, then the time and the split-screen flag on the
// stack; eight are forwarded, as the render detour does.
using RenderSprite64Fn = void(__fastcall*)(void*, std::uintptr_t, std::uintptr_t, const void*, std::uintptr_t, std::uintptr_t, std::uintptr_t,
                                           std::uintptr_t);

// The flat transforms under the sprite being moved, and what they held.
thread_local std::vector<std::uintptr_t> t_flat;
thread_local std::vector<float> t_flatWas;

// Drawn with every flat transform under the sprite shifted and put straight
// back, into the tree's list as it is after the draw; false when that list no
// longer holds them. No C++ objects here: __finally cannot share a function
// with unwinding.
bool DrawShifted(RenderSprite64Fn original, void* swf, std::uintptr_t gui, std::uintptr_t sprite, const void* state, std::uintptr_t a5,
                 std::uintptr_t a6, std::uintptr_t a7, std::uintptr_t a8, const std::uintptr_t* entries, std::size_t n, swf::FlatList from,
                 float dx, float dy, float* was) {
    bool kept = true;
    swf::ShiftFlat(entries, n, g_swf.flatLayout, dx, dy, was);
    t_inMovedSprite = true;
    __try {
        original(swf, gui, sprite, state, a5, a6, a7, a8);
    } __finally {
        t_inMovedSprite = false;
        swf::FlatNow now;
        const swf::FlatLayout& l = g_swf.flatLayout;
        kept = g_mem.Read(from.at + static_cast<std::uintptr_t>(l.listData), &now.list, sizeof now.list) &&
               g_mem.Read(from.at + static_cast<std::uintptr_t>(l.listNum), &now.count, sizeof now.count) &&
               swf::FlatStillHolds(entries, n, g_swf.flatLayout, from, now);
        if (kept) swf::RestoreFlat(entries, n, g_swf.flatLayout, from, now, dx, dy, was);
    }
    return kept;
}

// True when the sprite was drawn moved.
bool DrawFlatMoved(RenderSprite64Fn original, void* swf, std::uintptr_t gui, std::uintptr_t sprite, const void* state, std::uintptr_t a5,
                   std::uintptr_t a6, std::uintptr_t a7, std::uintptr_t a8, const std::string& name) {
    float width = 0, height = 0, dx = 0, dy = 0;
    if (!AimShift(gui, width, height, dx, dy)) return false;
    std::string why;
    swf::FlatList from;
    if (!swf::FlatEntriesUnder(g_mem, g_swf.flatLayout, reinterpret_cast<std::uintptr_t>(swf), sprite, t_flat, from, why)) {
        static std::atomic<bool> reported{false};
        if (!reported.exchange(true)) log::Line("hud: sprite %s was drawn where the game put it: %s", name.c_str(), why.c_str());
        return false;
    }
    const bool moved = std::fabs(dx) > 0.004f * width || std::fabs(dy) > 0.004f * height;
    if (FirstSaid(name, moved ? kSaidMoved : kSaidStill)) {
        float first[2] = {};
        if (!t_flat.empty()) {
            g_mem.Read(t_flat[0] + static_cast<std::uintptr_t>(g_swf.flatLayout.flatTx), &first[0], 4);
            g_mem.Read(t_flat[0] + static_cast<std::uintptr_t>(g_swf.flatLayout.flatTy), &first[1], 4);
        }
        log::Line("hud: sprite %s of %s has %zu flat transforms, the first at (%.1f, %.1f), in a %.0fx%.0f draw context, moved by (%.1f, %.1f)",
                  name.c_str(), SwfFile(reinterpret_cast<std::uintptr_t>(swf)).c_str(), t_flat.size(), first[0], first[1], width, height, dx, dy);
    }
    t_flatWas.resize(2 * t_flat.size());
    if (!DrawShifted(original, swf, gui, sprite, state, a5, a6, a7, a8, t_flat.data(), t_flat.size(), from, dx, dy, t_flatWas.data())) {
        static std::atomic<bool> reported{false};
        if (!reported.exchange(true))
            log::Line("hud: sprite %s's draw left its tree's flat transform list without the entries it was moved by, so they were not put back", name.c_str());
    }
    return true;
}
void __fastcall Sprite64Detour(void* swf, std::uintptr_t gui, std::uintptr_t sprite, const void* state, std::uintptr_t a5, std::uintptr_t a6,
                               std::uintptr_t a7, std::uintptr_t a8) {
    const auto original = reinterpret_cast<RenderSprite64Fn>(g_original);
    if (!AimArmed() || t_inMovedSprite || !sprite || !gui || !state)
        return original(swf, gui, sprite, state, a5, a6, a7, a8);
    const std::string* name = SwfName(reinterpret_cast<std::uintptr_t>(swf), sprite);
    if (!name) {
        // Said once when the named sprites have not been drawn in a long
        // while, so a wrong name in the profile shows in the log.
        constexpr std::uint64_t kUnmatched = 2000000;
        if (!g_swfMatched.load(std::memory_order_relaxed) && g_swfUnmatchedCalls.fetch_add(1, std::memory_order_relaxed) + 1 == kUnmatched) {
            std::string names;
            for (const std::string& s : g_sprites) names += (names.empty() ? "" : ", ") + s;
            log::Line("hud: %llu sprites drawn and none named %s, so nothing has been moved onto the clean aim",
                      static_cast<unsigned long long>(kUnmatched), names.c_str());
        }
        return original(swf, gui, sprite, state, a5, a6, a7, a8);
    }
    g_swfMatched.store(true, std::memory_order_relaxed);
    if (FirstSaid(*name, kSaidDrawn)) log::Line("hud: sprite %s is drawn", name->c_str());
    if (g_swf.flat) {
        if (!DrawFlatMoved(original, swf, gui, sprite, state, a5, a6, a7, a8, *name)) original(swf, gui, sprite, state, a5, a6, a7, a8);
        return;
    }
    if (!PlaceSwfSprite(reinterpret_cast<std::uintptr_t>(swf), gui, state, *name, t_swfState))
        return original(swf, gui, sprite, state, a5, a6, a7, a8);
    // Cleared however the draw ends.
    struct Inside {
        Inside() { t_inMovedSprite = true; }
        ~Inside() { t_inMovedSprite = false; }
    } inside;
    original(swf, gui, sprite, t_swfState, a5, a6, a7, a8);
}

}  // namespace

void hud::InstallSwf(const Discovery& d, std::vector<std::string> sprites, const SwfLayout& layout, double distanceCm, double cmPerUnit,
                     const std::string& aimText) {
    if (layout.stateSize <= 0 || static_cast<std::size_t>(layout.stateSize) > kMaxSwfState || layout.stateTx < 0 || layout.stateTy < 0 ||
        layout.stateTx + 4 > layout.stateSize || layout.stateTy + 4 > layout.stateSize)
        throw std::runtime_error("swfRenderState_t is " + std::to_string(layout.stateSize) + " bytes with its matrix's tx at +" +
                                 std::to_string(layout.stateTx) + ", which the sprite hook does not copy");
    const swf::FlatLayout& f = layout.flatLayout;
    if (layout.flat && (f.entrySize < f.entryFlat + 4 || f.entrySize < f.entrySprite + 8 || f.flatSize < f.flatTx + 4 || f.flatSize < f.flatTy + 4 ||
                        f.entryFlat < 0 || f.entrySprite < 0 || f.flatTx < 0 || f.flatTy < 0))
        throw std::runtime_error("swfDisplayEntry_t is " + std::to_string(f.entrySize) + " bytes with flatIndex at +" + std::to_string(f.entryFlat) +
                                 " and spriteInstance at +" + std::to_string(f.entrySprite) + ", and the flat transform entry " +
                                 std::to_string(f.flatSize) + " bytes with its global tx at +" + std::to_string(f.flatTx) +
                                 ", which do not fit");
    SetAim(d, distanceCm, cmPerUnit);
    g_sprites = std::move(sprites);
    g_swfSaid = std::make_unique<std::atomic<std::uint8_t>[]>(g_sprites.size());
    g_swf = layout;
    cameraunlock::hooks::InstallHookOrThrow(reinterpret_cast<void*>(d.renderSprite), reinterpret_cast<void*>(&Sprite64Detour), &g_original, "idSWF::RenderSprite");
    ArmAim();
    std::string names;
    for (const std::string& s : g_sprites) names += (names.empty() ? "" : ", ") + s;
    if (aimText.empty())
        log::Line("hud: the sprites %s are drawn on the clean aim %.0f m out", names.c_str(), distanceCm / 100.0);
    else
        log::Line("hud: the sprites %s are drawn on the clean aim where %s ends, or %.0f m out while it does not read", names.c_str(),
                  aimText.c_str(), distanceCm / 100.0);
}

}  // namespace uht::idtech::world
