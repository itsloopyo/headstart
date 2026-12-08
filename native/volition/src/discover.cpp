// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "discover.h"

#include <Windows.h>

#include <algorithm>
#include <cstring>
#include <map>
#include <set>
#include <stdexcept>


namespace uht::volition {
namespace {

using asura::code::Insn;
using asura::code::TryDecode;

struct Span {
    Va begin, end;
};

// The image's executable sections.
std::vector<Span> CodeSpans(const Image& image) {
    const auto* dos = static_cast<const IMAGE_DOS_HEADER*>(image.Ptr(image.Base()));
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(reinterpret_cast<const std::uint8_t*>(dos) + dos->e_lfanew);
    const IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt);
    std::vector<Span> out;
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++s)
        if (s->Characteristics & IMAGE_SCN_MEM_EXECUTE) {
            const std::uint32_t size = s->Misc.VirtualSize ? s->Misc.VirtualSize : s->SizeOfRawData;
            out.push_back({image.Base() + s->VirtualAddress, image.Base() + s->VirtualAddress + size});
        }
    return out;
}

bool Names(const Insn& i, Va va) {
    if (i.Absolute() == va) return true;
#ifndef _WIN64
    if (i.hasImm && static_cast<std::uint32_t>(i.imm) == static_cast<std::uint32_t>(va)) return true;
#endif
    return false;
}

// movss xmm, [abs] (F3 0F 10) or fld dword [abs] (D9 /0): a float read from a global.
std::optional<Va> FloatLoad(const Insn& i) {
    const bool movss = i.opcode == 0x0F && i.opcode2 == 0x10 && i.prefixF3;
    const bool fld = i.opcode == 0xD9 && i.reg == 0 && i.modrm;
    if (!movss && !fld) return std::nullopt;
    return i.Absolute();
}

// A string that starts with `prefix`, wherever it is; throws unless there is one.
Va StringStarting(const Image& image, const char* prefix) {
    std::string needle(1, '\0');
    needle += prefix;
    const std::vector<Va> hits = image.FindAll(needle.data(), needle.size());
    if (hits.size() != 1)
        throw std::runtime_error(std::string("the text \"") + prefix + "\" is in the game " + std::to_string(hits.size()) +
                                 " times, not once");
    return hits[0] + 1;
}

// movss [x], xmm (F3 0F 11).
bool FloatStore(const Insn& i) { return i.opcode == 0x0F && i.opcode2 == 0x11 && i.prefixF3 && i.Memory(); }

// A 16-byte move between an xmm register and memory: movaps, movups, movdqa
// or movdqu.
bool WholeLoad(const Insn& i) {
    const bool ps = (i.opcode2 == 0x28 || i.opcode2 == 0x10) && !i.prefixF3 && !i.prefixF2;
    const bool dq = i.opcode2 == 0x6F && (i.prefix66 || i.prefixF3);
    return i.opcode == 0x0F && (ps || dq) && i.Memory();
}
bool WholeStore(const Insn& i) {
    const bool ps = (i.opcode2 == 0x29 || i.opcode2 == 0x11) && !i.prefixF3 && !i.prefixF2;
    const bool dq = i.opcode2 == 0x7F && (i.prefix66 || i.prefixF3);
    return i.opcode == 0x0F && (ps || dq) && i.Memory();
}

// The xmm register an SSE instruction writes, if any: ModRM.rm for a store
// form between two registers, else ModRM.reg.
std::optional<int> WrittenXmm(const Insn& i) {
    const std::uint8_t o2 = i.opcode2;
    if (i.opcode != 0x0F || !i.modrm) return std::nullopt;
    if ((o2 == 0x11 || o2 == 0x29 || o2 == 0x7F || o2 == 0xD6) && i.mod == 3) return i.rm;
    if ((o2 >= 0x10 && o2 <= 0x17) || (o2 >= 0x28 && o2 <= 0x2F) || (o2 >= 0x50 && o2 <= 0x7F) || o2 == 0x38 || o2 == 0x3A || o2 == 0xC2 ||
        o2 == 0xC6 || o2 >= 0xD0)
        return i.reg;
    return std::nullopt;
}

// A 16-byte global copied to another by a load and a store of one xmm
// register: absolute both ends, or in The Third also both through `base`
// plus a displacement (a loop's step in the register).
struct Copy {
    Va from = 0, to = 0;
    int base = Insn::kNone;
    std::size_t load = 0, store = 0;  // their places in the body
};

std::vector<Copy> Copies(const std::vector<Insn>& body) {
    struct Held {
        Va from;
        int base;
        std::size_t at;
    };
    std::map<int, Held> held;
    std::vector<Copy> out;
    for (std::size_t k = 0; k < body.size(); ++k) {
        const Insn& i = body[k];
        if (i.CallRel() || (i.opcode == 0xFF && (i.reg == 2 || i.reg == 3))) {
            held.clear();
        } else if (WholeLoad(i)) {
            if (const std::optional<Va> a = i.Absolute()) held[i.reg] = {*a, Insn::kNone, k};
#ifndef _WIN64
            else if (i.base >= 0 && i.index == Insn::kNone && i.mod == 2) held[i.reg] = {static_cast<Va>(static_cast<std::uint32_t>(i.disp)), i.base, k};
#endif
            else held.erase(i.reg);
        } else if (WholeStore(i)) {
            const auto h = held.find(i.reg);
            if (h == held.end()) continue;
            if (const std::optional<Va> a = i.Absolute(); a && h->second.base == Insn::kNone)
                out.push_back({h->second.from, *a, Insn::kNone, h->second.at, k});
            else if (!a && h->second.base != Insn::kNone && i.base == h->second.base && i.index == Insn::kNone && i.mod == 2)
                out.push_back({h->second.from, static_cast<Va>(static_cast<std::uint32_t>(i.disp)), i.base, h->second.at, k});
        } else if (const std::optional<int> x = WrittenXmm(i)) {
            held.erase(*x);
        }
    }
    return out;
}

