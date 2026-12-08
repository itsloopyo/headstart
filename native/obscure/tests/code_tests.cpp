// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <iterator>
#include <stdexcept>
#include <vector>

#include "check.h"
#include "code.h"
#include "discover.h"
#include "discover_match.h"

using namespace uht::obscure;

namespace {

// A hand-made image: a few functions in .text, a class's RTTI and vtable and
// three strings in .rdata, the type descriptor in .data.
struct Fake {
    std::vector<std::uint8_t> bytes = std::vector<std::uint8_t>(0x4000, 0);
    code::Image image;
    std::uintptr_t f0 = 0, f1 = 0, f2 = 0, f3 = 0, callInF0 = 0, callInF3 = 0, popInF0 = 0;
    std::uintptr_t vtable = 0, tga = 0, bmp = 0, hvi = 0;

    std::uintptr_t At(std::size_t offset) { return reinterpret_cast<std::uintptr_t>(bytes.data()) + offset; }
    void Put32(std::uintptr_t at, std::uint32_t v) { std::memcpy(reinterpret_cast<void*>(at), &v, 4); }

    std::uintptr_t cursor = 0;
    void Emit(std::initializer_list<std::uint8_t> b) {
        for (const std::uint8_t x : b) *reinterpret_cast<std::uint8_t*>(cursor++) = x;
    }
    void Emit32(std::uint32_t v) {
        Put32(cursor, v);
        cursor += 4;
    }
    void Call(std::uintptr_t target) {
        Emit({0xE8});  // call rel32
        Emit32(static_cast<std::uint32_t>(target - (cursor + 4)));
    }

