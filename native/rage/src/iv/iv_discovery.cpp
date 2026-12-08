// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "iv_discovery.h"

#include <algorithm>
#include <cstring>
#include <initializer_list>
#include <vector>

#include "hde/hde32.h"
#include "image_scan.h"

namespace uht::rage::iv {
namespace {

// All aligned places in the image holding `value`.
std::vector<std::size_t> Refs(const std::uint8_t* image, std::size_t size, std::uint32_t value) {
    std::vector<std::size_t> out;
    for (std::size_t i = 0; i + 4 <= size; i += 4)
        if (U32(image + i) == value) out.push_back(i);
    return out;
}

// mov r32, [base + d] (8B) or mov [base + d], r32 (89) with a disp8 (or none
// when d is 0 and base is not ebp). The base register, or -1.
int Mov(const std::uint8_t* p, std::uint8_t opcode, std::uint32_t d, int& length) {
    if (p[0] != opcode) return -1;
    const std::uint8_t modrm = p[1];
    const int mod = modrm >> 6, rm = modrm & 7;
    if (rm == 4) return -1;  // a SIB byte: not this shape
    if (mod == 0 && d == 0 && rm != 5) return length = 2, rm;
    if (mod == 1 && p[2] == d) return length = 3, rm;
    return -1;
}

// Each place in the image where `bytes` match, -1 matching any byte.
std::vector<std::size_t> Matches(const std::uint8_t* image, std::size_t size, std::initializer_list<int> bytes) {
    std::vector<std::size_t> out;
    for (std::size_t i = 0; i + bytes.size() <= size; ++i) {
        std::size_t k = 0;
        for (const int b : bytes) {
            if (b >= 0 && image[i + k] != b) break;
            ++k;
        }
        if (k == bytes.size()) out.push_back(i);
    }
    return out;
}

// Where the function holding `at` starts: the nearest push ebp; mov ebp, esp
// that int3 padding leads into, at most `most` bytes back, with no function
// end (ret or ret n, then int3 padding) between it and `at`; or nothing. A
// function without that prologue is never taken for the one before it.
std::optional<std::size_t> FunctionStart(const std::uint8_t* image, std::size_t at, std::size_t most) {
    for (std::size_t back = 0; back <= most && back < at; ++back) {
        const std::uint8_t* f = image + at - back;
        if ((f[0] == 0xC3 && f[1] == 0xCC) || (f[0] == 0xC2 && back >= 3 && f[3] == 0xCC)) return std::nullopt;
        if (f[-1] == 0xCC && f[0] == 0x55 && f[1] == 0x8B && f[2] == 0xEC) return at - back;
    }
    return std::nullopt;
}

// Each place a call or jmp rel32 in the image lands on `target`.
std::vector<std::size_t> BranchesTo(const std::uint8_t* image, std::size_t size, std::uintptr_t base,
                                    std::uintptr_t target) {
    std::vector<std::size_t> out;
    for (std::size_t i = 0; i + 5 <= size; ++i)
        if ((image[i] == 0xE8 || image[i] == 0xE9) &&
            base + i + 5 + static_cast<std::uintptr_t>(Rel32(image + i + 1)) == target)
            out.push_back(i);
    return out;
}

std::string Count(std::size_t n) { return std::to_string(n) + (n == 1 ? " place" : " places"); }

// The image offset of the address `at`, or nothing when the image holds fewer than `need` bytes there.
std::optional<std::size_t> Offset(std::size_t size, std::uintptr_t base, std::uintptr_t at, std::size_t need) {
    if (at < base || at - base + need > size) return std::nullopt;
    return at - base;
}

// Whether `at` is a complete object locator: signature 0, then a type
// descriptor at +12 whose name begins .?AV. One sits before every vtable.
bool IsLocator(const std::uint8_t* image, std::size_t size, std::uintptr_t base, std::uintptr_t at) {
    const auto col = Offset(size, base, at, 16);
    if (!col || U32(image + *col) != 0) return false;
    const auto td = Offset(size, base, U32(image + *col + 12), 12);
    return td && std::memcmp(image + *td + 8, ".?AV", 4) == 0;
}

// The primary vtables of the class whose RTTI type descriptor is at `td`: one
// after each complete object locator (signature 0, offset 0) naming it.
std::vector<std::uintptr_t> VtablesOf(const std::uint8_t* image, std::size_t size, std::uintptr_t base, std::uint32_t td) {
    std::vector<std::uintptr_t> found;
    for (const std::size_t ref : Refs(image, size, td)) {
        if (ref < 12 || U32(image + ref - 12) != 0 || U32(image + ref - 8) != 0) continue;
        const auto col = static_cast<std::uint32_t>(base + ref - 12);
        for (const std::size_t slot : Refs(image, size, col)) found.push_back(base + slot + 4);
    }
    return found;
}

}  // namespace

std::optional<std::uintptr_t> FindVtable(const std::uint8_t* image, std::size_t size, std::uintptr_t base,
                                         const std::string& name, std::string& why) {
    const std::string mangled = ".?AV" + name + "@@";
    std::vector<std::uintptr_t> found;
    for (std::size_t i = 8; i + mangled.size() + 1 <= size; ++i) {
        if (std::memcmp(image + i, mangled.data(), mangled.size()) != 0 || image[i + mangled.size()] != 0) continue;
        // The type descriptor is the vtable pointer and a spare word, then the name.
        for (const std::uintptr_t v : VtablesOf(image, size, base, static_cast<std::uint32_t>(base + i - 8))) found.push_back(v);
    }
    if (found.size() != 1) {
        why = "RTTI class " + name + " has " + std::to_string(found.size()) + " primary vtables, not one";
        return std::nullopt;
    }
    return found.front();
}

std::optional<std::uint32_t> FindRenderViewport(const std::uint8_t* image, std::size_t size, std::uintptr_t base,
                                             std::uintptr_t vtable, std::string& why) {
    // The locator before the vtable names the class hierarchy descriptor at +16:
    // signature, attributes, the number of base classes and their array, each
    // entry a base class descriptor whose first word is the class's type descriptor.
    const auto slot = Offset(size, base, vtable - 4, 4);
    const std::uintptr_t col = slot ? U32(image + *slot) : 0;
    const auto chd = slot && IsLocator(image, size, base, col) && Offset(size, base, col, 20)
                         ? Offset(size, base, U32(image + (col - base) + 16), 16)
                         : std::nullopt;
    if (!chd) {
        why = "the game CViewport's vtable has no RTTI class hierarchy before it";
        return std::nullopt;
    }
    if (U32(image + *chd + 4) != 0) {
        why = "the game CViewport's class hierarchy is not single, non-virtual inheritance";
        return std::nullopt;
    }
    const std::uint32_t bases = U32(image + *chd + 8);
    const auto array = bases == 0 || bases > 64 ? std::nullopt
                                                : Offset(size, base, U32(image + *chd + 12), 4 * static_cast<std::size_t>(bases));
    if (!array) {
        why = "the game CViewport's class hierarchy lists no base classes the backend can read";
        return std::nullopt;
    }
    // The array runs from the class itself to the root of its hierarchy.
    std::vector<std::uint32_t> vtables, rootVtables;
    for (std::uint32_t k = 0; k < bases; ++k) {
        const auto bcd = Offset(size, base, U32(image + *array + 4 * k), 4);
        if (!bcd) {
            why = "a base class of the game CViewport lies outside the game's image";
            return std::nullopt;
        }
        for (const std::uintptr_t v : VtablesOf(image, size, base, U32(image + *bcd))) {
            vtables.push_back(static_cast<std::uint32_t>(v));
            if (k + 1 == bases) rootVtables.push_back(static_cast<std::uint32_t>(v));
        }
    }
    // lea ecx, [r + d8] (8D, mod 01, reg ecx); mov dword [r], imm32 (C7, mod 00, reg 0); call rel32.
    // The member is +4 or more, past the vtable pointer. The root class's
    // constructor must be among those found: a hierarchy whose root is not the
    // class that builds the member is not the one this reads.
    std::vector<std::uint32_t> offsets;
    bool byRoot = false;
    for (const std::size_t i : Matches(image, size, {0x8D, -1, -1, 0xC7, -1, -1, -1, -1, -1, 0xE8})) {
        const std::uint8_t lea = image[i + 1];
        const int r = lea & 7;
        if ((lea & 0xF8) != 0x48 || r == 4 || r == 5 || image[i + 4] != r || image[i + 2] < 4 || image[i + 2] >= 0x80) continue;
        const std::uint32_t v = U32(image + i + 5);
        if (std::find(vtables.begin(), vtables.end(), v) == vtables.end()) continue;
        byRoot = byRoot || std::find(rootVtables.begin(), rootVtables.end(), v) != rootVtables.end();
        offsets.push_back(image[i + 2]);
    }
    std::sort(offsets.begin(), offsets.end());
    offsets.erase(std::unique(offsets.begin(), offsets.end()), offsets.end());
    if (offsets.size() != 1) {
        why = "the constructors in the game CViewport's class hierarchy build a member as they set their vtable at " +
              Count(offsets.size()) + " in the class, not one";
        return std::nullopt;
    }
    if (!byRoot) {
        why = "no constructor of the root of the game CViewport's class hierarchy builds a member as it sets its vtable";
        return std::nullopt;
    }
    return offsets.front();
}

namespace {

// fld dword [r + d] (D9 /0) or fstp dword [r + d] (D9 /3) with a disp8 below
// 0x80: the register, or -1, with d set.
int X87(const std::uint8_t* p, int op, std::uint32_t& d) {
    if (p[0] != 0xD9 || (p[1] >> 6) != 1 || ((p[1] >> 3) & 7) != op || (p[1] & 7) == 4 || p[2] >= 0x80) return -1;
    d = p[2];
    return p[1] & 7;
}

// mov [base + d8], r32 (89, mod 01, no SIB) with d8 below 0x80: the base
// register, or -1, with d and the stored register set.
int Store8(const std::uint8_t* p, std::uint32_t& d, int& stored) {
    if (p[0] != 0x89 || (p[1] >> 6) != 1 || (p[1] & 7) == 4 || p[2] >= 0x80) return -1;
    d = p[2];
    stored = (p[1] >> 3) & 7;
    return p[1] & 7;
}

// Max Payne 3's shape of the setter's copy (FindCameraSetter): each function
// start it is found in, with the camera offset.
std::vector<CameraSetter> X87CameraCopies(const std::uint8_t* image, std::size_t size, std::uintptr_t base) {
    static constexpr std::uint32_t kRows[] = {0x10, 0x14, 0x18, 0x20, 0x24, 0x28, 0x30, 0x34, 0x38};
    std::vector<CameraSetter> found;
    for (std::size_t i = 0x30; i + std::size(kRows) * 6 + 1 <= size; ++i) {
        int src = -1, dst = -1;
        std::uint32_t camera = 0;
        bool shape = true;
        for (std::size_t k = 0; k < std::size(kRows) && shape; ++k) {
            std::uint32_t from = 0, to = 0;
            const int s = X87(image + i + k * 6, 0, from);
            const int d = X87(image + i + k * 6 + 3, 3, to);
            if (k == 0) camera = to - kRows[0];
            shape = s >= 0 && d >= 0 && from == kRows[k] && to >= kRows[0] && to == camera + kRows[k] &&
                    (k == 0 || (s == src && d == dst));
            src = s;
            dst = d;
        }
        if (!shape || camera % 16 != 0 || image[i + std::size(kRows) * 6] != 0xE8) continue;
        // lea r, [dst + camera + 0x100] (8D, mod 10, disp32) in the 0x30 bytes before.
        bool lea = false;
        for (std::size_t back = 1; back <= 0x30 && !lea; ++back) {
            const std::uint8_t* q = image + i - back;
            lea = q[0] == 0x8D && (q[1] >> 6) == 2 && (q[1] & 7) == dst && U32(q + 2) == camera + 0x100;
        }
        if (!lea) continue;
        if (const auto start = FunctionStart(image, i, 0x80)) found.push_back({base + *start, camera});
    }
    return found;
}

}  // namespace

std::optional<CameraSetter> FindCameraSetter(const std::uint8_t* image, std::size_t size, std::uintptr_t base,
                                             std::string& why) {
    static constexpr std::uint32_t kRows[] = {0x30, 0x34, 0x38};
    std::vector<CameraSetter> found;
    for (std::size_t i = 0; i + 26 <= size; ++i) {
        std::size_t at = i;
        int src = -1, dst = -1;
        std::uint32_t camera = 0;
        bool shape = true;
        for (std::size_t k = 0; k < std::size(kRows) && shape; ++k) {
            int n = 0, stored = -1;
            std::uint32_t to = 0;
            const int s = Mov(image + at, 0x8B, kRows[k], n);
            const int d = s >= 0 ? Store8(image + at + n, to, stored) : -1;
            if (k == 0) camera = to - kRows[0];
            const int loaded = (image[at + 1] >> 3) & 7;
            shape = s >= 0 && d >= 0 && to >= kRows[0] && to == camera + kRows[k] && (k == 0 || (s == src && d == dst)) &&
                    loaded == stored;
            src = s;
            dst = d;
            at += n + 3;
        }
        if (!shape || camera % 16 != 0) continue;
        // lea r, [dst + camera + 0x100] (8D, mod 10, disp32); push r; call rel32.
        const std::uint8_t modrm = image[at + 1];
        if (image[at] != 0x8D || (modrm >> 6) != 2 || (modrm & 7) != dst || U32(image + at + 2) != camera + 0x100) continue;
        if (image[at + 6] != 0x50 + ((modrm >> 3) & 7) || image[at + 7] != 0xE8) continue;
        if (const auto start = FunctionStart(image, i, 0x80)) found.push_back({base + *start, camera});
    }
    for (const CameraSetter& s : X87CameraCopies(image, size, base)) found.push_back(s);
    if (found.size() != 1) {
        why = "the render viewport's camera setter's shape matches " + std::to_string(found.size()) + " functions, not one";
        return std::nullopt;
    }
    return found.front();
}

namespace {

// Each place the HUD's reticle point getter's shape starts.
std::vector<std::size_t> ReticleGetters(const std::uint8_t* image, std::size_t size) {
    std::vector<std::size_t> found;
    for (const std::size_t i :
         Matches(image, size, {0x8B, 0x0D, -1, -1, -1, -1, 0x6A, 0x00, 0x6A, 0x09, 0xE8, -1, -1, -1, -1, 0x85, 0xC0, 0x74, -1,
                               0x8B, 0x90, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, 0x8B, 0x88, -1, -1, -1, -1})) {
        if (i == 0 || image[i - 1] != 0xCC) continue;
        if (U32(image + i + 33) != U32(image + i + 21) + 4) continue;
        found.push_back(i);
    }
    return found;
}

}  // namespace

std::optional<ReticlePoint> FindReticlePoint(const std::uint8_t* image, std::size_t size, std::uintptr_t base,
                                             std::string& why) {
    const std::vector<std::size_t> found = ReticleGetters(image, size);
    if (found.size() != 1) {
        why = "the HUD's reticle point getter's shape matches " + Count(found.size()) + ", not one";
        return std::nullopt;
    }
    ReticlePoint point{base + found.front(), U32(image + found.front() + 21), 0};
    if (!Refs(image, size, static_cast<std::uint32_t>(point.function)).empty()) {
        why = "the HUD's reticle point getter's address is kept somewhere, so something may call it through a pointer";
        return std::nullopt;
    }
    const std::vector<std::size_t> calls = BranchesTo(image, size, base, point.function);
    if (calls.empty()) {
        why = "nothing calls the HUD's reticle point getter";
        return std::nullopt;
    }
    for (const std::size_t call : calls) {
        const auto start = image[call] == 0xE8 ? FunctionStart(image, call, 0x4000) : std::nullopt;
        if (!start) {
            why = "a call to the HUD's reticle point getter is not inside a function the backend can bound";
            return std::nullopt;
        }
        if (point.hud && point.hud != base + *start) {
            why = "the HUD's reticle point getter is called from more than one function, so the shot might read it";
            return std::nullopt;
        }
        point.hud = base + *start;
    }
    return point;
}

std::optional<CrosshairLayout> FindCrosshairLayout(const std::uint8_t* image, std::size_t size, std::uintptr_t base,
                                                   std::uintptr_t vtable, std::string& why) {
    // push ebx; mov ebx, ecx; mov eax, [ebx]; mov edx, [eax + d32]; push esi; push edi; call edx. Further on,
    // mov edi, [ebx]; mov eax, [edi + across] and mov edi, [ebx]; mov edx, [edi + down] fetch the two setters
    // from the element's vtable.
    static constexpr int kShape[] = {0x53, 0x8B, 0xD9, 0x8B, 0x03, 0x8B, 0x90, -1, -1, -1, -1, 0x56, 0x57, 0xFF, 0xD2};
    constexpr std::size_t kAcross = 68, kDown = 96;
    const auto table = Offset(size, base, vtable, 4);
    if (!table) {
        why = "the crosshair's vtable lies outside the game's image";
        return std::nullopt;
    }
    // The vtable ends at the first word that is not an address in the image
    // or is the next vtable's locator.
    std::size_t slots = 0;
    for (std::size_t at = *table; at + 4 <= size; at += 4, ++slots) {
        const std::uintptr_t v = U32(image + at);
        if (!Offset(size, base, v, 1) || IsLocator(image, size, base, v)) break;
    }
    // The field a slot's setter writes: movss xmm0, [esp + 4]; movss [ecx + field], xmm0; ret 4.
    const auto setter = [&](std::uint32_t slotOffset) -> std::optional<std::uint32_t> {
        if (slotOffset % 4 || slotOffset >= slots * 4) return std::nullopt;
        const auto f = Offset(size, base, U32(image + *table + slotOffset), 14);
        if (!f) return std::nullopt;
        static constexpr std::uint8_t kSet[] = {0xF3, 0x0F, 0x10, 0x44, 0x24, 0x04, 0xF3, 0x0F, 0x11, 0x41};
        const std::uint8_t* p = image + *f;
        // The field's disp8 is signed; a negative one is no field of the element.
        if (std::memcmp(p, kSet, sizeof(kSet)) != 0 || p[10] >= 0x80 || p[11] != 0xC2 || p[12] != 0x04 || p[13] != 0x00)
            return std::nullopt;
        return p[10];
    };
    std::vector<CrosshairLayout> found;
    for (std::size_t slot = 0; slot < slots; ++slot) {
        const std::uintptr_t fn = U32(image + *table + slot * 4);
        const auto f = Offset(size, base, fn, kDown + 4);
        if (!f || std::any_of(found.begin(), found.end(), [&](const CrosshairLayout& c) { return c.layout == fn; })) continue;
        const std::uint8_t* p = image + *f;
        std::size_t k = 0;
        while (k < std::size(kShape) && (kShape[k] < 0 || p[k] == kShape[k])) ++k;
        if (k != std::size(kShape) || p[kAcross - 8] != 0x8B || p[kAcross - 7] != 0x3B || p[kAcross - 2] != 0x8B ||
            p[kAcross - 1] != 0x87 || p[kDown - 8] != 0x8B || p[kDown - 7] != 0x3B || p[kDown - 2] != 0x8B ||
            p[kDown - 1] != 0x97)
            continue;
        const auto across = setter(U32(image + *f + kAcross));
        const auto down = setter(U32(image + *f + kDown));
        if (across && down && *down == *across + 4) found.push_back({fn, *across, *down});
    }
    if (found.size() != 1) {
        why = "the crosshair's layout, setting its place through two setters, matches " + Count(found.size()) +
              " of its vtable's " + std::to_string(slots) + " slots, not one";
        return std::nullopt;
    }
    return found.front();
}

namespace {

struct Insn {
    std::size_t at = 0;
    hde32s h{};
};

std::optional<hde32s> Decode(const std::uint8_t* image, std::size_t size, std::size_t at) {
    hde32s h{};
    // hde32 reads up to 16 prefixes and then the rest of the instruction before it gives up.
    if (at + 32 > size || hde32_disasm(image + at, &h) == 0 || (h.flags & F_ERROR)) return std::nullopt;
    return h;
}

// The instructions from `from` up to `to`, or nothing unless they end exactly there.
std::optional<std::vector<Insn>> DecodeRange(const std::uint8_t* image, std::size_t size, std::size_t from,
                                             std::size_t to) {
    std::vector<Insn> out;
    std::size_t at = from;
    while (at < to) {
        const auto h = Decode(image, size, at);
        if (!h) return std::nullopt;
        out.push_back({at, *h});
        at += h->len;
    }
    if (at != to) return std::nullopt;
    return out;
}

// The instructions leading up to `to`, from the farthest start within `reach`
// bytes whose decoding lands on it.
std::optional<std::vector<Insn>> DecodeUpTo(const std::uint8_t* image, std::size_t size, std::size_t to,
                                            std::size_t reach) {
    for (std::size_t back = std::min(reach, to); back > 0; --back)
        if (auto run = DecodeRange(image, size, to - back, to)) return run;
    return std::nullopt;
}

// The d of a memory operand [esp + d] (a SIB with base esp and no index).
std::optional<std::int32_t> EspDisp(const hde32s& h) {
    if (!(h.flags & F_MODRM) || h.modrm_mod == 3 || h.modrm_rm != 4 || !(h.flags & F_SIB) || h.sib_base != 4 ||
        h.sib_index != 4)
        return std::nullopt;
    if (h.flags & F_DISP8) return static_cast<std::int8_t>(h.disp.disp8);
    if (h.flags & F_DISP32) return static_cast<std::int32_t>(h.disp.disp32);
    return 0;
}

// The d of [r + d] with a disp8, r not esp or ebp-without-disp.
std::optional<std::int32_t> RegDisp8(const hde32s& h, std::uint8_t r) {
    if (!(h.flags & F_MODRM) || h.modrm_mod != 1 || h.modrm_rm != r || r == 4) return std::nullopt;
    return static_cast<std::int8_t>(h.disp.disp8);
}

bool IsPush(const hde32s& h) {
    return (h.opcode >= 0x50 && h.opcode <= 0x57) || h.opcode == 0x6A || h.opcode == 0x68 ||
           (h.opcode == 0xFF && h.modrm_reg == 6 && h.modrm_mod != 3);
}

bool IsSse(const hde32s& h, std::uint8_t op2) { return h.opcode == 0x0F && h.opcode2 == op2 && h.p_rep == 0xF3; }

bool IsBranchOrEnd(const hde32s& h) {
    return h.opcode == 0xC3 || h.opcode == 0xC2 || h.opcode == 0xE8 || h.opcode == 0xE9 || h.opcode == 0xEB ||
           (h.opcode >= 0x70 && h.opcode <= 0x7F) || (h.opcode == 0x0F && h.opcode2 >= 0x80 && h.opcode2 <= 0x8F) ||
           (h.opcode == 0xFF && h.modrm_reg >= 2 && h.modrm_reg <= 5) || h.opcode == 0xCC;
}

// Whether the instruction may change esp other than by a push.
bool MovesEsp(const hde32s& h) {
    if ((h.opcode >= 0x58 && h.opcode <= 0x5F) || h.opcode == 0xC9 || h.opcode == 0xC8 || h.opcode == 0x9C ||
        h.opcode == 0x9D || h.opcode == 0x60 || h.opcode == 0x61)
        return true;
    if (!(h.flags & F_MODRM) || h.opcode == 0x0F) return false;
    // The ALU and mov forms whose ModRM reg is the destination, and lea.
    const bool regIsDestination = (h.opcode < 0x40 && (h.opcode & 7) == 3) || h.opcode == 0x8B || h.opcode == 0x8D;
    if (regIsDestination && h.modrm_reg == 4) return true;
    // A byte operation's rm 4 is ah, not esp.
    const bool byteOp = (h.opcode < 0x40 && (h.opcode & 1) == 0) || h.opcode == 0x80 || h.opcode == 0x84 ||
                        h.opcode == 0x86 || h.opcode == 0x88 || h.opcode == 0x8A || h.opcode == 0xC0 || h.opcode == 0xC6 ||
                        h.opcode == 0xD0 || h.opcode == 0xD2 || h.opcode == 0xF6 || h.opcode == 0xFE;
    return h.modrm_mod == 3 && h.modrm_rm == 4 && !byteOp;
}

// Whether the instruction names general register `r` other than as the base
// or index of its memory operand: taken as writing it.
bool Names(const hde32s& h, std::uint8_t r) {
    if (h.opcode == 0x0F && h.p_rep == 0xF3 && (h.opcode2 == 0x10 || h.opcode2 == 0x11 || h.opcode2 == 0x58 ||
                                                 h.opcode2 == 0x59 || h.opcode2 == 0x5C))
        return false;  // movss, addss, mulss, subss: xmm registers
    // 4 to 7 in a byte operation are ah to bh, so those count for eax to ebx as well.
    const auto is = [&](std::uint8_t x) { return x == r || x - 4 == r; };
    if ((h.opcode & 0xF8) == 0x40 || (h.opcode & 0xF8) == 0x48 || (h.opcode & 0xF8) == 0x90 ||
        (h.opcode & 0xF8) == 0xB8 || (h.opcode & 0xF8) == 0xB0 || (h.opcode & 0xF8) == 0x58)
        return is(h.opcode & 7);
    if (h.opcode == 0x99 || h.opcode == 0xF7 || h.opcode == 0xF6 || h.opcode == 0x98 || h.opcode == 0xA0 ||
        h.opcode == 0xA1 || h.opcode == 0xAC || h.opcode == 0xAD)
        return true;
    if (!(h.flags & F_MODRM)) return false;
    return is(h.modrm_reg) || (h.modrm_mod == 3 && is(h.modrm_rm));
}

// Where, relative to esp at the call `run.back()`, argument `arg` (0 for the
// last pushed) points: the lea r, [esp + d] that set the r it pushed.
std::optional<std::int32_t> PushedLea(const std::vector<Insn>& run, int arg) {
    int pushes = 0;
    std::size_t k = run.size() - 1;
    std::optional<std::uint8_t> reg;
    while (k-- > 0) {
        const hde32s& h = run[k].h;
        if (IsBranchOrEnd(h) || MovesEsp(h)) return std::nullopt;
        if (IsPush(h)) {
            if (reg) return std::nullopt;  // nothing else pushed between the lea and its push
            if (pushes++ == arg) {
                if (h.opcode < 0x50 || h.opcode > 0x57) return std::nullopt;
                reg = static_cast<std::uint8_t>(h.opcode - 0x50);
            }
            continue;
        }
        if (!reg) continue;
        if (h.opcode == 0x8D && h.modrm_reg == *reg) {
            const auto d = EspDisp(h);
            if (!d) return std::nullopt;
            return *d + 4 * pushes;
        }
        if (Names(h, *reg)) return std::nullopt;
    }
    return std::nullopt;
}

// Whether `fn` takes the distance between the points at ecx and [esp + 4].
bool IsDistance(const std::uint8_t* image, std::size_t size, std::size_t fn) {
    static constexpr std::uint8_t kOpen[] = {0x8B, 0x44, 0x24, 0x04, 0xD9, 0x01, 0xD8, 0x20, 0xD9, 0x41,
                                             0x04, 0xD8, 0x60, 0x04, 0xD9, 0x41, 0x08, 0xD8, 0x60, 0x08};
    if (fn + sizeof(kOpen) > size || std::memcmp(image + fn, kOpen, sizeof(kOpen)) != 0) return false;
    bool root = false;
    std::size_t at = fn + sizeof(kOpen);
    for (int n = 0; n < 16; ++n) {
        const auto h = Decode(image, size, at);
        if (!h) return false;
        if (h->opcode == 0xD9 && h->modrm == 0xFA) root = true;
        if (h->opcode == 0xC2) return root && h->imm.imm16 == 4;
        if (IsBranchOrEnd(*h)) return false;
        at += h->len;
    }
    return false;
}

// Whether every return of the function at `fn` is a plain ret, leaving its
// arguments for the caller to pop: read up to the first ret followed by int3 padding.
bool CallerPops(const std::uint8_t* image, std::size_t size, std::size_t fn) {
    for (std::size_t at = fn; at < fn + 0x4000;) {
        const auto h = Decode(image, size, at);
        if (!h || h->opcode == 0xC2) return false;
        at += h->len;
        if (h->opcode == 0xC3 && at < size && image[at] == 0xCC) return true;
    }
    return false;
}

// The positions the callers of `fn` show (FindHitPosition), added to `out`.
void HitPositionsShown(const std::uint8_t* image, std::size_t size, std::uintptr_t base, std::uintptr_t fn,
                       int resultsArg, std::uint32_t hitSize, std::vector<std::uint32_t>& out) {
    constexpr std::size_t kReach = 0x100;
    const auto inHit = [&](std::int32_t at, std::int32_t hit, std::int32_t width) {
        return at >= hit && at + width <= hit + static_cast<std::int32_t>(hitSize);
    };
    // Its arguments are read as pushed, and esp after the call as it was at it.
    if (fn < base || !CallerPops(image, size, fn - base)) return;
    for (const std::size_t call : BranchesTo(image, size, base, fn)) {
        if (image[call] != 0xE8 || call + 5 + kReach + 16 > size) continue;
        const auto run = DecodeUpTo(image, size, call + 5, kReach + 5);
        if (!run || run->back().at != call) continue;
        const auto hit = PushedLea(*run, resultsArg);
        if (!hit) continue;
        std::int32_t adj = 0;
        std::optional<std::int32_t> xmm[8], lea[8];
        std::vector<std::optional<std::int32_t>> pushed;
        std::vector<std::pair<std::int32_t, std::int32_t>> differences;
        for (std::size_t at = call + 5; at < call + 5 + kReach;) {
            const auto h = Decode(image, size, at);
            if (!h || h->opcode == 0xC3 || h->opcode == 0xC2 || h->opcode == 0xCC) break;
            at += h->len;
            const auto d = EspDisp(*h);
            if (h->opcode >= 0x50 && h->opcode <= 0x57) {
                pushed.push_back(lea[h->opcode - 0x50]);
                adj -= 4;
            } else if (IsPush(*h)) {
                pushed.push_back(std::nullopt);
                adj -= 4;
            } else if ((h->opcode == 0x83 || h->opcode == 0x81) && h->modrm_mod == 3 && h->modrm_rm == 4 &&
                       (h->modrm_reg == 0 || h->modrm_reg == 5)) {
                const std::int32_t n = h->opcode == 0x83 ? static_cast<std::int8_t>(h->imm.imm8)
                                                         : static_cast<std::int32_t>(h->imm.imm32);
                adj += h->modrm_reg == 0 ? n : -n;
            } else if (h->opcode == 0x8D && h->modrm_reg == 4 && d) {
                adj += *d;  // lea esp, [esp + d], 0 in the padding MSVC aligns loops with
            } else if (MovesEsp(*h)) {
                break;
            } else if (h->opcode == 0x8D && d) {
                lea[h->modrm_reg] = *d + adj;
            } else if (IsSse(*h, 0x10) && d) {
                xmm[h->modrm_reg] = *d + adj;
            } else if (IsSse(*h, 0x5C) && d) {
                if (xmm[h->modrm_reg]) differences.push_back({*xmm[h->modrm_reg], *d + adj});
                xmm[h->modrm_reg].reset();
            } else if (h->opcode == 0xE8) {
                const std::size_t target = at + static_cast<std::size_t>(static_cast<std::int32_t>(h->imm.imm32));
                if (!pushed.empty() && pushed.back() && lea[1] && target < size && IsDistance(image, size, target)) {
                    const std::int32_t a = *pushed.back(), b = *lea[1];
                    if (inHit(a, *hit, 12) && !inHit(b, *hit, 4)) out.push_back(static_cast<std::uint32_t>(a - *hit));
                    if (inHit(b, *hit, 12) && !inHit(a, *hit, 4)) out.push_back(static_cast<std::uint32_t>(b - *hit));
                }
                break;  // what a call leaves on the stack is not known
            } else if (h->opcode == 0xFF && (h->modrm_reg == 2 || h->modrm_reg == 3)) {
                break;
            } else {
                if (h->flags & F_MODRM) {
                    xmm[h->modrm_reg].reset();
                    lea[h->modrm_reg].reset();
                    if (h->modrm_mod == 3) xmm[h->modrm_rm].reset();
                }
                for (std::uint8_t r = 0; r < 8; ++r)
                    if (Names(*h, r)) lea[r].reset();
            }
        }
        for (const auto& [a, b] : differences) {
            if (!inHit(a, *hit, 12) || inHit(b, *hit, 4)) continue;
            const auto has = [&](std::int32_t k) {
                return std::find(differences.begin(), differences.end(), std::pair{a + k, b + k}) != differences.end();
            };
            if (has(4) && has(8)) out.push_back(static_cast<std::uint32_t>(a - *hit));
        }
    }
}

std::optional<std::uint32_t> OnePosition(const std::vector<std::uint32_t>& shown, std::string& why) {
    if (shown.empty()) {
        why = "no caller measures from a point in its hits";
        return std::nullopt;
    }
    if (std::any_of(shown.begin(), shown.end(), [&](std::uint32_t p) { return p != shown.front(); })) {
        why = "the callers that measure from a point in their hits do not agree on where it is";
        return std::nullopt;
    }
    return shown.front();
}

}  // namespace

std::optional<std::uint32_t> FindHitPosition(const std::uint8_t* image, std::size_t size, std::uintptr_t base,
                                             std::uintptr_t fn, int resultsArg, std::uint32_t hitSize, std::string& why) {
    std::vector<std::uint32_t> shown;
    HitPositionsShown(image, size, base, fn, resultsArg, hitSize, shown);
    return OnePosition(shown, why);
}

std::optional<HitLayout> FindLineTestHits(const std::uint8_t* image, std::size_t size, std::uintptr_t base,
                                          std::uintptr_t lineTest, std::string& why) {
    constexpr std::size_t kTestReach = 0x100, kCallerReach = 0x1000, kWalkReach = 0x400;
    const auto at = Offset(size, base, lineTest, kTestReach + 16);
    if (!at) {
        why = "the line test lies outside the game's image";
        return std::nullopt;
    }
    std::optional<std::uintptr_t> core;
    for (std::size_t k = *at; k < *at + kTestReach;) {
        const auto h = Decode(image, size, k);
        if (!h || h->opcode == 0xC3 || h->opcode == 0xC2) break;
        if (h->opcode == 0xE8) {
            // The call's last pushes: the fifth argument, then a stack buffer's address.
            const auto run = DecodeUpTo(image, size, k, 0x20);
            const std::size_t n = run ? run->size() : 0;
            if (n >= 3 && (*run)[n - 1].h.opcode == 0x50 && (*run)[n - 2].h.opcode == 0x8D &&
                (*run)[n - 2].h.modrm_reg == 0 && EspDisp((*run)[n - 2].h) && (*run)[n - 3].h.opcode == 0xFF &&
                (*run)[n - 3].h.modrm_reg == 6 && RegDisp8((*run)[n - 3].h, 5) == 0x14)
                core = base + k + h->len + static_cast<std::uintptr_t>(static_cast<std::int32_t>(h->imm.imm32));
            break;
        }
        k += h->len;
    }
    if (!core) {
        why = "the line test's first call is not the world probe handed its results";
        return std::nullopt;
    }
    std::vector<HitLayout> found;
    for (const std::size_t call : BranchesTo(image, size, base, *core)) {
        const auto start = image[call] == 0xE8 ? FunctionStart(image, call, kCallerReach) : std::nullopt;
        const auto run = start ? DecodeRange(image, size, *start, call) : std::nullopt;
        if (!run) continue;
        // A loop that zeroes a dword through eax and steps eax by the result size to the
        // array's end, eax loaded with the array's address just before it.
        std::optional<std::uint32_t> array, stride;
        bool handed = false;
        for (std::size_t k = 0; k < run->size(); ++k) {
            const hde32s& h = (*run)[k].h;
            if (h.opcode == 0x68 && array && h.imm.imm32 == *array) handed = true;
            if (array || k + 3 >= run->size() || h.opcode != 0xC7 || h.modrm != 0x00 || h.imm.imm32 != 0) continue;
            const hde32s& add = (*run)[k + 1].h;
            const hde32s& cmp = (*run)[k + 2].h;
            // add eax, imm8 or imm32
            const std::int32_t step = add.opcode == 0x83 ? static_cast<std::int8_t>(add.imm.imm8)
                                                          : static_cast<std::int32_t>(add.imm.imm32);
            if ((add.opcode != 0x83 && add.opcode != 0x81) || add.modrm != 0xC0 || step <= 0 || cmp.opcode != 0x3D ||
                (*run)[k + 3].h.opcode != 0x7C)
                continue;
            for (std::size_t j = k; j-- > 0 && k - j <= 4;)
                if ((*run)[j].h.opcode == 0xB8) {
                    array = (*run)[j].h.imm.imm32;
                    break;
                }
            if (array && (cmp.imm.imm32 <= *array || (cmp.imm.imm32 - *array) % static_cast<std::uint32_t>(step) != 0))
                array.reset();
            if (array) stride = static_cast<std::uint32_t>(step);
        }
        if (!array || !handed) continue;
        // After the call: esi set into the array, a pointer read through esi and tested for
        // null, and esi stepped by the result size.
        std::optional<std::uint32_t> walk, instance;
        bool steps = false;
        for (std::size_t k = call + 5; k < call + 5 + kWalkReach;) {
            const auto h = Decode(image, size, k);
            const auto next = h ? Decode(image, size, k + h->len) : std::nullopt;
            if (!h || !next || h->opcode == 0xC3 || h->opcode == 0xC2) break;
            if (h->opcode == 0xBE && h->imm.imm32 >= *array && h->imm.imm32 - *array < *stride) walk = h->imm.imm32 - *array;
            if (walk && !instance && h->opcode == 0x8B && RegDisp8(*h, 6) && next->opcode == 0x85 && next->modrm_mod == 3 &&
                next->modrm_reg == h->modrm_reg && next->modrm_rm == h->modrm_reg) {
                const std::int32_t d = static_cast<std::int32_t>(*walk) + *RegDisp8(*h, 6);
                if (d >= 0 && d + 4 <= static_cast<std::int32_t>(*stride)) instance = static_cast<std::uint32_t>(d);
            }
            if ((h->opcode == 0x83 && h->modrm == 0xC6 && h->imm.imm8 == *stride) ||
                (h->opcode == 0x81 && h->modrm == 0xC6 && h->imm.imm32 == *stride))
                steps = true;
            k += h->len;
        }
        if (instance && steps) found.push_back({*stride, *instance, 0});
    }
    if (found.empty()) {
        why = "no caller of the world probe clears, hands it and walks a static results array";
        return std::nullopt;
    }
    for (const HitLayout& l : found)
        if (l.size != found.front().size || l.instance != found.front().instance) {
            why = "the world probe's callers walk results of different layouts";
            return std::nullopt;
        }
    HitLayout layout = found.front();
    if (layout.size % 16 != 0 || layout.size > HitLayout::kMostSize) {
        why = "the world probe's results are " + std::to_string(layout.size) + " bytes, not a multiple of 16 up to " +
              std::to_string(HitLayout::kMostSize);
        return std::nullopt;
    }
    // The line test takes the entity to skip, then its results: the fourth argument.
    const auto position = FindHitPosition(image, size, base, lineTest, 3, layout.size, why);
    if (!position) {
        why = "the line test's hit position: " + why;
        return std::nullopt;
    }
    layout.position = *position;
    return layout;
}

std::optional<std::uintptr_t> FindLineTest(const std::uint8_t* image, std::size_t size, std::uintptr_t base,
                                           std::string& why) {
    std::vector<std::uintptr_t> found;
    for (const std::size_t i :
         Matches(image, size, {0x8B, 0x0D, -1, -1, -1, -1, 0x6A, 0x00, 0xFF, 0x75, 0x1C, 0x6A, 0x07, 0x6A, 0xFF, 0x52, 0x50})) {
        const auto start = FunctionStart(image, i, 0x100);
        if (!start) continue;
        found.push_back(base + *start);
    }
    if (found.size() != 1) {
        why = "the world line test's shape matches " + Count(found.size()) + ", not one";
        return std::nullopt;
    }
    return found.front();
}

std::optional<std::uintptr_t> FindPlayerPed(const std::uint8_t* image, std::size_t size, std::uintptr_t base,
                                            std::string& why) {
    std::vector<std::uintptr_t> found;
    for (const std::size_t i : Matches(image, size, {0x85, 0xC0, 0x7E, -1, 0x8B, 0x0D, -1, -1, -1, -1, 0x50, 0xE8,
                                                     -1,   -1,   -1,   -1, 0x85, 0xC0, 0x75, -1, 0x6A, 0x00, 0xE8})) {
        // The run sits 23 bytes into the function, which opens with a call after int3 padding.
        if (i < 24 || image[i - 24] != 0xCC || image[i - 23] != 0xE8) continue;
        found.push_back(base + i - 23);
    }
    for (const std::size_t i : Matches(image, size, {0x56, 0x8B, 0x74, 0x24, 0x08, 0x85, 0xF6, 0x75, 0x06, 0x5E, 0xE9})) {
        if (i + 15 > size) continue;
        const auto t = Offset(size, base, base + i + 15 + static_cast<std::uintptr_t>(Rel32(image + i + 11)), 13);
        if (!t) continue;
        const std::uint8_t* q = image + *t;
        if (q[0] == 0xA1 && q[5] == 0x85 && q[6] == 0xC0 && q[7] == 0x74 && q[8] == 0x04 && q[9] == 0x8B && q[10] == 0x40 &&
            q[11] == 0x04 && q[12] == 0xC3)
            found.push_back(base + *t);
    }
    if (found.size() != 1) {
        why = "the local player's ped getter's shape matches " + Count(found.size()) + ", not one";
        return std::nullopt;
    }
    return found.front();
}

std::optional<HeadLook> FindHeadLook(const std::uint8_t* image, std::size_t size, std::uintptr_t base, std::string& why) {
    std::vector<HeadLook> found;
    for (const std::size_t i :
         Matches(image, size, {0xFF, 0x35, -1, -1, -1, -1, 0xF3, 0x0F, 0x58, -1, -1, -1, 0x68, -1, -1, -1, -1, 0x8D, 0x8F, -1,
                               -1,   -1,   -1, 0xF3, 0x0F, 0x11, -1, -1, -1, 0xF3, 0x0F, 0x11, -1, -1, -1, 0xE8, -1, -1, -1,
                               -1})) {
        const auto start = FunctionStart(image, i, 0x800);
        if (!start) continue;
        HeadLook h;
        h.function = base + *start;
        h.hash = U32(image + i + 2);
        h.name = U32(image + i + 13);
        h.ik = U32(image + i + 19);
        h.look = base + i + 40 + static_cast<std::uintptr_t>(Rel32(image + i + 36));
        if (h.hash < base || h.hash >= base + size || h.name < base || h.name >= base + size || h.look < base ||
            h.look >= base + size)
            continue;
        // The same function's abort of that look: push [hash]; lea ecx, [ped + ik];
        // push blend out; call abort.
        std::vector<std::uintptr_t> aborts;
        for (std::size_t a = *start; a < i + 0x200 && a + 22 <= size; ++a) {
            const std::uint8_t* p = image + a;
            if (p[0] == 0xFF && p[1] == 0x35 && U32(p + 2) == h.hash && p[6] == 0x8D && p[7] == 0x8F &&
                U32(p + 8) == h.ik && p[12] == 0x68 && p[17] == 0xE8 && FunctionStart(image, a, a - *start) == start)
                aborts.push_back(base + a + 22 + static_cast<std::uintptr_t>(Rel32(p + 18)));
        }
        if (aborts.size() != 1 || aborts.front() < base || aborts.front() >= base + size) continue;
        h.abort = aborts.front();
        // The camera's target, checked against the player's ped before anything
        // else: mov edi, eax; test edi, edi; je; mov eax, [esi + target];
        // test eax, eax; je; cmp eax, edi.
        std::vector<std::uint32_t> targets;
        for (std::size_t t = *start; t < *start + 0x80 && t + 26 <= i; ++t) {
            const std::uint8_t* p = image + t;
            if (p[0] == 0x8B && p[1] == 0xF8 && p[2] == 0x85 && p[3] == 0xFF && p[4] == 0x0F && p[5] == 0x84 &&
                p[10] == 0x8B && p[11] == 0x86 && p[16] == 0x85 && p[17] == 0xC0 && p[18] == 0x0F && p[19] == 0x84 &&
                p[24] == 0x3B && p[25] == 0xC7)
                targets.push_back(U32(p + 12));
        }
        if (targets.size() != 1) continue;
        h.target = targets.front();
        found.push_back(h);
    }
    if (found.size() != 1) {
        why = "the follow camera's head look call matches " + Count(found.size()) + ", not one";
        return std::nullopt;
    }
    return found.front();
}

std::optional<PedLook> FindPedLook(const std::uint8_t* image, std::size_t size, std::uintptr_t base, std::string& why) {
    std::vector<PedLook> found;
    for (const std::size_t i : Matches(image, size, {0x68, 0xD0, 0xFF, 0x00, 0x00, 0x68, -1, -1, -1, -1, 0x50, 0x6A, 0x00, 0x68,
                                                     -1, -1, -1, -1, 0x8D, 0x8E, -1, -1, -1, -1, 0xE8, -1, -1, -1, -1})) {
        std::size_t start = i;
        while (start > 2 && i - start < 0x200 && !(image[start - 1] == 0xCC && image[start - 2] == 0xCC)) --start;
        if (start <= 2 || i - start >= 0x200 || (base + start) % 16 != 0) continue;
        PedLook p;
        p.function = base + start;
        p.look = base + i + 29 + static_cast<std::uintptr_t>(Rel32(image + i + 25));
        p.name = U32(image + i + 14);
        p.ik = U32(image + i + 20);
        if (!Offset(size, base, p.look, 1) || p.ik > 0x10000) continue;
        found.push_back(p);
    }
    if (found.size() != 2 || found[0].function != found[1].function || found[0].look != found[1].look ||
        found[0].ik != found[1].ik) {
        why = "the ped's head look calls match " + Count(found.size()) + ", not two in one function";
        return std::nullopt;
    }
    return found.front();
}

namespace {

// Where the function starting at `at` ends: just past its first ret (C3), ret n
// (C2 iw) or jmp rel32 (E9) that int3 padding follows, at most `most` bytes on;
// or nothing.
std::optional<std::size_t> FunctionEnd(const std::uint8_t* image, std::size_t size, std::size_t at, std::size_t most) {
    for (std::size_t i = at; i < at + most && i + 7 <= size; ++i) {
        if (image[i] == 0xC3 && image[i + 1] == 0xCC) return i + 1;
        if (image[i] == 0xC2 && image[i + 3] == 0xCC) return i + 3;
        if (image[i] == 0xE9 && image[i + 5] == 0xCC && image[i + 6] == 0xCC) return i + 5;
    }
    return std::nullopt;
}

// The 16-byte offsets o in the code from `from` to `to` with stores to
// [r + o], [r + o + 0x14], [r + o + 0x28], [r + o + 0x2c] and [r + o + 0x38]
// through one register r, each a movss [r + d], xmm (F3 0F 11), mov [r + d],
// r32 (89), mov dword [r + d], imm32 (C7 /0) or fst or fstp dword [r + d]
// (D9 /2, /3) with a disp32 and no SIB byte.
std::vector<std::uint32_t> PerspectiveEntries(const std::uint8_t* image, std::size_t from, std::size_t to) {
    std::vector<std::uint32_t> stores[8];
    for (std::size_t i = from; i + 6 <= to; ++i) {
        const std::uint8_t* p = image + i;
        std::size_t op = 0;
        int reg = -1;  // the reg field the store needs, or -1 for any
        if (p[0] == 0xF3 && p[1] == 0x0F && p[2] == 0x11) {
            op = 3;
        } else if (p[0] == 0x89) {
            op = 1;
        } else if (p[0] == 0xC7) {
            op = 1;
            reg = 0;
        } else if (p[0] == 0xD9 && (((p[1] >> 3) & 7) == 2 || ((p[1] >> 3) & 7) == 3)) {
            op = 1;
        } else {
            continue;
        }
        if (i + op + 5 > to) continue;
        const std::uint8_t modrm = p[op];
        if ((modrm >> 6) != 2 || (modrm & 7) == 4 || (reg >= 0 && ((modrm >> 3) & 7) != reg)) continue;
        stores[modrm & 7].push_back(U32(p + op + 1));
    }
    std::vector<std::uint32_t> found;
    for (const std::vector<std::uint32_t>& at : stores) {
        const auto has = [&](std::uint32_t d) { return std::find(at.begin(), at.end(), d) != at.end(); };
        for (const std::uint32_t o : at)
            if (o % 16 == 0 && o <= 0x10000 && has(o + 0x14) && has(o + 0x28) && has(o + 0x2c) && has(o + 0x38) &&
                std::find(found.begin(), found.end(), o) == found.end())
                found.push_back(o);
    }
    return found;
}

}  // namespace

std::optional<Perspective> FindPerspective(const std::uint8_t* image, std::size_t size, std::uintptr_t base,
                                           std::string& why) {
    std::vector<Perspective> found;
    std::vector<std::size_t> rebuilds;
    // movss xmm0, [esp + a]; movss [ecx + lens], xmm0 (F3 0F 10 44 24 a; F3 0F 11 81 d32), four times.
    for (const std::size_t i :
         Matches(image, size, {0xF3, 0x0F, 0x10, 0x44, 0x24, -1, 0xF3, 0x0F, 0x11, 0x81, -1, -1, -1, -1})) {
        const bool pushed = i >= 1 && image[i - 1] == 0x51;
        const std::size_t start = pushed ? i - 1 : i;
        const std::uint8_t first = pushed ? 8 : 4;
        const std::uint32_t lens = U32(image + i + 10);
        if (start == 0 || image[start - 1] != 0xCC || image[i + 5] != first || lens % 4 != 0 || lens > 0x10000 ||
            i + 4 * 14 + 16 > size)
            continue;
        bool shape = true;
        for (std::uint32_t k = 1; k < 4 && shape; ++k) {
            const std::uint8_t* p = image + i + 14 * k;
            shape = p[0] == 0xF3 && p[1] == 0x0F && p[2] == 0x10 && p[3] == 0x44 && p[4] == 0x24 && p[5] == first + 4 * k &&
                    p[6] == 0xF3 && p[7] == 0x0F && p[8] == 0x11 && p[9] == 0x81 && U32(p + 10) == lens + 4 * k;
        }
        // A byte flag set to 1, the call to the rebuild, then ret 0x10 (after pop ecx where it pushed).
        const std::uint8_t* t = image + i + 4 * 14;
        if (!shape || t[0] != 0xC6 || t[1] != 0x81 || t[6] != 0x01 || t[7] != 0xE8) continue;
        const std::uint8_t* r = t + 12 + (pushed ? 1 : 0);
        if ((pushed && t[12] != 0x59) || r[0] != 0xC2 || r[1] != 0x10 || r[2] != 0x00) continue;
        const auto rebuild = Offset(size, base, base + i + 4 * 14 + 12 + static_cast<std::uintptr_t>(Rel32(t + 8)), 1);
        if (!rebuild) continue;
        found.push_back({base + start, lens, 0});
        rebuilds.push_back(*rebuild);
    }
    if (found.size() != 1) {
        why = "the perspective setter's shape matches " + Count(found.size()) + ", not one";
        return std::nullopt;
    }
    const auto end = FunctionEnd(image, size, rebuilds.front(), 0x800);
    if (!end) {
        why = "the perspective setter's projection rebuild has no end the backend can find";
        return std::nullopt;
    }
    const std::vector<std::uint32_t> entries = PerspectiveEntries(image, rebuilds.front(), *end);
    if (entries.size() != 1) {
        why = "the perspective setter's projection rebuild writes a projection's perspective entries at " +
              Count(entries.size()) + ", not one";
        return std::nullopt;
    }
    found.front().projection = entries.front();
    return found.front();
}

std::optional<CameraTree> FindCameraTree(const std::uint8_t* image, std::size_t size, std::uintptr_t base,
                                         std::string& why) {
    const std::vector<std::size_t> found = ReticleGetters(image, size);
    if (found.size() != 1) {
        why = "the camera tree is read from the HUD's reticle point getter, whose shape matches " + Count(found.size()) +
              ", not one";
        return std::nullopt;
    }
    const std::size_t i = found.front();
    const CameraTree tree{U32(image + i + 2), base + i + 15 + static_cast<std::uintptr_t>(Rel32(image + i + 11))};
    if (!Offset(size, base, tree.root, 4) || !Offset(size, base, tree.find, 1)) {
        why = "the camera tree's root or search lies outside the game's image";
        return std::nullopt;
    }
    return tree;
}

std::optional<CameraLinks> FindCameraLinks(const std::uint8_t* image, std::size_t size, std::uintptr_t base,
                                           std::uintptr_t find, std::string& why) {
    const std::vector<std::size_t> found =
        Matches(image, size, {0x56, 0xE8, -1,   -1,   -1,   -1,   0x8B, 0xF0, -1,   -1,   -1,   -1,   -1,   -1,   -1,   -1,
                              -1,   -1,   -1,   -1,   -1,   -1,   0xF6, 0x86, -1,   -1,   -1,   -1,   0x04, -1,   -1,   -1,
                              -1,   -1,   -1,   -1,   -1,   -1,   -1,   -1,   -1,   -1,   -1,   -1,   -1,   -1,   -1,   -1,
                              -1,   -1,   -1,   -1,   0x8A, 0x86, -1,   -1,   -1,   -1,   0xA8, 0x08, -1,   -1,   0xA8, 0x02,
                              0x0F, 0x44, 0xFE, 0x8B, 0xB6, -1,   -1,   -1,   -1,   0x85, 0xF6, 0x75, -1});
    if (found.size() != 1) {
        why = "the camera's child update matches " + Count(found.size()) + ", not one";
        return std::nullopt;
    }
    const std::size_t i = found.front();
    CameraLinks links;
    links.flags = U32(image + i + 24);
    links.previousSibling = U32(image + i + 69);
    if (U32(image + i + 54) != links.flags) {
        why = "the camera's child update tests one flags byte and reads another";
        return std::nullopt;
    }
    const auto last = Offset(size, base, base + i + 6 + static_cast<std::uintptr_t>(Rel32(image + i + 2)), 32);
    const std::uint8_t* h = last ? image + *last : nullptr;
    if (!h || h[0] != 0x8B || h[1] != 0x81 || h[6] != 0x85 || h[7] != 0xC0 || h[8] != 0x74) {
        why = "the camera's last child helper does not start mov eax, [ecx + first child]; test eax, eax; jz";
        return std::nullopt;
    }
    links.firstChild = U32(h + 2);
    for (std::size_t k = 9; k + 8 <= 32 && !links.nextSibling; ++k)
        if (h[k] == 0x8B && h[k + 1] == 0x88 && h[k + 6] == 0x85 && h[k + 7] == 0xC9) links.nextSibling = U32(h + k + 2);
    if (!links.nextSibling) {
        why = "the camera's last child helper has no mov ecx, [eax + next sibling]; test ecx, ecx";
        return std::nullopt;
    }
    const auto f = Offset(size, base, find, 9);
    const std::uint8_t* s = f ? image + *f : nullptr;
    if (!s || s[0] != 0x56 || s[1] != 0x8B || s[2] != 0xF1 || s[3] != 0x57 || s[4] != 0x8B || s[5] != 0x06 ||
        s[6] != 0xFF || s[7] != 0x50) {
        why = "the camera tree's search does not start push esi; mov esi, ecx; push edi; mov eax, [esi]; call [eax + slot]";
        return std::nullopt;
    }
    links.typeSlot = s[8];
    return links;
}

std::optional<std::uintptr_t> FindBoneMatrix(const std::uint8_t* image, std::size_t size, std::uintptr_t base,
                                             std::uintptr_t handler, std::string& why) {
    const auto h = Offset(size, base, handler, 15);
    const std::uint8_t* p = h ? image + *h : nullptr;
    // GTA IV's handler pushes [esp + 4]; Max Payne 3's loads it into eax and pushes that.
    const bool iv = p && p[0] == 0xFF && p[1] == 0x74 && p[2] == 0x24 && p[3] == 0x04 && p[4] == 0x68 && p[9] == 0xE8;
    const bool mp3 = p && p[0] == 0x8B && p[1] == 0x44 && p[2] == 0x24 && p[3] == 0x04 && p[4] == 0x50 && p[5] == 0x68 &&
                     p[10] == 0xE8;
    if (!iv && !mp3) {
        why = "the bone position native's handler is neither GTA IV's push [esp + 4]; push impl; call nor Max Payne "
              "3's mov eax, [esp + 4]; push eax; push impl; call";
        return std::nullopt;
    }
    const auto impl = Offset(size, base, U32(p + (iv ? 5 : 6)), 0x80 + 16);
    if (!impl) {
        why = "the bone position native's implementation lies outside the game's image";
        return std::nullopt;
    }
    std::vector<std::uintptr_t> found;
    for (std::size_t k = *impl; k < *impl + 0x80; ++k) {
        const std::uint8_t* q = image + k;
        if (iv && q[0] == 0xFF && q[1] == 0x75 && q[2] == 0x0C && q[3] == 0x8D && q[4] == 0x4C && q[5] == 0x24 &&
            q[7] == 0x51 && q[8] == 0x8B && q[9] == 0xC8 && q[10] == 0xE8)
            found.push_back(base + k + 15 + static_cast<std::uintptr_t>(Rel32(q + 11)));
        if (mp3 && q[0] == 0x52 && q[1] == 0x8B && q[2] == 0xC8) {
            // push edx (the matrix, lea edx, [esp + d] after push ecx, the tag); mov ecx, eax (the ped);
            // a float argument stored on the way (movss [esp + d], xmm0) or not; call getter.
            const bool stores = q[3] == 0xF3 && q[4] == 0x0F && q[5] == 0x11 && q[7] == 0x24 && q[9] == 0xE8;
            const std::size_t call = q[3] == 0xE8 ? 3 : stores ? 9 : 0;
            bool pushedTag = false;
            for (std::size_t b = 5; b <= 16 && b <= k - *impl; ++b) {
                const std::uint8_t* t = q - b;
                pushedTag = pushedTag || (t[0] == 0x51 && t[1] == 0x8D && t[2] == 0x54 && t[3] == 0x24);
            }
            if (call && pushedTag) found.push_back(base + k + call + 5 + static_cast<std::uintptr_t>(Rel32(q + call + 1)));
        }
    }
    if (found.size() != 1) {
        why = "the bone position native's call to the ped's bone matrix getter matches " + Count(found.size()) + ", not one";
        return std::nullopt;
    }
    if (!Offset(size, base, found.front(), 1)) {
        why = "the ped's bone matrix getter lies outside the game's image";
        return std::nullopt;
    }
    return found.front();
}

std::optional<std::uint32_t> FindEntityMatrix(const std::uint8_t* image, std::size_t size, std::uintptr_t base,
                                              std::uintptr_t getter, std::string& why) {
    constexpr std::size_t kReach = 0x180;
    const auto g = Offset(size, base, getter, kReach + 9);
    if (!g) {
        why = "the ped's bone matrix getter lies outside the game's image";
        return std::nullopt;
    }
    std::vector<std::uint32_t> found;
    for (std::size_t k = *g; k < *g + kReach; ++k) {
        const std::uint8_t* q = image + k;
        if (q[0] == 0x8B && q[1] == 0x57 && q[2] < 0x80 && q[3] == 0x8B && q[4] == 0x4C && q[5] == 0x24 && q[6] == 0x08 &&
            q[7] == 0x8B && q[8] == 0x02)
            found.push_back(q[2]);
    }
    if (found.size() != 1) {
        why = "the bone matrix getter's copy of the ped's own matrix matches " + Count(found.size()) + ", not one";
        return std::nullopt;
    }
    return found.front();
}

std::optional<AimBlend> FindAimBlend(const std::uint8_t* image, std::size_t size, std::uintptr_t base,
                                     std::uintptr_t handler, std::string& why) {
    // The target of the call at `at` when its five bytes and `need` bytes there lie in the image.
    auto callee = [&](std::size_t at, std::size_t need) -> std::optional<std::size_t> {
        if (image[at] != 0xE8) return std::nullopt;
        return Offset(size, base, base + at + 5 + static_cast<std::uintptr_t>(Rel32(image + at + 1)), need);
    };
    const auto h = Offset(size, base, handler, 5);
    const auto test = h ? callee(*h, 18) : std::nullopt;
    const std::uint8_t* t = test ? image + *test : nullptr;
    if (!t || t[0] != 0x56 || t[6] != 0x8B || t[7] != 0xF0 || t[8] != 0x6A || t[9] != 0x00 || t[10] != 0x8B ||
        t[11] != 0xCE) {
        why = "the aim camera native's handler does not call a test that asks the camera manager";
        return std::nullopt;
    }
    const auto manager = callee(*test + 1, 6);
    const auto is = callee(*test + 12, 14);
    const std::uint8_t* m = manager ? image + *manager : nullptr;
    const std::uint8_t* i = is ? image + *is : nullptr;
    if (!m || m[0] != 0xB8 || m[5] != 0xC3 || !i || i[0] != 0x8B || i[1] != 0x44 || i[2] != 0x24 || i[3] != 0x04 ||
        i[6] != 0x50 || i[9] != 0xE8) {
        why = "the aim camera test does not read a static camera manager through its active camera";
        return std::nullopt;
    }
    const auto active = callee(*is + 9, 9);
    const std::uint8_t* a = active ? image + *active : nullptr;
    if (!a || a[0] != 0x56 || a[1] != 0x8B || a[2] != 0xF1 || a[3] != 0x8B || a[4] != 0x8E) {
        why = "the aim camera test does not read the manager's active camera";
        return std::nullopt;
    }
    AimBlend b{U32(m + 1), U32(a + 5), 0, 0};
    if (b.camera > 0x10000 || !Offset(size, base, b.manager, b.camera + 4)) {
        why = "the aim camera test's camera manager does not lie in the game's image";
        return std::nullopt;
    }
    std::vector<std::uint32_t> blends;
    std::size_t site = 0;
    // The step across, movss xmm0, [esi + blend] ... movss [esi + blend], xmm2, then the step down,
    // movss xmm0, [esi + blend] ... movss [esi + blend], xmm1.
    static constexpr std::uint8_t kLoad[] = {0xF3, 0x0F, 0x10, 0x86};
    static constexpr std::uint8_t kStoreAcross[] = {0xF3, 0x0F, 0x11, 0x96};
    static constexpr std::uint8_t kStoreDown[] = {0xF3, 0x0F, 0x11, 0x8E};
    for (std::size_t k = 0; k + 81 <= size; ++k) {
        const std::uint8_t* p = image + k;
        if (std::memcmp(p, kLoad, 4) != 0 || std::memcmp(p + 33, kStoreAcross, 4) != 0 ||
            std::memcmp(p + 45, kLoad, 4) != 0 || std::memcmp(p + 73, kStoreDown, 4) != 0)
            continue;
        const std::uint32_t at = U32(p + 4);
        if (U32(p + 37) != at || U32(p + 49) != at || U32(p + 77) != at) continue;
        blends.push_back(at);
        site = k;
    }
    if (blends.size() != 1) {
        why = "the aim camera's blend toward its aimed framing matches " + Count(blends.size()) + ", not one";
        return std::nullopt;
    }
    b.blend = blends.front();
    if (b.blend > 0x10000) {
        why = "the aim camera's blend offset is larger than any camera's";
        return std::nullopt;
    }
    const auto easer = FunctionStart(image, site, 0x400);
    const std::vector<std::size_t> calls =
        easer ? BranchesTo(image, size, base, base + *easer) : std::vector<std::size_t>{};
    if (calls.size() != 1 || image[calls.front()] != 0xE8) {
        why = "the aim camera's blend is not eased by a function with one caller";
        return std::nullopt;
    }
    const auto update = FunctionStart(image, calls.front(), 0x4000);
    const std::vector<std::size_t> slots =
        update ? Refs(image, size, static_cast<std::uint32_t>(base + *update)) : std::vector<std::size_t>{};
    if (slots.size() != 1) {
        why = "the function easing the aim camera's blend is not reached through one vtable slot";
        return std::nullopt;
    }
    // The vtable starts after its complete object locator.
    for (std::size_t j = slots.front(), n = 0; j >= 4 && n < 512; j -= 4, ++n) {
        if (IsLocator(image, size, base, U32(image + j - 4))) {
            b.vtable = base + j;
            return b;
        }
    }
    why = "the vtable holding the aim camera's update has no RTTI locator before it";
    return std::nullopt;
}

std::optional<InVehicle> FindInVehicle(const std::uint8_t* image, std::size_t size, std::uintptr_t base,
                                       std::uintptr_t handler, std::string& why) {
    const auto h = Offset(size, base, handler, 16);
    const std::uint8_t* p = h ? image + *h : nullptr;
    std::optional<InVehicle> v;
    if (p && p[5] == 0x8B && p[6] == 0x46 && p[7] == 0x08 && p[8] == 0xFF && p[9] == 0x30 && p[10] == 0xE8) {
        const auto impl = Offset(size, base, handler + 15 + static_cast<std::uintptr_t>(Rel32(p + 11)), 32);
        const std::uint8_t* q = impl ? image + *impl : nullptr;
        if (!q || q[10] != 0xE8 || q[15] != 0xF6 || q[16] != 0x80 || q[22] != 0x74 || q[24] != 0x83 || q[25] != 0xB8 ||
            q[30] != 0x00 || q[31] != 0x74) {
            why = "the in-vehicle native's implementation does not test a flag of the ped and then its vehicle";
            return std::nullopt;
        }
        v = InVehicle{U32(q + 17), q[21], U32(q + 26)};
    } else if (p && p[0] == 0x56 && p[1] == 0x8B && p[2] == 0x74 && p[3] == 0x24 && p[4] == 0x08 && p[5] == 0x8B &&
               p[6] == 0x46 && p[7] == 0x0C && p[8] == 0x8B && p[9] == 0x00 && p[10] == 0x50 && p[11] == 0xE8) {
        const auto impl = Offset(size, base, handler + 16 + static_cast<std::uintptr_t>(Rel32(p + 12)), 38);
        const std::uint8_t* q = impl ? image + *impl : nullptr;
        if (!q || q[5] != 0xE8 || q[10] != 0x8B || q[11] != 0xC8 || q[17] != 0x85 || q[18] != 0xC9 || q[19] != 0x74 ||
            q[21] != 0xF6 || q[22] != 0x81 || q[28] != 0x74 || q[30] != 0x83 || q[31] != 0xB9 || q[36] != 0x00 ||
            q[37] != 0x74) {
            why = "the in-vehicle native's implementation does not test a flag of the ped and then its vehicle";
            return std::nullopt;
        }
        v = InVehicle{U32(q + 23), q[27], U32(q + 32)};
    } else {
        why = "the in-vehicle native's handler is neither GTA IV's nor Max Payne 3's shape";
        return std::nullopt;
    }
    if (!v->mask || v->flags > 0x10000 || v->vehicle > 0x10000) {
        why = "the in-vehicle native reads offsets no ped has";
        return std::nullopt;
    }
    return v;
}

namespace {

// p.params, p.hit's size and instance and p.hitLevelIndex from the build of
// the Params in [from, push), `push` the push edx that hands them on (FindProbe).
bool ReadProbeBuild(const std::uint8_t* image, std::size_t size, std::size_t from, std::size_t push, Probe& p,
                    std::string& why) {
    const auto run = DecodeRange(image, size, from, push);
    const std::size_t n = run ? run->size() : 0;
    if (n < 2 || (*run)[n - 1].h.opcode != 0x8D || (*run)[n - 1].h.modrm_reg != 2 || (*run)[n - 2].h.opcode != 0x89 ||
        (*run)[n - 2].h.modrm_reg != 2 || !EspDisp((*run)[n - 1].h) || !EspDisp((*run)[n - 2].h)) {
        why = "Max Payne 3's line-of-sight test does not set the flags and take the Params' address before the call";
        return false;
    }
    const std::int32_t params = *EspDisp((*run)[n - 1].h);
    const auto inParams = [&](std::int32_t d, std::int32_t width) -> std::optional<std::uint32_t> {
        const std::int32_t o = d - params;
        if (o < 0 || o + width > static_cast<std::int32_t>(ProbeParams::kRoom)) return std::nullopt;
        return static_cast<std::uint32_t>(o);
    };
    ProbeParams& q = p.params;
    const auto flags = inParams(*EspDisp((*run)[n - 2].h), 4);
    // The three stores after the push, past it by 4.
    const auto after = [&](std::size_t at) {
        const auto h = Decode(image, size, at);
        const auto d = h ? EspDisp(*h) : std::nullopt;
        return d ? inParams(*d - 4, 4) : std::nullopt;
    };
    const auto types = after(push + 1), seven = after(push + 8), most = after(push + 16);
    std::optional<std::uint32_t> skips, skipCount, one, results;
    std::vector<std::uint32_t> floats;
    std::optional<std::int32_t> loopEnd, levelAt, instanceAt;
    std::optional<std::uint32_t> stride;
    std::vector<std::uint32_t> arrays;
    std::size_t floatsFrom = n;
    for (std::size_t k = 0; k < n; ++k) {
        const hde32s& h = (*run)[k].h;
        const auto d = EspDisp(h);
        // The loop copying the skipped instances into skips, indexed by eax, while eax is below skipCount.
        if (h.opcode == 0x89 && h.modrm_reg == 1 && h.modrm_mod == 2 && h.modrm_rm == 4 && h.sib_base == 4 &&
            h.sib_index == 0 && h.sib_scale == 2 && k + 3 < n && (*run)[k + 1].h.opcode == 0x40 &&
            (*run)[k + 2].h.opcode == 0x3B && (*run)[k + 2].h.modrm_reg == 0 && EspDisp((*run)[k + 2].h) &&
            (*run)[k + 3].h.opcode == 0x7C) {
            skips = inParams(static_cast<std::int32_t>(h.disp.disp32), 4);
            skipCount = inParams(*EspDisp((*run)[k + 2].h), 4);
        }
        // The loop clearing the hits: 0xffff to the level index word at l, 0 to the
        // instance at i and to the word at eax, eax stepped by the hit size to the end.
        if (h.opcode == 0xB9 && h.imm.imm32 == 0xFFFF && k + 7 < n) {
            const hde32s* r[8];
            for (int j = 0; j < 8; ++j) r[j] = &(*run)[k + j].h;
            if (r[1]->p_66 && r[1]->opcode == 0x89 && r[1]->modrm_reg == 1 && RegDisp8(*r[1], 0) && r[2]->opcode == 0x33 &&
                r[2]->modrm == 0xC9 && r[3]->opcode == 0xC7 && RegDisp8(*r[3], 0) && r[3]->imm.imm32 == 0 &&
                r[4]->p_66 && r[4]->opcode == 0x89 && r[4]->modrm == 0x08 && r[5]->opcode == 0x83 && r[5]->modrm == 0xE8 &&
                static_cast<std::int8_t>(r[5]->imm.imm8) < 0 && r[6]->opcode == 0x3D && r[7]->opcode == 0x7C) {
                levelAt = *RegDisp8(*r[1], 0);
                instanceAt = *RegDisp8(*r[3], 0);
                stride = static_cast<std::uint32_t>(-static_cast<std::int8_t>(r[5]->imm.imm8));
                loopEnd = static_cast<std::int32_t>(r[6]->imm.imm32);
                floatsFrom = k + 8;
            }
        }
        if (!d || k < floatsFrom) continue;
        if (IsSse(h, 0x11)) {
            if (const auto o = inParams(*d, 4)) floats.push_back(*o);
        } else if (h.opcode == 0x88) {
            if (const auto o = inParams(*d, 1)) {
                if (one) {
                    why = "Max Payne 3's line-of-sight test stores more than one byte into the Params";
                    return false;
                }
                one = o;
            }
        } else if (h.opcode == 0xC7 && h.modrm_reg == 0 && loopEnd) {
            const std::uint32_t array = h.imm.imm32, end = static_cast<std::uint32_t>(*loopEnd);
            if (array < end && (end - array) / *stride == static_cast<std::uint32_t>(p.most)) {
                arrays.push_back((end - array) % *stride);
                results = inParams(*d, 4);
            }
        }
    }
    std::sort(floats.begin(), floats.end());
    bool segment = floats.size() == 8;
    for (std::size_t k = 0; segment && k < 8; ++k) segment = floats[k] == floats[0] + 4 * k;
    if (!flags || !types || !seven || !most || !skips || !skipCount || !one || arrays.size() != 1 || !results || !segment) {
        why = "Max Payne 3's line-of-sight test does not build its Params in the shape read";
        return false;
    }
    const std::int32_t into = static_cast<std::int32_t>(arrays.front());
    const std::int32_t instance = into + *instanceAt, level = into + *levelAt;
    if (*stride % 16 != 0 || *stride > HitLayout::kMostSize || instance < 0 || instance + 4 > static_cast<std::int32_t>(*stride) ||
        level < 0 || level + 2 > static_cast<std::int32_t>(*stride)) {
        why = "Max Payne 3's probe hits do not read as " + std::to_string(*stride) + " bytes holding an instance and a level index";
        return false;
    }
    q = {*results, *skips, *skipCount, *flags, *types, *seven, *most, floats[0], floats[0] + 0x10, *one};
    p.hit = {*stride, static_cast<std::uint32_t>(instance), 0};
    p.hitLevelIndex = static_cast<std::uint32_t>(level);
    return true;
}

}  // namespace

std::optional<std::uint32_t> FindProbeHitPosition(const std::uint8_t* image, std::size_t size, std::uintptr_t base,
                                                  const Probe& probe, std::string& why) {
    std::vector<std::uintptr_t> fns;
    for (const std::size_t call : BranchesTo(image, size, base, probe.core)) {
        const auto start = image[call] == 0xE8 ? FunctionStart(image, call, 0x1000) : std::nullopt;
        if (start && std::find(fns.begin(), fns.end(), base + *start) == fns.end()) fns.push_back(base + *start);
    }
    std::vector<std::uint32_t> shown;
    for (const std::uintptr_t fn : fns) HitPositionsShown(image, size, base, fn, 1, probe.hit.size, shown);
    const auto position = OnePosition(shown, why);
    if (!position) why = "Max Payne 3's probe hit position: " + why;
    return position;
}

std::optional<Probe> FindProbe(const std::uint8_t* image, std::size_t size, std::uintptr_t base, std::string& why) {
    std::vector<Probe> found;
    std::string buildWhy;
    for (const std::size_t i : Matches(image, size, {0x52, 0x89, 0xB4, 0x24, -1, -1, -1, -1, 0xC6, 0x84, 0x24, -1, -1, -1, -1,
                                                     0x07, 0xC7, 0x84, 0x24, -1, -1, -1, -1, -1, -1, -1, -1, 0xE8})) {
        const auto start = FunctionStart(image, i, 0x400);
        if (!start || i + 32 > size) continue;
        for (std::size_t k = *start; k + 60 <= i; ++k) {
            const std::uint8_t* q = image + k;
            // mov eax, [ecx + kind]; shr eax, shift; and eax, mask; cmp eax, pedKind; jne;
            // test dl, ragdollFlags; ... mov eax, [ecx + pedInst]; ... cmp eax, vehicleKind; jne other;
            // mov edx, [ecx]; mov eax, [edx + vehicleInst].
            static constexpr std::pair<int, std::uint8_t> kShape[] = {
                {0, 0x8B}, {1, 0x41}, {3, 0xC1}, {4, 0xE8}, {6, 0x83}, {7, 0xE0}, {9, 0x83}, {10, 0xF8}, {12, 0x75},
                {14, 0xF6}, {15, 0xC2}, {35, 0x8B}, {36, 0x81}, {47, 0x83}, {48, 0xF8}, {50, 0x75}, {52, 0x8B},
                {53, 0x11}, {54, 0x8B}, {55, 0x82}};
            bool match = true;
            for (const auto& [at, byte] : kShape) match = match && q[at] == byte;
            if (!match) continue;
            // The jne past the vehicle lands on mov ecx, [ecx + entityInst], ahead of it.
            if (q[51] >= 0x80) continue;
            const std::size_t other = k + 52 + static_cast<std::int8_t>(q[51]);
            if (other + 3 > i || image[other] != 0x8B || image[other + 1] != 0x49) continue;
            // Displacements and imm8 operands of 0x80 and over sign-extend.
            if (q[2] >= 0x80 || q[8] >= 0x80 || q[11] >= 0x80 || q[49] >= 0x80 || image[other + 2] >= 0x80) continue;
            Probe p;
            p.core = base + i + 32 + static_cast<std::uintptr_t>(Rel32(image + i + 28));
            p.most = static_cast<int>(U32(image + i + 23));
            p.kind = q[2];
            p.kindShift = q[5];
            p.kindMask = q[8];
            p.pedKind = q[11];
            p.vehicleKind = q[49];
            p.ragdollFlags = q[16];
            p.pedInst = U32(q + 37);
            p.vehicleInst = U32(q + 56);
            p.entityInst = image[other + 2];
            const auto core = Offset(size, base, p.core, 3);
            if (!core || *core == 0 || image[*core - 1] != 0xCC || image[*core] != 0x55 || image[*core + 1] != 0x8B ||
                image[*core + 2] != 0xEC || p.most < 1 || p.most > Probe::kMostHits || p.pedKind == p.vehicleKind ||
                p.pedInst > 0x10000 || p.vehicleInst > 0x400)
                continue;
            if (ReadProbeBuild(image, size, *start, i, p, buildWhy)) found.push_back(p);
        }
    }
    if (found.size() != 1) {
        why = "Max Payne 3's world probe's shape matches " + Count(found.size()) + ", not one";
        if (!buildWhy.empty()) why += " (" + buildWhy + ")";
        return std::nullopt;
    }
    return found.front();
}

std::optional<MoveTask> FindMoveTask(const std::uint8_t* image, std::size_t size, std::uintptr_t base,
                                     std::uintptr_t vtable, std::string& why) {
    constexpr std::size_t kSlots = 64, kUpdateReach = 0x80, kStrafeReach = 0x600;
    const auto calls = [&](std::size_t at) { return base + at + 5 + static_cast<std::uintptr_t>(Rel32(image + at + 1)); };
    MoveTask found;
    std::size_t strafe = 0, updates = 0;
    const auto table = Offset(size, base, vtable, kSlots * 4);
    for (std::size_t slot = 0; table && slot < kSlots; ++slot) {
        const auto f = Offset(size, base, U32(image + *table + slot * 4), kUpdateReach + 32);
        if (!f) break;
        for (std::size_t k = *f; k < *f + kUpdateReach; ++k) {
            const std::uint8_t* p = image + k;
            const bool shape = p[0] == 0x80 && p[1] == 0x7B && p[3] == 0x00 && p[4] == 0x75 && p[5] == 0x04 && p[6] == 0xC6 &&
                               p[7] == 0x43 && p[9] == 0x00 && p[10] == 0x80 && p[11] == 0x7B && p[12] == p[8] && p[13] == 0x00 &&
                               p[14] == 0xC6 && p[15] == 0x43 && p[16] == p[2] && p[17] == 0x00 && p[18] == 0x56 && p[19] == 0x8B &&
                               p[20] == 0xCB && p[21] == 0x74 && p[22] == 0x07 && p[23] == 0xE8 && p[28] == 0xEB && p[29] == 0x05 &&
                               p[30] == 0xE8;
            if (!shape) continue;
            ++updates;
            found.update = base + *f;
            found.asked = p[2];
            found.strafes = p[8];
            strafe = k + 23;
        }
    }
    if (updates != 1) {
        why = "the move task's vtable has " + Count(updates) + " with the update's two ways to move, not one";
        return std::nullopt;
    }
    const auto body = Offset(size, base, calls(strafe), kStrafeReach + 0x40);
    if (!body) {
        why = "the move task's strafe lies outside the game's image";
        return std::nullopt;
    }
    std::size_t thunks = 0, setters = 0, matrices = 0, ratios = 0, headings = 0;
    for (std::size_t k = *body; k < *body + kStrafeReach; ++k) {
        const std::uint8_t* p = image + k;
        if ((p[0] == 0xC3 && p[1] == 0xCC) || (p[0] == 0xC2 && p[2] == 0x00 && p[3] == 0xCC)) break;
        if (k < *body + 0x40 && p[0] == 0x6A && p[1] == 0x01 && p[2] == 0x8B && p[3] == 0xCF && p[4] == 0xE8) {
            const auto thunk = Offset(size, base, calls(k + 4), 11);
            if (thunk && image[*thunk] == 0x8B && image[*thunk + 1] == 0x89 && image[*thunk + 6] == 0xE9) {
                ++thunks;
                found.setStrafing = base + *thunk;
                found.blender = U32(image + *thunk + 2);
                const auto set = Offset(size, base, calls(*thunk + 6), 14);
                const std::uint8_t* s = set ? image + *set : nullptr;
                if (s && s[0] == 0x8A && s[1] == 0x44 && s[2] == 0x24 && s[3] == 0x04 && s[4] == 0x8B && s[5] == 0x51 &&
                    s[6] < 0x80 && s[7] == 0x84 && s[8] == 0xC0 && s[9] == 0x74 && s[11] == 0xF6 && s[12] == 0xC2 && s[13] != 0) {
                    ++setters;
                    found.flags = s[6];
                    found.strafing = s[13];
                }
            }
        }
        if (p[0] == 0x8B && p[1] == 0x47 && p[2] < 0x80 && p[3] == 0xF3 && p[4] == 0x0F && p[5] == 0x10 && p[6] == 0x5C && p[7] == 0x24 &&
            p[9] == 0xF3 && p[10] == 0x0F && p[11] == 0x10 && p[12] == 0x00 && p[13] == 0xF3 && p[14] == 0x0F && p[15] == 0x59 &&
            p[16] == 0x44 && p[17] == 0x24) {
            ++matrices;
            found.matrix = p[2];
        }
        if (p[0] != 0xE8) continue;
        const auto callee = Offset(size, base, calls(k), 0x40 + 32);
        if (!callee) continue;
        const std::uint8_t* c = image + *callee;
        if (c[0] == 0xF3 && c[1] == 0x0F && c[2] == 0x10 && c[3] == 0x44 && c[4] == 0x24 && c[5] == 0x04 && c[6] == 0xF3 &&
            c[7] == 0x0F && c[8] == 0x11 && c[9] == 0x81 && c[14] == 0xC2 && c[15] == 0x04 && c[16] == 0x00) {
            if (headings && found.desiredHeading != U32(c + 10)) {
                why = "the move task's strafe calls two float setters of the ped, and which is its desired heading is not known";
                return std::nullopt;
            }
            ++headings;
            found.desiredHeading = U32(c + 10);
        }
        for (std::size_t after = 5; after <= 0x30; ++after) {
            const std::uint8_t* t = p + after;
            if (!(t[0] == 0x0F && t[1] == 0x51 && t[2] == 0xC0 && t[3] == 0x0F && t[4] == 0x2F && t[5] == 0xC8 && t[6] == 0xF3 &&
                  t[7] == 0x0F && t[8] == 0x11 && t[9] == 0x40))
                continue;
            for (std::size_t j = 0; j < 0x40; ++j) {
                const std::uint8_t* q = c + j;
                if (q[0] == 0xF3 && q[1] == 0x0F && q[2] == 0x10 && q[3] == 0x44 && q[4] == 0x24 && q[5] == 0x08 && q[6] == 0x8B &&
                    q[7] == 0x01 && q[8] == 0xF3 && q[9] == 0x0F && q[10] == 0x11 && q[11] == 0x41 && q[13] == 0xF3 &&
                    q[14] == 0x0F && q[15] == 0x10 && q[16] == 0x44 && q[17] == 0x24 && q[18] == 0x04 && q[19] == 0xF3 &&
                    q[20] == 0x0F && q[21] == 0x11 && q[22] == 0x41 && q[24] == 0xFF && q[25] == 0x50) {
                    ++ratios;
                    found.ratio = t[10];
                    found.aside = q[12];
                    found.ahead = q[23];
                }
            }
        }
    }
    if (thunks != 1 || setters != 1 || matrices != 1 || ratios != 1 || headings == 0) {
        why = "the move task's strafe turns the blender's strafing on in " + Count(thunks) + " (the setter's shape in " +
              Count(setters) + "), reads the ped's matrix in " + Count(matrices) + ", hands the blender the two ratios in " +
              Count(ratios) + " and sets the ped's desired heading in " + Count(headings) +
              ", not one, one, one, one and at least one";
        return std::nullopt;
    }
    return found;
}

std::optional<FollowCamera> FindFollowCamera(const std::uint8_t* image, std::size_t size, std::uintptr_t base,
                                             std::uintptr_t vtable, std::string& why) {
    constexpr std::size_t kReach = 0x2000, kShape = 42;
    const auto table = Offset(size, base, vtable, 4);
    if (!table) {
        why = "the follow camera's vtable lies outside the game's image";
        return std::nullopt;
    }
    // The vtable ends at the first word that is not an address in the image
    // or is the next vtable's locator.
    std::vector<std::uintptr_t> functions;
    for (std::size_t at = *table; at + 4 <= size; at += 4) {
        const std::uintptr_t v = U32(image + at);
        if (!Offset(size, base, v, 1) || IsLocator(image, size, base, v)) break;
        if (std::find(functions.begin(), functions.end(), v) == functions.end()) functions.push_back(v);
    }
    FollowCamera found;
    std::size_t matches = 0;
    bool plain = false;
    for (const std::uintptr_t function : functions) {
        const std::size_t f = function - base;
        std::size_t shapes = 0;
        bool ends = false;
        for (std::size_t k = f; k < f + kReach && k + kShape <= size; ++k) {
            const std::uint8_t* p = image + k;
            // Another function of the vtable begins: this one has ended without the ret looked for.
            if (k != f && std::find(functions.begin(), functions.end(), base + k) != functions.end()) break;
            if (p[0] == 0xC3 && p[1] == 0xCC) {
                ends = true;
                break;
            }
            if (p[0] == 0xC2 && p[2] == 0x00 && p[3] == 0xCC) break;
            const bool shape = p[0] == 0xF3 && p[1] == 0x0F && p[2] == 0x5C && p[3] == 0x86 && p[8] == 0xF3 && p[9] == 0x0F &&
                               p[10] == 0x10 && p[11] == 0x94 && p[12] == 0x24 && p[17] == 0xF3 && p[18] == 0x0F && p[19] == 0x10 &&
                               p[20] == 0x8C && p[21] == 0x24 && p[26] == 0xF3 && p[27] == 0x0F && p[28] == 0x5C && p[29] == 0x96 &&
                               p[34] == 0xF3 && p[35] == 0x0F && p[36] == 0x5C && p[37] == 0x8E;
            if (!shape) continue;
            const std::uint32_t x = U32(p + 30);
            if (U32(p + 38) != x + 4 || U32(p + 4) != x + 8) continue;
            ++shapes;
            found.update = function;
            found.position = x;
        }
        if (!shapes) continue;
        matches += shapes;
        plain = ends;
    }
    if (matches == 1 && !plain) {
        why = "the follow camera's update does not end in a ret that takes nothing off the stack, so it is not the function "
              "this backend calls it as";
        return std::nullopt;
    }
    if (matches != 1) {
        why = "the follow camera's vtable has " + Count(matches) + " that take a direction from a remembered position, not one";
        return std::nullopt;
    }
    return found;
}

}  // namespace uht::rage::iv