// Three rows copied one after another: the heading rows to the drawn ones.
struct Rows {
    Va from = 0, to = 0;
    std::uint32_t step = 0;
    std::size_t store = 0;  // the first row's store
};

// The Third's loop over three rows: a register zeroed before the copy, the
// copy through it, then the register stepped, compared with three steps and
// branched back to the load while below.
std::optional<Rows> LoopedRows(const std::vector<Insn>& body, const Copy& c) {
    const std::size_t k = c.store;
    if (c.base == Insn::kNone || k + 3 >= body.size()) return std::nullopt;
    const Insn& add = body[k + 1];
    const Insn& cmp = body[k + 2];
    const Insn& jb = body[k + 3];
    const auto onBase = [&](const Insn& i, int ext) { return i.opcode == 0x83 && i.mod == 3 && i.reg == ext && i.rm == c.base && i.hasImm; };
    if (!onBase(add, 0) || !onBase(cmp, 7) || add.imm <= 0 || cmp.imm <= 0) return std::nullopt;
    if (!((jb.opcode == 0x72) || (jb.opcode == 0x0F && jb.opcode2 == 0x82))) return std::nullopt;
    if (jb.target != body[c.load].at) return std::nullopt;
    bool zeroed = false;
    for (std::size_t j = c.load; j-- > 0 && j + 3 >= c.load;)
        if ((body[j].opcode == 0x33 || body[j].opcode == 0x31) && body[j].mod == 3 && body[j].reg == c.base && body[j].rm == c.base) zeroed = true;
    const auto step = static_cast<std::uint32_t>(add.imm);
    if (!zeroed || cmp.imm != 3 * add.imm) return std::nullopt;
    return Rows{c.from, c.to, step, k};
}

// The camera the function at `entry` commits, when the code from its entry
// to `store`, a store of the drawn FOV, reads the FOV it heads to (the next
// float) and copies a position and then three rows to their drawn places.
// The Third first keeps the last frame's camera, copying from the drawn
// places, so a copy that reads where another copy writes is not the commit.
std::optional<Camera> CommittedCamera(const Image& image, Va entry, Va store, Va fov) {
    if (store <= entry) return std::nullopt;
    const std::vector<Insn> body = Linear(image, entry, static_cast<std::uint32_t>(store - entry));
    if (body.empty() || body.back().next != store) return std::nullopt;
    if (std::none_of(body.begin(), body.end(), [&](const Insn& i) { return i.Absolute() == fov + 4; })) return std::nullopt;
    const std::vector<Copy> copies = Copies(body);
    std::vector<Rows> rows;
    for (const Copy& c : copies)
        if (const std::optional<Rows> r = LoopedRows(body, c)) rows.push_back(*r);
    for (std::size_t a = 0; a < copies.size(); ++a)
        for (std::size_t b = a + 1; b < copies.size(); ++b)
            for (std::size_t c = b + 1; c < copies.size(); ++c) {
                const Copy &x = copies[a], &y = copies[b], &z = copies[c];
                if (x.base != Insn::kNone || y.base != Insn::kNone || z.base != Insn::kNone || y.to <= x.to) continue;
                const Va step = y.to - x.to;
                if (z.to - y.to == step && y.from - x.from == step && z.from - y.from == step)
                    rows.push_back({x.from, x.to, static_cast<std::uint32_t>(step), x.store});
            }
    std::vector<Rows> commits;
    for (const Rows& r : rows)
        if (std::none_of(rows.begin(), rows.end(), [&](const Rows& o) { return o.to == r.from; })) commits.push_back(r);
    if (commits.size() != 1) return std::nullopt;
    const auto copiedInto = [&](Va from) {
        return std::any_of(copies.begin(), copies.end(), [&](const Copy& c) { return c.base == Insn::kNone && c.to == from; });
    };
    std::vector<const Copy*> positions;
    for (const Copy& c : copies)
        if (c.base == Insn::kNone && c.store < commits[0].store && !copiedInto(c.from)) positions.push_back(&c);
    // A row holds at least its three floats.
    const std::uint32_t step = commits[0].step;
    if (positions.size() != 1 || step < 12 || step > 64) return std::nullopt;
    const Copy* position = positions[0];
    Camera camera{position->to, commits[0].to, step, fov};
    if (!image.InWritable(camera.position, 12) || !image.InWritable(camera.right, 2 * step + 12)) return std::nullopt;
    return camera;
}

#ifndef _WIN64
// The nearest 16-byte boundary before `at` that follows int3 padding and
// decodes straight on to `at` with no int3 pair between: the start of the
// function holding `at` in MSVC's layout, whether or not anything calls it.
std::optional<Va> PaddedStart(const Image& image, Va at) {
    for (Va start = at & ~Va{15}; start + 0x8000 > at && image.InCode(start - 1); start -= 16) {
        if (image.Read<std::uint8_t>(start - 1) != 0xCC) continue;
        Va p = start;
        bool padding = false;
        while (p < at) {
            if (image.Read<std::uint8_t>(p) == 0xCC && image.Read<std::uint8_t>(p + 1) == 0xCC) {
                padding = true;
                break;
            }
            const std::optional<Insn> i = TryDecode(image, p);
            if (!i) break;
            p = i->next;
        }
        if (!padding && p == at) return start;
    }
    return std::nullopt;
}
#endif

// The start of the function holding `at`, or nothing when none is found.
std::optional<Va> EntryIfFound(const Image& image, Va at) {
#ifdef _WIN64
    if (const Va f = image.FunctionOf(at)) return f;
    return std::nullopt;
#else
    return PaddedStart(image, at);
#endif
}

