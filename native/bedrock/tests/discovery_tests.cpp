// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// The decoders that read struct layouts off the game's code, run over
// instructions assembled by hand, and the registry walk run over a registry
// built here.

#include <functional>
#include <exception>
#include <cstdio>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <iostream>
#include <vector>

#include "discovery/block_access.h"
#include "discovery/code_contract.h"
#include "discovery/entity_access.h"
#include "discovery/game_rules.h"
#include "discovery/hit_layout.h"
#include "discovery/layout_resolver.h"
#include "discovery/session_access.h"
#include "entity_walk.h"

namespace {

using namespace uht::bedrock::discovery;

int g_checks = 0;
int g_failures = 0;

void Check(bool condition, const char* name) {
    ++g_checks;
    if (condition) {
        std::cout << "  ok:   " << name << "\n";
    } else {
        std::cout << "  FAIL: " << name << "\n";
        ++g_failures;
    }
}

// What follows the call returning the rules in a read of rule 10 as a bool:
// rules of 0x118 bytes (0x118 / 8 = 35, inverse 0x8AF8AF8B) in a vector at
// +0x18, the type tag at +8 and the value at +4.
std::vector<unsigned char> BoolRuleRead() {
    return {
        0x48, 0x8B, 0x48, 0x18,                    // mov rcx, [rax+0x18]
        0x48, 0x8B, 0x50, 0x20,                    // mov rdx, [rax+0x20]
        0x48, 0x29, 0xCA,                          // sub rdx, rcx
        0x48, 0xC1, 0xEA, 0x03,                    // shr rdx, 3
        0x69, 0xD2, 0x8B, 0xAF, 0xF8, 0x8A,        // imul edx, edx, 0x8AF8AF8B
        0x83, 0xFA, 0x0B,                          // cmp edx, 11
        0x7C, 0x10,                                // jl missing
        0x80, 0xB9, 0xF8, 0x0A, 0x00, 0x00, 0x01,  // cmp byte [rcx+0xAF8], 1
        0x0F, 0xB6, 0x81, 0xF4, 0x0A, 0x00, 0x00,  // movzx eax, byte [rcx+0xAF4]
    };
}

void TestRuleRead() {
    std::vector<unsigned char> code = BoolRuleRead();
    const RuleRead read = DecodeRuleRead(code.data(), code.size());
    Check(read.Read && read.Vector == 0x18 && read.Stride == 0x118 && read.TypeAt == 8 && read.BoolType == 1 &&
              read.ValueAt == 4,
          "rules: a bool rule read gives the vector, the rule size, the tag and the value");

    code[23] = 0x0A;  // cmp edx, 10
    code[24] = 0x7E;  // jle: the count is checked against the index itself
    const RuleRead jle = DecodeRuleRead(code.data(), code.size());
    Check(jle.Read && jle.Stride == 0x118 && jle.TypeAt == 8 && jle.ValueAt == 4,
          "rules: a jle against 10 reads rule 10 too");

    code = BoolRuleRead();
    code[24] = 0x7E;  // jle against 11: rule 11, whose bytes the reads are not in
    Check(!DecodeRuleRead(code.data(), code.size()).Read, "rules: reads outside the bounded rule are not one");

    code = BoolRuleRead();
    code[17] = 0x8C;  // an even multiplier is no exact division
    Check(!DecodeRuleRead(code.data(), code.size()).Read, "rules: an even multiplier is not a rule count");

    code = BoolRuleRead();
    code[35] = 0x82;  // movzx eax, byte [rdx+...]: not the vector's begin
    Check(!DecodeRuleRead(code.data(), code.size()).Read, "rules: a value read off another register is not one");

    code = BoolRuleRead();
    code[29] = 0x0C;  // cmp byte [rcx+0xCF8]: outside rule 10
    Check(!DecodeRuleRead(code.data(), code.size()).Read, "rules: a tag outside the indexed rule is not one");
}

// What DecodeRuleNameLoop reads of a loop over the rules: the step register
// rbx loaded with the vector's begin, the step by 0x118, and the loop's first
// look at each rule's name, a std::string at +0x10 read as a string view: its
// capacity at string +0x18 against 0x10, the pointer at the string's start or
// the inline text there, and its length at string +0x10.
std::vector<unsigned char> NameLoop() {
    return {
        0x48, 0x8B, 0x5F, 0x18,                    // mov rbx, [rdi+0x18]
        0x48, 0x81, 0xC3, 0x18, 0x01, 0x00, 0x00,  // add rbx, 0x118
        0x48, 0x83, 0x7B, 0x28, 0x10,              // cmp qword [rbx+0x28], 0x10
        0x72, 0x06,                                // jb inline
        0x48, 0x8B, 0x43, 0x10,                    // mov rax, [rbx+0x10]
        0xEB, 0x04,                                // jmp join
        0x48, 0x8D, 0x43, 0x10,                    // inline: lea rax, [rbx+0x10]
        0x48, 0x8B, 0x4B, 0x20,                    // join: mov rcx, [rbx+0x20]
        0x48, 0x89, 0x45, 0xD0,                    // mov [rbp-0x30], rax
        0x48, 0x89, 0x4D, 0xD8,                    // mov [rbp-0x28], rcx
    };
}

void TestNameLoop() {
    std::vector<unsigned char> code = NameLoop();
    RuleName name;
    Check(DecodeRuleNameLoop(code.data(), code.size(), 0x18, 0x118, name) == NameRead::Read && name.At == 0x10 &&
              name.CapacityAt == 0x18 && name.InlineBelow == 0x10 && name.SizeAt == 0x10u,
          "rules: the name loop puts the name at +0x10, its length at +0x10, its capacity at +0x18, inline below 16");
    Check(DecodeRuleNameLoop(code.data(), code.size(), 0x20, 0x118, name) == NameRead::None,
          "rules: a loop that does not start at the vector's begin is not it");
    Check(DecodeRuleNameLoop(code.data(), code.size(), 0x18, 0x120, name) == NameRead::None,
          "rules: a loop stepping by another size is not it");

    code = NameLoop();
    code[16] = 0x0F;  // jb rel32 to the same place
    code[17] = 0x82;
    code.insert(code.begin() + 18, {0x06, 0x00, 0x00, 0x00});
    Check(DecodeRuleNameLoop(code.data(), code.size(), 0x18, 0x118, name) == NameRead::Read && name.At == 0x10 &&
              name.SizeAt == 0x10u,
          "rules: a jb rel32 to the inline text reads the same");

    code = NameLoop();
    code.resize(32);  // no string view after the length
    Check(DecodeRuleNameLoop(code.data(), code.size(), 0x18, 0x118, name) == NameRead::Read && name.At == 0x10 &&
              !name.SizeAt,
          "rules: a name read with no string view after it gives no length");

    code = NameLoop();
    code[39] = 0xE0;  // mov [rbp-0x20], rcx: not the view's second half
    Check(DecodeRuleNameLoop(code.data(), code.size(), 0x18, 0x118, name) == NameRead::Read && !name.SizeAt,
          "rules: a length not stored beside the text is not taken");

    code = NameLoop();
    code[27] = 0x18;  // lea rax, [rbx+0x18]: the inline text elsewhere than the pointer
    Check(DecodeRuleNameLoop(code.data(), code.size(), 0x18, 0x118, name) == NameRead::None,
          "rules: inline text and pointer in two places are not a std::string");

    code = NameLoop();
    code[16] = 0x73;  // jae: the inline path is the fall-through
    Check(DecodeRuleNameLoop(code.data(), code.size(), 0x18, 0x118, name) == NameRead::None,
          "rules: a capacity compare not followed by jb is not the string check");

    code = NameLoop();
    // A second string, at +0x40, read the same way at the top of the loop.
    code.insert(code.end(), {
                                0x48, 0x83, 0x7B, 0x58, 0x10,  // cmp qword [rbx+0x58], 0x10
                                0x72, 0x06,                    // jb inline
                                0x48, 0x8B, 0x43, 0x40,        // mov rax, [rbx+0x40]
                                0xEB, 0x04,                    // jmp join
                                0x48, 0x8D, 0x43, 0x40,        // inline: lea rax, [rbx+0x40]
                            });
    Check(DecodeRuleNameLoop(code.data(), code.size(), 0x18, 0x118, name) == NameRead::Conflicting,
          "rules: two strings at the top of the loop are refused");

    code = NameLoop();
    code.insert(code.begin() + 11, 0x40, 0x90);  // the string check far past the step
    Check(DecodeRuleNameLoop(code.data(), code.size(), 0x18, 0x118, name) == NameRead::None,
          "rules: a string looked at well past the step is not taken for the name");

    code = NameLoop();
    std::vector<unsigned char> late(code.begin() + 4, code.end());  // the begin loaded only after the step
    late.insert(late.end(), code.begin(), code.begin() + 4);
    Check(DecodeRuleNameLoop(late.data(), late.size(), 0x18, 0x118, name) == NameRead::None,
          "rules: a step register loaded with the begin only after the step is not the loop");
}

// A call through slot 0x9F8 of the vtable of the object in rcx, then a read
// of what it returns. The slot load starts at 3.
std::vector<unsigned char> CountReadSite(std::initializer_list<unsigned char> after) {
    std::vector<unsigned char> code = {
        0x48, 0x8B, 0x01,                          // mov rax, [rcx]
        0x48, 0x8B, 0x80, 0xF8, 0x09, 0x00, 0x00,  // mov rax, [rax+0x9F8]
        0x48, 0x89, 0xF9,                          // mov rcx, rdi
        0xFF, 0x15, 0x00, 0x00, 0x00, 0x00,        // call [rip+guard]
    };
    code.insert(code.end(), after);
    return code;
}

void TestCountRead() {
    std::vector<unsigned char> code = CountReadSite({0x48, 0x83, 0x78, 0x10, 0x00});  // cmp qword [rax+0x10], 0
    auto read = DecodeCountRead(code.data(), code.size(), 3);
    Check(read && read->Slot == 0x9F8 && read->Field == 0x10, "count: an empty() check reads the count");

    code = CountReadSite({0x90, 0x8B, 0x40, 0x10});  // nop; mov eax, [rax+0x10]
    read = DecodeCountRead(code.data(), code.size(), 3);
    Check(read && read->Slot == 0x9F8 && read->Field == 0x10, "count: a size() narrowed to an int reads the count");

    code = CountReadSite({0x44, 0x8B, 0x40, 0x10});  // mov r8d, [rax+0x10]
    read = DecodeCountRead(code.data(), code.size(), 3);
    Check(read && read->Field == 0x10, "count: a narrowing read into r8d reads the count");

    code = CountReadSite({0x48, 0x83, 0x78, 0x10, 0x00});
    code[0] = 0x49;  // mov rax, [r9]
    read = DecodeCountRead(code.data(), code.size(), 3);
    Check(read && read->Field == 0x10, "count: the vtable may come from r8-r15");

    code = CountReadSite({0x48, 0x8B, 0x40, 0x10});  // mov rax, [rax+0x10]: a pointer as likely as a count
    Check(!DecodeCountRead(code.data(), code.size(), 3), "count: a 64-bit load is not taken for a count");

    code = CountReadSite({0x41, 0x8B, 0x40, 0x10});  // mov eax, [r8+0x10]
    Check(!DecodeCountRead(code.data(), code.size(), 3), "count: a read off another register is not one");

    code = CountReadSite({0x48, 0x83, 0x78, 0x10, 0x01});  // cmp qword [rax+0x10], 1
    Check(!DecodeCountRead(code.data(), code.size(), 3), "count: a compare with other than 0 is not empty()");

    code = CountReadSite({0x48, 0x83, 0x78, 0x10, 0x00});
    code[2] = 0x41;  // mov rax, [rcx+disp8]: not a vtable load
    code.insert(code.begin() + 3, 0x08);
    Check(!DecodeCountRead(code.data(), code.size(), 4), "count: a slot load not straight after a vtable load is not one");

    code = CountReadSite({0x48, 0x83, 0x78, 0x10, 0x00});
    code.insert(code.begin() + 10, 12, 0x90);  // the call too far past the slot load
    Check(!DecodeCountRead(code.data(), code.size(), 3), "count: a call well past the slot load is not the getter's");
}

EntityLayout Walk() {
    EntityLayout walk;
    walk.Registry = 0x10;
    walk.Entity = 0x18;
    walk.Buckets = 0x48;
    walk.BucketsEnd = 0x50;
    walk.Pools = 0x68;
    walk.PoolsEnd = 0x70;
    walk.EntryShift = 5;
    walk.EntryHash = 8;
    walk.EntryPool = 0x10;
    walk.EntityMask = 0x3FFFF;
    walk.VersionMask = 0xFFFC0000;
    walk.LiveLimit = 0x3FFFE;
    walk.Sparse = 8;
    walk.SparseEnd = 0x10;
    walk.SparseShift = 11;
    walk.SparseMask = 0x7FF;
    walk.Packed = 0x50;
    walk.PackedShift = 4;
    walk.PackedPages = 0x3FF8;
    walk.PackedMask = 0x7F;
    return walk;
}

// What DecodeComponentStride reads of a lookup: the component hash 0x12345679
// as the pool entry compare's immediate, at offset 4, the packed page index
// taken from edx, the slot mask on edx, and the element scaled by `scale`.
std::vector<unsigned char> Lookup(std::initializer_list<unsigned char> scale) {
    std::vector<unsigned char> code = {
        0x81, 0x7C, 0x02, 0x08, 0x79, 0x56, 0x34, 0x12,  // cmp dword [rdx+rax+8], hash
        0x89, 0xD1,                                      // mov ecx, edx
        0xC1, 0xE9, 0x04,                                // shr ecx, 4
        0x81, 0xE1, 0xF8, 0x3F, 0x00, 0x00,              // and ecx, 0x3FF8
        0x83, 0xE2, 0x7F,                                // and edx, 0x7F
    };
    code.insert(code.end(), scale);
    code.resize(code.size() + 0x40, 0xCC);
    return code;
}

std::uint32_t Stride(const std::vector<unsigned char>& code, std::size_t hashAt = 4) {
    return DecodeComponentStride(code.data(), code.size(), hashAt, Walk());
}

std::vector<unsigned char> Inserted(std::vector<unsigned char> code, std::size_t at,
                                    std::initializer_list<unsigned char> bytes) {
    code.insert(code.begin() + static_cast<std::ptrdiff_t>(at), bytes);
    return code;
}

void TestComponentStride() {
    const std::vector<unsigned char> lookup = Lookup({0xC1, 0xE2, 0x04});  // shl edx, 4
    Check(Stride(lookup) == 16, "entity: shl by 4 is a 16-byte component");

    std::vector<unsigned char> code = Lookup({0xF3, 0x0F, 0x10, 0x04, 0xD0});  // movss xmm0, [rax+rdx*8]
    Check(Stride(code) == 8, "entity: an index scaled by 8 is 8 bytes");

    code = Lookup({0x48, 0x8B, 0x04, 0xD0});  // mov rax, [rax+rdx*8]
    Check(Stride(code) == 8, "entity: so is a pointer load scaled by 8");
    code.resize(code.size() - 0x40);
    Check(Stride(code) == 8, "entity: a lookup that ends with its function is read to its last byte");
    code.pop_back();
    Check(Stride(code) == 0, "entity: and one cut short is not read past its end");

    code = lookup;
    code[1] = 0x78;
    code.erase(code.begin() + 2);  // cmp dword [rax+8], hash
    Check(Stride(code, 3) == 16, "entity: an entry compare with no SIB anchors the lookup too");
    code = lookup;
    code[3] = 0x10;
    Check(Stride(code) == 0, "entity: a compare at another offset than the entry's hash anchors nothing");
    code = lookup;
    code[0] = 0x90;
    code[1] = 0x90;
    code[2] = 0x90;
    code[3] = 0xBA;  // mov edx, hash
    Check(Stride(code) == 0, "entity: a hash moved into a register anchors nothing");

    code = lookup;
    code[20] = 0xE0;  // and eax, 0x7F: not the slot the page came from
    Check(Stride(code) == 0, "entity: a mask on another register is no lookup");

    code = lookup;
    code[12] = 0x05;  // shr ecx, 5
    Check(Stride(code) == 0, "entity: a page by another shift is not this registry's");

    code = Lookup({0x8D, 0x14, 0xD0});  // lea edx, [rax+rdx*8]
    Check(Stride(code) == 0, "entity: a lea of the index is no element access");
    code = Lookup({0x8B, 0x04, 0xD2});  // mov eax, [rdx+rdx*8]
    Check(Stride(code) == 0, "entity: nor an operand with the index as its own base");
    code = Lookup({0xEB, 0x04, 0xD0});  // jmp +4
    Check(Stride(code) == 0, "entity: nor the operand of an instruction with no ModRM");

    code = {
        0x81, 0x7C, 0x02, 0x08, 0x79, 0x56, 0x34, 0x12,  // cmp dword [rdx+rax+8], hash
        0x89, 0xD0,                                      // mov eax, edx
        0xC1, 0xE8, 0x04,                                // shr eax, 4
        0x25, 0xF8, 0x3F, 0x00, 0x00,                    // and eax, 0x3FF8
        0x83, 0xE2, 0x7F,                                // and edx, 0x7F
        0xC1, 0xE2, 0x04,                                // shl edx, 4
    };
    code.resize(code.size() + 0x40, 0xCC);
    Check(Stride(code) == 16, "entity: a page in eax, masked by the short and, is read, its shr not taken for a call");

    code = lookup;
    code[8] = 0x44;
    code[9] = 0x89;
    code.insert(code.begin() + 10, 0xC1);  // mov ecx, r8d
    Check(Stride(code) == 0, "entity: a copy whose source turns on the byte before it is not read");

    // Another component's lookup after one this cannot read must not lend it its size.
    Check(Stride(Inserted(lookup, 8, {0x81, 0x7C, 0x02, 0x08, 0x0D, 0xF0, 0xAD, 0x0B})) == 0,  // cmp dword [rdx+rax+8], other
          "entity: an entry compare against another hash ends the lookup");
    Check(Stride(Inserted(lookup, 8, {0x81, 0x79, 0x08, 0x0D, 0xF0, 0xAD, 0x0B})) == 0,  // cmp dword [rcx+8], other
          "entity: so does one with no SIB");
    Check(Stride(Inserted(lookup, 8, {0x81, 0x7C, 0x02, 0x08, 0x79, 0x56, 0x34, 0x12})) == 16,  // cmp dword [rdx+rax+8], hash
          "entity: one against the same hash does not");
    Check(Stride(Inserted(lookup, 8, {0xBA, 0x0D, 0xF0, 0xAD, 0x0B,           // mov edx, other
                                      0xE8, 0x00, 0x00, 0x00, 0x00})) == 0,  // call
          "entity: nor does a call, the pool lookup of another component");
    Check(Stride(Inserted(lookup, 8, {0x48, 0x8B, 0xD3,                       // mov rdx, rbx
                                      0xE8, 0x00, 0x00, 0x00, 0x00})) == 0,  // call
          "entity: a call after a move ending in C1, D1 or D3 is still a call");
    Check(Stride(Inserted(lookup, 8, {0xFF, 0x15, 0x00, 0x00, 0x00, 0x00})) == 0,  // call [rip+0]
          "entity: and so is a call through a pointer");
    Check(Stride(Inserted(lookup, 8, {0x41, 0xFF, 0xD1})) == 0, "entity: or through a register");  // call r9
    Check(Stride(Inserted(lookup, 19, {0xE8, 0x00, 0x00, 0x00, 0x00})) == 0,  // call
          "entity: a call between the page and the slot mask ends the lookup too");
}

// What DecodeComponentStride reads of a lookup in the other form: the page masked in place and shifted down
// after, the element scaled by a lea and a shl. The registers are this test's.
std::vector<unsigned char> MaskedFirstLookup() {
    std::vector<unsigned char> code = {
        0x42, 0x81, 0x7C, 0x0B, 0x08, 0x79, 0x56, 0x34, 0x12,  // cmp dword [rbx+r9+8], hash
        0x89, 0xFE,                                            // mov esi, edi
        0x81, 0xE6, 0x80, 0xFF, 0x03, 0x00,                    // and esi, 0x3FF80
        0x90, 0x90,                                            // nop x2
        0xC1, 0xEE, 0x04,                                      // shr esi, 4
        0x83, 0xE7, 0x7F,                                      // and edi, 0x7F
        0x48, 0x8D, 0x0C, 0xFF,                                // lea rcx, [rdi+rdi*8]
        0xC1, 0xE1, 0x05,                                      // shl ecx, 5
    };
    code.resize(code.size() + 0x40, 0xCC);
    return code;
}

void TestCameraStride() {
    const std::vector<unsigned char> lookup = MaskedFirstLookup();
    Check(Stride(lookup, 5) == 0x120, "camera: a page masked first and a lea of 9 shifted by 5 is 0x120 bytes");

    std::vector<unsigned char> code = lookup;
    code.erase(code.begin() + 19, code.begin() + 22);
    Check(Stride(code, 5) == 0, "camera: a page masked in place and never shifted down is not read");

    code = lookup;
    code[30] = 0xE0;  // shl eax, 5: not the register the lea wrote
    Check(Stride(code, 5) == 0, "camera: a shl of another register than the lea's does not scale it");

    code = lookup;
    code[28] = 0x7F;  // lea rcx, [rdi+rdi*2]
    code[31] = 0x04;  // shl ecx, 4
    Check(Stride(code, 5) == 48, "camera: a lea of 3 shifted by 4 is 48 bytes");

    code = lookup;
    code.erase(code.begin() + 25, code.begin() + 32);
    code.insert(code.begin() + 25, {0x48, 0x69, 0xCF, 0x28, 0x01, 0x00, 0x00});  // imul rcx, rdi, 0x128
    Check(Stride(code, 5) == 0x128, "camera: an imul by 0x128 is 0x128 bytes");
    code[27] = 0xC8;  // imul rcx, rax, 0x128
    Check(Stride(code, 5) == 0, "camera: an imul of another register than the index does not scale it");
    code = lookup;
    code.erase(code.begin() + 25, code.begin() + 32);
    code.insert(code.begin() + 25, {0x48, 0x6B, 0xCF, 0x58});  // imul rcx, rdi, 0x58
    Check(Stride(code, 5) == 0x58, "camera: an imul by a byte is read too");

    Check(LooksUpElement(lookup.data(), lookup.size(), 5), "camera: a lookup through to the element is one");
    Check(!LooksUpElement(lookup.data(), 22, 5), "camera: one that stops before the index mask is not");
    Check(!LooksUpElement(lookup.data(), lookup.size(), 6), "camera: nor is anything but the compare's immediate");
    code = lookup;
    code[28] = 0xF8;  // lea rcx, [rax+rdi*8]
    Check(Stride(code, 5) == 0, "camera: a lea adding another register is not a multiple of the index");

    code = lookup;
    code[13] = 0x00;  // and esi, 0x3FF00
    Check(Stride(code, 5) == 0, "camera: a page mask that is neither form is not this registry's");
}

// The inlined HitResult(start, end) of a ray that hit nothing, with the end's
// copy, the start's copy and the ray's stores as DecodeMissedHit reads them.
std::vector<unsigned char> MissedHit() {
    std::vector<unsigned char> code = {
        0x41, 0x8B, 0x40, 0x08,                    // mov eax, [r8+8]
        0x89, 0x46, 0x08,                          // mov [rsi+8], eax
        0x49, 0x8B, 0x00,                          // mov rax, [r8]
        0x48, 0x89, 0x06,                          // mov [rsi], rax
        0x0F, 0x5C, 0xD0,                          // subps xmm2, xmm0
        0x0F, 0x13, 0x56, 0x0C,                    // movlps [rsi+0xC], xmm2
        0xF3, 0x0F, 0x11, 0x5E, 0x14,              // movss [rsi+0x14], xmm3
        0xC7, 0x46, 0x18, 0x03, 0x00, 0x00, 0x00,  // mov dword [rsi+0x18], 3
        0xC6, 0x46, 0x1C, 0x00,                    // mov byte [rsi+0x1C], 0
        0x48, 0xC7, 0x46, 0x20, 0, 0, 0, 0,        // mov qword [rsi+0x20], 0
        0xC7, 0x46, 0x28, 0, 0, 0, 0,              // mov dword [rsi+0x28], 0
        0x49, 0x8B, 0x01,                          // mov rax, [r9]
        0x48, 0x89, 0x46, 0x2C,                    // mov [rsi+0x2C], rax
        0x41, 0x8B, 0x41, 0x08,                    // mov eax, [r9+8]
        0x89, 0x46, 0x34,                          // mov [rsi+0x34], eax
    };
    return code;
}
constexpr std::size_t kMissedHitKindAt = 25;

// The same in another shape: the ray as three movss, out in rax, the start in
// rcx copied through edx and rcx, the end in r8 through ecx, and every field
// somewhere else.
std::vector<unsigned char> MissedHitElsewhere() {
    return {
        0x8B, 0x51, 0x08,                          // mov edx, [rcx+8]
        0x89, 0x50, 0x48,                          // mov [rax+0x48], edx
        0x48, 0x8B, 0x09,                          // mov rcx, [rcx]
        0x48, 0x89, 0x48, 0x40,                    // mov [rax+0x40], rcx
        0xF3, 0x0F, 0x11, 0x48, 0x50,              // movss [rax+0x50], xmm1
        0xF3, 0x0F, 0x11, 0x50, 0x54,              // movss [rax+0x54], xmm2
        0xF3, 0x0F, 0x11, 0x40, 0x58,              // movss [rax+0x58], xmm0
        0xC7, 0x40, 0x08, 0x05, 0x00, 0x00, 0x00,  // mov dword [rax+8], 5
        0xC6, 0x40, 0x0C, 0x00,                    // mov byte [rax+0xC], 0
        0x48, 0xC7, 0x40, 0x10, 0, 0, 0, 0,        // mov qword [rax+0x10], 0
        0xC7, 0x40, 0x18, 0, 0, 0, 0,              // mov dword [rax+0x18], 0
        0x49, 0x8B, 0x08,                          // mov rcx, [r8]
        0x48, 0x89, 0x48, 0x60,                    // mov [rax+0x60], rcx
        0x41, 0x8B, 0x48, 0x08,                    // mov ecx, [r8+8]
        0x89, 0x48, 0x68,                          // mov [rax+0x68], ecx
    };
}

void TestMissedHit() {
    std::vector<unsigned char> code = MissedHit();
    auto layout = DecodeMissedHit(code.data(), code.size(), kMissedHitKindAt);
    Check(layout && layout->Start == 0 && layout->Ray == 0xC && layout->Kind == 0x18 && layout->Block == 0x20 &&
              layout->Position == 0x2C && layout->Nothing == 3,
          "hit: a missed pick gives the start, ray, kind, block, position and the miss kind");
    Check(layout && layout->Bytes() == 0x38, "hit: the five fields run to the end of the position");

    code = MissedHitElsewhere();
    layout = DecodeMissedHit(code.data(), code.size(), 28);
    Check(layout && layout->Start == 0x40 && layout->Ray == 0x50 && layout->Kind == 8 && layout->Block == 0x10 &&
              layout->Position == 0x60 && layout->Nothing == 5,
          "hit: so does one with the ray stored a float at a time and every field elsewhere");

    code = MissedHit();
    Check(!DecodeMissedHit(code.data(), code.size(), kMissedHitKindAt + 1), "hit: only a kind store anchors a miss");
    code[53] = 0x00;  // mov rax, [r8] and mov eax, [r8+8]: the end read from the start's pointer
    code[60] = 0x40;
    Check(!DecodeMissedHit(code.data(), code.size(), kMissedHitKindAt),
          "hit: an end copied from the start's pointer is not a miss");
    code = MissedHit();
    code[35] = 0x01;  // mov byte [rsi+0x1C], 1
    Check(!DecodeMissedHit(code.data(), code.size(), kMissedHitKindAt), "hit: nor a face other than none");
    code = MissedHit();
    code[34] = 0x1D;  // mov byte [rsi+0x1D], 0
    Check(!DecodeMissedHit(code.data(), code.size(), kMissedHitKindAt), "hit: nor a face anywhere but after the kind");
    code = MissedHit();
    code[46] = 0x2C;  // mov dword [rsi+0x2C], 0: not the block's last four bytes
    Check(!DecodeMissedHit(code.data(), code.size(), kMissedHitKindAt), "hit: nor a block not cleared whole");
    code = MissedHit();
    code[24] = 0x18;  // movss [rsi+0x18], xmm3: a gap in the ray
    Check(!DecodeMissedHit(code.data(), code.size(), kMissedHitKindAt), "hit: nor a ray with a gap in it");
    code = MissedHit();
    code.insert(code.begin() + kMissedHitKindAt, {0x90});  // nop
    Check(!DecodeMissedHit(code.data(), code.size(), kMissedHitKindAt + 1),
          "hit: nor a ray whose stores stop short of the kind");
    code = MissedHit();
    code[12] = 0x46;  // mov [rsi+0x00], rax as mod 01: the start four bytes on
    code.insert(code.begin() + 13, {0x04});
    Check(!DecodeMissedHit(code.data(), code.size(), kMissedHitKindAt + 1),
          "hit: nor a start whose halves are not eight bytes apart");
    code = MissedHit();
    code.resize(code.size() - 1);
    Check(!DecodeMissedHit(code.data(), code.size(), kMissedHitKindAt), "hit: nor one cut short");
}

std::vector<unsigned char> KindUse() {
    return {
        0x48, 0x8B, 0x80, 0x78, 0x0A, 0x00, 0x00,  // mov rax, [rax+0xA78]
        0x90, 0x90, 0x90,                          // nop x3
        0xFF, 0x15, 0x00, 0x00, 0x00, 0x00,        // call [rip+guard]
        0x90,                                      // nop
        0xC7, 0x40, 0x18, 0x03, 0x00, 0x00, 0x00,  // mov dword [rax+0x18], 3
    };
}

std::vector<unsigned char> BlockUse() {
    return {
        0x48, 0x8B, 0x80, 0x78, 0x0A, 0x00, 0x00,  // mov rax, [rax+0xA78]
        0x90, 0x90, 0x90,                          // nop x3
        0xFF, 0x15, 0x00, 0x00, 0x00, 0x00,        // call [rip+guard]
        0x48, 0x8D, 0x50, 0x20,                    // lea rdx, [rax+0x20]
        0x48, 0x8B, 0x03,                          // mov rax, [rbx]
        0x48, 0x8B, 0x40, 0x10,                    // mov rax, [rax+0x10]
        0x48, 0x89, 0xD9,                          // mov rcx, rbx
        0xFF, 0x15, 0x00, 0x00, 0x00, 0x00,        // call [rip+guard]
        0x48, 0x8B, 0x40, 0x68,                    // mov rax, [rax+0x68]
    };
}

void TestHitUse() {
    std::vector<unsigned char> code = KindUse();
    auto use = DecodeHitUse(code.data(), code.size(), 0);
    Check(use && use->Slot == 0xA78 && use->Use == HitUse::What::Kind && use->Field == 0x18 && use->Value == 3,
          "hit: a getter's caller storing a kind gives the slot, the field and the value");
    code[2] = 0x40;  // mov rax, [rax+0x78]
    code.erase(code.begin() + 4, code.begin() + 7);
    use = DecodeHitUse(code.data(), code.size(), 0);
    Check(use && use->Slot == 0x78 && use->Field == 0x18, "hit: a slot within a disp8 is read too");

    code = BlockUse();
    use = DecodeHitUse(code.data(), code.size(), 0);
    Check(use && use->Slot == 0xA78 && use->Use == HitUse::What::Block && use->Field == 0x20 && use->Value == 0x68,
          "hit: a getter's caller looking its block up gives the block and where the Block is read");
    code[29] = 0xF9;  // mov rcx, rdi: not the object whose vtable was read
    Check(!DecodeHitUse(code.data(), code.size(), 0), "hit: a call on another object than the vtable's is no lookup");
    code = BlockUse();
    code[18] = 0x48;  // lea rcx, [rax+0x20]
    Check(!DecodeHitUse(code.data(), code.size(), 0), "hit: nor a block passed as another argument");
    code = BlockUse();
    code[39] = 0x00;  // mov rax, [rax+0]: the vtable, not a member
    Check(!DecodeHitUse(code.data(), code.size(), 0), "hit: nor a lookup whose result is read at +0");
    code = KindUse();
    code.insert(code.begin() + 10, {0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90});  // nop x9
    Check(!DecodeHitUse(code.data(), code.size(), 0), "hit: a call further than the window is not the getter's");

    HitEvidence evidence;
    HitLayout game;
    game.Start = 0;
    game.Ray = 0xC;
    game.Kind = 0x18;
    game.Block = 0x20;
    game.Position = 0x2C;
    game.Nothing = 3;
    evidence.Layout = game;
    evidence.Uses = {{0xA78, HitUse::What::Kind, 0x18, 3}, {0xA78, HitUse::What::Block, 0x20, 0x68},
                     {0x50, HitUse::What::Kind, 0x30, 9}};
    HitLayout confirmed;
    Check(ConfirmHitLayout(evidence, 0xA78, confirmed) && confirmed == game,
          "hit: the getter's callers clearing the kind and looking the block up confirm the layout");
    Check(!ConfirmHitLayout(evidence, 0x50, confirmed), "hit: another slot's callers confirm nothing");
    evidence.Uses.push_back({0xA78, HitUse::What::Kind, 0x1C, 3});
    Check(!ConfirmHitLayout(evidence, 0xA78, confirmed), "hit: a caller storing elsewhere refuses the layout");
    evidence.Uses.pop_back();
    evidence.Uses.push_back({0xA78, HitUse::What::Kind, 0x18, 2});
    Check(!ConfirmHitLayout(evidence, 0xA78, confirmed), "hit: so does one storing another kind");
    evidence.Uses.pop_back();
    evidence.Uses.erase(evidence.Uses.begin() + 1);
    Check(!ConfirmHitLayout(evidence, 0xA78, confirmed),
          "hit: and callers that never look the block up confirm nothing");

    std::uint32_t disp = 0;
    const unsigned char read[] = {0x90,                     // nop
                                  0x48, 0x8B, 0x40, 0x68};  // mov rax, [rax+0x68]
    Check(DecodeBlockRead(read, sizeof(read), 0, disp) && disp == 0x68, "block: a read of the returned Block");
    const unsigned char intoR8[] = {0x4C, 0x8B, 0x40, 0x68};  // mov r8, [rax+0x68]
    Check(DecodeBlockRead(intoR8, sizeof(intoR8), 0, disp) && disp == 0x68, "block: into any register");
    const unsigned char fromRcx[] = {0x48, 0x8B, 0x41, 0x68};  // mov rax, [rcx+0x68]
    Check(!DecodeBlockRead(fromRcx, sizeof(fromRcx), 0, disp), "block: not a read of another register");
    const unsigned char narrow[] = {0x8B, 0x40, 0x68, 0x90};  // mov eax, [rax+0x68]
    Check(!DecodeBlockRead(narrow, sizeof(narrow), 0, disp), "block: nor a 32-bit read");
}

// A .text of `bytes` at RVA 0.
ModuleImage TextImage(const std::vector<unsigned char>& bytes) {
    ModuleImage image;
    image.Base = bytes.data();
    image.TextRva = 0;
    image.TextSize = static_cast<std::uint32_t>(bytes.size());
    return image;
}

// The parts one after another, each followed by eight int3.
std::vector<unsigned char> Joined(std::initializer_list<std::vector<unsigned char>> parts) {
    std::vector<unsigned char> joined;
    for (const auto& part : parts) {
        joined.insert(joined.end(), part.begin(), part.end());
        joined.insert(joined.end(), 8, 0xCC);
    }
    return joined;
}

void TestHitEvidence() {
    std::vector<unsigned char> text = Joined({MissedHit(), KindUse(), MissedHit(), BlockUse()});
    HitEvidence evidence = ResolveHitEvidence(TextImage(text));
    Check(evidence.Layout && evidence.Layout->Kind == 0x18 && evidence.Layout->Nothing == 3 &&
              evidence.Uses.size() == 2,
          "hit evidence: two misses that agree give the layout, and both uses are kept");
    text = Joined({MissedHit(), MissedHitElsewhere(), KindUse()});
    evidence = ResolveHitEvidence(TextImage(text));
    Check(!evidence.Layout && evidence.Uses.size() == 1, "hit evidence: two misses laid out differently give none");
    text = Joined({KindUse()});
    Check(!ResolveHitEvidence(TextImage(text)).Layout, "hit evidence: no miss gives no layout");
}

// A call to getBlock at `getBlock` from `at` in `text`, then `after`.
void CallGetBlock(std::vector<unsigned char>& text, std::size_t at, std::uint32_t getBlock,
                  std::initializer_list<unsigned char> after) {
    const std::int32_t displacement = static_cast<std::int32_t>(getBlock) - static_cast<std::int32_t>(at + 5);
    text[at] = 0xE8;
    std::memcpy(text.data() + at + 1, &displacement, sizeof(displacement));
    std::size_t p = at + 5;
    for (const unsigned char b : after) text[p++] = b;
}

void TestBlockLegacy() {
    constexpr std::uint32_t kGetBlock = 0x100;
    std::vector<unsigned char> text(0x120, 0xCC);
    CallGetBlock(text, 0x00, kGetBlock, {0x48, 0x8B, 0x48, 0x68});        // mov rcx, [rax+0x68]
    CallGetBlock(text, 0x20, kGetBlock, {0x90,                     // nop
                                         0x4C, 0x8B, 0x40, 0x68});  // mov r8, [rax+0x68]
    CallGetBlock(text, 0x40, kGetBlock, {0x48, 0x89, 0xC1});              // mov rcx, rax: reads nothing
    HitEvidence hits;
    HitLayout game;
    game.Start = 0;
    game.Ray = 0xC;
    game.Kind = 0x18;
    game.Block = 0x20;
    game.Position = 0x2C;
    game.Nothing = 3;
    hits.Layout = game;
    hits.Uses = {{0xA78, HitUse::What::Kind, 0x18, 3}, {0xA78, HitUse::What::Block, 0x20, 0x68},
                 {0x50, HitUse::What::Block, 0x20, 0x70}};
    Check(FindBlockLegacy(TextImage(text), kGetBlock, hits) == 0x68,
          "block: getBlock's callers and the hit getter's block lookup agree, another getter's is not counted");

    hits.Uses[1].Value = 0x70;
    Check(FindBlockLegacy(TextImage(text), kGetBlock, hits) == 0,
          "block: a hit getter's block lookup reading elsewhere refuses it");
    hits.Uses.erase(hits.Uses.begin() + 1);
    Check(FindBlockLegacy(TextImage(text), kGetBlock, hits) == 0,
          "block: so does no hit getter's block lookup to check against");
    hits.Uses = {{0xA78, HitUse::What::Kind, 0x18, 3}, {0xA78, HitUse::What::Block, 0x20, 0x68}};
    hits.Layout.reset();
    Check(FindBlockLegacy(TextImage(text), kGetBlock, hits) == 0, "block: and so does no HitResult layout");

    hits.Layout = game;
    CallGetBlock(text, 0x60, kGetBlock, {0x48, 0x8B, 0x48, 0x70});  // mov rcx, [rax+0x70]
    Check(FindBlockLegacy(TextImage(text), kGetBlock, hits) == 0,
          "block: getBlock's callers reading the Block in two places refuse it");
}

// The level data getter as three compilers leave it, with this test's members:
// the reference at +0x80 and the data at +0x90.
std::optional<LevelDataRead> LevelData(const std::vector<unsigned char>& code) {
    return DecodeLevelData(code.data(), code.size());
}

void TestLevelData() {
    const LevelDataRead expected{0x80, 0x90};

    // A failed assert stores through a pointer it loads, and reloads the reference.
    const std::vector<unsigned char> loaded = {
        0x48, 0x8B, 0x81, 0x80, 0x00, 0x00, 0x00,  // 00 mov rax, [rcx+0x80]
        0x48, 0x85, 0xC0,                          // 07 test rax, rax
        0x74, 0x0D,                                // 0A je 19
        0x80, 0x38, 0x00,                          // 0C cmp byte [rax], 0
        0x74, 0x21,                                // 0F je 32
        0x48, 0x8B, 0x81, 0x90, 0x00, 0x00, 0x00,  // 11 mov rax, [rcx+0x90]
        0xC3,                                      // 18 ret
        0x48, 0x8B, 0x05, 0x00, 0x00, 0x00, 0x00,  // 19 mov rax, [rip]
        0xC7, 0x00, 0xDE, 0xC0, 0xAD, 0xDE,        // 20 mov dword [rax], 0xDEADC0DE
        0x48, 0x8B, 0x81, 0x80, 0x00, 0x00, 0x00,  // 26 mov rax, [rcx+0x80]
        0x80, 0x38, 0x00,                          // 2D cmp byte [rax], 0
        0x75, 0xDF,                                // 30 jne 11
        0x48, 0x8B, 0x05, 0x00, 0x00, 0x00, 0x00,  // 32 mov rax, [rip]
        0xC7, 0x00, 0xDE, 0xC0, 0xAD, 0xDE,        // 39 mov dword [rax], 0xDEADC0DE
        0x48, 0x8B, 0x81, 0x90, 0x00, 0x00, 0x00,  // 3F mov rax, [rcx+0x90]
        0xC3,                                      // 46 ret
    };
    Check(LevelData(loaded) == expected, "level data: read past asserts that store through a loaded pointer");

    const std::vector<unsigned char> trapped = {
        0x48, 0x8B, 0x81, 0x80, 0x00, 0x00, 0x00,                          // 00 mov rax, [rcx+0x80]
        0x48, 0x85, 0xC0,                                                  // 07 test rax, rax
        0x74, 0x0D,                                                        // 0A je 19
        0x80, 0x38, 0x00,                                                  // 0C cmp byte [rax], 0
        0x74, 0x18,                                                        // 0F je 29
        0x48, 0x8B, 0x81, 0x90, 0x00, 0x00, 0x00,                          // 11 mov rax, [rcx+0x90]
        0xC3,                                                              // 18 ret
        0xC7, 0x04, 0x25, 0x00, 0x00, 0x00, 0x00, 0xDE, 0xC0, 0xAD, 0xDE,  // 19 mov dword [0], 0xDEADC0DE
        0x80, 0x38, 0x00,                                                  // 24 cmp byte [rax], 0
        0x75, 0xE8,                                                        // 27 jne 11
        0xC7, 0x04, 0x25, 0x00, 0x00, 0x00, 0x00, 0xDE, 0xC0, 0xAD, 0xDE,  // 29 mov dword [0], 0xDEADC0DE
    };
    Check(LevelData(trapped) == expected, "level data: read past asserts that store to a null pointer");

    const std::vector<unsigned char> called = {
        0x56,                                            // 00 push rsi
        0x48, 0x83, 0xEC, 0x20,                          // 01 sub rsp, 0x20
        0x48, 0x89, 0xCE,                                // 05 mov rsi, rcx
        0x48, 0x83, 0xB9, 0x80, 0x00, 0x00, 0x00, 0x00,  // 08 cmp qword [rcx+0x80], 0
        0x75, 0x05,                                      // 10 jne 17
        0xE8, 0x00, 0x00, 0x00, 0x00,                    // 12 call
        0x48, 0x8B, 0x86, 0x80, 0x00, 0x00, 0x00,        // 17 mov rax, [rsi+0x80]
        0x80, 0x38, 0x00,                                // 1E cmp byte [rax], 0
        0x75, 0x05,                                      // 21 jne 28
        0xE8, 0x00, 0x00, 0x00, 0x00,                    // 23 call
        0x48, 0x8B, 0x86, 0x90, 0x00, 0x00, 0x00,        // 28 mov rax, [rsi+0x90]
        0x48, 0x83, 0xC4, 0x20,                          // 2F add rsp, 0x20
        0x5E,                                            // 33 pop rsi
        0xC3,                                            // 34 ret
    };
    Check(LevelData(called) == expected, "level data: read past asserts that call their handler");

    Check(!LevelData({0x48, 0x8B, 0x81, 0x90, 0x00, 0x00, 0x00, 0xC3}),  // mov rax, [rcx+0x90]; ret
          "level data: a getter that checks no reference is not it");
    std::vector<unsigned char> code = loaded;
    code[3] = 0x00;
    code[4] = 0x01;  // mov rax, [rcx+0x100]: the path past the first assert still checks +0x80
    Check(LevelData(code) == LevelDataRead{0x100, 0x90}, "level data: a path that fails an assert is not followed");
    code = trapped;
    code[0x0F] = 0x90;
    code[0x10] = 0x90;
    code[0x0A] = 0x74;
    code[0x0B] = 0x05;  // je 11: returns the data with the reference unchecked
    Check(!LevelData(code), "level data: a path that skips the check refuses it");
    Check(!LevelData({0x48, 0x8B, 0x81, 0x80, 0x00, 0x00, 0x00,  // mov rax, [rcx+0x80]
                      0x80, 0x38, 0x00,                          // cmp byte [rax], 0
                      0x48, 0x8B, 0x81, 0x90, 0x00, 0x00, 0x00,  // mov rax, [rcx+0x90]
                      0xC3}),                                    // ret
          "level data: a check nothing branches on is no check");
    code = loaded;
    code[0x0F] = 0x75;  // jne 32
    code[0x30] = 0x74;  // je 11
    Check(!LevelData(code), "level data: data returned while the byte is 0 is not it");
    code = loaded;
    code[0x11] = 0x49;  // mov rax, [r9+0x90]
    Check(!LevelData(code), "level data: data returned off another register than the level is not it");
    code = loaded;
    code[0x11] = 0xEB;
    code[0x12] = 0xED;  // jmp 00
    Check(!LevelData(code), "level data: a loop is not it");
    code = loaded;
    code.resize(0x18);
    Check(!LevelData(code), "level data: nor is code that is cut short");
}

// setupCamera's projection and the camera fields around it, with this test's
// own offsets: the component in rbx, the orientation at +0x38, the aspect ratio
// at +0x54, the field of view at +0x58 and the post-view transform at +0x64,
// and the client instance at renderer +0x1168. The component is never
// computed: nothing the layout is read from turns on how it is.
constexpr std::size_t kSetupHalfAt = 0x80;
std::vector<unsigned char> CameraSetupImage() {
    std::vector<unsigned char> code = {
        0x48, 0x89, 0xCE,                                      // 00 mov rsi, rcx
        0x48, 0x8B, 0x8E, 0x68, 0x11, 0x00, 0x00,              // 03 mov rcx, [rsi+0x1168]
        0xE8, 0x00, 0x00, 0x00, 0x00,                          // 0A call
        0xF3, 0x0F, 0x10, 0x63, 0x38,                          // 0F movss xmm4, [rbx+0x38]
        0xF3, 0x0F, 0x10, 0x4B, 0x3C,                          // 14 movss xmm1, [rbx+0x3C]
        0xF2, 0x0F, 0x10, 0x53, 0x40,                          // 19 movsd xmm2, [rbx+0x40]
        0x4C, 0x8D, 0x7B, 0x64,                                // 1E lea r15, [rbx+0x64]
        0x48, 0x8D, 0x47, 0x10,                                // 22 lea rax, [rdi+0x10]
        0xF3, 0x0F, 0x10, 0x7B, 0x54,                          // 26 movss xmm7, [rbx+0x54]
        0xF3, 0x0F, 0x10, 0x43, 0x58,                          // 2B movss xmm0, [rbx+0x58]
        0xF3, 0x0F, 0x59, 0x05, 0x48, 0x00, 0x00, 0x00,        // 30 mulss xmm0, [rip -> 80]
        0xFF, 0x15, 0x00, 0x00, 0x00, 0x00,                    // 38 call [rip]
        0xF3, 0x0F, 0x59, 0xF8,                                // 3E mulss xmm7, xmm0
        0xC3,                                                  // 42 ret
    };
    code.resize(kSetupHalfAt, 0xCC);
    const float half = 0.5f;
    const auto bytes = reinterpret_cast<const unsigned char*>(&half);
    code.insert(code.end(), bytes, bytes + sizeof(half));
    return code;
}

bool ReadSetup(const std::vector<unsigned char>& code, ResolvedLayout& out, std::uint32_t bytes = 0xA4) {
    static constexpr std::uint32_t kFunction[] = {0, kSetupHalfAt, 0};
    ModuleImage image = TextImage(code);
    image.TextSize = kSetupHalfAt;
    image.RdataRva = kSetupHalfAt;
    image.RdataSize = sizeof(float);
    image.Functions = kFunction;
    image.FunctionCount = 1;
    out = {};
    return ResolveLayout(image, 0, bytes, out);
}

void TestCameraLayout() {
    std::vector<unsigned char> code = CameraSetupImage();
    ResolvedLayout layout;
    Check(ReadSetup(code, layout) && layout.ClientInstance == 0x1168 && layout.Orientation == 0x38 &&
              layout.AspectRatio == 0x54 && layout.FieldOfView == 0x58 && layout.PostViewTransform == 0x64,
          "camera layout: every field is read through the register the projection reads its field of view from");

    code[kSetupHalfAt + 3] = 0x3E;  // 0.125
    Check(!ReadSetup(code, layout), "camera layout: a float that is not halved is no field of view");

    code = CameraSetupImage();
    code[0x29] = 0x7F;  // movss xmm7, [rdi+0x54]
    Check(!ReadSetup(code, layout), "camera layout: an aspect ratio off another register than the component refuses it");

    code = CameraSetupImage();
    code[0x24] = 0x43;  // lea rax, [rbx+0x10]
    Check(!ReadSetup(code, layout), "camera layout: so does a second camera field whose address is taken");

    code = CameraSetupImage();
    Check(!ReadSetup(code, layout, 0xA3), "camera layout: a transform that runs past the component refuses it");
    Check(ReadSetup(code, layout, 0), "camera layout: a component whose size was not read does not");
    code[0x21] = 0xF0;  // lea r15, [rbx-0x10]
    Check(!ReadSetup(code, layout, 0), "camera layout: a field before the component does");
    code = CameraSetupImage();
    code[0x02] = 0xCB;  // mov rbx, rcx
    code[0x05] = 0x8B;  // mov rcx, [rbx+0x1168]
    Check(!ReadSetup(code, layout), "camera layout: and so does a projection read off the renderer");
}

// An inline component lookup written by hand from what DecodeLookupWalk and
// DecodeComponentStride read, and nothing between. Every offset, mask and
// shift is this test's own:
// buckets at +0x38..+0x40, entries at +0x58..+0x60 of 32 bytes with the hash at
// +0xC and the pool at +0x18, a 20-bit entity, sparse pages at pool
// +0x20..+0x28 by id >> 12, packed pages at pool +0x48 of 64, and an 80-byte
// component.
constexpr std::size_t kCameraLookupBucketHashAt = 14;
constexpr std::size_t kCameraLookupHashAt = 35;
std::vector<unsigned char> CameraLookup(std::uint32_t hash = kCameraComponentHash) {
    std::vector<unsigned char> code = {
        0x48, 0x8B, 0x51, 0x38,                    // mov rdx, [rcx+0x38]
        0x4C, 0x8B, 0x41, 0x40,                    // mov r8, [rcx+0x40]
        0x49, 0x29, 0xD0,                          // sub r8, rdx
        0x41, 0x81, 0xE0, 0, 0, 0, 0,              // and r8d, hash
        0x4E, 0x8D, 0x0C, 0xC2,                    // lea r9, [rdx+r8*8]
        0x48, 0x8B, 0x51, 0x58,                    // mov rdx, [rcx+0x58]
        0x49, 0xC1, 0xE0, 0x05,                    // shl r8, 5
        0x42, 0x81, 0x7C, 0x02, 0x0C, 0, 0, 0, 0,  // cmp dword [rdx+r8+0xC], hash
        0x4C, 0x01, 0xC2,                          // add rdx, r8
        0x48, 0x39, 0x51, 0x60,                    // cmp [rcx+0x60], rdx
        0x48, 0x8B, 0x4A, 0x18,                    // mov rcx, [rdx+0x18]
        0x81, 0xE2, 0xFF, 0xFF, 0x0F, 0x00,        // and edx, 0xFFFFF
        0x41, 0xC1, 0xE8, 0x0C,                    // shr r8d, 12
        0x4C, 0x8B, 0x49, 0x20,                    // mov r9, [rcx+0x20]
        0x4C, 0x8B, 0x51, 0x28,                    // mov r10, [rcx+0x28]
        0x4D, 0x29, 0xCA,                          // sub r10, r9
        0x81, 0xE2, 0xFF, 0x0F, 0x00, 0x00,        // and edx, 0xFFF
        0x25, 0x00, 0x00, 0xF0, 0xFF,              // and eax, 0xFFF00000
        0x3D, 0xFE, 0xFF, 0x0F, 0x00,              // cmp eax, 0xFFFFE
        0x0F, 0x87, 0x00, 0x01, 0x00, 0x00,        // ja
        0x89, 0xD0,                                // mov eax, edx
        0x25, 0xC0, 0xFF, 0x0F, 0x00,              // and eax, 0xFFFC0
        0x48, 0x8B, 0x49, 0x48,                    // mov rcx, [rcx+0x48]
        0xC1, 0xE8, 0x03,                          // shr eax, 3
        0x83, 0xE2, 0x3F,                          // and edx, 0x3F
        0x48, 0x8D, 0x04, 0x92,                    // lea rax, [rdx+rdx*4]
        0xC1, 0xE0, 0x04,                          // shl eax, 4
    };
    std::memcpy(code.data() + kCameraLookupBucketHashAt, &hash, sizeof(hash));
    std::memcpy(code.data() + kCameraLookupHashAt, &hash, sizeof(hash));
    return code;
}

EntityLayout CameraLookupWalk() {
    EntityLayout walk;
    walk.Buckets = 0x38;
    walk.BucketsEnd = 0x40;
    walk.Pools = 0x58;
    walk.PoolsEnd = 0x60;
    walk.EntryShift = 5;
    walk.EntryHash = 0xC;
    walk.EntryPool = 0x18;
    walk.EntityMask = 0xFFFFF;
    walk.VersionMask = 0xFFF00000;
    walk.LiveLimit = 0xFFFFE;
    walk.Sparse = 0x20;
    walk.SparseEnd = 0x28;
    walk.SparseShift = 12;
    walk.SparseMask = 0xFFF;
    walk.Packed = 0x48;
    walk.PackedShift = 3;
    walk.PackedPages = 0x1FFF8;
    walk.PackedMask = 0x3F;
    return walk;
}

// Whether a decode of `code` refused with a reason that says `step`.
bool RefusedAt(const std::vector<unsigned char>& code, const char* step) {
    const char* why = nullptr;
    return !DecodeLookupWalk(code.data(), code.size(), kCameraLookupHashAt, why) && why != nullptr &&
           std::strstr(why, step) != nullptr;
}

void TestLookupWalk() {
    std::vector<unsigned char> code = CameraLookup();
    const char* why = nullptr;
    auto read = DecodeLookupWalk(code.data(), code.size(), kCameraLookupHashAt, why);
    Check(read && read->Walk == CameraLookupWalk() && read->Bytes == 80,
          "walk: every field of an inline lookup and the component's size are read off its instructions");
    Check(!DecodeLookupWalk(code.data(), code.size(), kCameraLookupBucketHashAt, why) && why == nullptr,
          "walk: the bucket's and of the hash is not an entry compare");

    code[83] = 0xFF;  // cmp eax, 0xFFFFF
    code[88] = 0x83;  // jae
    read = DecodeLookupWalk(code.data(), code.size(), kCameraLookupHashAt, why);
    Check(read && read->Walk == CameraLookupWalk() && read->Bytes == 80,
          "walk: cmp 0xFFFFF then jae is the same live limit as cmp 0xFFFFE then ja");
    struct Jump {
        std::uint32_t Limit;
        std::vector<unsigned char> Bytes;
        const char* Name;
    };
    const Jump jumps[] = {
        {0xFFFFF, {0x0F, 0x82, 0x00, 0x01, 0x00, 0x00}, "walk: cmp 0xFFFFF then jb reads the same live limit"},  // jb
        {0xFFFFE, {0x0F, 0x86, 0x00, 0x01, 0x00, 0x00}, "walk: and cmp 0xFFFFE then jbe"},                       // jbe
        {0xFFFFE,
         {0x77, 0x10,               // ja short
          0x90, 0x90, 0x90, 0x90},  // nop x4
         "walk: and cmp 0xFFFFE then a short ja"},
        {0xFFFFF,
         {0x73, 0x10,               // jae short
          0x90, 0x90, 0x90, 0x90},  // nop x4
         "walk: and cmp 0xFFFFF then a short jae"},
    };
    for (const Jump& jump : jumps) {
        code = CameraLookup();
        std::memcpy(code.data() + 83, &jump.Limit, sizeof(jump.Limit));
        std::copy(jump.Bytes.begin(), jump.Bytes.end(), code.begin() + 87);
        read = DecodeLookupWalk(code.data(), code.size(), kCameraLookupHashAt, why);
        Check(read && read->Walk == CameraLookupWalk() && read->Bytes == 80, jump.Name);
    }
    code = CameraLookup();
    code[88] = 0x84;  // je
    Check(RefusedAt(code, "live compare with its jump"), "walk: a live compare followed by any other jump refuses it");
    code = CameraLookup();
    std::memset(code.data() + 83, 0, 4);  // cmp eax, 0
    code[88] = 0x83;                      // jae: nothing is live
    Check(RefusedAt(code, "live compare with its jump"), "walk: and a jae on a compare against 0");

    code = CameraLookup();
    code[46] = 0x4C;  // mov r9, [rdx+0x18]: the pool loaded into another register
    Check(RefusedAt(code, "sparse pages and their end"),
          "walk: a pool load into another register than the pages are read from refuses it");
    code = CameraLookup();
    code[10] = 0xC8;  // sub r8, rcx: the bucket count is not the end less the array
    Check(RefusedAt(code, "bucket array and its end"),
          "walk: so does a bucket count that is not the array's end less its start");
    code = CameraLookup();
    code[kCameraLookupBucketHashAt] ^= 1;  // and r8d, another hash
    Check(RefusedAt(code, "no and of the bucket count"),
          "walk: and a bucket taken by another hash than the entry compare's");
    code = CameraLookup();
    code[80] = 0xE0;  // and eax, 0xFFE00000: not the entity mask's complement
    Check(RefusedAt(code, "entity mask with its complement"),
          "walk: and a version mask that is not the entity mask's complement");
    code = CameraLookup();
    code[70] = 0xEA;  // sub r10, r13: the sparse end less something else
    Check(RefusedAt(code, "sparse pages and their end"),
          "walk: and sparse pages whose count is not their end less their start");
    code = CameraLookup();
    code[109] = 0x1F;  // and edx, 0x1F: the packed index mask disagrees with the page index
    Check(RefusedAt(code, "does not read as the entity's bits"),
          "walk: and a packed index mask that the page index is not the bits above");

    EntityLayout head = CameraLookupWalk();
    head.Registry = 0x10;
    head.Entity = 0x18;
    Check(!RegistryDifference(head, CameraLookupWalk()),
          "walk: an actor getter's walk agrees with a lookup's that has no actor offsets");
    EntityLayout further = CameraLookupWalk();
    further.Buckets += 0x30;
    further.BucketsEnd += 0x30;
    further.Pools += 0x30;
    further.PoolsEnd += 0x30;
    Check(!RegistryDifference(head, further),
          "walk: and with one that holds the registry 0x30 bytes further into its object");
    further.Pools += 8;
    auto difference = RegistryDifference(head, further);
    Check(difference && std::strstr(difference->Field, "pool entries") != nullptr && difference->A == 0x20 &&
              difference->B == 0x28,
          "walk: pool entries moved against the bucket array are a disagreement, from the bucket array");
    head.PackedMask = 0x7F;
    difference = RegistryDifference(head, CameraLookupWalk());
    Check(difference && std::strcmp(difference->Field, "packed index mask") == 0 && difference->A == 0x7F &&
              difference->B == 0x3F,
          "walk: a disagreement names the field and both values");
}

// A CameraComponent lookup and an ActorOwnerComponent lookup, each a function of
// its own, then a stretch holding ActorHeadRotationComponent's hash that is no
// head yaw getter.
void TestCameraWithoutHeadGetter() {
    std::vector<unsigned char> text(0x300, 0xCC);
    const std::vector<unsigned char> camera = CameraLookup();
    const std::vector<unsigned char> owner = CameraLookup(kActorOwnerComponentHash);
    std::copy(camera.begin(), camera.end(), text.begin() + 0x8);
    std::copy(owner.begin(), owner.end(), text.begin() + 0xE8);
    std::memcpy(text.data() + 0x200, &kActorHeadRotationComponentHash, sizeof(kActorHeadRotationComponentHash));
    const std::uint32_t functions[] = {0, 0xE0, 0, 0xE0, 0x1C0, 0, 0x1C0, 0x300, 0};
    ModuleImage image = TextImage(text);
    image.Functions = functions;
    image.FunctionCount = 3;
    LookupRead read;
    Check(ReadCameraLookup(image, 0, read) && read.Walk == CameraLookupWalk() && read.Bytes == 80,
          "camera: the camera lookup alone gives the walk and CameraComponent's size");
    EntityAccess entities;
    ResolveEntityAccess(image, read, entities);
    Check(!entities.Walk && entities.HeadRotationBytes == 0 && !entities.HeadTurn(),
          "camera: with the head yaw getter unreadable, the head turn and the lean have no walk");
    Check(entities.OwnerBytes == 80 && entities.BlockSourceBytes == 0,
          "camera: other components' sizes are read with the camera's walk alone");

    EntityAccess unread;
    ResolveEntityAccess(image, std::nullopt, unread);
    Check(!unread.Walk && unread.OwnerBytes == 0 && !unread.HeadTurn(),
          "camera: with no camera lookup that reads, nothing is read through the registry");
}

// FNV-1a over `size` bytes of `code` with the masked bytes read as zero, as
// MatchesContract hashes them.
std::uint64_t ContractHash(const unsigned char* code, std::size_t size, std::initializer_list<CodeMask> masks) {
    std::uint64_t hash = 14695981039346656037ULL;
    for (std::size_t i = 0; i < size; ++i) {
        unsigned char value = code[i];
        for (const CodeMask& mask : masks) {
            if (i >= mask.Offset && i - mask.Offset < mask.Size) value = 0;
        }
        hash = (hash ^ value) * 1099511628211ULL;
    }
    return hash;
}

void TestFindUnique() {
    // A 12-byte function whose anchor, 0F BF, sits 4 bytes in, with bytes 8-11
    // masked, inside a .text that starts 0x10 into the buffer.
    const std::vector<unsigned char> function = {0x48, 0x89, 0x5C, 0x24, 0x0F, 0xBF, 0x49, 0x3A,
                                                 0x11, 0x22, 0x33, 0x44};
    static constexpr unsigned char kAnchor[] = {0x0F, 0xBF};
    const AnchoredContract contract{"test function", kAnchor, sizeof(kAnchor), 4,
                                    {12, ContractHash(function.data(), 12, {{8, 4}}), {{8, 4}}}};
    const auto image = [](const std::vector<unsigned char>& buffer) {
        ModuleImage out;
        out.Base = buffer.data();
        out.TextRva = 0x10;
        out.TextSize = static_cast<std::uint32_t>(buffer.size() - 0x10);
        return out;
    };
    std::vector<unsigned char> buffer(0x60, 0xCC);
    std::copy(function.begin(), function.end(), buffer.begin() + 0x20);
    auto found = FindUnique(image(buffer), contract);
    Check(found && *found == 0x20, "contract: the one match is found at its RVA");

    std::vector<unsigned char> masked = buffer;
    masked[0x20 + 9] = 0x99;
    found = FindUnique(image(masked), contract);
    Check(found && *found == 0x20, "contract: a masked byte may differ");

    std::vector<unsigned char> body = buffer;
    body[0x20 + 1] = 0x8B;
    Check(!FindUnique(image(body), contract), "contract: an anchor in another function's bytes is no match");

    std::vector<unsigned char> twice = buffer;
    std::copy(function.begin(), function.end(), twice.begin() + 0x40);
    Check(!FindUnique(image(twice), contract), "contract: two matches are none");

    std::vector<unsigned char> start(0x30, 0xCC);
    std::copy(function.begin(), function.end(), start.begin() + 0x10);
    found = FindUnique(image(start), contract);
    Check(found && *found == 0x10, "contract: a function at the start of .text is found");
    std::vector<unsigned char> cut(start.begin(), start.begin() + 0x10 + 11);
    Check(!FindUnique(image(cut), contract), "contract: nor one cut short by the end of .text");
}

void TestRegistryWalk() {
    const EntityLayout walk = Walk();
    constexpr std::uint32_t kHash = 0x12345679;
    constexpr std::uint32_t kOther = 0x0BADF00D;
    constexpr std::uint32_t kVersion = 1u << 18;
    constexpr std::uint32_t kId = 0x900;      // sparse page 1, slot 0x100
    constexpr std::uint32_t kPacked = 0x85;   // packed page 1, element 5

    static unsigned char elements[0x80 * 16];
    unsigned char* packedPages[2] = {nullptr, elements};
    static std::uint32_t sparsePage[0x800];
    sparsePage[kId & 0x7FF] = kVersion | kPacked;
    std::uint32_t* sparsePages[2] = {nullptr, sparsePage};

    alignas(8) unsigned char pool[0x60] = {};
    std::uint32_t** const sparseBegin = sparsePages;
    std::uint32_t** const sparseEnd = sparsePages + 2;
    unsigned char** const packed = packedPages;
    std::memcpy(pool + 8, &sparseBegin, sizeof(void*));
    std::memcpy(pool + 0x10, &sparseEnd, sizeof(void*));
    std::memcpy(pool + 0x50, &packed, sizeof(void*));

    // Bucket 1 leads to entry 1, another component's, which chains to entry 0.
    alignas(8) unsigned char entries[2 * 0x20] = {};
    const std::uint64_t end = ~0ULL, toFirst = 0;
    const unsigned char* const poolAt = pool;
    std::memcpy(entries + 0, &end, 8);
    std::memcpy(entries + 8, &kHash, 4);
    std::memcpy(entries + 0x10, &poolAt, sizeof(void*));
    std::memcpy(entries + 0x20, &toFirst, 8);
    std::memcpy(entries + 0x28, &kOther, 4);
    std::uint64_t buckets[2] = {end, 1};

    alignas(8) unsigned char registry[0x80] = {};
    const std::uint64_t* const bucketsBegin = buckets;
    const std::uint64_t* const bucketsEnd = buckets + 2;
    const unsigned char* const entriesBegin = entries;
    const unsigned char* const entriesEnd = entries + sizeof(entries);
    std::memcpy(registry + 0x48, &bucketsBegin, sizeof(void*));
    std::memcpy(registry + 0x50, &bucketsEnd, sizeof(void*));
    std::memcpy(registry + 0x68, &entriesBegin, sizeof(void*));
    std::memcpy(registry + 0x70, &entriesEnd, sizeof(void*));

    alignas(8) unsigned char actor[0x20] = {};
    const unsigned char* const registryAt = registry;
    const std::uint32_t entity = kVersion | kId;
    std::memcpy(actor + 0x10, &registryAt, sizeof(void*));
    std::memcpy(actor + 0x18, &entity, 4);

    using uht::bedrock::ecs::Component;
    Check(Component(walk, actor, kHash, 16) == elements + 5 * 16,
          "entity: the walk finds the element through the chained pool entry and both page tables");
    Check(Component(walk, actor, kHash, 8) == elements + 5 * 8, "entity: the element is scaled by the size given");
    Check(Component(walk, actor, 0x12345677, 16) == nullptr, "entity: a component the registry has no pool for is null");

    const std::uint32_t stale = (2u << 18) | kId;
    std::memcpy(actor + 0x18, &stale, 4);
    Check(Component(walk, actor, kHash, 16) == nullptr, "entity: an entity of another version is not live");
}

}  // namespace

