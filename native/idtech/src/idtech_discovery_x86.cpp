// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <map>
#include <optional>
#include <set>

#include "hde/hde32.h"
#include "idtech_discovery_parts.h"
#include "idtech_view_fit.h"
#include "image_scan.h"

// The scans of 32-bit code: id Tech 4 (Doom 3, Doom 3 BFG) and BRINK.
namespace uht::idtech {

using namespace discovery_parts;

namespace {

bool IsJcc(const hde32s& h) {
    return (h.opcode >= 0x70 && h.opcode <= 0x7F) || (h.opcode == 0x0F && h.opcode2 >= 0x80 && h.opcode2 <= 0x8F);
}

std::uintptr_t RelTarget(std::uintptr_t at, const hde32s& h) {
    const std::int32_t rel = (h.flags & F_IMM8) ? static_cast<std::int8_t>(h.imm.imm8) : static_cast<std::int32_t>(h.imm.imm32);
    return at + h.len + rel;
}

}  // namespace

std::vector<std::uintptr_t> AbsoluteRefs(const cameraunlock::memory::Memory& mem, const std::vector<cameraunlock::memory::Range>& code, std::uintptr_t target) {
    std::uint8_t le[4];
    const auto t32 = static_cast<std::uint32_t>(target);
    std::memcpy(le, &t32, 4);
    const std::string imm(reinterpret_cast<const char*>(le), 4);
    std::vector<std::uintptr_t> out;
    for (std::uintptr_t at : cameraunlock::memory::FindBytes(mem, code, imm)) {
        std::uint8_t pre[4] = {};
        if (!mem.Read(at - 4, pre, 4)) continue;
        // push imm32
        if (pre[3] == 0x68) out.push_back(at - 1);
        // mov r32, imm32
        else if (pre[3] >= 0xB8 && pre[3] <= 0xBF) out.push_back(at - 1);
        // mov dword [esp + d8], imm32: C7 44 24 d8
        else if (pre[0] == 0xC7 && pre[1] == 0x44 && pre[2] == 0x24) out.push_back(at - 4);
    }
    return out;
}

std::vector<std::uintptr_t> FunctionEntries(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map) {
    std::set<std::uintptr_t> entries;
    // A real entry follows the end of the function before it: alignment
    // padding or a return. A rel32 decoded out of the middle of an instruction
    // lands anywhere, and almost never there. A function placed straight after
    // a switch's jump table (BFG's idSWF::RenderSprite) has data before it, and
    // is known by its frame setup instead: push ebp; mov ebp, esp.
    const auto afterEnd = [&](std::uintptr_t at) {
        std::uint8_t b[6] = {};
        if (!mem.Read(at - 3, b, 6)) return false;
        return b[2] == 0xCC || b[2] == 0x90 || b[2] == 0xC3 || b[0] == 0xC2 || (b[3] == 0x55 && b[4] == 0x8B && b[5] == 0xEC);
    };
    for (const cameraunlock::memory::Range& r : map.code) {
        std::vector<std::uint8_t> bytes(r.end - r.begin);
        if (!mem.Read(r.begin, bytes.data(), bytes.size())) continue;
        for (std::size_t i = 0; i + 5 <= bytes.size(); ++i) {
            if (bytes[i] != 0xE8) continue;
            std::int32_t rel;
            std::memcpy(&rel, bytes.data() + i + 1, 4);
            const std::uintptr_t target = r.begin + i + 5 + static_cast<std::intptr_t>(rel);
            if (map.InCode(target) && afterEnd(target)) entries.insert(target);
        }
    }
    std::vector<cameraunlock::memory::Range> data = map.writable;
    data.insert(data.end(), map.readonly.begin(), map.readonly.end());
    for (const cameraunlock::memory::Range& r : data) {
        for (std::uintptr_t at = (r.begin + 3) & ~std::uintptr_t{3}; at + 4 <= r.end; at += 4) {
            const std::uint32_t v = mem.Or0<std::uint32_t>(at);
            if (map.InCode(v) && afterEnd(v)) entries.insert(v);
        }
    }
    return {entries.begin(), entries.end()};
}

std::uintptr_t EntryBefore(const std::vector<std::uintptr_t>& entries, std::uintptr_t at, std::size_t maxSize) {
    auto it = std::upper_bound(entries.begin(), entries.end(), at);
    if (it == entries.begin()) return 0;
    --it;
    return at - *it <= maxSize ? *it : 0;
}

std::optional<std::uint32_t> PoppedBytes(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, std::uintptr_t entry, std::uintptr_t end) {
    // The code reachable from the entry, branch by branch: a linear read would
    // run into a switch's jump table and take its bytes for a return.
    std::set<std::uintptr_t> seen;
    std::vector<std::uintptr_t> todo{entry};
    std::set<std::uint32_t> pops;
    std::size_t budget = 20000;
    while (!todo.empty() && budget) {
        std::uintptr_t at = todo.back();
        todo.pop_back();
        while (budget-- && at >= entry && at < end && map.InCode(at) && seen.insert(at).second) {
            std::uint8_t buf[16];
            if (!mem.Read(at, buf, sizeof buf)) break;
            hde32s h{};
            const unsigned len = hde32_disasm(buf, &h);
            if (!len || (h.flags & F_ERROR)) break;
            if (h.opcode == 0xC3) {
                pops.insert(0);
                break;
            }
            if (h.opcode == 0xC2) {
                pops.insert(h.imm.imm16);
                break;
            }
            if (IsJcc(h)) todo.push_back(RelTarget(at, h));
            if (h.opcode == 0xE9 || h.opcode == 0xEB) {
                at = RelTarget(at, h);
                continue;
            }
            // An indirect jump (a switch, a tail call through a pointer) ends
            // this run; the cases it reaches return the same way as the rest.
            if (h.opcode == 0xFF && h.modrm_reg == 4) break;
            at += len;
        }
    }
    if (pops.size() != 1) return std::nullopt;
    return *pops.begin();
}

namespace {

// Every vtable in the module's data that holds `fn`, each as its slots from
// the first: a vtable runs between two words that are not code addresses
// (MSVC puts the complete object locator before the first slot).
std::vector<std::vector<std::uintptr_t>> VtablesHolding(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, std::uintptr_t fn) {
    std::vector<std::vector<std::uintptr_t>> out;
    for (const cameraunlock::memory::Range& r : map.readonly) {
        for (std::uintptr_t at = (r.begin + 3) & ~std::uintptr_t{3}; at + 4 <= r.end; at += 4) {
            if (mem.Or0<std::uint32_t>(at) != fn) continue;
            std::uintptr_t first = at;
            while (first - 4 >= r.begin && map.InCode(mem.Or0<std::uint32_t>(first - 4))) first -= 4;
            std::vector<std::uintptr_t> slots;
            for (std::uintptr_t s = first; s + 4 <= r.end && map.InCode(mem.Or0<std::uint32_t>(s)); s += 4)
                slots.push_back(mem.Or0<std::uint32_t>(s));
            out.push_back(std::move(slots));
        }
    }
    return out;
}

// The functions that name a string starting with `prefix`.
std::set<std::uintptr_t> Naming(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const std::vector<std::uintptr_t>& entries,
                                const std::string& prefix) {
    std::set<std::uintptr_t> out;
    for (std::uintptr_t at : cameraunlock::memory::FindBytes(mem, map.readonly, std::string(1, '\0') + prefix))
        for (std::uintptr_t ref : AbsoluteRefs(mem, map.code, at + 1))
            if (const std::uintptr_t root = EntryBefore(entries, ref, kMaxFunction)) out.insert(root);
    return out;
}

// The instructions from `from` up to `end` or `most` of them, whichever
// comes first, or up to the first that does not decode.
std::vector<hde32s> Decode(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, std::uintptr_t from, std::uintptr_t end, std::size_t most) {
    std::vector<hde32s> code;
    for (std::uintptr_t at = from; at < end && code.size() < most && map.InCode(at);) {
        std::uint8_t buf[16];
        if (!mem.Read(at, buf, sizeof buf)) break;
        hde32s h{};
        const unsigned len = hde32_disasm(buf, &h);
        if (!len || (h.flags & F_ERROR)) break;
        code.push_back(h);
        at += len;
    }
    return code;
}

// Whether `h` may write the register `reg`: the r, r/m forms (mov, lea, the
// arithmetic, movzx, cmov), the r/m, r and r/m, imm forms with a register
// r/m, inc, dec, pop, mov r, imm, xchg, and a call, which leaves eax, ecx and
// edx to the callee.
bool Writes(const hde32s& h, int reg) {
    const std::uint8_t op = h.opcode;
    const bool modrm = (h.flags & F_MODRM) != 0;
    // The padding MSVC aligns loops with leaves the register as it was: mov
    // edi, edi and lea ebx, [ebx] (Doom3BFG.exe 0x52b93e, 0x52b91a).
    if (modrm && h.modrm_reg == reg && h.modrm_rm == reg &&
        (((op == 0x8B || op == 0x89) && h.modrm_mod == 3) || (op == 0x8D && h.modrm_mod == 0 && reg != 4 && reg != 5)))
        return false;
    if (modrm && h.modrm_reg == reg &&
        (op == 0x8B || op == 0x8D || op == 0x87 || (op < 0x40 && (op & 7) == 3 && op != 0x3B) ||
         (op == 0x0F && (h.opcode2 == 0xB6 || h.opcode2 == 0xB7 || h.opcode2 == 0xBE || h.opcode2 == 0xBF || (h.opcode2 >= 0x40 && h.opcode2 <= 0x4F)))))
        return true;
    if (modrm && h.modrm_mod == 3 && h.modrm_rm == reg &&
        (op == 0x89 || op == 0x87 || (op < 0x40 && (op & 7) == 1 && op != 0x39) || ((op == 0x81 || op == 0x83) && h.modrm_reg != 7) ||
         op == 0xC1 || op == 0xD1 || op == 0xC7 || (op == 0xF7 && (h.modrm_reg == 2 || h.modrm_reg == 3)) || (op == 0xFF && h.modrm_reg <= 1)))
        return true;
    if (op == 0xB8 + reg || op == 0x58 + reg || op == 0x40 + reg || op == 0x48 + reg || (reg != 0 && op == 0x90 + reg)) return true;
    const bool call = op == 0xE8 || (op == 0xFF && modrm && h.modrm_reg == 2);
    return call && reg <= 2;
}

// A memory operand with a base register and no index: [base + disp].
struct BaseDisp {
    int base;
    std::int32_t disp;
};
std::optional<BaseDisp> BaseOf(const hde32s& h) {
    if (!(h.flags & F_MODRM) || h.modrm_mod == 3 || (h.modrm_mod == 0 && h.modrm_rm == 5)) return std::nullopt;
    int base = h.modrm_rm;
    if (base == 4) {
        if (h.sib_index != 4 || (h.modrm_mod == 0 && h.sib_base == 5)) return std::nullopt;
        base = h.sib_base;
    }
    const std::int32_t disp =
        h.modrm_mod == 1 ? static_cast<std::int8_t>(h.disp.disp8) : h.modrm_mod == 2 ? static_cast<std::int32_t>(h.disp.disp32) : 0;
    return BaseDisp{base, disp};
}

// What UpdateLightDef's test of whether a light keeps its shape gives:
// renderLight_t's axis, origin and pointLight, and where the light def keeps
// its copy of the renderLight_t. The test compares the new light with the
// kept copy field by field, the axis first, the origin first after
// noShadows, and parallel and pointLight after that.
// The three bytes are mov r8, [a + x]; cmp r8, [b + x + k], the same two
// objects and the same k each time, the new light's byte the lower of each
// pair. A float or vector compared is a reference to the new light at +x
// beside one to the kept copy at +x + k: x87 loads and compares inline in
// Doom 3 (Steam build 251953), the two addresses handed to idMat3 and idVec3
// Compare in BFG, the axis's as the light pointer itself. The axis is the
// first field compared and the origin the first after noShadows.
// renderLight_t declares pointLight just before parallel and origin straight
// after the 3x3 axis (RenderWorld.h), which the reads are checked against.
struct ShapeTest {
    Discovery::LightFields fields;  // allowInView is not read here
    std::int32_t keptAt = 0;        // where the light def keeps its renderLight_t
};

std::optional<ShapeTest> LightShapeTest(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const std::vector<std::uintptr_t>& entries,
                                        std::uintptr_t fn, std::string& why) {
    const auto next = std::upper_bound(entries.begin(), entries.end(), fn);
    const std::uintptr_t end = next == entries.end() ? fn + kMaxFunction : *next;
    struct Operand {
        int base;
        std::int32_t disp;
    };
    const auto memory = [](const hde32s& h) -> std::optional<Operand> {
        if (!(h.flags & F_MODRM) || h.modrm_mod == 3 || h.modrm_rm == 4 || (h.modrm_mod == 0 && h.modrm_rm == 5)) return std::nullopt;
        const std::int32_t disp =
            h.modrm_mod == 1 ? static_cast<std::int8_t>(h.disp.disp8) : h.modrm_mod == 2 ? static_cast<std::int32_t>(h.disp.disp32) : 0;
        return Operand{h.modrm_rm, disp};
    };
    const std::vector<hde32s> code = Decode(mem, map, fn, end, SIZE_MAX);
    struct Compare {
        Operand loaded, compared;
        std::size_t index;
    };
    std::vector<Compare> compares;
    for (std::size_t i = 1; i < code.size(); ++i) {
        const hde32s& h = code[i];
        const hde32s& before = code[i - 1];
        const std::optional<Operand> operand = memory(h), load = memory(before);
        if ((h.opcode == 0x3A || h.opcode == 0x38) && operand && before.opcode == 0x8A && load && before.modrm_reg == h.modrm_reg)
            compares.push_back({*load, *operand, i});
    }
    const std::string where = "UpdateLightDef at " + Hex(fn - map.base);
    if (compares.size() != 3) {
        why = where + " compares " + std::to_string(compares.size()) +
              " bytes of the light with its kept copy, not noShadows, parallel and pointLight, so the torch's light is not known";
        return std::nullopt;
    }
    const Compare& first = compares[0];
    const bool loadedIsLight = first.loaded.disp < first.compared.disp;
    const int lightReg = loadedIsLight ? first.loaded.base : first.compared.base;
    const int keptReg = loadedIsLight ? first.compared.base : first.loaded.base;
    const std::int32_t keptAt = loadedIsLight ? first.compared.disp - first.loaded.disp : first.loaded.disp - first.compared.disp;
    std::int32_t bytes[3];
    for (std::size_t i = 0; i < 3; ++i) {
        const Compare& c = compares[i];
        if (c.loaded.base != first.loaded.base || c.compared.base != first.compared.base || lightReg == keptReg || keptAt <= 0 ||
            c.compared.disp - c.loaded.disp != first.compared.disp - first.loaded.disp) {
            why = where + "'s byte compares do not all read one light against its kept copy at one offset, so the torch's light is not known";
            return std::nullopt;
        }
        bytes[i] = std::min(c.loaded.disp, c.compared.disp);
    }
    const std::int32_t point = bytes[2], parallel = bytes[1];
    if (point + 1 != parallel || bytes[0] >= point || point < 0x38 || point >= 0x100) {
        why = where + " compares bytes +" + Hex(static_cast<std::uint32_t>(bytes[0])) + ", +" + Hex(static_cast<std::uint32_t>(parallel)) +
              " and +" + Hex(static_cast<std::uint32_t>(point)) +
              ", which are not noShadows, then parallel, then pointLight just before it, so the torch's light is not known";
        return std::nullopt;
    }

    // The light's fields compared, in order: each reference to the light at
    // +x with one to the kept copy at +x + keptAt within kNear instructions.
    // A write to the light's register starts the list again, so what the
    // register held before the test (BFG's edi is the render world until
    // then) is not taken for the light.
    constexpr std::size_t kNear = 3;
    const auto lightRef = [&](const hde32s& h) -> std::optional<std::int32_t> {
        if (const std::optional<Operand> m = memory(h); m && m->base == lightReg) return m->disp;
        if (h.opcode == 0x8B && h.modrm_mod == 3 && h.modrm_rm == lightReg) return 0;
        if (h.opcode == 0x89 && h.modrm_mod == 3 && h.modrm_reg == lightReg) return 0;
        return std::nullopt;
    };
    const auto keptRef = [&](const hde32s& h) -> std::optional<std::int32_t> {
        if (const std::optional<Operand> m = memory(h); m && m->base == keptReg) return m->disp;
        return std::nullopt;
    };
    struct Field {
        std::int32_t at;
        std::size_t index;
    };
    std::vector<Field> fields;
    for (std::size_t i = 0; i < compares[1].index; ++i) {
        if (Writes(code[i], lightReg)) {
            fields.clear();
            continue;
        }
        const std::optional<std::int32_t> x = lightRef(code[i]);
        if (!x) continue;
        for (std::size_t j = i >= kNear ? i - kNear : 0; j <= i + kNear && j < code.size(); ++j) {
            if (keptRef(code[j]) == *x + keptAt) {
                fields.push_back({*x, i});
                break;
            }
        }
    }
    const auto firstBetween = [&](std::size_t from, std::size_t to) -> std::optional<std::int32_t> {
        for (const Field& f : fields)
            if (f.index >= from && f.index < to) return f.at;
        return std::nullopt;
    };
    const std::optional<std::int32_t> axis = firstBetween(0, compares[0].index);
    const std::optional<std::int32_t> origin = firstBetween(compares[0].index + 1, compares[1].index);
    constexpr std::int32_t kMat3 = 9 * 4, kVec3 = 3 * 4;
    if (!axis || !origin || *origin != *axis + kMat3 || *origin + kVec3 > bytes[0]) {
        why = where + "'s shape test compares " + (axis ? "a field at +" + Hex(static_cast<std::uint32_t>(*axis)) : std::string("no field")) +
              " first and " + (origin ? "one at +" + Hex(static_cast<std::uint32_t>(*origin)) : std::string("none")) +
              " after noShadows, not the axis and the origin straight after it, so the torch's light is not known";
        return std::nullopt;
    }
    ShapeTest out;
    out.fields.axis = *axis;
    out.fields.origin = *origin;
    out.fields.pointLight = point;
    out.keptAt = keptAt;
    return out;
}

// What the renderer reads where it drops a light from a view: just after the
// "NULL lightShader" error, the light def's suppressLightInViewID and then
// its allowLightInViewID are each loaded, tested for zero and compared with
// the viewID of the view being drawn, read through the renderer's current
// view definition:
// mov r, [def + x]; test r, r; ...; cmp r, [view + v]; then the same at
// x + 4 against the same v (Doom3.exe 0x4c9918 and 0x4c993d, both
// cmp eax, [ecx]; Doom3BFG.exe 0x50615b and 0x50616d).
struct LightDrops {
    std::set<std::int32_t> allow;   // x + 4, from where the light def keeps its renderLight_t
    std::set<std::int32_t> viewId;  // v
    std::size_t refs = 0;
};

LightDrops ReadLightDrops(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map) {
    constexpr const char* kErrors[] = {"R_AddLightSurfaces: NULL lightShader", "R_AddSingleLight: NULL lightShader"};
    // The second test ends 21 instructions past the error's push in
    // Doom3.exe and 17 in Doom3BFG.exe.
    constexpr std::size_t kReach = 40;
    LightDrops out;
    for (const char* error : kErrors) {
        // Doom3.exe keeps a float constant, not a NUL, just before its error,
        // so the text is matched from its first byte, where the push points.
        for (std::uintptr_t text : cameraunlock::memory::FindBytes(mem, map.readonly, std::string(error) + '\0')) {
            for (std::uintptr_t ref : AbsoluteRefs(mem, map.code, text)) {
                ++out.refs;
                const std::vector<hde32s> code = Decode(mem, map, ref, ref + kMaxFunction, kReach);
                // Each mov r, [base + x] that is tested for zero and then
                // compared with [view + v] before r is loaded again.
                struct Test {
                    int base;
                    std::int32_t x, v;
                };
                std::vector<Test> tests;
                for (std::size_t i = 0; i < code.size(); ++i) {
                    const hde32s& h = code[i];
                    if (h.opcode != 0x8B || h.modrm_mod == 0 || h.modrm_mod == 3 || h.modrm_rm == 4) continue;
                    const int r = h.modrm_reg;
                    const std::int32_t x = h.modrm_mod == 1 ? static_cast<std::int8_t>(h.disp.disp8) : static_cast<std::int32_t>(h.disp.disp32);
                    bool tested = false;
                    std::optional<BaseDisp> compared;
                    for (std::size_t j = i + 1; j < code.size() && j <= i + 6 && !compared; ++j) {
                        const hde32s& n = code[j];
                        if (n.opcode == 0x85 && n.modrm_mod == 3 && n.modrm_reg == r && n.modrm_rm == r) tested = true;
                        else if (tested && (n.opcode == 0x3B || n.opcode == 0x39) && n.modrm_reg == r) compared = BaseOf(n);
                        else if ((n.opcode == 0x8B || n.opcode == 0x8A) && n.modrm_reg == r) break;
                    }
                    if (tested && compared) tests.push_back({h.modrm_rm, x, compared->disp});
                }
                if (tests.size() >= 2 && tests[0].base == tests[1].base && tests[1].x == tests[0].x + 4 && tests[0].v == tests[1].v) {
                    out.allow.insert(tests[1].x);
                    out.viewId.insert(tests[0].v);
                }
            }
        }
    }
    return out;
}

// renderLight_t's allowLightInViewID, from the light drops. renderLight_t
// declares suppressLightInViewID and allowLightInViewID straight after the
// origin, which is checked.
std::optional<std::int32_t> AllowLightInViewID(const LightDrops& drops, const ShapeTest& shape, std::string& why) {
    if (drops.allow.size() != 1) {
        why = std::to_string(drops.refs) + " places name the renderer's \"NULL lightShader\" error and " + std::to_string(drops.allow.size()) +
              " allowLightInViewID offsets follow them, not one, so which view a light is for is not known";
        return std::nullopt;
    }
    const std::int32_t allow = *drops.allow.begin() - shape.keptAt;
    if (allow - 4 != shape.fields.origin + 12) {
        why = "the light's view ids read after the renderer's \"NULL lightShader\" error are at +" + Hex(static_cast<std::uint32_t>(allow - 4)) +
              " and +" + Hex(static_cast<std::uint32_t>(allow)) + ", not straight after its origin at +" +
              Hex(static_cast<std::uint32_t>(shape.fields.origin)) + ", so which view a light is for is not known";
        return std::nullopt;
    }
    return allow;
}

// renderView_t's viewID, from the light drops: the view they compare with is
// the renderer's current view definition, which holds its renderView_t
// first, so the word compared is the viewID's place in the renderView_t.
void FindViewId(const LightDrops& drops, Discovery& d) {
    if (drops.viewId.size() != 1) {
        d.viewIdWhy = std::to_string(drops.refs) + " places name the renderer's \"NULL lightShader\" error and " +
                      std::to_string(drops.viewId.size()) + " viewID offsets are compared after them, not one";
        return;
    }
    const std::int32_t at = *drops.viewId.begin();
    if (at < 0 || static_cast<std::size_t>(at) + 4 > kFitBytes) {
        d.viewIdWhy = "the viewID compared after the renderer's \"NULL lightShader\" error is at +" + Hex(static_cast<std::uint32_t>(at)) +
                      ", outside a renderView_t";
        return;
    }
    d.viewIdAt = at;
}

// The one slot of `slots` holding a function in `fns`.
std::optional<std::size_t> SlotOf(const std::vector<std::uintptr_t>& slots, const std::set<std::uintptr_t>& fns) {
    std::optional<std::size_t> found;
    for (std::size_t i = 0; i < slots.size(); ++i) {
        if (!fns.count(slots[i])) continue;
        if (found) return std::nullopt;
        found = i;
    }
    return found;
}

std::optional<std::uint32_t> PopsOf(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const std::vector<std::uintptr_t>& entries,
                                    std::uintptr_t fn) {
    const auto next = std::upper_bound(entries.begin(), entries.end(), fn);
    return PoppedBytes(mem, map, fn, next == entries.end() ? fn + kMaxFunction : *next);
}

std::uintptr_t VtableOf(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const std::string& name, std::string& why);

// What OpensAsTrace knows on one path through a function.
struct TraceOpening {
    static constexpr int kNone = -1;
    // Which stack argument each register holds, as the pointer it was passed.
    std::array<int, 8> arg{kNone, kNone, kNone, kNone, kNone, kNone, kNone, kNone};
    std::int32_t pushed = 0;
    std::optional<std::int32_t> frame;  // `pushed` when mov ebp, esp made ebp the frame
    // The x87 top: 1.0, or the float at end + `endAt`.
    enum class Top { Other, One, End } top = Top::Other;
    std::int32_t endAt = 0;
    // Which word of `end` each register was loaded from, by its offset.
    std::array<std::int32_t, 8> endWord{kNone, kNone, kNone, kNone, kNone, kNone, kNone, kNone};
    bool fraction = false;
    unsigned point = 0;
};

// Whether a path from `at` opens as id Tech 4's Trace does, setting the
// trace's fraction to 1 and its point to the end: before any call, 1.0 is stored into the float
// its first argument points at, and the three floats its third argument
// points at into the three after that, which is what places modelTrace_t's
// fraction at +0 and its point at +4. Doom3BFG.exe and brink.exe do it with
// the x87, Doom3.exe with mov dword [trace], 0x3f800000 and three integer
// moves (0x4b3cba). Both ways of each branch are read.
bool OpensAsTrace(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, std::uintptr_t at, TraceOpening s, int& budget) {
    constexpr int kNone = TraceOpening::kNone, kEsp = 4, kEbp = 5;
    using Top = TraceOpening::Top;
    // A memory operand: its base register, kNone for none, and displacement.
    const auto operand = [](const hde32s& h, int& base, std::int32_t& disp) {
        disp = h.flags & F_DISP8 ? static_cast<std::int8_t>(h.disp.disp8) : h.flags & F_DISP32 ? static_cast<std::int32_t>(h.disp.disp32) : 0;
        base = h.modrm_rm == 4 ? (h.sib_index == 4 ? h.sib_base : kNone) : h.modrm_rm;
        if (h.modrm_mod == 0 && base == kEbp) base = kNone;
    };
    // The stack argument a load of [base + disp] reads.
    const auto stackArg = [&s](int base, std::int32_t disp) -> int {
        std::int32_t below;
        if (base == kEsp) below = s.pushed;
        else if (base == kEbp && s.frame) below = *s.frame;
        else return kNone;
        disp -= below + 4;
        return disp >= 0 && disp % 4 == 0 ? disp / 4 : kNone;
    };
    while (budget-- > 0 && map.InCode(at)) {
        if (s.fraction && s.point == 7) return true;
        std::uint8_t buf[16];
        if (!mem.Read(at, buf, sizeof buf)) return false;
        hde32s h{};
        const unsigned len = hde32_disasm(buf, &h);
        if (!len || (h.flags & F_ERROR)) return false;
        const std::uint8_t op = h.opcode;
        if (op == 0xE8 || op == 0xC3 || op == 0xC2 || (op == 0xFF && (h.modrm_reg == 2 || h.modrm_reg == 4))) return false;
        if (op == 0xE9 || op == 0xEB) {
            at = RelTarget(at, h);
            continue;
        }
        if (IsJcc(h) && OpensAsTrace(mem, map, RelTarget(at, h), s, budget)) return true;
        int base;
        std::int32_t disp;
        if ((op >= 0x50 && op <= 0x57) || op == 0x68 || op == 0x6A) {
            s.pushed += 4;
        } else if (op >= 0x58 && op <= 0x5F) {
            s.pushed -= 4;
            s.arg[op - 0x58] = kNone;
            s.endWord[op - 0x58] = kNone;
        } else if ((op == 0x81 || op == 0x83) && h.modrm_mod == 3 && h.modrm_rm == kEsp && (h.modrm_reg == 5 || h.modrm_reg == 0)) {
            const std::int32_t imm = op == 0x83 ? static_cast<std::int8_t>(h.imm.imm8) : static_cast<std::int32_t>(h.imm.imm32);
            s.pushed += h.modrm_reg == 5 ? imm : -imm;
        } else if ((op == 0x8B || op == 0x89) && h.modrm_mod == 3) {
            const int to = op == 0x8B ? h.modrm_reg : h.modrm_rm, from = op == 0x8B ? h.modrm_rm : h.modrm_reg;
            s.arg[to] = s.arg[from];
            s.endWord[to] = s.endWord[from];
            if (to == kEbp) s.frame = from == kEsp ? std::optional<std::int32_t>(s.pushed) : std::nullopt;
        } else if (op == 0x8B) {
            operand(h, base, disp);
            s.endWord[h.modrm_reg] = base != kNone && s.arg[base] == 2 ? disp : kNone;
            s.arg[h.modrm_reg] = stackArg(base, disp);
            if (h.modrm_reg == kEbp) s.frame.reset();
        } else if (op == 0x89 && h.modrm_mod != 3) {
            operand(h, base, disp);  // mov dword [base + disp], r32
            const std::int32_t word = s.endWord[h.modrm_reg];
            if (base != kNone && s.arg[base] == 0 && (word == 0 || word == 4 || word == 8) && disp == 4 + word) s.point |= 1u << (word / 4);
        } else if (op == 0xC7 && h.modrm_mod != 3 && h.modrm_reg == 0) {
            operand(h, base, disp);  // mov dword [base + disp], imm32
            constexpr std::uint32_t kOne = 0x3F800000;
            if (base != kNone && s.arg[base] == 0 && disp == 0 && h.imm.imm32 == kOne) s.fraction = true;
        } else if (op == 0xD9 && h.modrm_mod == 3 && h.modrm_reg == 5 && h.modrm_rm == 0) {
            s.top = Top::One;  // fld1
        } else if (op == 0xD9 && h.modrm_mod != 3 && h.modrm_reg == 0) {
            operand(h, base, disp);  // fld dword
            s.top = base != kNone && s.arg[base] == 2 ? Top::End : Top::Other;
            s.endAt = disp;
        } else if (op == 0xD9 && h.modrm_mod != 3 && h.modrm_reg == 3) {
            operand(h, base, disp);  // fstp dword
            if (base != kNone && s.arg[base] == 0) {
                if (s.top == Top::One && disp == 0) s.fraction = true;
                if (s.top == Top::End && (s.endAt == 0 || s.endAt == 4 || s.endAt == 8) && disp == 4 + s.endAt) s.point |= 1u << (s.endAt / 4);
            }
            s.top = Top::Other;
        } else if (op >= 0xD8 && op <= 0xDF) {
            s.top = Top::Other;
        } else if (op == 0xFF && h.modrm_reg == 6) {
            s.pushed += 4;  // push r/m32
        } else if (op == 0x84 || op == 0x85 || (op >= 0x38 && op <= 0x3D) || ((op == 0x80 || op == 0x81 || op == 0x83) && h.modrm_reg == 7) ||
                   ((op == 0xF6 || op == 0xF7) && h.modrm_reg == 0) || (op == 0x89 || op == 0x88 || op == 0xC7 || op == 0xC6)) {
            // test, cmp and stores to memory write no register.
        } else {
            // Anything else may write a register: what any it names held is
            // forgotten, which can only make a match fail.
            const auto forget = [&s](int r) {
                s.arg[r] = kNone;
                s.endWord[r] = kNone;
                if (r == kEbp) s.frame.reset();
            };
            if (op >= 0x40 && op <= 0x4F) forget(op & 7);    // inc, dec
            if (op >= 0xB8 && op <= 0xBF) forget(op & 7);    // mov r, imm
            if (op >= 0x91 && op <= 0x97) forget(0), forget(op & 7);  // xchg eax, r
            if (op == 0x99) forget(2);                       // cdq
            if (op == 0xF7 || op == 0xF6 || op == 0x0F) forget(0), forget(2);
            if (h.flags & F_MODRM) {
                forget(h.modrm_reg);
                if (h.modrm_mod == 3) forget(h.modrm_rm);
            }
            // The stack realigned (and esp, -16): where the arguments are is lost.
            if ((op == 0x81 || op == 0x83) && h.modrm_mod == 3 && h.modrm_rm == kEsp) return false;
        }
        at += len;
    }
    return s.fraction && s.point == 7;
}

// modelTrace_t's normal and how far into the trace Trace writes, read off
// Trace's code: where it hands trace.point on to be set (lea r, [trace + 4])
// it goes on to store the normal, the hit's normal turned by the entity's
// axis, as the first vec3
// past the point it writes through the trace with the x87's results
// (Doom3.exe 0x4b43b8, Doom3BFG.exe 0x4f4b24, brink.exe 0x4434b5: fstp to
// +0x10 and +0x14, the last of the three a fstp or a mov). Every such place
// has to give the same normal. False with `d.traceWhy` set when none does.
bool ReadTraceRecord(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const std::vector<std::uintptr_t>& entries, std::uintptr_t trace, Discovery& d) {
    const auto next = std::upper_bound(entries.begin(), entries.end(), trace);
    const std::vector<hde32s> code = Decode(mem, map, trace, next == entries.end() ? trace + kMaxFunction : *next, SIZE_MAX);
    constexpr std::size_t kReach = 80;
    constexpr std::int32_t kPointEnd = 4 + 12;
    std::set<std::int32_t> normals;
    std::int32_t end = kPointEnd;
    for (std::size_t i = 0; i < code.size(); ++i) {
        const std::optional<BaseDisp> lea = code[i].opcode == 0x8D ? BaseOf(code[i]) : std::nullopt;
        if (!lea || lea->disp != 4) continue;
        const int record = lea->base;
        // Each offset stored through the trace, and whether the x87 stored it.
        std::map<std::int32_t, bool> stores;
        for (std::size_t j = i + 1; j < code.size() && j <= i + kReach && !Writes(code[j], record); ++j) {
            const hde32s& h = code[j];
            const std::optional<BaseDisp> to = BaseOf(h);
            if (!to || to->base != record) continue;
            const bool x87 = h.opcode == 0xD9 && (h.modrm_reg == 2 || h.modrm_reg == 3);
            if (x87 || h.opcode == 0x89 || (h.opcode == 0xC7 && h.modrm_reg == 0)) {
                stores[to->disp] = stores[to->disp] || x87;
                end = std::max(end, to->disp + 4);
            }
        }
        for (const auto& [at, x87] : stores) {
            if (at < kPointEnd || !stores.count(at + 4) || !stores.count(at + 8)) continue;
            if (int(x87) + int(stores.at(at + 4)) + int(stores.at(at + 8)) < 2) continue;
            normals.insert(at);
            break;
        }
    }
    if (normals.size() != 1) {
        d.traceWhy = "Trace at " + Hex(trace - map.base) + " stores " + std::to_string(normals.size()) +
                     " different normals after handing on trace.point, not one, so where a trace's normal is kept is not known";
        return false;
    }
    if (end > static_cast<std::int32_t>(kTraceRecordBytes)) {
        d.traceWhy = "Trace at " + Hex(trace - map.base) + " writes " + Hex(static_cast<std::uint32_t>(end)) + " bytes into the trace, more than the " +
                     Hex(kTraceRecordBytes) + " handed to it";
        return false;
    }
    d.traceNormal = *normals.begin();
    d.traceBytes = end;
    return true;
}

void FindWorldFunctions(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const std::vector<std::uintptr_t>& entries, const LightDrops& drops,
                        Discovery& d) {
    // The render world's vtable: the one holding the render function, or,
    // where not one does (BRINK's is not virtual: brink.exe 0x2d520 marks
    // "world->PerformRenderScene" and calls it directly at 0x2d653),
    // idRenderWorldLocal's by its RTTI, through which only a render function
    // handed that class is traced.
    const auto tables = VtablesHolding(mem, map, d.render);
    std::vector<std::uintptr_t> slots;
    if (tables.size() == 1) {
        slots = tables.front();
    } else {
        std::string why;
        d.worldVtable = VtableOf(mem, map, "idRenderWorldLocal", why);
        if (!d.worldVtable) {
            d.updateLightDefWhy = d.traceWhy = std::to_string(tables.size()) + " vtables hold the render function, not one, and " + why +
                                              ", so the render world's other functions are not known";
            return;
        }
        for (std::uintptr_t s = d.worldVtable; map.InCode(mem.Or0<std::uint32_t>(s)); s += 4) slots.push_back(mem.Or0<std::uint32_t>(s));
    }

    constexpr char kLight[] = "idRenderWorld::UpdateLightDef: ";
    if (const std::optional<std::size_t> slot = SlotOf(slots, Naming(mem, map, entries, kLight)); !slot) {
        d.updateLightDefWhy = std::string("no one slot of the render world's vtable names \"") + kLight + "\"";
    } else if (const std::optional<std::uint32_t> pops = PopsOf(mem, map, entries, slots[*slot]); pops != 8u) {
        d.updateLightDefWhy = "UpdateLightDef at " + Hex(slots[*slot] - map.base) + " does not pop the 8 bytes of (handle, light)";
    } else if (const std::optional<ShapeTest> shape = LightShapeTest(mem, map, entries, slots[*slot], d.updateLightDefWhy)) {
        if (const std::optional<std::int32_t> allow = AllowLightInViewID(drops, *shape, d.updateLightDefWhy)) {
            d.updateLightDef = slots[*slot];
            d.light = shape->fields;
            d.light.allowInView = *allow;
        }
    }

    constexpr char kGui[] = "idRenderWorld::GuiTrace: ";
    const std::set<std::uintptr_t> guiTraces = Naming(mem, map, entries, kGui);
    std::uintptr_t trace = 0;
    if (!guiTraces.empty()) {
        const std::optional<std::size_t> gui = SlotOf(slots, guiTraces);
        if (!gui || *gui + 2 >= slots.size()) {
            d.traceWhy = std::string("no one slot of the render world's vtable names \"") + kGui + "\" with two after it";
            return;
        }
        trace = slots[*gui + 2];
    } else {
        // A build with no GuiTrace message (BRINK): the one slot that opens as Trace does.
        std::set<std::uintptr_t> opening;
        for (std::uintptr_t fn : slots) {
            int budget = 400;
            if (OpensAsTrace(mem, map, fn, {}, budget)) opening.insert(fn);
        }
        if (opening.size() != 1) {
            d.traceWhy = std::string("nothing names \"") + kGui + "\", and " + std::to_string(opening.size()) +
                         " slots of the render world's vtable open as Trace does, not one";
            return;
        }
        trace = *opening.begin();
    }
    const std::optional<std::uint32_t> pops = PopsOf(mem, map, entries, trace);
    if (pops != 20u && pops != 24u) {
        d.traceWhy = "Trace at " + Hex(trace - map.base) + " does not pop the 20 or 24 bytes of its arguments";
        return;
    }
    if (int budget = 400; !OpensAsTrace(mem, map, trace, {}, budget)) {
        d.traceWhy = "Trace at " + Hex(trace - map.base) + " does not open with trace.fraction = 1 and trace.point = end";
        return;
    }
    if (!ReadTraceRecord(mem, map, entries, trace, d)) return;
    d.trace = trace;
    d.traceStackBytes = *pops;
}

// The instructions of `fn` up to the next entry, each with its address.
std::vector<std::pair<std::uintptr_t, hde32s>> Body(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const std::vector<std::uintptr_t>& entries,
                                                     std::uintptr_t fn) {
    const auto next = std::upper_bound(entries.begin(), entries.end(), fn);
    const std::uintptr_t end = next == entries.end() ? fn + kMaxFunction : *next;
    std::vector<std::pair<std::uintptr_t, hde32s>> out;
    for (std::uintptr_t at = fn; at < end && map.InCode(at);) {
        std::uint8_t buf[16];
        if (!mem.Read(at, buf, sizeof buf)) break;
        hde32s h{};
        const unsigned len = hde32_disasm(buf, &h);
        if (!len || (h.flags & F_ERROR)) break;
        out.emplace_back(at, h);
        at += len;
    }
    return out;
}

// Whether `code` opens with push ebp; mov ebp, esp, so its arguments are at
// [ebp + 8] on.
bool OpensFrame(const std::vector<std::pair<std::uintptr_t, hde32s>>& code) {
    return code.size() >= 2 && code[0].second.opcode == 0x55 && code[1].second.opcode == 0x8B && code[1].second.modrm_mod == 3 &&
           code[1].second.modrm_reg == 5 && code[1].second.modrm_rm == 4;
}

// The registers loaded from the frame argument at [ebp + `arg`], each from
// its load until it is written: the value of `fn` for each instruction.
template <class Fn>
void WithArgument(const std::vector<std::pair<std::uintptr_t, hde32s>>& code, std::int32_t arg, Fn&& fn) {
    std::set<int> holding;
    for (std::size_t i = 0; i < code.size(); ++i) {
        const hde32s& h = code[i].second;
        fn(i, holding);
        for (auto r = holding.begin(); r != holding.end();) r = Writes(h, *r) ? holding.erase(r) : std::next(r);
        if (const std::optional<BaseDisp> m = h.opcode == 0x8B ? BaseOf(h) : std::nullopt; m && m->base == 5 && m->disp == arg)
            holding.insert(h.modrm_reg);
    }
}

// swfRenderState_t's matrix tx, ty following it, read off RenderSprite: it
// hands its state's matrix to the matrix multiply, which adds the state
// matrix's translation to the products it sums and reads nothing else of it
// with a bare fadd: the two fadd dword
// [a + x] it makes, at x and x + 4 (Doom3BFG.exe 0x52ba44 pushes the state for
// its call of 0x51d4e0, whose fadds read +0x10 and +0x14). Both functions keep
// an ebp frame, RenderSprite's state its third argument. False with
// `d.renderSpriteWhy` set when not one place reads so.
bool SpriteStateTx(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const std::vector<std::uintptr_t>& entries, std::uintptr_t fn, Discovery& d) {
    constexpr std::int32_t kState = 8 + 2 * 4;
    constexpr std::size_t kPushReach = 8;
    const auto code = Body(mem, map, entries, fn);
    if (!OpensFrame(code)) {
        d.renderSpriteWhy = "RenderSprite at " + Hex(fn - map.base) + " keeps no ebp frame, so where its state is read is not known";
        return false;
    }
    // Each call the state is pushed for, and which argument it is there.
    std::set<std::pair<std::uintptr_t, int>> calls;
    WithArgument(code, kState, [&](std::size_t i, const std::set<int>& state) {
        const std::uint8_t op = code[i].second.opcode;
        if (op < 0x50 || op > 0x57 || !state.count(op - 0x50)) return;
        int after = 0;
        for (std::size_t j = i + 1; j < code.size() && j <= i + kPushReach; ++j) {
            const hde32s& h = code[j].second;
            if (h.opcode == 0xE8) {
                const std::uintptr_t target = RelTarget(code[j].first, h);
                if (map.InCode(target)) calls.insert({target, after});
                break;
            }
            if ((h.opcode >= 0x50 && h.opcode <= 0x57) || h.opcode == 0x68 || h.opcode == 0x6A || (h.opcode == 0xFF && h.modrm_reg == 6)) ++after;
            else if (h.opcode == 0xC3 || h.opcode == 0xC2 || h.opcode == 0xFF || IsJcc(h) || h.opcode == 0xE9 || h.opcode == 0xEB) break;
        }
    });
    std::set<std::int32_t> found;
    for (const auto& [callee, arg] : calls) {
        const auto body = Body(mem, map, entries, callee);
        if (!OpensFrame(body)) continue;
        std::set<std::int32_t> added;
        WithArgument(body, 8 + 4 * arg, [&](std::size_t i, const std::set<int>& state) {
            const hde32s& h = body[i].second;
            const std::optional<BaseDisp> m = h.opcode == 0xD8 && h.modrm_reg == 0 ? BaseOf(h) : std::nullopt;
            if (m && state.count(m->base)) added.insert(m->disp);
        });
        if (added.size() == 2 && *added.rbegin() == *added.begin() + 4) found.insert(*added.begin());
    }
    if (found.size() != 1) {
        d.renderSpriteWhy = "RenderSprite at " + Hex(fn - map.base) + " hands its state to " + std::to_string(found.size()) +
                            " functions adding two floats of it side by side, not one, so where the state places a sprite is not known";
        return false;
    }
    // tx and ty are floats of the matrix the state begins with.
    constexpr std::int32_t kMostState = 0x100;
    if (*found.begin() < 0 || *found.begin() + 8 > kMostState) {
        d.renderSpriteWhy = "RenderSprite at " + Hex(fn - map.base) + " has its state's tx read at " + Hex(static_cast<std::uint32_t>(*found.begin())) +
                            ", outside a render state";
        return false;
    }
    d.spriteTx = *found.begin();
    return true;
}

void FindRenderSprite(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const std::vector<std::uintptr_t>& entries, Discovery& d) {
    const std::set<std::uintptr_t> fns = Naming(mem, map, entries, kSprite);
    if (fns.size() != 1) {
        d.renderSpriteWhy = std::to_string(fns.size()) + " functions name \"" + kSprite + "\", not one";
        return;
    }
    const std::uintptr_t fn = *fns.begin();
    if (PopsOf(mem, map, entries, fn) != 20u) {
        d.renderSpriteWhy = "RenderSprite at " + Hex(fn - map.base) + " does not pop the 20 bytes of its arguments";
        return;
    }
    if (!SpriteStateTx(mem, map, entries, fn, d)) return;
    d.renderSprite = fn;
}

// The vtable of the x86 MSVC class `name` by its RTTI: the type descriptor
// (its name, ".?AV<name>@@", 8 bytes in), the complete object locator of the
// whole object (signature 0, offset 0) that points at it, and the vtable that
// begins after the word pointing at that. 0 with `why` set when there is not
// exactly one of each.
std::uintptr_t VtableOf(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const std::string& name, std::string& why) {
    std::vector<cameraunlock::memory::Range> data = map.writable;
    data.insert(data.end(), map.readonly.begin(), map.readonly.end());
    const std::string mangled = ".?AV" + name + "@@" + std::string(1, '\0');
    const std::vector<std::uintptr_t> names = cameraunlock::memory::FindBytes(mem, data, mangled);
    if (names.size() != 1) {
        why = std::to_string(names.size()) + " RTTI type names " + name + ", not one";
        return 0;
    }
    const std::uintptr_t descriptor = names.front() - 8;
    std::vector<std::uintptr_t> locators;
    for (const cameraunlock::memory::Range& r : map.readonly)
        for (std::uintptr_t at = (r.begin + 3) & ~std::uintptr_t{3}; at + 20 <= r.end; at += 4)
            if (mem.Or0<std::uint32_t>(at + 12) == descriptor && mem.Or0<std::uint32_t>(at) == 0 && mem.Or0<std::uint32_t>(at + 4) == 0)
                locators.push_back(at);
    if (locators.size() != 1) {
        why = std::to_string(locators.size()) + " complete object locators of " + name + " at offset 0, not one";
        return 0;
    }
    std::vector<std::uintptr_t> tables;
    for (const cameraunlock::memory::Range& r : map.readonly)
        for (std::uintptr_t at = (r.begin + 3) & ~std::uintptr_t{3}; at + 8 <= r.end; at += 4)
            if (mem.Or0<std::uint32_t>(at) == locators.front() && map.InCode(mem.Or0<std::uint32_t>(at + 4))) tables.push_back(at + 4);
    if (tables.size() != 1) {
        why = std::to_string(tables.size()) + " vtables follow " + name + "'s object locator, not one";
        return 0;
    }
    return tables.front();
}

void FindGuiRedraw(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const std::vector<std::uintptr_t>& entries, Discovery& d) {
    std::string why;
    const std::uintptr_t gui = VtableOf(mem, map, "idUserInterfaceLocal", why);
    const std::uintptr_t window = gui ? VtableOf(mem, map, "idWindow", why) : 0;
    if (!gui || !window) {
        d.guiWhy = why;
        return;
    }
    // idUserInterface's virtuals: the destructor, Name, Comment, IsInteractive,
    // IsUniqued, SetUniqued, InitFromFile, HandleEvent, HandleNamedEvent,
    // Redraw (DOOM-3 neo/ui/UserInterface.h).
    constexpr std::size_t kName = 1, kRedraw = 9;
    const std::uintptr_t name = mem.Or0<std::uint32_t>(gui + kName * 4), redraw = mem.Or0<std::uint32_t>(gui + kRedraw * 4);
    // Name(): mov eax, [ecx + d8]; ret
    std::uint8_t n[4]{};
    if (!mem.Read(name, n, sizeof n) || n[0] != 0x8B || n[1] != 0x41 || n[3] != 0xC3) {
        d.guiWhy = "idUserInterfaceLocal's slot " + std::to_string(kName) + " at " + Hex(name - map.base) + " is not Name() returning a field";
        return;
    }
    if (PopsOf(mem, map, entries, redraw) != 4u) {
        d.guiWhy = "idUserInterfaceLocal's slot " + std::to_string(kRedraw) + " at " + Hex(redraw - map.base) +
                   " does not pop the 4 bytes of Redraw(time)";
        return;
    }
    // desktop->Redraw(0, 0): mov ecx, [reg + d8]; mov edx, [ecx]; push 0;
    // push 0; call [edx + d8]
    std::uint8_t code[0x100]{};
    if (!mem.Read(redraw, code, sizeof code)) {
        d.guiWhy = "Redraw at " + Hex(redraw - map.base) + " could not be read";
        return;
    }
    constexpr std::uint8_t kCall[] = {0x8B, 0x11, 0x6A, 0x00, 0x6A, 0x00, 0xFF, 0x52};
    std::optional<std::size_t> call;
    for (std::size_t i = 0; i + 3 + sizeof kCall + 1 <= sizeof code; ++i) {
        const std::uint8_t modrm = code[i + 1];
        // mod 01 (disp8), reg ecx, a base register that is not esp
        if (code[i] != 0x8B || (modrm & 0xF8) != 0x48 || (modrm & 7) == 4) continue;
        if (std::memcmp(code + i + 3, kCall, sizeof kCall) != 0) continue;
        if (call) {
            d.guiWhy = "Redraw at " + Hex(redraw - map.base) + " calls a window's Redraw(0, 0) more than once";
            return;
        }
        call = i;
    }
    if (!call) {
        d.guiWhy = "Redraw at " + Hex(redraw - map.base) + " has no desktop->Redraw(0, 0)";
        return;
    }
    const std::size_t slot = code[*call + 3 + sizeof kCall] / 4;
    const std::uintptr_t windowRedraw = mem.Or0<std::uint32_t>(window + slot * 4);
    if (!map.InCode(windowRedraw) || PopsOf(mem, map, entries, windowRedraw) != 8u) {
        d.guiWhy = "idWindow's slot " + std::to_string(slot) + " is not a Redraw(x, y) popping 8 bytes";
        return;
    }
    d.guiRedraw = redraw;
    d.windowRedraw = windowRedraw;
    d.windowVtable = window;
    d.guiNameAt = n[2];
    d.guiDesktopAt = code[*call + 2];
}

// An instruction of a function, decoded: where it starts in the bytes read.
struct Insn {
    std::size_t at;
    hde32s h;
};

// The instructions from `fn` up to the next function entry, at most `n` bytes.
std::vector<Insn> Decode(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const std::vector<std::uintptr_t>& entries, std::uintptr_t fn,
                         std::size_t n) {
    const auto next = std::upper_bound(entries.begin(), entries.end(), fn);
    if (next != entries.end()) n = std::min<std::size_t>(n, *next - fn);
    std::vector<std::uint8_t> b(n + 16, 0xCC);
    std::vector<Insn> out;
    if (!map.InCode(fn) || !mem.Read(fn, b.data(), n)) return out;
    for (std::size_t at = 0; at < n;) {
        hde32s h{};
        const unsigned len = hde32_disasm(&b[at], &h);
        if (!len || (h.flags & F_ERROR)) break;
        out.push_back({at, h});
        at += len;
    }
    return out;
}

bool Is(const hde32s& h, std::uint8_t op, int mod, int reg, int rm) {
    return h.opcode == op && !(h.flags & F_PREFIX_ANY) && (h.flags & F_MODRM) && h.modrm_mod == mod && h.modrm_reg == reg && h.modrm_rm == rm;
}

std::int32_t Disp(const hde32s& h) {
    return h.flags & F_DISP8 ? static_cast<std::int8_t>(h.disp.disp8) : static_cast<std::int32_t>(h.disp.disp32);
}

constexpr int kEax = 0, kEcx = 1, kEbp = 5, kEsi = 6, kEdi = 7;

}  // namespace

void discovery_parts::FindTech4Functions(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const std::vector<std::uintptr_t>& entries, Discovery& d) {
    const LightDrops drops = ReadLightDrops(mem, map);
    FindViewId(drops, d);
    FindWorldFunctions(mem, map, entries, drops, d);
    FindRenderSprite(mem, map, entries, d);
    FindGuiRedraw(mem, map, entries, d);
}

SdUiResult DiscoverSdUi(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map) {
    SdUiResult r;
    SdUi ui;
    ui.vtable = VtableOf(mem, map, "sdUIWindow", r.why);
    if (!ui.vtable) return r;
    constexpr std::size_t kGetName = 5, kApplyLayout = 16, kParentOrigin = 51;
    const auto slot = [&](std::size_t i) { return static_cast<std::uintptr_t>(mem.Or0<std::uint32_t>(ui.vtable + i * 4)); };
    const std::vector<std::uintptr_t> entries = FunctionEntries(mem, map);
    const auto fail = [&r](std::size_t s, const char* what) {
        r.why = "sdUIWindow's slot " + std::to_string(s) + " " + what;
        return r;
    };

    // GetName: mov eax, [ecx + d8] (the pooled name), then add eax, i8 (its characters).
    const std::vector<Insn> name = Decode(mem, map, entries, slot(kGetName), 0x40);
    const auto add = std::find_if(name.begin(), name.end(), [](const Insn& i) { return Is(i.h, 0x83, 3, 0, kEax); });
    if (name.empty() || !Is(name[0].h, 0x8B, 1, kEax, kEcx) || add == name.end())
        return fail(kGetName, "is not GetName reading a pooled name");
    ui.nameAt = Disp(name[0].h);
    ui.nameChars = static_cast<std::int8_t>(add->h.imm.imm8);

    // The sum of the ancestors' rects: mov eax, [ecx + d8] (the parent's
    // node), mov esi, [eax + d8] (its window), then fadd dword [esi + d32]
    // (its rect's x).
    const std::vector<Insn> origin = Decode(mem, map, entries, slot(kParentOrigin), 0x100);
    const auto node = std::find_if(origin.begin(), origin.end(), [](const Insn& i) { return Is(i.h, 0x8B, 1, kEsi, kEax); });
    const auto rect = std::find_if(node, origin.end(), [](const Insn& i) { return Is(i.h, 0xD8, 2, 0, kEsi); });
    if (origin.empty() || !Is(origin[0].h, 0x8B, 1, kEax, kEcx) || node == origin.end() || rect == origin.end())
        return fail(kParentOrigin, "does not add up its ancestors' rects");
    ui.parentNode = Disp(origin[0].h);
    ui.nodeWindow = Disp(node->h);
    ui.rectValue = Disp(rect->h);

    // ApplyLayout: mov esi, ecx, then mov al, [esi + d32]; test al, i8 (the
    // flag that has it lay the window out again), and once lea ecx,
    // [esi + d32]; call rel32 setting the rect, its property a few bytes
    // before its value.
    ui.applyLayout = slot(kApplyLayout);
    const std::vector<Insn> layout = Decode(mem, map, entries, ui.applyLayout, 0x400);
    const auto self = std::find_if(layout.begin(), layout.end(), [](const Insn& i) { return Is(i.h, 0x8B, 3, kEsi, kEcx); });
    if (self == layout.end() || self + 2 >= layout.end() || !Is(self[1].h, 0x8A, 2, kEax, kEsi) || self[2].h.opcode != 0xA8 ||
        (self[2].h.imm.imm8 & (self[2].h.imm.imm8 - 1)) != 0 || self[2].h.imm.imm8 == 0)
        return fail(kApplyLayout, "does not open by testing the window's layout flag");
    ui.dirtyAt = Disp(self[1].h);
    ui.dirtyMask = self[2].h.imm.imm8;
    for (auto i = layout.begin(); i + 1 < layout.end(); ++i) {
        if (!Is(i->h, 0x8D, 2, kEcx, kEsi) || i[1].h.opcode != 0xE8) continue;
        const std::int32_t property = Disp(i->h);
        if (property >= ui.rectValue || property < ui.rectValue - 16) continue;
        if (ui.setVec4) return fail(kApplyLayout, "sets its rect more than once");
        ui.rectProperty = property;
        ui.setVec4 = ui.applyLayout + i[1].at + 5 + static_cast<std::int32_t>(i[1].h.imm.imm32);
    }
    if (!ui.setVec4) return fail(kApplyLayout, "sets no rect property");

    // The setter keeps its property in ebp and copies into the value:
    // mov ebp, ecx, then lea edi, [ebp + d8].
    const std::vector<Insn> set = Decode(mem, map, entries, ui.setVec4, 0x40);
    const auto keeps = std::find_if(set.begin(), set.end(), [](const Insn& i) { return Is(i.h, 0x8B, 3, kEbp, kEcx); });
    const auto value = std::find_if(keeps, set.end(), [&ui](const Insn& i) {
        return Is(i.h, 0x8D, 1, kEdi, kEbp) && Disp(i.h) == ui.rectValue - ui.rectProperty;
    });
    if (keeps == set.end() || value == set.end()) {
        r.why = "the function slot " + std::to_string(kApplyLayout) + " sets the rect with does not write the value at +" +
                std::to_string(ui.rectValue - ui.rectProperty) + " in the property it is called on";
        return r;
    }
    if (PopsOf(mem, map, entries, ui.applyLayout) != 0u || PopsOf(mem, map, entries, ui.setVec4) != 4u) {
        r.why = "ApplyLayout or the rect's setter does not pop what ApplyLayout() and Set(const idVec4&) do";
        return r;
    }
    r.found = ui;
    return r;
}

}  // namespace uht::idtech
