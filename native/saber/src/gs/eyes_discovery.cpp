// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "eyes_discovery.h"

#include "light_results.h"

#include <algorithm>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <tuple>
#include <vector>

namespace uht::saber::gs {
namespace {

using namespace x64;
using Code = std::map<unsigned, Instruction>;
using At = Code::const_iterator;

constexpr unsigned kRcx = 1, kRdx = 2, kRsp = 4, kR8 = 8;
constexpr unsigned kPictureInPicture = 1u << 6, kPlayers = 1u << 4, kToScreen = 1u << 14;

unsigned Only(const std::set<unsigned>& found, const char* what) {
    if (found.size() != 1) throw Rejected(std::string(what) + (found.empty() ? " was not found" : " is ambiguous"));
    return *found.begin();
}

const Code& Whole(const Image& image, unsigned root, const char* what) {
    const Function& f = image.Code(root);
    if (!f.complete) throw Rejected(std::string(what) + " cannot be read to its end");
    return f.code;
}

bool Is(const Instruction& i, unsigned char opcode) { return i.h.opcode == opcode; }
bool IsMemory(const Instruction& i) { return (i.h.flags & F_MODRM) && i.h.modrm_mod != 3; }
bool Loads64(const Instruction& i) { return Is(i, 0x8b) && i.h.rex_w && IsMemory(i); }
bool LoadsGlobal(const Instruction& i, unsigned reg) { return Loads64(i) && i.Rip() && i.Reg() == reg; }
bool SetsImmediate(const Instruction& i) { return i.h.opcode >= 0xb8 && i.h.opcode <= 0xbf && !i.h.rex_w; }
unsigned SetReg(const Instruction& i) { return (i.h.opcode & 7u) + 8u * i.h.rex_b; }
// cmp/add/sub r/m, imm
bool Group1(const Instruction& i, unsigned operation) { return (Is(i, 0x81) || Is(i, 0x83)) && i.h.modrm_reg == operation; }

unsigned Target(const Instruction& i) { return static_cast<unsigned>(i.Target()); }
unsigned Global(const Instruction& i) { return static_cast<unsigned>(i.RipTarget()); }

// The last instruction of the `most` before `call` that `wanted` is true of.
template <class F>
std::optional<Instruction> Before(const Code& code, At call, int most, F wanted) {
    while (call != code.begin() && most-- > 0) {
        --call;
        if (wanted(call->second)) return call->second;
        if (call->second.Call()) break;
    }
    return std::nullopt;
}

void FindDrawing(const Image& image, EyesCode& out) {
    out.drawView = Only(image.Named("Render View: Cam%d | %s | %dx%d"), "the function that draws a view");
    out.drawScene = Only(image.Referencing(out.drawView), "the caller of the function that draws a view");
    const Code& scene = Whole(image, out.drawScene, "the function that draws the scene");

    // test rax, imm32 of a view's flags, one of which is the picture in picture's: which views the second loop leaves out.
    const auto flags = std::find_if(scene.begin(), scene.end(), [](const auto& c) {
        const Instruction& i = c.second;
        return Is(i, 0xa9) && i.h.rex_w && (i.h.imm.imm32 & kPictureInPicture);
    });
    Require(flags != scene.end(), "the loop over the full views was not found");
    const auto loaded = Before(scene, flags, 3, [](const Instruction& i) { return Loads64(i); });
    Require(loaded.has_value(), "the views' flags are not loaded");
    out.views = static_cast<unsigned>(loaded->Disp());

    const auto count = Before(scene, flags, 14, [](const Instruction& i) { return Is(i, 0x39) && !i.h.rex_w && i.Base() == static_cast<int>(kRcx); });
    const auto frame = Before(scene, flags, 14, [](const Instruction& i) { return LoadsGlobal(i, kRcx); });
    Require(count && frame, "the count of the views was not found");
    out.viewCount = static_cast<unsigned>(count->Disp());
    out.frame = Global(*frame);

    std::set<unsigned> sizes;
    for (auto at = flags; at != scene.end(); ++at) {
        const Instruction& i = at->second;
        if (Group1(i, 0) && i.h.rex_w && i.h.modrm_mod == 3 && i.Immediate() > 0x400) sizes.insert(static_cast<unsigned>(i.Immediate()));
    }
    out.viewSize = Only(sizes, "the size of a view");
}

void FindPlayersView(const Image& image, EyesCode& out) {
    std::set<unsigned> makers, returns, flags, counts, builders;
    for (const unsigned named : image.Named("PIP camera cannot be created, because camList is full")) {
        const Code& code = Whole(image, named, "a function that makes views");
        // cmp dword [list + count], 64
        for (const auto& [at, i] : code) {
            if (Group1(i, 7) && i.Base() >= 0 && i.Immediate() == 64 && i.Disp() > 0x1000) makers.insert(named), counts.insert(static_cast<unsigned>(i.Disp()));
        }
    }
    out.makeView = Only(makers, "the function that makes a view");
    out.listCount = Only(counts, "the count in the list of views");
    // Asked for the slot -1, it takes the next one: mov slot, [list + slots]; ...; mov [list + slots], one more
    std::set<unsigned> slots;
    const Code& maker = image.Code(out.makeView).code;
    for (auto at = maker.begin(); at != maker.end(); ++at) {
        if (!Group1(at->second, 7) || at->second.h.modrm_mod != 3 || at->second.Immediate() != -1) continue;
        unsigned taken = 0;
        int steps = 0;
        for (auto next = std::next(at); next != maker.end() && steps < 8; ++next, ++steps) {
            const Instruction& i = next->second;
            if (i.h.rex_w || !IsMemory(i) || i.Disp() <= static_cast<int>(out.listCount)) continue;
            if (Is(i, 0x8b)) taken = static_cast<unsigned>(i.Disp());
            if (Is(i, 0x89) && taken == static_cast<unsigned>(i.Disp())) slots.insert(taken);
        }
    }
    out.listSlots = Only(slots, "the count of the views' slots");
    // It is made on the stack, and put in the list by copy(to, view, size). shl name, 32; or name, slot; mov [view + viewName], name
    std::map<int, std::set<unsigned>> views;  // by the register that they are at
    std::set<unsigned> names;
    for (auto at = maker.begin(); at != maker.end(); ++at) {
        const Instruction& i = at->second;
        if (SetsImmediate(i) && SetReg(i) == kR8 && i.Immediate() == static_cast<int>(out.viewSize)) {
            const auto from = Before(maker, at, 3, [](const Instruction& b) { return Is(b, 0x8d) && b.h.rex_w && b.Reg() == kRdx && b.Base() >= 0; });
            if (from) views[from->Base()].insert(static_cast<unsigned>(from->Disp()));
        }
    }
    Require(views.size() == 1, "where a view is made was not found");
    const auto& [madeAt, made] = *views.begin();
    for (auto at = maker.begin(); at != maker.end(); ++at) {
        const Instruction& i = at->second;
        if (!Is(i, 0xc1) || !i.h.rex_w || i.h.modrm_reg != 4 || i.h.imm.imm8 != 32) continue;
        int steps = 0;
        for (auto next = std::next(at); next != maker.end() && steps < 4; ++next, ++steps)
            if (Is(next->second, 0x89) && next->second.h.rex_w && IsMemory(next->second) && next->second.Base() == madeAt) names.insert(static_cast<unsigned>(next->second.Disp()));
    }
    out.viewName = Only(names, "what a view is known by") - Only(made, "where a view is made");
    Require(out.viewName < out.viewSize, "what a view is known by is not in it");
    for (const unsigned caller : image.Referencing(out.makeView)) {
        const Code& code = Whole(image, caller, "a caller of the function that makes a view");
        for (auto at = code.begin(); at != code.end(); ++at) {
            if (!at->second.Call() || Target(at->second) != out.makeView) continue;
            const auto given = Before(code, at, 40, [](const Instruction& i) { return SetsImmediate(i) && SetReg(i) == kR8; });
            if (!given) continue;
            const auto v = static_cast<unsigned>(given->Immediate());
            if ((v & kPlayers) && (v & kToScreen) && !(v & kPictureInPicture)) returns.insert(at->second.next), flags.insert(v), builders.insert(caller);
        }
    }
    out.playerViewReturn = Only(returns, "the call that makes the player's view");
    out.playerViewFlags = Only(flags, "the flags of the player's view");
    out.buildFrame = Only(builders, "the function that makes the player's view");
}

void FindKept(const Image& image, EyesCode& out) {
    const Code& build = Whole(image, out.buildFrame, "the function that makes the player's view");
    const auto after = build.find(out.playerViewReturn);
    Require(after != build.end(), "what follows the player's view was not found");
    // cmp byte [scene + hasKept], r8 and the first that is loaded after it, 16 bytes at a time
    auto at = after;
    const auto kept = [](const Instruction& i) { return Is(i, 0x38) && IsMemory(i) && i.Base() >= 0 && i.Disp() > 0x80; };
    for (int left = 12; left-- > 0 && at != build.end() && !kept(at->second);) ++at;
    Require(at != build.end() && kept(at->second), "what the scene keeps between frames was not found");
    out.hasKept = static_cast<unsigned>(at->second.Disp());
    const int scene = at->second.Base();
    for (int left = 8; left-- > 0 && at != build.end(); ++at) {
        const Instruction& i = at->second;
        if (i.h.opcode == 0x0f && i.h.opcode2 == 0x10 && i.Base() == scene && i.Disp() > 0 && (!out.kept || i.Disp() < static_cast<int>(out.kept)))
            out.kept = static_cast<unsigned>(i.Disp());
    }
    Require(out.kept && out.kept < out.hasKept && out.hasKept - out.kept < 0x1000, "what the scene keeps between frames was not found");

    // mov eax, [count]; test eax, eax; jle, and something between them, before the player's view
    std::set<unsigned> counts;
    for (auto b = build.begin(); b != after; ++b) {
        if (!Is(b->second, 0x8b) || b->second.h.rex_w || !b->second.Rip()) continue;
        auto to = std::next(b);
        bool tested = false;
        for (int left = 3; left-- > 0 && to != after; ++to) {
            const Instruction& i = to->second;
            if (Is(i, 0x85) && i.h.modrm_mod == 3 && i.Reg() == b->second.Reg()) tested = true;
            else if (tested && (Is(i, 0x7e) || (Is(i, 0x0f) && i.h.opcode2 == 0x8e))) counts.insert(Global(b->second));
        }
    }
    out.cameraCallbacks = Only(counts, "the callbacks on the camera");

    // cmp byte [global], r8; jne near
    std::set<std::pair<unsigned, unsigned>> ends;
    for (auto b = after; b != build.end(); ++b) {
        const auto jump = std::next(b);
        if (jump != build.end() && Is(b->second, 0x38) && b->second.Rip() && Is(jump->second, 0x0f) && jump->second.h.opcode2 == 0x85)
            ends.emplace(b->first, Target(jump->second));
    }
    Require(ends.size() == 1 && ends.begin()->second > ends.begin()->first && build.contains(ends.begin()->second), "where the small pictures begin was not found");
    std::tie(out.smallPictures, out.noSmallPictures) = *ends.begin();
}

// Picks the row in use: whichever has both numbers it is given, or -1. It calls nothing, so it has no unwind entry.
bool PicksRow(const Image& image, unsigned function, EyesCode& out) {
    unsigned rows = 0, count = 0, row = 0, size = 0, at = function;
    for (int left = 24; left-- > 0 && image.text.Contains(at);) {
        const Instruction i = image.Decode(at);
        if (i.Call() || Is(i, 0xcc)) break;
        if (Loads64(i) && i.Base() == static_cast<int>(kRcx)) rows = static_cast<unsigned>(i.Disp());
        else if (Is(i, 0x8b) && i.Base() == static_cast<int>(kRcx)) count = static_cast<unsigned>(i.Disp());
        else if (Is(i, 0xc7) && i.Base() == static_cast<int>(kRcx) && i.Immediate() == -1) row = static_cast<unsigned>(i.Disp());
        else if (i.h.rex_w && Is(i, 0x05)) size = i.h.imm.imm32;
        at = i.next;
    }
    if (!rows || !count || !row || !size) return false;
    out.rows = rows, out.rowCount = count, out.row = row, out.rowSize = size;
    return true;
}

void FindPictures(const Image& image, EyesCode& out) {
    std::set<unsigned> pickers, owners;
    const Code& scene = image.Code(out.drawScene).code;
    for (auto at = scene.begin(); at != scene.end(); ++at) {
        if (!at->second.Call() || !PicksRow(image, Target(at->second), out)) continue;
        pickers.insert(Target(at->second));
        const auto owner = Before(scene, at, 12, [](const Instruction& i) { return LoadsGlobal(i, kRcx); });
        if (owner) owners.insert(Global(*owner));
    }
    Only(pickers, "the function that picks a size of pictures");
    out.pictures = Only(owners, "the engine's pictures");

    // Adds a row: it goes over all of them for the size first, and is the only one that sizes the last of them. The other of the
    // two counts one less.
    std::set<unsigned> adders, removers;
    for (const auto& [root, ranges] : image.Functions()) {
        unsigned bytes = 0;
        for (const Range r : ranges) bytes += r.end - r.begin;
        if (bytes < 0x80 || bytes > 0x400 || root > out.drawScene + 0x2000000) continue;
        const auto raw = [&](unsigned value) {
            for (const Range r : ranges)
                for (unsigned at = r.begin; at + 4 <= r.end; ++at)
                    if (image.Read<unsigned>(at) == value) return true;
            return false;
        };
        if (!raw(out.rowCount) || !raw(out.rows) || !raw(out.rowSize) || raw(out.row)) continue;
        const Code& code = image.Code(root).code;
        bool grows = false, compares = false, shrinks = false;
        for (const auto& [at, i] : code) {
            grows |= Is(i, 0xff) && i.h.modrm_reg == 0 && !i.h.rex_w && IsMemory(i);
            shrinks |= Is(i, 0xff) && i.h.modrm_reg == 1 && !i.h.rex_w && IsMemory(i) && i.Disp() == static_cast<int>(out.rowCount);
            compares |= Is(i, 0x39) && !i.h.rex_w && IsMemory(i) && i.Disp() == 4;
        }
        if (grows && compares) adders.insert(root);
        if (shrinks && !grows) removers.insert(root);
    }
    out.addRow = Only(adders, "the function that adds a size of pictures");
    out.removeRow = Only(removers, "the function that takes a size of pictures away");

    // mov rdx, [rcx + rows]; cmp byte [rdx + enlarges], 0; je; lea rax, [rdx + enlarges + 4]; ret
    std::set<unsigned> enlarges;
    for (unsigned at = image.text.begin; image.text.Contains(at, 24); ++at) {
        const auto* b = image.Bytes() + at;
        if (b[0] == 0x48 && b[1] == 0x8b && b[2] == 0x91 && image.Read<unsigned>(at + 3) == out.rows && b[7] == 0x80 && b[8] == 0xba && b[13] == 0 && b[14] == 0x74 &&
            b[16] == 0x48 && b[17] == 0x8d && b[18] == 0x82 && image.Read<unsigned>(at + 19) == image.Read<unsigned>(at + 9) + 4 && b[23] == 0xc3)
            enlarges.insert(image.Read<unsigned>(at + 9));
    }
    out.enlarges = Only(enlarges, "whether some pictures are of another size");
}

// What the scene does around a small view, which is of a size of its own.
void FindSmallViews(const Image& image, EyesCode& out) {
    const Code& scene = Whole(image, out.drawScene, "the function that draws the scene");
    std::set<unsigned> cells, on, off, sizes, switches, takers, givers, places, finishes;
    for (auto at = scene.begin(); at != scene.end(); ++at) {
        const Instruction& i = at->second;
        if (!i.Call() || !image.text.Contains(Target(i), 24)) continue;
        // lea rcx, [cells]; call. mov byte [rcx + cellsOn], 1; lea rdx, [rcx + cellSize], or mov byte [rcx + cellsOn], 0; ret
        const Instruction first = image.Decode(Target(i)), second = image.Decode(first.next), third = image.Decode(second.next);
        const auto switches_ = [](const Instruction& x) { return Is(x, 0xc6) && x.Base() == static_cast<int>(kRcx); };
        const auto of = Before(scene, at, 3, [](const Instruction& x) { return Is(x, 0x8d) && x.h.rex_w && x.Rip() && x.Reg() == kRcx; });
        if (of && switches_(second) && second.h.imm.imm8 == 1 && Is(third, 0x8d) && third.Base() == static_cast<int>(kRcx))
            on.insert(Target(i)), cells.insert(Global(*of)), switches.insert(static_cast<unsigned>(second.Disp())), sizes.insert(static_cast<unsigned>(third.Disp()));
        if (of && switches_(first) && first.h.imm.imm8 == 0 && Is(second, 0xc3))
            off.insert(Target(i)), cells.insert(Global(*of)), switches.insert(static_cast<unsigned>(first.Disp()));

        if (!Before(scene, at, 4, [&](const Instruction& x) { return LoadsGlobal(x, kRcx) && Global(x) == out.pictures; })) continue;
        // lea edx, [r8 + which]; call; mov [renderer + finishes], rax
        const auto which = Before(scene, at, 2, [](const Instruction& x) { return Is(x, 0x8d) && !x.h.rex_w && x.Reg() == kRdx && x.Base() == static_cast<int>(kR8); });
        const auto next = std::next(at);
        if (which && next != scene.end() && Is(next->second, 0x89) && next->second.h.rex_w && next->second.Reg() == 0 && next->second.Base() >= 0)
            takers.insert(Target(i)), places.insert(static_cast<unsigned>(next->second.Disp()));
        else if (which) finishes.insert(static_cast<unsigned>(which->Disp()));
    }
    out.cells = Only(cells, "the cells of a view's picture");
    out.sizeCells = Only(on, "what sizes the cells of a view's picture");
    out.ownCells = Only(off, "what goes back to the cells of the game's own picture");
    out.cellSize = Only(sizes, "the size that the cells are for");
    out.cellsOn = Only(switches, "which cells are in use");
    Require(out.cellsOn > out.cellSize && out.cellsOn - out.cellSize < 0x100, "the cells for a view of another size were not found");
    // mov rcx, renderer; call, which asks twice how large the pictures in use are
    const auto asksSize = [&](unsigned at) {
        // movsxd rax, dword [rcx + row]; imul rax, rax, rowSize; add rax, [rcx + rows]; ret
        const auto* const b = image.Bytes() + at;
        return image.text.Contains(at, 22) && b[0] == 0x48 && b[1] == 0x63 && b[2] == 0x81 && image.Read<unsigned>(at + 3) == out.row && b[7] == 0x48 && b[8] == 0x69 &&
               image.Read<unsigned>(at + 10) == out.rowSize && b[14] == 0x48 && b[15] == 0x03 && b[16] == 0x81 && image.Read<unsigned>(at + 17) == out.rows && b[21] == 0xc3;
    };
    std::set<unsigned> tiles;
    for (auto at = scene.begin(); at != scene.end(); ++at) {
        const Instruction& i = at->second;
        if (!i.Call() || !image.text.Contains(Target(i), 24) || image.Root(Target(i)) != Target(i) ||
            !Before(scene, at, 1, [](const Instruction& x) { return Is(x, 0x8b) && x.h.rex_w && x.h.modrm_mod == 3 && x.Reg() == kRcx; }))
            continue;
        const Code& sizer = image.Code(Target(i)).code;
        if (sizer.size() < 80 && std::ranges::count_if(sizer, [&](const auto& x) { return x.second.Call() && asksSize(Target(x.second)); }) == 2) tiles.insert(Target(i));
    }
    out.sizeTiles = Only(tiles, "what sizes the tiles that lights are sorted by");
    out.takePicture = Only(takers, "what takes a picture of a size");
    out.finishes = Only(places, "the picture that a view is finished with");
    out.finish = Only(finishes, "which picture the player's view is finished with");
    for (auto at = scene.begin(); at != scene.end(); ++at) {
        const Instruction& i = at->second;
        if (i.Call() && Before(scene, at, 5, [&](const Instruction& x) { return Loads64(x) && x.Reg() == kRdx && x.Disp() == static_cast<int>(out.finishes); }) &&
            Before(scene, at, 4, [&](const Instruction& x) { return LoadsGlobal(x, kRcx) && Global(x) == out.pictures; }))
            givers.insert(Target(i));
    }
    out.givePicture = Only(givers, "what gives a picture back");

    // movups [renderer + last], xmm0 ... call DrawView; movups xmm0, [renderer + next] ... add kept, next - last
    std::set<std::pair<unsigned, unsigned>> kept;
    for (auto at = scene.begin(); at != scene.end(); ++at) {
        if (!at->second.Call() || Target(at->second) != out.drawView) continue;
        const auto moves = [](const Instruction& i, unsigned way) { return Is(i, 0x0f) && i.h.opcode2 == way && !i.h.p_rep && !i.h.p_66 && IsMemory(i) && i.Base() >= 0 && i.Disp() > 0x80; };
        unsigned last = 0, next = 0;
        auto to = at;
        for (int left = 20; left-- > 0 && to != scene.begin();) {
            --to;
            if (to->second.Call()) break;
            if (moves(to->second, 0x11)) last = static_cast<unsigned>(to->second.Disp());
        }
        to = std::next(at);
        for (int left = 50; left-- > 0 && to != scene.end(); ++to) {
            const Instruction& i = to->second;
            if (!next && moves(i, 0x10)) next = static_cast<unsigned>(i.Disp());
            if (last && next > last && Group1(i, 0) && i.h.rex_w && i.h.modrm_mod == 3 && i.Immediate() == static_cast<int>(next - last)) kept.emplace(last, next);
        }
    }
    Require(kept.size() == 1 && (kept.begin()->second - kept.begin()->first) % sizeof(void*) == 0, "what a view keeps for the next frame was not found");
    std::tie(out.last, out.next) = *kept.begin();
}

// The one function that asks how large the game's own row is for this has the clouds begin a view: it notes the size with the
// rest of what it keeps, and gives back the pictures that are of no more use.
void FindClouds(const Image& image, EyesCode& out) {
    std::set<unsigned> askers;
    for (unsigned at = image.text.begin; image.text.Contains(at, 20); ++at) {
        // mov rdx, [rcx + rows]; movsxd rax, dword [rdx + 12]; add rax, 2; lea rax, [rdx + rax * 8]; ret
        constexpr unsigned char kAsks[] = {0x48, 0x63, 0x42, 0x0c, 0x48, 0x83, 0xc0, 0x02, 0x48, 0x8d, 0x04, 0xc2, 0xc3};
        const auto* b = image.Bytes() + at;
        if (b[0] == 0x48 && b[1] == 0x8b && b[2] == 0x91 && image.Read<unsigned>(at + 3) == out.rows && std::equal(std::begin(kAsks), std::end(kAsks), b + 7)) askers.insert(at);
    }
    const unsigned begins = Only(image.Referencing(Only(askers, "how large the clouds are")), "what begins the clouds of a view");
    const Code& code = Whole(image, begins, "what begins the clouds of a view");
    std::set<unsigned> pictures, last;
    for (auto at = code.begin(); at != code.end(); ++at) {
        const Instruction& i = at->second;
        if (!i.Call()) continue;
        if (Target(i) == out.givePicture) {
            // mov rdx, [clouds + which * 8 + pictures]
            const auto given = Before(code, at, 5, [](const Instruction& x) { return Loads64(x) && x.Reg() == kRdx && !x.Rip(); });
            if (given) pictures.insert(static_cast<unsigned>(given->Disp()));
        } else if (askers.contains(Target(i))) {
            // mov ecx, [clouds + which]
            const auto which = std::next(at);
            if (which != code.end() && Is(which->second, 0x8b) && !which->second.h.rex_w && which->second.Base() >= 0) last.insert(static_cast<unsigned>(which->second.Disp()));
        }
    }
    const unsigned which = Only(last, "which of the clouds' pictures are the last view's");
    Require(pictures.size() == 2 && *pictures.rbegin() == *pictures.begin() + 2 * sizeof(void*) && which > *pictures.rbegin() && which < *pictures.begin() + 0x80,
            "the clouds' pictures were not found");

    std::set<unsigned> owners;
    for (const unsigned caller : image.Referencing(begins)) {
        const Code& calls = image.Code(caller).code;
        for (auto at = calls.begin(); at != calls.end(); ++at) {
            if (!at->second.Call() || Target(at->second) != begins) continue;
            const auto of = Before(calls, at, 4, [](const Instruction& x) { return Is(x, 0x8d) && x.h.rex_w && x.Rip() && x.Reg() == kRcx; });
            if (of) owners.insert(Global(*of));
        }
    }
    out.clouds = Only(owners, "the clouds");
    out.cloudsFrom = *pictures.begin(), out.cloudsTo = which + sizeof(int);
}

void FindFrameSteps(const Image& image, EyesCode& out) {
    const Code& view = Whole(image, out.drawView, "the function that draws a view");

    std::map<unsigned, unsigned> floats;
    for (const auto& [at, i] : view)
        if (i.h.opcode == 0x0f && i.h.opcode2 == 0x10 && i.h.p_rep == 0xf3 && i.Rip() && image.data.Contains(i.RipTarget(), 4)) ++floats[Global(i)];
    unsigned most = 0, next = 0;
    for (const auto& [global, times] : floats) {
        if (times > most) next = most, most = times, out.timeStep = global;
        else if (times > next) next = times;
    }
    Require(most >= 8 && next * 3 <= most, "the time step was not found");

    // The time step is the fourth argument, after the commands and the view, of the one call that has it there last.
    std::set<unsigned> lights;
    for (auto at = view.begin(); at != view.end(); ++at) {
        const Instruction& i = at->second;
        if (!(i.h.opcode == 0x0f && i.h.opcode2 == 0x10 && i.Rip() && Global(i) == out.timeStep && i.Reg() == 3)) continue;
        auto call = at;
        for (int k = 0; k < 8 && call != view.end() && !call->second.Call(); ++k) ++call;
        if (call == view.end() || !call->second.Call()) continue;
        const auto owner = Before(view, call, 8, [](const Instruction& x) { return LoadsGlobal(x, kRcx); });
        const auto fifth = Before(view, call, 8, [](const Instruction& x) { return Is(x, 0x89) && x.Base() == 4 && x.Disp() == 0x20; });
        if (owner && !fifth) lights.insert(Target(call->second));
    }
    out.stepLight = Only(lights, "the step of the bounced light");

    // shr al, 4; test al, 1, of the view's flags ... cmp byte [renderer + begun], 0 ... mov byte [renderer + begun], 1, in what a
    // view calls time and again
    std::map<unsigned, int> called;
    for (const auto& [at, i] : view)
        if (i.Call() && image.text.Contains(Target(i), 16) && image.Root(Target(i)) == Target(i)) ++called[Target(i)];
    std::set<std::pair<unsigned, unsigned>> begun;
    for (const auto& [target, times] : called) {
        if (times < 5) continue;
        const Code& code = image.Code(target).code;
        if (std::ranges::none_of(code, [](const auto& x) { return Is(x.second, 0xc0) && x.second.h.modrm_reg == 5 && 1u << x.second.h.imm.imm8 == kPlayers; })) continue;
        for (const auto& [at, i] : code) {
            if (!Is(i, 0x80) || i.h.modrm_reg != 7 || i.h.imm.imm8 != 0 || i.Base() < 0) continue;
            if (std::ranges::any_of(code, [&](const auto& x) { return Is(x.second, 0xc6) && x.second.h.imm.imm8 == 1 && x.second.Base() == i.Base() && x.second.Disp() == i.Disp(); }))
                begun.emplace(target, static_cast<unsigned>(i.Disp()));
        }
    }
    if (begun.size() != 1) throw Rejected("what begins the next frame was not found");
    std::tie(out.beginNext, out.nextBegun) = *begun.begin();
    // Before that compare, two of bytes of its own; after it, lea rdx, [ready]; lea rcx, [waiter]; call
    std::vector<unsigned> held;
    std::set<std::tuple<unsigned, unsigned, unsigned>> waits;
    const Code& asked = image.Code(out.beginNext).code;
    bool past = false;
    for (auto at = asked.begin(); at != asked.end(); ++at) {
        const Instruction& i = at->second;
        if (Is(i, 0x80) && i.h.modrm_reg == 7 && i.h.imm.imm8 == 0) {
            if (i.Rip() && !past) held.push_back(Global(i));
            past |= !i.Rip() && static_cast<unsigned>(i.Disp()) == out.nextBegun;
        }
        if (!i.Call()) continue;
        const auto given = [&](unsigned reg) { return Before(asked, at, 3, [&](const Instruction& x) { return Is(x, 0x8d) && x.h.rex_w && x.Rip() && x.Reg() == reg; }); };
        const auto waiter = given(kRcx), ready = given(kRdx);
        if (waiter && ready) waits.emplace(Target(i), Global(*waiter), Global(*ready));
    }
    Require(held.size() == 2 && waits.size() == 1, "how the next frame is waited for was not found");
    std::ranges::copy(held, out.nextHeld.begin());
    std::tie(out.awaitNext, out.nextWaiter, out.nextReady) = *waits.begin();

    // mov eax, [settings]; bt eax, 13 ... ret, with no unwind entry
    std::set<unsigned> gates;
    for (const auto& [at, i] : view) {
        if (!i.Call() || !image.text.Contains(Target(i), 16)) continue;
        const Instruction load = image.Decode(Target(i));
        if (!Is(load, 0x8b) || !load.Rip()) continue;
        const Instruction bit = image.Decode(load.next);
        if (Is(bit, 0x0f) && bit.h.opcode2 == 0xba && bit.h.imm.imm8 == 13) gates.insert(Target(i));
    }
    out.simulates = Only(gates, "the simulation on the graphics card");

    // cmp byte [none], 0 ... mov rcx, [settings]; call; test eax, eax; sete al: whether edges are smoothed the engine's own way
    std::set<std::pair<unsigned, unsigned>> ways;
    for (const auto& [at, i] : view) {
        if (!i.Call() || !image.text.Contains(Target(i), 0x40)) continue;
        std::vector<Instruction> small;
        for (unsigned to = Target(i); small.size() < 11; to = small.back().next) small.push_back(image.Decode(to));
        if (!Group1(small[1], 7) && !(Is(small[1], 0x80) && small[1].h.modrm_reg == 7)) continue;
        for (std::size_t k = 1; k + 3 < small.size(); ++k) {
            const Instruction &load = small[k - 1], &call = small[k], &test = small[k + 1], &set = small[k + 2];
            if (LoadsGlobal(load, kRcx) && call.Call() && Is(test, 0x85) && test.h.modrm_mod == 3 && Is(set, 0x0f) && set.h.opcode2 == 0x94)
                ways.emplace(Target(call), Global(load));
        }
    }
    if (ways.size() != 1) throw Rejected("how edges are smoothed was not found");
    std::tie(out.smoothing, out.settings) = *ways.begin();

    // shr reg, 14, and then the first call that is given true as its third argument.
    std::set<unsigned> last;
    for (auto at = view.begin(); at != view.end(); ++at) {
        const Instruction& i = at->second;
        if (!(Is(i, 0xc1) && i.h.modrm_reg == 5 && i.h.imm.imm8 == 14)) continue;
        int left = 40;
        for (auto to = at; to != view.end() && left-- > 0; ++to) {
            if (!to->second.Call()) continue;
            const auto yes = Before(view, to, 4, [](const Instruction& x) { return Is(x, 0xb0) && x.h.rex_b && x.h.imm.imm8 == 1; });
            if (yes) { last.insert(Target(to->second)); break; }
        }
    }
    out.toScreen = Only(last, "the last step of the player's view");
}

// A function that checks a few things and then goes on in another with the part of its object that is `block` in.
struct Stub {
    unsigned block = 0, count = 0, inner = 0;
};
std::optional<Stub> StubAt(const Image& image, unsigned at) {
    Stub s;
    for (int left = 16; left-- > 0 && image.text.Contains(at, 16);) {
        const Instruction i = image.Decode(at);
        if (i.Call() || Is(i, 0xcc)) break;
        if (Group1(i, 0) && i.h.rex_w && i.h.modrm_mod == 3 && i.Rm() == kRcx) s.block = static_cast<unsigned>(i.Immediate());
        // cmp byte [rcx + count], 0
        else if (Is(i, 0x80) && i.h.modrm_reg == 7 && i.Base() == static_cast<int>(kRcx) && s.block) s.count = static_cast<unsigned>(i.Disp());
        else if (s.block && (Is(i, 0xe9) || (Is(i, 0x0f) && i.h.opcode2 == 0x84))) {
            s.inner = Target(i);
            return s;
        }
        at = i.next;
    }
    return std::nullopt;
}

void FindShadows(const Image& image, EyesCode& out) {
    std::set<unsigned> measures, readers, counts;
    unsigned block = 0, inner = 0;
    std::map<unsigned, Stub> stubs;
    for (const auto& [at, i] : Whole(image, out.drawView, "the function that draws a view")) {
        if (!i.Call() || !image.text.Contains(Target(i), 16)) continue;
        const Instruction first = image.Decode(Target(i));
        const bool reads = Is(first, 0x80) && first.h.modrm_reg == 7 && first.Rip();
        if (!reads && !(Loads64(first) && first.Rip())) continue;
        const auto stub = StubAt(image, Target(i));
        if (!stub) continue;
        if (reads && stub->count) readers.insert(Target(i)), counts.insert(stub->block + stub->count), block = stub->block, inner = stub->inner;
        else if (!reads && !stub->count) stubs.emplace(Target(i), *stub);
    }
    Only(readers, "what reads the measure of the shadows");
    out.cascades = Only(counts, "how many cascades are measured");
    for (const auto& [at, stub] : stubs)
        if (stub.block == block) measures.insert(at);
    out.measureShadows = Only(measures, "what measures the shadows");

    // lea to, [block + list]; movsxd r, dword [to + size]; ... mov [to + size], r
    const Code& reader = Whole(image, inner, "what reads the measure of the shadows");
    std::set<unsigned> sizes;
    for (auto at = reader.begin(); at != reader.end(); ++at) {
        const auto had = std::next(at);
        if (had == reader.end() || !Is(at->second, 0x8d) || at->second.Base() < 0 || !Is(had->second, 0x63) || had->second.Base() != static_cast<int>(at->second.Reg())) continue;
        for (auto to = std::next(had); to != reader.end(); ++to)
            if (Is(to->second, 0x89) && !to->second.h.rex_w && to->second.Base() == had->second.Base() && to->second.Disp() == had->second.Disp())
                sizes.insert(static_cast<unsigned>(block + at->second.Disp() + had->second.Disp()));
    }
    out.measured = Only(sizes, "how many cascades were measured");
}

// The method that gets pictures ready for an upscaler's own commands: it transitions them all, records what is pending and
// goes no further.
void FindCommands(const Image& image, EyesCode& out) {
    constexpr int kShaderResource = 0xc0, kDepthRead = 0xe0;
    std::set<unsigned> roots, transitions, makers, barriers, queues, depths, on;
    for (unsigned at = image.text.begin; image.text.Contains(at, 6); ++at) {
        if (image.Bytes()[at] != 0x41 || image.Bytes()[at + 1] != 0xb8 || image.Read<int>(at + 2) != kDepthRead) continue;
        if (const unsigned root = image.Root(at)) roots.insert(root);
    }
    for (const unsigned root : roots) {
        const Function& f = image.Code(root);
        if (!f.complete || f.code.size() > 400) continue;
        std::map<unsigned, std::pair<int, int>> given;
        for (auto at = f.code.begin(); at != f.code.end(); ++at) {
            if (!at->second.Call()) continue;
            const auto state = Before(f.code, at, 10, [](const Instruction& i) { return SetsImmediate(i) && SetReg(i) == kR8; });
            if (!state) continue;
            auto& n = given[Target(at->second)];
            n.first += state->Immediate() == kDepthRead, n.second += state->Immediate() == kShaderResource;
        }
        const auto found = std::find_if(given.begin(), given.end(), [](const auto& g) { return g.second.first >= 2 && g.second.second >= 3; });
        if (found == given.end()) continue;
        transitions.insert(found->first);
        for (auto at = f.code.begin(); at != f.code.end(); ++at) {
            const Instruction& i = at->second;
            if (Is(i, 0x8d) && i.h.rex_w && i.Base() >= 0 && i.Disp() > 0x1000) barriers.insert(static_cast<unsigned>(i.Disp()));
            // movsxd r, dword [context + depth] and mov r, [context + queues] next to each other
            const auto next = std::next(at);
            if (Is(i, 0x63) && IsMemory(i) && i.Base() >= 0 && i.Disp() < 0x1000) depths.insert(static_cast<unsigned>(i.Disp()));
            if (Loads64(i) && next != f.code.end() && Is(next->second, 0x63) && next->second.Base() < 0) queues.insert(static_cast<unsigned>(i.Disp()));
            if (!i.Call() || next == f.code.end() || !(Group1(next->second, 7) && next->second.Disp() == 8 && next->second.Immediate() == 2)) continue;
            makers.insert(Target(i));
            const auto queue = Before(f.code, at, 2, [](const Instruction& x) { return Loads64(x) && x.Reg() == kRcx; });
            if (queue) on.insert(static_cast<unsigned>(queue->Disp()));
        }
    }
    out.transition = Only(transitions, "the engine's transition");
    out.commands = Only(makers, "the engine's command list");
    out.barriers = Only(barriers, "the engine's pending barriers");
    out.queues = Only(queues, "the engine's queues in use");
    out.queueDepth = Only(depths, "the depth of the engine's queues");
    out.barrierContext = out.barriers + Only(on, "the context that barriers go with");

    // lea rcx, [picture + state] and a call of what then looks for the resource at [rcx + 0x..]
    std::set<unsigned> natives;
    const Code& transition = Whole(image, out.transition, "the engine's transition");
    for (auto at = transition.begin(); at != transition.end(); ++at) {
        if (!at->second.Call() || !image.text.Contains(Target(at->second), 0x40)) continue;
        const auto state = Before(transition, at, 8, [](const Instruction& i) { return Is(i, 0x8d) && i.Reg() == kRcx && i.Base() >= 0; });
        if (!state) continue;
        unsigned to = Target(at->second);
        for (int left = 14; left-- > 0;) {
            const Instruction i = image.Decode(to);
            if (Group1(i, 7) && i.h.rex_w && i.Base() == static_cast<int>(kRcx) && i.Immediate() == 0) natives.insert(static_cast<unsigned>(state->Disp() + i.Disp()));
            to = i.next;
        }
    }
    out.native = Only(natives, "a picture's resource");

    // mov rcx, [device]; movsxd rax, dword [rcx + backBuffer]; mov rax, [rcx + rax * 8 + backBuffers]; ret
    std::set<std::tuple<unsigned, unsigned, unsigned>> screens;
    const auto* bytes = image.Bytes();
    for (unsigned at = image.text.begin; image.text.Contains(at, 23); ++at) {
        const auto* b = bytes + at;
        if (b[0] == 0x48 && b[1] == 0x8b && b[2] == 0x0d && b[7] == 0x48 && b[8] == 0x63 && b[9] == 0x81 && b[14] == 0x48 && b[15] == 0x8b && b[16] == 0x84 &&
            b[17] == 0xc1 && b[22] == 0xc3)
            screens.emplace(at + 7 + image.Read<unsigned>(at + 3), image.Read<unsigned>(at + 10), image.Read<unsigned>(at + 18));
    }
    Require(screens.size() == 1, "the engine's back buffer was not found");
    std::tie(out.device, out.backBuffer, out.backBuffers) = *screens.begin();

    // The one global that the view's drawing takes both `queues` and `queueDepth` of.
    std::map<unsigned, unsigned> contexts;
    const Code& view = image.Code(out.drawView).code;
    for (auto at = view.begin(); at != view.end(); ++at) {
        const Instruction& i = at->second;
        if (!(Is(i, 0x63) && i.Base() >= 0 && i.Disp() == static_cast<int>(out.queueDepth))) continue;
        const auto held = Before(view, at, 4, [&](const Instruction& x) { return Loads64(x) && x.Rip() && static_cast<int>(x.Reg()) == i.Base(); });
        if (held) ++contexts[Global(*held)];
    }
    if (contexts.size() != 1) throw Rejected("the engine's commands were not found");
    out.context = contexts.begin()->first;

    // call CopiesAside; test al, al; je ... mov rcx, [commands]; lea rdx, [name]; mov r8d, mode ... call [rax + tell]
    const auto names = image.Strings("INST_DATA_WORK_FINISHED");
    Require(names.size() == 1, "the name of what is drawn from the instances was not found");
    std::set<std::tuple<unsigned, unsigned, unsigned>> told;
    for (auto at = view.begin(); at != view.end(); ++at) {
        const Instruction& i = at->second;
        if (!(Is(i, 0x8d) && i.h.rex_w && i.Rip() && Global(i) == names.front())) continue;
        const auto aside = Before(view, at, 8, [](const Instruction& x) { return x.Call(); });
        std::optional<unsigned> mode;
        auto to = std::next(at);
        for (int k = 0; k < 10 && to != view.end() && !(Is(to->second, 0xff) && to->second.h.modrm_reg == 2); ++k, ++to)
            if (SetsImmediate(to->second) && SetReg(to->second) == kR8) mode = to->second.h.imm.imm32;
        if (aside && mode && to != view.end() && Is(to->second, 0xff) && to->second.h.modrm_reg == 2 && IsMemory(to->second))
            told.emplace(Target(*aside), static_cast<unsigned>(to->second.Disp()), *mode);
    }
    Require(told.size() == 1, "how the copy for the next frame is let go was not found");
    std::tie(out.copiesAside, out.tell, out.doneMode) = *told.begin();
    out.doneName = names.front();
}

void FindTaken(const Image& image, EyesCode& out) {
    const Code& take = Whole(image, out.takePicture, "what takes a picture of a size");
    std::set<unsigned> tables, sizes, held;
    bool marks = false;
    for (const auto& [at, i] : take) {
        if (Is(i, 0x69) && i.h.rex_w && i.h.imm.imm32 != out.rowSize) sizes.insert(i.h.imm.imm32);
        if (Is(i, 0x03) && i.h.rex_w && IsMemory(i) && i.Base() >= 0 && i.Disp() != static_cast<int>(out.rows)) tables.insert(static_cast<unsigned>(i.Disp()));
        // mov r, [entry + which * 8 + held]
        if (Loads64(i) && !i.Rip() && i.Base() < 0) held.insert(static_cast<unsigned>(i.Disp()));
        marks |= Is(i, 0xc6) && IsMemory(i) && !i.Rip() && i.Disp() == 0 && i.h.imm.imm8 == 1;
    }
    out.table = Only(tables, "the table of pictures");
    out.entrySize = Only(sizes, "the size of the table of pictures");
    out.held = Only(held, "the pictures in their table");
    Require(marks && out.held < out.entrySize, "whether a picture is taken was not found");
}

void FindNames(const Image& image, EyesCode& out) {
    const Code& code = Whole(image, Only(image.Named("%s %dx%d %d"), "what names the pictures of a set"), "what names the pictures of a set");
    std::map<unsigned, std::vector<unsigned>> makes;
    for (auto at = code.begin(); at != code.end(); ++at) {
        // mov rcx, [all]; mov r9b, 1; call
        if (!at->second.Call() || !Before(code, at, 9, [](const Instruction& i) { return LoadsGlobal(i, kRcx); })) continue;
        if (Before(code, at, 9, [](const Instruction& i) { return Is(i, 0xb1) && i.h.rex_b && i.h.imm.imm8 == 1; })) makes[Target(at->second)].push_back(at->second.next);
    }
    Require(makes.size() == 1 && makes.begin()->second.size() == 2, "what makes a picture by its name was not found");
    out.createNamed = makes.begin()->first;
    out.namedReturns = {makes.begin()->second[0], makes.begin()->second[1]};
}

void FindJitter(const Image& image, EyesCode& out) {
    const Code& build = Whole(image, out.buildFrame, "the function that makes the player's view");
    // cvtsi2ss xmm, dword [device + drawnSize], and of the one after it; mov [list + moved], r
    const auto converts = [](const Instruction& i) { return Is(i, 0x0f) && i.h.opcode2 == 0x2a && i.h.p_rep && IsMemory(i) && i.Base() >= 0; };
    std::vector<At> found;
    int device = -1;
    for (auto at = build.begin(); at != build.end(); ++at) {
        if (!converts(at->second)) continue;
        auto to = std::next(at);
        for (int left = 14; left-- > 0 && to != build.end() && !converts(to->second);) ++to;
        if (to == build.end() || !converts(to->second) || to->second.Base() != at->second.Base() || to->second.Disp() != at->second.Disp() + 4) continue;
        const auto stores = std::next(to);
        if (stores == build.end() || !Is(stores->second, 0x89) || !stores->second.h.rex_w || stores->second.Base() < 0 || stores->second.Disp() < 0x100) continue;
        found.push_back(at), device = at->second.Base();
        out.drawnSize = static_cast<unsigned>(at->second.Disp()), out.moved = static_cast<unsigned>(stores->second.Disp());
    }
    Require(found.size() == 1, "how far a view is moved for smoothing was not found");
    Require(std::any_of(build.begin(), build.end(), [&](const auto& c) { return LoadsGlobal(c.second, static_cast<unsigned>(device)) && Global(c.second) == out.device; }),
            "the size that a view is moved by a pixel of is not the engine's");

    // Each upscaler is asked for the length of its sequence with both sizes.
    std::set<unsigned> shown;
    const auto reads = [&](const Instruction& i) { return Is(i, 0x8b) && !i.h.rex_w && IsMemory(i) && i.Base() == device; };
    for (auto at = build.begin(); at != build.end(); ++at) {
        if (!reads(at->second) || at->second.Disp() != static_cast<int>(out.drawnSize)) continue;
        const auto other = Before(build, at, 3, [&](const Instruction& i) { return reads(i) && i.Disp() != static_cast<int>(out.drawnSize); });
        if (other) shown.insert(static_cast<unsigned>(other->Disp()));
    }
    out.shownSize = Only(shown, "the size of the picture that is shown");

    std::set<unsigned> down, across, both;
    auto at = found.front();
    for (int left = 45; left-- > 0 && at != build.begin();) {
        --at;
        if (!at->second.Call()) continue;
        if (Before(build, at, 3, [](const Instruction& i) { return SetsImmediate(i) && SetReg(i) == kRdx && i.Immediate() == 1; })) down.insert(Target(at->second));
        if (Before(build, at, 3, [](const Instruction& i) { return (Is(i, 0x33) || Is(i, 0x31)) && i.h.modrm_mod == 3 && i.h.modrm_reg == kRdx && i.h.modrm_rm == kRdx; }))
            across.insert(Target(at->second));
    }
    std::set_intersection(down.begin(), down.end(), across.begin(), across.end(), std::inserter(both, both.end()));
    out.sequence = Only(both, "the sequence that a view is moved by");
}

void FindLightResults(const Image& image, EyesCode& out) {
    // and r8, 0x42; cmp r8, 2; jne; mov rcx, [device]; call
    std::set<unsigned> files, tables, marks, adds;
    const Code& view = image.Code(out.drawView).code;
    for (auto at = view.begin(); at != view.end(); ++at) {
        if (!at->second.Call() || !Before(view, at, 1, [&](const Instruction& i) { return LoadsGlobal(i, kRcx) && Global(i) == out.device; })) continue;
        if (Before(view, at, 5, [](const Instruction& i) { return (Is(i, 0x80) || Is(i, 0x24)) && i.h.imm.imm8 == 0x42; })) files.insert(Target(at->second));
    }
    out.fileResults = Only(files, "what files how much of a light is seen");
    const Code& file = Whole(image, out.fileResults, "what files how much of a light is seen");
    for (auto at = file.begin(); at != file.end(); ++at) {
        // mov rcx, [table]; mov r8d, bytes of marks; add rcx, marks; call
        const auto table = Before(file, at, 5, [](const Instruction& i) { return LoadsGlobal(i, kRcx); });
        const auto bytes = Before(file, at, 5, [](const Instruction& i) { return SetsImmediate(i) && SetReg(i) == kR8; });
        const auto after = Before(file, at, 5, [](const Instruction& i) { return Group1(i, 0) && i.h.rex_w && i.h.modrm_mod == 3 && i.h.modrm_rm == kRcx; });
        if (!at->second.Call() || !table || !bytes || !after) continue;
        if (static_cast<std::size_t>(bytes->Immediate()) * 8 * eyes::kLightEntry == static_cast<std::size_t>(after->Immediate()))
            tables.insert(Global(*table)), marks.insert(static_cast<unsigned>(after->Immediate()));
    }
    out.results = Only(tables, "how much of each light is seen");
    out.resultMarks = Only(marks, "which lights are seen");
    for (const auto& [at, i] : file) {
        // read straight on, as what empties the table is reached through a jump that has no unwind entry
        if (!i.Call()) continue;
        unsigned to = Target(i);
        for (int left = 40; left-- > 0 && image.text.Contains(to, 16);) {
            const Instruction c = image.Decode(to);
            if (Is(c, 0xc3) || Is(c, 0xe9) || Is(c, 0xff)) break;
            if (Is(c, 0x89) && IsMemory(c) && c.Disp() == static_cast<int>(out.resultMarks)) adds.insert(Target(i));
            to = c.next;
        }
    }
    out.addResult = Only(adds, "what notes how much of a light is seen");
}

// Three functions make the views that lights of three kinds see. What calls them all goes through the views of a list, has the
// lights of each made ready and then goes through those.
void FindSun(const Image& image, EyesCode& out) {
    std::map<unsigned, int> makes;
    for (const unsigned maker : image.Referencing(out.makeView))
        for (const unsigned caller : image.Referencing(maker)) ++makes[caller];
    std::set<unsigned> casters;
    for (const auto& [caller, many] : makes)
        if (many == 3) casters.insert(caller);
    const Code& cast = Whole(image, Only(casters, "what casts the shadows"), "what casts the shadows");

    // call; cmp dword [lights], 0; ... add lights, first; mov kind, [lights + kind]; ... add lights, a light; ... add lights, a view
    std::set<unsigned> readies, counts, firsts, kinds, strides;
    unsigned lights = 0;
    for (auto at = cast.begin(); at != cast.end(); ++at) {
        const auto next = std::next(at);
        if (next == cast.end() || !at->second.Call()) continue;
        const Instruction& many = next->second;
        if (Group1(many, 7) && !many.h.rex_w && IsMemory(many) && many.Base() >= 0 && !many.Disp() && !many.Immediate()) readies.insert(Target(at->second)), lights = static_cast<unsigned>(many.Base());
    }
    out.readyLights = Only(readies, "what makes the lights of a view ready");
    for (const auto& [at, i] : cast) {
        if (Group1(i, 0) && i.h.rex_w && i.h.modrm_mod == 3 && i.Rm() == lights) (i.Immediate() > 0x40 ? strides : firsts).insert(static_cast<unsigned>(i.Immediate()));
        if (Is(i, 0x8d) && i.Reg() == lights && i.Base() >= 0 && i.Disp() > 0) counts.insert(static_cast<unsigned>(i.Disp()));
        if (Is(i, 0x8b) && !i.h.rex_w && i.Base() == static_cast<int>(lights) && i.Disp() > 0) kinds.insert(static_cast<unsigned>(i.Disp()));
    }
    out.sun.count = Only(counts, "how many lights cast shadows");
    out.sun.first = out.sun.count + Only(firsts, "the lights that cast shadows");
    out.sun.kind = Only(kinds, "the kinds of the lights that cast shadows");
    if (strides.size() != 2) throw Rejected("how large what is kept of a light is was not found");
    out.sun.lightSize = *strides.begin(), out.sun.viewSize = *strides.rbegin();

    // cmp dword [rsp + view], 0; jne; ... call: for the first view alone
    std::set<unsigned> stands, places;
    const Code& ready = Whole(image, out.readyLights, "what makes the lights of a view ready");
    for (auto at = ready.begin(); at != ready.end(); ++at)
        if (at->second.Call() && Before(ready, at, 14, [](const Instruction& i) { return Group1(i, 7) && !i.h.rex_w && IsMemory(i) && i.Base() == static_cast<int>(kRsp) && !i.Immediate(); }))
            stands.insert(Target(at->second));
    // mov light, r8; ... lea place, [light + X]; ... lea direction, [light + X + 12]
    const Code& stand = Whole(image, Only(stands, "how the sun stands"), "how the sun stands");
    for (const auto& [at, i] : stand) {
        if (!Is(i, 0x8b) || !i.h.rex_w || i.h.modrm_mod != 3 || i.Rm() != kR8) continue;
        std::set<unsigned> parts;
        for (const auto& [from, p] : stand)
            if (Is(p, 0x8d) && p.Base() == static_cast<int>(i.Reg()) && p.Disp() > 0) parts.insert(static_cast<unsigned>(p.Disp()));
        for (const unsigned part : parts)
            if (parts.contains(part + eyes::kSunPlace)) places.insert(part);
    }
    out.sun.place = Only(places, "the sun's place");
}

// What names the new back buffers is called by what makes a swap chain and by the reset, which calls that as well.
void FindReset(const Image& image, EyesCode& out) {
    const auto names = image.Strings("__PC_BACK_BUFFER_%d__");
    Require(names.size() == 1, "the name of the back buffers was not found");
    const std::set<unsigned> callers = image.Referencing(Only(image.Referencing(names.front()), "what names the back buffers"));
    std::set<unsigned> resets;
    for (const unsigned caller : callers)
        for (const auto& [at, i] : image.Code(caller).code)
            if (i.Call() && Target(i) != caller && callers.contains(Target(i))) resets.insert(caller);
    out.reset = Only(resets, "what fits the back buffers to the window");
}

void FindHud(const Image& image, EyesCode& out) {
    const Code &view = Whole(image, out.drawView, "what draws a view"), &scene = Whole(image, out.drawScene, "what draws the scene");
    std::set<unsigned> after;
    for (const auto& [at, i] : scene)
        if (i.Call()) after.insert(Target(i));
    // shr flags, the player's; test; je; mov rcx, [settings]; call
    std::set<unsigned> found;
    for (auto at = view.begin(); at != view.end(); ++at) {
        if (!at->second.Call() || at == view.begin()) continue;
        const Instruction& load = std::prev(at)->second;
        if (!LoadsGlobal(load, kRcx) || Global(load) != out.settings) continue;
        if (!Before(view, at, 4, [](const Instruction& i) { return Is(i, 0xc0) && i.h.modrm_reg == 5 && 1u << i.h.imm.imm8 == kPlayers; })) continue;
        for (const unsigned caller : image.Referencing(Target(at->second)))
            if (caller != out.drawView && after.contains(caller)) found.insert(Target(at->second));
    }
    out.hudIsEarly = Only(found, "when the HUD is drawn");
}

}  // namespace

bool DiscoverEyes(ImageView view, EyesCode& result) {
    result = {};
    try {
        const Image image(view);
        EyesCode out;
        FindDrawing(image, out);
        FindPlayersView(image, out);
        FindKept(image, out);
        Require(out.viewCount - out.listCount == out.views - 8, "the frame's views are not the list that the game made");
        FindPictures(image, out);
        FindSmallViews(image, out);
        FindClouds(image, out);
        FindFrameSteps(image, out);
        FindShadows(image, out);
        FindCommands(image, out);
        FindTaken(image, out);
        FindNames(image, out);
        FindJitter(image, out);
        FindLightResults(image, out);
        FindSun(image, out);
        FindHud(image, out);
        FindReset(image, out);
        result = out;
        return true;
    } catch (const Rejected& e) {
        result = {};
        result.error = e.what();
        return false;
    }
}

}  // namespace uht::saber::gs
