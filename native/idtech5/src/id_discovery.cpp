// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "id_discovery.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <map>
#include <set>
#include <unordered_set>
#include <vector>

#include "hde/hde64.h"
#include "image_scan.h"

namespace uht::idt {
namespace {

// The Setup error string, which every id Tech 5 renderer carries and the
// Wolfenstein and Dishonored 2 mods found Setup through.
constexpr char kSetupText[] = "idRenderView: MVP Matrix Invert failed!";
// The profiler zone of Void's one dispatcher for Havok cast queries
// (dishonored-2-headtracking src/hooks/steam_offsets.cpp).
constexpr char kCastRayText[] = "TtWorldCastRay";
// The SWF sprite draw's error, which names the function.
constexpr char kSpriteText[] = "%s: RenderSprite: spriteInstance == NULL";

// How far after a label's lea its call may come: the label is a late
// argument, so the others are stored between the two.
constexpr std::size_t kCallWindow = 0x80;
// How far before a label's lea the object the call works on is loaded.
constexpr std::size_t kGlobalBefore = 0x100;
// Room past a part's last byte, so the decoder never reads off the buffer.
constexpr std::size_t kDecodePad = 16;
// The longest a label string's "<path>.cpp(<line>" head is looked back over.
constexpr int kMaxLabelHead = 512;
// Past this many slots a crosshair element's update would be a surprise; a
// slot outside the code ends the vtable sooner.
constexpr int kElementSlots = 32;

constexpr std::uint8_t kCallRel32 = 0xE8;

std::string Hex(std::uintptr_t v) {
    char buf[24];
    std::snprintf(buf, sizeof(buf), "0x%llx", static_cast<unsigned long long>(v));
    return buf;
}

// The four bytes of `v` as they sit in the image.
std::string Le32(std::uint32_t v) {
    std::string bytes(4, '\0');
    std::memcpy(bytes.data(), &v, 4);
    return bytes;
}

std::uintptr_t Rel32Target(std::uintptr_t next, std::uint32_t imm) {
    return next + static_cast<std::intptr_t>(static_cast<std::int32_t>(imm));
}

// One decoded instruction of a part: where it is, and the part's bytes from
// it to the part's end (`left` of them, the buffer padded past that).
struct Insn {
    const hde64s& h;
    unsigned len;
    std::uintptr_t address;
    const std::uint8_t* bytes;
    std::size_t left;
};

// Hands `fn` each instruction of `part` in order until it returns true, which
// this then returns. A part that does not read gives nothing; decoding stops
// at the first instruction that does not decode.
template <class Fn>
bool AnyInstructionIn(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::Range& part, Fn&& fn) {
    if (part.end <= part.begin) return false;
    const std::size_t size = part.end - part.begin;
    std::vector<std::uint8_t> bytes(size + kDecodePad, 0);
    if (!mem.Read(part.begin, bytes.data(), size)) return false;
    for (std::size_t at = 0; at < size;) {
        hde64s h{};
        const unsigned len = hde64_disasm(bytes.data() + at, &h);
        if (!len || (h.flags & F_ERROR)) return false;
        if (fn(Insn{h, len, part.begin + at, bytes.data() + at, size - at})) return true;
        at += len;
    }
    return false;
}

// AnyInstructionIn over every part of the function at `root`.
template <class Fn>
bool AnyInstruction(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& code, std::uintptr_t root, Fn&& fn) {
    for (const cameraunlock::memory::Range& part : code.Parts(root))
        if (AnyInstructionIn(mem, part, fn)) return true;
    return false;
}

// Whether any 32-bit word at any byte of the function's parts passes `test`.
template <class Test>
bool AnyDword(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& code, std::uintptr_t root, Test&& test) {
    for (const cameraunlock::memory::Range& part : code.Parts(root)) {
        std::vector<std::uint8_t> bytes(part.end - part.begin, 0);
        if (!mem.Read(part.begin, bytes.data(), bytes.size())) continue;
        for (std::size_t i = 0; i + 4 <= bytes.size(); ++i) {
            std::uint32_t v = 0;
            std::memcpy(&v, bytes.data() + i, 4);
            if (test(v)) return true;
        }
    }
    return false;
}

bool BodyHas(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& code, std::uintptr_t root, std::uint32_t mark) {
    return AnyDword(mem, code, root, [mark](std::uint32_t v) { return v == mark; });
}

bool BodyHasIn(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& code, std::uintptr_t root, std::uint32_t lo, std::uint32_t hi) {
    return AnyDword(mem, code, root, [lo, hi](std::uint32_t v) { return v >= lo && v < hi; });
}

// The rel32 call that follows `from` within the window, decoding instruction
// by instruction so an E8 inside another instruction is not taken for one.
// Stops at a return or a jump: the call has to be in the same straight run.
std::uintptr_t NextCall(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, std::uintptr_t from) {
    std::uint8_t bytes[kCallWindow + kDecodePad] = {};
    if (!mem.Read(from, bytes, sizeof(bytes))) return 0;
    std::size_t at = 0;
    while (at < kCallWindow) {
        hde64s h{};
        const unsigned len = hde64_disasm(bytes + at, &h);
        if (!len || (h.flags & F_ERROR)) return 0;
        if (h.opcode == kCallRel32 && len == 5) {
            const std::uintptr_t target = Rel32Target(from + at + 5, h.imm.imm32);
            return map.InCode(target) ? target : 0;
        }
        if (h.opcode == 0xC3 || h.opcode == 0xC2 || h.opcode == 0xE9 || h.opcode == 0xEB) return 0;
        at += len;
    }
    return 0;
}

// Whether a part of the function compares a memory operand at displacement
// `disp`: cmp r/m, r; cmp r, r/m; or cmp r/m, imm.
bool Compares(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& code, std::uintptr_t root, std::uint32_t disp) {
    return AnyInstruction(mem, code, root, [disp](const Insn& i) {
        const hde64s& h = i.h;
        const bool cmp = h.opcode == 0x39 || h.opcode == 0x3B || ((h.opcode == 0x81 || h.opcode == 0x83) && h.modrm_reg == 7);
        return cmp && (h.flags & F_DISP32) && h.disp.disp32 == disp;
    });
}

// Whether a part of the function compares the byte at displacement `disp`:
// cmp r/m8, imm8; cmp r/m8, r8; or cmp r8, r/m8.
bool ComparesByte(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& code, std::uintptr_t root, std::uint32_t disp) {
    return AnyInstruction(mem, code, root, [disp](const Insn& i) {
        const hde64s& h = i.h;
        const bool cmp = h.opcode == 0x38 || h.opcode == 0x3A || (h.opcode == 0x80 && h.modrm_reg == 7);
        return cmp && (h.flags & F_DISP32) && h.disp.disp32 == disp;
    });
}

// Whether the function has an instruction 0F `op2` with a 32-bit displacement
// of `disp`, behind the prefix `prefix`, or behind none of 66, F2 and F3 when
// `prefix` is 0: F3 0F 59 is mulss, 0F 10 with no prefix movups.
bool HasSseAt(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& code, std::uintptr_t root, std::uint8_t prefix, std::uint8_t op2, std::uint32_t disp) {
    return AnyInstruction(mem, code, root, [=](const Insn& i) {
        const hde64s& h = i.h;
        const bool prefixed = prefix == 0 ? !(h.flags & (F_PREFIX_REP | F_PREFIX_66)) : i.bytes[0] == prefix;
        return h.opcode == 0x0F && h.opcode2 == op2 && prefixed && (h.flags & F_DISP32) && h.disp.disp32 == disp;
    });
}

// The rel32 calls the function makes: their targets.
std::unordered_set<std::uintptr_t> Callees(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& code, std::uintptr_t root) {
    std::unordered_set<std::uintptr_t> out;
    AnyInstruction(mem, code, root, [&](const Insn& i) {
        if (i.h.opcode == kCallRel32 && i.len == 5) {
            const std::uintptr_t target = Rel32Target(i.address + 5, i.h.imm.imm32);
            if (map.InCode(target)) out.insert(target);
        }
        return false;
    });
    return out;
}

// Whether the first instruction of the function's main part that names r9
// stores r9d to [rsp + disp8]: the incoming fourth argument, kept as it came.
bool FirstR9IsArgumentStore(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& code, std::uintptr_t root) {
    bool stores = false;
    AnyInstructionIn(mem, code.PartAt(root), [&stores](const Insn& i) {
        const hde64s& h = i.h;
        const bool modrm = (h.flags & F_MODRM) != 0;
        const bool regR9 = modrm && h.rex_r && h.modrm_reg == 1;
        const bool rmR9 = modrm && h.modrm_mod == 3 && h.rex_b && h.modrm_rm == 1;
        const bool sibR9 = modrm && h.modrm_mod != 3 && h.modrm_rm == 4 && ((h.rex_b && h.sib_base == 1) || (h.rex_x && h.sib_index == 1));
        const bool baseR9 = modrm && h.modrm_mod != 3 && h.modrm_rm == 1 && h.rex_b;
        const bool inOpcode = !modrm && h.rex_b && (h.opcode & 7) == 1 &&
                              ((h.opcode >= 0x50 && h.opcode <= 0x5F) || (h.opcode >= 0xB8 && h.opcode <= 0xBF) ||
                               (h.opcode >= 0x90 && h.opcode <= 0x97));
        if (!regR9 && !rmR9 && !sibR9 && !baseR9 && !inOpcode) return false;
        stores = h.opcode == 0x89 && regR9 && !h.rex_w && h.modrm_mod == 1 && h.modrm_rm == 4 && h.sib_base == 4 && !h.rex_b &&
                 h.sib_index == 4 && !h.rex_x;
        return true;
    });
    return stores;
}

// Whether `fn` opens by copying the view's origin out through rdx
// (mov eax, [rcx + origin]; mov [rdx], eax) and copies its axis out through
// r8 soon after (mov eax, [rcx + axis]; mov [r8], eax).
bool CopiesOriginAxis(const cameraunlock::memory::Memory& mem, std::uintptr_t fn, std::uint32_t origin, std::uint32_t axis) {
    constexpr std::size_t kWindow = 0x40;
    std::uint8_t bytes[kWindow] = {};
    if (!mem.Read(fn, bytes, sizeof(bytes))) return false;
    std::uint32_t disp = 0;
    std::memcpy(&disp, bytes + 2, 4);
    if (bytes[0] != 0x8B || bytes[1] != 0x81 || disp != origin || bytes[6] != 0x89 || bytes[7] != 0x02) return false;
    for (std::size_t i = 8; i + 9 <= kWindow; ++i) {
        std::memcpy(&disp, bytes + i + 2, 4);
        if (bytes[i] == 0x8B && bytes[i + 1] == 0x81 && disp == axis && bytes[i + 6] == 0x41 && bytes[i + 7] == 0x89 && bytes[i + 8] == 0x00)
            return true;
    }
    return false;
}

// Every rel32 call in the code to one of `targets`, by target: the call's address.
std::map<std::uintptr_t, std::vector<std::uintptr_t>> CallsTo(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map,
                                                              const std::unordered_set<std::uintptr_t>& targets) {
    std::map<std::uintptr_t, std::vector<std::uintptr_t>> out;
    for (const CallRef& call : RelCallRefs(mem, map.code, targets)) out[call.target].push_back(call.at);
    return out;
}

std::unordered_set<std::uintptr_t> RootsOf(const cameraunlock::memory::CodeMap& code, const std::vector<std::uintptr_t>& sites) {
    std::unordered_set<std::uintptr_t> roots;
    for (std::uintptr_t at : sites)
        if (const std::uintptr_t root = code.RootOf(at)) roots.insert(root);
    return roots;
}

std::uintptr_t OnlyOne(const std::unordered_set<std::uintptr_t>& roots) { return roots.size() == 1 ? *roots.begin() : 0; }

// The one function that loads one of `strings` and passes `keep`. A cold
// fragment chains back to its function's start.
template <class Keep>
std::uintptr_t OnlyFunctionLoading(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& code,
                                   const std::unordered_set<std::uintptr_t>& strings, Keep&& keep) {
    std::unordered_set<std::uintptr_t> roots;
    for (const LeaRef& ref : RipLeaRefs(mem, map.code, strings))
        if (const std::uintptr_t root = code.RootOf(ref.at); root && keep(root)) roots.insert(root);
    return OnlyOne(roots);
}

// Where each "<path>.cpp(<line>) : <label>" string starts.
std::unordered_set<std::uintptr_t> LabelStrings(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const std::string& label) {
    const std::string tail = ") : " + label + std::string(1, '\0');
    std::unordered_set<std::uintptr_t> strings;
    for (std::uintptr_t end : cameraunlock::memory::FindBytes(mem, map.readonly, tail)) {
        // Back to the string's start, past "<path>.cpp(<line>".
        std::uintptr_t start = end;
        for (int i = 0; i < kMaxLabelHead; ++i) {
            char c = 0;
            if (!mem.Get(start - 1, c) || c == 0) break;
            --start;
        }
        // "<path>.cpp(<line>", with the line number between ".cpp(" and the tail.
        std::string head(end - start, '\0');
        if (head.empty() || !mem.Read(start, head.data(), head.size()) || head.find(".cpp(") == std::string::npos) continue;
        strings.insert(start);
    }
    return strings;
}

template <class Key>
Key MostVoted(const std::map<Key, int>& votes) {
    Key best{};
    int most = 0;
    for (const auto& [key, n] : votes)
        if (n > most) best = key, most = n;
    return best;
}

bool InWritable(const cameraunlock::memory::ModuleMap& map, std::uintptr_t at) {
    for (const cameraunlock::memory::Range& r : map.writable)
        if (r.Contains(at, 8)) return true;
    return false;
}

// The first of `names` the class has: Wolfenstein's name, then Void's.
const Field* FieldOf(const TypeInfo& t, const char* cls, std::initializer_list<const char*> names) {
    for (const char* n : names)
        if (const Field* f = t.FindField(cls, n)) return f;
    return nullptr;
}

// The offset of the first of `names` the class has; -1 when it has none, and
// then `why` names them all unless it already says something.
std::int32_t Offset(const TypeInfo& t, const char* cls, std::initializer_list<const char*> names, std::string& why) {
    if (const Field* f = FieldOf(t, cls, names)) return f->offset;
    if (why.empty()) {
        why = std::string("the type tables have no ") + cls + "." + *names.begin();
        for (auto n = names.begin() + 1; n != names.end(); ++n) why += std::string(" or ") + *n;
    }
    return -1;
}

// Every field the backend reads, from the type tables. `why` says what a
// build lacks that the backend cannot run without; the rest are -1 when absent.
Layout ReadLayout(const TypeInfo& t, std::string& why) {
    Layout l;
    l.game = Offset(t, "idRenderView", {"g", "m_gameRV"}, why);
    l.render = Offset(t, "idRenderView", {"r", "m_renderRV"}, why);
    l.vieworg = Offset(t, "renderView_t", {"vieworg"}, why);
    l.viewaxis = Offset(t, "renderView_t", {"viewaxis"}, why);
    if (const Field* f = t.FindField("renderView_t", "fov_y")) {
        l.fovY = f->offset;
        if (const Field* x = t.FindField("renderView_t", "fov_x")) l.fovX = x->offset;
    } else if (const Field* r = t.FindField("renderView_t", "fov_y_RADIANS")) {
        l.fovY = r->offset;
        l.fovRadians = true;
        if (const Field* x = t.FindField("renderView_t", "fov_x_RADIANS")) l.fovX = x->offset;
    } else if (why.empty()) {
        why = "renderView_t has neither fov_y nor fov_y_RADIANS";
    }
    if (const Field* f = t.FindField("renderView_t", "useExplicitProjectionMatrix")) l.explicitProjection = f->offset;
    const Field* inhibit = t.FindField("renderView_t", "inhibitModelFovScale");
    const Field* scale = t.FindField("idRenderModelParms", "fovScale");
    if (!inhibit || !scale)
        l.modelFovWhy = std::string("the type tables have no ") + (!inhibit ? "renderView_t.inhibitModelFovScale" : "idRenderModelParms.fovScale");
    else if (inhibit->type != "bool" || scale->type != "float")
        l.modelFovWhy = "renderView_t.inhibitModelFovScale is a " + inhibit->type + " and idRenderModelParms.fovScale a " + scale->type +
                        ", not a bool and a float";
    else
        l.inhibitModelFovScale = inhibit->offset, l.modelFovScale = scale->offset;
    if (const Field* g = t.FindField("idView", "gameview"); g && g->type == "renderView_t") {
        const Field* m = FieldOf(t, "idView", {"worldSpaceMVPMatrix", "viewProjectionMatrix"});
        const Field* s = t.FindField("idView", "lastMatrixUpdateFrame");
        if (m && s) l.viewGameview = g->offset, l.viewMatrix = m->offset, l.viewMatrixFrame = s->offset;
    }
    if (const std::optional<ListLayout> list = ListLayoutOf(t, l.listWhy)) l.listData = list->data, l.listNum = list->num;
    if (const Field* list = t.FindField("idSWFSpriteInstance", "displayList");
        list && list->type.rfind("idList < swfDisplayEntry_t ", 0) == 0 && l.listData >= 0) {
        constexpr std::uint64_t kMaxEntrySize = 0x1000;
        constexpr std::int32_t kVec4W = 12;
        const ClassInfo* entry = t.Class("swfDisplayEntry_t");
        const Field* cxf = t.FindField("swfDisplayEntry_t", "cxf");
        const Field* mul = t.FindField("swfColorXform_t", "mul");
        if (entry && entry->size > 0 && entry->size < kMaxEntrySize && cxf && cxf->type == "swfColorXform_t" && mul && mul->type == "idVec4") {
            l.spriteDisplayList = list->offset;
            l.displayEntrySize = static_cast<std::int32_t>(entry->size);
            l.displayEntryAlpha = cxf->offset + mul->offset + kVec4W;
        }
    }
    l.gamestate = Offset(t, "idGameLocal", {"gamestate", "m_gamestate"}, why);
    if (const Field* f = t.FindField("idGameLocal", "gameIsPaused")) l.paused = f->offset;
    if (const Field* f = t.FindField("idGameLocal", "playerEntities"); f && l.listData >= 0) l.players = f->offset;
    const Field* matrix = t.FindField("swfRenderState_t", "matrix");
    const Field* tx = t.FindField("swfMatrix_t", "tx");
    const Field* ty = t.FindField("swfMatrix_t", "ty");
    if (matrix && matrix->type == "swfMatrix_t" && tx && ty && tx->type == "float" && ty->type == "float" && (matrix->offset + tx->offset) % 4 == 0 &&
        (matrix->offset + ty->offset) % 4 == 0)
        l.stateTx = (matrix->offset + tx->offset) / 4, l.stateTy = (matrix->offset + ty->offset) / 4;
    const ClassInfo* trace = t.Class("trace_t");
    const Field* fraction = t.FindField("trace_t", "fraction");
    if (trace && fraction && fraction->type == "float" && trace->size > 0 && trace->size <= static_cast<std::uint64_t>(kTraceBuffer))
        l.traceSize = static_cast<std::int32_t>(trace->size), l.traceFraction = fraction->offset;
    if (const Field* f = t.FindField("idEntity", "entityNumber")) l.entityNumber = f->offset;
    if (const Field* f = t.FindField("idClientGame", "clip")) l.clientClip = f->offset;
    return l;
}

// Whether Translation at `fn` takes its result third, as the call sites pass
// it: before its first call or branch away it tests r8 (or a copy of it) for
// null, choosing the synchronous path (TNO Steam RVA 0x215320: test r8, r8;
// jne).
bool TestsResultFirst(const cameraunlock::memory::Memory& mem, std::uintptr_t fn) {
    constexpr int kR8 = 8, kReach = 24;
    std::set<int> holding{kR8};
    std::uintptr_t at = fn;
    for (int i = 0; i < kReach; ++i) {
        std::uint8_t b[16];
        if (!mem.Read(at, b, sizeof b)) return false;
        hde64s h{};
        const unsigned len = hde64_disasm(b, &h);
        if (!len || (h.flags & F_ERROR)) return false;
        const int reg = h.modrm_reg | (h.rex_r ? 8 : 0), rm = h.modrm_rm | (h.rex_b ? 8 : 0);
        const bool modrm = (h.flags & F_MODRM) != 0;
        if (h.opcode == 0x85 && modrm && h.modrm_mod == 3 && h.rex_w && reg == rm && holding.count(reg)) return true;
        if (h.opcode == 0xE8 || h.opcode == 0xC3 || h.opcode == 0xE9 || h.opcode == 0xEB || (h.opcode >= 0x70 && h.opcode <= 0x7F) ||
            (h.opcode == 0x0F && h.opcode2 >= 0x80 && h.opcode2 <= 0x8F) || h.opcode == 0xFF)
            return false;
        if (h.opcode == 0x8B && modrm && h.modrm_mod == 3 && h.rex_w && holding.count(rm)) holding.insert(reg);
        else if (h.opcode == 0x89 && modrm && h.modrm_mod == 3 && h.rex_w && holding.count(reg)) holding.insert(rm);
        else if ((h.opcode & 0xF8) == 0xB8) holding.erase((h.opcode & 7) | (h.rex_b ? 8 : 0));
        else if (modrm && (h.opcode == 0x8B || h.opcode == 0x8D || h.opcode == 0x33 || h.opcode == 0x31)) holding.erase(reg);
        else if (modrm && h.modrm_mod == 3 && h.opcode != 0x89 && h.opcode != 0x85 && h.opcode != 0x39 && h.opcode != 0x3B) holding.erase(rm);
        at += len;
    }
    return false;
}

// The functions the backend hooks or calls besides Setup and the vtable,
// each left 0 when the build does not have it.
void FindOptionalFunctions(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& code, Discovery& d) {
    const Layout& l = d.layout;
    d.translation = VoteLabelledCallee(mem, map, "Translation");
    if (d.translation && !TestsResultFirst(mem, d.translation)) {
        d.translationWhy = "Translation at RVA " + Hex(d.translation - map.base) + " does not test its third argument for null first, so it does not take its result there";
        d.translation = 0;
    } else if (d.translation && !l.traceSize) {
        d.translationWhy = "the type tables give no trace_t with a float fraction, of at most " + Hex(static_cast<std::uintptr_t>(kTraceBuffer)) + " bytes";
        d.translation = 0;
    }
    // idClientGame has no RTTI; the traces reach its clip through a global
    // pointer, loaded next to the clip offset at most labelled call sites
    // (Wolfenstein Steam RVA 0x1D7A360, 30 of 39; GDK 0x1CECD98, 30 of 40).
    if (d.translation && l.clientClip >= 0)
        d.clientGlobal = VoteLabelledGlobal(mem, map, "Translation", d.translation, static_cast<std::uint32_t>(l.clientClip));
    // Void has no labelled Translation; its line check reads the physics
    // world off idGameLocal itself.
    if (const Field* world = d.types.FindField("idGameLocal", "m_physicsWorld")) {
        if (const std::uintptr_t castRay = FunctionNaming(mem, map, code, kCastRayText))
            d.worldLine = CallerStoringFourthArgument(mem, map, code, castRay, static_cast<std::uint32_t>(world->offset),
                                                      static_cast<std::uint32_t>(world->offset + world->size));
    }
    d.spriteRender = FunctionNaming(mem, map, code, kSpriteText);
    // The constructor stores the same field (-1); only the rebuild compares it.
    if (l.viewMatrixFrame >= 0)
        d.viewMatrixUpdate = FunctionComparing(mem, map, code, static_cast<std::uint32_t>(l.viewMatrixFrame),
                                               static_cast<std::uint32_t>(l.viewMatrix));
    // The model MVP builder is the one function asking whether the view
    // inhibits the per-model FOV, and it reads the render copy's fov_y to
    // scale (Wolfenstein Steam RVA 0x40D770, Game Pass 0xA0CF97's function).
    if (l.inhibitModelFovScale >= 0)
        d.modelMvp = FunctionComparingByte(mem, map, code, static_cast<std::uint32_t>(l.render + l.inhibitModelFovScale),
                                           static_cast<std::uint32_t>(l.render + l.fovY));
    if (d.viewMatrixUpdate)
        d.markers = FindMarkerProjection(mem, map, code, d.viewMatrixUpdate, static_cast<std::uint32_t>(l.viewMatrix),
                                         static_cast<std::uint32_t>(l.viewGameview + l.vieworg),
                                         static_cast<std::uint32_t>(l.viewGameview + l.viewaxis));
}

}  // namespace

// gameState_t's ACTIVE and its last, read off the code that reads and sets
// idGameLocal.gamestate: ACTIVE is the state it is compared with most (a level
// being played is what the game asks about; TNO compares it with 3 six times
// in the Steam build and five in the Game Pass one, and with nothing else),
// and the last is the largest it is set to (TNO sets 2, 3 and 5). TNO's own
// enum table agrees: GAMESTATE_ACTIVE 3, GAMESTATE_SHUTDOWN 5, the last.
// Dishonored 2 (Steam, stamp 0x67A50CDE, gamestate +0x341058) compares with 3
// twice and sets 1, 2, 3 and 4: its SHUTDOWN is 4 (dishonored-2-headtracking
// src/voidengine/game_singletons.h).
bool ReadGameStates(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, Layout& l, std::string& why) {
    std::map<std::int32_t, int> compared;
    std::set<std::int32_t> stored;
    for (std::uintptr_t at : cameraunlock::memory::FindBytes(mem, map.code, Le32(static_cast<std::uint32_t>(l.gamestate)))) {
        // The disp32 follows an opcode, a ModRM, perhaps a SIB and a REX.
        for (std::uintptr_t from = at - 4; from <= at - 2; ++from) {
            std::uint8_t b[16];
            if (!mem.Read(from, b, sizeof b)) continue;
            hde64s h{};
            const unsigned len = hde64_disasm(b, &h);
            if (!len || (h.flags & F_ERROR) || !(h.flags & F_DISP32) || h.modrm_mod != 2 || h.rex_w || h.p_66) continue;
            const bool cmp8 = h.opcode == 0x83 && h.modrm_reg == 7, cmp32 = h.opcode == 0x81 && h.modrm_reg == 7;
            const bool mov32 = h.opcode == 0xC7 && h.modrm_reg == 0;
            if (!cmp8 && !cmp32 && !mov32) continue;
            if (from + len - (cmp8 ? 1 : 4) - 4 != at) continue;
            const std::int32_t imm = cmp8 ? static_cast<std::int8_t>(h.imm.imm8) : static_cast<std::int32_t>(h.imm.imm32);
            if (mov32) stored.insert(imm);
            else ++compared[imm];
            break;
        }
    }
    int most = 0, tied = 0;
    for (const auto& [state, n] : compared) {
        if (n > most) most = n, tied = 0, l.gameStateActive = state;
        else if (n == most) ++tied;
    }
    if (!most || tied || !stored.count(l.gameStateActive)) {
        why = "idGameLocal.gamestate (+" + Hex(static_cast<std::uintptr_t>(l.gamestate)) + ") is compared with " + std::to_string(compared.size()) +
              " states and set to " + std::to_string(stored.size()) + ", with no one state compared most and also set, so a level being played is not known";
        return false;
    }
    l.gameStateLast = *stored.rbegin();
    return true;
}

std::uintptr_t FunctionNaming(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& code, const std::string& text) {
    const std::vector<std::uintptr_t> found = cameraunlock::memory::FindCString(mem, map.readonly, text);
    return OnlyFunctionLoading(mem, map, code, {found.begin(), found.end()}, [](std::uintptr_t) { return true; });
}

std::uintptr_t FunctionNaming(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& code, const std::string& text,
                              std::uint32_t mark) {
    // The text may be the start of a longer string.
    std::unordered_set<std::uintptr_t> strings;
    for (std::uintptr_t at : cameraunlock::memory::FindBytes(mem, map.readonly, std::string(1, '\0') + text)) strings.insert(at + 1);
    return OnlyFunctionLoading(mem, map, code, strings, [&](std::uintptr_t root) { return BodyHas(mem, code, root, mark); });
}

std::uintptr_t FunctionComparing(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& code, std::uint32_t compared,
                                 std::uint32_t mark) {
    std::unordered_set<std::uintptr_t> roots;
    for (std::uintptr_t at : cameraunlock::memory::FindBytes(mem, map.code, Le32(compared))) {
        const std::uintptr_t root = code.RootOf(at);
        if (root && !roots.count(root) && BodyHas(mem, code, root, mark) && Compares(mem, code, root, compared)) roots.insert(root);
    }
    return OnlyOne(roots);
}

std::uintptr_t FunctionComparingByte(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& code,
                                     std::uint32_t compared, std::uint32_t mark) {
    std::unordered_set<std::uintptr_t> roots;
    for (std::uintptr_t at : cameraunlock::memory::FindBytes(mem, map.code, Le32(compared))) {
        const std::uintptr_t root = code.RootOf(at);
        if (root && !roots.count(root) && BodyHas(mem, code, root, mark) && ComparesByte(mem, code, root, compared)) roots.insert(root);
    }
    return OnlyOne(roots);
}

std::uintptr_t CallerStoringFourthArgument(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& code, std::uintptr_t castRay,
                                           std::uint32_t lo, std::uint32_t hi) {
    const auto calls = CallsTo(mem, map, {castRay});
    if (!calls.count(castRay)) return 0;
    std::unordered_set<std::uintptr_t> found;
    for (std::uintptr_t root : RootsOf(code, calls.at(castRay)))
        if (BodyHasIn(mem, code, root, lo, hi) && FirstR9IsArgumentStore(mem, code, root)) found.insert(root);
    return OnlyOne(found);
}

ElementReticle FindElementReticle(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& code, const std::string& cls) {
    ElementReticle found;
    const std::uintptr_t vtable = VtableOf(mem, map, cls);
    if (!vtable) return found;
    int matches = 0;
    for (int slot = 0; slot < kElementSlots; ++slot) {
        const std::uintptr_t fn = mem.Ptr(vtable + slot * 8);
        if (!map.InCode(fn)) break;
        std::uintptr_t placeAt = 0;
        std::int32_t clears = -1, sets = -1;
        // A call, then mov byte [reg + disp32], 0 or 1.
        AnyInstruction(mem, code, fn, [&](const Insn& i) {
            if (i.h.opcode != kCallRel32 || i.len != 5 || i.len >= i.left) return false;
            hde64s m{};
            const unsigned mlen = hde64_disasm(i.bytes + i.len, &m);
            if (!mlen || (m.flags & F_ERROR) || m.opcode != 0xC6 || m.modrm_reg != 0 || m.modrm_mod != 2 || m.modrm_rm == 4 ||
                (m.imm.imm8 != 0 && m.imm.imm8 != 1))
                return false;
            const auto disp = static_cast<std::int32_t>(m.disp.disp32);
            if (m.imm.imm8 == 0) {
                clears = disp;
                placeAt = Rel32Target(i.address + i.len, i.h.imm.imm32);
            } else {
                sets = disp;
            }
            return false;
        });
        if (clears >= 0 && clears == sets && map.InCode(placeAt)) {
            ++matches;
            found = {fn, placeAt, clears};
        }
    }
    return matches == 1 ? found : ElementReticle{};
}

MarkerProjection FindMarkerProjection(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& code, std::uintptr_t rebuild,
                                      std::uint32_t viewMatrix, std::uint32_t viewOrigin, std::uint32_t viewAxis) {
    MarkerProjection none;
    const auto rebuildCalls = CallsTo(mem, map, {rebuild});
    if (!rebuildCalls.count(rebuild)) return none;
    std::uintptr_t getter = 0;
    std::unordered_set<std::uintptr_t> projections;
    for (std::uintptr_t root : RootsOf(code, rebuildCalls.at(rebuild))) {
        if (HasSseAt(mem, code, root, 0, 0x10, viewMatrix)) {
            if (getter) return none;
            getter = root;
        } else if (HasSseAt(mem, code, root, 0xF3, 0x59, viewMatrix)) {
            projections.insert(root);
        }
    }
    if (!getter || projections.empty()) return none;

    std::unordered_set<std::uintptr_t> wanted = projections;
    wanted.insert(getter);
    const auto calls = CallsTo(mem, map, wanted);
    std::uintptr_t worldToScreen = 0;
    for (std::uintptr_t p : projections) {
        if (!calls.count(p)) continue;
        const auto roots = RootsOf(code, calls.at(p));
        if (roots.size() != 1) continue;
        if (worldToScreen) return none;
        worldToScreen = *roots.begin();
    }
    if (!worldToScreen || !calls.count(getter)) return none;
    const std::uintptr_t screenToWorld = OnlyOne(RootsOf(code, calls.at(getter)));
    if (!screenToWorld) return none;

    const auto wrapperCalls = CallsTo(mem, map, {worldToScreen, screenToWorld});
    if (!wrapperCalls.count(worldToScreen) || !wrapperCalls.count(screenToWorld)) return none;
    const auto markerRoots = RootsOf(code, wrapperCalls.at(worldToScreen));
    bool unprojects = false;
    for (std::uintptr_t root : RootsOf(code, wrapperCalls.at(screenToWorld))) unprojects = unprojects || markerRoots.count(root);
    if (!unprojects) return none;

    std::map<std::uintptr_t, std::unordered_set<std::uintptr_t>> callees;
    for (std::uintptr_t root : markerRoots) callees[root] = Callees(mem, map, code, root);
    std::uintptr_t originAxis = 0;
    for (const auto& [root, targets] : callees)
        for (std::uintptr_t callee : targets) {
            if (callee == originAxis || !CopiesOriginAxis(mem, callee, viewOrigin, viewAxis)) continue;
            if (originAxis) return none;
            originAxis = callee;
        }
    if (!originAxis) return none;

    // The marker functions, and what they call that reads the view itself (the
    // test of whether a marker is in front of the eye) so long as nothing but
    // marker code calls it: a marker function or another of their callees.
    const auto redirected = CallsTo(mem, map, {screenToWorld, originAxis});
    std::unordered_set<std::uintptr_t> markerCode = markerRoots;
    for (const auto& [root, targets] : callees) markerCode.insert(targets.begin(), targets.end());
    std::unordered_set<std::uintptr_t> helpers;
    for (std::uintptr_t reader : RootsOf(code, redirected.at(originAxis)))
        if (!markerRoots.count(reader) && markerCode.count(reader)) helpers.insert(reader);
    std::unordered_set<std::uintptr_t> readers = markerRoots;
    if (!helpers.empty()) {
        const auto helperCalls = CallsTo(mem, map, helpers);
        for (std::uintptr_t helper : helpers) {
            bool onlyMarkers = true;
            for (std::uintptr_t caller : RootsOf(code, helperCalls.at(helper))) onlyMarkers = onlyMarkers && markerCode.count(caller);
            if (onlyMarkers) readers.insert(helper);
        }
    }
    MarkerProjection found{worldToScreen, screenToWorld, originAxis, {}};
    for (const auto& [target, sites] : redirected)
        for (std::uintptr_t at : sites)
            if (readers.count(code.RootOf(at))) found.markerReturns.push_back(at + 5);
    std::sort(found.markerReturns.begin(), found.markerReturns.end());
    return found;
}

std::uintptr_t VoteLabelledCallee(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const std::string& label) {
    std::map<std::uintptr_t, int> votes;
    for (const LeaRef& ref : RipLeaRefs(mem, map.code, LabelStrings(mem, map, label)))
        if (const std::uintptr_t callee = NextCall(mem, map, ref.at)) ++votes[callee];
    return MostVoted(votes);
}

std::uintptr_t VoteLabelledGlobal(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const std::string& label, std::uintptr_t callee,
                                  std::uint32_t mark) {
    const std::string needle = Le32(mark);
    std::map<std::uintptr_t, int> votes;
    for (const LeaRef& ref : RipLeaRefs(mem, map.code, LabelStrings(mem, map, label))) {
        if (NextCall(mem, map, ref.at) != callee) continue;
        std::string bytes(kGlobalBefore + kCallWindow, '\0');
        const std::uintptr_t from = ref.at - kGlobalBefore;
        if (!mem.Read(from, bytes.data(), bytes.size()) || bytes.find(needle) == std::string::npos) continue;
        // mov r64, [rip + disp32]: REX.W (48 or 4C), 8B, a rip-relative modrm.
        std::unordered_set<std::uintptr_t> seen;
        for (std::size_t i = 0; i + 7 <= bytes.size(); ++i) {
            const auto b = [&](std::size_t k) { return static_cast<std::uint8_t>(bytes[i + k]); };
            if ((b(0) != 0x48 && b(0) != 0x4C) || b(1) != 0x8B || (b(2) & 0xC7) != 0x05) continue;
            std::uint32_t disp = 0;
            std::memcpy(&disp, bytes.data() + i + 3, 4);
            const std::uintptr_t target = Rel32Target(from + i + 7, disp);
            if (InWritable(map, target) && seen.insert(target).second) ++votes[target];
        }
    }
    return MostVoted(votes);
}

DiscoveryResult Discover(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& code) {
    DiscoveryResult result;
    std::string tablesWhy;
    std::optional<TypeInfo> types = TypeInfo::Find(mem, map, tablesWhy);
    if (!types) {
        result.why = "the engine's type tables were not found (" + tablesWhy + "): not an id Tech 5 build";
        return result;
    }
    Discovery d{std::move(*types)};
    std::string why;
    d.layout = ReadLayout(d.types, why);
    if (!why.empty()) {
        result.why = why;
        return result;
    }

    if (!ReadGameStates(mem, map, d.layout, why)) {
        result.why = why;
        return result;
    }
    d.setup = FunctionNaming(mem, map, code, kSetupText, static_cast<std::uint32_t>(d.layout.render));
    if (!d.setup) {
        result.why = std::string("no single function names \"") + kSetupText + "\" and carries idRenderView.r (" +
                     Hex(static_cast<std::uintptr_t>(d.layout.render)) + ")";
        return result;
    }
    d.gameVtable = VtableOf(mem, map, "idGameLocal");
    if (!d.gameVtable) {
        result.why = "idGameLocal has no RTTI vtable";
        return result;
    }
    FindOptionalFunctions(mem, map, code, d);
    result.found = std::move(d);
    return result;
}

std::vector<std::string> Describe(const Discovery& d, const cameraunlock::memory::ModuleMap& map) {
    const auto rva = [&](std::uintptr_t a) { return a ? Hex(a - map.base) : std::string("not found"); };
    const auto at = [](std::int32_t o) { return o >= 0 ? "+" + Hex(static_cast<std::uintptr_t>(o)) : std::string("none"); };
    const Layout& l = d.layout;
    std::vector<std::string> out;
    out.push_back("type tables: " + std::to_string(d.types.Count()) + " classes, renderView_t's record at RVA " + rva(d.types.Seed()));
    out.push_back("idRenderView::Setup at RVA " + rva(d.setup) + "; game copy +" + Hex(l.game) + ", render copy +" + Hex(l.render) + ", vieworg +" +
                  Hex(l.vieworg) + ", viewaxis +" + Hex(l.viewaxis) + ", " + (l.fovRadians ? "fov_y_RADIANS +" : "fov_y +") +
                  Hex(l.fovY) + ", fov_x " + at(l.fovX) + (l.explicitProjection >= 0 ? ", explicit projection +" + Hex(l.explicitProjection) : ""));
    out.push_back("idGameLocal vtable at RVA " + rva(d.gameVtable) + "; gamestate +" + Hex(l.gamestate) + " (ACTIVE " +
                  std::to_string(l.gameStateActive) + ", last " + std::to_string(l.gameStateLast) + "), gameIsPaused " + at(l.paused) +
                  ", playerEntities " + at(l.players));
    out.push_back(l.listData >= 0 ? "idList: storage +" + Hex(static_cast<std::uintptr_t>(l.listData)) + ", count +" +
                                        Hex(static_cast<std::uintptr_t>(l.listNum))
                                  : "idList: not read, so no playerEntities or sprite display list: " + l.listWhy);
    out.push_back("sprite state: " + (l.stateTx >= 0 ? "tx float " + std::to_string(l.stateTx) + ", ty float " + std::to_string(l.stateTy)
                                                      : std::string("swfRenderState_t.matrix or swfMatrix_t.tx and ty are not in the tables")) +
                  "; trace_t " + (l.traceSize ? Hex(static_cast<std::uintptr_t>(l.traceSize)) + " bytes, fraction +" + Hex(static_cast<std::uintptr_t>(l.traceFraction))
                                              : std::string("not in the tables")));
    out.push_back("lean trace: Translation at RVA " + rva(d.translation) + (d.translationWhy.empty() ? "" : " (" + d.translationWhy + ")") +
                  ", Void line check at RVA " + rva(d.worldLine) + ", idClientGame pointer at RVA " + rva(d.clientGlobal) +
                  (l.clientClip >= 0 ? ", clip +" + Hex(l.clientClip) : ", no idClientGame.clip") +
                  (l.entityNumber >= 0 ? ", idEntity.entityNumber +" + Hex(l.entityNumber) : ""));
    out.push_back("HUD: sprite draw at RVA " + rva(d.spriteRender) + "; idView matrix rebuild at RVA " + rva(d.viewMatrixUpdate) +
                  (l.viewGameview >= 0 ? ", gameview +" + Hex(l.viewGameview) + ", view matrix +" + Hex(l.viewMatrix) +
                                             ", lastMatrixUpdateFrame +" + Hex(l.viewMatrixFrame)
                                       : ", no idView") +
                  (l.displayEntryAlpha >= 0 ? "; sprite display list +" + Hex(static_cast<std::uintptr_t>(l.spriteDisplayList)) + ", entry " +
                                                  Hex(static_cast<std::uintptr_t>(l.displayEntrySize)) + " bytes, alpha +" +
                                                  Hex(static_cast<std::uintptr_t>(l.displayEntryAlpha))
                                            : "; no sprite display list"));
    out.push_back(l.inhibitModelFovScale < 0 ? "weapon: " + l.modelFovWhy + ", so no model is taken to be drawn at a FOV of its own"
                                              : "weapon: model MVP builder at RVA " + rva(d.modelMvp) + "; renderView_t.inhibitModelFovScale +" +
                                                    Hex(static_cast<std::uintptr_t>(l.inhibitModelFovScale)) + ", idRenderModelParms.fovScale +" +
                                                    Hex(static_cast<std::uintptr_t>(l.modelFovScale)));
    const MarkerProjection& m = d.markers;
    out.push_back(m.worldToScreen ? "markers: world-to-screen at RVA " + rva(m.worldToScreen) + ", screen-to-world at RVA " +
                                        rva(m.screenToWorld) + ", view origin/axis at RVA " + rva(m.originAxis) + ", " +
                                        std::to_string(m.markerReturns.size()) + " calls to those from the marker functions"
                                  : std::string("markers: no marker projection among the callers of idView's matrix rebuild"));
    return out;
}

}  // namespace uht::idt