    Fake() {
        image.base = At(0);
        image.text = {At(0x1000), At(0x1200)};
        image.rdata = {At(0x2000), At(0x2100)};
        image.data = {At(0x3000), At(0x3100)};
        std::memset(reinterpret_cast<void*>(image.text.begin), 0xCC, 0x200);

        const std::uintptr_t r = image.rdata.begin, d = image.data.begin;
        tga = r + 0x60, bmp = r + 0x64, hvi = r + 0x68;
        std::memcpy(reinterpret_cast<void*>(tga), "tga\0bmp\0hvi", 12);

        f0 = image.text.begin;
        f1 = f0 + 0x40;
        f2 = f0 + 0x60;
        f3 = f0 + 0x80;

        cursor = f0;
        Emit({0x55});                    // push ebp
        Emit({0x8B, 0xEC});              // mov ebp, esp
        Emit({0x57});                    // push edi
        Emit({0x8B, 0x7D, 0x0C});        // mov edi, [ebp + 0xC]
        Emit({0x83, 0xFF, 0x01});        // cmp edi, 1
        Emit({0x75, 0x00});              // jne +0
        for (const std::uintptr_t s : {tga, bmp, hvi}) {
            Emit({0x68});  // push imm32
            Emit32(static_cast<std::uint32_t>(s));
        }
        callInF0 = cursor;
        Call(f1);
        popInF0 = cursor;
        Emit({0x5F});  // pop edi
        Emit({0x5D});  // pop ebp
        Emit({0xC3});  // ret

        cursor = f1;
        Emit({0x8B, 0x4E, 0x10});  // mov ecx, [esi + 0x10]
        Emit({0xD9, 0x59, 0x2C});  // fstp dword [ecx + 0x2C]
        Emit({0xC3});              // ret

        cursor = f2;  // only ever called through the vtable
        Emit({0xB8});         // mov eax, imm32
        Emit32(0xAAAAAAABu);  // the immediate, 0xAAAAAAAB
        Emit({0xC3});         // ret

        cursor = f3;
        callInF3 = cursor;
        Call(f1);
        Call(f0);
        Emit({0xC3});  // ret

        // TypeDescriptor {type_info vtable, spare, name}.
        Put32(d, 0x1234);
        std::memcpy(reinterpret_cast<void*>(d + 8), ".?AVCThing@@", 13);
        // CompleteObjectLocator {0, offset 0, cd 0, type, hierarchy}, then the
        // vtable after a pointer to it.
        const std::uintptr_t col = r + 0x10;
        Put32(col + 12, static_cast<std::uint32_t>(d));
        Put32(r + 0x30, static_cast<std::uint32_t>(col));
        vtable = r + 0x34;
        Put32(vtable, static_cast<std::uint32_t>(f2));
        Put32(vtable + 4, static_cast<std::uint32_t>(f1));
    }
};

void DecodesTheOperands() {
    Fake f;
    const code::Insn load = code::Decode(f.f0 + 4).value();
    CHECK(load.opcode == 0x8B && load.reg == code::kEdi && load.base == code::kEbp && load.index == -1 && load.disp == 0xC);
    const code::Insn cmp = code::Decode(f.f0 + 7).value();
    CHECK(cmp.opcode == 0x83 && cmp.reg == 7 && cmp.mod == 3 && cmp.rm == code::kEdi && cmp.has_imm && found::match::Imm32(cmp) == 1);
    const code::Insn push = code::Decode(f.f0 + 12).value();
    CHECK(push.opcode == 0x68 && push.has_imm && found::match::Imm32(push) == static_cast<std::uint32_t>(f.tga));
    const code::Insn call = code::Decode(f.callInF0).value();
    CHECK(code::Call(call) && call.target == f.f1 && call.len == 5);
    const code::Insn fstp = code::Decode(f.f1 + 3).value();
    CHECK(fstp.opcode == 0xD9 && fstp.reg == 3 && fstp.base == code::kEcx && fstp.disp == 0x2C);
}

// The immediates read as the old decoder read them: 83, 6A and 6B's byte
// sign-extended to 32 bits, a word under 66 zero-extended, an imm32 as it is.
void ReadsImmediatesAtTheirOldWidths() {
    std::uint8_t b[16] = {};
    const auto at = [&](std::initializer_list<std::uint8_t> bytes) {
        std::fill(std::begin(b), std::end(b), std::uint8_t{0x90});
        std::copy(bytes.begin(), bytes.end(), b);
        return code::Decode(reinterpret_cast<std::uintptr_t>(b)).value();
    };
    // cmp eax, -1 (83 /7 ib).
    CHECK(found::match::Imm32(at({0x83, 0xF8, 0xFF})) == 0xFFFFFFFFu);
    CHECK(found::match::CmpRegImm(at({0x83, 0xF8, 0xFF}), code::kEax));
    // push -128 (6A ib) and push 0x80000000 (68 id).
    CHECK(found::match::PushImm(at({0x6A, 0x80}), 0xFFFFFF80u));
    CHECK(found::match::PushImm(at({0x68, 0x00, 0x00, 0x00, 0x80}), 0x80000000u));
    // push word 0x8000 (66 68 iw) is 0x8000, not 0xFFFF8000.
    CHECK(found::match::PushImm(at({0x66, 0x68, 0x00, 0x80}), 0x8000u));
    CHECK(!found::match::PushImm(at({0x66, 0x68, 0x00, 0x80}), 0xFFFF8000u));
    // mov word [ecx], 0xFFFF (66 C7 01 iw) stores 0xFFFF.
    const code::Insn word = at({0x66, 0xC7, 0x01, 0xFF, 0xFF});
    CHECK(found::match::StoreImm(word) && found::match::Imm32(word) == 0xFFFFu);
    // mov dword [ecx], 0xBF800000 (-1.0f).
    const code::Insn dword = at({0xC7, 0x01, 0x00, 0x00, 0x80, 0xBF});
    CHECK(found::match::StoreImm(dword) && found::match::Imm32(dword) == 0xBF800000u);
    // mov ecx, 0x80000001 (B9 id) and cmp [ecx + 8], 0x90000000 (81 /7 id).
    CHECK(found::match::Imm32(at({0xB9, 0x01, 0x00, 0x00, 0x80})) == 0x80000001u);
    const code::Insn cmp = at({0x81, 0x79, 0x08, 0x00, 0x00, 0x00, 0x90});
    CHECK(found::match::CmpImm(cmp) && found::match::Imm32(cmp) == 0x90000000u);
    // imul eax, eax, 0x8000 under 66 (66 69 C0 iw) is the word as encoded.
    CHECK(found::match::Imm32(at({0x66, 0x69, 0xC0, 0x00, 0x80})) == 0x8000u);
    // test byte [esp + 8], 0x80 (F6 /0 ib) and ret 0x8000 (C2 iw) zero-extend.
    CHECK(at({0xF6, 0x44, 0x24, 0x08, 0x80}).imm_raw == 0x80);
    CHECK(at({0xC2, 0x00, 0x80}).imm_raw == 0x8000);
    // mov eax, [0x80001000] (A1 moffs32) is the address.
    CHECK(found::match::AbsLoad(at({0xA1, 0x00, 0x10, 0x00, 0x80})) == 0x80001000u);
    // mov eax, [bx + si] (67 8B 00): 16-bit addressing, which the decoder refuses.
    std::fill(std::begin(b), std::end(b), std::uint8_t{0x90});
    b[0] = 0x67, b[1] = 0x8B, b[2] = 0x00;
    CHECK(!code::Decode(reinterpret_cast<std::uintptr_t>(b)).has_value());
}

void IndexesCallsAndFunctions() {
    Fake f;
    const code::Code c(f.image);
    CHECK((c.CallsTo(f.f1) == std::vector<std::uintptr_t>{f.callInF0, f.callInF3}));
    CHECK(c.CallsTo(f.f2).empty());
    CHECK(c.FunctionOf(f.f1 + 3) == f.f1);
    // A function only a vtable reaches is still a function.
    CHECK(c.FunctionOf(f.f2 + 5) == f.f2);
    CHECK(c.Body(f.f0).size() == 13);
    CHECK(code::Ret(c.Body(f.f0).back()));
    CHECK(c.Previous(f.popInF0).value().rva == f.callInF0);
    const auto before = c.Before(f.popInF0, 3);
    CHECK(before.size() == 3 && before[2].rva == f.callInF0 && before[1].opcode == 0x68);
}

void ReadsRttiAndStrings() {
    Fake f;
    const code::Code c(f.image);
    CHECK((c.Vtables(".?AVCThing@@") == std::vector<std::uintptr_t>{f.vtable}));
    CHECK(c.Vtables(".?AVCOther@@").empty());
    CHECK((c.Entries(f.vtable) == std::vector<std::uintptr_t>{f.f2, f.f1}));
    CHECK((c.Naming(0xAAAAAAABu) == std::vector<std::uintptr_t>{f.f2}));
    CHECK((c.Strings("bmp") == std::vector<std::uintptr_t>{f.bmp}));
    // "mp" is inside "bmp", not a string of its own.
    CHECK(c.Strings("mp").empty());
}

void FindsTheFileOpenByItsExtensions() {
    Fake f;
    const code::Code c(f.image);
    const found::Files files = found::FindFiles(c);
    CHECK(files.open == f.f0);
    CHECK(files.readMode == 1);
}

void APartWithNothingToFindThrows() {
    Fake f;
    const code::Code c(f.image);
    CHECK(uht::test::Throws([&] { found::FindItems(c); }));
    CHECK(uht::test::Throws([&] { found::FindCore(c); }));
    CHECK(uht::test::Throws([&] { found::Discover(c); }));
}

// A list's first node, a node's item and its link, read off its rewind and next.
void ReadsAListOffItsCursor() {
    Fake f;
    const std::uintptr_t rewind = f.f0 + 0xA0, next = f.f0 + 0xB0;
    f.cursor = rewind;
    f.Emit({0x8B, 0x41, 0x04});  // mov eax, [ecx + 4]
    f.Emit({0x89, 0x41, 0x0C});  // mov [ecx + 0xC], eax
    f.Emit({0xC3});              // ret
    f.cursor = next;
    f.Emit({0x8B, 0x41, 0x0C});  // mov eax, [ecx + 0xC]
    f.Emit({0x85, 0xC0});        // test eax, eax
    f.Emit({0x75, 0x01});        // jne more
    f.Emit({0xC3});              // ret
    f.Emit({0x8B, 0x50, 0x08});  // more: mov edx, [eax + 8]
    f.Emit({0x89, 0x51, 0x0C});  // mov [ecx + 0xC], edx
    f.Emit({0x8B, 0x40, 0x10});  // mov eax, [eax + 0x10]
    f.Emit({0xC3});              // ret
    const code::Code c(f.image);
    const found::match::ListLayout l = found::match::ReadList(c, rewind, next, "a list");
    CHECK(l.first == 4 && l.item == 0x10 && l.link == 8);
    bool threw = false;
    try {
        found::match::ReadList(c, rewind, f.f1, "a list");
    } catch (const std::runtime_error&) {
        threw = true;
    }
    CHECK(threw);
    struct Patch {
        std::uintptr_t at;
        std::uint8_t to;
    };
    const auto refused = [&](std::initializer_list<Patch> patches) {
        std::vector<std::uint8_t> was;
        for (const Patch& p : patches) {
            was.push_back(*reinterpret_cast<std::uint8_t*>(p.at));
            *reinterpret_cast<std::uint8_t*>(p.at) = p.to;
        }
        bool threw = false;
        try {
            found::match::ReadList(c, rewind, next, "a list");
        } catch (const std::runtime_error&) {
            threw = true;
        }
        std::size_t i = 0;
        for (const Patch& p : patches) *reinterpret_cast<std::uint8_t*>(p.at) = was[i++];
        return threw;
    };
    // The rewind moves a cursor the next does not read.
    CHECK(refused({{rewind + 5, 0x08}}));
    // mov ecx, [eax + 8]; mov [ecx + 0xC], ecx: the link would be stored into the node, not the list.
    CHECK(refused({{next + 9, 0x48}, {next + 12, 0x49}}));
    // ret N (C2): the walk is called with nothing on the stack.
    CHECK(refused({{rewind + 6, 0xC2}}));
    CHECK(found::match::ReadList(c, rewind, next, "a list").item == 0x10);
}

}  // namespace

int main() {
    uht::test::Run("DecodesTheOperands", [] { DecodesTheOperands(); });
    uht::test::Run("ReadsImmediatesAtTheirOldWidths", [] { ReadsImmediatesAtTheirOldWidths(); });
    uht::test::Run("IndexesCallsAndFunctions", [] { IndexesCallsAndFunctions(); });
    uht::test::Run("ReadsRttiAndStrings", [] { ReadsRttiAndStrings(); });
    uht::test::Run("FindsTheFileOpenByItsExtensions", [] { FindsTheFileOpenByItsExtensions(); });
    uht::test::Run("APartWithNothingToFindThrows", [] { APartWithNothingToFindThrows(); });
    uht::test::Run("ReadsAListOffItsCursor", [] { ReadsAListOffItsCursor(); });
    return uht::test::Tally();
}
