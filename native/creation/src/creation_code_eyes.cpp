// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "creation_code_internal.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace uht::creation::code {

namespace {

// mov reg, [rip + global], a global in .data; 0 for anything else.
std::uint32_t GlobalInto(const Image& img, const Insn* in, int reg) {
    return in && insn::IsMovRegFromMem(*in, reg) && in->IsRipRelative() && img.Data().Contains(in->RipTarget(), 8) ? in->RipTarget() : 0;
}

bool IsDirectCall(const Image& img, const Insn& in) {
    return in.map == 0 && in.opcode == 0xE8 && in.relative && img.Text().Contains(in.target);
}

std::set<std::uint32_t> Callees(const Image& img, const Insns& body) {
    std::set<std::uint32_t> out;
    for (const Insn& in : body)
        if (IsDirectCall(img, in)) out.insert(in.target);
    return out;
}

// The static of three floats that `body` copies to the translation at `at` of the object a global holds, and that global.
std::pair<std::uint32_t, std::uint32_t> CopiedEye(const Image& img, const Insns& body, std::int64_t at) {
    std::set<std::uint32_t> floats, globals;
    std::set<std::int64_t> stored;
    for (const Insn& in : body) {
        if (insn::IsCall(in)) return {};
        if (IsFloatLoad(in) && in.IsRipRelative()) floats.insert(in.RipTarget());
        else if (IsFloatStore(in) && !in.IsRipRelative()) stored.insert(in.disp);
        else if (const std::uint32_t g = GlobalInto(img, &in, in.reg)) globals.insert(g);
    }
    if (floats.size() != 3 || globals.size() != 1 || stored != std::set<std::int64_t>{at, at + 4, at + 8}) return {};
    const std::uint32_t first = *floats.begin();
    if (floats != std::set<std::uint32_t>{first, first + 4, first + 8} || !img.Data().Contains(first, 12)) return {};
    return {first, *globals.begin()};
}

// A 16-byte store at `at` of an object.
bool StoresFour(const Insns& body, std::int64_t at) {
    for (const Insn& in : body)
        if (in.map == 1 && (in.opcode2 == 0x11 || in.opcode2 == 0x29) && in.rep == 0 && !in.opsize16 && in.HasMemory() && !in.IsRipRelative() &&
            in.disp == at)
            return true;
    return false;
}

// What `body` says of pictures kept in pairs, where it is the function that swaps them.
std::optional<History> ReadHistory(const Insns& body) {
    History h;
    std::array<std::set<std::uint32_t>, 16> numbers;  // the constants a register may hold
    std::array<std::uint32_t, 16> statics{};
    std::optional<std::uint64_t> times;  // the last multiplication by a constant
    int flips = Insn::kNone;
    bool turns = false;
    for (const Insn& in : body) {
        const bool registers = in.has_modrm && in.mod == 3;
        const int written = in.reg;
        if (in.map == 0 && in.opcode == 0x2B && in.HasMemory() && in.base == flips && flips != Insn::kNone && in.index == Insn::kNone && in.disp == 0) {
            const std::set<std::uint32_t>& from = numbers[written];
            if (from == std::set<std::uint32_t>{1}) turns = true;
            else
                for (const std::uint32_t last : from) h.targets.insert({last - 1, last});
        }
        if (in.map == 0 && in.rex_w && registers && (in.opcode == 0x01 || in.opcode == 0x03) && flips == Insn::kNone) {
            const int sum = in.opcode == 0x01 ? in.rm : in.reg;
            if (!numbers[sum].empty()) flips = sum, h.flips = numbers[sum];
        }
        if (in.map == 0 && in.opcode == 0x8B && in.rex_w && in.HasMemory() && in.index >= 0 && in.disp > 0) {
            const auto at = static_cast<std::uint64_t>(in.disp);
            const auto table = [&](int r) { return r >= 0 && r < 16 ? statics[r] : 0; };
            if (in.scale == 8 && table(in.base)) {
                h.table = table(in.base);
                h.readAt = h.readAt ? std::min(h.readAt, at) : at;
            } else if (in.scale == 1 && times && (table(in.base) || table(in.index))) {
                h.depthAt = at;
                h.depthBytes = *times;
            }
        }
        std::set<std::uint32_t> number;
        int to = Insn::kNone;
        std::uint32_t lea = 0;
        if (in.map == 0 && in.opcode >= 0xB8 && in.opcode <= 0xBF && !in.rex_w) {
            to = (in.opcode & 7) | (in.rex_b ? 8 : 0);
            number = {static_cast<std::uint32_t>(in.imm)};
        } else if (in.map == 1 && in.opcode2 >= 0x40 && in.opcode2 <= 0x4F && registers) {
            to = in.reg;
            number = numbers[in.reg];
            number.insert(numbers[in.rm].begin(), numbers[in.rm].end());
        } else if (in.map == 0 && in.opcode == 0x8D && in.IsRipRelative()) {
            to = in.reg;
            lea = in.RipTarget();
        } else if (in.map == 0 && in.opcode == 0x69 && in.has_imm) {
            times = static_cast<std::uint64_t>(in.imm);
        }
        for (int r = 0; r < 16; ++r)
            if (r == to || insn::Clobbers(in, r)) numbers[r].clear(), statics[r] = 0;
        if (to != Insn::kNone) numbers[to] = number, statics[to] = lea;
    }
    if (!turns || h.targets.empty() || !h.table || !h.readAt) return std::nullopt;
    return h;
}

// A call through slot `slot` of a vtable that a register holds.
bool CallsSlot(const Insns& body, int slot) {
    return std::any_of(body.begin(), body.end(), [&](const Insn& in) {
        return in.map == 0 && in.opcode == 0xFF && (in.reg & 7) == 2 && in.HasMemory() && !in.IsRipRelative() && in.index == Insn::kNone && in.disp == slot * 8;
    });
}

// ID3D11DeviceContext's and IDXGISwapChain's.
constexpr int kClearState = 110, kFlush = 111, kResizeBuffers = 13;

}  // namespace