// Where the straight run of code holding `at` starts: on x64 the part of its
// function the exception directory lists (the compiler splits a function and
// places parts apart), on x86 the function's start.
std::optional<Va> RunStart(const Image& image, Va at) {
#ifdef _WIN64
    if (const Va p = image.PartOf(at)) return p;
    return std::nullopt;
#else
    return PaddedStart(image, at);
#endif
}

}  // namespace

std::vector<Insn> Naming(const Image& image, Va va) {
    std::vector<Insn> out;
    std::set<Va> seen;
    // An operand found at `p` belongs to the instruction that holds it as an
    // address (movss, mov, lea) when one decodes there, else to one holding
    // it as an immediate (push), the nearest start first: an immediate can
    // also be read out of the tail of a longer instruction.
    const auto consider = [&](Va p) {
        std::optional<Insn> address, immediate;
        for (Va start = p - 1; start + 8 > p; --start) {
            const std::optional<Insn> i = TryDecode(image, start);
            if (!i || i->next < p + 4) continue;
            if (!address && i->Absolute() == va) address = i;
            else if (!immediate && Names(*i, va)) immediate = i;
        }
        const std::optional<Insn>& pick = address ? address : immediate;
        if (pick && seen.insert(pick->at).second) out.push_back(*pick);
    };
    for (const Span& s : CodeSpans(image)) {
        const auto* bytes = static_cast<const std::uint8_t*>(image.Ptr(s.begin));
        const std::size_t n = static_cast<std::size_t>(s.end - s.begin);
#ifdef _WIN64
        for (std::size_t i = 0; i + 4 <= n; ++i) {
            std::int32_t disp;
            std::memcpy(&disp, bytes + i, sizeof(disp));
            const Va at = s.begin + i;
            for (const std::uint32_t tail : {4u, 5u, 8u})
                if (at + tail + static_cast<Va>(static_cast<std::intptr_t>(disp)) == va) consider(at);
        }
#else
        const auto value = static_cast<std::uint32_t>(va);
        for (std::size_t i = 0; i + 4 <= n; ++i) {
            const std::uint8_t* p = static_cast<const std::uint8_t*>(std::memchr(bytes + i, value & 0xFF, n - 3 - i));
            if (!p) break;
            i = static_cast<std::size_t>(p - bytes);
            if (std::memcmp(p, &value, 4) == 0) consider(s.begin + i);
        }
#endif
    }
    std::sort(out.begin(), out.end(), [](const Insn& a, const Insn& b) { return a.at < b.at; });
    return out;
}

Va EntryOf(const Image& image, Va at) {
    const std::optional<Va> entry = EntryIfFound(image, at);
    if (!entry) throw std::runtime_error("no function start found within 0x8000 bytes before " + source::Hex(at));
    return *entry;
}

std::vector<Insn> Linear(const Image& image, Va entry, std::uint32_t limit) {
    std::vector<Insn> out;
    for (Va at = entry; at < entry + limit;) {
        if (image.Read<std::uint8_t>(at) == 0xCC && image.Read<std::uint8_t>(at + 1) == 0xCC) break;
        const std::optional<Insn> i = TryDecode(image, at);
        if (!i) break;
        out.push_back(*i);
        at = i->next;
    }
    return out;
}

Camera FindCamera(const Image& image) {
    const Va print = StringStarting(image, "Submode info");
    const std::vector<Insn> sites = Naming(image, print);
    if (sites.size() != 1)
        throw std::runtime_error("the camera's debug print text is named by " + std::to_string(sites.size()) + " instructions, not one");
    // Nothing calls the print in The Third (a developer's tool left in the
    // build); EntryOf places it all the same.
    const Va entry = EntryOf(image, sites[0].at);
    std::set<Va> floats;
    for (const Insn& i : Linear(image, entry, static_cast<std::uint32_t>(sites[0].at - entry)))
        if (const std::optional<Va> at = FloatLoad(i); at && image.InWritable(*at, 4)) floats.insert(*at);
    std::vector<Camera> found;
    std::string pairs;
    for (Va fov : floats) {
        if (!floats.count(fov + 4)) continue;
        pairs += " " + source::Hex(fov - image.Base());
        // Naming takes the nearest start that decodes to the address, which
        // can be a later byte of the store read as a shorter instruction; the
        // store itself starts up to three bytes earlier.
        for (const Insn& named : Naming(image, fov))
            for (Va back = 0; back <= 3; ++back) {
                const std::optional<Insn> store = TryDecode(image, named.at - back);
                if (!store || store->next != named.next || !FloatStore(*store) || store->Absolute() != fov) continue;
                const std::optional<Va> start = RunStart(image, store->at);
                if (!start) continue;
                const std::optional<Camera> c = CommittedCamera(image, *start, store->at, fov);
                if (c && std::find(found.begin(), found.end(), *c) == found.end()) found.push_back(*c);
            }
    }
    if (found.size() != 1)
        throw std::runtime_error(std::to_string(found.size()) + " cameras are committed by code that stores an FOV the camera's debug print reads (pairs at" +
                                 (pairs.empty() ? std::string(" none") : pairs) +
                                 ") from the float beside it after copying a position and three rows to their drawn places, not one");
    return found[0];
}

