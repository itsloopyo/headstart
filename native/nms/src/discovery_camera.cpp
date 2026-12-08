// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// The steps discovery cannot do without: the camera manager, the projection
// helper's FOV and rows, and the camera commits.

#include <algorithm>
#include <cstring>
#include <map>
#include <optional>
#include <set>
#include <utility>

#include "discovery_match.h"
#include "discovery_parts.h"

namespace uht::nms::discover {
namespace {

// The copy accessors FindLiveAccessors reads come first in the manager's vtable.
constexpr int kAccessorSlots = 32;
// How far the projection helper's pieces sit from its movss: the mulss after
// it, the lea of the rows after that, and the two global loads before it.
constexpr std::uint32_t kMulssWithin = 0x30, kRowsWithin = 0x50, kLoadsBefore = 0x80;
// How far the gate's jump may skip: five row stores fit well inside it.
constexpr std::uint32_t kGateSkipMax = 0x80;
constexpr int kRowStores = 5;

// The live accessor: cmp byte [rcx+S],0; lea rdx,[rcx+B]; lea rax,[rcx+A];
// cmovne rax,rdx; ret (both September 2026 builds and the November one).
bool LiveAccessorShape(const Image& img, std::uint32_t fn, Cameras& out) {
    const std::vector<Insn> in = Decode(img, fn, 6);
    if (in.size() < 5) return false;
    if (!IsCmpByteMem(in[0], kRcx) || in[0].imm != 0) return false;
    std::optional<std::uint32_t> first, second;
    for (int i = 1; i <= 2; ++i) {
        if (insn::IsLea(in[i], kRax) && in[i].IsMem(kRcx)) first = static_cast<std::uint32_t>(in[i].disp);
        else if (insn::IsLea(in[i], kRdx) && in[i].IsMem(kRcx)) second = static_cast<std::uint32_t>(in[i].disp);
    }
    // cmovne rax, rdx
    const Insn& c = in[3];
    if (!first || !second || !(c.map == 1 && c.opcode2 == 0x45 && c.mod == 3 && c.reg == kRax && c.rm == kRdx)) return false;
    if (!insn::IsRet(in[4])) return false;
    out = {static_cast<std::uint32_t>(in[0].disp), *first, *second};
    return true;
}

// What one projection helper reads (FindProjectionHelper).
struct HelperReads {
    std::uint32_t scale, field, rows, globals, graphics;
};

// The helper whose movss xmm6, [rip + scale] is at `movss`, or nothing when the
// code there is not the helper's shape or its rows are none of `rowOffsets`.
std::optional<HelperReads> ReadHelper(const Image& img, std::uint32_t movss, const std::set<std::uint32_t>& rowOffsets) {
    const std::uint8_t kMulss[] = {0xF3, 0x0F, 0x59, 0xB0};
    const Section& text = img.Text();
    std::uint32_t mulss = 0;
    for (std::uint32_t i = movss + 8; i < movss + kMulssWithin && text.Contains(i, 8); ++i)
        if (std::memcmp(img.At(i), kMulss, sizeof(kMulss)) == 0) {
            mulss = i;
            break;
        }
    if (!mulss) return std::nullopt;
    const std::uint32_t field = img.U32(mulss + 4);
    // lea r8, [rax + disp32] or [rax + disp8]
    std::optional<std::uint32_t> rows;
    for (std::uint32_t i = mulss + 8; i < mulss + kRowsWithin && text.Contains(i, 7); ++i) {
        if (img.U8(i) == 0x4C && img.U8(i + 1) == 0x8D && img.U8(i + 2) == 0x80) {
            rows = img.U32(i + 3);
            break;
        }
        if (img.U8(i) == 0x4C && img.U8(i + 1) == 0x8D && img.U8(i + 2) == 0x40) {
            rows = img.U8(i + 3);
            break;
        }
    }
    if (!rows || !rowOffsets.count(*rows)) return std::nullopt;
    // mov r64, [rip + d]: the first two distinct targets.
    std::vector<std::uint32_t> loads;
    for (std::uint32_t i = movss > kLoadsBefore ? movss - kLoadsBefore : 0; i < movss; ++i) {
        if (img.U8(i) != 0x48 || img.U8(i + 1) != 0x8B || (img.U8(i + 2) & 0xC7) != 0x05) continue;
        const std::uint32_t target = RipTargetAt(img, i, 3, 7);
        if (loads.size() < 2 && (loads.empty() || loads[0] != target)) loads.push_back(target);
    }
    if (loads.size() != 2) return std::nullopt;
    return HelperReads{RipTargetAt(img, movss, 4, 8), field, *rows, loads[0], loads[1]};
}

// The gate the camera commit sits behind: the engine writes this frame's rows
// to the render block, then to the camera's own block only when a byte of a
// global is zero, and the jump that skips that write lands just after it,
// which is reached either way:
//     cmp byte [rax + gate], 0 ; jne after
//     movups [cam], xmm ... five rows ... [cam + 0x40]
//   after:
// The gate's byte has moved (0x4FF, then 0x603 in November 2026), so the shape
// is matched with any displacement; what pins it to the camera is the five
// row stores at +0x00 .. +0x40 of one register and the function they sit in.
// The commit whose gate starts at `i` in chunk `c`, or nothing.
std::optional<CommitSite> CommitBehindGate(const Image& img, const std::vector<Chunk>& chunks, const Chunk& c, std::uint32_t i) {
    std::uint32_t at = i;
    if (img.U8(at) == 0x41) ++at;  // REX.B for r8..r15
    if (img.U8(at) != 0x80 || (img.U8(at + 1) & 0xF8) != 0xB8 || (img.U8(at + 1) & 7) == 4 || img.U8(at + 6) != 0x00 || img.U8(at + 7) != 0x75)
        return std::nullopt;
    const std::uint32_t jne = at + 7;
    const std::uint32_t after = static_cast<std::uint32_t>(static_cast<std::int64_t>(jne) + 2 + static_cast<std::int8_t>(img.U8(jne + 1)));
    // The stores can run on into the function's next chunk (the
    // third-person cameras' do), but not out of the function.
    if (after <= jne + 2 || after > jne + kGateSkipMax || PrimaryAt(chunks, after) != c.primary) return std::nullopt;
    int base = -1, stores = 0;
    std::uint32_t pc = jne + 2;
    while (pc < after) {
        const std::vector<Insn> one = Decode(img, pc, 1);
        if (one.empty()) return std::nullopt;
        const Insn& in = one[0];
        // movups [base + disp], xmm (0F 11)
        if (in.map == 1 && in.opcode2 == 0x11 && in.HasMemory() && in.index == Insn::kNone && !in.vex) {
            if (base < 0) base = in.base;
            if (in.base != base || in.disp != 0x10 * stores) return std::nullopt;
            ++stores;
        }
        pc += in.len;
    }
    if (pc != after || stores != kRowStores || base < 0 || base == insn::kRsp || base == Insn::kRip) return std::nullopt;
    return CommitSite{after, base, {}};
}

std::vector<CommitSite> GatesIn(const Image& img, const std::vector<Chunk>& chunks, const Chunk& c) {
    std::vector<CommitSite> out;
    std::set<std::uint32_t> seen;
    for (std::uint32_t i = c.begin; i + 9 <= c.end; ++i) {
        std::optional<CommitSite> site = CommitBehindGate(img, chunks, c, i);
        if (site && seen.insert(site->rva).second) out.push_back(std::move(*site));
    }
    return out;
}

}  // namespace

// The camera manager's live accessors: the slots its copy accessors call, each
// a choice between the manager's two cameras by its selector byte. There are
// two since September 2026, one for each camera's object and one for its
// drawn rows (build_resolver.cpp ResolveCameraManager, where the object's was
// slot 9 on every build); FindManager keeps the one the engine's own
// projection asks for its camera.
bool FindLiveAccessors(const Image& img, std::map<int, Cameras>& out, std::string& why) {
    std::uint32_t vt = 0;
    if (!Vtable(img, "cGcCameraManager", vt, why)) return false;
    const int n = SlotCount(img, vt);
    for (int s = 0; s < n && s < kAccessorSlots; ++s) {
        for (const Insn& in : Decode(img, Slot(img, vt, s), 8))
            if (IsCallThrough(in, kRax) && in.disp >= 0 && in.disp % 8 == 0 && in.disp / 8 < n) {
                Cameras c;
                const int called = static_cast<int>(in.disp / 8);
                if (LiveAccessorShape(img, Slot(img, vt, called), c)) out[called] = c;
                break;
            }
    }
    if (out.empty()) {
        why = "cGcCameraManager: no copy accessor calls a slot that picks one of two cameras";
        return false;
    }
    return true;
}

// The engine's own camera world-to-screen helper:
//     movss xmm6, [rip + scale]   ; the global FOV scale
//     mulss xmm6, [rax + field]   ; the camera's own field
//     lea   r8,   [rax + rows]    ; the rows it hands the projection
// The rows are where the camera manager's live accessors put the drawn rows
// against the camera object: one accessor returns each camera's object and
// another its rows, the same distance on in both cameras (`live`), which ties
// the rows to the camera object. The two globals it loads just before are the
// globals block and the graphics manager, in that order.
bool FindProjectionHelper(const Image& img, const std::map<int, Cameras>& live, Resolved& r, std::uint32_t& helper, std::string& why) {
    std::set<std::uint32_t> rowOffsets;
    for (const auto& [sa, a] : live)
        for (const auto& [sb, b] : live)
            if (b.first > a.first && b.second > a.second && b.first - a.first == b.second - a.second) rowOffsets.insert(b.first - a.first);
    const std::uint8_t kMovss[] = {0xF3, 0x0F, 0x10, 0x35};
    for (const std::uint32_t movss : img.Find(img.Text(), kMovss, sizeof(kMovss))) {
        const std::optional<HelperReads> h = ReadHelper(img, movss, rowOffsets);
        if (!h) continue;
        // Every helper of this shape must read the same things: two that
        // disagree leave which is the camera's a guess.
        if (helper && (h->scale != r.fovScale || h->field != r.fovField || h->rows != r.renderRows || h->globals != r.globals || h->graphics != r.graphics)) {
            why = Format("two camera projection helpers disagree (RVA 0x%X and 0x%X)", helper, movss);
            return false;
        }
        if (helper) continue;
        r.fovScale = h->scale;
        r.fovField = h->field;
        r.renderRows = h->rows;
        r.globals = h->globals;
        r.graphics = h->graphics;
        helper = movss;
    }
    if (helper) return true;
    why = Format("no camera projection helper reads the FOV scale, the camera's field and rows where the live accessors put them (%zu ways)",
                 rowOffsets.size());
    return false;
}

// The projection helper's FOV field is taken from the helper's shape alone, so
// it is checked against the rest of the game's code: every function that
// loads the FOV scale and multiplies it straight away by a field of an object
// (FovFieldBeside) counts for that field (CountFieldVotes), and the helper's
// must be counted by more functions than every other field together.
void ConfirmFovField(const Image& img, const std::vector<Chunk>& chunks, Resolved& r) {
    const Refs refs = RefsTo(img, chunks, {r.fovScale});
    std::map<std::int64_t, std::set<std::uint32_t>> by;  // field -> the functions that multiply the scale by it
    for (const auto& [target, named] : refs.by)
        for (const Insn& ref : named) {
            const Around around = CodeAround(img, chunks, ref.rva);
            const auto at = std::find_if(around.code.begin(), around.code.end(), [&](const Insn& in) { return in.rva == ref.rva; });
            if (at == around.code.end()) continue;
            if (const std::optional<std::int64_t> f = FovFieldBeside(around.code, static_cast<std::size_t>(at - around.code.begin())))
                by[*f].insert(around.start);
        }
    const FieldVotes votes = CountFieldVotes(by, *r.fovField);
    const bool kept = !refs.unread && votes.mine > votes.others;
    r.notes.push_back(Format("discovery: %zu function(s) multiply the FOV scale by the helper's field +0x%X, %zu by other fields, %zu reads unread%s",
                             votes.mine, *r.fovField, votes.others, refs.unread, kept ? "" : ": no FOV field, so the zoom and the crosshair go without it"));
    if (!kept) r.fovField.reset();
}

// The graphics manager's render size: the projection helper hands the
// graphics manager in rcx to the engine's world-to-screen, which, or a
// function it hands the manager on to in rcx, works out the aspect from it
// (DividedSizes).
void FindRenderSize(const Image& img, const std::vector<Chunk>& chunks, std::uint32_t helper, Resolved& r) {
    const std::uint32_t primary = PrimaryAt(chunks, helper);
    std::set<std::uint32_t> projections;
    std::set<int> graphics;
    for (const Insn& in : FunctionCode(img, chunks, primary)) {
        std::uint32_t g = 0;
        const bool loads = RipLoad(in, in.reg, g) && g == r.graphics;
        const int copyDst = insn::RegRegDst(in);
        const bool copies = copyDst != Insn::kNone && in.rex_w && graphics.count(in.opcode == 0x8B ? in.rm : in.reg);
        if (insn::IsCall(in) && in.rva > helper && graphics.count(kRcx)) projections.insert(in.target);
        std::erase_if(graphics, [&](int reg) { return insn::Clobbers(in, reg); });
        if (copies) graphics.insert(copyDst);
        else if (loads) graphics.insert(in.reg);
    }
    std::set<std::pair<std::uint32_t, std::uint32_t>> sizes;
    for (const std::uint32_t p : projections) {
        std::set<std::uint32_t> handed;
        DividedSizes(FunctionCode(img, chunks, p), sizes, &handed);
        for (const std::uint32_t h : handed) DividedSizes(FunctionCode(img, chunks, h), sizes, nullptr);
    }
    if (sizes.size() != 1) {
        r.notes.push_back(Format("discovery: no render size: the world-to-screen the helper hands the graphics manager to divides %zu pairs of its ints, not one",
                                 sizes.size()));
        return;
    }
    r.renderSize = RenderSize{sizes.begin()->first, sizes.begin()->second};
}

// The camera manager's offset in the globals block: wherever the code asks the
// manager for the live camera, it is `mov rcx,[rip+globals]; add rcx,manager;
// mov rax,[rcx]; call [rax+live*8]`. The projection helper's function opens
// with it; every such site must agree.
bool FindManager(const Image& img, const std::vector<Chunk>& chunks, std::uint32_t helper, const std::map<int, Cameras>& live,
                 int& liveSlot, Resolved& r, std::string& why) {
    const std::uint32_t primary = PrimaryAt(chunks, helper);
    if (!primary) {
        why = "the projection helper has no unwind entry";
        return false;
    }
    std::set<std::pair<std::uint32_t, int>> seen;
    for (const Insn& in : Decode(img, primary, 64)) {
        std::uint32_t g = 0;
        if (!RipLoad(in, kRcx, g) || g != r.globals) continue;
        std::optional<std::uint32_t> manager;
        bool loaded = false;
        for (const Insn& n : Decode(img, in.rva + in.len, 10)) {
            std::uint32_t imm = 0;
            if (!manager && AddImm(n, kRcx, imm)) manager = imm;
            else if (manager && insn::IsMovRegFromMem(n, kRax) && n.IsMem(kRcx) && n.disp == 0) loaded = true;
            else if (manager && loaded && IsCallThrough(n, kRax) && n.disp % 8 == 0 && live.count(static_cast<int>(n.disp / 8))) {
                seen.insert({*manager, static_cast<int>(n.disp / 8)});
                break;
            }
        }
    }
    if (seen.size() != 1) {
        why = Format("the projection helper asks the camera manager for its camera %zu different ways", seen.size());
        return false;
    }
    r.manager = seen.begin()->first;
    liveSlot = seen.begin()->second;
    r.cameras = live.at(liveSlot);
    return true;
}

// First person (on foot and in the cockpit), then the third-person cameras,
// which share one function on every Steam build seen. The first behaviour's
// commit is required; a later one that is missing is a note. A behaviour's
// update, which writes its frame into the camera, is the one function among
// its vtable's slots that holds a commit.
bool FindCommits(const Image& img, const std::vector<Chunk>& chunks, Resolved& r, std::string& why) {
    const char* kBehaviours[] = {"cGcCameraBehaviourFirstPerson", "cGcCameraBehaviourThirdPerson", "cGcCameraBehaviourPlayerThirdPerson",
                                 "cGcCameraBehaviourSpacewalkThirdPerson"};
    std::set<std::uint32_t> done;
    for (const char* name : kBehaviours) {
        std::uint32_t vt = 0;
        std::string missing;
        if (!Vtable(img, name, vt, missing)) {
            if (r.commits.empty()) {
                why = missing;
                return false;
            }
            r.notes.push_back(std::string("discovery: no ") + name + " (" + missing + ")");
            continue;
        }
        std::set<std::uint32_t> slots;
        for (int s = 0, n = SlotCount(img, vt); s < n; ++s)
            if (const std::uint32_t f = Slot(img, vt, s)) slots.insert(f);
        std::map<std::uint32_t, std::vector<CommitSite>> byFunction;
        for (const Chunk& c : chunks)
            if (slots.count(c.primary))
                for (CommitSite& s : GatesIn(img, chunks, c)) byFunction[c.primary].push_back(std::move(s));
        if (byFunction.size() > 1) {
            const std::string what = Format("%zu of %s's functions hold camera commits, not its update alone", byFunction.size(), name);
            if (r.commits.empty()) {
                why = what;
                return false;
            }
            r.notes.push_back("discovery: " + what + "; that camera is left alone");
            continue;
        }
        if (!byFunction.empty() && !done.insert(byFunction.begin()->first).second) continue;
        std::vector<CommitSite> sites = byFunction.empty() ? std::vector<CommitSite>{} : byFunction.begin()->second;
        if (sites.size() != 1) {
            const std::string what = byFunction.empty()
                                         ? Format("none of %s's functions holds a camera commit", name)
                                         : Format("%s's update (RVA 0x%X) holds %zu camera commits, not one", name, byFunction.begin()->first, sites.size());
            if (r.commits.empty()) {
                why = what;
                return false;
            }
            r.notes.push_back("discovery: " + what + "; that camera is left alone");
            continue;
        }
        sites[0].behaviour = name;
        r.commits.push_back(sites[0]);
    }
    return true;
}

}  // namespace uht::nms::discover