namespace {

// A leaf that takes a number, looks an event up by it and leaves for SetEvent: mov r, ecx; ...; mov rcx, [rcx + r * 8]; jmp [rip].
bool SetsEvent(const Insns& body) {
    std::set<int> number;
    bool looksUp = false;
    for (const Insn& in : body) {
        if (insn::IsCall(in) || IsIndirectCall(in)) return false;
        if (in.map == 0 && in.opcode == 0xFF && in.has_modrm && (in.reg & 7) == 4) return looksUp && in.IsRipRelative();
        if (const int to = insn::RegRegDst(in); to != Insn::kNone && (in.opcode == 0x8B ? in.rm : in.reg) == kRcx) number.insert(to);
        looksUp = insn::IsMovRegFromMem(in, kRcx) && in.rex_w && in.base == kRcx && in.scale == 8 && number.count(in.index);
    }
    return false;
}

// A leaf that takes a flag and, up to its first return, sets the thread's bit in a dword of the game's by a compare and
// exchange. It clears the bit after that.
bool MarksThread(const Insns& body) {
    bool flag = false, changes = false;
    for (const Insn& in : body) {
        if (insn::IsCall(in) || IsIndirectCall(in)) return false;
        if (in.map == 0 && in.opcode == 0x84 && in.mod == 3 && in.rm == kRcx && in.reg == kRcx) flag = true;
        if (in.map == 1 && in.opcode2 == 0xB1 && in.IsRipRelative() && !in.rex_w && flag) changes = true;
    }
    return changes;
}

}  // namespace

bool FindDrawSignals(const Image& img, const Analysis& an, std::uint32_t draw, DrawSignals& out, Fail& fail) {
    std::set<std::uint32_t> all, level{draw};
    for (int deep = 0; deep < 2; ++deep) {
        std::set<std::uint32_t> next;
        for (const std::uint32_t fn : level)
            for (const std::uint32_t callee : Callees(img, an.Function(fn)))
                if (all.insert(callee).second) next.insert(callee);
        level = std::move(next);
    }
    std::set<std::uint32_t> signals, marks;
    for (const std::uint32_t fn : all) {
        const Insns body = an.Body(fn);
        if (SetsEvent(body)) signals.insert(fn);
        if (MarksThread(body)) marks.insert(fn);
    }
    if (signals.size() != 1 || marks.size() > 1)
        return fail("two eyes: expected one function that signals the drawing thread's events and at most one that marks the thread, found %zu (%s) and %zu (%s)",
                    signals.size(), List(signals).c_str(), marks.size(), List(marks).c_str());
    out.signal = *signals.begin();
    out.safe = marks.empty() ? 0 : *marks.begin();
    return true;
}

bool FindFrameLock(const Image& img, const Analysis& an, std::uint32_t& out, Fail& fail) {
    std::uint32_t setting = 0;
    if (!SettingObject(img, an, "bLockFramerate:Display", setting, fail)) return false;
    out = setting + 8;
    return true;
}

namespace {

// Where the exe has the address of the one function it imports whose name starts so, 0 for none.
std::uint32_t Import(const Image& img, const std::string& start) {
    constexpr std::uint32_t kDescriptor = 20, kNames = 0, kLibrary = 12, kAddresses = 16;
    for (std::uint32_t at = img.Imports().rva; img.Imports().size && img.Has(at, kDescriptor) && img.U32(at + kLibrary); at += kDescriptor) {
        const std::uint32_t names = img.U32(at + kNames), addresses = img.U32(at + kAddresses);
        for (std::uint32_t i = 0; names && img.Has(names + i, 8) && img.U64(names + i); i += 8) {
            const std::uint64_t name = img.U64(names + i) + 2;  // past the hint; by number, the top bit is set
            if (img.Has(name, start.size()) && std::memcmp(img.At(static_cast<std::uint32_t>(name)), start.data(), start.size()) == 0) return addresses + i;
        }
    }
    return 0;
}

}  // namespace

bool FindLightShafts(const Image& img, const Analysis& an, LightShafts& out, Fail& fail) {
    LightShafts s;
    s.open = Import(img, "?GFSDK_GodraysLib_OpenDX@@");
    if (!s.open) return fail("two eyes: the game does not use GFSDK_GodraysLib");
    std::set<std::pair<std::uint32_t, std::uint32_t>> found;
    for (const cameraunlock::memory::x64::Ref& r : an.RipTo(s.open)) {
        const std::uint32_t fn = an.PrimaryOf(r.site);
        if (!fn) continue;
        std::uint32_t version = 0, context = 0;
        for (const Insn& in : an.Function(fn)) {
            if (in.map == 0 && in.opcode == 0xB8 + kRcx && !in.rex_b) version = static_cast<std::uint32_t>(in.imm);
            if (insn::IsLea(in, kRdx) && in.IsRipRelative()) context = in.RipTarget();
            if (in.map != 0 || in.opcode != 0xFF || (in.reg & 7) != 2 || !in.IsRipRelative() || in.RipTarget() != s.open) {
                if (insn::IsCall(in) || IsIndirectCall(in)) version = context = 0;
                continue;
            }
            if (version && img.Data().Contains(context, 8)) found.insert({version, context});
            break;
        }
    }
    if (found.size() != 1) return fail("two eyes: expected one place that opens GFSDK_GodraysLib, found %zu", found.size());
    std::tie(s.version, s.context) = *found.begin();
    out = s;
    return true;
}