namespace {

// Every call rel32 in the code that goes to `target`.
std::vector<Va> CallSites(const Image& image, Va target) {
    std::vector<Va> out;
    for (const Span& s : CodeSpans(image)) {
        const auto* bytes = static_cast<const std::uint8_t*>(image.Ptr(s.begin));
        const std::size_t n = static_cast<std::size_t>(s.end - s.begin);
        for (std::size_t i = 0; i + 5 <= n; ++i) {
            if (bytes[i] != 0xE8) continue;
            std::int32_t rel;
            std::memcpy(&rel, bytes + i + 1, sizeof(rel));
            const Va at = s.begin + i;
            if (at + 5 + static_cast<Va>(static_cast<std::intptr_t>(rel)) != target) continue;
            if (const std::optional<Insn> call = TryDecode(image, at); call && call->CallRel()) out.push_back(at);
        }
    }
    return out;
}

// A getter whose whole body reads two float globals, multiplies them and
// returns the product as an int (the reticle's offset, a fraction of the
// screen times the screen's size): the lower of the two addresses.
std::optional<Va> OffsetGetter(const Image& image, Va f) {
    const std::vector<Insn> body = Linear(image, f, 0x40);
    std::vector<Va> globals;
    bool convert = false, ret = false;
    for (const Insn& i : body) {
        // The Third loads both with movss; IV loads one and multiplies by
        // the other in place (mulss xmm0, [abs]).
        if (const std::optional<Va> at = i.Absolute()) globals.push_back(*at);
        // cvttsd2si / cvttss2si (F2/F3 0F 2C)
        if (i.opcode == 0x0F && i.opcode2 == 0x2C) convert = true;
        if (i.Ret()) {
            ret = true;
            break;
        }
        if (i.CallRel() || i.JmpRel()) return std::nullopt;
    }
    if (!ret || !convert || globals.size() != 2) return std::nullopt;
    return std::min(globals[0], globals[1]);
}

// `mov eax, [abs]; ret`: an int global's getter.
std::optional<Va> IntGetter(const Image& image, Va f) {
    const std::vector<Insn> body = Linear(image, f, 0x10);
    if (body.size() < 2 || !body[1].Ret()) return std::nullopt;
    const Insn& load = body[0];
    if (load.opcode == 0xA1 && !load.modrm) return static_cast<Va>(load.imm);
    if (load.opcode == 0x8B && load.reg == 0) return load.Absolute();
    return std::nullopt;
}

// The HUD item's per-frame update: the one function besides its
// registration that reads the handle the registration stores.
Va FindHudUpdate(const Image& image) {
    const Va name = image.String("sr2_local_player_frequent_weapon");
    if (!name) throw std::runtime_error("the game has no \"sr2_local_player_frequent_weapon\" HUD item");
    const std::vector<Insn> sites = Naming(image, name);
    if (sites.size() != 1) throw std::runtime_error("the HUD item's name is used " + std::to_string(sites.size()) + " times, not once");
    // Its registration stores the item's handle in a global, the first one
    // written after the name.
    Va handle = 0;
    for (const Insn& i : Linear(image, sites[0].next, 0x80))
        if (i.opcode == 0x89 && i.Absolute() && image.InWritable(*i.Absolute(), 4)) {
            handle = *i.Absolute();
            break;
        }
    if (!handle) throw std::runtime_error("the HUD item's registration stores its handle nowhere the backend can see");
    const Va registration = EntryOf(image, sites[0].at);
    std::set<Va> updates;
    for (const Insn& i : Naming(image, handle))
        if (const Va f = EntryOf(image, i.at); f != registration) updates.insert(f);
    if (updates.size() != 1)
        throw std::runtime_error("the HUD item's handle " + source::Hex(handle) + " is read by " + std::to_string(updates.size()) +
                                 " functions besides its registration, not one");
    return *updates.begin();
}

// The converter the update hands its final y to, and where that call
// returns to in the update.
void FindConvertY(const std::vector<Insn>& body, Reticle& r) {
#ifdef _WIN64
    // After the x offset's getter, the x and then the y are each loaded into
    // ecx from the stack and handed to a converter (IV): the y's is the
    // second call with such a load just before it.
    bool afterX = false;
    int loads = 0;
    for (std::size_t k = 2; k < body.size(); ++k) {
        const Insn& i = body[k];
        if (i.CallRel() && i.target == r.offsetX) afterX = true;
        if (!afterX || !i.CallRel()) continue;
        const auto loadsEcx = [](const Insn& m) { return m.opcode == 0x8B && m.reg == 1 && !m.rexW && m.base == 4; };  // mov ecx,[rsp+n]
        if (!loadsEcx(body[k - 1]) && !loadsEcx(body[k - 2])) continue;
        if (++loads < 2) continue;
        r.convertY = i.target;
        r.convertYReturn = i.next;
        break;
    }
#else
    // After the x offset's getter, the x and then the y are each pushed alone
    // and handed to a converter. The x's push has a store between it and its
    // call (The Third, both exes); the y's call comes straight after its push.
    bool afterX = false;
    for (std::size_t k = 1; k < body.size(); ++k) {
        const Insn& i = body[k];
        if (i.CallRel() && i.target == r.offsetX) afterX = true;
        if (!afterX || !i.CallRel() || body[k - 1].opcode != 0x50 || body[k - 1].reg != 0) continue;  // push eax
        r.convertY = i.target;
        r.convertYReturn = i.next;
        break;
    }
#endif
}

}  // namespace

Reticle FindReticle(const Image& image) {
    Reticle r;
    r.update = FindHudUpdate(image);
    const std::vector<Insn> body = Linear(image, r.update, 0x2000);
    r.updateEnd = body.empty() ? r.update : body.back().next;
    std::map<Va, Va> offsets, ints;  // by the global each reads
    for (const Insn& i : body) {
        if (!i.CallRel()) continue;
        const Va f = i.target;
        if (const auto g = OffsetGetter(image, f)) offsets[*g] = f;
        else if (const auto g2 = IntGetter(image, f)) ints[*g2] = f;
    }
    if (offsets.size() != 2)
        throw std::runtime_error("the HUD update calls " + std::to_string(offsets.size()) + " reticle offset getters, not two");
    // The update adds the lower one's answer to half the width (x) and takes
    // the other's from half the height (y).
    r.offsetX = offsets.begin()->second;
    r.offsetY = std::next(offsets.begin())->second;
    // The backend answers both from the y getter's call, so the update must be
    // their only caller and ask for y first.
    for (const Va getter : {r.offsetX, r.offsetY})
        if (const std::size_t n = CallSites(image, getter).size(); n != 1)
            throw std::runtime_error("the reticle offset getter " + source::Hex(getter) + " is called from " + std::to_string(n) +
                                     " places, not the HUD update alone");
    const auto firstCall = [&](Va target) {
        return std::find_if(body.begin(), body.end(), [&](const Insn& i) { return i.CallRel() && i.target == target; });
    };
    if (firstCall(r.offsetY) > firstCall(r.offsetX))
        throw std::runtime_error("the HUD update asks for the reticle's x offset before its y");
    for (const auto& [g, f] : ints)
        if (ints.count(g + 4)) {
            r.width = g;
            r.height = g + 4;
            break;
        }
    if (!r.width) throw std::runtime_error("the HUD update reads no screen width and height side by side");
    FindConvertY(body, r);
    if (!r.convertY) throw std::runtime_error("the HUD update hands its y to no converter after the x offset's getter");
    return r;
}

