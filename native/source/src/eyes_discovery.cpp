// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "eyes_discovery.h"

#include <Windows.h>

#include <algorithm>
#include <cstring>
#include <map>
#include <set>
#include <string_view>

#ifdef _WIN64
#include <hde/hde64.h>
#else
#include <hde/hde32.h>
#endif

namespace uht::source {
namespace {

#ifdef _WIN64
using Decoded = hde64s;
unsigned Decode(const void* at, Decoded* h) { return hde64_disasm(at, h); }
int Base(const Decoded& h) { return h.modrm_rm | h.rex_b << 3; }
int Register(const Decoded& h) { return h.modrm_reg | h.rex_r << 3; }
constexpr int kThis = 1;  // rcx
#else
using Decoded = hde32s;
unsigned Decode(const void* at, Decoded* h) { return hde32_disasm(at, h); }
int Base(const Decoded& h) { return h.modrm_rm; }
int Register(const Decoded& h) { return h.modrm_reg; }
constexpr int kThis = 1;  // ecx
#endif

struct Op {
    Decoded h{};
    Va at = 0, next = 0;
};

// [reg + displacement], with the register in `base`.
std::optional<std::int32_t> Field(const Decoded& h, int& base) {
    if (!(h.flags & F_MODRM) || h.modrm_rm == 4) return std::nullopt;
    base = Base(h);
    if (h.modrm_mod == 1) return static_cast<std::int8_t>(h.disp.disp8);
    if (h.modrm_mod == 2) return static_cast<std::int32_t>(h.disp.disp32);
    if (h.modrm_mod == 0 && h.modrm_rm != 5) return 0;
    return std::nullopt;
}

// The instructions from `at` on, as they lie, for at most `bytes` or up to the first that does not decode.
std::vector<Op> Read(const Image& image, Va at, std::uint32_t bytes) {
    std::vector<Op> ops;
    for (Va p = at; p < at + bytes && image.InCode(p) && image.InImage(p, 16);) {
        Op op;
        op.at = p;
        const unsigned length = Decode(image.Ptr(p), &op.h);
        if (op.h.flags & F_ERROR) break;
        op.next = p + length;
        p = op.next;
        ops.push_back(op);
    }
    return ops;
}

bool IsReturn(const Decoded& h) { return h.opcode == 0xC3 || h.opcode == 0xC2; }

// Where a jump or call by a 32-bit distance goes.
Va Target(const Op& op) { return op.next + static_cast<Va>(static_cast<std::intptr_t>(static_cast<std::int32_t>(op.h.imm.imm32))); }

// A float read from [reg + d]: fld dword, or movss into a register.
std::optional<std::int32_t> FloatRead(const Decoded& h, int& base) {
    const bool x87 = h.opcode == 0xD9 && h.modrm_reg == 0 && h.modrm_mod != 3;
    const bool sse = h.opcode == 0x0F && h.opcode2 == 0x10 && h.p_rep == PREFIX_REPX && h.modrm_mod != 3;
    return x87 || sse ? Field(h, base) : std::nullopt;
}

// The address a call or jump through memory, FF /2 or /4 [address], reads its target from.
Va Through(const Op& op, int reg) {
    if (op.h.opcode != 0xFF || op.h.modrm_reg != reg || op.h.modrm_mod != 0 || op.h.modrm_rm != 5) return 0;
#ifdef _WIN64
    return op.next + static_cast<Va>(static_cast<std::intptr_t>(static_cast<std::int32_t>(op.h.disp.disp32)));
#else
    return op.h.disp.disp32;
#endif
}

// How far before the flag's test the function reads the aspect ratio.
constexpr std::uint32_t kAspectBefore = 0x380;

// The field between the far plane and 0x20 bytes on that is read as a float before `flagAt`. Code is not read
// backwards, so the bytes of such a read are looked for.
std::optional<std::uint32_t> AspectBefore(const Image& engine, Va flagAt, std::uint32_t zFar) {
    std::set<std::uint32_t> found;
    for (Va p = flagAt - kAspectBefore; p < flagAt; ++p) {
        if (!engine.InCode(p)) continue;
        const auto* const b = static_cast<const std::uint8_t*>(engine.Ptr(p));
        if (b[0] != 0xD9 && b[0] != 0xF3) continue;
        Decoded h{};
        Decode(b, &h);
        int base = 0;
        if (h.flags & F_ERROR) continue;
        if (const auto field = FloatRead(h, base); field && *field > static_cast<std::int32_t>(zFar) && *field <= static_cast<std::int32_t>(zFar) + 0x20)
            found.insert(static_cast<std::uint32_t>(*field));
    }
    return found.size() == 1 ? std::optional(*found.begin()) : std::nullopt;
}

std::optional<EyeFields> EyeFieldsAt(const Image& engine, Va at) {
    const std::vector<Op> ops = Read(engine, at, 0x90);
    if (ops.size() < 12) return std::nullopt;
    const Decoded& test = ops[0].h;
    int view = 0;
    const auto flag = Field(test, view);
    if (!flag || *flag < 0x40) return std::nullopt;
    std::uint8_t mask = 0;
    if (test.opcode == 0x80 && test.modrm_reg == 7 && test.imm.imm8 == 0) mask = 0xFF;
    else if (test.opcode == 0xF6 && test.modrm_reg == 0) mask = test.imm.imm8;
    if (!mask || !(ops[1].h.opcode == 0x74 || (ops[1].h.opcode == 0x0F && ops[1].h.opcode2 == 0x84))) return std::nullopt;
    std::set<std::int32_t> reads;
    for (std::size_t i = 2; i < ops.size() && ops[i].h.opcode != 0xE8; ++i) {
        int base = 0;
        if (const auto field = FloatRead(ops[i].h, base); field && base == view) reads.insert(*field);
    }
    // The four edges beside the flag, two planes and the field of view.
    if (reads.size() != 7) return std::nullopt;
    for (const std::int32_t top : {*flag + 4, *flag - 16}) {
        if (!reads.count(top) || !reads.count(top + 4) || !reads.count(top + 8) || !reads.count(top + 12)) continue;
        std::vector<std::int32_t> rest;
        for (const std::int32_t r : reads)
            if (r < top || r > top + 12) rest.push_back(r);
        if (rest.size() != 3 || rest[2] != rest[1] + 4) return std::nullopt;
        EyeFields f;
        const auto edge = static_cast<std::uint32_t>(top);
        f.top = edge, f.bottom = edge + 4, f.left = edge + 8, f.right = edge + 12;
        f.flag = static_cast<std::uint32_t>(*flag);
        f.flagMask = mask == 0xFF ? std::uint8_t{1} : mask;
        f.fov = static_cast<std::uint32_t>(rest[0]), f.zNear = static_cast<std::uint32_t>(rest[1]);
        const auto aspect = AspectBefore(engine, at, f.zNear + 4);
        if (!aspect) return std::nullopt;
        f.aspect = *aspect;
        return f;
    }
    return std::nullopt;
}

// The import table's slot for the one function whose name holds `part`, or 0.
Va ImportSlot(const Image& image, std::string_view part) {
    const Va base = image.Base();
    const auto* const dos = static_cast<const IMAGE_DOS_HEADER*>(image.Ptr(base));
    const auto* const nt = static_cast<const IMAGE_NT_HEADERS*>(image.Ptr(base + static_cast<Va>(dos->e_lfanew)));
    const IMAGE_DATA_DIRECTORY& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress) return 0;
    std::set<Va> found;
    for (Va d = base + dir.VirtualAddress;; d += sizeof(IMAGE_IMPORT_DESCRIPTOR)) {
        const auto import = image.Read<IMAGE_IMPORT_DESCRIPTOR>(d);
        if (!import.Name) break;
        if (!import.OriginalFirstThunk) continue;
        for (Va i = 0;; i += sizeof(Va)) {
            const Va name = image.Read<Va>(base + import.OriginalFirstThunk + i);
            if (!name) break;
            if (name >> (sizeof(Va) * 8 - 1)) continue;  // by its number
            const auto* const text = static_cast<const char*>(image.Ptr(base + name + 2));
            if (std::string_view(text).find(part) != std::string_view::npos) found.insert(base + import.FirstThunk + i);
        }
    }
    return found.size() == 1 ? *found.begin() : 0;
}

std::vector<Op> UpToReturn(const Image& image, Va at, std::uint32_t bytes) {
    std::vector<Op> ops = Read(image, at, bytes);
    const auto end = std::ranges::find_if(ops, [](const Op& op) { return IsReturn(op.h); });
    if (end == ops.end()) return {};
    ops.erase(end + 1, ops.end());
    return ops;
}

// `lea eax, [ecx + X]; ret`: X.
std::optional<std::int32_t> AnswersOwnField(const Image& image, Va at) {
    const std::vector<Op> ops = Read(image, at, 9);
    int base = 0;
    if (ops.size() < 2 || ops[0].h.opcode != 0x8D || Register(ops[0].h) != 0 || ops[1].h.opcode != 0xC3) return std::nullopt;
    const auto field = Field(ops[0].h, base);
    return base == kThis ? field : std::nullopt;
}

// `xor eax, eax; ret`.
bool AnswersNull(const Image& image, Va at) {
    const std::vector<Op> ops = Read(image, at, 4);
    return ops.size() >= 2 && (ops[0].h.opcode == 0x33 || ops[0].h.opcode == 0x31) && ops[0].h.modrm_mod == 3 && ops[0].h.modrm_reg == 0 &&
           ops[0].h.modrm_rm == 0 && ops[1].h.opcode == 0xC3;
}

}  // namespace