bool FindLightTiles(const Image& img, const Analysis& an, LightTiles& out, Fail& fail) {
    std::set<std::uint32_t> makers;
    for (const std::uint32_t text : Strings(img, "DFTiledLighting"))
        for (const cameraunlock::memory::x64::Ref& r : an.RipTo(text))
            if (const std::uint32_t fn = an.PrimaryOf(r.site)) makers.insert(fn);
    if (makers.size() != 1) return fail("tiled lighting: expected one function that sets it up, found %zu (%s)", makers.size(), List(makers).c_str());
    const Insns& body = an.Function(*makers.begin());
    static_assert(LightTiles::kTile == 1 << 3);
    const auto halved = std::ranges::count_if(body, [](const Insn& in) { return in.map == 0 && in.opcode == 0xC1 && (in.reg & 7) == 5 && in.imm == 3; });
    if (halved != 2) return fail("tiled lighting: its tiles are not of %u pixels", LightTiles::kTile);
    LightTiles t;
    std::set<std::uint32_t> makes, renderers;
    for (const auto& [k, site] : Calls(body)) {
        const Insn *const bytes = site.writer[kRdx], *const count = site.writer[kR8];
        // The count of tiles is worked out, that of lights is a number.
        if (!IsDirectCall(img, body[k]) || !bytes || bytes->map != 0 || bytes->opcode != 0xB8 + kRdx || !count || count->map != 0 || count->opcode != 0x8B) continue;
        const std::uint32_t renderer = StaticArgs(site).first;
        const auto kept = std::find_if(body.begin() + static_cast<std::ptrdiff_t>(k) + 1, body.end(), [&](const Insn& in) {
            return insn::IsCall(in) || (in.map == 0 && in.opcode == 0x89 && in.rex_w && in.reg == kRax && in.IsRipRelative());
        });
        if (!renderer || kept == body.end() || insn::IsCall(*kept) || !img.Data().Contains(kept->RipTarget(), 8)) continue;
        makes.insert(body[k].target), renderers.insert(renderer);
        t.buffers.push_back({kept->RipTarget(), static_cast<std::uint32_t>(bytes->imm)});
    }
    if (t.buffers.size() != 2 || makes.size() != 1 || renderers.size() != 1) return fail("tiled lighting: expected two buffers with a place for each tile, found %zu", t.buffers.size());
    std::set<std::uint32_t> releases;
    for (const LightTiles::Buffer& buffer : t.buffers)
        for (const cameraunlock::memory::x64::Ref& r : an.RipTo(buffer.at)) {
            const std::uint32_t fn = an.PrimaryOf(r.site);
            if (!fn) continue;
            const Insns& uses = an.Function(fn);
            for (const auto& [k, site] : Calls(uses)) {
                const Insn* const what = site.writer[kRdx];
                if (IsDirectCall(img, uses[k]) && what && what->map == 0 && what->opcode == 0x8B && what->rex_w && what->IsRipRelative() && what->RipTarget() == buffer.at &&
                    StaticArgs(site).first == *renderers.begin())
                    releases.insert(uses[k].target);
            }
        }
    if (releases.size() != 1) return fail("tiled lighting: expected one function that lets go of its buffers, found %zu (%s)", releases.size(), List(releases).c_str());
    t.make = *makes.begin(), t.renderer = *renderers.begin(), t.release = *releases.begin();
    out = t;
    return true;
}

bool FindLightGrids(const Image& img, const Analysis& an, std::array<std::uint32_t, 2>& out, Fail& fail) {
    constexpr const char* kNames[] = {"VOLUMETRIC_LIGHTING_ACCUMULATION", "VOLUMETRIC_LIGHTING_ACCUMULATION_COPY"};
    for (std::size_t grid = 0; grid < out.size(); ++grid) {
        std::set<std::uint32_t> entries;
        for (const std::uint32_t text : Strings(img, kNames[grid]))
            for (const cameraunlock::memory::x64::Ref& r : an.RipTo(text)) {
                const std::uint32_t fn = an.PrimaryOf(r.site);
                if (!fn) continue;
                const Insns& body = an.Function(fn);
                const std::size_t at = Analysis::IndexOf(body, r.site);
                if (at == SIZE_MAX || !insn::IsLea(body[at], kR8)) continue;
                for (const auto& [k, site] : Calls(body)) {
                    if (k < at || !IsDirectCall(img, body[k])) continue;
                    const std::uint32_t renderer = StaticArgs(site).first;
                    const Insn* const number = site.writer[kRdx];
                    if (!renderer || !number) break;
                    const bool zero = number->map == 0 && (number->opcode == 0x33 || number->opcode == 0x31);
                    if (!zero && !(number->map == 0 && number->opcode == 0xB8 + kRdx)) break;
                    // shl r, n; ...; lea x, [r + texture].
                    int entry = Insn::kNone;
                    std::int64_t bytes = 0, texture = 0;
                    for (const Insn& in : an.Function(body[k].target)) {
                        if (in.map != 0) continue;
                        if (entry == Insn::kNone && in.opcode == 0xC1 && (in.reg & 7) == 4 && in.mod == 3) entry = in.rm, bytes = std::int64_t{1} << in.imm;
                        if (in.opcode == 0x8D && in.HasMemory() && in.base == entry && in.index == Insn::kNone && (!texture || in.disp < texture)) texture = in.disp;
                    }
                    if (bytes >= 0x18 && texture > 0) entries.insert(static_cast<std::uint32_t>(renderer + texture + (zero ? 0 : number->imm) * bytes));
                    break;
                }
            }
        if (entries.size() != 1) return fail("two eyes: expected one place for %s, found %zu", kNames[grid], entries.size());
        if (!img.Data().Contains(*entries.begin(), 0x18)) return fail("two eyes: %s would be at %s, outside the game's data", kNames[grid], Hex(*entries.begin()).c_str());
        out[grid] = *entries.begin();
    }
    return true;
}