namespace {

#ifdef _WIN64
template <class T>
T ReadInImage(const Image& image, Va va) {
    if (!image.InImage(va, sizeof(T))) throw std::runtime_error("the import table reads outside the image at " + source::Hex(va));
    return image.Read<T>(va);
}

// The name of the function the import address table's `slot` is filled with,
// or nothing when the slot is no import or is imported by number.
std::string ImportAt(const Image& image, Va slot) {
    const Va base = image.Base();
    // The headers lie outside the sections; Image checked them when it was made.
    const auto nt = image.Read<IMAGE_NT_HEADERS64>(base + image.Read<IMAGE_DOS_HEADER>(base).e_lfanew);
    const IMAGE_DATA_DIRECTORY dir = nt.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress) return {};
    for (Va d = base + dir.VirtualAddress; d + sizeof(IMAGE_IMPORT_DESCRIPTOR) <= base + dir.VirtualAddress + dir.Size; d += sizeof(IMAGE_IMPORT_DESCRIPTOR)) {
        const auto desc = ReadInImage<IMAGE_IMPORT_DESCRIPTOR>(image, d);
        if (!desc.FirstThunk) return {};
        if (slot < base + desc.FirstThunk) continue;
        if (!desc.OriginalFirstThunk) throw std::runtime_error("an import descriptor at " + source::Hex(d) + " has no table of names");
        for (std::uint32_t n = 0;; ++n) {
            const auto name = ReadInImage<std::uint64_t>(image, base + desc.OriginalFirstThunk + n * 8u);
            if (!name) break;
            if (base + desc.FirstThunk + n * 8u != slot) continue;
            if (name & IMAGE_ORDINAL_FLAG64) return {};
            const Va text = base + static_cast<std::uint32_t>(name) + 2;
            std::string out;
            for (Va c = text; ReadInImage<char>(image, c); ++c) out += ReadInImage<char>(image, c);
            return out;
        }
    }
    return {};
}

