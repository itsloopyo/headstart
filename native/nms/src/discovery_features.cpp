// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// What the features hook: the crosshair's draw, the torch update and the play
// state's hand-over of its cull camera.

#include <algorithm>
#include <optional>
#include <set>
#include <utility>

#include "discovery_match.h"
#include "discovery_parts.h"

namespace uht::nms::discover {
namespace {

constexpr int kR8 = 8;
// A float in the engine's reflection: its type code and its size.
constexpr std::int64_t kReflectedFloatType = 0xE, kReflectedFloatSize = 4;
// How far before the eased direction's call FindTorch looks for its movss.
constexpr std::uint32_t kEaseWithin = 0x40;
// The torch's direction follows its velocity in the player.
constexpr std::uint32_t kDirectionPastVelocity = 0x10;
// The play state's five reads of its cull camera sit within this span.
constexpr std::uint32_t kCullTestSpan = 0x100;
constexpr int kRows = 5;
constexpr std::int64_t kRowBytes = 0x10;

// The offsets of reflected float fields, by name. Each field's registration
// stores its name, then its hash, its type (0xE, a float), a 0, its size (4), a
// 1 and its offset, each a `mov dword [rip + d], imm32`:
//     lea rax, [rip + name]; mov [rip + d], rax; mov dword [rip + d], hash ...
// (TorchFollowCameraTime registers as +0x1B8C of the player globals on the
// 2026-11-04 Steam build, the offset its serialiser reads.)
std::vector<std::optional<std::uint32_t>> ReflectedFloats(const Image& img, const std::vector<std::string>& names) {
    std::vector<std::optional<std::uint32_t>> out(names.size());
    std::map<std::uint32_t, std::size_t> byName;
    std::set<std::size_t> disagree;
    for (std::size_t n = 0; n < names.size(); ++n)
        for (const std::uint32_t at : img.Find(img.Rdata(), names[n].c_str(), names[n].size() + 1)) byName[at] = n;
    const Section& text = img.Text();
    for (std::uint32_t i = text.rva; i + 7 <= text.rva + text.size; ++i) {
        if (img.U8(i) != 0x48 || img.U8(i + 1) != 0x8D || img.U8(i + 2) != 0x05) continue;
        const auto name = byName.find(RipTargetAt(img, i, 3, 7));
        if (name == byName.end()) continue;
        const std::vector<Insn> in = Decode(img, i, 9);
        if (in.size() < 9 || !(in[1].opcode == 0x89 && in[1].rex_w && in[1].reg == kRax && in[1].IsRipRelative())) continue;
        std::vector<std::int64_t> imms;
        for (std::size_t k = 2; k < in.size(); ++k)
            if (in[k].opcode == 0xC7 && !in[k].rex_w && in[k].IsRipRelative() && in[k].has_imm) imms.push_back(in[k].imm);
            else break;
        if (imms.size() < 6 || imms[1] != kReflectedFloatType || imms[3] != kReflectedFloatSize || imms[5] <= 0) continue;
        const std::size_t n = name->second;
        // Two registrations that disagree leave the offset a guess.
        if (out[n] && *out[n] != static_cast<std::uint32_t>(imms[5])) disagree.insert(n);
        out[n] = static_cast<std::uint32_t>(imms[5]);
    }
    for (const std::size_t n : disagree) out[n].reset();
    return out;
}

// Every RIP-relative target the function `primary` reads, across its chunks.
std::set<std::uint32_t> RipReadsOf(const Image& img, const std::vector<Chunk>& chunks, std::uint32_t primary) {
    std::set<std::uint32_t> out;
    for (const Chunk& c : chunks) {
        if (c.primary != primary) continue;
        for (const Insn& in : DecodeChunk(img, c))
            if (in.IsRipRelative()) out.insert(in.RipTarget());
    }
    return out;
}

// The torch update's ease of the direction: from the movss of
// TorchFollowCameraTime at `s` to the call at `call`, a lea of the player's
// velocity into rdx and of the 0x10 past it into r8.
struct Ease {
    int player;               // the register holding the player
    std::uint32_t velocity;   // offset in the player
    std::uint32_t timeField;  // the RVA the movss reads
};
std::optional<Ease> EaseBefore(const Image& img, std::uint32_t s, std::uint32_t call) {
    const std::vector<Insn> in = Decode(img, s, 16);
    std::optional<std::uint32_t> velocity;
    int player = -1;
    bool r8 = false, reached = false;
    for (const Insn& x : in) {
        if (x.rva == call) {
            reached = true;
            break;
        }
        if (insn::IsLea(x, kRdx) && x.HasMemory() && x.index == Insn::kNone && x.base != insn::kRsp && x.base != Insn::kRip && x.disp > 0) {
            player = x.base;
            velocity = static_cast<std::uint32_t>(x.disp);
        }
        if (insn::IsLea(x, kR8) && x.IsMem(kRdx) && x.disp == 0x10) r8 = true;
    }
    if (!reached || !velocity || !r8) return std::nullopt;
    return Ease{player, *velocity, in[0].RipTarget()};
}

// From `from`, just past the eased direction's store: the body's up loaded
// from the player, then the direction loaded twice, with only SSE work on
// other registers between. Nothing unless all three are there.
std::optional<Torch> LoadsAfter(const Image& img, std::uint32_t from, int player, std::uint32_t primary, std::uint32_t direction) {
    Torch t{primary, 0, direction, {-1, -1}, -1, 0};
    int loads = 0;
    for (const Insn& x : Decode(img, from, 8)) {
        if (loads == 2) {
            t.at = x.rva;
            break;
        }
        const bool movups = x.map == 1 && x.opcode2 == 0x10 && !x.vex && x.rep == 0 && !x.opsize16;
        if (movups && x.IsMem(player) && x.disp == static_cast<std::int64_t>(direction) && x.reg != t.up) {
            t.registers[loads++] = x.reg;
            continue;
        }
        if (movups && x.IsMem(player) && !loads && t.up < 0 && x.disp > 0) {
            t.up = x.reg;
            t.upField = static_cast<std::uint32_t>(x.disp);
            continue;
        }
        // Between the loads only SSE work on other registers: anything
        // else could change what the two hold, or be the up's load missed.
        const bool other = x.map == 1 && !x.vex && x.has_modrm && x.mod == 3 && x.reg != t.registers[0] && x.rm != t.registers[0] &&
                           x.reg != t.up && x.rm != t.up;
        if (!loads || !other) break;
    }
    if (t.at && t.up >= 0) return t;
    return std::nullopt;
}

// The play state's copy of a row from the live camera ([rax + from]) into
// itself ([base + to]), and its test of a cull row against a drawn one.
struct Moved {
    int base;
    std::int64_t from, to;
};
struct Compare {
    std::uint32_t rva, primary;
    int base;
    std::int64_t from, against;
};

bool IsSse(const Insn& x, std::uint8_t op2) { return insn::IsTwoByte(x, op2) && x.rep == 0 && !x.opsize16; }
bool IsOnObject(const Insn& x) { return x.HasMemory() && x.index == Insn::kNone && x.base != insn::kRsp && x.base != Insn::kRip; }

// Every row copy and row test in the functions `fns`, chunk by chunk.
void CopiesAndTests(const Image& img, const std::vector<Chunk>& chunks, const std::set<std::uint32_t>& fns, std::vector<Moved>& copies,
                    std::vector<Compare>& compares) {
    for (const Chunk& c : chunks) {
        if (!fns.count(c.primary)) continue;
        const std::vector<Insn> in = DecodeChunk(img, c);
        std::map<int, std::int64_t> loaded;  // xmm register -> what of [rax] it holds
        for (std::size_t i = 0; i < in.size(); ++i) {
            const Insn& x = in[i];
            if (insn::IsCall(x) || (x.opcode == 0xFF && x.reg == 2)) {
                loaded.clear();
                continue;
            }
            if (IsSse(x, 0x11) && IsOnObject(x)) {
                const auto l = loaded.find(x.reg);
                if (l != loaded.end()) copies.push_back({x.base, l->second, x.disp});
                continue;
            }
            if (IsSse(x, 0x10) && IsOnObject(x)) {
                for (std::size_t j = i + 1; j < in.size() && j <= i + 3; ++j) {
                    const Insn& y = in[j];
                    if (IsSse(y, 0x5C) && y.reg == x.reg && y.IsMem(x.base)) {
                        compares.push_back({x.rva, c.primary, x.base, x.disp, y.disp});
                        break;
                    }
                    if (y.map == 1 && y.has_modrm && y.reg == x.reg) break;
                }
                if (x.base == kRax) {
                    loaded[x.reg] = x.disp;
                    continue;
                }
            }
            // Whatever else writes an SSE register through ModRM.reg; stores
            // (0F 11, 0F 29, 0F 2B) only read it.
            if (x.map == 1 && x.has_modrm && x.opcode2 != 0x11 && x.opcode2 != 0x29 && x.opcode2 != 0x2B) loaded.erase(x.reg);
        }
    }
}

// Each (drawn, cull) pair of blocks one object takes all five drawn rows and
// all five of the camera's own rows into.
std::set<std::pair<std::int64_t, std::int64_t>> CopiedBlocks(const std::vector<Moved>& copies, std::int64_t renderRows) {
    const auto has = [&](int base, std::int64_t from, std::int64_t to) {
        return std::any_of(copies.begin(), copies.end(), [&](const Moved& m) { return m.base == base && m.from == from && m.to == to; });
    };
    std::set<std::pair<std::int64_t, std::int64_t>> blocks;
    for (const Moved& d : copies) {
        if (d.from != renderRows) continue;
        for (const Moved& c : copies) {
            if (c.base != d.base || c.from != 0) continue;
            bool all = true;
            for (int k = 0; k < kRows && all; ++k)
                all = has(d.base, renderRows + kRowBytes * k, d.to + kRowBytes * k) && has(d.base, kRowBytes * k, c.to + kRowBytes * k);
            if (all) blocks.emplace(d.to, c.to);
        }
    }
    return blocks;
}

// Each function and state register that tests all five cull rows against the
// drawn ones close together, trapped at the lowest of the five reads.
std::vector<CullView> CullTests(const std::vector<Compare>& compares, std::int64_t drawn, std::int64_t cull) {
    std::map<std::pair<std::uint32_t, int>, std::vector<std::uint32_t>> tests;  // (function, state register) -> the five reads
    for (int k = 0; k < kRows; ++k)
        for (const Compare& c : compares)
            if (c.from == cull + kRowBytes * k && c.against == drawn + kRowBytes * k) {
                std::vector<std::uint32_t>& reads = tests[{c.primary, c.base}];
                if (static_cast<int>(reads.size()) == k) reads.push_back(c.rva);
            }
    std::vector<CullView> found;
    for (const auto& [key, reads] : tests) {
        if (reads.size() != static_cast<std::size_t>(kRows)) continue;
        const auto [lo, hi] = std::minmax_element(reads.begin(), reads.end());
        if (*hi - *lo > kCullTestSpan) continue;
        found.push_back({*lo, key.second, static_cast<std::uint32_t>(drawn), static_cast<std::uint32_t>(cull)});
    }
    return found;
}

}  // namespace

// The crosshair gui: the HUD loads UI\HUD\HUDCROSSHAIR.MXML into a gui of its
// own (`lea rdx, name; lea rcx, [hud + gui]; call load`), and draws it from one
// other place, `lea rcx, [hud + gui]; call render` (no-mans-sky-headtracking
// Headstart's notes "Reticle lifetime and station dot": HUD +0x204c0).
void FindCrosshair(const Image& img, const std::vector<Chunk>& chunks, Resolved& r) {
    static const char kName[] = "UI\\HUD\\HUDCROSSHAIR.MXML";
    const std::vector<std::uint32_t> names = img.Find(img.Rdata(), kName, sizeof(kName));
    if (names.size() != 1) {
        r.notes.push_back(Format("discovery: no crosshair: %zu copies of %s", names.size(), kName));
        return;
    }
    const Section& text = img.Text();
    // lea r64, [rip + name]
    std::vector<std::uint32_t> refs;
    for (std::uint32_t i = text.rva; i + 7 <= text.rva + text.size; ++i) {
        const std::uint8_t rex = img.U8(i);
        if ((rex != 0x48 && rex != 0x4C) || img.U8(i + 1) != 0x8D || (img.U8(i + 2) & 0xC7) != 0x05) continue;
        if (RipTargetAt(img, i, 3, 7) == names[0]) refs.push_back(i);
    }
    if (refs.size() != 1) {
        r.notes.push_back(Format("discovery: no crosshair: the gui's name is used from %zu places", refs.size()));
        return;
    }
    const std::vector<Insn> load = Decode(img, refs[0], 3);
    if (load.size() < 3 || !insn::IsLea(load[1], kRcx) || !load[1].HasMemory() || load[1].index != Insn::kNone || load[1].disp <= 0 ||
        !insn::IsCall(load[2])) {
        r.notes.push_back("discovery: no crosshair: the HUD no longer loads the gui into one of its own");
        return;
    }
    const std::uint32_t gui = static_cast<std::uint32_t>(load[1].disp);
    const std::uint32_t loader = PrimaryAt(chunks, refs[0]);
    std::vector<std::pair<std::uint32_t, std::uint32_t>> draws;  // render, return
    for (const std::uint32_t hit : img.Find(text, &gui, 4)) {
        if (hit < 3) continue;
        const std::uint32_t at = hit - 3;
        const std::vector<Insn> two = Decode(img, at, 2);
        if (two.size() < 2 || two[0].rva != at || !insn::IsLea(two[0], kRcx) || two[0].disp != gui || two[0].index != Insn::kNone) continue;
        if (!insn::IsCall(two[1]) || PrimaryAt(chunks, at) == loader) continue;
        draws.emplace_back(two[1].target, two[1].rva + two[1].len);
    }
    if (draws.size() != 1) {
        r.notes.push_back(Format("discovery: no crosshair: the gui at HUD +0x%X is drawn from %zu places outside its loader", gui, draws.size()));
        return;
    }
    std::string why;
    const std::optional<NGuiLayout> layout = FindNGuiLayout(img, chunks, gui, why);
    if (!layout) {
        r.notes.push_back("discovery: no crosshair: the NGui layout it is moved through was not found: " + why);
        return;
    }
    const std::optional<CanvasRule> canvas = CanvasRuleOf(FunctionCode(img, chunks, draws[0].first), r.globals, why);
    if (!canvas) {
        r.notes.push_back("discovery: no crosshair: how the render sizes the gui's canvas was not found: " + why);
        return;
    }
    r.crosshair = Crosshair{draws[0].first, draws[0].second, gui, *layout, *canvas};
}

// The player's torch update: the one place the engine eases the torch's
// direction toward the camera's over TorchFollowCameraTime, then lays the beam
// out from it relative to the body (the update whose function also reads
// TorchFollowCameraPitch and TorchRotation from the same player globals):
//     movss xmm0, [rip + globals + TorchFollowCameraTime]
//     lea rdx, [player + velocity]; ... lea r8, [rdx + 0x10] ... call ease
//     movups xmm0, [rax]; movups [r8], xmm0
//   join:                                  ; reached when the easing is skipped too
//     movups xmmU, [player + up]           ; the body's up, which the direction is laid out against
//     movups xmmA, [player + direction]; (register-only ops on others) movups xmmB, [player + direction]
//   at:
void FindTorch(const Image& img, const std::vector<Chunk>& chunks, Resolved& r) {
    const std::vector<std::optional<std::uint32_t>> fields =
        ReflectedFloats(img, {"TorchFollowCameraTime", "TorchFollowCameraPitch", "TorchRotation"});
    if (!fields[0] || !fields[1] || !fields[2]) {
        r.notes.push_back("discovery: no torch: the player globals' torch fields are not registered as floats");
        return;
    }
    const std::uint32_t time = *fields[0], pitch = *fields[1], rotation = *fields[2];
    static const std::uint8_t kStore[] = {0x0F, 0x10, 0x00, 0x41, 0x0F, 0x11, 0x00};  // movups xmm0,[rax]; movups [r8],xmm0
    std::vector<Torch> found;
    for (const std::uint32_t store : img.Find(img.Text(), kStore, sizeof(kStore))) {
        if (store < img.Text().rva + kEaseWithin || img.U8(store - 5) != 0xE8) continue;
        const std::uint32_t call = store - 5;
        for (std::uint32_t s = call - kEaseWithin; s < call; ++s) {
            // movss xmm0, [rip + d]
            if (img.U8(s) != 0xF3 || img.U8(s + 1) != 0x0F || img.U8(s + 2) != 0x10 || img.U8(s + 3) != 0x05) continue;
            const std::optional<Ease> ease = EaseBefore(img, s, call);
            if (!ease) continue;
            const std::uint32_t globals = ease->timeField - time;
            const std::uint32_t primary = PrimaryAt(chunks, call);
            if (!primary) continue;
            const std::set<std::uint32_t> reads = RipReadsOf(img, chunks, primary);
            if (!reads.count(globals + pitch) || !reads.count(globals + rotation)) continue;
            if (const std::optional<Torch> t = LoadsAfter(img, store + sizeof(kStore), ease->player, primary, ease->velocity + kDirectionPastVelocity))
                found.push_back(*t);
            break;
        }
    }
    if (found.size() != 1) {
        r.notes.push_back(Format("discovery: no torch: %zu places ease the torch toward the camera and lay the beam out from it", found.size()));
        return;
    }
    r.torch = found[0];
}

// The renderer's cull camera (CullView). The play state's update copies the
// live camera into itself, its drawn rows and then its own rows:
//     call [rax + slot]; movups xmmN, [rax + rows + 0x10k]; movups [S + drawn + 0x10k], xmmN   k = 0..4
//     call [rax + slot]; movups xmmN, [rax + 0x10k];        movups [S + cull + 0x10k], xmmN
// and its render, before handing both to the graphics manager's view, tests
// them row by row:
//     movups xmmA, [S + cull + 0x10k]; (up to two others); subps xmmA, [S + drawn + 0x10k]
// The lowest-addressed of those five reads is where the trap goes: on every
// build read so far it is also the first run, row 4's, and the render reads
// the cull rows nowhere before it. Steam's 2026-09-17, 09-21,
// 09-30 and 11-04 builds give drawn +0x560 and cull +0x5B0 (nms_tests.cpp).
void FindCullView(const Image& img, const std::vector<Chunk>& chunks, Resolved& r) {
    std::uint32_t vt = 0;
    std::string why;
    if (!Vtable(img, kPlayState, vt, why)) {
        r.notes.push_back("discovery: no cull camera: " + why);
        return;
    }
    std::set<std::uint32_t> fns;
    for (int s = 0, n = SlotCount(img, vt); s < n; ++s) fns.insert(Slot(img, vt, s));
    std::vector<Moved> copies;
    std::vector<Compare> compares;
    CopiesAndTests(img, chunks, fns, copies, compares);
    const std::set<std::pair<std::int64_t, std::int64_t>> blocks = CopiedBlocks(copies, r.renderRows);
    if (blocks.size() != 1) {
        r.notes.push_back(Format("discovery: no cull camera: the play state copies the live camera's drawn and own rows into %zu places", blocks.size()));
        return;
    }
    const auto [drawn, cull] = *blocks.begin();
    const std::vector<CullView> found = CullTests(compares, drawn, cull);
    if (found.size() != 1) {
        r.notes.push_back(Format("discovery: no cull camera: %zu places in the play state test its cull camera against the drawn one", found.size()));
        return;
    }
    r.cullView = found[0];
}

}  // namespace uht::nms::discover