namespace {

// cmp [renderer + first], none; ...; cmp i, buffers; ...; imul at, i, bytes. A cube map is made by the one function that takes
// the address after the last depth buffer plus 64 bytes for each.
void ReadKept(const Image& img, const Analysis& an, const Insns& resize, ScreenSize& s) {
    std::int64_t first = 0, buffers = 0, bytes = 0;
    for (const Insn& in : resize) {
        if (in.map != 0) continue;
        if (in.opcode == 0x39 && in.rex_w && in.HasMemory() && in.base >= 0 && in.index < 0) first = in.disp;
        if (first && !buffers && in.opcode == 0x83 && in.mod == 3 && (in.reg & 7) == 7) buffers = in.imm;
        if (buffers && in.opcode == 0x69) {
            bytes = in.imm;
            break;
        }
    }
    if (first <= 0 || buffers <= 0 || buffers > 64 || bytes <= 0 || bytes > 0x400 || bytes % 8) return;
    s.keptAt = static_cast<std::uint64_t>(first);
    s.kept = static_cast<std::uint32_t>(buffers * bytes / 8);
    const auto end = static_cast<std::uint32_t>(first + buffers * bytes);
    for (const std::uint32_t at : img.Find(img.Text(), &end, sizeof end)) {
        const std::uint32_t fn = an.PrimaryOf(at);
        if (!fn) continue;
        const Insns& body = an.Function(fn);
        const bool takes = std::any_of(body.begin(), body.end(), [&](const Insn& in) { return in.map == 0 && in.opcode == 0x8D && in.disp == end; });
        const bool by64 = std::any_of(body.begin(), body.end(), [](const Insn& in) { return in.map == 0 && in.opcode == 0xC1 && (in.reg & 7) == 4 && in.imm == 6; });
        if (!takes || !by64) continue;
        s.kept += 64 / 8;
        return;
    }
}

}  // namespace

bool FindScreenSize(const Image& img, const Analysis& an, std::uint32_t frame, ScreenSize& out, Fail& fail) {
    ScreenSize s;
    std::set<std::uint32_t> firsts;
    for (const auto& ref : an.RelTo(frame))
        if (const std::uint32_t fn = an.PrimaryOf(ref.site)) firsts.merge(Callees(img, an.Function(fn)));
    std::set<std::pair<std::uint32_t, std::uint32_t>> found;
    for (const std::uint32_t first : firsts)
        for (const std::uint32_t fn : Callees(img, an.Body(first)))
            if (const Insns& body = an.Body(fn); CallsSlot(body, kFlush) && CallsSlot(body, kClearState) && CallsSlot(body, kResizeBuffers))
                found.insert({first, fn});
    if (found.size() != 1) return fail("two eyes: expected one function that starts a frame and has the back buffers resized, found %zu", found.size());
    s.frame = found.begin()->first;
    s.resize = found.begin()->second;
    std::set<std::int64_t> kept;
    for (const Insn& in : an.Function(s.resize)) {
        if (in.map != 0 || !in.HasMemory() || in.index < 0 || in.scale != 8) continue;
        if (!s.swapAt && in.opcode == 0x83 && (in.reg & 7) == 7 && in.rex_w && in.imm == 0) s.swapAt = static_cast<std::uint64_t>(in.disp);
        if (in.opcode == 0x3B && !in.rex_w) kept.insert(in.disp);
    }
    if (!s.swapAt || kept.size() != 2 || *kept.begin() + 4 != *kept.rbegin())
        return fail("two eyes: where %s keeps its window's size was not read (%zu members)", Hex(s.resize).c_str(), kept.size());
    s.windowAt = static_cast<std::uint64_t>(*kept.begin());

    // lea r, [renderer + at]; mov n, targets; ...; add r, 0x30; sub n, 1.
    const Insns& resize = an.Function(s.resize);
    std::map<int, std::int64_t> starts, counts;
    for (std::size_t i = 0; i + 1 < resize.size(); ++i) {
        const Insn &in = resize[i], &next = resize[i + 1];
        if (in.map != 0) continue;
        if (in.opcode == 0x8D && in.HasMemory() && in.base >= 0 && in.index < 0) starts[in.reg] = in.disp;
        if (in.opcode >= 0xB8 && in.opcode < 0xC0 && !in.rex_w) counts[(in.opcode & 7) + (in.rex_b ? 8 : 0)] = in.imm;
        const bool steps = in.opcode == 0x83 && in.mod == 3 && (in.reg & 7) == 0 && in.imm == 0x30 && next.map == 0 && next.opcode == 0x83 && next.mod == 3 &&
                           (next.reg & 7) == 5 && next.imm == 1;
        if (steps && starts.count(in.rm) && counts.count(next.rm)) {
            s.targetsAt = static_cast<std::uint64_t>(starts[in.rm]);
            s.targets = static_cast<std::uint32_t>(counts[next.rm]);
        }
    }

    ReadKept(img, an, resize, s);

    for (const auto& [k, site] : Calls(an.Function(s.frame)))
        if (const std::uint32_t at = StaticArgs(site).first; IsDirectCall(img, an.Function(s.frame)[k]) && img.Data().Contains(at, 8)) s.size = at;
    if (!s.size) return fail("two eyes: where %s puts the size that is drawn at was not found", Hex(s.frame).c_str());
    out = s;
    return true;
}