// Throws unless the code from `f` reads none of the argument registers left
// in `gp` (rcx 1, rdx 2, r8, r9) and `xmm` before writing it. The walk keeps
// to f's first block: a call hands what is still unwritten to the callee,
// which is walked the same way up to `depth` calls deep, and the call itself
// leaves the argument registers undefined after it.
void ReadsNoArguments(const Image& image, Va setup, Va f, std::set<int> gp, std::set<int> xmm, int depth) {
    const auto where = [&](Va at) { return "the view setup at " + source::Hex(setup - image.Base()) + " at " + source::Hex(at - image.Base()); };
    const auto fail = [&](Va at) { return std::runtime_error(where(at) + " may read an argument register"); };
    for (Va at = f;;) {
        if (gp.empty() && xmm.empty()) return;
        const std::optional<Insn> i = TryDecode(image, at);
        if (!i) throw std::runtime_error(where(at) + " does not decode");
        at = i->next;
        const std::uint8_t o2 = i->opcode == 0x0F ? i->opcode2 : 0;
        if (i->Memory() && (gp.count(i->base) || gp.count(i->index))) throw fail(i->at);
        if (i->CallRel() || i->JmpRel()) {
            if (depth == 0) throw std::runtime_error(where(i->at) + " hands argument registers it has not written to a call too deep to follow");
            ReadsNoArguments(image, setup, image.Through(i->target), gp, xmm, depth - 1);
            return;
        }
        if (i->Ret()) return;
        if (i->opcode == 0xFF && i->reg >= 2 && i->reg <= 5) {
            if (i->modrm && i->mod == 3 && gp.count(i->rm)) throw fail(i->at);
            // System functions whose only argument is the one in rcx.
            const std::string import = (i->reg == 2 || i->reg == 4) && i->Absolute() ? ImportAt(image, *i->Absolute()) : std::string();
            if ((import == "EnterCriticalSection" || import == "LeaveCriticalSection") && !gp.count(1)) return;
            throw std::runtime_error(where(i->at) + " hands argument registers it has not written to a call or jump it cannot follow");
        }
        if (i->opcode == 0xEB || (i->opcode >= 0x70 && i->opcode <= 0x7F) || (i->opcode >= 0xE0 && i->opcode <= 0xE3) || (o2 >= 0x80 && o2 <= 0x8F))
            throw std::runtime_error(where(i->at) + " branches before it has written its argument registers");
        if (i->opcode == 0xC4 || i->opcode == 0xC5 || o2 == 0x38 || o2 == 0x3A || o2 == 0xC4 || (i->opcode >= 0x91 && i->opcode <= 0x97))
            throw std::runtime_error(where(i->at) + " holds an instruction whose registers this check does not read");
        // Shifts by cl, rep string moves and div read rcx or rdx unnamed, and
        // so do cpuid, rdmsr, rdpmc and xgetbv.
        if ((i->opcode == 0xD2 || i->opcode == 0xD3 || o2 == 0xA5 || o2 == 0xAD || o2 == 0xA2 || o2 == 0x32 || o2 == 0x33 || o2 == 0x01) &&
            gp.count(1))
            throw fail(i->at);
        if (i->opcode >= 0xA4 && i->opcode <= 0xAF && (i->prefixF3 || i->prefixF2) && gp.count(1)) throw fail(i->at);
        if (i->opcode == 0xF7 && (i->reg == 6 || i->reg == 7) && gp.count(2)) throw fail(i->at);
        // Moves between a general register and an xmm one: read both kinds.
        const bool mixed = o2 == 0x2A || o2 == 0x2C || o2 == 0x2D || o2 == 0x50 || o2 == 0x6E || o2 == 0x7E || o2 == 0xC5 || o2 == 0xD7;
        const bool sse = (o2 >= 0x10 && o2 <= 0x17) || (o2 >= 0x28 && o2 <= 0x2F) || (o2 >= 0x50 && o2 <= 0x7F) || o2 == 0xC2 || o2 == 0xC6 || o2 >= 0xD0;
        // ModRM.reg is part of the opcode, not a register.
        const bool extension = (i->opcode >= 0x80 && i->opcode <= 0x83) || i->opcode == 0x8F || i->opcode == 0xC0 || i->opcode == 0xC1 ||
                               i->opcode == 0xC6 || i->opcode == 0xC7 || (i->opcode >= 0xD0 && i->opcode <= 0xD3) || i->opcode == 0xF6 ||
                               i->opcode == 0xF7 || i->opcode == 0xFE || i->opcode == 0xFF || o2 == 0x18 || o2 == 0x1F || (o2 >= 0x71 && o2 <= 0x73) ||
                               o2 == 0xAE || o2 == 0xBA;
        const bool same = i->modrm && i->mod == 3 && i->reg == i->rm;
        const bool zeroing = same && (i->opcode == 0x31 || i->opcode == 0x33 || o2 == 0x57 || (o2 == 0xEF && i->prefix66));
        const bool rmRead = i->modrm && i->mod == 3 && !zeroing && !(i->opcode == 0xC7 && !i->prefix66);
        const bool regOperand = (i->modrm && !extension) || (i->opcode >= 0x50 && i->opcode <= 0x5F) || (i->opcode >= 0xB0 && i->opcode <= 0xBF);
        if (mixed) {
            if ((regOperand && (gp.count(i->reg) || xmm.count(i->reg))) || (rmRead && (gp.count(i->rm) || xmm.count(i->rm)))) throw fail(i->at);
            continue;
        }
        std::set<int>& regs = sse ? xmm : gp;
        // The forms that write the whole of their register operand without
        // reading it.
        const bool writesReg = zeroing ||
                               (!i->prefix66 && ((i->opcode >= 0xB8 && i->opcode <= 0xBF) || i->opcode == 0x8B || i->opcode == 0x8D || i->opcode == 0x63 ||
                                                 (i->opcode >= 0x58 && i->opcode <= 0x5F) || o2 == 0xB6 || o2 == 0xB7 || o2 == 0xBE || o2 == 0xBF)) ||
                               (o2 == 0x28 && !i->prefixF3 && !i->prefixF2) || (o2 == 0x10 && !i->prefixF3 && !i->prefixF2) ||
                               (o2 == 0x10 && i->Memory()) || (o2 == 0x6F && (i->prefix66 || i->prefixF3));
        if (rmRead && regs.count(i->rm)) throw fail(i->at);
        if (i->opcode == 0xC7 && !i->prefix66 && i->modrm && i->mod == 3) gp.erase(i->rm);
        if (regOperand && regs.count(i->reg)) {
            if (!writesReg) throw fail(i->at);
            regs.erase(i->reg);
        }
        if (i->opcode == 0x99) gp.erase(2);
    }
}

Scene FindSceneX64(const Image& image, const Camera& camera) {
    // IV's frame's render setup is the one function that loads the drawn
    // position and the three rows with 16-byte loads, calls
    // another function that does the same (directly or through a lone jmp),
    // and is called from one place. A data breakpoint probe in a running IV
    // (2026-11-12) saw nothing under the setup write the camera, and the
    // game's other reads of it outside the setup.
    std::map<Va, int> parts;
    for (const Va at : {camera.position, camera.right, camera.Up(), camera.Forward()}) {
        std::set<Va> fns;
        // Naming takes the nearest start that decodes to the address, which
        // for a two-byte opcode can be its second byte read as a one-byte
        // instruction; the load itself starts up to three bytes earlier.
        for (const Insn& named : Naming(image, at))
            for (Va back = 0; back <= 3; ++back) {
                const std::optional<Insn> i = TryDecode(image, named.at - back);
                if (i && i->next == named.next && i->Absolute() == at && WholeLoad(*i) && image.FunctionOf(i->at))
                    fns.insert(image.FunctionOf(i->at));
            }
        for (Va f : fns) ++parts[f];
    }
    std::set<Va> readers;
    for (const auto& [f, n] : parts)
        if (n == 4) readers.insert(f);
    std::set<Va> setups;
    for (Va f : readers)
        for (const Insn& i : Linear(image, f, 0x4000)) {
            if (image.FunctionOf(i.at) != f) break;
            if (!i.CallRel()) continue;
            Va t = i.target;
            if (const std::optional<Insn> j = TryDecode(image, t); j && j->JmpRel()) t = j->target;
            if (t != f && readers.count(t) && CallSites(image, f).size() == 1) setups.insert(f);
        }
    if (setups.size() != 1) {
        std::string list;
        for (Va f : setups) list += " " + source::Hex(f - image.Base());
        throw std::runtime_error(std::to_string(setups.size()) + " of the " + std::to_string(readers.size()) +
                                 " functions that read the whole camera call another that does, not one (at" + list + ")");
    }
    Scene s;
    s.setups.assign(setups.begin(), setups.end());
    // The backend wraps the setup as a function of no arguments, which is
    // only right while it reads none.
    ReadsNoArguments(image, s.setups[0], s.setups[0], {1, 2, 8, 9}, {0, 1, 2, 3}, 3);
    return s;
}
#else
Scene FindSceneX86(const Image& image, const Camera& camera) {
    // The view copy reads every one of the orientation's nine numbers on its
    // own; everything else reads rows whole, so the middle numbers of the
    // rows name it.
    std::map<Va, int> hits;
    for (std::uint32_t row = 0; row < 3; ++row) {
        std::set<Va> fns;
        for (const Insn& i : Naming(image, camera.right + row * camera.rowBytes + 4)) fns.insert(EntryOf(image, i.at));
        for (Va f : fns) ++hits[f];
    }
    std::vector<Va> copies;
    for (const auto& [f, n] : hits)
        if (n == 3) copies.push_back(f);
    if (copies.size() != 1)
        throw std::runtime_error(std::to_string(copies.size()) + " functions read the camera's orientation number by number, not one");
    Scene s;
    s.viewCopy = copies[0];
    std::set<Va> setups;
    for (Va site : CallSites(image, s.viewCopy)) setups.insert(EntryOf(image, site));
    if (setups.empty()) throw std::runtime_error("nothing calls the view copy " + source::Hex(s.viewCopy));
    // The backend wraps each setup as a function of no arguments: every call
    // to one must leave the stack as it was.
    for (const Va setup : setups) {
        const std::vector<Va> calls = CallSites(image, setup);
        if (calls.empty()) throw std::runtime_error("the view setup " + source::Hex(setup) + " is called from nowhere the backend can read");
        for (const Va call : calls) {
            const std::optional<Insn> after = TryDecode(image, call + 5);
            if (after && after->opcode == 0x83 && after->mod == 3 && after->rm == 4 && after->reg == 0)
                throw std::runtime_error("the view setup " + source::Hex(setup) + " is handed arguments at " + source::Hex(call));
        }
    }
    s.setups.assign(setups.begin(), setups.end());
    return s;
}
#endif

}  // namespace

