// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "connection.h"
#include "eyes_discovery.h"

#include <Windows.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <functional>
#include <map>
#include <set>
#include <span>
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

constexpr std::size_t kWord = sizeof(Va);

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

// `xor eax, eax`.
bool IsNull(const Decoded& h) { return (h.opcode == 0x33 || h.opcode == 0x31) && h.modrm_mod == 3 && h.modrm_reg == 0 && h.modrm_rm == 0; }

// `xor eax, eax; ret`.
bool AnswersNull(const Image& image, Va at) {
    const std::vector<Op> ops = Read(image, at, 4);
    return ops.size() >= 2 && IsNull(ops[0].h) && ops[1].h.opcode == 0xC3;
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

namespace {

// IMatRenderContext::Flush's slot, by the code of the context that draws at once.
int FindFlush(const Image& materials, const std::vector<Va>& ofDirect) {
#ifdef _WIN64
    static_cast<void>(materials), static_cast<void>(ofDirect);
    return -1;
#else
    constexpr std::size_t kFlush = 4;  // after AddRef, Release, BeginRender and EndRender
    if (ofDirect.size() <= kFlush) return -1;
    // push ebp; mov ebp, esp; mov ecx, [shaderapi]; mov eax, [ecx]; call [eax+FlushBufferedPrimitives]; cmp byte [ebp+8], 0;
    // je past; the same three again; pop ebp; ret 4
    const auto c = materials.Read<std::array<std::uint8_t, 39>>(ofDirect[kFlush]);
    const auto is = [&](std::size_t at, std::initializer_list<std::uint8_t> bytes) { return std::equal(bytes.begin(), bytes.end(), c.begin() + at); };
    const bool same = std::equal(c.begin() + 3, c.begin() + 17, c.begin() + 23);
    return is(0, {0x55, 0x8B, 0xEC, 0x8B, 0x0D}) && is(9, {0x8B, 0x01, 0xFF, 0x90}) && is(17, {0x80, 0x7D, 0x08, 0x00, 0x74, 0x0E}) && same && is(37, {0x5D, 0xC2})
               ? static_cast<int>(kFlush) : -1;
#endif
}

}  // namespace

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
    q.flush = FindFlush(materials, ofDirect);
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

namespace {

// How large an entry of the renderer's stack of views is, where the method at `at` does no more than answer the start of the
// top one: the count of them times that size, less one of them, from the stack's own address.
std::uint32_t AnswersTop(const Image& image, Va at) {
    std::int64_t size = 0, sum = 0;
    bool less = false;
    for (const Op& op : UpToReturn(image, at, 0x30)) {
        const Decoded& h = op.h;
        const auto disp = [&]() -> std::int64_t {
            return h.modrm_mod == 1 ? static_cast<std::int8_t>(h.disp.disp8) : h.modrm_mod == 2 ? static_cast<std::int32_t>(h.disp.disp32) : 0;
        };
        if (h.opcode == 0x8B || h.opcode == 0x03 || h.opcode == 0x01 || h.opcode == 0xC3) continue;  // mov, add, ret
        if (h.opcode == 0x69 && !size) size = static_cast<std::int32_t>(h.imm.imm32);                 // imul
        else if (h.opcode == 0x05) sum += static_cast<std::int32_t>(h.imm.imm32);                    // add eax, n
        else if (h.opcode == 0x81 && h.modrm_reg == 0) sum += static_cast<std::int32_t>(h.imm.imm32);
        else if (h.opcode == 0x83 && h.modrm_reg == 0) sum += static_cast<std::int8_t>(h.imm.imm8);
        else if (h.opcode == 0x8D) sum += disp();
        else if (h.opcode == 0xFF && h.modrm_reg == 1 && h.modrm_mod == 3 && !less) less = true;  // dec
        else return 0;
    }
    return size > 0 && sum == (less ? 0 : -size) ? static_cast<std::uint32_t>(size) : 0;
}

// Whether the code at `at`, or what it calls, names `target`. `known` has what was read before.
bool Reaches(const Image& image, Va at, Va target, int depth, std::map<Va, std::optional<Walk>>& known) {
    auto w = known.find(at);
    if (w == known.end()) w = known.emplace(at, TryWalk(image, at, 0x4000)).first;
    if (!w->second) return false;
    if (w->second->immediates.contains(target)) return true;
    if (!depth) return false;
    const std::set<Va> calls = w->second->calls;
    return std::ranges::any_of(calls, [&](Va call) { return image.InCode(call) && Reaches(image, call, target, depth - 1, known); });
}

// Whether a function can start at `at`: some of what reads as a call goes into the middle of one.
bool Starts(const Image& image, Va at) {
    const auto before = [&](Va bytes) { return image.Read<std::uint8_t>(at - bytes); };
    return at % 16 == 0 && (before(1) == 0xCC || before(1) == 0xC3 || before(3) == 0xC2);
}

// The start of the one string of the image that ends in `text`.
Va EndsIn(const Image& image, std::string_view text) {
    const std::string whole(text);
    const std::vector<Va> all = image.FindAll(whole.c_str(), whole.size() + 1);
    if (all.size() != 1) return 0;
    Va at = all[0];
    while (image.Read<std::uint8_t>(at - 1) >= 0x20 && image.Read<std::uint8_t>(at - 1) < 0x7F) --at;
    return at;
}

}  // namespace

WorldLists FindWorldLists(const Image& engine, const std::vector<Va>& renderer, std::size_t push, int pushArguments, std::string& why) {
    WorldLists found;
    std::vector<Va> tops;
    if (push >= renderer.size()) {
        why = "Push3DView is not in the renderer's vtable";
        return {};
    }
    for (const Va method : renderer)
        if (const std::uint32_t size = method == renderer[push] ? 0 : AnswersTop(engine, method)) tops.push_back(method), found.viewSize = size;
    if (tops.size() != 1) {
        why = std::to_string(tops.size()) + " methods of the renderer answer the top of its stack of views, not one";
        return {};
    }
    found.current = tops[0];
    found.pushArguments = pushArguments;
    // PopView takes the frustum, after the context where Push3DView has that first.
    found.popArguments = found.pushArguments - 4;
    for (std::size_t i = push + 1; i < renderer.size() && !found.pop; ++i)
        if (const auto w = TryWalk(engine, renderer[i], 0x4000); w && MethodArguments(engine, renderer[i], 0x4000) == found.popArguments) {
            if (!w->immediates.contains(found.viewSize)) break;
            found.pop = renderer[i];
        }
    if (!found.pop) {
        why = "no method of the renderer takes a view off its stack";
        return {};
    }
    const Va said = EndsIn(engine, "Viewer area: (solid space)");
    if (!said) {
        why = "the engine has not one text about the area the viewer is in";
        return {};
    }
    std::map<Va, std::optional<Walk>> known;
    std::vector<Va> lists;
    for (const Va method : renderer)
        if (method != renderer[push] && Reaches(engine, method, said, 3, known)) lists.push_back(method);
    if (lists.size() != 1) {
        why = std::to_string(lists.size()) + " methods of the renderer list the world by the area the viewer is in, not one";
        return {};
    }
    found.build = lists[0];
    if (const int arguments = MethodArguments(engine, found.build, 0x4000); kWord == 4 ? arguments != kListArguments : arguments > kListArguments) {
        why = "the method that lists the world takes " + std::to_string(arguments) + " arguments, not " + std::to_string(kListArguments);
        return {};
    }
    return found;
}

Va FindZoomPicture(const Image& client, Va paint, Va table, std::string& why) {
    const std::vector<Va> known = client.Methods(table, 600);
    const auto slot = static_cast<std::size_t>(std::ranges::find(known, paint) - known.begin());
    if (slot == known.size()) {
        why = "no HUD panel's Paint is known";
        return 0;
    }
    // Of a class's tables, the panel's has most of its methods from vgui::Panel, as the known one's has.
    const auto isPanel = [&](const std::vector<Va>& methods) {
        std::size_t same = 0;
        for (std::size_t i = 0; i < std::min(methods.size(), known.size()); ++i) same += methods[i] == known[i];
        return slot < methods.size() && same > known.size() / 2;
    };
    std::set<Va> plain{paint};
    for (const Image::Vtable& v : client.AllVtables(".?AVPanel@vgui@@"))
        if (const std::vector<Va> methods = client.Methods(v.table, 600); isPanel(methods)) plain.insert(methods[slot]);
    for (const char* name : {".?AVCHudScope@@", ".?AVCHudZoom@@"})
        for (const Image::Vtable& v : client.AllVtables(name))
            if (const std::vector<Va> methods = client.Methods(v.table, 600); isPanel(methods) && !plain.contains(methods[slot])) return methods[slot];
    why = "the client has no CHudScope or CHudZoom with a Paint of its own";
    return 0;
}

Va FindMotionBlur(const Image& client, std::string& why) {
    const Va name = EndsIn(client, "dev/motion_blur");
    if (!name) {
        why = "the client has not one dev/motion_blur";
        return 0;
    }
    std::set<Va> found;
#ifdef _WIN64
    for (const Va at : client.FunctionsReferring(name))
        if (const auto w = TryWalk(client, at, 0x4000); w && w->immediates.contains(name)) found.insert(at);
#else
    // How far into the function the name is.
    constexpr Va kInto = 0x1800;
    for (const Va in : client.FindAll(&name, sizeof name)) {
        if (!client.InCode(in)) continue;
        // A walk can go on past a function's end, so the last one before the name is the one it is in.
        Va last = 0;
        for (const Va at : client.CallTargets(in - kInto, in))
            if (at <= last || !Starts(client, at)) continue;
            else if (const auto w = TryWalk(client, at, 0x4000); w && w->immediates.contains(name) && Pops(*w, 0)) last = at;
        if (last) found.insert(last);
    }
#endif
    if (found.size() == 1) return *found.begin();
    why = std::to_string(found.size()) + " functions of the client draw with dev/motion_blur, not one";
    return 0;
}

EdgeBlur FindEdgeBlur(const Image& client, std::string& why) {
    constexpr char kSwitch[] = "$blurredVignetteEnable", kAtEdges[] = "$localContrastEdgeScale", kInMiddle[] = "$localContrastScale";
    const std::vector<Va> switches = client.FindAll(kSwitch, sizeof kSwitch);
    if (switches.empty()) return {};
    std::vector<EdgeBlur> found;
#ifndef _WIN64
    constexpr std::uint32_t kLongest = 0x400;
    const std::vector<Va> edges = client.FindAll(kAtEdges, sizeof kAtEdges), middles = client.FindAll(kInMiddle, sizeof kInMiddle);
    for (const Image::Vtable& v : client.AllVtables(".?AVCEnginePostMaterialProxy@@")) {
        std::vector<std::vector<Op>> methods;
        for (const Va method : client.Methods(v.table)) methods.push_back(UpToReturn(client, method, kLongest));
        // Init asks for a variable by its name, and the first field it writes after that has the answer.
        const auto fieldOf = [&](const std::vector<Va>& names) -> std::uint8_t {
            for (const std::vector<Op>& ops : methods) {
                bool named = false;
                for (const Op& op : ops) {
                    int base = 0;
                    if (op.h.opcode == 0x68 && std::ranges::find(names, Va{op.h.imm.imm32}) != names.end()) named = true;
                    else if (named && op.h.opcode == 0x89)
                        if (const auto field = Field(op.h, base)) return *field > 0 && *field <= 0x7F ? static_cast<std::uint8_t>(*field) : 0;
                }
            }
            return 0;
        };
        const std::uint8_t enable = fieldOf(switches), edge = fieldOf(edges), middle = fieldOf(middles);
        if (!enable || !edge || !middle) continue;
        for (const std::vector<Op>& ops : methods) {
            // mov ecx, [esi+field], and what follows up to the call.
            const auto setting = [&](std::uint8_t field) {
                const std::array<std::uint8_t, 3> loads{0x8B, 0x4E, field};
                const auto from = std::ranges::find_if(ops, [&](const Op& op) { return std::memcmp(client.Ptr(op.at), loads.data(), loads.size()) == 0; });
                return std::span(from, std::find_if(from, ops.end(), [](const Op& op) { return op.h.opcode == 0xFF; }));
            };
            // mov reg, [reg+slot], after mov reg, [ecx].
            const auto slot = [&](std::uint8_t field) {
                for (const Op& op : setting(field)) {
                    int base = 0;
                    if (op.h.opcode == 0x8B && op.h.modrm_mod == 1 && op.h.modrm_rm != 6)
                        if (const auto offset = Field(op.h, base); offset && *offset > 0) return *offset / static_cast<int>(sizeof(Va));
                }
                return 0;
            };
            // The first player's of the values for each player on a split screen: fld [player*4+values] or movss xmm0, [player*size+values].
            const auto value = [&](std::uint8_t field) -> Va {
                for (const Op& op : setting(field)) {
                    const bool fld = op.h.opcode == 0xD9 && op.h.modrm_reg == 0 && op.h.modrm_mod == 0 && op.h.modrm_rm == 4 && op.h.sib_base == 5;
                    const bool movss = op.h.opcode == 0x0F && op.h.opcode2 == 0x10 && op.h.modrm_mod == 2 && op.h.modrm_rm != 4;
                    if ((fld || movss) && client.InImage(op.h.disp.disp32, sizeof(float))) return op.h.disp.disp32;
                }
                return 0;
            };
            const EdgeBlur e{.bind = ops.empty() ? 0 : ops[0].at, .enable = enable, .set = slot(enable), .edge = edge, .setFloat = slot(edge), .atEdges = value(edge), .middle = value(middle)};
            if (e.set && e.setFloat && e.atEdges && e.middle) found.push_back(e);
        }
    }
#endif
    if (found.size() == 1) return found[0];
    why = std::to_string(found.size()) + " places of the client set how its last pass blurs the edges, not one";
    return {};
}

std::vector<Va> FindDrawnThisFrame(const Image& client, std::string& why) {
    constexpr char kGlow[] = "glow_player";
    if (client.FindAll(kGlow, sizeof kGlow).empty()) return {};
    std::vector<Va> found;
#ifndef _WIN64
    constexpr std::array<std::uint8_t, 4> kEnd{0x0F, 0x94, 0xC0, 0xC3};  // sete al; ret
    constexpr Va kLongest = 0x40;
    for (const Va end : client.FindAll(kEnd.data(), kEnd.size())) {
        if (!client.InCode(end) || !client.InCode(end - kLongest)) continue;
        Va at = end & ~Va{15};
        while (end - at < kLongest && !Starts(client, at)) at -= 16;
        const std::vector<Op> ops = UpToReturn(client, at, kLongest);
        if (ops.empty() || ops.back().next != end + kEnd.size()) continue;
        // The frame it was last drawn in, of the screen's one player, against globals->framecount.
        int kept = 0, compared = 0, calls = 0;
        for (const Op& op : ops) {
            const Decoded& h = op.h;
            int base = 0;
            if (h.opcode == 0x8B && h.modrm_mod == 2 && h.modrm_rm == 4 && h.sib_scale == 2) ++kept;
            else if (h.opcode == 0x3B && kept && Field(h, base) == 4) ++compared;
            else if (h.opcode == 0xE8 || (h.opcode == 0xFF && h.modrm_reg == 2)) ++calls;
        }
        if (kept == 1 && compared == 1 && calls == 1) found.push_back(at);
    }
#endif
    if (found.size() == 2) return found;
    why = std::to_string(found.size()) + " functions of the client answer whether something was drawn this frame, not two";
    return {};
}

namespace {

// The address an instruction reads that names it outright.
Va Names(const Op& op) {
    if (!(op.h.flags & F_MODRM) || op.h.modrm_mod != 0 || op.h.modrm_rm != 5) return 0;
#ifdef _WIN64
    return op.next + static_cast<Va>(static_cast<std::intptr_t>(static_cast<std::int32_t>(op.h.disp.disp32)));
#else
    return op.h.disp.disp32;
#endif
}

// mov eax, [address], as wide as a pointer.
Va LoadsFrom(const Op& op) {
#ifdef _WIN64
    if (!op.h.rex_w) return 0;
#else
    if (op.h.opcode == 0xA1) return op.h.imm.imm32;
#endif
    return op.h.opcode == 0x8B && Register(op.h) == 0 ? Names(op) : 0;
}

// Where a function answers a field in what a global points at: `mov eax, [holder]; add eax, distance; ret`.
bool AnswersInside(const Image& engine, Va at, Va& holder, Va& distance) {
    const std::vector<Op> ops = UpToReturn(engine, at, 0x10);
    if (ops.size() != 3 || !(holder = LoadsFrom(ops[0])) || !engine.InWritable(holder, kWord)) return false;
    if (ops[1].h.opcode != 0x83 || ops[1].h.modrm_mod != 3 || ops[1].h.modrm_reg != 0 || Base(ops[1].h) != 0) return false;
    distance = ops[1].h.imm.imm8;
    return true;
}

// `[xor eax, eax]; cmp dword [ecx], 1; sete al; ret`.
bool AsksForLoopback(const Image& engine, Va at) {
    std::vector<Op> ops = UpToReturn(engine, at, 0x10);
    if (ops.size() == 4 && IsNull(ops[0].h)) ops.erase(ops.begin());
    if (ops.size() != 3) return false;
    int base = 0;
    const auto field = Field(ops[0].h, base);
    return ops[0].h.opcode == 0x83 && ops[0].h.modrm_reg == 7 && ops[0].h.imm.imm8 == 1 && field && *field == 0 && base == kThis &&
           ops[1].h.opcode == 0x0F && ops[1].h.opcode2 == 0x94;
}

// The client's state is no larger between its channel and how far it has signed on.
constexpr Va kMostBetween = 0x200;
constexpr std::size_t kChannelMethods = 16;

}  // namespace

ConnectionFields FindConnection(const Image& engine, const std::vector<Va>& methods, Va isInGame, std::string& why) {
    ConnectionFields f;
    Va state = 0;  // the function that answers the client's state, where there is one
    for (const Op& op : UpToReturn(engine, isInGame, 0x20)) {
        if (op.h.opcode == 0xE8) state = Target(op);
        if (op.h.opcode != 0x83 || op.h.modrm_reg != 7 || op.h.imm.imm8 != 6) continue;
        int base = 0;
        if (const Va named = Names(op)) f.signon = named, state = 0;
        else if (const auto field = Field(op.h, base); field && *field > 0) f.signon = static_cast<Va>(*field);
        break;
    }
    Va inside = 0;
    if (!f.signon || (state ? !AnswersInside(engine, state, f.holder, inside) : !engine.InWritable(f.signon, 4))) {
        why = "how far the engine's client has signed on is not where IsInGame was expected to read it";
        return {};
    }
    std::set<Va> channels;
    for (const Va at : methods) {
        const std::vector<Op> ops = UpToReturn(engine, at, 0x10);
        Va field = 0;
        if (!state && ops.size() == 2) {
            field = LoadsFrom(ops[0]);
        } else if (state && ops.size() == 3 && ops[0].h.opcode == 0xE8 && Target(ops[0]) == state && ops[1].h.opcode == 0x8B && Register(ops[1].h) == 0) {
            int base = 1;
            if (const auto distance = Field(ops[1].h, base); distance && base == 0 && *distance > 0) field = static_cast<Va>(*distance);
        }
        if (field && field < f.signon && f.signon - field <= kMostBetween) channels.insert(field);
    }
    if (channels.size() != 1) {
        why = std::to_string(channels.size()) + " methods of the engine's client answer a pointer beside how far it has signed on, not one";
        return {};
    }
    f.channel = *channels.begin() + inside, f.signon += inside;
    std::vector<Va> tables;
    for (const Image::Vtable& v : engine.AllVtables(".?AVCNetChan@@"))
        if (!v.offset) tables.push_back(v.table);
    std::set<std::uint32_t> addresses;
    if (tables.size() == 1) {
        for (const Va at : engine.Methods(tables[0], kChannelMethods)) {
            // add ecx, address; jmp to what looks at it
            const std::vector<Op> ops = Read(engine, at, 0x10);
            if (ops.size() < 2 || ops[0].h.opcode != 0x81 || ops[0].h.modrm_mod != 3 || ops[0].h.modrm_reg != 0 || Base(ops[0].h) != kThis) continue;
            if (ops[1].h.opcode == 0xE9 && engine.InCode(Target(ops[1])) && AsksForLoopback(engine, Target(ops[1]))) addresses.insert(ops[0].h.imm.imm32);
        }
    }
    if (addresses.size() != 1) {
        why = "the engine has " + std::to_string(tables.size()) + " kinds of channel to a server, with " + std::to_string(addresses.size()) + " addresses to ask for its own";
        return {};
    }
    f.address = *addresses.begin(), f.channelVtable = tables[0];
    return f;
}

}  // namespace uht::source