bool SameTargets(const ScreenSize& screen, const History& history) {
    constexpr std::uint64_t kEntry = 0x30, kRead = 0x18;
    return screen.targets && history.depthBytes && screen.targetsAt == history.readAt &&
           screen.targetsAt + screen.targets * kEntry <= history.depthAt + kRead &&
           (!screen.kept || (history.depthAt >= screen.keptAt && history.depthAt < screen.keptAt + history.depthBytes));
}

bool FindHistory(const Image& img, const Analysis& an, std::uint32_t view, History& out, Fail& fail) {
    std::set<std::uint32_t> seen{view}, next{view};
    std::vector<History> found;
    constexpr int kDeep = 4;
    for (int deep = 0; deep < kDeep; ++deep) {
        std::set<std::uint32_t> now;
        for (const std::uint32_t fn : next)
            for (const std::uint32_t callee : Callees(img, an.Function(fn)))
                if (seen.insert(callee).second) now.insert(callee);
        for (const std::uint32_t fn : now)
            if (std::optional<History> h = ReadHistory(an.Function(fn))) {
                h->draw = fn;
                found.push_back(*h);
            }
        next = std::move(now);
    }
    if (found.size() != 1) return fail("two eyes: expected one function that swaps the pictures it keeps, found %zu", found.size());
    out = found.front();
    return true;
}

bool FindKeptPictures(const Image& img, const Analysis& an, std::uint32_t draw, History& out, Fail& fail) {
    History h;
    std::uint32_t vtable = 0;
    if (!FindVtable(img, MangledClass("ImageSpaceEffectTemporalAA"), vtable, fail)) return false;
    const std::vector<std::uint32_t> virtuals = Virtuals(img, vtable);
    constexpr std::size_t kDraw = 1, kSetup = 3;
    if (virtuals.size() <= kSetup) return fail("two eyes: temporal anti-aliasing has %zu virtuals", virtuals.size());

    // mov [rcx + 0x10], edx, first.
    const auto takesTarget = [&](std::uint32_t fn) {
        const Insns& body = an.Body(fn);
        return !body.empty() && body[0].map == 0 && body[0].opcode == 0x89 && body[0].reg == kRdx && body[0].HasMemory() && body[0].base == kRcx && body[0].disp == 0x10;
    };
    std::set<std::uint32_t> reads;
    const Insns& setup = an.Function(virtuals[kSetup]);
    for (const auto& [k, site] : Calls(setup))
        if (const Insn* const id = site.writer[kRdx]; IsDirectCall(img, setup[k]) && id && id->map == 0 && id->opcode == 0xB8 + kRdx && takesTarget(setup[k].target))
            reads.insert(static_cast<std::uint32_t>(id->imm));
    for (const std::uint32_t target : reads)
        if (reads.count(target + 1)) h.targets.insert({target, target + 1});
    if (h.targets.size() != 2) return fail("two eyes: expected temporal anti-aliasing to read one pair of targets, found %zu", h.targets.size());

    const Insns& body = an.Function(virtuals[kDraw]);
    std::set<std::uint32_t> tables;
    for (std::size_t i = 0; i + 1 < body.size(); ++i) {
        const Insn &lea = body[i], &load = body[i + 1];
        if (lea.map == 0 && lea.opcode == 0x8D && lea.IsRipRelative() && load.map == 0 && load.opcode == 0x8B && load.rex_w && load.HasMemory() &&
            load.base == lea.reg && load.index != Insn::kNone && load.scale == 8 && load.disp == 0)
            tables.insert(lea.RipTarget());
    }
    if (tables.size() != 1) return fail("two eyes: expected temporal anti-aliasing to look one target up, found %zu", tables.size());
    h.table = *tables.begin();
    // It is the views to draw into that are looked up there.
    h.readAt = 8;
    // movsxd rax, edx; mov eax, [rcx + rax*4 + at]; ret, called with the renderer in rcx.
    std::set<std::uint32_t> places;
    for (const auto& [k, site] : Calls(body)) {
        if (!IsDirectCall(img, body[k])) continue;
        const Insns& leaf = an.Body(body[k].target);
        if (leaf.size() != 3 || leaf[0].map != 0 || leaf[0].opcode != 0x63 || leaf[0].reg != kRax || leaf[0].HasMemory() || leaf[0].rm != kRdx) continue;
        const Insn& load = leaf[1];
        if (load.map != 0 || load.opcode != 0x8B || load.reg != kRax || !load.HasMemory() || load.base != kRcx || load.index != kRax || load.scale != 4) continue;
        const std::uint32_t renderer = StaticArgs(site).first;
        if (renderer && img.Data().Contains(renderer)) places.insert(renderer + static_cast<std::uint32_t>(load.disp));
    }
    if (places.size() != 1) return fail("two eyes: expected temporal anti-aliasing to look one target's place up, found %zu", places.size());
    h.places = *places.begin();

    // mov or lea r9, [a depth buffer's view]; imul rax, rcx, bytes; in a leaf that what `draw` calls calls.
    std::set<std::pair<std::uint32_t, std::uint64_t>> depths;
    for (const std::uint32_t part : Callees(img, an.Body(draw)))
        for (const std::uint32_t leaf : Callees(img, an.Body(part))) {
            if (an.PrimaryOf(leaf)) continue;
            std::uint32_t at = 0;
            for (const Insn& in : an.Leaf(leaf)) {
                if (in.map != 0) continue;
                if (in.opcode == 0x8D && in.IsRipRelative()) at = in.RipTarget();
                if (at && in.opcode == 0x69 && in.has_imm && in.imm == 0x98) depths.insert({at, static_cast<std::uint64_t>(in.imm)});
            }
        }
    if (depths.size() == 1) {
        h.depthAt = depths.begin()->first - h.table;
        h.depthBytes = depths.begin()->second;
    }
    out = h;
    return true;
}