std::optional<EyeFields> FindEyeFields(const Image& engine, std::string& why) {
    std::optional<EyeFields> found;
    const auto look = [&](const std::uint8_t opcode, const std::uint8_t reg) {
        for (int rm = 0; rm < 8; ++rm) {
            if (rm == 4) continue;
            for (const int mod : {1, 2}) {
                const std::uint8_t bytes[2] = {opcode, static_cast<std::uint8_t>(mod << 6 | reg << 3 | rm)};
                for (const Va at : engine.FindAll(bytes, 2)) {
                    if (!engine.InCode(at)) continue;
                    const auto f = EyeFieldsAt(engine, at);
                    if (!f) continue;
                    if (found && (found->top != f->top || found->flag != f->flag || found->fov != f->fov || found->aspect != f->aspect)) return false;
                    found = f;
                }
            }
        }
        return true;
    };
    if (!look(0x80, 7) || !look(0xF6, 0)) {
        why = "engine.dll builds an off-centre view from two different sets of CViewSetup fields";
        return std::nullopt;
    }
    if (!found) why = "no code in engine.dll builds an off-centre view from CViewSetup in the shape looked for";
    return found;
}

ContextGetter FindGetRenderContext(const Image& materials, const std::vector<Va>& methods, std::string& why) {
    const Va get = ImportSlot(materials, "?Get@CThreadLocalBase@"), set = ImportSlot(materials, "?Set@CThreadLocalBase@");
    if (!get || !set) {
        why = "materialsystem.dll does not import tier0's CThreadLocalBase Get and Set";
        return {};
    }
    for (std::size_t i = 0; i < methods.size(); ++i) {
        int gets = 0, sets = 0, others = 0;
        bool counted = false;
        const std::vector<Op> ops = UpToReturn(materials, methods[i], 0x60);
        for (const Op& op : ops) {
            if (const Va from = Through(op, 2)) {
                ++(from == get ? gets : from == set ? sets : others);
            } else if (op.h.opcode == 0xFF && op.h.modrm_reg == 2) {
                // call [eax], or its address loaded into a register first.
                int base = 0;
                const auto offset = op.h.modrm_mod == 3 ? std::optional(0) : Field(op.h, base);
                if (counted || !offset || *offset != 0) ++others;
                counted = true;
            } else if (op.h.opcode == 0xE8 || op.h.opcode == 0xE9 || op.h.opcode == 0xEB) {
                ++others;
            }
        }
        if (gets == 1 && sets == 1 && !others && ops.back().h.opcode == 0xC3) return {static_cast<int>(i), counted};
    }
    why = "none of CMaterialSystem's " + std::to_string(methods.size()) + " methods only answers this thread's render context";
    return {};
}