Scene FindScene(const Image& image, const Camera& camera) {
#ifdef _WIN64
    return FindSceneX64(image, camera);
#else
    return FindSceneX86(image, camera);
#endif
}

namespace {

// The function the game registers for script name `name`: the name's text is
// stored into a table on the stack and the function into the next slot. The
// Third: mov dword [esp+n], text; mov dword [esp+n+4], function. IV: lea rax,
// [text]; mov [rbp+n], rax; lea rax, [function]; mov [rbp+n+8], rax.
Va ScriptFunction(const Image& image, const char* name) {
    std::string needle(1, '\0');
    needle += name;
    needle += '\0';
    const std::vector<Va> hits = image.FindAll(needle.data(), needle.size());
    if (hits.size() != 1)
        throw std::runtime_error(std::string("the script name \"") + name + "\" is in the game " + std::to_string(hits.size()) +
                                 " times, not once");
    std::set<Va> found;
    for (const Insn& i : Naming(image, hits[0] + 1)) {
#ifdef _WIN64
        if (i.opcode != 0x8D) continue;
        std::vector<Insn> next;
        for (Va at = i.next; next.size() < 3;) {
            const std::optional<Insn> n = TryDecode(image, at);
            if (!n) break;
            next.push_back(*n);
            at = n->next;
        }
        if (next.size() == 3 && next[0].opcode == 0x89 && next[0].reg == i.reg && next[1].opcode == 0x8D && next[1].Absolute() &&
            next[2].opcode == 0x89 && next[2].reg == next[1].reg && next[2].base == next[0].base && next[2].disp == next[0].disp + 8 &&
            image.InCode(*next[1].Absolute()))
            found.insert(*next[1].Absolute());
#else
        if (i.opcode != 0xC7 || i.base != 4 || !i.hasImm) continue;
        const std::optional<Insn> next = TryDecode(image, i.next);
        if (next && next->opcode == 0xC7 && next->base == 4 && next->disp == i.disp + 4 && next->hasImm &&
            image.InCode(static_cast<Va>(next->imm)))
            found.insert(static_cast<Va>(next->imm));
#endif
    }
    if (found.size() != 1)
        throw std::runtime_error(std::string("the script name \"") + name + "\" is registered with " + std::to_string(found.size()) +
                                 " functions, not one");
    return *found.begin();
}

// cmp dword ptr [<base>+disp], imm (81 /7 or 83 /7).
bool CompareDword(const Insn& i) { return (i.opcode == 0x81 || i.opcode == 0x83) && i.reg == 7 && i.Memory() && i.hasImm && !i.prefix66; }

// cutscene_check_exiting asks a function that reads the state as exiting at a
// number and above: cmp dword [state], n; setge al (The Third clears eax
// first). Fills the state and the exiting check; the number.
std::int64_t FindCutsceneExiting(const Image& image, Play& p) {
    std::int64_t exiting = 0;
    for (const Insn& call : Linear(image, ScriptFunction(image, "cutscene_check_exiting"), 0x40)) {
        if (!call.CallRel()) continue;
        const std::vector<Insn> body = Linear(image, call.target, 0x10);
        for (std::size_t k = 0; k + 1 < body.size() && k < 2; ++k)
            if (CompareDword(body[k]) && body[k].Absolute() && body[k + 1].opcode == 0x0F && body[k + 1].opcode2 == 0x9D) {
                p.cutsceneState = *body[k].Absolute();
                p.cutsceneExiting = call.target;
                exiting = body[k].imm;
            }
        if (p.cutsceneExiting) break;
    }
    if (!p.cutsceneExiting) throw std::runtime_error("cutscene_check_exiting asks no function that reads a global as exiting at a number and above");
    return exiting;
}

// The game's own check that a cutscene plays reads the state as a range that
// ends where exiting starts: mov eax,[state]; add eax,-first; then mov
// ecx,count; cmp ecx,eax; sbb eax,eax; inc eax; ret (The Third) or cmp
// eax,count; setbe al; ret (IV).
Va FindCutscenePlaying(const Image& image, const Play& p, std::int64_t exiting) {
    std::set<Va> playing;
    for (const Insn& name : Naming(image, p.cutsceneState)) {
        if (name.opcode != 0xA1 && !(name.opcode == 0x8B && name.reg == 0)) continue;
        const std::vector<Insn> body = Linear(image, name.at, 0x18);
        if (body.size() < 5 || body[1].opcode != 0x83 || body[1].reg != 0 || body[1].mod != 3 || body[1].rm != 0 || body[1].imm >= 0) continue;
        std::int64_t count = 0;
        if (body.size() >= 7 && body[2].opcode == 0xB9 && body[3].opcode == 0x3B && body[4].opcode == 0x1B && body[5].opcode == 0x40 &&
            body[6].Ret())
            count = body[2].prefix66 ? static_cast<std::int64_t>(body[2].immRaw) : body[2].imm;  // 66 B9 moves a word, not widened
        else if (body[2].opcode == 0x83 && body[2].reg == 7 && body[2].mod == 3 && body[2].rm == 0 && body[3].opcode == 0x0F &&
                 body[3].opcode2 == 0x96 && body[4].Ret())
            count = body[2].imm;
        else
            continue;
        if (-body[1].imm + count == exiting && !CallSites(image, name.at).empty()) playing.insert(name.at);
    }
    if (playing.size() != 1)
        throw std::runtime_error(std::to_string(playing.size()) + " functions read the cutscene player's state as a range ending where exiting starts, not one");
    return *playing.begin();
}

Va OneDeadCheck(const std::set<Va>& dead) {
    if (dead.size() != 1)
        throw std::runtime_error("character_is_dead asks " + std::to_string(dead.size()) + " functions that compare a character's fields, not one");
    return *dead.begin();
}

#ifdef _WIN64
// character_is_dead asks for the local player through a getter (mov rax,
// [global]; ret) and hands it to a function that takes the character (test
// rcx,rcx first) and compares fields of it with numbers.
void FindPlayerX64(const Image& image, Play& p) {
    std::set<Va> locals, dead;
    for (const Insn& call : Linear(image, ScriptFunction(image, "character_is_dead"), 0x200)) {
        if (!call.CallRel()) continue;
        const std::vector<Insn> body = Linear(image, call.target, 0x30);
        if (body.size() >= 2 && body[0].opcode == 0x8B && body[0].rexW && body[0].reg == 0 && body[0].Absolute() && body[1].Ret())
            locals.insert(*body[0].Absolute());
        if (!body.empty() && body[0].opcode == 0x85 && body[0].mod == 3 && body[0].reg == 1 && body[0].rm == 1 &&
            std::any_of(body.begin(), body.end(), [](const Insn& i) { return CompareDword(i) && i.base == 1; }))
            dead.insert(call.target);
    }
    if (locals.size() != 1)
        throw std::runtime_error("character_is_dead asks " + std::to_string(locals.size()) + " getters of a global, not one for the local player");
    p.localPlayer = *locals.begin();
    p.characterDead = OneDeadCheck(dead);
}
#else
// The HUD's per-player updates run for the local player alone: their caller
// compares the player it then pushes with the local player's global first.
// character_is_dead first asks a function that takes the character (mov
// eax,[esp+4]) and compares fields of it with numbers.
void FindPlayerX86(const Image& image, const Reticle& reticle, Play& p) {
    const std::vector<Va> updateCalls = CallSites(image, reticle.update);
    if (updateCalls.size() != 1)
        throw std::runtime_error("the HUD's reticle update is called from " + std::to_string(updateCalls.size()) + " places, not one");
    const Va caller = EntryOf(image, updateCalls[0]);
    const std::vector<Insn> callerBody = Linear(image, caller, static_cast<std::uint32_t>(updateCalls[0] - caller));
    if (callerBody.empty() || callerBody.back().opcode < 0x50 || callerBody.back().opcode > 0x57)
        throw std::runtime_error("the HUD's reticle update is not called with a register pushed just before");
    const int pushed = callerBody.back().reg;
    std::set<Va> locals;
    for (const Insn& i : callerBody)
        if (i.opcode == 0x3B && i.reg == pushed && i.Absolute() && image.InWritable(*i.Absolute(), 4)) locals.insert(*i.Absolute());
    if (locals.size() != 1)
        throw std::runtime_error("the HUD's reticle update's caller compares the player it updates with " + std::to_string(locals.size()) + " globals, not one");
    p.localPlayer = *locals.begin();
    std::set<Va> dead;
    for (const Insn& call : Linear(image, ScriptFunction(image, "character_is_dead"), 0x80)) {
        if (!call.CallRel()) continue;
        const std::vector<Insn> body = Linear(image, call.target, 0x30);
        if (body.empty() || body[0].opcode != 0x8B || body[0].base != 4 || body[0].disp != 4 || body[0].reg != 0) continue;
        if (std::any_of(body.begin(), body.end(), [](const Insn& i) { return CompareDword(i) && i.base == 0; })) dead.insert(call.target);
    }
    p.characterDead = OneDeadCheck(dead);
}
#endif

}  // namespace

Play FindPlay(const Image& image, [[maybe_unused]] const Reticle& reticle) {
    Play p;
    const std::int64_t exiting = FindCutsceneExiting(image, p);
    p.cutscenePlaying = FindCutscenePlaying(image, p, exiting);
#ifdef _WIN64
    FindPlayerX64(image, p);
#else
    FindPlayerX86(image, reticle, p);
#endif
    return p;
}

Found Discover(const Image& image) {
    Found f;
    f.camera = FindCamera(image);
    f.reticle = FindReticle(image);
    f.scene = FindScene(image, f.camera);
    f.play = FindPlay(image, f.reticle);
    return f;
}

}  // namespace uht::volition