namespace {

// Where the views are kept, by the one function that `caller` hands a static and the arms' camera, and that looks through
// an array of the static's.
bool ReadViews(const Image& img, const Analysis& an, const Insns& caller, EyePasses& e, Fail& fail) {
    std::set<std::array<std::uint64_t, 3>> kept;
    for (const auto& [k, site] : Calls(caller)) {
        const Insn* const state = site.writer[kRcx];
        if (!IsDirectCall(img, caller[k]) || !state || state->opcode != 0x8D || !state->IsRipRelative() || !img.Data().Contains(state->RipTarget(), 8)) continue;
        if (GlobalInto(img, site.writer[kRdx], kRdx) != e.armsCamera) continue;
        std::set<std::int64_t> lists, strides;
        Regs regs = Regs::Entry();
        for (const Insn& in : an.Body(caller[k].target)) {
            if (in.map == 0 && in.opcode == 0x8D && in.HasMemory() && in.base >= 0 && in.base < 16 && regs.off[in.base] && *regs.off[in.base] == 0 && in.disp > 0)
                lists.insert(in.disp);
            if (in.map == 0 && in.opcode == 0x69 && in.has_imm) strides.insert(in.imm);
            regs.Step(in);
        }
        if (lists.size() == 1 && strides.size() == 1)
            kept.insert({state->RipTarget(), static_cast<std::uint64_t>(*lists.begin()), static_cast<std::uint64_t>(*strides.begin())});
    }
    if (kept.size() != 1) return fail("two eyes: expected one array that keeps the arms' camera's view, found %zu", kept.size());
    const auto& [state, at, bytes] = *kept.begin();
    e.viewState = static_cast<std::uint32_t>(state);
    e.viewsAt = at;
    e.viewBytes = bytes;
    return true;
}

// The three floats in a row that `body` copies to a camera's translation at `at`.
std::uint32_t EyeCopied(const Image& img, const Insns& body, std::int64_t at) {
    std::array<std::uint32_t, 16> from{};
    std::array<std::uint32_t, 3> eye{};
    for (const Insn& in : body) {
        if (IsFloatLoad(in) && in.reg < 16) from[in.reg] = in.IsRipRelative() ? in.RipTarget() : 0;
        else if (IsFloatStore(in) && in.reg < 16 && !in.IsRipRelative())
            for (int i = 0; i < 3; ++i)
                if (in.disp == at + i * 4 && from[in.reg]) eye[i] = from[in.reg];
    }
    return img.Data().Contains(eye[0], 12) && eye[1] == eye[0] + 4 && eye[2] == eye[0] + 8 ? eye[0] : 0;
}

// Every function that `body` hands the object in the global `camera` first.
std::set<std::uint32_t> HandedCamera(const Image& img, const Insns& body, std::uint32_t camera) {
    std::set<std::uint32_t> out;
    for (const auto& [k, site] : Calls(body))
        if (IsDirectCall(img, body[k]) && GlobalInto(img, site.writer[kRcx], kRcx) == camera) out.insert(body[k].target);
    return out;
}

// What brings the picture to the back buffer after `draw`: it uses the engine's image effects, as what the copy at `copy` is
// drawn by does, and is called once here and by the other function of the frame that begins a view.
std::set<std::uint32_t> Finishes(const Image& img, const Analysis& an, const EyePasses& e, std::uint32_t copy) {
    std::map<std::uint32_t, int> after;
    std::set<std::uint32_t> elsewhere, effects, out;
    for (const Insn& in : an.Function(e.frame)) {
        if (!IsDirectCall(img, in)) continue;
        if (in.rva > copy) ++after[in.target];
        const std::set<std::uint32_t> calls = Callees(img, an.Function(in.target));
        if (calls.count(e.begin)) elsewhere.insert(calls.begin(), calls.end());
    }
    for (const auto& [fn, times] : after) {
        const Insns body = an.Body(fn);
        if (times == 2 && !body.empty())
            if (const std::uint32_t g = GlobalInto(img, &body[0], body[0].reg)) effects.insert(g);
    }
    for (const auto& [fn, times] : after) {
        if (times != 1 || !elsewhere.count(fn)) continue;
        for (const Insn& in : an.Function(fn))
            if (effects.count(GlobalInto(img, &in, in.reg))) out.insert(fn);
    }
    return out;
}

}  // namespace