CallQueue FindCallQueue(const Image& materials, std::string& why) {
    const auto only = [&](const char* type) {
        const std::vector<Va> tables = materials.Vtables(type);
        return tables.size() == 1 ? tables[0] : Va{0};
    };
    const Va queued = only(".?AVCMatQueuedRenderContext@@"), direct = only(".?AVCMatRenderContext@@");
    if (!queued || !direct) {
        why = "materialsystem.dll has no single CMatQueuedRenderContext and CMatRenderContext";
        return {};
    }
    CallQueue q;
    q.contexts = {queued, direct};
    const std::vector<Va> ofQueued = materials.Methods(queued), ofDirect = materials.Methods(direct);
    for (const Image::Vtable& v : materials.AllVtables(".?AVCCallQueueExternal@CMatQueuedRenderContext@@"))
        if (v.offset == 0) q.queueVtable = v.table;
    // The queued context has a queue of its own as well, which another method answers. The one that is for others is where
    // its constructor puts that class.
    std::set<std::int32_t> external;
#ifndef _WIN64
    if (q.queueVtable)
        for (const Va at : materials.FindAll(&q.queueVtable, sizeof q.queueVtable))
            for (const Va from : {at - 6, at - 3}) {
                if (!materials.InCode(from)) continue;
                Decoded h{};
                const unsigned length = Decode(materials.Ptr(from), &h);
                int base = 0;
                if (h.flags & F_ERROR || h.opcode != 0xC7 || from + length != at + 4) continue;
                if (const auto field = Field(h, base)) external.insert(*field);
            }
#endif
    std::map<std::int32_t, int> slots;
    for (std::size_t i = 0; i < std::min(ofQueued.size(), ofDirect.size()); ++i)
        if (const auto field = AnswersOwnField(materials, ofQueued[i]); field && AnswersNull(materials, ofDirect[i])) slots.emplace(*field, static_cast<int>(i));
    if (slots.empty()) {
        why = "no method of the material system's render contexts answers a call queue in the one and none in the other";
        return {};
    }
    if (slots.size() > 1) std::erase_if(slots, [&](const auto& s) { return !external.contains(s.first); });
    if (slots.size() != 1) {
        why = "more than one method of the material system's render contexts answers what could be the call queue";
        return {};
    }
    q.slot = slots.begin()->second;
    if (q.queueVtable) return q;
    // Garry's Mod answers the queue itself. Each of the context's queued calls ends in the function that puts one in.
    std::map<Va, int> calls;
    for (const Va method : ofQueued) {
        std::set<Va> once;
        for (const Op& op : Read(materials, method, 0x400)) {
            // The x64 build's end in a jump to it.
            if (op.h.opcode == 0xE8 || op.h.opcode == 0xE9) once.insert(materials.Through(Target(op)));
            if (op.h.opcode == 0xCC) break;  // the padding between functions
        }
        for (const Va target : once) ++calls[target];
    }
    std::vector<std::pair<int, Va>> most;
    for (const auto& [target, count] : calls) most.emplace_back(count, target);
    std::ranges::sort(most, std::greater<>{});
    if (most.empty() || most[0].first < static_cast<int>(ofQueued.size()) / 3 || (most.size() > 1 && most[1].first * 2 > most[0].first)) {
        why = "no one function puts the material system's calls into its queue";
        return {};
    }
    q.enqueue = most[0].second;
    return q;
}