// A test that throws counts as one check that failed, and the run goes on to the next.
void Run(const char* name, const std::function<void()>& test) {
    try {
        test();
    } catch (const std::exception& e) {
        ++g_checks;
        ++g_failures;
        std::printf("FAIL %s threw: %s\n", name, e.what());
    }
}

int main() {
    Run("TestRuleRead", [] { TestRuleRead(); });
    Run("TestNameLoop", [] { TestNameLoop(); });
    Run("TestCountRead", [] { TestCountRead(); });
    Run("TestComponentStride", [] { TestComponentStride(); });
    Run("TestCameraStride", [] { TestCameraStride(); });
    Run("TestMissedHit", [] { TestMissedHit(); });
    Run("TestHitUse", [] { TestHitUse(); });
    Run("TestHitEvidence", [] { TestHitEvidence(); });
    Run("TestBlockLegacy", [] { TestBlockLegacy(); });
    Run("TestLevelData", [] { TestLevelData(); });
    Run("TestCameraLayout", [] { TestCameraLayout(); });
    Run("TestLookupWalk", [] { TestLookupWalk(); });
    Run("TestCameraWithoutHeadGetter", [] { TestCameraWithoutHeadGetter(); });
    Run("TestRegistryWalk", [] { TestRegistryWalk(); });
    Run("TestFindUnique", [] { TestFindUnique(); });
    std::cout << "discovery: " << g_checks - g_failures << " of " << g_checks << " checks passed\n";
    return g_failures == 0 ? 0 : 1;
}