bool FindEyePasses(const Image& img, const Analysis& an, const FirstPersonPass& arms, std::uint64_t translateAt, EyePasses& out, Fail& fail) {
    EyePasses e;
    std::set<std::uint32_t> found;
    std::vector<std::uint32_t> copies;
    for (const std::uint32_t text : Strings(img, "CopyMainToMenuBG"))
        for (const auto& ref : an.RipTo(text))
            if (const std::uint32_t fn = an.PrimaryOf(ref.site)) found.insert(fn), copies.push_back(ref.site);
    if (copies.size() != 1) return fail("two eyes: expected one place that queues \"CopyMainToMenuBG\", found %zu", copies.size());
    e.frame = *found.begin();

    // The arms' camera is set up inside `draw`, and the world's gets its frustum by the same function in `begin`.
    const std::set<std::uint32_t> sets = HandedCamera(img, an.Function(arms.setup), arms.world);
    std::set<std::uint32_t> begins;
    std::uint32_t last = 0;
    for (const Insn& in : an.Function(e.frame)) {
        if (!IsDirectCall(img, in)) continue;
        if (in.rva < copies[0]) last = in.target;
        for (const std::uint32_t set : HandedCamera(img, an.Body(in.target), arms.world))
            if (sets.count(set)) begins.insert(in.target), e.setFrustum = set;
    }
    if (begins.size() != 1) return fail("two eyes: expected one function that %s calls to set the world's camera, found %zu", Hex(e.frame).c_str(), begins.size());
    e.begin = *begins.begin();
    e.draw = e.view = last;
    const std::set<std::uint32_t> finishes = Finishes(img, an, e, copies[0]);
    if (finishes.size() != 1)
        return fail("two eyes: expected one function that brings the picture to the back buffer, found %zu (%s)", finishes.size(), List(finishes).c_str());
    e.finish = *finishes.begin();
    std::uint32_t passes = 0;
    for (const std::uint32_t fn : Callees(img, an.Body(e.draw)))
        if (Callees(img, an.Body(fn)).count(arms.setup)) passes = fn;
    if (!passes) return fail("two eyes: %s, which should draw the world, does not set the arms' camera up", Hex(e.draw).c_str());

    e.armsCamera = arms.pass;
    e.armsEye = EyeCopied(img, an.Function(arms.setup), static_cast<std::int64_t>(translateAt));
    if (!e.armsEye) return fail("two eyes: where %s takes the arms' eye from was not read", Hex(arms.setup).c_str());
    for (const Insn& in : an.Body(e.setFrustum))
        if (IsDirectCall(img, in)) e.update = in.target;
    if (!e.update) return fail("two eyes: %s, which sets a camera's frustum, updates no camera", Hex(e.setFrustum).c_str());
    if (!ReadViews(img, an, an.Function(passes), e, fail)) return false;
    out = e;
    return true;
}

bool FindEyePasses(const Image& img, const Analysis& an, std::uint64_t frustumAt, std::uint64_t translateAt, EyePasses& out, Fail& fail) {
    EyePasses e;
    std::set<std::uint32_t> found;
    for (const std::uint32_t text : Strings(img, "Clear Lists"))
        for (const auto& ref : an.RipTo(text))
            if (const std::uint32_t fn = an.PrimaryOf(ref.site)) found.insert(fn);
    if (found.size() != 1) return fail("two eyes: expected one function that queues \"Clear Lists\", found %zu", found.size());
    e.view = *found.begin();

    found.clear();
    for (const auto& ref : an.RelTo(e.view))
        if (const std::uint32_t fn = an.PrimaryOf(ref.site)) found.insert(fn);
    if (found.size() != 1) return fail("two eyes: expected one caller of the world's view at %s, found %zu", Hex(e.view).c_str(), found.size());
    e.draw = *found.begin();

    std::set<std::pair<std::uint32_t, std::uint32_t>> eyes;
    for (const std::uint32_t fn : Callees(img, an.Body(e.draw)))
        if (const auto eye = CopiedEye(img, an.Body(fn), static_cast<std::int64_t>(translateAt)); eye.first) eyes.insert(eye);
    if (eyes.size() != 1)
        return fail("two eyes: expected one function that %s calls to put a static eye on a camera, found %zu", Hex(e.draw).c_str(), eyes.size());
    e.armsEye = eyes.begin()->first;
    e.armsCamera = eyes.begin()->second;

    const Insns& view = an.Function(e.view);
    found.clear();
    for (const std::uint32_t fn : Callees(img, view)) {
        const Insns& body = an.Body(fn);
        bool arms = false;
        for (const Insn& in : body) arms = arms || GlobalInto(img, &in, in.reg) == e.armsCamera;
        if (!arms) continue;
        for (const std::uint32_t callee : Callees(img, body))
            if (StoresFour(an.Body(callee), static_cast<std::int64_t>(frustumAt))) found.insert(callee);
    }
    if (found.size() != 1)
        return fail("two eyes: expected one function that sets a camera's frustum for the arms' camera (%s), found %zu (%s)", Hex(e.armsCamera).c_str(),
                    found.size(), List(found).c_str());
    e.setFrustum = *found.begin();
    for (const Insn& in : an.Body(e.setFrustum))
        if (IsDirectCall(img, in)) e.update = in.target;
    if (!e.update) return fail("two eyes: %s, which sets a camera's frustum, updates no camera", Hex(e.setFrustum).c_str());

    if (!ReadViews(img, an, view, e, fail)) return false;
    e.frame = e.draw;
    out = e;
    return true;
}

