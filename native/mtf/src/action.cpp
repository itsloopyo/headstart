// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "action.h"

#include <algorithm>
#include <cstring>
#include <set>
#include <stdexcept>
#include <string>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/memory/safe_memory.h>

#include "insn.h"
#include "mem.h"

namespace uht::mtf::action {
namespace {

namespace log = ::cameraunlock::logging;

using mem::ReadPtr;

// The most bytes of the objects a player points to read in one look.
constexpr std::size_t kMaxHolderBytes = 1 << 20;
constexpr std::size_t kMaxLookBytes = 32 << 20;

// An address a pointer to a game object can hold: pointer-aligned, in the
// user half and past the first 64 KB.
bool Plausible(std::uintptr_t p) {
    return p >= 0x10000 && (p & (mem::kPtr - 1)) == 0 && p < (static_cast<std::uintptr_t>(1) << (sizeof(void*) == 8 ? 47 : 31));
}

std::int32_t I32(const std::vector<std::uint8_t>& b, std::size_t at) {
    std::int32_t v;
    std::memcpy(&v, b.data() + at, 4);
    return v;
}

std::uintptr_t Ptr(const std::vector<std::uint8_t>& b, std::size_t at) {
    std::uintptr_t v;
    std::memcpy(&v, b.data() + at, sizeof v);
    return v;
}

// The game's reader takes either one at -1 for none.
bool InRange(const Layout& layout, std::int32_t set, std::int32_t number) {
    return set == -1 || number == -1 || (set >= 0 && set < layout.count && number >= 0 && number < kMaxActions);
}

// Calls `f` with the class of each action the controller's sets hold until it
// returns true; whether one did.
template <class F>
bool AnyAction(const dti::Registry& reg, const Layout& layout, std::uintptr_t controller, F&& f) {
    for (int s = 0; s < layout.count; ++s) {
        std::uintptr_t actions = 0;
        if (!ReadPtr(controller + layout.sets + s * layout.stride, actions) || !Plausible(actions)) continue;
        for (int i = 0, nulls = 0; i < kMaxActions && nulls < kNullRun; ++i) {
            std::uintptr_t a = 0;
            if (!ReadPtr(actions + i * mem::kPtr, a)) break;
            if (!a) {
                ++nulls;
                continue;
            }
            nulls = 0;
            const dti::Class* c = Plausible(a) ? reg.OfObject(a) : nullptr;
            if (!c) break;
            if (f(*c)) return true;
        }
    }
    return false;
}

// The places in the `size` bytes at `object` that read as a controller.
void Look(const dti::Registry& reg, const Layout& layout, std::uintptr_t object, std::size_t size, std::int64_t hop, std::uintptr_t holder,
          std::vector<Place>& out) {
    const std::size_t span = static_cast<std::size_t>(std::max({layout.set, layout.number, layout.sets + layout.count * layout.stride})) + 4;
    if (size < span) return;
    std::vector<std::uint8_t> b(size);
    if (!cameraunlock::memory::GuardedMemcpy(b.data(), reinterpret_cast<const void*>(object), size)) return;
    for (std::size_t at = 0; at + span <= size; at += mem::kPtr) {
        if (!InRange(layout, I32(b, at + layout.set), I32(b, at + layout.number))) continue;
        bool any = false, bad = false;
        for (int s = 0; s < layout.count; ++s) {
            const std::uintptr_t a = Ptr(b, at + layout.sets + s * layout.stride);
            if (a && !Plausible(a)) bad = true;
            any = any || a;
        }
        if (bad || !any) continue;
        // A controller's sets read a stride along are the same sets under other
        // numbers, so a place must also read as a controller playing an action or none.
        const std::uintptr_t c = object + at;
        if (PlayingIn(reg, layout, c) && AnyAction(reg, layout, c, [](const dti::Class&) { return true; }))
            out.push_back({hop, holder, static_cast<std::uint32_t>(at)});
    }
}

}  // namespace

Layout FindLayout(const image::Image& img) {
#ifndef _WIN64
    (void)img;
    throw std::runtime_error("the action controller is read from 64-bit code, and this is a 32-bit game");
#else
    // The reader loads the set (S) and the number (N) off the controller in
    // rcx, leaves when either is -1, then loads the set's actions from the
    // sets at A, the set doubled and then scaled by k, so the sets are 2k apart
    // (MonsterHunterWorld.exe: k = 8).
    const std::vector<int> shape{0x48, 0x63, 0x81, -1,   -1,   -1,   -1,   0x48, 0x8B, 0xD9, 0x83, 0xF8, 0xFF, 0x74, -1,   0x83,
                                 0xB9, -1,   -1,   -1,   -1,   0xFF, 0x74, -1,   0x48, 0x63, 0x91, -1,   -1,   -1,   -1,   0x48,
                                 0x03, 0xC0, -1,   -1,   -1,   -1,   -1,   0x48, 0x8B, 0x44, -1,   -1};
    std::optional<Layout> found;
    std::uintptr_t foundAt = 0;
    for (const image::Range& r : img.Code())
        for (std::uintptr_t p : image::Find(r, shape)) {
            std::uint32_t set = 0, number = 0, again = 0, sets = 0, sib = 0;
            if (!img.U32(p + 3, set) || !img.U32(p + 17, number) || !img.U32(p + 27, again) || !img.U32(p + 43, sets) || !img.U32(p + 42, sib))
                continue;
            // The sets' displacement is a signed byte, and a controller's fields are past its start.
            if (number != again || (sets & 0xFF) >= 0x80) continue;
            // The load's SIB: index rax (the doubled set), base rcx (the controller).
            if ((sib & 0x3F) != 0x01) continue;
            const std::uint32_t stride = 2u << ((sib & 0xFF) >> 6);
            // A set holds a pointer to its actions.
            if (stride < mem::kPtr) continue;
            const Layout l{set, number, sets & 0xFF, stride, 0};
            if (found && (found->set != l.set || found->number != l.number || found->sets != l.sets || found->stride != l.stride))
                throw std::runtime_error("the code reading the action playing says two layouts: at " + img.Name(foundAt) + " and " + img.Name(p));
            if (!found) foundAt = p;
            found = l;
        }
    if (!found) throw std::runtime_error("no code in the game reads the action playing in the shape looked for");
    // cmp eax, <count>; jge, then a load of a set's actions as the reader loads them.
    std::optional<int> count;
    std::uintptr_t countAt = 0;
    for (const image::Range& r : img.Code())
        for (std::uintptr_t p : image::Find(r, {0x83, 0xF8, -1})) {
            if (!img.InCode(p + 15)) continue;
            const insn::Insn cmp = insn::Decode(p);
            if (cmp.error || !img.InCode(cmp.Next() + 15)) continue;
            const insn::Insn jge = insn::Decode(cmp.Next());
            if (jge.error || (jge.op != 0x7D && jge.op != 0x0F8D)) continue;
            const auto n = static_cast<std::int32_t>(cmp.imm);
            // The registers holding a doubled set, as the reader doubles it.
            std::set<int> doubled;
            std::uintptr_t at = jge.Next();
            for (int i = 0; i < kAddInsns && img.InCode(at) && img.InCode(at + 15); ++i) {
                const insn::Insn in = insn::Decode(at);
                if (in.error || in.Ret() || in.op == 0xCC) break;
                at = in.Next();
                if ((in.op == 0x03 || in.op == 0x01) && in.mod == 3 && in.reg == in.rm) {
                    doubled.insert(in.reg);
                    continue;
                }
                const bool load = in.op == 0x8B && in.Memory() && in.base >= 0 && doubled.count(in.index) &&
                                  static_cast<std::uint32_t>(in.scale) * 2 == found->stride && in.disp == static_cast<std::int32_t>(found->sets);
                insn::Follow(in, doubled);
                if (!load) continue;
                if (n < 1 || n > kMostSets) throw std::runtime_error("the controller's add at " + img.Name(p) + " bounds its sets at " + std::to_string(n));
                if (count && *count != n)
                    throw std::runtime_error("two of the controller's adds bound its sets differently: at " + img.Name(countAt) + " and " + img.Name(p));
                if (!count) countAt = p;
                count = n;
                break;
            }
        }
    if (!count) throw std::runtime_error("no code in the game bounds a controller's set before it loads the set's actions");
    found->count = *count;
    log::Line("action: the action playing is read at %s: its set at +0x%X, its number at +0x%X, the sets' actions from +0x%X, 0x%X apart; "
              "%d sets, bounded at %s",
              img.Name(foundAt).c_str(), found->set, found->number, found->sets, found->stride, found->count, img.Name(countAt).c_str());
    return *found;
#endif
}

Controllers::Controllers(const dti::Registry& reg, const Layout& layout) : reg_(&reg), layout_(layout) {
    if (layout.count < 1 || layout.count > kMostSets) throw std::runtime_error("the action controller's layout has " + std::to_string(layout.count) + " sets");
}

std::optional<std::uintptr_t> PlayingIn(const dti::Registry& reg, const Layout& layout, std::uintptr_t controller) {
    std::uint32_t set = 0, number = 0;
    if (!mem::ReadU32(controller + layout.set, set) || !mem::ReadU32(controller + layout.number, number)) return std::nullopt;
    const auto s = static_cast<std::int32_t>(set), n = static_cast<std::int32_t>(number);
    if (s == -1 || n == -1) return 0;
    if (!InRange(layout, s, n)) return std::nullopt;
    std::uintptr_t actions = 0, action = 0;
    if (!ReadPtr(controller + layout.sets + s * layout.stride, actions) || !Plausible(actions)) return std::nullopt;
    if (!ReadPtr(actions + n * mem::kPtr, action) || !reg.OfObject(action)) return std::nullopt;
    return action;
}

bool Holds(const dti::Registry& reg, const Layout& layout, std::uintptr_t controller, std::uintptr_t dti) {
    return AnyAction(reg, layout, controller, [&](const dti::Class& c) { return reg.DerivesFrom(c.dti, dti); });
}

std::vector<Place> FindControllers(const dti::Registry& reg, const Layout& layout, std::uintptr_t player, std::uint32_t playerSize) {
    std::vector<Place> out;
    Look(reg, layout, player, playerSize, -1, 0, out);
    std::vector<std::uint8_t> b(playerSize);
    if (!cameraunlock::memory::GuardedMemcpy(b.data(), reinterpret_cast<const void*>(player), playerSize)) return out;
    std::set<std::uintptr_t> seen{player};
    std::size_t read = 0;
    for (std::size_t at = 0; at + mem::kPtr <= playerSize && read < kMaxLookBytes; at += mem::kPtr) {
        const std::uintptr_t o = Ptr(b, at);
        if (!Plausible(o) || !seen.insert(o).second) continue;
        const dti::Class* c = reg.OfObject(o);
        if (!c || !c->size) continue;
        const std::size_t size = std::min<std::size_t>(c->size, kMaxHolderBytes);
        read += size;
        Look(reg, layout, o, size, static_cast<std::int64_t>(at), c->dti, out);
    }
    return out;
}

std::uintptr_t ControllerAt(const dti::Registry& reg, const Place& place, std::uintptr_t player) {
    if (place.hop < 0) return player + place.at;
    std::uintptr_t holder = 0;
    if (!ReadPtr(player + static_cast<std::uintptr_t>(place.hop), holder)) return 0;
    const dti::Class* c = reg.OfObject(holder);
    return c && c->dti == place.holder ? holder + place.at : 0;
}

std::vector<Place> Holding(const dti::Registry& reg, const Layout& layout, const std::vector<Place>& places, std::uintptr_t player,
                           std::uintptr_t dti) {
    std::vector<Place> own, other;
    for (const Place& p : places) {
        const std::uintptr_t c = ControllerAt(reg, p, player);
        if (c && Holds(reg, layout, c, dti)) (p.hop < 0 ? own : other).push_back(p);
    }
    return own.empty() ? other : own;
}

const std::vector<Place>& Controllers::Of(std::uintptr_t player) {
    if (const auto it = places_.find(player); it != places_.end()) return it->second;
    if (places_.size() >= kMostPlayers) places_.clear();
    std::vector<Place>& places = places_[player];
    const dti::Class* pc = reg_->OfObject(player);
    if (!pc || !pc->size) return places;
    places = FindControllers(*reg_, layout_, player, pc->size);
    log::Line("action: the %s holds %zu action controllers, in itself or in what it points to", pc->name.c_str(), places.size());
    return places;
}

void Controllers::Again(std::uintptr_t player) {
    const double now = mem::NowMs();
    if (now - lookedMs_ < retryMs_) return;
    lookedMs_ = now;
    retryMs_ = std::min(kMaxRetryMs, retryMs_ ? retryMs_ * 2 : kRetryMs);
    places_.erase(player);
}

std::optional<std::uintptr_t> Playing::Of(std::uintptr_t player) {
    if (!player) return std::nullopt;
    if (player != player_) {
        player_ = player;
        place_.reset();
        ambiguous_ = false;
    }
    if (ambiguous_) return std::nullopt;
    const dti::Registry& reg = controllers_->Registry();
    if (!place_) {
        const std::vector<Place> places = Holding(reg, controllers_->Shape(), controllers_->Of(player), player, cls_->dti);
        if (places.size() > 1) {
            ambiguous_ = true;
            log::Line("action: %zu controllers hold a %s, so which plays it is not taken and the path does not read for this player",
                      places.size(), cls_->name.c_str());
            return std::nullopt;
        }
        if (places.empty()) {
            if (!saidNone_) {
                saidNone_ = true;
                log::Line("action: no controller holds a %s yet; looked for again later (said once)", cls_->name.c_str());
            }
            controllers_->Again(player);
            return std::nullopt;
        }
        place_ = places.front();
        controllers_->Found();
        const dti::Class* hc = reg.At(place_->holder);
        if (place_->hop < 0)
            log::Line("action: the %s's actions are played by the controller at +0x%X in the player", cls_->name.c_str(), place_->at);
        else
            log::Line("action: the %s's actions are played by the controller at +0x%X in the %s the player points to at +0x%llX",
                      cls_->name.c_str(), place_->at, hc ? hc->name.c_str() : "object", static_cast<unsigned long long>(place_->hop));
    }
    const std::uintptr_t controller = ControllerAt(reg, *place_, player);
    if (!controller) return std::nullopt;
    return PlayingIn(reg, controllers_->Shape(), controller);
}

bool Playing::IsOfClass(std::uintptr_t action) const {
    const dti::Class* c = controllers_->Registry().OfObject(action);
    return c && controllers_->Registry().DerivesFrom(c->dti, cls_->dti);
}

}  // namespace uht::mtf::action