namespace {

// Whether a method that starts with `ops` has an argument to hand on: a frame of its own in the x86 build, which it
// makes for nothing else, and its second register kept over the call in the x64 one. RenderView's other forwarder to the
// engine's vgui, VGui_PostInit, takes none.
bool KeepsArgument(const std::vector<Op>& ops) {
#ifdef _WIN64
    for (const Op& op : ops) {
        if (op.h.opcode == 0xE8) return false;
        if (op.h.modrm_mod == 3 && ((op.h.opcode == 0x8B && Base(op.h) == 2) || (op.h.opcode == 0x89 && Register(op.h) == 2))) return true;
    }
    return false;
#else
    return !ops.empty() && ops[0].h.opcode == 0x55;
#endif
}

}  // namespace

int FindVguiPaint(const Image& engine, const std::vector<Va>& methods, Va vgui, std::string& why) {
    std::set<int> found;
    for (const Va method : methods) {
        const std::vector<Op> ops = Read(engine, method, 0x30);
        if (!KeepsArgument(ops)) continue;
        Va object = 0;
        std::int32_t entry = -1;
        for (const Op& op : ops) {
            int base = 0;
            if (op.h.opcode == 0xE8 && !object) {
                // The accessor of the engine's vgui: mov eax, offset; ret, or lea rax, [rip + offset]; ret.
                const std::vector<Op> getter = Read(engine, engine.Through(Target(op)), 8);
                if (getter.size() < 2 || !IsReturn(getter[1].h)) break;
#ifdef _WIN64
                const Decoded& h = getter[0].h;
                if (h.opcode == 0x8D && h.modrm_mod == 0 && h.modrm_rm == 5)
                    object = getter[0].next + static_cast<Va>(static_cast<std::intptr_t>(static_cast<std::int32_t>(h.disp.disp32)));
#else
                if (getter[0].h.opcode == 0xB8) object = getter[0].h.imm.imm32;
#endif
                if (!object) break;
            } else if (op.h.opcode == 0xE8 || IsReturn(op.h)) {
                break;
            } else if (op.h.opcode == 0x8B && object) {
                if (const auto field = Field(op.h, base); field && *field > 0 && Register(op.h) != 5) entry = *field;
            } else if (op.h.opcode == 0xFF && op.h.modrm_reg == 4 && object) {
                if (op.h.modrm_mod != 3) entry = Field(op.h, base).value_or(-1);
                if ((!vgui || object == vgui) && entry > 0 && entry % static_cast<std::int32_t>(sizeof(Va)) == 0) found.insert(entry / static_cast<int>(sizeof(Va)));
                break;
            }
        }
    }
    if (found.size() == 1) return *found.begin();
    why = std::to_string(found.size()) + " slots of the engine's vgui are handed a call as IVRenderView::VGui_Paint hands its own, not one";
    return -1;
}

}  // namespace uht::source