namespace {

// The globals in .data that `body` stores a register into: `wide` ones of eight bytes, or of four.
std::set<std::uint32_t> StoredGlobals(const Image& img, const Insns& body, bool wide) {
    std::set<std::uint32_t> out;
    for (const Insn& in : body)
        if (in.map == 0 && in.opcode == 0x89 && in.IsRipRelative() && in.rex_w == wide && !in.opsize16 && img.Data().Contains(in.RipTarget(), wide ? 8 : 4))
            out.insert(in.RipTarget());
    return out;
}

// Whether `body` reads the frustum and the place of the camera it is handed in rcx.
bool ReadsCamera(const Insns& body, std::uint64_t frustumAt, std::uint64_t translateAt) {
    std::set<std::uint64_t> wants{frustumAt, frustumAt + 0x10, frustumAt + 0x14, translateAt, translateAt + 4, translateAt + 8};
    for (const Insn& in : body) {
        if (in.IsMem(kRcx) && in.map == 1 && in.opcode2 == 0x10) wants.erase(static_cast<std::uint64_t>(in.disp));
        if (insn::Clobbers(in, kRcx)) break;
    }
    return wants.empty();
}

}  // namespace

bool FindSightLists(const Image& img, const Analysis& an, std::uint32_t begin, SightLists& out, Fail& fail) {
    std::set<std::uint32_t> releases;
    SightLists s;
    for (const std::uint32_t makes : Callees(img, an.Function(begin))) {
        const std::set<std::uint32_t> lists = StoredGlobals(img, an.Function(makes), true);
        if (lists.size() != 3) continue;
        std::set<std::uint32_t> users;
        for (const auto& ref : an.RipTo(*lists.begin()))
            if (const std::uint32_t fn = an.PrimaryOf(ref.site); fn && fn != makes) users.insert(fn);
        for (const std::uint32_t fn : users) {
            const Insns& body = an.Function(fn);
            const std::set<std::uint32_t> counts = StoredGlobals(img, body, false);
            if (StoredGlobals(img, body, true) != lists || counts.size() != 3) continue;
            // Another empties the same places and frees what the counts are of as well.
            std::map<std::uint32_t, int> calls;
            for (const Insn& in : body)
                if (IsDirectCall(img, in)) ++calls[in.target];
            if (calls.size() != 1 || calls.begin()->second != 3) continue;
            releases.insert(fn);
            s = {fn, lists, counts};
        }
    }
    if (releases.size() != 1)
        return fail("two eyes: expected one function that lets go of the three lists that %s makes, found %zu (%s)", Hex(begin).c_str(), releases.size(),
                    List(releases).c_str());
    out = s;
    return true;
}

bool FindSightTeller(const Image& img, const Analysis& an, const SightLists& lists, std::uint32_t& out, Fail& fail) {
    std::set<std::uint32_t> called, found;
    for (const auto* const globals : {&lists.lists, &lists.counts})
        for (const std::uint32_t global : *globals)
            for (const auto& ref : an.RipTo(global))
                if (const std::uint32_t user = an.PrimaryOf(ref.site))
                    for (const Insn& in : an.Function(user))
                        if (in.map == 0 && (in.opcode == 0xE8 || in.opcode == 0xE9) && in.relative && img.Text().Contains(in.target) && an.PrimaryOf(in.target) == in.target && in.target != user)
                            called.insert(in.target);
    for (const std::uint32_t fn : called) {
        int tells = 0;
        bool answer = false;
        for (const Insn& in : an.Function(fn)) {
            if (in.map == 1 && in.opcode2 == 0x95 && in.mod == 3 && in.rm == kRdx) answer = true;  // setne dl
            else if (insn::IsCall(in) || IsIndirectCall(in)) tells += std::exchange(answer, false) && IsIndirectCall(in) && in.mod == 3;
        }
        if (tells == 2) found.insert(fn);
    }
    if (found.size() != 1) return fail("two eyes: expected one function that tells what is in sight, found %zu (%s)", found.size(), List(found).c_str());
    out = *found.begin();
    return true;
}

bool FindSearch(const Image& img, const Analysis& an, std::uint32_t draw, std::uint64_t frustumAt, std::uint64_t translateAt, std::uint32_t& out, Fail& fail) {
    std::set<std::uint32_t> found;
    for (const std::uint32_t search : Callees(img, an.Function(draw)))
        for (const std::uint32_t reads : Callees(img, an.Function(search))) {
            if (!ReadsCamera(an.Body(reads), frustumAt, translateAt)) continue;
            for (const auto& ref : an.RelTo(reads))
                if (const std::uint32_t fn = an.PrimaryOf(ref.site); fn && fn != search) found.insert(fn);
        }
    if (found.size() != 1) return fail("two eyes: expected one function that sets the search for what is in sight going, found %zu (%s)", found.size(), List(found).c_str());
    out = *found.begin();
    return true;
}

bool FindHudCalls(const Image& img, const Analysis& an, std::uint32_t finish, HudCalls& out, Fail& fail) {
    HudCalls h;
    std::set<std::uint32_t> targets;
    const Insns& body = an.Function(finish);
    for (std::size_t k = 1; k < body.size(); ++k) {
        const Insn& in = body[k];
        if (!IsIndirectCall(in) || !in.IsRipRelative() || !img.Data().Contains(in.RipTarget(), 8)) continue;
        if (std::find(h.at.begin(), h.at.end(), in.RipTarget()) == h.at.end()) h.at.push_back(in.RipTarget());
        const Insn& load = body[k - 1];  // mov ecx, [rip + target]
        if (load.map == 0 && load.opcode == 0x8B && load.reg == kRcx && load.IsRipRelative() && img.Data().Contains(load.RipTarget(), 4)) targets.insert(load.RipTarget());
    }
    if (h.at.size() != 3 || targets.size() != 1)
        return fail("two eyes: expected three places that %s calls the HUD by and one target it ends on, found %zu and %zu", Hex(finish).c_str(), h.at.size(), targets.size());
    h.target = *targets.begin();
    out = h;
    return true;
}

}  // namespace uht::creation::code
