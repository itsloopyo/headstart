// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <Windows.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "action.h"
#include "aim_hold.h"
#include "check.h"
#include "draw_view_find.h"
#include "dti.h"
#include "fps_find.h"
#include "status_find.h"
#include "fps_look.h"
#include "gui_reticle.h"
#include "head_turn_math.h"
#include "image.h"
#include "insn.h"
#include "lean_find.h"
#include "mem.h"
#include "mtf_math.h"
#include "profile.h"
#include "viewport.h"
#include "props.h"
#include "reticle_find.h"
#include "skeleton.h"
#include "state.h"

using namespace uht::mtf;
namespace rendering = ::cameraunlock::rendering;

namespace {

// A fake image: one block carved into code, read-only data and writable data,
// laid out the way the game's is.
struct Fake {
    std::uint8_t* base = nullptr;
    static constexpr std::size_t kCode = 0x0000, kRo = 0x4000, kRw = 0x8000, kSize = 0xC000;
    std::size_t codeUsed = 0, roUsed = 0, rwUsed = 0;
    // The DTI constructor once written, and whether it stores RE5's layout.
    std::uintptr_t dtiCtor = 0;
    bool re5Dti = false;
    // The table of type names once written.
    std::uintptr_t typeNames = 0;
    Fake() {
        base = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, kSize, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
        std::memset(base + kCode, 0xCC, kRo - kCode);
    }
    ~Fake() { VirtualFree(base, 0, MEM_RELEASE); }
    std::uintptr_t At(std::size_t off) const { return reinterpret_cast<std::uintptr_t>(base) + off; }
    image::Image Img() const {
        return image::Image(At(0), At(kSize), {{At(kCode), At(kRo)}}, {{At(kRo), At(kRw)}}, {{At(kRw), At(kSize)}});
    }
    std::uintptr_t NextCode() const { return At(kCode + codeUsed); }
    std::uintptr_t Code(const std::vector<std::uint8_t>& bytes) {
        const std::uintptr_t p = At(kCode + codeUsed);
        std::memcpy(base + kCode + codeUsed, bytes.data(), bytes.size());
        codeUsed += (bytes.size() + 15) & ~std::size_t{15};
        return p;
    }
    std::uintptr_t String(const char* s) {
        ++roUsed;  // a NUL before, as the game's strings have
        const std::uintptr_t p = At(kRo + roUsed);
        std::memcpy(base + kRo + roUsed, s, std::strlen(s) + 1);
        roUsed += (std::strlen(s) + 4) & ~std::size_t{3};
        return p;
    }
    std::uintptr_t Ro(const std::vector<std::uint32_t>& words) {
        roUsed = (roUsed + 3) & ~std::size_t{3};
        const std::uintptr_t p = At(kRo + roUsed);
        std::memcpy(base + kRo + roUsed, words.data(), words.size() * 4);
        roUsed += words.size() * 4;
        return p;
    }
    std::uintptr_t Rw(std::size_t bytes) {
        const std::uintptr_t p = At(kRw + rwUsed);
        rwUsed += (bytes + 15) & ~std::size_t{15};
        return p;
    }
    void Put(std::uintptr_t at, std::uint32_t v) { std::memcpy(reinterpret_cast<void*>(at), &v, 4); }
    void PutPtr(std::uintptr_t at, std::uintptr_t v) { std::memcpy(reinterpret_cast<void*>(at), &v, sizeof v); }
    std::uintptr_t RoPtrs(const std::vector<std::uintptr_t>& words) {
        roUsed = (roUsed + sizeof(void*) - 1) & ~(sizeof(void*) - 1);
        const std::uintptr_t p = At(kRo + roUsed);
        std::memcpy(base + kRo + roUsed, words.data(), words.size() * sizeof(void*));
        roUsed += words.size() * sizeof(void*);
        return p;
    }
};

constexpr std::uint32_t kP = sizeof(void*);

void Le(std::vector<std::uint8_t>& b, std::uint32_t v) {
    for (int i = 0; i < 4; ++i) b.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
}

// The DTI layouts the fake constructors below store: Resident Evil 6's and
// Monster Hunter: World's (the size kept in dwords), and Resident Evil 5's,
// whose size takes the low 24 bits of +0x1C.
#ifdef _WIN64
constexpr dti::Layout kDtiLayout{8, 0x10, 0x18, 0x20, 0x30, 0x7FFFFF, 2};
#else
constexpr dti::Layout kDtiLayout{4, 8, 0xC, 0x10, 0x18, 0x7FFFFF, 0};
constexpr dti::Layout kRe5DtiLayout{4, 8, 0xC, 0x10, 0x1C, 0xFFFFFF, 0};
#endif

const dti::Layout& LayoutOf(const Fake& f) {
#ifdef _WIN64
    static_cast<void>(f);
    return kDtiLayout;
#else
    return f.re5Dti ? kRe5DtiLayout : kDtiLayout;
#endif
}

void Rel(std::vector<std::uint8_t>& b, std::uintptr_t at, std::uintptr_t target) {
    Le(b, static_cast<std::uint32_t>(static_cast<std::int32_t>(target - (at + b.size() + 4))));
}

// MtDTI::MtDTI in the shapes FindLayout reads, storing LayoutOf(f), the RE5
// form merging the size into the dword it shares with a flag. The registers,
// the order and what is left out are this test's own.
std::uintptr_t DtiConstructor(Fake& f) {
    if (f.dtiCtor) return f.dtiCtor;
#ifdef _WIN64
    f.dtiCtor = f.Code({0x48, 0x89, 0x5C, 0x24, 0x08,               // mov [rsp+8], rbx
                        0x57,                                       // push rdi
                        0x48, 0x83, 0xEC, 0x20,                     // sub rsp, 20h
                        0x49, 0x8B, 0xF8,                           // mov rdi, r8
                        0x4C, 0x8B, 0xC2,                           // mov r8, rdx
                        0x49, 0xC1, 0xE9, 0x02,                     // shr r9, 2
                        0x41, 0x81, 0xE1, 0xFF, 0xFF, 0x7F, 0x00,   // and r9d, 7FFFFFh
                        0x48, 0x8B, 0xD9,                           // mov rbx, rcx
                        0x48, 0x89, 0x51, 0x08,                     // mov [rcx+8], rdx
                        0x44, 0x09, 0x4B, 0x30,                     // or [rbx+30h], r9d
                        0x48, 0x89, 0x7B, 0x20,                     // mov [rbx+20h], rdi
                        0x48, 0x8B, 0x4F, 0x18,                     // mov rcx, [rdi+18h]
                        0x48, 0x8B, 0x41, 0x10,                     // mov rax, [rcx+10h]
                        0x48, 0x89, 0x58, 0x10,                     // mov [rax+10h], rbx
                        0x48, 0x89, 0x5F, 0x18,                     // mov [rdi+18h], rbx
                        0x48, 0x8B, 0x5C, 0x24, 0x30,               // mov rbx, [rsp+30h]
                        0x48, 0x83, 0xC4, 0x20,                     // add rsp, 20h
                        0x5F,                                       // pop rdi
                        0xC3});                                     // ret
#else
    if (f.re5Dti) {
        std::vector<std::uint8_t> c{0x8B, 0x44, 0x24, 0x04,               // mov eax, [esp+4]
                                    0x56,                                 // push esi
                                    0x8B, 0xF1,                           // mov esi, ecx
                                    0x8B, 0x4E, 0x1C,                     // mov ecx, [esi+1Ch]
                                    0x33, 0x4C, 0x24, 0x10,               // xor ecx, [esp+10h]
                                    0x50,                                 // push eax
                                    0x81, 0xE1, 0xFF, 0xFF, 0xFF, 0x00,   // and ecx, 0FFFFFFh
                                    0x31, 0x4E, 0x1C,                     // xor [esi+1Ch], ecx
                                    0x89, 0x46, 0x04,                     // mov [esi+4], eax
                                    0xE8, 0, 0, 0, 0,                     // call the next
                                    0x83, 0xC4, 0x04,                     // add esp, 4
                                    0x8B, 0x4C, 0x24, 0x0C,               // mov ecx, [esp+0Ch]
                                    0x89, 0x4E, 0x10,                     // mov [esi+10h], ecx
                                    0x8B, 0x56, 0x10,                     // mov edx, [esi+10h]
                                    0x8B, 0x4A, 0x0C,                     // mov ecx, [edx+0Ch]
                                    0x8B, 0x49, 0x08,                     // mov ecx, [ecx+8]
                                    0x89, 0x71, 0x08,                     // mov [ecx+8], esi
                                    0x89, 0x72, 0x0C,                     // mov [edx+0Ch], esi
                                    0x5E,                                 // pop esi
                                    0xC2, 0x14, 0x00};                    // ret 14h
        f.dtiCtor = f.Code(c);
        return f.dtiCtor;
    }
    f.dtiCtor = f.Code({0x8B, 0x44, 0x24, 0x04,               // mov eax, [esp+4]
                        0x56,                                 // push esi
                        0x8B, 0xF1,                           // mov esi, ecx
                        0x8B, 0x4C, 0x24, 0x10,               // mov ecx, [esp+10h]
                        0x81, 0xE1, 0xFF, 0xFF, 0x7F, 0x00,   // and ecx, 7FFFFFh
                        0x89, 0x4E, 0x18,                     // mov [esi+18h], ecx
                        0x89, 0x46, 0x04,                     // mov [esi+4], eax
                        0x8B, 0x44, 0x24, 0x0C,               // mov eax, [esp+0Ch]
                        0x89, 0x46, 0x10,                     // mov [esi+10h], eax
                        0x8B, 0x4E, 0x10,                     // mov ecx, [esi+10h]
                        0x8B, 0x41, 0x0C,                     // mov eax, [ecx+0Ch]
                        0x8B, 0x40, 0x08,                     // mov eax, [eax+8]
                        0x89, 0x70, 0x08,                     // mov [eax+8], esi
                        0x89, 0x71, 0x0C,                     // mov [ecx+0Ch], esi
                        0x5E,                                 // pop esi
                        0xC2, 0x14, 0x00});                   // ret 14h
#endif
    return f.dtiCtor;
}

// The static initializer that hands the constructor a class's name, parent
// and size, with its DTI in ecx (rcx).
void DtiInitializer(Fake& f, std::uintptr_t d, std::uintptr_t name, std::uintptr_t parent, std::uint32_t size) {
    const std::uintptr_t ctor = DtiConstructor(f);
    const std::uintptr_t at = f.NextCode();
    std::vector<std::uint8_t> b;
#ifdef _WIN64
    b.insert(b.end(), {0x4C, 0x8D, 0x05});  // lea r8, [rip + parent]
    Rel(b, at, parent);
    b.insert(b.end(), {0x48, 0x8D, 0x15});  // lea rdx, [rip + name]
    Rel(b, at, name);
    b.insert(b.end(), {0x48, 0x8D, 0x0D});  // lea rcx, [rip + dti]
    Rel(b, at, d);
    b.insert(b.end(), {0x41, 0xB9});        // mov r9d, size
    Le(b, size);
#else
    b.insert(b.end(), {0x6A, 0x00, 0x68});  // push 0; push size
    Le(b, size);
    b.push_back(0x68);                      // push parent
    Le(b, static_cast<std::uint32_t>(parent));
    b.push_back(0x68);                      // push name
    Le(b, static_cast<std::uint32_t>(name));
    b.push_back(0xB9);                      // mov ecx, dti
    Le(b, static_cast<std::uint32_t>(d));
#endif
    b.push_back(0xE8);  // call the constructor
    Rel(b, at, ctor);
    b.push_back(0xC3);  // ret
    f.Code(b);
}

// The engine's type names at the codes the games give them (bool 3, f32 0xC,
// rect 0x12, vector3 0x14); the names of the codes nothing here reads are
// this test's own.
const std::vector<std::string> kTypeNames{"undefined", "class", "classref", "bool", "u8",   "u16", "u32",     "u64", "s8",  "s16", "s32",
                                          "s64",       "f32",   "f64",      "string", "t15", "t16", "t17",     "rect", "t19", "vector3"};

// The table of type names, a run of pointers to them, in the shape FindTypeNames reads.
std::uintptr_t TypeNames(Fake& f) {
    if (!f.typeNames) {
        std::vector<std::uintptr_t> at;
        for (const std::string& n : kTypeNames) at.push_back(f.String(n.c_str()));
        at.push_back(0);
        f.typeNames = f.RoPtrs(at);
    }
    return f.typeNames;
}

// A createProperty's entry as the fakes here build it: the type one slot
// after the name and the field's address three (64-bit: two and four slots).
#ifdef _WIN64
constexpr std::int32_t kTypeAfter = 0x10, kFieldAfter = 0x20;
#else
constexpr std::int32_t kTypeAfter = 4, kFieldAfter = 0xC;
#endif
dti::PropertySchema Schema() { return dti::PropertySchema{3, kTypeAfter, kFieldAfter, kTypeNames}; }

// A DTI as MtDTI::MtDTI leaves it; uCamera's comes with its static
// initializer, which the registry's layout is read from, and the table of
// type names.
std::uintptr_t Dti(Fake& f, const char* name, std::uintptr_t parent, std::uint32_t size) {
    const dti::Layout& l = LayoutOf(f);
    const std::uintptr_t d = f.Rw(8 * sizeof(void*));
    const std::uintptr_t str = f.String(name);
    f.PutPtr(d, 0x1234);
    f.PutPtr(d + l.name, str);
    f.PutPtr(d + l.parent, parent);
    f.Put(d + l.size, size >> l.sizeShift);
    if (std::strcmp(name, "uCamera") == 0) {
        DtiInitializer(f, d, str, parent, size);
        TypeNames(f);
    }
    if (parent) {
        // Appended to the parent's children, as the constructor does.
        std::uintptr_t child = 0;
        std::memcpy(&child, reinterpret_cast<void*>(parent + l.child), sizeof child);
        if (!child) f.PutPtr(parent + l.child, d);
        else {
            std::uintptr_t last = child;
            for (std::uintptr_t next = 0;; last = next) {
                std::memcpy(&next, reinterpret_cast<void*>(last + l.next), sizeof next);
                if (!next) break;
            }
            f.PutPtr(last + l.next, d);
        }
    }
    return d;
}

// A constructor's store of `vt` into its object: `mov dword [esi], vt`, or
// `lea rax, [rip + vt]; mov [rcx], rax`, then ret.
std::uintptr_t StoreVtable(Fake& f, std::uintptr_t vt) {
#ifdef _WIN64
    const std::uintptr_t at = f.NextCode();
    std::vector<std::uint8_t> b{0x48, 0x8D, 0x05};
    Rel(b, at, vt);
    b.insert(b.end(), {0x48, 0x89, 0x01, 0xC3});
#else
    std::vector<std::uint8_t> b{0xC7, 0x06};
    Le(b, static_cast<std::uint32_t>(vt));
    b.push_back(0xC3);
#endif
    return f.Code(b);
}

// A class's getDTI, returning `dti`.
std::uintptr_t GetDti(Fake& f, std::uintptr_t dti) {
#ifdef _WIN64
    const std::uintptr_t getDti = f.Code(std::vector<std::uint8_t>(8, 0xC3));
    std::vector<std::uint8_t> get{0x48, 0x8D, 0x05};  // lea rax, [rip + dti]
    Le(get, static_cast<std::uint32_t>(static_cast<std::int32_t>(dti - (getDti + 7))));
    get.push_back(0xC3);  // ret
    std::memcpy(reinterpret_cast<void*>(getDti), get.data(), get.size());
#else
    std::vector<std::uint8_t> get{0xB8};  // mov eax, dti
    Le(get, static_cast<std::uint32_t>(dti));
    get.push_back(0xC3);  // ret
    const std::uintptr_t getDti = f.Code(get);
#endif
    return getDti;
}

// A class's vtable: four functions, getDTI, then `more`.
std::uintptr_t Vtable(Fake& f, std::uintptr_t dti, std::uintptr_t createProperty, std::initializer_list<std::uintptr_t> more = {}) {
    const std::uintptr_t getDti = GetDti(f, dti);
    const std::uintptr_t stub = f.Code({0xC3});
    std::vector<std::uintptr_t> words{stub, stub, stub, createProperty ? createProperty : stub, getDti};
    words.insert(words.end(), more);
    words.push_back(0);  // the next thing in .rdata is no code pointer
    const std::uintptr_t vt = f.RoPtrs(words);
    StoreVtable(f, vt);
    return vt;
}

// A createProperty in the shape props::Read matches: `this` kept in a
// register of its own, then for each field a lea of this + offset, the name
// and the type stored on the stack, the field's address three slots after the
// name, and a call. The registers and the stack slots are this test's own.
#ifdef _WIN64
// The 64-bit entry: the name loaded by a lea of [rip + string] and stored, the
// type two slots after it, the object, then the field's address. The
// registers, the frame and the slots are this test's own.
class Code64 {
public:
    explicit Code64(Fake& f) : f_(f), at_(f.NextCode()) {}
    void Add(std::initializer_list<int> l) {
        for (int x : l) c_.push_back(static_cast<std::uint8_t>(x));
    }
    // lea <reg>, [rip + string]: 48 8D /r with mod 0, rm 5.
    void LeaName(int reg, const char* name) {
        const std::uintptr_t s = f_.String(name);
        Add({0x48, 0x8D, 0x05 | (reg << 3)});
        Le(c_, static_cast<std::uint32_t>(static_cast<std::int32_t>(s - (at_ + c_.size() + 4))));
    }
    // One entry off rsp at `slot`, `this` in rbx, the field's address in rax or rdx.
    void Entry(const char* name, std::uint32_t type, std::uint32_t offset, int fieldReg, bool fieldFirst = false) {
        const auto field = [&] {
            Add({0x48, 0x8D, 0x83 | (fieldReg << 3)});  // lea r, [rbx + offset]
            Le(c_, offset);
            Add({0x48, 0x89, 0x44 | (fieldReg << 3), 0x24, 0x40});  // mov [rsp+40h], r
        };
        if (fieldFirst) field();
        LeaName(1, name);                        // lea rcx, [rip + name]
        Add({0x48, 0x89, 0x4C, 0x24, 0x20});     // mov [rsp+20h], rcx
        Add({0xC7, 0x44, 0x24, 0x30});           // mov dword ptr [rsp+30h], type
        Le(c_, type);
        Add({0x48, 0x89, 0x5C, 0x24, 0x38});     // mov [rsp+38h], rbx
        if (!fieldFirst) field();
        Add({0xE8, 0, 0, 0, 0});                 // call
    }
    std::uintptr_t Done() {
        Add({0xC3});
        return f_.Code(c_);
    }

private:
    Fake& f_;
    std::uintptr_t at_;
    std::vector<std::uint8_t> c_;
};

std::uintptr_t CreateProperty(Fake& f) {
    Code64 c(f);
    c.Add({0x48, 0x8B, 0xD9});  // mov rbx, rcx
    c.Entry("mCameraPos", 0x14, 0x150, 0);
    c.Entry("mTargetPos", 0x14, 0x170, 2, true);
    c.Entry("mCameraUp", 0x14, 0x160, 0);
    c.Entry("mFov", 0x0C, 0x144, 2);
    return c.Done();
}
#else
std::uintptr_t CreateProperty(Fake& f) {
    std::vector<std::uint8_t> c;
    const auto add = [&](std::initializer_list<int> l) {
        for (int x : l) c.push_back(static_cast<std::uint8_t>(x));
    };
    // `lea` loads the field's address into eax (fieldReg 0) or edx (2).
    const auto entry = [&](std::initializer_list<int> lea, const char* name, std::uint32_t type, int fieldReg) {
        add(lea);
        add({0xC7, 0x44, 0x24, 0x08});  // mov dword ptr [esp+8], name
        Le(c, static_cast<std::uint32_t>(f.String(name)));
        add({0xC7, 0x44, 0x24, 0x0C});  // mov dword ptr [esp+0Ch], type
        Le(c, type);
        add({0x89, 0x44 | (fieldReg << 3), 0x24, 0x14});  // mov [esp+14h], reg
        add({0xE8, 0, 0, 0, 0});                          // call
    };
    add({0x8B, 0xF1});                                     // mov esi, ecx
    entry({0x8D, 0x46, 0x50}, "mCameraPos", 0x14, 0);    // lea eax, [esi+50h]
    entry({0x8D, 0x56, 0x70}, "mTargetPos", 0x14, 2);    // lea edx, [esi+70h]
    entry({0x8D, 0x46, 0x60}, "mCameraUp", 0x14, 0);     // lea eax, [esi+60h]
    entry({0x8D, 0x56, 0x4C}, "mFov", 0x0C, 2);          // lea edx, [esi+4Ch]
    add({0xC3});                                           // ret
    return f.Code(c);
}
#endif

// What createProperty registers, at the build's offsets.
#ifdef _WIN64
constexpr std::uint32_t kPosAt = 0x150, kTargetAt = 0x170, kUpAt = 0x160, kFovAt = 0x144;
#else
constexpr std::uint32_t kPosAt = 0x50, kTargetAt = 0x70, kUpAt = 0x60, kFovAt = 0x4C;
#endif

#ifndef _WIN64  // 32-bit code shapes
// A createProperty with a push before each call, which moves the stack's
// slots down a dword: the variant props::Read also accepts, which RE5's build
// uses. The type is stored as a word, and the first field's
// address is stored before the push and before its name. The registers, the
// stack slots and what is pushed are this test's own.
std::uintptr_t CreatePropertyPushed(Fake& f) {
    std::vector<std::uint8_t> c;
    const auto add = [&](std::initializer_list<int> l) {
        for (int x : l) c.push_back(static_cast<std::uint8_t>(x));
    };
    add({0x8B, 0xF1});                                // mov esi, ecx
    // mCameraPos
    add({0x8D, 0x46, 0x30});                          // lea eax, [esi+30h]
    add({0x89, 0x44, 0x24, 0x18});                    // mov [esp+18h], eax
    add({0x6A, 0x00});                                // push 0
    add({0xC7, 0x44, 0x24, 0x10});                    // mov dword ptr [esp+10h], name
    Le(c, static_cast<std::uint32_t>(f.String("mCameraPos")));
    add({0x66, 0xC7, 0x44, 0x24, 0x14, 0x14, 0x00});  // mov word ptr [esp+14h], 14h
    add({0xE8, 0, 0, 0, 0});                          // call
    // mTargetPos
    add({0x8D, 0x56, 0x50});                          // lea edx, [esi+50h]
    add({0x6A, 0x00});                                // push 0
    add({0xC7, 0x44, 0x24, 0x10});                    // mov dword ptr [esp+10h], name
    Le(c, static_cast<std::uint32_t>(f.String("mTargetPos")));
    add({0x66, 0xC7, 0x44, 0x24, 0x14, 0x14, 0x00});  // mov word ptr [esp+14h], 14h
    add({0x89, 0x54, 0x24, 0x1C});                    // mov [esp+1Ch], edx
    add({0xE8, 0, 0, 0, 0});                          // call
    add({0xC3});                                      // ret
    return f.Code(c);
}
#endif

void TheRegistryIsWalkedFromItsAnchor() {
    Fake f;
    const std::uintptr_t root = Dti(f, "MtObject", 0, 4);
    const std::uintptr_t unit = Dti(f, "cUnit", root, 0x40);
    const std::uintptr_t camera = Dti(f, "uCamera", unit, 0x80);
    const std::uintptr_t free = Dti(f, "uFreeCamera", camera, 0x90);
    const std::uintptr_t other = Dti(f, "sMain", root, 0x100);
    const std::uintptr_t cp = CreateProperty(f);
    const std::uintptr_t cameraVt = Vtable(f, camera, cp);
    const std::uintptr_t freeVt = Vtable(f, free, 0, {0});
    const image::Image img = f.Img();
    const dti::Registry reg = dti::Registry::Read(img);
    CHECK(reg.Count() == 5);
    CHECK(reg.GetDtiSlot() == 4);
    CHECK(reg.Named("uFreeCamera") && reg.Named("uFreeCamera")->dti == free);
    CHECK(reg.Named("sMain") && reg.Named("sMain")->dti == other);
    CHECK(reg.DerivesFrom(free, camera) && reg.DerivesFrom(free, root) && !reg.DerivesFrom(other, camera));
    CHECK(reg.Named("uCamera")->vtables.size() == 1 && reg.Named("uCamera")->vtables[0] == cameraVt);
    CHECK(reg.OfVtable(freeVt) && reg.OfVtable(freeVt)->name == "uFreeCamera");
    CHECK(reg.Named("uCamera")->size == 0x80);
    // An object's class is its vtable's; one with no class's vtable, or a null one, has none.
    std::uintptr_t object[2] = {freeVt, 0};
    CHECK(reg.OfObject(reinterpret_cast<std::uintptr_t>(&object[0])) == reg.Named("uFreeCamera"));
    CHECK(reg.OfObject(reinterpret_cast<std::uintptr_t>(&object[1])) == nullptr);
    CHECK(reg.OfObject(0) == nullptr);
    CHECK((reg.VtablesUnder(*reg.Named("uCamera")) == std::set<std::uintptr_t>{cameraVt, freeVt}));
    CHECK((reg.VtablesUnder(*reg.Named("uFreeCamera")) == std::set<std::uintptr_t>{freeVt}));
    CHECK(reg.VtablesUnder(*reg.Named("sMain")).empty());
}

// What `fn` throws, or nothing when it does not.
std::string Said(const std::function<void()>& fn) {
    try {
        fn();
    } catch (const std::runtime_error& e) {
        return e.what();
    }
    return {};
}

// A function that calls `fn`, then returns.
std::uintptr_t Calls(Fake& f, std::uintptr_t fn) {
    const std::uintptr_t at = f.NextCode();
    std::vector<std::uint8_t> b{0xE8};
    Rel(b, at, fn);
    b.push_back(0xC3);
    return f.Code(b);
}

void GetDtiIsTheSlotUCamerasVtableHoldsItAt() {
    // getDTI at slot 6, after a start the code stores: sMain's vtable is found by it too.
    {
        Fake f;
        const std::uintptr_t root = Dti(f, "MtObject", 0, 4);
        const std::uintptr_t camera = Dti(f, "uCamera", root, 0x80), main = Dti(f, "sMain", root, 0x100);
        const std::uintptr_t stub = f.Code({0xC3});
        const std::uintptr_t cameraVt = f.RoPtrs({stub, stub, stub, stub, stub, stub, GetDti(f, camera), 0});
        const std::uintptr_t mainVt = f.RoPtrs({stub, stub, stub, stub, stub, stub, GetDti(f, main), 0});
        StoreVtable(f, cameraVt);
        const image::Image img = f.Img();
        const dti::Registry reg = dti::Registry::Read(img);
        CHECK(reg.GetDtiSlot() == 6);
        CHECK(reg.Named("uCamera")->vtables == std::vector<std::uintptr_t>{cameraVt});
        CHECK(reg.Named("sMain")->vtables == std::vector<std::uintptr_t>{mainVt});
    }
    // No code stores uCamera's vtable: no answer.
    {
        Fake f;
        const std::uintptr_t camera = Dti(f, "uCamera", Dti(f, "MtObject", 0, 4), 0x80);
        const std::uintptr_t stub = f.Code({0xC3});
        f.RoPtrs({stub, stub, stub, stub, GetDti(f, camera), 0});
        const image::Image img = f.Img();
        CHECK(Said([&] { dti::Registry::Read(img); }).find("no code stores a vtable") != std::string::npos);
    }
    // An address inside the vtable is stored too: with no destructor storing
    // either, the nearest is taken; with one storing the further back, through
    // the function it calls, which is the start is not known.
    for (bool owned : {true, false}) {
        Fake f;
        const std::uintptr_t camera = Dti(f, "uCamera", Dti(f, "MtObject", 0, 4), 0x80);
        const std::uintptr_t stub = f.Code({0xC3});
        const std::uintptr_t vt = f.RoPtrs({stub, stub, stub, stub, stub, stub, GetDti(f, camera), 0});
        StoreVtable(f, vt);
        StoreVtable(f, vt + 2 * kP);
        if (owned) f.PutPtr(vt, Calls(f, StoreVtable(f, vt)));
        const image::Image img = f.Img();
        if (owned) CHECK(Said([&] { dti::Registry::Read(img); }).find("which one does") != std::string::npos);
        else CHECK(dti::Registry::Read(img).GetDtiSlot() == 4);
    }
    // A nearest start its destructor stores back is taken whatever is before it.
    {
        Fake f;
        const std::uintptr_t camera = Dti(f, "uCamera", Dti(f, "MtObject", 0, 4), 0x80);
        const std::uintptr_t stub = f.Code({0xC3});
        const std::uintptr_t vt = f.RoPtrs({stub, stub, stub, stub, stub, stub, GetDti(f, camera), 0});
        f.PutPtr(vt, StoreVtable(f, vt));
        f.PutPtr(vt + 2 * kP, StoreVtable(f, vt + 2 * kP));
        const image::Image img = f.Img();
        CHECK(dti::Registry::Read(img).GetDtiSlot() == 4);
    }
    // The vtable before uCamera's, stored back by its destructor and holding
    // its own class's getDTI, is not taken for the start of uCamera's.
    {
        Fake f;
        const std::uintptr_t root = Dti(f, "MtObject", 0, 4);
        const std::uintptr_t camera = Dti(f, "uCamera", root, 0x80), main = Dti(f, "sMain", root, 0x100);
        const std::uintptr_t stub = f.Code({0xC3});
        const std::uintptr_t mainVt = f.RoPtrs({stub, stub, stub, stub, GetDti(f, main), stub, stub, stub, stub, GetDti(f, camera), 0});
        f.PutPtr(mainVt, StoreVtable(f, mainVt));
        StoreVtable(f, mainVt + 5 * kP);
        const image::Image img = f.Img();
        const dti::Registry reg = dti::Registry::Read(img);
        CHECK(reg.GetDtiSlot() == 4);
        CHECK(reg.Named("uCamera")->vtables == std::vector<std::uintptr_t>{mainVt + 5 * kP});
    }
    // Two vtables of uCamera's that put getDTI at different slots: no answer.
    {
        Fake f;
        const std::uintptr_t camera = Dti(f, "uCamera", Dti(f, "MtObject", 0, 4), 0x80);
        const std::uintptr_t stub = f.Code({0xC3});
        Vtable(f, camera, 0);
        StoreVtable(f, f.RoPtrs({stub, stub, stub, stub, stub, GetDti(f, camera), 0}));
        const image::Image img = f.Img();
        CHECK(Said([&] { dti::Registry::Read(img); }).find("hold its getDTI at slots") != std::string::npos);
    }
}

void ARegistryWithoutTheAnchorThrows() {
    Fake f;
    Dti(f, "MtObject", 0, 4);
    const image::Image img = f.Img();
    bool threw = false;
    try {
        dti::Registry::Read(img);
    } catch (const std::runtime_error&) {
        threw = true;
    }
    CHECK(threw);
}

#ifndef _WIN64
// A uCamera of this test's size 0x1CC is pushed as 68 CC 01 00 00, a 0xCC
// byte before the name's push that is no padding. A parent DTI at an address
// such as 0x00CC8000 does the same, and failed the suite now and then.
void AnInt3ByteInAPushedNumberIsNotTheInitializersStart() {
    Fake f;
    const std::uintptr_t root = Dti(f, "MtObject", 0, 4);
    Vtable(f, Dti(f, "uCamera", root, 0x1CC), CreateProperty(f));
    const image::Image img = f.Img();
    std::uint32_t size = 0;
    CHECK(Said([&] { size = dti::Registry::Read(img).Named("uCamera")->size; }).empty());
    CHECK(size == 0x1CC);
}
#endif

bool SameLayout(const dti::Layout& a, const dti::Layout& b) {
    return a.name == b.name && a.next == b.next && a.child == b.child && a.parent == b.parent && a.size == b.size && a.sizeMask == b.sizeMask &&
           a.sizeShift == b.sizeShift;
}

// A camera system's update as FindSystemUpdate reads it: two ints made
// floats, divided, and the quotient stored to [edi+28h] (rdi). `store` is the
// store's ModRM and displacement, `between` instructions put before it.
std::uintptr_t SetsTheAspect(Fake& f, std::vector<std::uint8_t> store = {0x47, 0x28}, std::vector<std::uint8_t> between = {}) {
    std::vector<std::uint8_t> c{0xF3, 0x0F, 0x2A, 0xC1,  // cvtsi2ss xmm0, ecx
                                0xF3, 0x0F, 0x2A, 0xCA,  // cvtsi2ss xmm1, edx
                                0xF3, 0x0F, 0x5E, 0xC1}; // divss xmm0, xmm1
    c.insert(c.end(), between.begin(), between.end());
    c.insert(c.end(), {0xF3, 0x0F, 0x11});  // movss [store], xmm0
    c.insert(c.end(), store.begin(), store.end());
    c.push_back(0xC3);  // ret
    return f.Code(c);
}

void TheSystemUpdateIsTheSlotThatSetsTheAspect() {
    Fake f;
    const std::uintptr_t stub = f.Code({0xC3}), update = SetsTheAspect(f);
    const auto system = [&](std::vector<std::uintptr_t> slots) {
        slots.resize(dti::kSystemSlots, stub);
        dti::Class c;
        c.name = "sCamera";
        c.vtables = {f.RoPtrs(slots)};
        return c;
    };
    const dti::SystemUpdate u = dti::FindSystemUpdate(f.Img(), system({stub, stub, stub, stub, stub, stub, stub, update}));
    CHECK(u.slot == 7 && u.aspect == 0x28);
    // A store with a 32-bit displacement, [rsi+130h], from the quotient.
    const std::uintptr_t wide = SetsTheAspect(f, {0x86, 0x30, 0x01, 0x00, 0x00});
    const dti::SystemUpdate w = dti::FindSystemUpdate(f.Img(), system({stub, stub, stub, stub, stub, wide}));
    CHECK(w.slot == 5 && w.aspect == 0x130);
    // A store from another register, through esp, or after something else, or
    // two slots that store a quotient, is no answer.
    const std::uintptr_t other = SetsTheAspect(f, {0x4F, 0x28});         // movss [edi+28h], xmm1
    const std::uintptr_t stack = SetsTheAspect(f, {0x44, 0x24, 0x28});   // movss [esp+28h], xmm0
    const std::uintptr_t frame = SetsTheAspect(f, {0x45, 0x28});         // movss [ebp+28h], xmm0
    const std::uintptr_t late = SetsTheAspect(f, {0x47, 0x28}, {0x90});  // nop between
    const std::uintptr_t returns = SetsTheAspect(f, {0x47, 0x28}, {0xC3});  // ret between
    for (std::uintptr_t fn : {other, stack, frame, late, returns})
        CHECK(uht::test::Throws([&] { dti::FindSystemUpdate(f.Img(), system({stub, fn})); }));
    // The vtable ends at its first slot that is not code.
    dti::Class shortOne;
    shortOne.name = "sCamera";
    shortOne.vtables = {f.RoPtrs({stub, 0, update})};
    CHECK(uht::test::Throws([&] { dti::FindSystemUpdate(f.Img(), shortOne); }));
#ifdef _WIN64
    // xmm8 on: divss xmm8, xmm1 and movss [rdi+28h], xmm8 with REX.R.
    Fake rex;
    const std::uintptr_t rexStub = rex.Code({0xC3});
    const std::uintptr_t high = rex.Code({0xF3, 0x44, 0x0F, 0x5E, 0xC1, 0xF3, 0x44, 0x0F, 0x11, 0x47, 0x28, 0xC3});
    dti::Class wideRegs;
    wideRegs.name = "sCamera";
    wideRegs.vtables = {rex.RoPtrs({rexStub, high, 0})};
    const dti::SystemUpdate h = dti::FindSystemUpdate(rex.Img(), wideRegs);
    CHECK(h.slot == 1 && h.aspect == 0x28);
#endif
    CHECK(uht::test::Throws([&] { dti::FindSystemUpdate(f.Img(), system({update, update})); }));
    CHECK(uht::test::Throws([&] { dti::FindSystemUpdate(f.Img(), system({update, wide})); }));
}

void TheDtiLayoutIsReadFromItsConstructor() {
    {
        Fake f;
        const std::uintptr_t root = Dti(f, "MtObject", 0, 4);
        const std::uintptr_t camera = Dti(f, "uCamera", root, 0x80);
        Vtable(f, camera, 0);
        const image::Image img = f.Img();
        std::uintptr_t found = 0;
        CHECK(SameLayout(dti::FindLayout(img, "uCamera", found), kDtiLayout));
        CHECK(found == camera);
        CHECK(SameLayout(dti::Registry::Read(img).Layout(), kDtiLayout));
    }
#ifndef _WIN64
    {
        // Resident Evil 5's: the size in the low 24 bits of +0x1C, under a flag byte.
        Fake f;
        f.re5Dti = true;
        const std::uintptr_t root = Dti(f, "MtObject", 0, 4);
        const std::uintptr_t camera = Dti(f, "uCamera", root, 0x8000C0);
        f.Put(camera + 0x1C, 0x018000C0);
        Vtable(f, camera, 0);
        const image::Image img = f.Img();
        const dti::Registry reg = dti::Registry::Read(img);
        CHECK(SameLayout(reg.Layout(), kRe5DtiLayout));
        CHECK(reg.Named("uCamera") && reg.Named("uCamera")->size == 0x8000C0);
    }
#endif
    {
        // A constructor that never puts the DTI on its parent's children is no DTI's.
        Fake f;
        const std::uintptr_t root = Dti(f, "MtObject", 0, 4);
        Dti(f, "uCamera", root, 0x80);
        const std::size_t ctor = f.dtiCtor - f.At(0);
#ifdef _WIN64
        const std::size_t childStore = 0x36;  // mov [rdi+18h], rbx
#else
        const std::size_t childStore = 0x2A;  // mov [ecx+0Ch], esi
#endif
        std::memset(f.base + ctor + childStore, 0x90, sizeof(void*) == 8 ? 4 : 3);
        const image::Image img = f.Img();
        std::string said;
        try {
            dti::Registry::Read(img);
        } catch (const std::runtime_error& e) {
            said = e.what();
        }
        CHECK(said.find("first child") != std::string::npos);
    }
    {
        // A constructor whose tail runs into the padding before a function
        // that stores the child is not read on into that function.
        Fake f;
        const std::uintptr_t root = Dti(f, "MtObject", 0, 4);
        Dti(f, "uCamera", root, 0x80);
        const std::size_t ctor = f.dtiCtor - f.At(0);
#ifdef _WIN64
        const std::size_t childStore = 0x36;
        const std::vector<std::uint8_t> storesChild{0x48, 0x89, 0x5F, 0x18, 0xC3};  // mov [rdi+18h], rbx; ret
#else
        const std::size_t childStore = 0x2A;
        const std::vector<std::uint8_t> storesChild{0x89, 0x71, 0x0C, 0xC3};  // mov [ecx+0Ch], esi; ret
#endif
        // jmp to the padding where the store was, the function after it storing the child.
        f.base[ctor + childStore] = 0xEB;
        f.base[ctor + childStore + 1] = 0x00;
        std::memset(f.base + ctor + childStore + 2, 0xCC, 14);
        std::memcpy(f.base + ctor + childStore + 16, storesChild.data(), storesChild.size());
        const image::Image img = f.Img();
        std::uintptr_t found = 0;
        CHECK(uht::test::Throws([&] { dti::FindLayout(img, "uCamera", found); }));
    }
    {
        // Another use of the name is not an initializer.
        Fake f;
        const std::uintptr_t root = Dti(f, "MtObject", 0, 4);
        const std::uintptr_t camera = Dti(f, "uCamera", root, 0x80);
        std::uintptr_t name = 0;
        std::memcpy(&name, reinterpret_cast<void*>(camera + kDtiLayout.name), sizeof name);
        std::vector<std::uint8_t> use;
#ifdef _WIN64
        const std::uintptr_t at = f.NextCode();
        use.insert(use.end(), {0x48, 0x8D, 0x15});  // lea rdx, [rip + name]
        Rel(use, at, name);
#else
        use.push_back(0x68);  // push name
        Le(use, static_cast<std::uint32_t>(name));
#endif
        use.push_back(0xC3);  // ret
        f.Code(use);
        const image::Image img = f.Img();
        std::uintptr_t found = 0;
        CHECK(SameLayout(dti::FindLayout(img, "uCamera", found), kDtiLayout) && found == camera);
    }
}

void FieldsAreReadFromCreateProperty() {
    Fake f;
    const std::uintptr_t cp = CreateProperty(f);
    const image::Image img = f.Img();
    const auto fields = props::Read(img, cp, Schema());
    CHECK(fields.size() == 4);
    CHECK(fields.count("mCameraPos") && fields.at("mCameraPos").offset == kPosAt && fields.at("mCameraPos").type == props::Type::Vector3);
    CHECK(fields.count("mTargetPos") && fields.at("mTargetPos").offset == kTargetAt && fields.at("mTargetPos").type == props::Type::Vector3);
    CHECK(fields.count("mCameraUp") && fields.at("mCameraUp").offset == kUpAt);
    CHECK(fields.count("mFov") && fields.at("mFov").offset == kFovAt && fields.at("mFov").type == props::Type::F32);
}

// A derived class's createProperty that only jumps to its parent's reads as
// the parent's.
void ACreatePropertyThatJumpsIsFollowed() {
    Fake f;
    const std::uintptr_t cp = CreateProperty(f);
    std::vector<std::uint8_t> jmp{0xE9};
    const std::uintptr_t at = f.NextCode();
    Le(jmp, static_cast<std::uint32_t>(static_cast<std::int32_t>(cp - (at + 5))));
    const std::uintptr_t thunk = f.Code(jmp);
    const image::Image img = f.Img();
    const auto fields = props::Read(img, thunk, Schema());
    CHECK(fields.size() == 4 && fields.count("mCameraPos") && fields.at("mCameraPos").offset == kPosAt);
}

// test al, 1 (A8 ib), test ax, 1 (66 A9 iw) and test eax, 1 (A9 id) sit among
// the string instructions but write no register, and each is the length of
// its immediate. Each string instruction drops only what it moves.
void ATestOfTheAccumulatorKeepsEveryRegister() {
    const auto after = [](std::initializer_list<std::uint8_t> bytes, unsigned len) {
        std::uint8_t code[16];
        std::fill(std::begin(code), std::end(code), std::uint8_t{0x90});
        std::copy(bytes.begin(), bytes.end(), code);
        const insn::Insn in = insn::Decode(reinterpret_cast<std::uintptr_t>(code));
        CHECK(!in.error && in.len == len);
        std::set<int> holding{insn::kEax, insn::kEcx, insn::kEsi, insn::kEdi};
        insn::Follow(in, holding);
        return holding;
    };
    const std::set<int> all{insn::kEax, insn::kEcx, insn::kEsi, insn::kEdi};
    CHECK(after({0xA8, 0x01}, 2) == all);
    CHECK(after({0x66, 0xA9, 0x01, 0x00}, 4) == all);
    CHECK(after({0xA9, 0x01, 0x00, 0x00, 0x00}, 5) == all);
    CHECK(after({0xA5}, 1) == std::set<int>{insn::kEax});                   // movsd
    CHECK(after({0xF3, 0xAB}, 2) == (std::set<int>{insn::kEax, insn::kEsi}));  // rep stosd
    CHECK(after({0xAD}, 1) == std::set<int>{insn::kEdi});                   // lodsd
}

#ifdef _WIN64
// Entries built off rbp, which props::Read takes as well as rsp: the name at
// rbp-0x19, the type at rbp-9, the field at rbp+7, here with `this` in r14.
void AnEntryOffRbpIsRead() {
    Fake f;
    Code64 c(f);
    c.Add({0x4C, 0x8B, 0xF1});                            // mov r14, rcx
    c.Add({0x49, 0x8D, 0x86, 0x50, 0x01, 0x00, 0x00});    // lea rax, [r14+150h]
    c.Add({0x48, 0x89, 0x45, 0x07});                      // mov [rbp+7], rax
    c.LeaName(1, "mCameraPos");                           // lea rcx, [rip + name]
    c.Add({0x48, 0x89, 0x4D, 0xE7});                      // mov [rbp-19h], rcx
    c.Add({0xC7, 0x45, 0xF7, 0x14, 0x00, 0x00, 0x00});    // mov dword ptr [rbp-9], 14h
    c.Add({0xE8, 0, 0, 0, 0});                            // call
    const std::uintptr_t cp = c.Done();
    const image::Image img = f.Img();
    const auto fields = props::Read(img, cp, Schema());
    CHECK(fields.size() == 1 && fields.count("mCameraPos") && fields.at("mCameraPos").offset == 0x150 &&
          fields.at("mCameraPos").type == props::Type::Vector3);
}

// A push between an entry's stores moves rsp by a pointer, and a pop of r15
// forgets what r15 held, not what rdi did.
void PushesAndPopsAreAPointerWide() {
    Fake f;
    Code64 c(f);
    c.Add({0x48, 0x8B, 0xD9});                            // mov rbx, rcx
    c.Add({0x48, 0x8D, 0x83, 0x60, 0x01, 0x00, 0x00});    // lea rax, [rbx+160h]
    c.Add({0x48, 0x89, 0x44, 0x24, 0x40});                // mov [rsp+40h], rax
    c.Add({0x41, 0x54});                                  // push r12
    c.LeaName(1, "mCameraUp");                            // lea rcx, [rip + name]
    c.Add({0x48, 0x89, 0x4C, 0x24, 0x28});                // mov [rsp+28h], rcx
    c.Add({0xC7, 0x44, 0x24, 0x38, 0x14, 0x00, 0x00, 0x00});  // mov dword ptr [rsp+38h], 14h
    c.Add({0xE8, 0, 0, 0, 0});                            // call
    c.Add({0x41, 0x5C});                                  // pop r12
    c.Add({0x4C, 0x8B, 0xFB});                            // mov r15, rbx
    c.Add({0x41, 0x5F});                                  // pop r15
    c.Add({0x49, 0x8D, 0x87, 0x50, 0x01, 0x00, 0x00});    // lea rax, [r15+150h]
    c.Add({0x48, 0x89, 0x44, 0x24, 0x40});                // mov [rsp+40h], rax
    c.LeaName(1, "mCameraPos");
    c.Add({0x48, 0x89, 0x4C, 0x24, 0x20});                // mov [rsp+20h], rcx
    c.Add({0xE8, 0, 0, 0, 0});                            // call
    const std::uintptr_t cp = c.Done();
    const image::Image img = f.Img();
    const auto fields = props::Read(img, cp, Schema());
    CHECK(fields.count("mCameraUp") && fields.at("mCameraUp").offset == 0x160 && fields.at("mCameraUp").type == props::Type::Vector3);
    CHECK(!fields.count("mCameraPos"));
}
#endif

#ifndef _WIN64

void FieldsAreReadAcrossAPush() {
    Fake f;
    const std::uintptr_t cp = CreatePropertyPushed(f);
    const image::Image img = f.Img();
    const auto fields = props::Read(img, cp, Schema());
    CHECK(fields.size() == 2);
    CHECK(fields.count("mCameraPos") && fields.at("mCameraPos").offset == 0x30 && fields.at("mCameraPos").type == props::Type::Vector3);
    CHECK(fields.count("mTargetPos") && fields.at("mTargetPos").offset == 0x50 && fields.at("mTargetPos").type == props::Type::Vector3);
}
#endif

void AFieldIsFoundUpTheClassChain() {
    Fake f;
    const std::uintptr_t root = Dti(f, "MtObject", 0, 4);
    const std::uintptr_t camera = Dti(f, "uCamera", root, 0x80);
    const std::uintptr_t free = Dti(f, "uFreeCamera", camera, 0x90);
    Vtable(f, camera, CreateProperty(f));
    Vtable(f, free, 0);
    const image::Image img = f.Img();
    const dti::Registry reg = dti::Registry::Read(img);
    const auto pos = props::Find(img, reg, *reg.Named("uFreeCamera"), "mCameraPos");
    CHECK(pos && pos->offset == kPosAt);
    CHECK(!props::Find(img, reg, *reg.Named("uFreeCamera"), "mNothing"));
}

#ifndef _WIN64  // 32-bit code shapes
// A createProperty that moves the register holding `this` with an add before
// it stores it as a field's address, then reads fields off the moved register:
// the variant props::Read also accepts, which RE6's build uses. The register
// and the stack slots are this test's own.
void AFieldIsReadAfterAnAddToThis() {
    Fake f;
    std::vector<std::uint8_t> c;
    const auto add = [&](std::initializer_list<int> l) {
        for (int x : l) c.push_back(static_cast<std::uint8_t>(x));
    };
    add({0x8B, 0xF1});              // mov esi, ecx
    add({0x83, 0xC6, 0x40});        // add esi, 40h
    add({0xC7, 0x44, 0x24, 0x08});  // mov dword ptr [esp+8], name
    Le(c, static_cast<std::uint32_t>(f.String("mpParent")));
    add({0xC7, 0x44, 0x24, 0x0C});  // mov dword ptr [esp+0Ch], type
    Le(c, 0x100002u);
    add({0x89, 0x74, 0x24, 0x14});  // mov [esp+14h], esi
    add({0xE8, 0, 0, 0, 0});        // call
    // mParentNo at esi + 4 = +0x44
    add({0x8D, 0x46, 0x04});        // lea eax, [esi+4]
    add({0xC7, 0x44, 0x24, 0x08});  // mov dword ptr [esp+8], name
    Le(c, static_cast<std::uint32_t>(f.String("mParentNo")));
    add({0x89, 0x44, 0x24, 0x14});  // mov [esp+14h], eax
    add({0xE8, 0, 0, 0, 0});        // call
    // mOther at esi - 0x10 = +0x30
    add({0x83, 0xEE, 0x10});        // sub esi, 10h
    add({0xC7, 0x44, 0x24, 0x08});  // mov dword ptr [esp+8], name
    Le(c, static_cast<std::uint32_t>(f.String("mOther")));
    add({0x89, 0x74, 0x24, 0x14});  // mov [esp+14h], esi
    add({0xE8, 0, 0, 0, 0});        // call
    add({0xC3});                    // ret
    const std::uintptr_t cp = f.Code(c);
    const image::Image img = f.Img();
    const auto fields = props::Read(img, cp, Schema(), props::Moved::Read);
    CHECK(fields.count("mpParent") && fields.at("mpParent").offset == 0x40 && fields.at("mpParent").code == 0x100002);
    CHECK(fields.count("mParentNo") && fields.at("mParentNo").offset == 0x44);
    CHECK(fields.count("mOther") && fields.at("mOther").offset == 0x30);
    // Unread, `this` moved by an add stays `this`, as before.
    const auto unread = props::Read(img, cp, Schema());
    CHECK(unread.count("mpParent") && unread.at("mpParent").offset == 0);
}

#endif
// A createProperty registering one field of `type` at `offset`, written out
// by hand as CreateProperty's entries are.
std::uintptr_t CreatePropertyOf(Fake& f, const char* name, std::uint32_t type, std::uint8_t offset) {
#ifdef _WIN64
    Code64 c(f);
    c.Add({0x48, 0x8B, 0xD9});  // mov rbx, rcx
    c.Entry(name, type, offset, 0);
    return c.Done();
#else
    std::vector<std::uint8_t> c{0x8B, 0xF1,                // mov esi, ecx
                                0x8D, 0x46, offset,        // lea eax, [esi+offset]
                                0xC7, 0x44, 0x24, 0x08};   // mov dword ptr [esp+8], name
    Le(c, static_cast<std::uint32_t>(f.String(name)));
    for (int x : {0xC7, 0x44, 0x24, 0x0C}) c.push_back(static_cast<std::uint8_t>(x));  // mov dword ptr [esp+0Ch], type
    Le(c, type);
    for (int x : {0x89, 0x44, 0x24, 0x14,  // mov [esp+14h], eax
                  0xE8, 0, 0, 0, 0,        // call
                  0xC3})                   // ret
        c.push_back(static_cast<std::uint8_t>(x));
    return f.Code(c);
#endif
}

void HowFieldsAreRegisteredIsLearntOffUCamera() {
    Fake f;
    const std::uintptr_t root = Dti(f, "MtObject", 0, 4);
    Vtable(f, Dti(f, "uCamera", root, 0x80), CreateProperty(f));
    const image::Image img = f.Img();
    const dti::Registry reg = dti::Registry::Read(img);
    const dti::PropertySchema& schema = reg.Properties();
    CHECK(schema.slot == 3 && schema.typeAfter == kTypeAfter && schema.fieldAfter == kFieldAfter && schema.types == kTypeNames);
    CHECK(props::TypeName(schema, 0x4000014) == "vector3" && props::TypeName(schema, 0x7FF).empty());
    // A uCamera whose createProperty registers no mTargetPos, or too few fields
    // to tell the entry by, is no answer.
    for (const char* name : {"mCameraPos", "mTargetPos"}) {
        Fake g;
        const std::uintptr_t r = Dti(g, "MtObject", 0, 4);
        Vtable(g, Dti(g, "uCamera", r, 0x80), CreatePropertyOf(g, name, 0x14, 0x50));
        const image::Image gi = g.Img();
        const dti::Registry gr = dti::Registry::Read(gi);
        CHECK(uht::test::Throws([&] { gr.Properties(); }));
    }
    // createProperty at another slot is found there; at two, it is no answer.
    {
        Fake g;
        const std::uintptr_t r = Dti(g, "MtObject", 0, 4);
        const std::uintptr_t cp = CreateProperty(g), stub = g.Code({0xC3});
        const std::uintptr_t vt = Vtable(g, Dti(g, "uCamera", r, 0x80), cp);
        g.PutPtr(vt + 2 * kP, cp);
        g.PutPtr(vt + 3 * kP, stub);
        const image::Image gi = g.Img();
        CHECK(dti::Registry::Read(gi).Properties().slot == 2);
        g.PutPtr(vt + 3 * kP, cp);
        const image::Image gi2 = g.Img();
        const dti::Registry twice = dti::Registry::Read(gi2);
        CHECK(uht::test::Throws([&] { twice.Properties(); }));
    }
    // A type with flags above its code is still its type; a name the table
    // holds twice is its type at its first place only.
    {
        Fake g;
        const std::uintptr_t flagged = CreatePropertyOf(g, "mPos", 0x4000014, 0x30), late = CreatePropertyOf(g, "mLate", 0x15, 0x30);
        const image::Image gi = g.Img();
        const auto pos = props::Read(gi, flagged, Schema());
        CHECK(pos.count("mPos") && pos.at("mPos").type == props::Type::Vector3 && pos.at("mPos").code == 0x4000014);
        dti::PropertySchema twice = Schema();
        twice.types.push_back("bool");
        const auto lateOne = props::Read(gi, late, twice);
        CHECK(lateOne.count("mLate") && lateOne.at("mLate").type == props::Type::Other);
    }
    // Without the table of type names nothing is named.
    Fake bare;
    const std::uintptr_t r = Dti(bare, "MtObject", 0, 4);
    Vtable(bare, Dti(bare, "uCamera", r, 0x80), CreateProperty(bare));
    bare.PutPtr(bare.typeNames, 0);
    const image::Image bi = bare.Img();
    const dti::Registry br = dti::Registry::Read(bi);
    CHECK(uht::test::Throws([&] { br.Properties(); }));
}

void ASystemIsFoundByItsStaticPointer() {
    Fake f;
    const std::uintptr_t root = Dti(f, "MtObject", 0, 4);
    Vtable(f, Dti(f, "uCamera", root, 0x80), CreateProperty(f));
    const std::uintptr_t system = Dti(f, "cSystem", root, 0x20);
    const std::uintptr_t main = Dti(f, "sMain", system, 0x40);
    Vtable(f, system, 0);
    const std::uintptr_t mainVt = Vtable(f, main, CreatePropertyOf(f, "mPause", 0x3, 0x24));
    Vtable(f, Dti(f, "sFlagged", system, 0x40), CreatePropertyOf(f, "mPause", 0x100003, 0x24));
    const image::Image img = f.Img();
    const dti::Registry reg = dti::Registry::Read(img);
    state::Singletons singletons(img, reg);
    // Nothing holds one yet.
    CHECK(singletons.Of(*reg.Named("sMain"), 0) == 0);
    std::vector<std::uint8_t> object(0x40);
    const auto at = reinterpret_cast<std::uintptr_t>(object.data());
    f.PutPtr(at, mainVt);
    const std::uintptr_t slot = f.Rw(kP);
    f.PutPtr(slot, at);
    CHECK(singletons.Of(*reg.Named("sMain"), 0) == at);
    CHECK(singletons.SlotOf(*reg.Named("sMain")) == slot);
    // A class above it finds it too.
    CHECK(singletons.Of(*reg.Named("cSystem"), 0) == at);
    object[0x24] = 1;
    const state::Getter pause = state::Resolve(img, reg, profile::Path{"sMain.mPause"});
    CHECK(pause.field.offset == 0x24 && pause.field.type == props::Type::Bool);
    CHECK(state::ReadField(at, pause.field) == 1.0);
    object[0x24] = 0;
    CHECK(state::ReadField(at, pause.field) == 0.0);
    CHECK(uht::test::Throws([&] { state::Resolve(img, reg, profile::Path{"sMain.mNothing"}); }));
    // A type with flags is read as no number.
    CHECK(uht::test::Throws([&] { state::Resolve(img, reg, profile::Path{"sFlagged.mPause"}); }));
    // Gone again: the slot holds nothing.
    f.PutPtr(slot, 0);
    CHECK(singletons.Of(*reg.Named("sMain"), 0) == 0);
}

#ifndef _WIN64  // 32-bit code shapes
// A loader in the shape FindArchiveFlag matches: a test of a flag's bit, and a
// push of the archive's name a few bytes on.
std::vector<std::uint8_t> LoadsArchive(std::uint32_t disp, std::uint8_t bit, std::uintptr_t name) {
    std::vector<std::uint8_t> b{0xF6, 0x83};  // test byte ptr [ebx + disp], bit
    Le(b, disp);
    b.push_back(bit);
    for (int x : {0x90,   // nop
                  0x90,   // nop
                  0x68})  // push name
        b.push_back(static_cast<std::uint8_t>(x));
    Le(b, static_cast<std::uint32_t>(name));
    b.push_back(0xC3);  // ret
    return b;
}

void AnArchiveFlagIsFoundByTheCodeThatLoadsIt() {
    Fake f;
    const std::uintptr_t versus = f.String("Image\\Archive\\VersusResource");
    f.Code(LoadsArchive(0x1200, 8, versus));
    const image::Image img = f.Img();
    const state::ArchiveFlag flag = state::FindArchiveFlag(img, "Image\\Archive\\VersusResource");
    CHECK(flag.offset == 0x1200 && flag.bit == 8);
    // The tail of the name is not the name.
    CHECK(uht::test::Throws([&] { state::FindArchiveFlag(img, "Archive\\VersusResource"); }));
    CHECK(uht::test::Throws([&] { state::FindArchiveFlag(img, "Image\\Archive\\Nothing"); }));
    // A second load of it after another flag is two answers.
    f.Code(LoadsArchive(0x1200, 4, versus));
    CHECK(uht::test::Throws([&] { state::FindArchiveFlag(f.Img(), "Image\\Archive\\VersusResource"); }));
    // Read as the bit of the byte.
    state::Getter g;
    g.field = props::Field{0, props::Type::U8};
    g.bit = 8;
    std::uint8_t mask[4] = {0x19, 0, 0, 0};
    CHECK(state::Read(reinterpret_cast<std::uintptr_t>(mask), g) == 1.0);
    mask[0] = 0x11;
    CHECK(state::Read(reinterpret_cast<std::uintptr_t>(mask), g) == 0.0);
}

// A switch on the second argument whose two cases push `other` and `name`.
std::uintptr_t SwitchOnArgument(Fake& f, std::uintptr_t name, std::uintptr_t other) {
    const std::uintptr_t at = f.At(Fake::kCode + f.codeUsed + 16);  // after a padding block
    f.Code({0xCC});
    const std::uintptr_t case0 = at + 22, case1 = at + 28;
    const std::uintptr_t table = f.Ro({static_cast<std::uint32_t>(case0), static_cast<std::uint32_t>(case1)});
    std::vector<std::uint8_t> b{0x55,                     // push ebp
                                0x8B, 0xEC,               // mov ebp, esp
                                0x8B, 0x45, 0x0C,         // mov eax, [ebp+0xC]
                                0x83, 0xF8, 0x01,         // cmp eax, 1
                                0x0F, 0x87, 0, 0, 0, 0,   // ja +0
                                0xFF, 0x24, 0x85};        // jmp [eax*4+table]
    Le(b, static_cast<std::uint32_t>(table));
    b.push_back(0x68);  // case 0: push other
    Le(b, static_cast<std::uint32_t>(other));
    b.push_back(0xC3);  // ret
    b.push_back(0x68);  // case 1: push name
    Le(b, static_cast<std::uint32_t>(name));
    b.push_back(0xC3);  // ret
    CHECK(f.Code(b) == at);
    return at;
}

// A call handing `function` the field at `disp`, with the field zeroed on a
// branch first, as the finder has to read through.
void HandsItAField(Fake& f, std::uintptr_t function, std::uint32_t disp) {
    const std::uintptr_t at = f.At(Fake::kCode + f.codeUsed);
    std::vector<std::uint8_t> b{0x8B, 0xBD};  // mov edi, [ebp+disp32]
    Le(b, disp);
    b.insert(b.end(), {0x85, 0xC9,    // test ecx, ecx
                       0x78, 0x02,    // js +2
                       0x33, 0xFF,    // xor edi, edi
                       0x53,          // push ebx
                       0x57,          // push edi
                       0x56,          // push esi
                       0x8B, 0xCD,    // mov ecx, ebp
                       0xE8});        // call function
    Le(b, static_cast<std::uint32_t>(function - (at + b.size() + 4)));
    b.push_back(0xC3);  // ret
    f.Code(b);
}

void AFieldIsFoundByTheSwitchThatReadsIt() {
    Fake f;
    const std::uintptr_t name = f.String("Single player"), other = f.String("Prelude");
    const std::uintptr_t function = SwitchOnArgument(f, name, other);
    HandsItAField(f, function, 0x47C);
    const state::SwitchedField found = state::FindSwitchedField(f.Img(), "Single player");
    CHECK(found.offset == 0x47Cu && found.function == function);
    // The other case names the same switch.
    CHECK(state::FindSwitchedField(f.Img(), "Prelude").offset == 0x47Cu);
    CHECK(uht::test::Throws([&] { state::FindSwitchedField(f.Img(), "Co-Op"); }));
    // A second call handing it another field is two answers.
    HandsItAField(f, function, 0x480);
    CHECK(uht::test::Throws([&] { state::FindSwitchedField(f.Img(), "Single player"); }));
    // A call whose register is loaded, then overwritten before the push, hands it nothing.
    Fake over;
    const std::uintptr_t n3 = over.String("Single player"), o3 = over.String("Prelude");
    const std::uintptr_t f3 = SwitchOnArgument(over, n3, o3);
    {
        const std::uintptr_t at = over.At(Fake::kCode + over.codeUsed);
        std::vector<std::uint8_t> b{0x8B, 0xBD};  // mov edi, [ebp+0x490]
        Le(b, 0x490u);
        b.insert(b.end(), {0x8B, 0xFB,    // mov edi, ebx
                           0x53,          // push ebx
                           0x57,          // push edi
                           0x56,          // push esi
                           0x8B, 0xCD,    // mov ecx, ebp
                           0xE8});        // call
        Le(b, static_cast<std::uint32_t>(f3 - (at + b.size() + 4)));
        b.push_back(0xC3);  // ret
        over.Code(b);
    }
    CHECK(uht::test::Throws([&] { state::FindSwitchedField(over.Img(), "Single player"); }));
    // A call after `mov ecx, [esi+0x54]` has no register pushes to read (the 0x54 is no push esp),
    // so beside a call that does it is not a second answer.
    HandsItAField(over, f3, 0x47C);
    {
        const std::uintptr_t at = over.At(Fake::kCode + over.codeUsed);
        std::vector<std::uint8_t> b{0x8B, 0xBE};  // mov edi, [esi+0x480]
        Le(b, 0x480u);
        b.insert(b.end(), {0x53,              // push ebx
                           0x57,              // push edi
                           0x8B, 0x4E, 0x54,  // mov ecx, [esi+0x54]
                           0xE8});            // call
        Le(b, static_cast<std::uint32_t>(f3 - (at + b.size() + 4)));
        b.push_back(0xC3);  // ret
        over.Code(b);
    }
    CHECK(state::FindSwitchedField(over.Img(), "Single player").offset == 0x47Cu);
    // A switch nobody calls hands it nothing.
    Fake lone;
    const std::uintptr_t n2 = lone.String("Single player"), o2 = lone.String("Prelude");
    SwitchOnArgument(lone, n2, o2);
    CHECK(uht::test::Throws([&] { state::FindSwitchedField(lone.Img(), "Single player"); }));
}

#endif
// Three units on a move line, each a vtable then pointers, the next in pointer slot `next`.
struct Line {
    std::uintptr_t u[3][0x20] = {};
    explicit Line(std::uint32_t next) {
        for (auto& unit : u) unit[0] = 0xAB;
        for (int i = 0; i < 2; ++i) u[i][next] = reinterpret_cast<std::uintptr_t>(u[i + 1]);
    }
    std::uintptr_t At(int i) const { return reinterpret_cast<std::uintptr_t>(u[i]); }
};

void AUnitsNextIsLearntFromItsLine() {
    const auto isUnit = [](std::uintptr_t o) {
        std::uintptr_t vt = 0;
        return mem::ReadPtr(o, vt) && vt == 0xAB;
    };
    // Resident Evil 5 keeps the next at +0x08 (pointer slot 2), Resident Evil 6 at +0x18 (slot 6).
    for (std::uint32_t next : {2u, 6u}) {
        Line line(next);
        const auto found = state::FindNextOffset(line.At(0), line.At(2), isUnit, kP, 0x10 * kP, 64);
        CHECK(found.offset == next * kP && !found.ambiguous);
    }
    // A chain that leaves the units does not reach the last.
    Line broken(2);
    broken.u[1][0] = 0;
    CHECK(state::FindNextOffset(broken.At(0), broken.At(2), isUnit, kP, 0x10 * kP, 64).offset == 0u);
    // Two offsets that both lead there settle nothing.
    Line twice(2);
    for (int i = 0; i < 2; ++i) twice.u[i][3] = twice.At(i + 1);
    const auto both = state::FindNextOffset(twice.At(0), twice.At(2), isUnit, kP, 0x10 * kP, 64);
    CHECK(both.offset == 0u && both.ambiguous);
    // An offset whose chain loops back on itself stops at the first unit seen again.
    Line loop(2);
    loop.u[1][4] = loop.At(0);
    loop.u[0][4] = loop.At(1);
    const auto looped = state::FindNextOffset(loop.At(0), loop.At(2), isUnit, kP, 0x10 * kP, 1 << 30);
    CHECK(looped.offset == 2 * kP && !looped.ambiguous);
}

void TheLiveUnitsAreWalkedOffSUnitsMoveLines() {
    Fake f;
    const std::uintptr_t root = Dti(f, "MtObject", 0, 4);
    Vtable(f, Dti(f, "uCamera", root, 0x80), CreateProperty(f));
    const std::uintptr_t system = Dti(f, "cSystem", root, 0x20);
    const std::uintptr_t sUnit = Dti(f, "sUnit", system, 0x200);
    const std::uintptr_t line = Dti(f, "sUnit::MoveLine", root, 0x20);
    const std::uintptr_t cUnit = Dti(f, "cUnit", root, 0x40);
    const std::uintptr_t player = Dti(f, "uPlayer", cUnit, 0x80);
    const std::uintptr_t enemy = Dti(f, "uEnemy", cUnit, 0x80);
    const std::uintptr_t sUnitVt = Vtable(f, sUnit, 0);
    const std::uintptr_t lineVt = Vtable(f, line, 0);
    const std::uintptr_t playerVt = Vtable(f, player, 0);
    const std::uintptr_t enemyVt = Vtable(f, enemy, 0);
    const image::Image img = f.Img();
    const dti::Registry reg = dti::Registry::Read(img);
    // Two lines in sUnit, RE5's shape: the line's vtable, its first unit, its
    // last; each unit's next in pointer slot 2 (+0x08 in RE5).
    std::uintptr_t units[5][0x10] = {};
    const auto at = [&](int i) { return reinterpret_cast<std::uintptr_t>(units[i]); };
    for (int i : {0, 2, 3}) units[i][0] = playerVt;
    for (int i : {1, 4}) units[i][0] = enemyVt;
    units[0][2] = at(1), units[1][2] = at(2);
    units[3][2] = at(4);
    // As large as the most of sUnit that LineOffsets reads (0x4000 in 64-bit), so it never reads the heap past the object.
    std::vector<std::uintptr_t> object(0x4000 / kP);
    object[0] = sUnitVt;
    object[8] = lineVt, object[9] = at(0), object[10] = at(2);
    object[16] = lineVt, object[17] = at(3), object[18] = at(4);
    f.PutPtr(f.Rw(kP), reinterpret_cast<std::uintptr_t>(object.data()));
    state::Singletons singletons(img, reg);
    const dti::Class& players = *reg.Named("uPlayer");
    CHECK(singletons.LiveUnits(players) == std::vector<std::uintptr_t>({at(0), at(2), at(3)}));
    CHECK(singletons.LiveUnits(*reg.Named("cUnit")).size() == 5u);
    CHECK(singletons.LiveUnits(players, 2) == std::vector<std::uintptr_t>({at(0), at(2)}));
    // A unit is its class's live one.
    CHECK(singletons.Of(players) == at(0));
    CHECK(singletons.Of(*reg.Named("uEnemy")) == at(1));
    // A unit gone from a line is gone from the walk.
    units[1][2] = 0;
    CHECK(singletons.LiveUnits(players) == std::vector<std::uintptr_t>({at(0), at(3)}));
    // A line that is no longer one is not walked.
    object[0x40 / 4] = 0;
    CHECK(singletons.LiveUnits(players) == std::vector<std::uintptr_t>({at(0)}));
}

#ifndef _WIN64  // 32-bit code shapes
void TheHitIsProjectedOntoTheCanvas() {
    // Looking down +z with +y up: the camera's right is forward x up, -x.
    const V3 eye{0, 0, 0}, target{0, 0, 100}, up{0, 1, 0};
    const auto right = reticle::ProjectNdc({-100, 0, 1000}, eye, target, up, 90, 1);
    CHECK(right && uht::test::Near(right->x, 0.1) && uht::test::Near(right->y, 0));
    const auto above = reticle::ProjectNdc({0, 100, 1000}, eye, target, up, 90, 1);
    CHECK(above && uht::test::Near(above->x, 0) && uht::test::Near(above->y, 0.1));
    // The width's FOV is the height's widened by the aspect.
    const auto wide = reticle::ProjectNdc({-100, 0, 1000}, eye, target, up, 90, 2);
    CHECK(wide && uht::test::Near(wide->x, 0.05));
    // On the cockpit's canvas over a 16:9 screen, either fit: a tenth of the way right is 64 units right, a tenth up 36 units up.
    const auto onCanvas = [](const reticle::Move& m, double x, double y) { return uht::test::Near(m.x, x) && uht::test::Near(m.y, y); };
    for (const bool fitHeight : {true, false}) {
        CHECK(onCanvas(reticle::HudMove(*right, rendering::FullPicture(1920, 1080), reticle::SpriteSpace(fitHeight)), 64, 0));
        CHECK(onCanvas(reticle::HudMove(*above, rendering::FullPicture(1920, 1080), reticle::SpriteSpace(fitHeight)), 0, -36));
    }
    CHECK(!reticle::ProjectNdc({0, 0, -1000}, eye, target, up, 90, 1));
    CHECK(!reticle::ProjectNdc({1000, 0, 0}, eye, target, up, 90, 1));
}

// A shooter's object as Resident Evil 5's uPlayer keeps its trace: the eye
// it is cast from at +0x30, then the hit on the level, the 50 m end, the hit
// on the level or a character and the 50 m end again. A copy of the eye's
// height at +0x10 and a point on the aim before the eye are not the trace.
struct Shooter {
    float f[0x30] = {};
    void Put(std::uint32_t at, const V3& p) {
        f[at / 4] = static_cast<float>(p.x);
        f[at / 4 + 1] = static_cast<float>(p.y);
        f[at / 4 + 2] = static_cast<float>(p.z);
    }
    std::uintptr_t At() const { return reinterpret_cast<std::uintptr_t>(f); }
};
const V3 kEye{1000, 160, 3000};
V3 Ahead(double cm, double offX = 0) { return kEye + V3{offX, 0, cm}; }

Shooter AimedAt(double hit, double hitBoth) {
    Shooter s;
    s.Put(0x00, Ahead(250));
    s.Put(0x10, {0, 160, 0});
    s.Put(0x30, kEye);
    s.Put(0x40, Ahead(hit));
    s.Put(0x50, Ahead(5000));
    s.Put(0x60, Ahead(hitBoth));
    s.Put(0x70, Ahead(5000));
    return s;
}

V3 Turned(const V3& eye, double degrees) {
    const double r = degrees * 3.14159265358979323846 / 180;
    return eye + V3{std::sin(r) * 100, 0, std::cos(r) * 100};
}

void TheShotsTraceIsFoundFromTheEye() {
    Shooter s = AimedAt(600, 400);
    const auto t = reticle::FindTrace(s.At(), sizeof(s.f), kEye, Ahead(100));
    CHECK(t && t->from == 0x30u && t->ray.size() == 4u && t->ray.front().at == 0x40u && t->ray.back().at == 0x70u);
    // Aimed elsewhere, nothing on the aim follows the eye.
    CHECK(!reticle::FindTrace(s.At(), sizeof(s.f), kEye, kEye + V3{100, 0, 0}));
    // An eye with one point on the aim after it is not a trace.
    Shooter lone;
    lone.Put(0x30, kEye);
    lone.Put(0x40, Ahead(600));
    CHECK(!reticle::FindTrace(lone.At(), sizeof(lone.f), kEye, Ahead(100)));
    // A second copy of the eye before it: the ray is cast from the last.
    s.Put(0x20, kEye);
    const auto copy = reticle::FindTrace(s.At(), sizeof(s.f), kEye, Ahead(100));
    CHECK(copy && copy->from == 0x30u);
}

void APointMissedWhenTheTraceWasFoundJoinsIt() {
    Shooter s = AimedAt(600, 400);
    s.Put(0x60, Ahead(400, 30));
    auto known = *reticle::FindTrace(s.At(), sizeof(s.f), kEye, Ahead(100));
    CHECK(known.ray.size() == 3u);
    s.Put(0x60, Ahead(400));
    const auto again = reticle::FindTrace(s.At(), sizeof(s.f), kEye, Ahead(100));
    CHECK(again && reticle::Merge(known, *again) == 1u && known.ray.size() == 4u && known.ray[2].at == 0x60u);
    CHECK(reticle::Merge(known, *again) == 0u);
    const auto d = reticle::HitDistance(s.At(), known, kEye, Ahead(100));
    CHECK(d && uht::test::Near(*d, 400, 0.01));
}

void TheShotLandsAtTheNearestPointOnTheTrace() {
    Shooter s = AimedAt(600, 400);
    auto t = *reticle::FindTrace(s.At(), sizeof(s.f), kEye, Ahead(100));
    auto d = reticle::HitDistance(s.At(), t, kEye, Ahead(100));
    CHECK(d && uht::test::Near(*d, 400, 0.01));
    // The camera turned 3 degrees and moved 20 cm since the game traced: the
    // trace is still this aim's.
    const V3 moved = kEye + V3{20, 0, 0};
    d = reticle::HitDistance(s.At(), t, moved, Turned(moved, 3));
    CHECK(d && uht::test::Near(*d, 400, 0.01));
    // Turned 30 degrees, or cast from 2 m away: it is not.
    CHECK(!reticle::HitDistance(s.At(), t, kEye, Turned(kEye, 30)));
    const V3 away = kEye + V3{200, 0, 0};
    CHECK(!reticle::HitDistance(s.At(), t, away, away + V3{0, 0, 100}));
    // Half written, before the hits are known: no distance, not the 50 m end.
    s.Put(0x40, {0.1, 0.2, 0.9});
    s.Put(0x60, {0.1, 0.2, 0.9});
    CHECK(!reticle::HitDistance(s.At(), t, kEye, Ahead(100)));
}

void AShotPastTheTracesEndsIsNotStoppedAtThem() {
    Shooter s = AimedAt(7000, 7000);
    auto t = *reticle::FindTrace(s.At(), sizeof(s.f), kEye, Ahead(100));
    // Nothing has moved yet: the 50 m end is the nearest point.
    auto d = reticle::HitDistance(s.At(), t, kEye, Ahead(100));
    CHECK(d && uht::test::Near(*d, 5000, 0.01));
    // The ends read a frame behind the eye, 30 cm off, stay ends.
    const V3 behind = kEye + V3{30, 0, 0};
    s.Put(0x30, behind);
    for (int i = 0; i < 5; ++i) reticle::HitDistance(s.At(), t, behind, behind + V3{0, 0, 100});
    s.Put(0x30, kEye);
    // The aim rests on a wall 8 m out for a few frames: the hits are the
    // points that move, and the ends no longer stop the shot.
    s.Put(0x40, Ahead(800));
    s.Put(0x60, Ahead(800));
    for (int i = 0; i < reticle::kVariedReads; ++i) d = reticle::HitDistance(s.At(), t, kEye, Ahead(100));
    CHECK(d && uht::test::Near(*d, 800, 0.01));
    s.Put(0x40, Ahead(7000));
    s.Put(0x60, Ahead(7000));
    d = reticle::HitDistance(s.At(), t, kEye, Ahead(100));
    CHECK(d && uht::test::Near(*d, 7000, 0.01));
    // A frame whose hits are half written is no distance, not the end.
    s.Put(0x40, {0.1, 0.2, 0.9});
    s.Put(0x60, {0.1, 0.2, 0.9});
    CHECK(!reticle::HitDistance(s.At(), t, kEye, Ahead(100)));
}

void ANamedHitCountsOnlyOnTheAim() {
    // A point on the aim 5 cm out, the trace's far end, the hit, and a point off the aim.
    const float object[] = {0, 0, 5, 0, 0, 0, 5000, 0, 1, 2, 358, 0, 100, 0, 358, 0};
    const auto at = reinterpret_cast<std::uintptr_t>(object);
    const V3 eye{0, 0, 0}, target{0, 0, 300};
    V3 p;
    CHECK(reticle::OnAim(at + 0x20, eye, target, p) && uht::test::Near(p.z, 358));
    CHECK(!reticle::OnAim(at + 0x30, eye, target, p));
    // 5 cm out is nearer than kNearestCm.
    CHECK(!reticle::OnAim(at, eye, target, p));
    // Aimed elsewhere, it is not on the aim.
    CHECK(!reticle::OnAim(at + 0x20, eye, V3{-300, 0, 0}, p));
    // A float that lines up past kFarthestCm is no hit.
    const float outOfReach[] = {0, 0, 2e5f};
    CHECK(!reticle::OnAim(reinterpret_cast<std::uintptr_t>(outOfReach), eye, target, p));
}

// A HUD unit holding, past some other pointers, a pointer to its parts: four
// objects 0x10 bytes apart with a part's vtable, then one without.
void ThePartsAreFoundInTheirUnit() {
    const std::uint32_t partVt = 0x1234, otherVt = 0x5678;
    alignas(4) std::uint32_t parts[5 * 4] = {};
    for (int i = 0; i < 4; ++i) parts[i * 4] = partVt;
    parts[16] = otherVt;
    const std::uint32_t notPart[1] = {otherVt};
    const std::uint32_t unit[4] = {0, static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(notPart)), 7,
                                   static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(parts))};
    const std::set<std::uint32_t> vts{partVt};
    const auto u = reinterpret_cast<std::uintptr_t>(unit);
    CHECK(reticle::FindParts(u, sizeof(unit), vts) == 0xCu);
    CHECK(!reticle::FindParts(u, 0xC, vts));
    CHECK(reticle::CountParts(reinterpret_cast<std::uintptr_t>(parts), 0x10, vts) == 4);
    CHECK(reticle::CountParts(reinterpret_cast<std::uintptr_t>(notPart), 0x10, vts) == 0);
}

void APartIsMovedOnlyToAFiniteFloat() {
    // y is up on the parts' canvas and down in a move.
    const auto m = reticle::Moved(33, 0, reticle::Move{-100, 20});
    CHECK(m && m->first == -67.0f && m->second == -20.0f);
    CHECK(!reticle::Moved(33, 0, reticle::Move{1e300, 0}));
    CHECK(!reticle::Moved(33, 0, reticle::Move{0, -1e40}));
}

// The start FunctionStart looks for after int3 padding, nops of this test's
// own, then the signature FindPartsBuild searches for, written out by
// instruction.
std::vector<std::uint8_t> BuildsParts(std::uint8_t cmpRm, std::uint8_t movRm, std::uint8_t disp) {
    return {0xCC,                                             // int3
            0x55,                                             // push ebp
            0x8B, 0xEC,                                       // mov ebp, esp
            0x90, 0x90, 0x90, 0x90, 0x90,                     // nop x5
            0x80, cmpRm, disp, 0x00,                          // cmp byte ptr [r + disp], 0
            0x0F, 0x84, 0, 0, 0, 0,                           // je
            0x0F, 0xB6, movRm, static_cast<std::uint8_t>(disp + 1),  // movzx eax, byte ptr [r + disp + 1]
            0x83, 0xE0, 0x07,                                 // and eax, 7
            0x83, 0xF8, 0x07,                                 // cmp eax, 7
            0x0F, 0x87, 0, 0, 0, 0,                           // ja
            0xFF, 0x24, 0x85, 0, 0, 0, 0,                     // jmp dword ptr [eax*4 + table]
            0xC3};                                            // ret
}

void ThePartsMatrixBuildIsFoundByItsShape() {
    Fake f;
    f.Code({0xC3});
    const std::uintptr_t build = f.Code(BuildsParts(0x7E, 0x46, 4)) + 1;
    CHECK(reticle::FindPartsBuild(f.Img(), 4) == build);
    // Another mIsDisp offset, or the byte read through another register, is not it.
    CHECK(uht::test::Throws([&] { reticle::FindPartsBuild(f.Img(), 8); }));
    Fake other;
    other.Code({0xC3});
    other.Code(BuildsParts(0x7E, 0x47, 4));
    CHECK(uht::test::Throws([&] { reticle::FindPartsBuild(other.Img(), 4); }));
    // A second call of the shape is two answers.
    f.Code(BuildsParts(0x7F, 0x47, 4));
    CHECK(uht::test::Throws([&] { reticle::FindPartsBuild(f.Img(), 4); }));
    // Code of the shape in a function with no `push ebp; mov ebp, esp` is not given the function
    // before it: a return lies between that one's prologue and the shape.
    Fake bare;
    std::vector<std::uint8_t> b{0xCC,         // int3
                                0x55,         // push ebp
                                0x8B, 0xEC,   // mov ebp, esp
                                0x5D,         // pop ebp
                                0xC3,         // ret
                                0x56,         // push esi
                                0x8B, 0xF1};  // mov esi, ecx
    std::vector<std::uint8_t> shape = BuildsParts(0x7E, 0x46, 4);
    b.insert(b.end(), shape.begin() + 9, shape.end());
    bare.Code(b);
    CHECK(uht::test::Throws([&] { reticle::FindPartsBuild(bare.Img(), 4); }));
    CHECK(state::FunctionStart(bare.Img(), bare.At(Fake::kCode + 9), 0x100) == 0);
    CHECK(state::FunctionStart(f.Img(), build + 8, 0x100) == build);
}

// The HUD placing a sprite as FindTransform matches it. The flag byte's
// offset and the register stored from are this test's own.
std::vector<std::uint8_t> PlacesASprite(std::uintptr_t at, std::uintptr_t order, std::uintptr_t transform) {
    std::vector<std::uint8_t> b{0x8B, 0xCE,                                // mov ecx, esi
                                0xC6, 0x86, 0x90, 0x00, 0x00, 0x00, 0x00,  // mov byte ptr [esi+0x90], 0
                                0xF3, 0x0F, 0x11, 0x7E, 0x48,              // movss [esi+48h], xmm7
                                0xE8};                                     // call order
    Le(b, static_cast<std::uint32_t>(order - (at + 19)));
    b.insert(b.end(), {0x8B, 0xCE,   // mov ecx, esi
                       0xE8});       // call transform
    Le(b, static_cast<std::uint32_t>(transform - (at + 26)));
    b.push_back(0xC3);
    return b;
}

// A sprite transform that reads its position at `x`, x + 4 and x + 8.
std::uintptr_t ReadsAPosition(Fake& f, std::uint8_t x) {
    return f.Code({0x8B, 0xF1,                                                 // mov esi, ecx
                   0xF3, 0x0F, 0x10, 0x46, x,                                  // movss xmm0, [esi+x]
                   0xF3, 0x0F, 0x10, 0x4E, static_cast<std::uint8_t>(x + 4),  // movss xmm1, [esi+x+4]
                   0xF3, 0x0F, 0x10, 0x56, static_cast<std::uint8_t>(x + 8),  // movss xmm2, [esi+x+8]
                   0xC3});                                                     // ret
}

void TheSpriteTransformIsFoundByTheHudCode() {
    Fake f;
    const std::uintptr_t order = f.Code({0xC3}), transform = ReadsAPosition(f, 0x40);
    const std::uintptr_t at = f.At(Fake::kCode + f.codeUsed);
    f.Code(PlacesASprite(at, order, transform));
    CHECK(reticle::FindTransform(f.Img()) == transform);
    // A write whose z is not the one its transform reads up to is not the HUD placing a sprite.
    const std::uintptr_t elsewhere = ReadsAPosition(f, 0x60);
    const std::uintptr_t at2 = f.At(Fake::kCode + f.codeUsed);
    f.Code(PlacesASprite(at2, order, elsewhere));
    CHECK(reticle::FindTransform(f.Img()) == transform);
    // A call to something that reads no position is passed over.
    const std::uintptr_t nothing = f.Code({0xC3});
    const std::uintptr_t at4 = f.At(Fake::kCode + f.codeUsed);
    f.Code(PlacesASprite(at4, order, nothing));
    CHECK(reticle::FindTransform(f.Img()) == transform);
    // A second place naming another transform is two answers.
    const std::uintptr_t other = ReadsAPosition(f, 0x40);
    const std::uintptr_t at3 = f.At(Fake::kCode + f.codeUsed);
    f.Code(PlacesASprite(at3, order, other));
    CHECK(uht::test::Throws([&] { reticle::FindTransform(f.Img()); }));
    Fake empty;
    CHECK(uht::test::Throws([&] { reticle::FindTransform(empty.Img()); }));
}

// A sprite transform that builds its parent's transform first, in the shape
// FindParentAt matches, after a prologue and `nops` nops of this test's own.
// The built flag's offset is this test's own; the call goes to `callee`.
std::vector<std::uint8_t> BuildsTheParent(std::uintptr_t at, std::uintptr_t callee, std::uint32_t parent, std::size_t nops = 0) {
    std::vector<std::uint8_t> b{0x55,         // push ebp
                                0x8B, 0xEC,   // mov ebp, esp
                                0x56,         // push esi
                                0x8B, 0xF1};  // mov esi, ecx
    b.insert(b.end(), nops, 0x90);  // nop
    b.insert(b.end(), {0x8B, 0x8E});  // mov ecx, [esi+parent]
    Le(b, parent);
    b.insert(b.end(), {0x85, 0xC9});  // test ecx, ecx
    b.insert(b.end(), {0x88, 0x86});  // mov [esi+0x118], al
    Le(b, 0x118);
    b.insert(b.end(), {0x74, 0x05});  // je over the call
    b.push_back(0xE8);                // call callee
    Le(b, static_cast<std::uint32_t>(callee - (at + b.size() + 4)));
    b.push_back(0xC3);  // ret
    return b;
}

void ASpritesParentIsReadOffTheTransform() {
    Fake f;
    const std::uintptr_t at = f.At(Fake::kCode + f.codeUsed);
    f.Code(BuildsTheParent(at, at, 0x110));
    CHECK(reticle::FindParentAt(f.Img(), at) == 0x110);
    // A call to some other function there is not the parent's transform.
    const std::uintptr_t other = f.Code({0xC3});
    const std::uintptr_t at2 = f.At(Fake::kCode + f.codeUsed);
    f.Code(BuildsTheParent(at2, other, 0x110));
    CHECK(uht::test::Throws([&] { reticle::FindParentAt(f.Img(), at2); }));
    // The shape starting past the first kParentSpan bytes is not looked for.
    Fake distant;
    const std::uintptr_t at3 = distant.At(Fake::kCode + distant.codeUsed);
    distant.Code(BuildsTheParent(at3, at3, 0x110, reticle::kParentSpan));
    CHECK(uht::test::Throws([&] { reticle::FindParentAt(distant.Img(), at3); }));
}

// The position is the first three floats the transform loads off the sprite,
// through a copy of `this`; loads off another register do not count.
void ASpritesPositionIsReadOffTheTransform() {
    Fake f;
    const std::uintptr_t at = f.Code({0x8B, 0xF1,                    // mov esi, ecx
                                      0xF3, 0x0F, 0x10, 0x40, 0x10,  // movss xmm0, [eax+10h]
                                      0xF3, 0x0F, 0x10, 0x46, 0x60,  // movss xmm0, [esi+60h]
                                      0xF3, 0x0F, 0x11, 0x04, 0x24,  // movss [esp], xmm0
                                      0xF3, 0x0F, 0x10, 0x4E, 0x64,  // movss xmm1, [esi+64h]
                                      0xF3, 0x0F, 0x10, 0x56, 0x68,  // movss xmm2, [esi+68h]
                                      0xC3});
    const reticle::Position p = reticle::FindPosition(f.Img(), at);
    CHECK(p.x == 0x60 && p.y == 0x64);
    // Three loads that are not one vector's x, y and z.
    const std::uintptr_t apart = f.Code({0xF3, 0x0F, 0x10, 0x41, 0x50,  // movss xmm0, [ecx+50h]
                                         0xF3, 0x0F, 0x10, 0x49, 0x58,  // movss xmm1, [ecx+58h]
                                         0xF3, 0x0F, 0x10, 0x51, 0x5C,  // movss xmm2, [ecx+5Ch]
                                         0xC3});
    CHECK(uht::test::Throws([&] { reticle::FindPosition(f.Img(), apart); }));
    // Loads off ECX once a call has taken it, or once it is loaded from the sprite, are not the sprite's.
    const std::uintptr_t afterCall = f.Code({0xE8, 0x00, 0x00, 0x00, 0x00,      // call
                                             0xF3, 0x0F, 0x10, 0x41, 0x50,      // movss xmm0, [ecx+50h]
                                             0xF3, 0x0F, 0x10, 0x49, 0x54,      // movss xmm1, [ecx+54h]
                                             0xF3, 0x0F, 0x10, 0x51, 0x58,      // movss xmm2, [ecx+58h]
                                             0xC3});
    CHECK(uht::test::Throws([&] { reticle::FindPosition(f.Img(), afterCall); }));
    const std::uintptr_t reloaded = f.Code({0x8B, 0x49, 0x10,                  // mov ecx, [ecx+10h]
                                            0xF3, 0x0F, 0x10, 0x41, 0x50,      // movss xmm0, [ecx+50h]
                                            0xF3, 0x0F, 0x10, 0x49, 0x54,      // movss xmm1, [ecx+54h]
                                            0xF3, 0x0F, 0x10, 0x51, 0x58,      // movss xmm2, [ecx+58h]
                                            0xC3});
    CHECK(uht::test::Throws([&] { reticle::FindPosition(f.Img(), reloaded); }));
    // Fewer than three within kPositionSpan.
    const std::uintptr_t two = f.Code({0xF3, 0x0F, 0x10, 0x41, 0x50, 0xF3, 0x0F, 0x10, 0x49, 0x54, 0xC3});
    CHECK(uht::test::Throws([&] { reticle::FindPosition(f.Img(), two); }));
}

// The classes the move is looked for in: uCameraBase under uCamera, the play
// camera under it. `baseMore` and `ctrlMore` are the slots after getDTI.
struct Cameras {
    Fake f;
    std::uintptr_t ctrl = 0, base = 0;
    Cameras() {
        const std::uintptr_t root = Dti(f, "MtObject", 0, 4);
        const std::uintptr_t unit = Dti(f, "cUnit", root, 0x40);
        const std::uintptr_t camera = Dti(f, "uCamera", unit, 0x80);
        base = Dti(f, "uCameraBase", camera, 0x100);
        ctrl = Dti(f, "uCameraCtrl", base, 0x200);
        Vtable(f, camera, CreateProperty(f));
    }
    // A thiscall: `mov esi, ecx`, then `body`, then ret.
    std::uintptr_t Fn(std::vector<std::uint8_t> body, std::uintptr_t callee = 0) {
        const std::uintptr_t at = f.NextCode();
        std::vector<std::uint8_t> b{0x8B, 0xF1};  // mov esi, ecx
        b.insert(b.end(), body.begin(), body.end());
        if (callee) {
            b.push_back(0xE8);  // call callee
            Le(b, static_cast<std::uint32_t>(callee - (at + b.size() + 4)));
        }
        b.push_back(0xC3);
        return f.Code(b);
    }
    std::optional<fps::Move> Find(std::initializer_list<std::uintptr_t> baseMore, std::initializer_list<std::uintptr_t> ctrlMore, std::string& why) {
        Vtable(f, base, 0, baseMore);
        Vtable(f, ctrl, 0, ctrlMore);
        const image::Image img = f.Img();
        const dti::Registry reg = dti::Registry::Read(img);
        return fps::FindMove(img, reg, *reg.Named("uCameraCtrl"), kPosAt, why);
    }
};

// A status bit is the one every named action's function in a slot sets
// through an OR-setter and the '!' action's does not.
void TheStatusBitIsFoundByTheActionsThatSetIt() {
    struct Actions {
        Fake f;
        std::uintptr_t root = Dti(f, "MtObject", 0, 4), setter = 0, plain = 0;
        Actions() {
            Vtable(f, Dti(f, "uCamera", root, 0x80), CreateProperty(f));
            setter = f.Code({0x8B, 0x44, 0x24, 0x04, 0x09, 0x81, 0x68, 0x4E, 0, 0, 0xC2, 0x08, 0x00});  // mov eax, [esp+4]; or [ecx+4E68h], eax; ret 8
            plain = f.Code({0x8B, 0x44, 0x24, 0x04, 0x89, 0x81, 0x68, 0x4E, 0, 0, 0xC2, 0x08, 0x00});   // a mov in place of the or
        }
        // push 0; push bits; call `callee`; ret.
        std::uintptr_t Sets(std::uint8_t bits, std::uintptr_t callee) {
            const std::uintptr_t at = f.NextCode();
            std::vector<std::uint8_t> b{0x6A, 0x00, 0x6A, bits, 0xE8};
            Rel(b, at, callee);
            b.push_back(0xC3);
            return f.Code(b);
        }
        void Class(const char* name, std::initializer_list<std::uintptr_t> slots) { Vtable(f, Dti(f, name, root, 0x40), 0, slots); }
        status::Flag Find(const std::vector<std::string>& set, const std::vector<std::string>& clear, std::uint32_t size = 0x5000) {
            const image::Image img = f.Img();
            const dti::Registry reg = dti::Registry::Read(img);
            return status::Find(img, reg, set, clear, size);
        }
    };
    Actions a;
    // Bit 2 is both ready actions' own; bit 4 is set by every action as it finishes, the lowering one too.
    const std::uintptr_t finish = a.Sets(0x10, a.setter);
    a.Class("cReady", {a.Sets(0x0C, a.setter), finish});
    a.Class("cLoop", {a.Sets(0x24, a.setter), finish});
    a.Class("cEnd", {a.Sets(0x48, a.setter), finish});
    a.Class("cOther", {a.Sets(0x04, a.plain), finish});
    const status::Flag found = a.Find({"cReady", "cLoop"}, {"cEnd"});
    CHECK(found.offset == 0x4E68 && found.mask == 4);
    CHECK(uht::test::Throws([&] { a.Find({"cReady", "cLoop"}, {}); }));
    // Bits set past a ret a forward branch skips are the function's; those past its last ret are not.
    const auto after = [&](std::vector<std::uint8_t> b) {
        const std::uintptr_t at = a.f.NextCode();
        b.insert(b.end(), {0x6A, 0x00, 0x6A, 0x04, 0xE8});
        Rel(b, at, a.setter);
        b.push_back(0xC3);
        return a.f.Code(b);
    };
    a.Class("cBranch", {after({0x85, 0xC0, 0x75, 0x01, 0xC3})});  // test eax, eax; jnz over the ret
    a.Class("cPast", {after({0xC3})});
    CHECK(a.Find({"cReady", "cBranch"}, {"cEnd"}).mask == 4);
    CHECK(uht::test::Throws([&] { a.Find({"cReady", "cPast"}, {"cEnd"}); }));
    CHECK(uht::test::Throws([&] { a.Find({"cReady", "cOther"}, {"cEnd"}); }));
    CHECK(uht::test::Throws([&] { a.Find({"cReady", "cNone"}, {"cEnd"}); }));
    CHECK(uht::test::Throws([&] { a.Find({"cReady", "cLoop"}, {"cEnd"}, 0x4E68); }));
}

// The play camera's move is the slot of its own that stores this->eye, or,
// where none does, the one that calls with ECX = this a function that does.
void ThePlayCamerasMoveIsFoundByTheEyeItStores() {
    const std::vector<std::uint8_t> storesEye{0xF3, 0x0F, 0x11, 0x46, 0x54};  // movss [esi+54h], xmm0
    const std::vector<std::uint8_t> thisInEcx{0x8B, 0xCE};                    // mov ecx, esi
    std::string why;
    {
        Cameras c;
        const std::uintptr_t shared = c.Fn({});
        const std::uintptr_t move = c.Fn(storesEye);
        const auto m = c.Find({shared, shared}, {shared, c.Fn({}), c.Fn({}), move}, why);
        CHECK(m && m->slot == 8 && m->function == move && m->storer == move);
    }
    {
        // fstp dword ptr [edi+50h], with edi a copy of ecx.
        Cameras c;
        const std::uintptr_t writer = c.f.Code({0x8B, 0xF9, 0xD9, 0x5F, 0x50, 0xC3});
        const std::uintptr_t move = c.Fn(thisInEcx, writer);
        const auto m = c.Find({c.Fn({})}, {move, c.Fn({})}, why);
        CHECK(m && m->slot == 5 && m->function == move && m->storer == writer);
    }
    {
        // One slot that stores the eye itself and another that calls a function that does: none is taken.
        Cameras c;
        const std::uintptr_t writer = c.f.Code({0xF3, 0x0F, 0x11, 0x41, 0x50, 0xC3});
        const auto m = c.Find({c.Fn({})}, {c.Fn(thisInEcx, writer), c.Fn(storesEye)}, why);
        CHECK(!m && why.find("1 slots of its own") != std::string::npos && why.find("and 1 that call") != std::string::npos);
    }
    {
        // A store after the function's last ret, with no int3 before it, is the next function's.
        Cameras c;
        const std::uintptr_t tail = c.f.Code({0x8B, 0xF1, 0xC3, 0x89, 0x46, 0x50, 0xC3});
        const auto m = c.Find({c.Fn({})}, {tail}, why);
        CHECK(!m);
        // A ret skipped by a forward branch is not the end: the store after it is the function's.
        Cameras d;
        const std::uintptr_t branchy = d.f.Code({0x8B, 0xF1, 0x85, 0xC0, 0x75, 0x01, 0xC3, 0x89, 0x46, 0x50, 0xC3});  // jnz over the ret
        const auto n = d.Find({d.Fn({})}, {branchy}, why);
        CHECK(n && n->function == branchy);
    }
    {
        // A tail jump with ECX = this to a function just ahead that stores the eye.
        Cameras c;
        const std::uintptr_t at = c.f.NextCode();
        std::vector<std::uint8_t> b{0x8B, 0xF1, 0x8B, 0xCE, 0xE9};  // mov esi, ecx; mov ecx, esi; jmp writer
        const std::uintptr_t writer = at + 16;
        Le(b, static_cast<std::uint32_t>(writer - (at + b.size() + 4)));
        const std::uintptr_t move = c.f.Code(b);
        CHECK(c.f.Code({0xF3, 0x0F, 0x11, 0x41, 0x50, 0xC3}) == writer);
        const auto m = c.Find({c.Fn({})}, {move}, why);
        CHECK(m && m->function == move && m->storer == writer);
    }
    {
        // mov ch, al writes ECX: what is called after it is not called on this.
        Cameras c;
        const std::uintptr_t writer = c.f.Code({0xF3, 0x0F, 0x11, 0x41, 0x50, 0xC3});
        const auto m = c.Find({c.Fn({})}, {c.Fn({0x8A, 0xE8}, writer)}, why);
        CHECK(!m);
    }
    {
        // A slot taken from the parent is not the play camera's own move.
        Cameras c;
        const std::uintptr_t inherited = c.Fn(storesEye);
        const auto m = c.Find({inherited}, {inherited, c.Fn({})}, why);
        CHECK(!m && why.find("0 slots") != std::string::npos);
    }
    {
        // Two slots of its own that store the eye: none is taken.
        Cameras c;
        const auto m = c.Find({c.Fn({})}, {c.Fn(storesEye), c.Fn(storesEye)}, why);
        CHECK(!m && why.find("2 slots") != std::string::npos);
    }
    {
        // ECX written before the call (mov ecx, [eax]): the callee is not called on this.
        Cameras c;
        const std::uintptr_t writer = c.f.Code({0xF3, 0x0F, 0x11, 0x41, 0x50, 0xC3});
        const auto m = c.Find({c.Fn({})}, {c.Fn({0x8B, 0x08}, writer)}, why);
        CHECK(!m);
    }
    {
        // A store past the eye's three floats, or through a register written over, is not the eye's.
        Cameras c;
        const auto m = c.Find({c.Fn({})}, {c.Fn({0xF3, 0x0F, 0x11, 0x46, 0x5C}), c.Fn({0x8B, 0x36, 0xF3, 0x0F, 0x11, 0x46, 0x50})}, why);
        CHECK(!m);
    }
}

// A crosshair update that eases onto its anchor, in the shape FindCockpit
// matches, after a prologue FunctionStart walks back to and, with `table`, the
// switch on the mode. The nops and the registers are this test's own.
std::vector<std::uint8_t> EasesTheCrosshair(std::uint32_t mode, std::uint32_t rate, std::uint32_t rate3, std::uint32_t x, std::uint32_t yRead,
                                            std::uintptr_t table = 0) {
    std::vector<std::uint8_t> b{0xCC,         // int3
                                0x55,         // push ebp
                                0x8B, 0xEC,   // mov ebp, esp
                                0x90,         // nop
                                0x90};        // nop
    if (table) {
        b.insert(b.end(), {0x8A, 0x87});        // mov al, byte ptr [edi+mode]
        Le(b, mode);
        b.insert(b.end(), {0x0F, 0xB6, 0xC8,    // movzx ecx, al
                           0x83, 0xF9, 0x03,    // cmp ecx, 3
                           0x77, 0x07,          // ja over the jump
                           0xFF, 0x24, 0x8D});  // jmp dword ptr [ecx*4+table]
        Le(b, static_cast<std::uint32_t>(table));
    }
    b.insert(b.end(), {0x80, 0xBF});  // cmp byte ptr [edi+mode], 3
    Le(b, mode);
    b.push_back(0x03);
    b.insert(b.end(), {0xF3, 0x0F, 0x10, 0x87});  // movss xmm0, [edi+rate]
    Le(b, rate);
    b.insert(b.end(), {0x75, 0x08});              // jne over the next
    b.insert(b.end(), {0xF3, 0x0F, 0x10, 0x87});  // movss xmm0, [edi+rate3]
    Le(b, rate3);
    b.insert(b.end(), {0xF3, 0x0F, 0x10, 0xB7});  // movss xmm6, [edi+x]
    Le(b, x);
    b.insert(b.end(), {0x90, 0x90, 0x90, 0x90});  // nop x4
    b.insert(b.end(), {0xF3, 0x0F, 0x10, 0x97});  // movss xmm2, [edi+yRead]
    Le(b, yRead);
    b.push_back(0xC3);  // ret
    return b;
}

std::uintptr_t CaseTable(Fake& f, std::initializer_list<std::uintptr_t> cases) {
    std::vector<std::uint32_t> words;
    for (std::uintptr_t c : cases) words.push_back(static_cast<std::uint32_t>(c));
    return f.Ro(words);
}

void TheCockpitsAnchorIsFoundByItsEasing() {
    Fake f;
    const std::uintptr_t centre = f.Code({0xC3}), projected = f.Code({0xC3});
    const std::uintptr_t table = CaseTable(f, {centre, projected, centre, projected});
    const std::uintptr_t update = f.Code(EasesTheCrosshair(0x205, 0x210, 0x214, 0x208, 0x20C, table)) + 1;
    const reticle::Cockpit c = reticle::FindCockpit(f.Img());
    CHECK(c.update == update);
    CHECK(c.mode == 0x205 && c.anchorX == 0x208 && c.anchorY == 0x20C);
    // The modes the switch sends where it sends mode 3.
    CHECK(c.Projects(1) && c.Projects(3) && !c.Projects(0) && !c.Projects(2) && !c.Projects(4));
    {
        Fake other;
        const std::uintptr_t a = other.Code({0xC3}), b = other.Code({0xC3});
        other.Code(EasesTheCrosshair(0x205, 0x210, 0x214, 0x208, 0x20C, CaseTable(other, {b, a, a, b})));
        const reticle::Cockpit o = reticle::FindCockpit(other.Img());
        CHECK(o.Projects(0) && o.Projects(3) && !o.Projects(1) && !o.Projects(2));
    }
    // With no switch on the mode, which modes project is not known.
    Fake noSwitch;
    noSwitch.Code(EasesTheCrosshair(0x205, 0x210, 0x214, 0x208, 0x20C));
    CHECK(uht::test::Throws([&] { reticle::FindCockpit(noSwitch.Img()); }));
    // The mode 3 rate not next to the other's, or y not read beside x, is not it.
    Fake apart;
    apart.Code(EasesTheCrosshair(0x205, 0x210, 0x218, 0x208, 0x20C, CaseTable(apart, {centre, projected, centre, projected})));
    CHECK(uht::test::Throws([&] { reticle::FindCockpit(apart.Img()); }));
    Fake noY;
    noY.Code(EasesTheCrosshair(0x205, 0x210, 0x214, 0x208, 0x210, CaseTable(noY, {centre, projected, centre, projected})));
    CHECK(uht::test::Throws([&] { reticle::FindCockpit(noY.Img()); }));
    // The shape in a second function is two answers.
    f.Code(EasesTheCrosshair(0x205, 0x210, 0x214, 0x208, 0x20C, table));
    CHECK(uht::test::Throws([&] { reticle::FindCockpit(f.Img()); }));
}

std::uint32_t FloatBits(float v) {
    std::uint32_t b = 0;
    std::memcpy(&b, &v, sizeof b);
    return b;
}

// The cockpit's pick of how its canvas is fitted, in the shape FindCanvasFit
// matches: the static pointer loaded, its byte compared with 0, `between`, and
// the jump (`je`, 0x84) over the height fit's multiply by the float at
// `nineSixteenths` to a compare of the cockpit's dword at +`split` with 0
// (none when `split` is 0) and the width fit's load of the float at
// `sixteenNinths`. The registers and what is around it are this test's own.
std::vector<std::uint8_t> PicksTheFit(std::uint32_t settings, std::uint32_t flag, std::uintptr_t nineSixteenths, std::uintptr_t sixteenNinths,
                                      const std::vector<std::uint8_t>& between = {0x0F, 0x28, 0xCB}, std::uint8_t je = 0x84,
                                      std::uint32_t split = 0xE0) {
    std::vector<std::uint8_t> b{0xCC, 0x55, 0x8B, 0xEC};  // int3; push ebp; mov ebp, esp
    b.insert(b.end(), {0x8B, 0x0D});                      // mov ecx, [settings]
    Le(b, settings);
    b.insert(b.end(), {0x80, 0xB9});  // cmp byte ptr [ecx+flag], 0
    Le(b, flag);
    b.push_back(0x00);
    b.insert(b.end(), between.begin(), between.end());
    std::vector<std::uint8_t> height{0xF3, 0x0F, 0x59, 0x0D};  // mulss xmm1, [9/16]
    Le(height, static_cast<std::uint32_t>(nineSixteenths));
    height.insert(height.end(), {0x90, 0x90});
    b.insert(b.end(), {0x0F, je});  // je over the height fit
    Le(b, static_cast<std::uint32_t>(height.size()));
    b.insert(b.end(), height.begin(), height.end());
    if (split) {
        b.insert(b.end(), {0x83, 0xBF});  // cmp dword ptr [edi+split], 0
        Le(b, split);
        b.push_back(0x00);
    }
    b.insert(b.end(), {0xF3, 0x0F, 0x10, 0x0D});  // movss xmm1, [16/9]
    Le(b, static_cast<std::uint32_t>(sixteenNinths));
    b.push_back(0xC3);
    return b;
}

struct FitConstants {
    std::uintptr_t nine = 0, sixteen = 0, one = 0;
    explicit FitConstants(Fake& f)
        : nine(f.Ro({FloatBits(0.5625f)})), sixteen(f.Ro({FloatBits(16.0f / 9)})), one(f.Ro({FloatBits(1.0f)})) {}
};

void TheCanvasFitIsFoundInTheCockpit() {
    {
        Fake f;
        const FitConstants c(f);
        const std::uintptr_t update = f.Code(PicksTheFit(0x123457C, 0x3064, c.nine, c.sixteen)) + 1;
        const reticle::CanvasFit fit = reticle::FindCanvasFit(f.Img(), update);
        CHECK(fit.settings == 0x123457C && fit.flag == 0x3064 && fit.split == 0xE0);
    }
    {
        // Float arithmetic and a float stored between the compare and the jump leave its flags.
        Fake f;
        const FitConstants c(f);
        const std::uintptr_t update =
            f.Code(PicksTheFit(0x123457C, 0x3064, c.nine, c.sixteen, {0xF3, 0x0F, 0x59, 0xC1, 0xF3, 0x0F, 0x11, 0x44, 0x24, 0x24})) + 1;
        CHECK(reticle::FindCanvasFit(f.Img(), update).flag == 0x3064);
    }
    // A jne, a test of its own before the jump, either constant not there, or no compare of the split dword is not it.
    const auto refused = [](auto build) {
        Fake f;
        const FitConstants c(f);
        const std::uintptr_t update = f.Code(build(c)) + 1;
        return uht::test::Throws([&] { reticle::FindCanvasFit(f.Img(), update); });
    };
    CHECK(refused([](const FitConstants& c) { return PicksTheFit(0x123457C, 0x3064, c.nine, c.sixteen, {0x0F, 0x28, 0xCB}, 0x85); }));
    CHECK(refused([](const FitConstants& c) { return PicksTheFit(0x123457C, 0x3064, c.nine, c.sixteen, {0x85, 0xC0}); }));
    CHECK(refused([](const FitConstants& c) { return PicksTheFit(0x123457C, 0x3064, c.one, c.sixteen); }));
    CHECK(refused([](const FitConstants& c) { return PicksTheFit(0x123457C, 0x3064, c.nine, c.one); }));
    CHECK(refused([](const FitConstants& c) { return PicksTheFit(0x123457C, 0x3064, c.nine, c.sixteen, {0x0F, 0x28, 0xCB}, 0x84, 0); }));
    // The pick made twice is two answers.
    CHECK(refused([](const FitConstants& c) {
        std::vector<std::uint8_t> b = PicksTheFit(0x123457C, 0x3064, c.nine, c.sixteen);
        b.pop_back();
        const std::vector<std::uint8_t> again = PicksTheFit(0x1234580, 0x3068, c.nine, c.sixteen);
        b.insert(b.end(), again.begin(), again.end());
        return b;
    }));
}

// The call that says whether the camera system's split layout is the one
// that scales by the screen's shape, as re5dx9.exe 0x763170 holds it.
std::vector<std::uint8_t> AsksTheLayout(std::uint32_t on, std::uint32_t off) {
    std::vector<std::uint8_t> b{0x80, 0xB9};  // cmp byte ptr [ecx+on], 0
    Le(b, on);
    b.insert(b.end(), {0x00, 0x74, 0x0C, 0x80, 0xB9});  // je to the clear answer; cmp byte ptr [ecx+off], 0
    Le(b, off);
    b.insert(b.end(), {0x00, 0x75, 0x03, 0xB0, 0x01, 0xC3, 0x32, 0xC0, 0xC3});  // jne; mov al, 1; ret; xor al, al; ret
    return b;
}

// A cockpit's crosshair update in the shapes FindSplitFit matches, as
// re5dx9.exe 0x9F2280 holds them: the cockpit copied out of ecx and its player
// loaded off it, the screen's size read off a static pointer, and the split
// compare followed by the call to `layout`, the side byte's compare and the
// two constants' loads. `at` is where the code is placed.
std::vector<std::uint8_t> LaysOutTheSplit(std::uintptr_t at, std::uintptr_t layout, std::uintptr_t k0, std::uintptr_t k1, std::uint32_t screen,
                                          std::uint8_t sideOp = 0x38) {
    std::vector<std::uint8_t> b{0x8B, 0xF9, 0x8B, 0x9F};  // mov edi, ecx; mov ebx, [edi+player]
    Le(b, 0x1A0);
    b.push_back(0xA1);  // mov eax, [screen]
    Le(b, screen);
    b.insert(b.end(), {0x0F, 0x28, 0xC1, 0x8B, 0x70, 0x50, 0x8B, 0x58, 0x54});  // movaps; mov esi, [eax+0x50]; mov ebx, [eax+0x54]
    b.insert(b.end(), {0x83, 0xBF});                                            // cmp dword ptr [edi+split], 0
    Le(b, 0xE0);
    b.insert(b.end(), {0x00, 0x0F, 0x84});  // je
    Le(b, 0);
    b.push_back(0xE8);  // call layout
    Le(b, static_cast<std::uint32_t>(layout - (at + b.size() + 4)));
    b.insert(b.end(), {0x84, 0xC0, 0x75, 0x00, sideOp, 0x87});  // test al, al; jne; cmp byte ptr [edi+side], al
    Le(b, 0x1AA);
    b.insert(b.end(), {0x75, 0x00, 0xF3, 0x0F, 0x10, 0x05});  // jne; movss xmm0, [k0]
    Le(b, static_cast<std::uint32_t>(k0));
    b.insert(b.end(), {0xEB, 0x08, 0xF3, 0x0F, 0x10, 0x05});  // jmp; movss xmm0, [k1]
    Le(b, static_cast<std::uint32_t>(k1));
    b.push_back(0xC3);
    return b;
}

void TheSplitFitIsFoundInTheCockpit() {
    {
        Fake f;
        const std::uintptr_t k0 = f.Ro({FloatBits(1.009375f)}), k1 = f.Ro({FloatBits(0.990625f)});
        const std::uintptr_t layout = f.Code(AsksTheLayout(0x3084, 0x3085));
        const std::uintptr_t at = f.NextCode();
        CHECK(f.Code(LaysOutTheSplit(at, layout, k0, k1, 0x12345D4)) == at);
        const reticle::SplitFit fit = reticle::FindSplitFit(f.Img(), at, 0xE0);
        CHECK(fit.player == 0x1A0 && fit.side == 0x1AA && fit.layoutOn == 0x3084 && fit.layoutOff == 0x3085);
        CHECK(fit.screen == 0x12345D4 && fit.screenW == 0x50 && fit.screenH == 0x54);
        CHECK(std::fabs(fit.sideClear - 1.009375) < 1e-6 && std::fabs(fit.sideSet - 0.990625) < 1e-6);
        // Another split dword is not compared there.
        CHECK(uht::test::Throws([&] { reticle::FindSplitFit(f.Img(), at, 0xE4); }));
    }
    {
        // The side byte compared with another register than al is not it.
        Fake f;
        const std::uintptr_t k0 = f.Ro({FloatBits(1.009375f)}), k1 = f.Ro({FloatBits(0.990625f)});
        const std::uintptr_t layout = f.Code(AsksTheLayout(0x3084, 0x3085));
        const std::uintptr_t at = f.NextCode();
        std::vector<std::uint8_t> b = LaysOutTheSplit(at, layout, k0, k1, 0x12345D4);
        // cmp byte ptr [edi+side], cl
        const std::vector<std::uint8_t> sideAl{0x38, 0x87};
        const auto side = std::search(b.begin(), b.end(), sideAl.begin(), sideAl.end());
        CHECK(side != b.end());
        *(side + 1) = 0x8F;
        f.Code(b);
        CHECK(uht::test::Throws([&] { reticle::FindSplitFit(f.Img(), at, 0xE0); }));
    }
    {
        // A register overwritten between its load or copy and the read off it, or a cockpit in a register a call does not
        // keep, is not it.
        const auto patched = [](std::vector<std::uint8_t> from, std::vector<std::uint8_t> to) {
            Fake f;
            const std::uintptr_t k0 = f.Ro({FloatBits(1.009375f)}), k1 = f.Ro({FloatBits(0.990625f)});
            const std::uintptr_t layout = f.Code(AsksTheLayout(0x3084, 0x3085));
            const std::uintptr_t at = f.NextCode();
            std::vector<std::uint8_t> b = LaysOutTheSplit(at, layout, k0, k1, 0x12345D4);
            const auto it = std::search(b.begin(), b.end(), from.begin(), from.end());
            CHECK(it != b.end());
            if (it != b.end()) std::copy(to.begin(), to.end(), it);
            f.Code(b);
            return uht::test::Throws([&] { reticle::FindSplitFit(f.Img(), at, 0xE0); });
        };
        // movaps xmm0, xmm1 made mov eax, ecx; nop: the screen object is lost before its size is read.
        CHECK(patched({0x0F, 0x28, 0xC1}, {0x8B, 0xC1, 0x90}));
        // mov edi, ecx made mov eax, ecx: the copy is lost to the screen's load before a read off it.
        CHECK(patched({0x8B, 0xF9, 0x8B, 0x9F}, {0x8B, 0xC1, 0x8B, 0x9F}));
        // cmp dword [eax+split], 0 and cmp byte [eax+side], al: eax does not live through the call between them.
        Fake f;
        const std::uintptr_t k0 = f.Ro({FloatBits(1.009375f)}), k1 = f.Ro({FloatBits(0.990625f)});
        const std::uintptr_t layout = f.Code(AsksTheLayout(0x3084, 0x3085));
        const std::uintptr_t at = f.NextCode();
        std::vector<std::uint8_t> b = LaysOutTheSplit(at, layout, k0, k1, 0x12345D4);
        const std::vector<std::uint8_t> cmp{0x83, 0xBF}, side{0x38, 0x87};
        *(std::search(b.begin(), b.end(), cmp.begin(), cmp.end()) + 1) = 0xB8;
        *(std::search(b.begin(), b.end(), side.begin(), side.end()) + 1) = 0x80;
        f.Code(b);
        CHECK(uht::test::Throws([&] { reticle::FindSplitFit(f.Img(), at, 0xE0); }));
    }
    {
        // A call that is not the layout's two bytes is not it.
        Fake f;
        const std::uintptr_t k0 = f.Ro({FloatBits(1.009375f)}), k1 = f.Ro({FloatBits(0.990625f)});
        const std::uintptr_t layout = f.Code({0xB0, 0x01, 0xC3});
        const std::uintptr_t at = f.NextCode();
        f.Code(LaysOutTheSplit(at, layout, k0, k1, 0x12345D4));
        CHECK(uht::test::Throws([&] { reticle::FindSplitFit(f.Img(), at, 0xE0); }));
    }
}

void TheSplitPanelMapsAsTheCockpitDoes() {
    reticle::SplitFit fit;
    fit.sideClear = 1.009375;
    fit.sideSet = 0.990625;
    // The width fit (16:9 and narrower) leaves the width as it is.
    CHECK(reticle::SplitScale(fit, false, true, false, true, 1280, 720) == 1);
    // The height fit scales by the screen's shape over 16:9 in one layout, by the side's constant in the other.
    CHECK(std::fabs(reticle::SplitScale(fit, true, true, false, false, 2560, 1080) - 2560.0 / 1080 * 9 / 16) < 1e-12);
    CHECK(reticle::SplitScale(fit, true, false, false, false, 2560, 1080) == 1.009375);
    CHECK(reticle::SplitScale(fit, true, true, true, true, 2560, 1080) == 0.990625);
    // An 800x360 panel of a 1280x720 screen, unscaled: the clean aim rests at the panel's centre in canvas units,
    // and the panel's right edge (ndc x 1) and top edge (ndc y 1) are half a panel away.
    const reticle::SplitCanvas m = reticle::SplitMap(1, 1280, 720, 800, 360);
    CHECK(uht::test::Near(m.restX, 400) && uht::test::Near(m.restY, 180));
    const reticle::Move right = m.At({1, 0}), up = m.At({0, 1});
    CHECK(uht::test::Near(right.x, 400) && uht::test::Near(right.y, 0) && uht::test::Near(up.x, 0) && uht::test::Near(up.y, -180));
    // The cockpit's own map of a pixel: x = 1280 (K px / W - (K - 1) / 2), y = 720 py / H, so the move is the
    // difference of the map at the point and at the panel's centre.
    const double k = 1.009375, w = 2560, h = 1080, pw = 1500, ph = 540;
    const auto map = [&](double px, double py) { return std::make_pair(1280 * (k * px / w - (k - 1) / 2), 720 * py / h); };
    const reticle::SplitCanvas s = reticle::SplitMap(k, w, h, pw, ph);
    const auto centre = map(pw / 2, ph / 2);
    CHECK(uht::test::Near(s.restX, centre.first) && uht::test::Near(s.restY, centre.second));
    const rendering::NdcPoint ndc{0.3, -0.4};
    const auto there = map((ndc.x + 1) / 2 * pw, (1 - ndc.y) / 2 * ph);
    const reticle::Move mv = s.At(ndc);
    CHECK(uht::test::Near(mv.x, there.first - centre.first) && uht::test::Near(mv.y, there.second - centre.second));
}

void EachCrosshairSpriteMovesByItsOwnPlayersView() {
    const std::uintptr_t chris = 0x1000, sheva = 0x2000;
    using Seats = std::vector<reticle::SeatSeen>;
    // One view drawn: that one, whoever's cockpit built the sprite; none drawn: the first.
    CHECK(reticle::SpritePlayer(Seats{{true, chris}, {false, 0}}, 0) == std::optional<std::size_t>(0));
    CHECK(reticle::SpritePlayer(Seats{{false, chris}, {true, sheva}}, chris) == std::optional<std::size_t>(1));
    CHECK(reticle::SpritePlayer(Seats{{false, 0}, {false, 0}}, sheva) == std::optional<std::size_t>(0));
    CHECK(reticle::SpritePlayer(Seats{{true, chris}}, 0) == std::optional<std::size_t>(0));
    // Two drawn: the view of the player whose cockpit built it.
    CHECK(reticle::SpritePlayer(Seats{{true, chris}, {true, sheva}}, chris) == std::optional<std::size_t>(0));
    CHECK(reticle::SpritePlayer(Seats{{true, chris}, {true, sheva}}, sheva) == std::optional<std::size_t>(1));
    // Two drawn and the builder not known, or neither's: not known, so the crosshair is out of place.
    CHECK(!reticle::SpritePlayer(Seats{{true, chris}, {true, sheva}}, 0));
    CHECK(!reticle::SpritePlayer(Seats{{true, chris}, {true, sheva}}, 0x3000));
    // A drawn view with no player is never a cockpit's that is not known.
    CHECK(!reticle::SpritePlayer(Seats{{true, 0}, {true, sheva}}, 0));
}

void ASpriteBuiltOutsideItsCockpitIsToldItsCockpitFromTheBuildInside() {
    reticle::SpriteBuilders b(4);
    const std::uintptr_t chrisCockpit = 0x100, shevaCockpit = 0x200, aim1 = 0x10, sheva1 = 0x20;
    // Inside each cockpit's update, then after both, outside any: each sprite keeps its own.
    CHECK(b.Of(aim1, chrisCockpit, 1000, 250) == chrisCockpit);
    CHECK(b.Of(sheva1, shevaCockpit, 1001, 250) == shevaCockpit);
    CHECK(b.Of(aim1, 0, 1010, 250) == chrisCockpit);
    CHECK(b.Of(sheva1, 0, 1010, 250) == shevaCockpit);
    // A sprite never built inside one, or built inside one too long ago: none.
    CHECK(b.Of(0x30, 0, 1010, 250) == 0);
    CHECK(b.Of(aim1, 0, 1300, 250) == 0);
    // Built inside another cockpit since: that one.
    CHECK(b.Of(aim1, shevaCockpit, 1400, 250) == shevaCockpit);
    CHECK(b.Of(aim1, 0, 1401, 250) == shevaCockpit);
}

void AFullListOfBuildersLetsGoOfTheStaleFirstThenTheLongestUnbuilt() {
    reticle::SpriteBuilders b(3);
    const std::uintptr_t chrisCockpit = 0x100, shevaCockpit = 0x200;
    CHECK(b.Of(0x10, chrisCockpit, 1000, 250) == chrisCockpit);
    CHECK(b.Of(0x11, shevaCockpit, 1000, 250) == shevaCockpit);
    CHECK(b.Of(0x12, chrisCockpit, 1300, 250) == chrisCockpit);
    // Full: the two built 300 ms ago go, and the one built just now is kept, as a clear would not keep it.
    CHECK(b.Of(0x13, shevaCockpit, 1305, 250) == shevaCockpit);
    CHECK(b.Of(0x12, 0, 1305, 250) == chrisCockpit);
    CHECK(b.Of(0x14, chrisCockpit, 1310, 250) == chrisCockpit);
    // Full with none stale: the longest unbuilt goes, and only it.
    CHECK(b.Of(0x15, shevaCockpit, 1320, 250) == shevaCockpit);
    CHECK(b.Of(0x12, 0, 1320, 250) == 0);
    CHECK(b.Of(0x13, 0, 1320, 250) == shevaCockpit);
    CHECK(b.Of(0x14, 0, 1320, 250) == chrisCockpit);
    CHECK(b.Of(0x15, 0, 1320, 250) == shevaCockpit);
}

// A cockpit as RE5 lays one out: split dword +0xE0, mode +0x375, anchor +0x378, +0x37C (re5dx9.exe 0x9F2280).
struct FakeCockpit {
    alignas(4) std::array<std::uint8_t, 0x400> bytes{};
    FakeCockpit(std::uint32_t split, std::uint8_t mode, float ax, float ay) {
        std::memcpy(&bytes[0xE0], &split, 4);
        bytes[0x375] = mode;
        std::memcpy(&bytes[0x378], &ax, 4);
        std::memcpy(&bytes[0x37C], &ay, 4);
    }
    std::uintptr_t At() const { return reinterpret_cast<std::uintptr_t>(bytes.data()); }
};

// Two views drawn (split screen), and one (single player, the second viewport off).
const std::vector<reticle::SeatSeen> kTwoDrawn{{true, 0x1000}, {true, 0x2000}}, kOneDrawn{{true, 0x1000}, {false, 0}};

reticle::Cockpit Re5Cockpit() {
    reticle::Cockpit c;
    c.mode = 0x375;
    c.anchorX = 0x378;
    c.anchorY = 0x37C;
    c.projecting = 0b1010;  // modes 1 and 3 project (re5dx9.exe 0x9F22F6)
    return c;
}

void TheCockpitThatBuiltASpriteLaysItOutAndAnchorsItsMove() {
    const reticle::Cockpit c = Re5Cockpit();
    const float cx = static_cast<float>(reticle::kSpriteWidth / 2), cy = static_cast<float>(reticle::kSpriteHeight / 2);
    const FakeCockpit chris(1, 3, cx + 10, cy + 5), sheva(1, 0, cx - 40, cy - 40);
    reticle::CrosshairBuilds builds(8, 250);
    const std::uintptr_t aim1 = 0x10, other = 0x20;
    // Split screen: Chris's update builds aim1, then Sheva's update runs last; aim1's build outside any update is
    // still Chris's, read off Chris's cockpit, not off the one run last nor off none.
    builds.Ran(chris.At(), 1000);
    const reticle::BuildRead inside = builds.Read(aim1, chris.At(), 1000, kTwoDrawn, 0xE0, c);
    builds.Ran(sheva.At(), 1001);
    CHECK(builds.Read(other, sheva.At(), 1001, kTwoDrawn, 0xE0, c).anchor.cockpit == sheva.At());
    const reticle::BuildRead outside = builds.Read(aim1, 0, 1002, kTwoDrawn, 0xE0, c);
    CHECK(outside.anchor.cockpit == chris.At());
    CHECK(outside.split == std::optional<std::uint32_t>(1));
    CHECK(outside.anchor.mode == std::optional<std::uint8_t>(3));
    CHECK(outside.anchor.anchorX && uht::test::Near(*outside.anchor.anchorX, cx + 10));
    CHECK(outside.anchor.anchorY && uht::test::Near(*outside.anchor.anchorY, cy + 5));
    // Both builds take Chris's eased anchor out of the move alike.
    const reticle::Move m{30, -20};
    const std::optional<reticle::Move> a = reticle::BuiltMove(m, c, inside.anchor, std::nullopt);
    const std::optional<reticle::Move> b = reticle::BuiltMove(m, c, outside.anchor, std::nullopt);
    CHECK(a && b && uht::test::Near(a->x, 20) && uht::test::Near(a->y, -25) && uht::test::Near(b->x, 20) && uht::test::Near(b->y, -25));
    // A sprite with no builder lately in a split screen is laid out by none, even with a cockpit run.
    const reticle::BuildRead none = builds.Read(0x30, 0, 1002, kTwoDrawn, 0xE0, c);
    CHECK(none.anchor.cockpit == 0 && !none.split && !none.anchor.mode);
    CHECK(!reticle::BuiltMove(m, c, none.anchor, std::nullopt));
    // A mode laid out from the canvas's centre leaves the move as it is, whatever the anchor reads.
    const std::optional<reticle::Move> centred = reticle::BuiltMove(m, c, {chris.At(), std::uint8_t{2}, std::nullopt, std::nullopt}, std::nullopt);
    CHECK(centred && uht::test::Near(centred->x, 30) && uht::test::Near(centred->y, -20));
    // A mode or, where it projects, an anchor that does not read: not known.
    CHECK(!reticle::BuiltMove(m, c, {chris.At(), std::nullopt, 640.0f, 360.0f}, std::nullopt));
    CHECK(!reticle::BuiltMove(m, c, {chris.At(), std::uint8_t{1}, 640.0f, std::nullopt}, std::nullopt));
}

void AFullMapMakesRoomByTheStaleThenTheOldest() {
    std::unordered_map<std::uintptr_t, reticle::ShownRead> shown;
    for (std::uintptr_t i = 0; i < 3; ++i) shown[i] = {1000 + i * 100, true, 0};
    // Not full, or already holding the key: nothing goes.
    reticle::MakeRoom(shown, 9, 4, 1300, 250);
    reticle::MakeRoom(shown, 1, 3, 1300, 250);
    CHECK(shown.size() == 3);
    // Full: those seen more than 250 ms ago go, the fresh stay.
    reticle::MakeRoom(shown, 9, 3, 1300, 250);
    CHECK(shown.size() == 2 && shown.count(1) && shown.count(2));
    // Full with none stale: only the oldest goes.
    reticle::MakeRoom(shown, 9, 2, 1300, 250);
    CHECK(shown.size() == 1 && shown.count(2));
}

void InSinglePlayerTheOneCockpitRunLaysOutASpriteWithNoBuilder() {
    const reticle::Cockpit c = Re5Cockpit();
    const float cx = static_cast<float>(reticle::kSpriteWidth / 2), cy = static_cast<float>(reticle::kSpriteHeight / 2);
    const FakeCockpit chris(0, 1, cx + 10, cy + 5), other(1, 0, cx, cy);
    reticle::CrosshairBuilds builds(8, 250);
    const std::uintptr_t aim1 = 0x10;
    // Before any cockpit runs (its hook not yet in), nothing lays the sprite out, and why says so.
    const reticle::BuildRead before = builds.Read(aim1, 0, 900, kOneDrawn, 0xE0, c);
    CHECK(before.anchor.cockpit == 0 && before.why.find("ran lately") != std::string::npos);
    // One view drawn and one cockpit run within the window: a sprite never built inside it is laid out and
    // anchored by that cockpit.
    builds.Ran(chris.At(), 1000);
    const reticle::BuildRead fresh = builds.Read(aim1, 0, 1000, kOneDrawn, 0xE0, c);
    CHECK(fresh.anchor.cockpit == chris.At() && fresh.why.empty() && fresh.split == std::optional<std::uint32_t>(0) &&
          fresh.anchor.mode == std::optional<std::uint8_t>(1));
    const std::optional<reticle::Move> moved = reticle::BuiltMove({30, -20}, c, fresh.anchor, std::nullopt);
    CHECK(moved && uht::test::Near(moved->x, 20) && uht::test::Near(moved->y, -25));
    // Two views drawn: no builder is none, whatever ran, and why says whose is in doubt.
    const reticle::BuildRead split = builds.Read(aim1, 0, 1000, kTwoDrawn, 0xE0, c);
    CHECK(split.anchor.cockpit == 0 && split.why.find("view") != std::string::npos);
    // Two cockpits run within the window: which is not known, even with one view drawn, and why says so.
    builds.Ran(other.At(), 1100);
    const reticle::BuildRead doubt = builds.Read(aim1, 0, 1100, kOneDrawn, 0xE0, c);
    CHECK(doubt.anchor.cockpit == 0 && doubt.why.find("more than one cockpit ran") != std::string::npos);
    // The other runs alone past the window (a load that freed Chris's cockpit): it is that one, not Chris's.
    builds.Ran(other.At(), 1400);
    CHECK(builds.Read(aim1, 0, 1400, kOneDrawn, 0xE0, c).anchor.cockpit == other.At());
    // Once even the only cockpit has not run within the window, none: it may be freed.
    const reticle::BuildRead stale = builds.Read(aim1, 0, 1700, kOneDrawn, 0xE0, c);
    CHECK(stale.anchor.cockpit == 0 && !stale.anchor.mode && stale.why.find("ran lately") != std::string::npos);
}

void CockpitsRunLately() {
    reticle::CockpitsRun run(8);
    CHECK(run.Within(1000, 250).count == 0 && run.Within(1000, 250).only == 0);
    run.Ran(0xA, 1000);
    CHECK(run.Within(1000, 250).only == 0xA);
    run.Ran(0xB, 1100);
    CHECK(run.Within(1100, 250).count == 2 && run.Within(1100, 250).only == 0);
    // A ran before B and B alone since, past the window: B, whichever ran first.
    run.Ran(0xB, 1300);
    CHECK(run.Within(1300, 250).count == 1 && run.Within(1300, 250).only == 0xB);
    // Nothing within the window: none.
    CHECK(run.Within(1600, 250).count == 0 && run.Within(1600, 250).only == 0);
}

void TheEasedAnchorIsTakenOutFromWhereTheCleanAimRests() {
    // Full screen: the clean aim rests at the canvas's centre, so an anchor there leaves the move as it is.
    const reticle::Move m{30, -20};
    const reticle::Move same = reticle::Uneased(m, reticle::kSpriteWidth / 2, reticle::kSpriteHeight / 2, std::nullopt);
    CHECK(uht::test::Near(same.x, 30) && uht::test::Near(same.y, -20));
    // An anchor the cockpit eased 10 right and 5 down of it is taken back out.
    const reticle::Move eased = reticle::Uneased(m, reticle::kSpriteWidth / 2 + 10, reticle::kSpriteHeight / 2 + 5, std::nullopt);
    CHECK(uht::test::Near(eased.x, 20) && uht::test::Near(eased.y, -25));
    // In a split screen's panel the clean aim rests at the panel's centre on the canvas, not the canvas's.
    const reticle::SplitCanvas panel = reticle::SplitMap(1, 1280, 720, 1280, 360);
    CHECK(uht::test::Near(panel.restX, 640) && uht::test::Near(panel.restY, 180));
    const reticle::Move atRest = reticle::Uneased(m, panel.restX, panel.restY, panel);
    CHECK(uht::test::Near(atRest.x, 30) && uht::test::Near(atRest.y, -20));
    const reticle::Move off = reticle::Uneased(m, panel.restX + 10, panel.restY + 5, panel);
    CHECK(uht::test::Near(off.x, 20) && uht::test::Near(off.y, -25));
    // The canvas's centre taken for the panel's would leave the sprite 180 units off.
    const reticle::Move wrong = reticle::Uneased(m, panel.restX, panel.restY, std::nullopt);
    CHECK(uht::test::Near(wrong.y - atRest.y, 180));
}

void TheSightsAreReadOffEachPlayersOwnCrosshair() {
    const std::uintptr_t chris = 0x1000, sheva = 0x2000;
    const unsigned long long now = 10000, fresh = 250;
    const std::vector<reticle::ShownRead> reads{{now - 10, true, chris}, {now - 10, false, sheva}};
    CHECK(reticle::ShownAmong(reads, now, fresh, chris) == std::optional<bool>(true));
    CHECK(reticle::ShownAmong(reads, now, fresh, sheva) == std::optional<bool>(false));
    // With no player named, any player's counts.
    CHECK(reticle::ShownAmong(reads, now, fresh, 0) == std::optional<bool>(true));
    // A read whose player is not known counts for everyone.
    const std::vector<reticle::ShownRead> unknown{{now - 10, true, 0}};
    CHECK(reticle::ShownAmong(unknown, now, fresh, sheva) == std::optional<bool>(true));
    // A player whose crosshair was not built lately, or none built lately: nothing.
    CHECK(!reticle::ShownAmong(reads, now, fresh, 0x3000));
    const std::vector<reticle::ShownRead> onlyChris{{now - 10, true, chris}};
    CHECK(!reticle::ShownAmong(onlyChris, now, fresh, sheva));
    const std::vector<reticle::ShownRead> old{{now - 1000, true, chris}};
    CHECK(!reticle::ShownAmong(old, now, fresh, chris));
}

void AViewportIsDrawnByItsVisibleFlagElseBitZeroOfItsAttr() {
    // Resident Evil 6's mVisible decides alone.
    CHECK(view::ViewportDrawn(std::uint8_t{1}, 0));
    CHECK(!view::ViewportDrawn(std::uint8_t{0}, 0xFFFFFFFF));
    // Resident Evil 5 registers no mVisible: bit 0 of mAttr, as made (0x17) and as split screen sets it (0x80017).
    CHECK(view::ViewportDrawn(std::nullopt, 0x17));
    CHECK(view::ViewportDrawn(std::nullopt, 0x80017));
    CHECK(!view::ViewportDrawn(std::nullopt, 0x80016));
    CHECK(!view::ViewportDrawn(std::nullopt, 0));
}

// MtString's constructor as FindStringLayout matches it: the count of
// references, the length at +`length` and the text copied from +`text`. The
// registers and what is around it are this test's own.
std::vector<std::uint8_t> MakesAString(std::uint8_t length, std::uint8_t text, std::uint8_t storeThrough = 0x08) {
    return {0xC7, 0x00, 0x01, 0x00, 0x00, 0x00,  // mov dword ptr [eax], 1
            0x8B, 0x0E,                          // mov ecx, [esi]
            0x89, 0x79, length,                  // mov [ecx+length], edi
            0x8B, 0x06,                          // mov eax, [esi]
            0x8B, 0xD3,                          // mov edx, ebx
            0x83, 0xC0, text,                    // add eax, text
            0x8A, 0x0A,                          // mov cl, [edx]
            0x88, storeThrough,                  // mov [eax], cl
            0xC3};                               // ret
}

void AnMtStringsLayoutIsReadOffItsConstructor() {
    Fake f;
    f.Code(MakesAString(0xC, 0x10));
    const reticle::StringLayout l = reticle::FindStringLayout(f.Img());
    CHECK(l.length == 0xC && l.text == 0x10);
    // A second constructor that agrees is the same answer; one that does not is two.
    f.Code(MakesAString(0xC, 0x10));
    CHECK(reticle::FindStringLayout(f.Img()).text == 0x10);
    f.Code(MakesAString(0xC, 0x14));
    CHECK(uht::test::Throws([&] { reticle::FindStringLayout(f.Img()); }));
    // The text before the length is no MtString's.
    Fake back;
    back.Code(MakesAString(0x10, 0xC));
    CHECK(uht::test::Throws([&] { reticle::FindStringLayout(back.Img()); }));
    // A negative add, or a copy through a register other than the one added to, is no MtString's.
    Fake negative;
    negative.Code(MakesAString(0xC, 0xF8));
    CHECK(uht::test::Throws([&] { reticle::FindStringLayout(negative.Img()); }));
    Fake through;
    through.Code(MakesAString(0xC, 0x10, 0x0A));  // mov [edx], cl
    CHECK(uht::test::Throws([&] { reticle::FindStringLayout(through.Img()); }));
    Fake none;
    CHECK(uht::test::Throws([&] { reticle::FindStringLayout(none.Img()); }));
}

// What FindWallCheck looks for, written out by hand: the system loaded into
// ecx a few bytes before the call, then the signature it searches for. The
// nops, the jump's distance, the stack slot and the register the eye is stored
// through are this test's own.
std::vector<std::uint8_t> ChecksTheEye(std::uintptr_t at, std::uintptr_t system, std::uintptr_t check) {
    std::vector<std::uint8_t> b{0x8B, 0x0D};                  // mov ecx, [system]
    Le(b, static_cast<std::uint32_t>(system));
    b.insert(b.end(), {0x90, 0x90, 0x90, 0x90, 0x90,          // nop x5
                       0xE8});                                // call check
    Le(b, static_cast<std::uint32_t>(check - (at + 16)));
    b.insert(b.end(), {0x85, 0xC0,                            // test eax, eax
                       0x74, 0x0B,                            // je to the ret
                       0xF3, 0x0F, 0x10, 0x44, 0x24, 0x08,    // movss xmm0, [esp+8]
                       0xF3, 0x0F, 0x11, 0x43, 0x30,          // movss [ebx+30h], xmm0
                       0xC3});                                // ret
    return b;
}

// A DTI's newInstance that allocates `size` bytes, and a deleting destructor
// that frees on bit 0 of its argument, as the slot finders read them. The
// registers and the calls are this test's own.
std::uintptr_t Allocates(Fake& f, std::uint32_t size, std::vector<std::uint8_t> between = {}) {
    std::vector<std::uint8_t> c{0x8B, 0x0D, 0, 0, 0, 0,  // mov ecx, [allocator]
                                0x8B, 0x01,              // mov eax, [ecx]
                                0x6A, 0x08};             // push 8
    if (size < 0x80) {
        c.insert(c.end(), {0x6A, static_cast<std::uint8_t>(size)});  // push size
    } else {
        c.push_back(0x68);  // push size
        Le(c, size);
    }
    c.insert(c.end(), between.begin(), between.end());
    c.insert(c.end(), {0xFF, 0x50, 0x0C,  // call [eax+0Ch]
                       0xC3});            // ret
    return f.Code(c);
}
std::uintptr_t DeletesOnBitZero(Fake& f, std::uint8_t argAt = 8, std::vector<std::uint8_t> end = {0xC2, 0x04, 0x00}) {
    std::vector<std::uint8_t> c{0x56,                          // push esi
                                0x81, 0xEC, 0x80, 0, 0, 0,     // sub esp, 80h
                                0x8B, 0xF1,                    // mov esi, ecx
                                0xF6, 0x84, 0x24};             // test byte ptr [esp+argAt+80h], 1
    Le(c, argAt + 0x80u);
    c.insert(c.end(), {0x01,
                       0x74, 0x07,                    // je over the free
                       0x56,                          // push esi
                       0xE8, 0, 0, 0, 0,              // call free
                       0x59,                          // pop ecx
                       0x8B, 0xC6,                    // mov eax, esi
                       0x81, 0xC4, 0x80, 0, 0, 0,     // add esp, 80h
                       0x5E});                        // pop esi
    c.insert(c.end(), end.begin(), end.end());        // ret 4
    return f.Code(c);
}

void ANodesSlotsAreReadOffItsCode() {
    Fake f;
    const std::uint32_t stub = static_cast<std::uint32_t>(f.Code({0xC3}));
    const std::uint32_t make = static_cast<std::uint32_t>(Allocates(f, 0x60)), destroy = static_cast<std::uint32_t>(DeletesOnBitZero(f));
    CHECK(lean::FindNewInstanceSlot(f.Img(), f.Ro({stub, destroy, make, stub}), 0x60) == 2);
    CHECK(lean::FindDeletingDestructorSlot(f.Img(), f.Ro({stub, destroy, stub, stub})) == 1);
    const std::uint32_t big = static_cast<std::uint32_t>(Allocates(f, 0xC0));
    CHECK(lean::FindNewInstanceSlot(f.Img(), f.Ro({destroy, big, stub, stub}), 0xC0) == 1);
    // A size pushed and popped again before the call, or a jump out before the call, is no allocation.
    const std::uint32_t popped = static_cast<std::uint32_t>(Allocates(f, 0x60, {0x83, 0xC4, 0x04}));  // add esp, 4
    CHECK(uht::test::Throws([&] { lean::FindNewInstanceSlot(f.Img(), f.Ro({destroy, popped, stub, stub}), 0x60); }));
    const std::uint32_t jumps = static_cast<std::uint32_t>(Allocates(f, 0x60, {0xEB, 0x00}));  // jmp next
    CHECK(uht::test::Throws([&] { lean::FindNewInstanceSlot(f.Img(), f.Ro({destroy, jumps, stub, stub}), 0x60); }));
    // A plain ret, or a jump out, after the test is no deleting destructor.
    const std::uint32_t plain = static_cast<std::uint32_t>(DeletesOnBitZero(f, 8, {0xC3}));
    CHECK(uht::test::Throws([&] { lean::FindDeletingDestructorSlot(f.Img(), f.Ro({plain, stub, stub, stub})); }));
    const std::uint32_t tail = static_cast<std::uint32_t>(DeletesOnBitZero(f, 8, {0xE9, 0, 0, 0, 0, 0xC2, 0x04, 0x00}));
    CHECK(uht::test::Throws([&] { lean::FindDeletingDestructorSlot(f.Img(), f.Ro({tail, stub, stub, stub})); }));
    // Another size, or an allocation in two slots, is no answer.
    CHECK(uht::test::Throws([&] { lean::FindNewInstanceSlot(f.Img(), f.Ro({destroy, make, stub, stub}), 0x80); }));
    CHECK(uht::test::Throws([&] { lean::FindNewInstanceSlot(f.Img(), f.Ro({make, make, stub, stub}), 0x60); }));
    // A test of a bit of something other than the argument, or two such slots, is no answer.
    const std::uint32_t local = static_cast<std::uint32_t>(DeletesOnBitZero(f, 4));
    CHECK(uht::test::Throws([&] { lean::FindDeletingDestructorSlot(f.Img(), f.Ro({local, stub, stub, stub})); }));
    CHECK(uht::test::Throws([&] { lean::FindDeletingDestructorSlot(f.Img(), f.Ro({destroy, destroy, stub, stub})); }));
}

void TheCamerasWallCheckIsFoundByItsCall() {
    const std::vector<std::uint8_t> popsFour{0x8B, 0x44, 0x24, 0x0C,  // mov eax, [esp+0xc]
                                             0xC2, 0x10, 0x00};       // ret 0x10
    Fake f;
    const std::uintptr_t system = f.Rw(4), check = f.Code(popsFour);
    const std::uintptr_t at = f.At(Fake::kCode + f.codeUsed);
    f.Code(ChecksTheEye(at, system, check));
    const lean::WallCheck w = lean::FindWallCheck(f.Img(), 0x30);
    CHECK(w.check == check && w.system == system && w.returns.size() == 1 && *w.returns.begin() == at + 16);
    // Another eye offset is not the camera's store.
    CHECK(uht::test::Throws([&] { lean::FindWallCheck(f.Img(), 0x40); }));
    // A check that pops other than four arguments is not the one.
    Fake g;
    const std::uintptr_t system2 = g.Rw(4), plain = g.Code({0xC3});
    const std::uintptr_t at2 = g.At(Fake::kCode + g.codeUsed);
    g.Code(ChecksTheEye(at2, system2, plain));
    CHECK(uht::test::Throws([&] { lean::FindWallCheck(g.Img(), 0x30); }));
    // Two calls naming different checks are two answers.
    const std::uintptr_t other = f.Code(popsFour);
    const std::uintptr_t at3 = f.At(Fake::kCode + f.codeUsed);
    f.Code(ChecksTheEye(at3, system, other));
    CHECK(uht::test::Throws([&] { lean::FindWallCheck(f.Img(), 0x30); }));
}

void TheCamerasGettersAreFoundByTheirShape() {
    Fake f;
    const std::uint32_t stub = static_cast<std::uint32_t>(f.Code({0xC3}));
    const std::uint32_t view = static_cast<std::uint32_t>(f.Code({0x8D, 0x41, 0x40,     // lea eax, [ecx+40h]
                                                                  0x8D, 0x51, 0x50,     // lea edx, [ecx+50h]
                                                                  0x83, 0xC1, 0x30,     // add ecx, 30h
                                                                  0xC2, 0x04, 0x00}));  // ret 4
    // The fld is this test's own: a read off the camera that is not the FOV, passed over.
    const std::uint32_t projection = static_cast<std::uint32_t>(f.Code({0xD9, 0x41, 0x20,              // fld dword ptr [ecx+20h]
                                                                        0xF3, 0x0F, 0x10, 0x41, 0x24,  // movss xmm0, [ecx+24h]
                                                                        0xC2, 0x04, 0x00}));        // ret 4
    // Another class's own, in no shape the finder knows.
    const std::uint32_t view2 = static_cast<std::uint32_t>(f.Code({0x8B, 0xF1,           // mov esi, ecx
                                                                   0xC2, 0x04, 0x00}));  // ret 4
    const std::uint32_t projection2 = static_cast<std::uint32_t>(f.Code({0x8B, 0xF9,           // mov edi, ecx
                                                                         0xC2, 0x04, 0x00}));  // ret 4
    const draw_view::CameraFields fields{0x30, 0x50, 0x40, 0x24};
    // A short class's vtable with the camera's straight after it, as the game lays them out.
    const std::uintptr_t both = f.Ro({stub, stub, stub, stub, stub, stub, stub, stub, stub, stub, stub, stub, view, projection, 0});
    const std::uint32_t shortOne = static_cast<std::uint32_t>(both), camera = shortOne + 4 * 6;
    const std::uint32_t other = static_cast<std::uint32_t>(f.Ro({stub, stub, stub, stub, stub, stub, view2, projection2, 0}));
    // The abstract class leaves both to the classes under it.
    const std::uint32_t abstract = static_cast<std::uint32_t>(f.Ro({stub, stub, stub, stub, stub, stub, stub, stub, 0}));
    const std::set<std::uint32_t> every{shortOne, camera, other, abstract};
    const draw_view::Getters g = draw_view::FindGetters(f.Img(), every, every, fields, 4);
    CHECK(g.slot == 6);
    CHECK(g.view == (std::set<std::uintptr_t>{view, view2}));
    CHECK(g.projection == (std::set<std::uintptr_t>{projection, projection2}));
    // The short class ends before the slot and the abstract one's placeholder takes no argument.
    CHECK(g.without == 2);
    // Read past its end into the camera's, the short vtable would give slot 12 too.
    CHECK(uht::test::Throws([&] { draw_view::FindGetters(f.Img(), {shortOne, camera}, {shortOne}, fields, 4); }));
    // Other fields are not this camera's.
    CHECK(uht::test::Throws([&] { draw_view::FindGetters(f.Img(), every, every, {0x30, 0x50, 0x60, 0x24}, 4); }));
    CHECK(uht::test::Throws([&] { draw_view::FindGetters(f.Img(), every, every, {0x30, 0x50, 0x40, 0x28}, 4); }));
    // The same offsets off the stack are a local's, not the camera's fields.
    const std::uint32_t locals = static_cast<std::uint32_t>(f.Code({0x8D, 0x44, 0x24, 0x40,  // lea eax, [esp+40h]
                                                                    0x8D, 0x54, 0x24, 0x50,  // lea edx, [esp+50h]
                                                                    0x8D, 0x4C, 0x24, 0x30,  // lea ecx, [esp+30h]
                                                                    0xC2, 0x04, 0x00}));     // ret 4
    const std::uint32_t onStack = static_cast<std::uint32_t>(f.Ro({stub, stub, stub, stub, stub, stub, locals, projection, 0}));
    CHECK(uht::test::Throws([&] { draw_view::FindGetters(f.Img(), {onStack}, {onStack}, fields, 4); }));
    // Two classes with the pair at different slots are two answers.
    const std::uint32_t late = static_cast<std::uint32_t>(f.Ro({stub, stub, stub, stub, stub, stub, stub, view, projection, 0}));
    const std::set<std::uint32_t> two{camera, late};
    CHECK(uht::test::Throws([&] { draw_view::FindGetters(f.Img(), two, two, fields, 4); }));
}

#endif

void ACollisionSectionIsRead() {
    const std::string head = "schema = 1\n[game]\nname = \"x\"\nengine = \"mtf\"\nexe = \"x.exe\"\n";
    CHECK(profile::Parse(head, "test").collision.enabled);
    const profile::Profile p = profile::Parse(head + "[collision]\nradius_cm = 12\n", "test");
    CHECK(p.collision.enabled && p.collision.radiusCm == 12);
    CHECK(!profile::Parse(head + "[collision]\nenabled = false\n", "test").collision.enabled);
}

#ifndef _WIN64  // 32-bit code shapes
void TheJointsParentsAreRead() {
    constexpr std::uint32_t kJointVt = 0x01000100, kStride = 0x90, kCount = 5;
    std::vector<std::uint8_t> joints(kStride * kCount + 0x40, 0);
    std::vector<std::uint8_t> table(256, 0xFF);
    std::vector<std::uint8_t> model(skeleton::kModelSpan, 0);
    const auto put32 = [](std::vector<std::uint8_t>& b, std::size_t at, std::uint32_t v) { std::memcpy(b.data() + at, &v, 4); };
    const auto putF = [](std::vector<std::uint8_t>& b, std::size_t at, float v) { std::memcpy(b.data() + at, &v, 4); };
    // Parents in the byte at +5: a root, then a chain, and two children of joint 2.
    const std::uint8_t parents[kCount] = {0xFF, 0, 1, 2, 2};
    for (std::uint32_t i = 0; i < kCount; ++i) {
        const std::size_t j = i * kStride;
        put32(joints, j, kJointVt);
        joints[j + 5] = parents[i];
        putF(joints, j + 0x14, 114.0f);
        putF(joints, j + 0x1C, 114.0f);
        for (int r = 0; r < 3; ++r) putF(joints, j + 0x50 + r * 16 + r * 4, 1.0f);
        putF(joints, j + 0x80, 10000.0f);
        putF(joints, j + 0x84, 100.0f + 20.0f * i);
        putF(joints, j + 0x88, 7900.0f);
        putF(joints, j + 0x8C, 1.0f);
    }
    for (std::uint8_t i = 0; i < kCount; ++i) table[i] = i;
    put32(model, 0x318, static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(joints.data())));
    put32(model, 0x31C, static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(table.data())));
    const auto s = skeleton::Find(reinterpret_cast<std::uintptr_t>(model.data()), {kJointVt});
    CHECK(s.has_value());
    if (!s) return;
    const auto p = skeleton::Parents(*s);
    CHECK(p && *p == std::vector<int>({-1, 0, 1, 2, 2}));
    // A joint further from its parent than a joint reaches is not a parent read right.
    putF(joints, 4 * kStride + 0x84, 900.0f);
    CHECK(!skeleton::Parents(*s));

    // Resident Evil 6 keeps the parent after the joint's matrices, at +0x91, its joint number at +0x93.
    constexpr std::uint32_t kStride6 = 0xA0;
    std::vector<std::uint8_t> joints6(kStride6 * kCount, 0);
    for (std::uint32_t i = 0; i < kCount; ++i) {
        const std::size_t j = i * kStride6;
        put32(joints6, j, kJointVt);
        for (int r = 0; r < 3; ++r) putF(joints6, j + 0x10 + r * 16 + r * 4, 1.0f);
        putF(joints6, j + 0x40, -24000.0f);
        putF(joints6, j + 0x44, 3400.0f + 10.0f * i);
        putF(joints6, j + 0x48, -10000.0f);
        putF(joints6, j + 0x4C, 1.0f);
        joints6[j + 0x91] = parents[i];
        joints6[j + 0x93] = static_cast<std::uint8_t>(i);
    }
    skeleton::Skeleton s6;
    s6.joints = reinterpret_cast<std::uintptr_t>(joints6.data());
    s6.stride = kStride6;
    s6.count = kCount;
    s6.matrixAt = 0x10;
    const auto p6 = skeleton::Parents(s6);
    CHECK(p6 && *p6 == std::vector<int>({-1, 0, 1, 2, 2}));
    // A byte in the joint's head that reads as parents is taken over one further in.
    for (std::uint32_t i = 0; i < kCount; ++i) joints6[i * kStride6 + 0x05] = i == 0 ? 0xFF : 0;
    const auto head6 = skeleton::Parents(s6);
    CHECK(head6 && *head6 == std::vector<int>({-1, 0, 0, 0, 0}));
}

#endif
// Monster Hunter: World's hunter: the parent at +0xA4, and roots at the end
// of the array (helpers, one at the world's origin) beside the one first.
void TheJointsParentsAreReadPastTrailingRoots() {
    constexpr std::uint32_t kStride = 0xC0, kCount = 9, kMatrixAt = 0x20, kParentAt = 0xA4;
    std::vector<std::uint8_t> joints(kStride * kCount, 0);
    const auto putF = [&](std::size_t at, float v) { std::memcpy(joints.data() + at, &v, 4); };
    const std::uint8_t parents[kCount] = {0xFF, 0, 1, 2, 2, 0xFF, 0xFF, 0xFF, 0xFF};
    for (std::uint32_t i = 0; i < kCount; ++i) {
        const std::size_t j = i * kStride;
        for (int r = 0; r < 3; ++r) putF(j + kMatrixAt + r * 16 + r * 4, 1.0f);
        putF(j + kMatrixAt + 48, i == kCount - 1 ? 0.0f : -150000.0f);
        putF(j + kMatrixAt + 52, i == kCount - 1 ? 0.0f : 2000.0f + 10.0f * i);
        putF(j + kMatrixAt + 56, i == kCount - 1 ? 0.0f : 170000.0f);
        putF(j + kMatrixAt + 60, 1.0f);
        joints[j + kParentAt] = parents[i];
    }
    skeleton::Skeleton s;
    s.joints = reinterpret_cast<std::uintptr_t>(joints.data());
    s.stride = kStride;
    s.count = kCount;
    s.matrixAt = kMatrixAt;
    const auto p = skeleton::Parents(s);
    CHECK(p && *p == std::vector<int>({-1, 0, 1, 2, 2, -1, -1, -1, -1}));
    // A byte that is 0xFF in every joint gives no joint a parent, so it is not the parents.
    for (std::uint32_t i = 0; i < kCount; ++i) joints[i * kStride + 0x0C] = 0xFF;
    const auto past = skeleton::Parents(s);
    CHECK(past && *past == std::vector<int>({-1, 0, 1, 2, 2, -1, -1, -1, -1}));
    // A byte with one parented joint and roots after it is no skeleton's.
    for (std::uint32_t i = 0; i < kCount; ++i) joints[i * kStride + 0x0C] = i == 1 ? 0 : 0xFF;
    const auto mostlyRoots = skeleton::Parents(s);
    CHECK(mostlyRoots && *mostlyRoots == std::vector<int>({-1, 0, 1, 2, 2, -1, -1, -1, -1}));
    // Roots among the joints with parents still count.
    for (std::uint32_t i = 0; i < kCount; ++i) joints[i * kStride + 0x0C] = 0;
    joints[1 * kStride + kParentAt] = 0xFF;
    joints[2 * kStride + kParentAt] = 0xFF;
    joints[3 * kStride + kParentAt] = 0xFF;
    joints[4 * kStride + kParentAt] = 0xFF;
    joints[5 * kStride + kParentAt] = 0;
    CHECK(!skeleton::Parents(s));
}

void AHeadIsRead() {
    const std::string head = "schema = 1\n[game]\nname = \"x\"\nengine = \"mtf\"\nexe = \"x.exe\"\n";
    const std::string fp = "[first_person]\nbone = 4\nfollow = \"uPlayer\"\n";
    const profile::Profile p = profile::Parse(head + fp + "[head]\nneck = 3\nhead = 4\n", "test");
    CHECK(p.head && p.head->neck == 3 && p.head->head == 4 && p.head->models.empty());
    const profile::Profile withModels = profile::Parse(head + fp + "[head]\nneck = 3\nhead = 4\nmodels = \"uPlHead\"\n", "test");
    CHECK(withModels.head && withModels.head->models == "uPlHead");
    CHECK(uht::test::Throws([&] { profile::Parse(head + fp + "[head]\nneck = 3\nhead = 4\nmodels = \"\"\n", "test"); }));
    CHECK(uht::test::Throws([&] { profile::Parse(head + fp + "[head]\nneck = 3\nhead = 4\nmodel = \"uPlHead\"\n", "test"); }));
    CHECK(uht::test::Throws([&] { profile::Parse(head + "[head]\nneck = 3\nhead = 4\n", "test"); }));
    CHECK(uht::test::Throws([&] { profile::Parse(head + fp + "[head]\nneck = 4\nhead = 4\n", "test"); }));
    CHECK(uht::test::Throws([&] { profile::Parse(head + fp + "[head]\nneck = 3\n", "test"); }));
}

void AReticleIsRead() {
    const std::string head = "schema = 1\n[game]\nname = \"x\"\nengine = \"mtf\"\nexe = \"x.exe\"\n";
    const profile::Profile p = profile::Parse(head + "[reticle]\nsprites = \"aim\"\nshooter = \"uPlayer\"\n", "test");
    CHECK(p.reticle && p.reticle->sprites == "aim" && p.reticle->shooter == "uPlayer");
    CHECK(uht::test::Throws([&] { profile::Parse(head + "[reticle]\nsprites = \"aim\"\n", "test"); }));
    CHECK(!p.reticle->easedAnchor);
    CHECK(profile::Parse(head + "[reticle]\nsprites = \"aim\"\nshooter = \"uPlayer\"\neased_anchor = true\n", "test").reticle->easedAnchor);
    CHECK(uht::test::Throws(
        [&] { profile::Parse(head + "[reticle]\nparts = \"uIdScope\"\nshooter = \"uLaserSight\"\neased_anchor = true\n", "test"); }));
    CHECK(uht::test::Throws([&] { profile::Parse(head + "[reticle]\nsprites = \"a im\"\nshooter = \"uPlayer\"\n", "test"); }));
    const profile::Profile parts = profile::Parse(head + "[reticle]\nparts = \"uIdScope\"\nshooter = \"uLaserSight\"\n", "test");
    CHECK(parts.reticle && parts.reticle->parts == "uIdScope" && parts.reticle->sprites.empty());
    CHECK(parts.reticle->hit.empty());
    const std::string laser = "[reticle]\nparts = \"uIdScope\"\nshooter = \"uLaserSight\"\n";
    const profile::Profile hit = profile::Parse(head + laser + "hit = \"mPos\"\n", "test");
    CHECK(hit.reticle && hit.reticle->hit == "mPos");
    CHECK(uht::test::Throws([&] { profile::Parse(head + laser + "hit = \"m Pos\"\n", "test"); }));
    CHECK(uht::test::Throws([&] { profile::Parse(head + laser + "hit = \"\"\n", "test"); }));
    // One of sprites and parts, never both or neither.
    CHECK(uht::test::Throws([&] { profile::Parse(head + "[reticle]\nshooter = \"uPlayer\"\n", "test"); }));
    CHECK(uht::test::Throws(
        [&] { profile::Parse(head + "[reticle]\nsprites = \"aim\"\nparts = \"uIdScope\"\nshooter = \"uPlayer\"\n", "test"); }));
    CHECK(uht::test::Throws([&] { profile::Parse(head + "[reticle]\nparts = \"u.Id\"\nshooter = \"uPlayer\"\n", "test"); }));
}

void AnAimOnTheCrosshairIsRead() {
    const std::string head = "schema = 1\n[game]\nname = \"x\"\nengine = \"mtf\"\nexe = \"x.exe\"\n";
    const std::string sprites = "[reticle]\nsprites = \"aim\"\nshooter = \"uPlayer\"\n";
    const profile::Profile p = profile::Parse(head + sprites + "[ads]\naiming = \"crosshair.mIsDisp\"\n", "test");
    CHECK(p.ads && p.ads->aiming.size() == 1 && p.ads->aiming[0].text == "crosshair.mIsDisp");
    CHECK(profile::Parse(head + "[ads]\naiming = \"sMain.mPause\"\n", "test").ads.has_value());
    // The crosshair's sprites only: no [reticle], or one of parts.
    CHECK(uht::test::Throws([&] { profile::Parse(head + "[ads]\naiming = \"crosshair.mIsDisp\"\n", "test"); }));
    CHECK(uht::test::Throws([&] {
        profile::Parse(head + "[reticle]\nparts = \"uIdScope\"\nshooter = \"uLaserSight\"\n[ads]\naiming = \"crosshair.mIsDisp\"\n", "test");
    }));
    for (const char* bad : {"crosshair.mIsDisp.x", "crosshair."})
        CHECK(uht::test::Throws([&] { profile::Parse(head + sprites + "[ads]\naiming = \"" + bad + "\"\n", "test"); }));
}

void APathNeedsAField() {
    bool threw = false;
    try {
        profile::Parse("schema = 1\n[game]\nname = \"x\"\nengine = \"mtf\"\nexe = \"x.exe\"\n[[gate]]\nkind = \"while_true\"\npath = \"uPlayer\"\nreason = \"r\"\n",
                       "test");
    } catch (const std::exception&) {
        threw = true;
    }
    CHECK(threw);
}

// A model laid out as Resident Evil 5's Chris is: the joint array and the
// number table among other pointers, joints 0x90 apart with the world matrix
// 0x50 in, and joint numbers that are not the joints' indexes.
void ASkeletonIsFoundByItsShape() {
    constexpr std::uint32_t kJointVt = 0x01000100, kStride = 0x90, kCount = 5;
    std::vector<std::uint8_t> joints(kStride * kCount + 0x40, 0);
    std::vector<std::uint8_t> table(256, 0xFF);
    std::vector<std::uint8_t> model(skeleton::kModelSpan, 0);
    const auto putF = [](std::vector<std::uint8_t>& b, std::size_t at, float v) { std::memcpy(b.data() + at, &v, 4); };
    for (std::uint32_t i = 0; i < kCount; ++i) {
        const std::size_t j = i * kStride;
        const std::uintptr_t vt = kJointVt;
        std::memcpy(joints.data() + j, &vt, sizeof vt);
        // mOffset and mLength, which look like no matrix (114 where a 0 would be).
        putF(joints, j + 0x14, 114.0f);
        putF(joints, j + 0x1C, 114.0f);
        putF(joints, j + 0x2C, 1.0f);
        for (int r = 0; r < 3; ++r) putF(joints, j + 0x50 + r * 16 + r * 4, 1.0f);
        putF(joints, j + 0x80, 10000.0f + i);
        putF(joints, j + 0x84, 100.0f + 20.0f * i);
        putF(joints, j + 0x88, 7900.0f);
        putF(joints, j + 0x8C, 1.0f);
    }
    // Joint numbers 0, 1, 2, then 3 (the neck) at index 4 and 4 (the head) at index 3.
    table[0] = 0; table[1] = 1; table[2] = 2; table[3] = 4; table[4] = 3;
    // A pointer to something else first, then the array and the table.
    std::vector<std::uint8_t> other(0x100, 0x11);
    const auto putP = [](std::vector<std::uint8_t>& b, std::size_t at, const void* v) { std::memcpy(b.data() + at, &v, sizeof v); };
    putP(model, 0x40, other.data());
    putP(model, 0x318, joints.data());
    putP(model, 0x318 + kP, table.data());
    const auto m = reinterpret_cast<std::uintptr_t>(model.data());
    const auto s = skeleton::Find(m, {kJointVt});
    CHECK(s.has_value());
    if (!s) return;
    CHECK(s->joints == reinterpret_cast<std::uintptr_t>(joints.data()));
    CHECK(s->stride == kStride && s->count == kCount && s->matrixAt == 0x50);
    CHECK(s->numbers == reinterpret_cast<std::uintptr_t>(table.data()));
    CHECK(skeleton::IndexOf(*s, 4) == 3u && skeleton::IndexOf(*s, 3) == 4u);
    CHECK(!skeleton::IndexOf(*s, 5) && !skeleton::IndexOf(*s, 300));
    double w[3];
    CHECK(skeleton::WorldPosition(*s, 3, w) && w[0] == 10003.0 && w[1] == 160.0 && w[2] == 7900.0);
    // A table with a joint twice is not the number table.
    table[5] = 2;
    CHECK(!skeleton::Find(m, {kJointVt}));
    table[5] = 0xFF;
    // Nor is anything without the joints' vtable.
    CHECK(!skeleton::Find(m, {0x12345678}));
}

void FirstPersonIsRead() {
    const std::string head = "schema = 1\n[game]\nname = \"x\"\nengine = \"mtf\"\nexe = \"x.exe\"\n";
    const profile::Profile p = profile::Parse(head + "[first_person]\nbone = 4\neye_offset_m = [0, 0.12, 0.1]\nhide = [4]\nfov = 70\n"
                                                     "[hotkeys]\nfirst_person = \"End\"\n", "test");
    CHECK(p.firstPerson.has_value());
    if (p.firstPerson) {
        CHECK(p.firstPerson->bone == 4 && p.firstPerson->hide == std::vector<int>{4});
        CHECK(uht::test::Near(p.firstPerson->eyeOffsetM[1], 0.12) && p.firstPerson->fov == 70 && !p.firstPerson->startOn);
        CHECK(p.firstPerson->key == "End");
        CHECK(p.firstPerson->follow.empty());
    }
    CHECK(profile::Parse(head + "[first_person]\nbone = 4\nfollow = \"uPlayer\"\n", "test").firstPerson->follow == "uPlayer");
    CHECK(!profile::Parse(head, "test").firstPerson);
    CHECK(uht::test::Throws([&] { profile::Parse(head + "[first_person]\nbone = \"head\"\n", "test"); }));
    CHECK(uht::test::Throws([&] { profile::Parse(head + "[first_person]\n", "test"); }));
    CHECK(uht::test::Throws([&] { profile::Parse(head + "[hotkeys]\nfirst_person = \"End\"\n", "test"); }));
}

void FirstPersonControlsAreRead() {
    const std::string head = "schema = 1\n[game]\nname = \"x\"\nengine = \"mtf\"\nexe = \"x.exe\"\n";
    const std::string fp = "[first_person]\nbone = 4\nfollow = \"uPlayer\"\n";
    const std::string controls = "[first_person.controls]\ncamera = \"uCameraCtrl\"\nmove_args = 2\nangles = \"uCameraQFPS\"\n"
                                 "yaw = \"mDirectionAngle\"\npitch = \"mElevationAngle\"\npitch_deg = 90\n";
    const profile::Profile p = profile::Parse(head + fp + controls, "test");
    CHECK(p.firstPerson && p.firstPerson->controls);
    if (p.firstPerson && p.firstPerson->controls) {
        const profile::FirstPersonControls& c = *p.firstPerson->controls;
        CHECK(c.camera == "uCameraCtrl" && c.moveArgs == 2 && c.angles == "uCameraQFPS");
        CHECK(c.yaw == "mDirectionAngle" && c.pitch == "mElevationAngle" && c.pitchDeg == 90);
        CHECK(c.lookFrom.empty() && c.lookAt.empty() && !c.turnBody);
    }
    const std::string byLineText = "[first_person.controls]\ncamera = \"uCameraCtrl\"\nmove_args = 0\nangles = \"uCameraQFPS\"\n"
                             "look_from = \"mCameraAim\"\nlook_at = \"mTargetAim\"\n";
    const profile::Profile byLine = profile::Parse(head + fp + byLineText + "turn_body = true\n", "test");
    CHECK(byLine.firstPerson && byLine.firstPerson->controls);
    if (byLine.firstPerson && byLine.firstPerson->controls) {
        const profile::FirstPersonControls& c = *byLine.firstPerson->controls;
        CHECK(c.lookFrom == "mCameraAim" && c.lookAt == "mTargetAim" && c.yaw.empty() && c.pitchDeg == 0 && c.turnBody);
    }
    // Only one of the two ways to say where the sub-camera looks, and the whole of it.
    CHECK(uht::test::Throws([&] { profile::Parse(head + fp + byLineText + "yaw = \"mDirectionAngle\"\n", "test"); }));
    CHECK(uht::test::Throws([&] { profile::Parse(head + fp + byLineText + "pitch_deg = 90\n", "test"); }));
    CHECK(uht::test::Throws([&] { profile::Parse(head + fp + controls + "look_at = \"mTargetAim\"\n", "test"); }));
    for (const char* only : {"look_from = \"mCameraAim\"\n", "look_at = \"mTargetAim\"\n"}) {
        std::string half = byLineText;
        half.erase(half.find(only), std::string(only).size());
        CHECK(uht::test::Throws([&] { profile::Parse(head + fp + half, "test"); }));
    }
    CHECK(uht::test::Throws([&] { profile::Parse(head + fp + byLineText + "turn_body = 1\n", "test"); }));
    CHECK(!profile::Parse(head + fp, "test").firstPerson->controls);
    // A key the section does not have, a missing one, a bad value, and no follow.
    CHECK(uht::test::Throws([&] { profile::Parse(head + fp + controls + "speed = 2\n", "test"); }));
    // The move is found in the code (fps_find.h): a slot named in the profile is a key the section does not have.
    CHECK(uht::test::Throws([&] { profile::Parse(head + fp + controls + "move_slot = 21\n", "test"); }));
    for (const char* key : {"camera", "move_args", "angles", "yaw", "pitch", "pitch_deg"}) {
        std::string without;
        for (std::size_t at = 0, next; at < controls.size(); at = next + 1) {
            next = controls.find('\n', at);
            const std::string line = controls.substr(at, next - at);
            if (line.rfind(std::string(key) + " =", 0) != 0) without += line + "\n";
        }
        CHECK(uht::test::Throws([&] { profile::Parse(head + fp + without, "test"); }));
    }
    const auto with = [&](const std::string& from, const std::string& to) {
        std::string t = controls;
        t.replace(t.find(from), from.size(), to);
        return head + fp + t;
    };
    CHECK(uht::test::Throws([&] { profile::Parse(with("move_args = 2", "move_args = 1"), "test"); }));
    CHECK(uht::test::Throws([&] { profile::Parse(with("pitch_deg = 90", "pitch_deg = 0"), "test"); }));
    CHECK(uht::test::Throws([&] { profile::Parse(with("pitch_deg = 90", "pitch_deg = 400"), "test"); }));
    CHECK(uht::test::Throws([&] { profile::Parse(head + fp + "controls = 1\n", "test"); }));
    CHECK(uht::test::Throws([&] { profile::Parse(with("angles = \"uCameraQFPS\"", "angles = \"u Camera\""), "test"); }));
    CHECK(uht::test::Throws([&] { profile::Parse(head + "[first_person]\nbone = 4\n" + controls, "test"); }));
}

// The controls look along the game's yaw (atan2(x, z)) and its pitch, put the
// camera at the eye that way, and face the body the same way.
void TheControlsLookAlongTheGamesAngles() {
    constexpr double kDeg = uht::kPi / 180.0;
    CHECK(uht::test::Near(fps::PitchDeg(-0.5, 90), -45.0) && fps::PitchDeg(1.0, 90) == fps::kPitchLimitDeg &&
          fps::PitchDeg(-1.0, 90) == -fps::kPitchLimitDeg);
    double y = 0, p = 0;
    CHECK(!fps::Toward(V3{1, 2, 3}, V3{1, 2, 3}, y, p));
    CHECK(fps::Toward(V3{}, V3{0, 10, 0.1}, y, p) && p == fps::kPitchLimitDeg);
    CHECK(fps::Toward(V3{}, V3{0, -10, 0.1}, y, p) && p == -fps::kPitchLimitDeg);
    for (double yawDeg : {0.0, 30.0, -95.5, 171.76}) {
        for (double pitch : {0.0, 20.0, -60.0}) {
            const double yaw = yawDeg * kDeg;
            double towardYaw = 0, towardPitch = 0;
            const V3 from{100, 160, -50};
            CHECK(fps::Toward(from, from + fps::Forward(yaw, pitch) * 250, towardYaw, towardPitch));
            CHECK(uht::test::Near(towardYaw, yaw, 1e-9) && uht::test::Near(towardPitch, pitch, 1e-9));
            const fps::Placed placed = fps::Place(V3{100, 160, -50}, yaw, pitch, 300);
            const V3 d = placed.target - placed.eye;
            CHECK(uht::test::Near(Length(d), 300.0, 1e-6));
            CHECK(uht::test::Near(std::atan2(d.x, d.z), yaw, 1e-9));
            CHECK(uht::test::Near(std::asin(d.y / 300), pitch * kDeg, 1e-9));
            CHECK(uht::test::Near(Dot(placed.up, d), 0.0, 1e-6) && placed.up.y > 0 && uht::test::Near(Length(placed.up), 1.0, 1e-9));
            // No roll: the up lies in the plane of the forward and the world's up.
            CHECK(uht::test::Near(Dot(Cross(d, V3{0, 1, 0}), placed.up), 0.0, 1e-6));
            // The shared-frame rotation is the same view.
            const Axes a = AxesFromShared(fps::ViewRotation(yaw, pitch));
            CHECK(uht::test::Near(a.forward.x, d.x / 300, 1e-6) && uht::test::Near(a.forward.y, d.y / 300, 1e-6) &&
                  uht::test::Near(a.forward.z, d.z / 300, 1e-6));
            CHECK(uht::test::Near(fps::ViewRotation(yaw, pitch).roll, 0.0, 1e-6));
            // A model turned about +Y by the yaw faces it, read back the way the game's forward, +z, is turned.
            const std::array<float, 4> faced{0, static_cast<float>(std::sin(yaw / 2)), 0, static_cast<float>(std::cos(yaw / 2))};
            CHECK(uht::test::Near(std::remainder(fps::FacingOf(faced) - yaw, 2 * uht::kPi), 0.0, 1e-6));
            // Turning it on by 30 degrees faces it 30 degrees on, and keeps it a unit quaternion.
            const std::array<float, 4> on = fps::Turned(faced, 30 * kDeg);
            CHECK(uht::test::Near(std::remainder(fps::FacingOf(on) - yaw - 30 * kDeg, 2 * uht::kPi), 0.0, 1e-6));
            CHECK(uht::test::Near(on[0] * on[0] + on[1] * on[1] + on[2] * on[2] + on[3] * on[3], 1.0, 1e-6));
        }
    }
    // The eye ahead of the joint is ahead along the view's level heading, in the game's frame.
    const double yaw = 40 * kDeg;
    const V3 eye = FromSharedPoint(fps::EyeAt(V3{10, 150, 20}, fps::ViewRotation(yaw, -30).yaw, {0, 0.12, 0.10}));
    CHECK(uht::test::Near(eye.x, 10 + 10 * std::sin(yaw), 1e-6) && uht::test::Near(eye.y, 162.0, 1e-6) &&
          uht::test::Near(eye.z, 20 + 10 * std::cos(yaw), 1e-6));
    // A body the game leans 10 degrees forward (about its own +x) keeps the lean when turned.
    const double lean = 10 * kDeg;
    const std::array<float, 4> leant{static_cast<float>(std::sin(lean / 2)), 0, 0, static_cast<float>(std::cos(lean / 2))};
    const std::array<float, 4> turnedLeant = fps::Turned(leant, 90 * kDeg);
    CHECK(uht::test::Near(fps::FacingOf(turnedLeant), 90 * kDeg, 1e-6));
    const double tx = turnedLeant[0], ty = turnedLeant[1], tz = turnedLeant[2], tw = turnedLeant[3];
    // The model's +z after the turn: its height off level is the lean's.
    const double forwardY = 2 * (ty * tz - tw * tx);
    CHECK(uht::test::Near(forwardY, -std::sin(lean), 1e-6));
    // The body turns the short way, no faster than its limit.
    const double step = fps::kBodyDegPerSecond * kDeg * 0.01;
    CHECK(uht::test::Near(fps::TurnToward(0, 90 * kDeg, 0.01), step, 1e-9));
    CHECK(uht::test::Near(fps::TurnToward(170 * kDeg, -170 * kDeg, 0.01), 170 * kDeg + step, 1e-9));
    CHECK(uht::test::Near(fps::TurnToward(10 * kDeg, 12 * kDeg, 0.01), 12 * kDeg, 1e-9));
}

void AnArchivePathIsRead() {
    const std::string head = "schema = 1\n[game]\nname = \"x\"\nengine = \"mtf\"\nexe = \"x.exe\"\n";
    const auto gate = [&](const char* path) {
        return profile::Parse(head + "[[gate]]\nkind = \"while_true\"\npath = '" + path + "'\nreason = \"r\"\n", "test");
    };
    CHECK(gate("sLoadMan.archive(Image\\Archive\\VersusResource)").gates.size() == 1);
    CHECK(uht::test::Throws([&] { gate("sLoadMan.archive(Image\\Archive\\VersusResource"); }));
    CHECK(uht::test::Throws([&] { gate("sLoadMan.archive()"); }));
    CHECK(uht::test::Throws([&] { gate("s Load.archive(x)"); }));
    CHECK(uht::test::Throws([&] { gate("sLoadMan.mFlag(x)"); }));
    CHECK(gate("sBioStorage.switch(Single player)").gates.size() == 1);
    CHECK(uht::test::Throws([&] { gate("sBioStorage.switch()"); }));
    CHECK(uht::test::Throws([&] { gate("sBioStorage.switch(Single player"); }));
}

void TheGamesMemoryIsReadGuarded() {
    std::uint8_t* page = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, 0x2000, MEM_RESERVE, PAGE_NOACCESS));
    VirtualAlloc(page, 0x1000, MEM_COMMIT, PAGE_READWRITE);
    const auto at = reinterpret_cast<std::uintptr_t>(page);
    const float good[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 5, 6, 7, 1};
    std::memcpy(page, good, sizeof good);
    std::uint32_t u = 0;
    CHECK(mem::ReadU32(at, u) && u == 0x3F800000u);
    // The page after is reserved, not committed: a read across into it is none.
    CHECK(!mem::ReadU32(at + 0xFFE, u));
    CHECK(!mem::ReadU32(at + 0x1000, u));
    V3 v;
    CHECK(mem::ReadV3(at + 48, v) && v.x == 5 && v.y == 6 && v.z == 7);
    std::array<float, 16> m{};
    CHECK(mem::ReadMatrix(at, m) && m[12] == 5 && m[15] == 1);
    CHECK(!mem::ReadMatrix(at + 0x1000 - 32, m));
    // A float that is not finite reads as none.
    const float nan = std::nanf(""), inf = INFINITY;
    std::memcpy(page + 4, &nan, 4);
    std::memcpy(page + 52, &inf, 4);
    float f = 0;
    CHECK(!mem::ReadF(at + 4, f));
    CHECK(!mem::ReadV3(at + 48, v));
    CHECK(!mem::ReadMatrix(at, m));
    CHECK(mem::ReadF(at + 48, f) && f == 5);
    CHECK(mem::WriteV3(at + 64, V3{1, 2, 3}) && mem::ReadV3(at + 64, v) && v.x == 1 && v.y == 2 && v.z == 3);
    const std::array<float, 16> other{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 8, 9, 10, 1};
    CHECK(mem::WriteMatrix(at + 128, other) && mem::ReadMatrix(at + 128, m) && m[13] == 9);
    DWORD was = 0;
    VirtualProtect(page, 0x1000, PAGE_READONLY, &was);
    CHECK(!mem::WriteV3(at + 64, V3{4, 5, 6}));
    CHECK(mem::ReadV3(at + 64, v) && v.x == 1);
    VirtualFree(page, 0, MEM_RELEASE);
}

void ASearchReturnsEveryHitOrThrows() {
    constexpr std::size_t kPage = 0x1000, kPages = 0x41;
    auto* pages = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, (kPages + 1) * kPage, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    CHECK(pages != nullptr);
    if (!pages) return;
    std::memset(pages, 0x90, kPages * kPage);
    const auto begin = reinterpret_cast<std::uintptr_t>(pages);
    const image::Range readable{begin, begin + kPages * kPage};
    CHECK(image::Find(readable, {0x90}).size() == kPages * kPage);
    CHECK(image::FindPtr(readable, static_cast<std::uintptr_t>(0x9090909090909090ull)).size() == kPages * kPage / sizeof(std::uintptr_t));
    DWORD old = 0;
    CHECK(VirtualProtect(pages + kPages * kPage, kPage, PAGE_NOACCESS, &old) != 0);
    const image::Range past{begin, begin + (kPages + 1) * kPage};
    CHECK(uht::test::Throws([&] { image::Find(past, {0xC3}); }));
    CHECK(uht::test::Throws([&] { image::FindPtr(past, static_cast<std::uintptr_t>(0xC3C3C3C3C3C3C3C3ull)); }));
    VirtualFree(pages, 0, MEM_RELEASE);
}

void TheFovAcrossIsWorkedOutFromTheFovHigh() {
    CHECK(uht::test::Near(HorizontalFovDeg(90, 1), 90));
    CHECK(uht::test::Near(HorizontalFovDeg(60, 16.0 / 9.0), 91.4928445, 1e-6));
    CHECK(HorizontalFovDeg(0, 1) == 0);
    CHECK(HorizontalFovDeg(60, 0) == 0);
    CHECK(HorizontalFovDeg(-10, 1) == 0);
}

void TheJointsUnderAJointAreFound() {
    const std::vector<int> parents{-1, 0, 1, 0, 3, 2};
    CHECK((head_turn::Under(parents, 1) == std::vector<char>{0, 1, 1, 0, 0, 1}));
    CHECK((head_turn::Under(parents, 0) == std::vector<char>{1, 1, 1, 1, 1, 1}));
    CHECK((head_turn::Under(parents, 4) == std::vector<char>{0, 0, 0, 0, 1, 0}));
    // A parent that does not come before its child carries nothing.
    CHECK((head_turn::Under({-1, 2, 0}, 0) == std::vector<char>{1, 0, 1}));
}

void AModelsFacingIsReadFromItsQuat() {
    const double h = std::sqrt(0.5);
    const auto yaw = [](std::array<float, 4> q) { return head_turn::FacingYaw(q); };
    // The game's +z is shared forward, its +x shared -y (mtf_math.h).
    CHECK(yaw({0, 0, 0, 1}) && uht::test::Near(*yaw({0, 0, 0, 1}), 0));
    const auto quarter = yaw({0, static_cast<float>(h), 0, static_cast<float>(h)});
    CHECK(quarter && uht::test::Near(*quarter, -90, 1e-4));
    const auto half = yaw({0, 1, 0, 0});
    CHECK(half && uht::test::Near(std::fabs(*half), 180, 1e-4));
    // A quat that turns forward to nothing gives no heading.
    CHECK(!yaw({0.5f, 0.5f, 0, 0}));
    CHECK(!yaw({std::nanf(""), 0, 0, 1}));
}

void AJointsMatrixIsTurnedAboutAPoint() {
    const std::array<float, 16> start{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 10, 1};
    std::array<float, 16> m = start;
    head_turn::TurnMatrix(m, cu::FQuat4d{0, 0, 0, 1}, V3{3, 4, 5});
    CHECK(m == start);
    // A quarter turn about shared up (the game's +y): the up row stays, forward
    // goes to the side, and the place turns about `about`, which stays put.
    const double h = std::sqrt(0.5);
    const cu::FQuat4d yaw{0, 0, h, h};
    head_turn::TurnMatrix(m, yaw, V3{0, 0, 5});
    CHECK(uht::test::Near(m[4], 0, 1e-6) && uht::test::Near(m[5], 1, 1e-6) && uht::test::Near(m[6], 0, 1e-6));
    CHECK(uht::test::Near(std::fabs(m[8]), 1, 1e-6) && uht::test::Near(m[10], 0, 1e-6));
    CHECK(uht::test::Near(std::fabs(m[12]), 5, 1e-5) && uht::test::Near(m[13], 0, 1e-6) && uht::test::Near(m[14], 5, 1e-5));
    // The sign of the turn on the place is the one it gives the axes.
    CHECK(uht::test::Near(m[12], m[8] * 5, 1e-5));
    std::array<float, 16> atPivot = start;
    atPivot[14] = 5;
    head_turn::TurnMatrix(atPivot, yaw, V3{0, 0, 5});
    CHECK(uht::test::Near(atPivot[12], 0, 1e-5) && uht::test::Near(atPivot[14], 5, 1e-5));
    head_turn::TurnMatrix(m, cu::QuatInv(yaw), V3{0, 0, 5});
    for (int i = 0; i < 16; ++i) CHECK(uht::test::Near(m[i], start[i], 1e-5));
}

#ifdef _WIN64
// Code that reads the action playing, in the shape FindLayout matches, with
// the set at `set`, the number at `number`, the sets from `sets` and the
// doubled set scaled by 1 << `scale` (2 << `scale` apart). The jumps, which
// land on the ret, and the register saved to the stack are this test's own.
std::vector<std::uint8_t> ActionReader(std::uint32_t set, std::uint32_t number, std::uint8_t sets, std::uint8_t scale = 3) {
    std::vector<std::uint8_t> c{0x48, 0x63, 0x81};  // movsxd rax, [rcx+set]
    Le(c, set);
    c.insert(c.end(), {0x48, 0x8B, 0xD9});  // mov rbx, rcx
    c.insert(c.end(), {0x83, 0xF8, 0xFF});  // cmp eax, -1
    c.insert(c.end(), {0x74, 0x1D});        // je to the ret
    c.insert(c.end(), {0x83, 0xB9});        // cmp dword [rcx+number], -1
    Le(c, number);
    c.push_back(0xFF);
    c.insert(c.end(), {0x74, 0x14});        // je to the ret
    c.insert(c.end(), {0x48, 0x63, 0x91});  // movsxd rdx, [rcx+number]
    Le(c, number);
    c.insert(c.end(), {0x48, 0x03, 0xC0});              // add rax, rax
    c.insert(c.end(), {0x48, 0x89, 0x74, 0x24, 0x48});  // mov [rsp+0x48], rsi
    c.insert(c.end(), {0x48, 0x8B, 0x44, static_cast<std::uint8_t>(scale << 6 | 0x01)});  // mov rax, [rcx+rax*(1 << scale)+sets]
    c.push_back(sets);
    c.push_back(0xC3);  // ret
    return c;
}

// The controller's add as FindLayout reads the count of sets off it: the set
// bounded at `count`, then a set's actions loaded as ActionReader loads them
// (scaled by 1 << `scale`, from `sets`). The registers are this test's own.
// `between` is put before the load in place of the add's doubling.
std::vector<std::uint8_t> ActionAdder(std::uint8_t count, std::uint8_t sets, std::uint8_t scale = 3,
                                      std::vector<std::uint8_t> between = {0x48, 0x03, 0xC9}) {  // add rcx, rcx
    std::vector<std::uint8_t> c{0x48, 0x63, 0x02,  // movsxd rax, [rdx]
                                0x83, 0xF8, count,  // cmp eax, count
                                0x7D, static_cast<std::uint8_t>(between.size() + 5)};  // jge to the ret
    c.insert(c.end(), between.begin(), between.end());
    c.insert(c.end(), {0x48, 0x8B, 0x4C, static_cast<std::uint8_t>(scale << 6 | 0x0F), sets,  // mov rcx, [rdi+rcx*(1 << scale)+sets]
                       0xC3});                                                              // ret
    return c;
}

void TheActionLayoutIsReadOffTheCode() {
    {
        Fake f;
        f.Code(ActionReader(0x94, 0x98, 0x58));
        f.Code(ActionReader(0x94, 0x98, 0x58));
        f.Code(ActionAdder(3, 0x58));
        f.Code(ActionAdder(3, 0x58));
        const action::Layout l = action::FindLayout(f.Img());
        CHECK(l.set == 0x94 && l.number == 0x98 && l.sets == 0x58 && l.stride == 0x10 && l.count == 3);
    }
    {
        // No add that bounds the sets, one that loads another field, two that
        // disagree, or a bound past kMostSets is no answer.
        Fake none;
        none.Code(ActionReader(0x94, 0x98, 0x58));
        CHECK(uht::test::Throws([&] { action::FindLayout(none.Img()); }));
        Fake other;
        other.Code(ActionReader(0x94, 0x98, 0x58));
        other.Code(ActionAdder(3, 0x60));
        CHECK(uht::test::Throws([&] { action::FindLayout(other.Img()); }));
        Fake two;
        two.Code(ActionReader(0x94, 0x98, 0x58));
        two.Code(ActionAdder(3, 0x58));
        two.Code(ActionAdder(5, 0x58));
        CHECK(uht::test::Throws([&] { action::FindLayout(two.Img()); }));
        Fake many;
        many.Code(ActionReader(0x94, 0x98, 0x58));
        many.Code(ActionAdder(0x40, 0x58));
        CHECK(uht::test::Throws([&] { action::FindLayout(many.Img()); }));
        // A load of a set not doubled first, one scaled otherwise, or one past a ret is no add's.
        for (const std::vector<std::uint8_t>& adder : {ActionAdder(3, 0x58, 3, {0x90, 0x90, 0x90}), ActionAdder(3, 0x58, 2),
                                                       ActionAdder(3, 0x58, 3, {0x48, 0x03, 0xC9, 0xC3})}) {
            Fake g;
            g.Code(ActionReader(0x94, 0x98, 0x58));
            g.Code(adder);
            CHECK(uht::test::Throws([&] { action::FindLayout(g.Img()); }));
        }
    }
    {
        // Scaled by 4, the sets are 8 apart; by 2, 4 apart, too close for a pointer each.
        Fake f;
        f.Code(ActionReader(0x94, 0x98, 0x58, 2));
        f.Code(ActionAdder(3, 0x58, 2));
        CHECK(action::FindLayout(f.Img()).stride == 8);
        Fake g;
        g.Code(ActionReader(0x94, 0x98, 0x58, 1));
        CHECK(uht::test::Throws([&] { action::FindLayout(g.Img()); }));
    }
    {
        // Two readers that agree on the fields but not on the stride.
        Fake f;
        f.Code(ActionReader(0x94, 0x98, 0x58, 3));
        f.Code(ActionReader(0x94, 0x98, 0x58, 2));
        CHECK(uht::test::Throws([&] { action::FindLayout(f.Img()); }));
    }
    {
        Fake f;
        f.Code(ActionReader(0x94, 0x98, 0x58));
        f.Code(ActionReader(0x94, 0x9C, 0x58));
        CHECK(uht::test::Throws([&] { action::FindLayout(f.Img()); }));
    }
    {
        // The number read twice must be the same field.
        Fake f;
        std::vector<std::uint8_t> c = ActionReader(0x94, 0x98, 0x58);
        c[27] = 0x9C;
        f.Code(c);
        CHECK(uht::test::Throws([&] { action::FindLayout(f.Img()); }));
    }
    {
        Fake f;
        CHECK(uht::test::Throws([&] { action::FindLayout(f.Img()); }));
    }
}
#endif

void TheActionPlayingIsReadFromItsController() {
    Fake f;
    const std::uintptr_t root = Dti(f, "MtObject", 0, 4);
    Vtable(f, Dti(f, "uCamera", root, 0x80), CreateProperty(f));
    const std::uintptr_t base = Dti(f, "cActionBase", root, 0x40);
    const std::uintptr_t cam = Dti(f, "cPlCamActionBase", base, 0x58);
    const std::uintptr_t aim = Dti(f, "cAim", cam, 0x58);
    const std::uintptr_t talk = Dti(f, "cTalk", cam, 0x58);
    const std::uintptr_t human = Dti(f, "cHumanAction", base, 0x48);
    const std::uintptr_t player = Dti(f, "uPlayer", root, 0x400);
    const std::uintptr_t holder = Dti(f, "cHolder", root, 0x200);
    const std::uintptr_t aimVt = Vtable(f, aim, 0), talkVt = Vtable(f, talk, 0), humanVt = Vtable(f, human, 0);
    const std::uintptr_t playerVt = Vtable(f, player, 0), holderVt = Vtable(f, holder, 0);
    (void)cam;
    const image::Image img = f.Img();
    const dti::Registry reg = dti::Registry::Read(img);
    const action::Layout layout{0x94, 0x98, 0x58, 0x10, 3};

    alignas(16) std::uintptr_t aimObj[2] = {aimVt, 0}, talkObj[2] = {talkVt, 0}, humanObj[2] = {humanVt, 0};
    // Each set ends where something of no class follows.
    alignas(16) std::uintptr_t camSet[4] = {reinterpret_cast<std::uintptr_t>(talkObj), 0, reinterpret_cast<std::uintptr_t>(aimObj), 1};
    alignas(16) std::uintptr_t humanSet[2] = {reinterpret_cast<std::uintptr_t>(humanObj), 1};
    const auto controller = [&](std::uint8_t* at, std::uintptr_t set0, std::int32_t set, std::int32_t number) {
        std::memcpy(at + layout.sets, &set0, sizeof set0);
        std::memcpy(at + layout.set, &set, 4);
        std::memcpy(at + layout.number, &number, 4);
    };

    // The camera's controller in the holder the player points to; the human's in the player.
    alignas(16) std::uint8_t holderObj[0x200]{};
    std::memcpy(holderObj, &holderVt, sizeof holderVt);
    controller(holderObj + 0x100, reinterpret_cast<std::uintptr_t>(camSet), 0, 2);
    alignas(16) std::uint8_t playerObj[0x400]{};
    std::memcpy(playerObj, &playerVt, sizeof playerVt);
    controller(playerObj + 0x200, reinterpret_cast<std::uintptr_t>(humanSet), -1, -1);
    const std::uintptr_t holderAt = reinterpret_cast<std::uintptr_t>(holderObj);
    std::memcpy(playerObj + 0x40, &holderAt, sizeof holderAt);
    // A second pointer to the same holder is looked in once.
    std::memcpy(playerObj + 0x48, &holderAt, sizeof holderAt);
    const std::uintptr_t p = reinterpret_cast<std::uintptr_t>(playerObj);

    CHECK(action::Holds(reg, layout, holderAt + 0x100, aim));
    CHECK(action::Holds(reg, layout, holderAt + 0x100, cam));
    CHECK(!action::Holds(reg, layout, holderAt + 0x100, human));
    CHECK(action::PlayingIn(reg, layout, holderAt + 0x100) == reinterpret_cast<std::uintptr_t>(aimObj));
    CHECK(action::PlayingIn(reg, layout, p + 0x200) == std::optional<std::uintptr_t>(0));

    // Both controllers are found, the player's own first; each class is held by one.
    const std::vector<action::Place> all = action::FindControllers(reg, layout, p, 0x400);
    CHECK(all.size() == 2 && all[0].hop < 0 && all[1].hop == 0x40);
    const std::vector<action::Place> camPlaces = action::Holding(reg, layout, all, p, cam);
    CHECK(camPlaces.size() == 1 && camPlaces[0].hop == 0x40 && camPlaces[0].holder == holder && camPlaces[0].at == 0x100);
    if (camPlaces.size() == 1) CHECK(action::ControllerAt(reg, camPlaces[0], p) == holderAt + 0x100);
    const std::vector<action::Place> humanPlaces = action::Holding(reg, layout, all, p, human);
    CHECK(humanPlaces.size() == 1 && humanPlaces[0].hop < 0 && humanPlaces[0].at == 0x200);

    // A controller that plays nothing by its set alone reads as playing nothing.
    const std::int32_t none = -1, stale = 3;
    std::memcpy(playerObj + 0x200 + layout.set, &none, 4);
    std::memcpy(playerObj + 0x200 + layout.number, &stale, 4);
    CHECK(action::PlayingIn(reg, layout, p + 0x200) == std::optional<std::uintptr_t>(0));
    CHECK(action::FindControllers(reg, layout, p, 0x400).size() == 2);

    CHECK(uht::test::Throws([&] { action::Controllers none(reg, action::Layout{0x94, 0x98, 0x58, 0x10, 0}); }));
    action::Controllers controllers(reg, layout);
    action::Playing aiming(controllers, *reg.Named("cAim"));
    const std::optional<std::uintptr_t> now = aiming.Of(p);
    CHECK(now && *now == reinterpret_cast<std::uintptr_t>(aimObj) && aiming.IsOfClass(*now));
    // The talk is playing: an action, but not the path's class.
    const std::int32_t first = 0;
    std::memcpy(holderObj + 0x100 + layout.number, &first, 4);
    const std::optional<std::uintptr_t> talking = aiming.Of(p);
    CHECK(talking && *talking == reinterpret_cast<std::uintptr_t>(talkObj) && !aiming.IsOfClass(*talking));
    // A number past the set's actions reads as no controller.
    const std::int32_t past = action::kMaxActions;
    std::memcpy(holderObj + 0x100 + layout.number, &past, 4);
    CHECK(!aiming.Of(p));
    CHECK(!aiming.Of(0));
    // The holder gone from the player: nothing to read.
    std::memset(playerObj + 0x40, 0, 0x10);
    std::memcpy(holderObj + 0x100 + layout.number, &first, 4);
    CHECK(!aiming.Of(p));
}

void APlayerPathIsRead() {
    const std::string head = "schema = 1\n[game]\nname = \"x\"\nengine = \"mtf\"\nexe = \"x.exe\"\n";
    const std::string fp = "[first_person]\nbone = 4\nfollow = \"uPlayer\"\n";
    const std::string gate = "[[gate]]\nkind = \"class\"\npath = \"player.action(cPlCamActionBase)\"\nforbid = [\"cTalk\"]\nreason = \"r\"\n";
    const profile::Profile p = profile::Parse(head + gate + fp, "test");
    CHECK(p.gates.size() == 1 && p.gates[0].path.text == "player.action(cPlCamActionBase)");
    const std::string ads = "[ads]\naiming = [\"player.action(nPlCamAct::cWp11Aim)\"]\n";
    CHECK(profile::Parse(head + ads + fp, "test").ads->aiming.size() == 1);
    // The player is the one the camera belongs to: first person must say its class.
    CHECK(uht::test::Throws([&] { profile::Parse(head + gate, "test"); }));
    CHECK(uht::test::Throws([&] { profile::Parse(head + ads, "test"); }));
    CHECK(uht::test::Throws([&] { profile::Parse(head + ads + "[first_person]\nbone = 4\n", "test"); }));
    // Only the action is read off the player.
    CHECK(uht::test::Throws([&] { profile::Parse(head + "[ads]\naiming = [\"player.mHp\"]\n" + fp, "test"); }));
    CHECK(uht::test::Throws([&] { profile::Parse(head + "[ads]\naiming = [\"player.action()\"]\n" + fp, "test"); }));
    CHECK(uht::test::Throws([&] { profile::Parse(head + "[ads]\naiming = [\"player.action(c Aim)\"]\n" + fp, "test"); }));
    CHECK(uht::test::Throws([&] { profile::Parse(head + "[ads]\naiming = [\"player.action(cAim\"]\n" + fp, "test"); }));
}

void AGuiReticleIsRead() {
    const std::string head = "schema = 1\n[game]\nname = \"x\"\nengine = \"mtf\"\nexe = \"x.exe\"\n";
    const profile::Profile p = profile::Parse(head + "[reticle]\ngui = [\"uGUIHudA\", \"uGUIHudB\"]\ncanvas = \"sMhCamera.mVirtualRect\"\n", "test");
    CHECK(p.reticle && p.reticle->gui == std::vector<std::string>({"uGUIHudA", "uGUIHudB"}) && p.reticle->canvas == "sMhCamera.mVirtualRect");
    CHECK(p.reticle->sprites.empty() && p.reticle->parts.empty());
    CHECK(uht::test::Throws([&] { profile::Parse(head + "[reticle]\ngui = []\ncanvas = \"s.m\"\n", "test"); }));
    CHECK(uht::test::Throws([&] { profile::Parse(head + "[reticle]\ngui = [\"uGUIHudA\"]\n", "test"); }));
    CHECK(uht::test::Throws([&] { profile::Parse(head + "[reticle]\ngui = [\"uGUIHudA\"]\ncanvas = \"sMhCamera\"\n", "test"); }));
    CHECK(uht::test::Throws([&] { profile::Parse(head + "[reticle]\ngui = [\"u GUI\"]\ncanvas = \"s.m\"\n", "test"); }));
    CHECK(uht::test::Throws(
        [&] { profile::Parse(head + "[reticle]\ngui = [\"uGUIHudA\"]\ncanvas = \"s.m\"\nshooter = \"uPlayer\"\n", "test"); }));
    CHECK(uht::test::Throws([&] { profile::Parse(head + "[reticle]\ngui = [\"uGUIHudA\"]\ncanvas = \"s.m\"\nsprites = \"aim\"\n", "test"); }));
}

void TheAimIsShiftedToWhereItIsDrawn() {
    view::Frame frame;
    frame.posed = true;
    frame.cleanEye = {0, 0, 0};
    frame.cleanTarget = {0, 0, 100};
    frame.eye = {0, 0, 0};
    frame.up = {0, 1, 0};
    frame.fovY = 90;
    frame.aspect = 16.0 / 9;
    const rendering::DrawnPicture screen = rendering::FullPicture(1280, 720);
    const rendering::HudSpace canvas{1280, 720, 0, 0, false, rendering::HudScaleMode::Stretch};
    // Drawn straight on, the aim is at the centre.
    frame.target = {0, 0, 100};
    const auto centre = reticle::AimShift(frame, screen, canvas);
    CHECK(centre && uht::test::Near(centre->x, 0) && uht::test::Near(centre->y, 0));
    // The head turned left (toward +x, as forward x up is -x): the aim is drawn right of the centre.
    frame.target = {100, 0, 100};
    const auto turned = reticle::AimShift(frame, screen, canvas);
    CHECK(turned && turned->x > 0 && uht::test::Near(turned->y, 0));
    // Looking 45 degrees left at a 90 degree tall view 16:9 wide: tan 45 / (tan 45 * 16/9) of the half width.
    CHECK(turned && uht::test::Near(turned->x, 640 * 9.0 / 16, 0.5));
    // The head looking up: the aim is drawn below the centre (y down).
    frame.target = {0, 100, 100};
    const auto up = reticle::AimShift(frame, screen, canvas);
    CHECK(up && uht::test::Near(up->x, 0) && uht::test::Near(up->y, 360, 0.5));
    // A lean alone, at infinity, leaves the aim where it was.
    frame.eye = {50, 20, 0};
    frame.target = {50, 20, 100};
    const auto lean = reticle::AimShift(frame, screen, canvas);
    CHECK(lean && uht::test::Near(lean->x, 0, 0.1) && uht::test::Near(lean->y, 0, 0.1));
    frame.posed = false;
    CHECK(!reticle::AimShift(frame, screen, canvas));
    frame.posed = true;
    frame.eye = {0, 0, 0};
    frame.target = {0, 0, -100};
    CHECK(!reticle::AimShift(frame, screen, canvas));

    const std::int32_t window[4] = {0, 0, 1920, 1080}, none[4] = {0, 0, 0, 0}, offset[4] = {100, 50, 1380, 770};
    CHECK(reticle::CanvasOfRect(window) == std::make_pair(1920.0, 1080.0));
    CHECK(reticle::CanvasOfRect(offset) == std::make_pair(1280.0, 720.0));
    CHECK(!reticle::CanvasOfRect(none));
}

// The screens the crosshair is checked on: 16:9, 21:9 and 32:9 filled by the
// picture, and 32:9 with a 16:9 picture between bars.
struct Screen {
    double width, height;
    rendering::PixelRect picture;
    double PictureShape() const { return picture.width / picture.height; }
    bool Filled() const { return picture.width == width && picture.height == height; }
    bool SixteenByNine() const { return width * 9 == height * 16; }
};
const Screen kScreens[] = {
    {1920, 1080, {0, 0, 1920, 1080}},
    {3440, 1440, {0, 0, 3440, 1440}},
    {5120, 1440, {0, 0, 5120, 1440}},
    {5120, 1440, {1280, 0, 2560, 1440}},
};
const double kYaws[] = {-20, 0, 20}, kPitches[] = {-10, 0, 10};

// A head turned `yaw` and `pitch` degrees from a clean view down +z with +y
// up, 60 degrees high, and where the clean aim (+z) lands in the back buffer,
// by a pinhole written here from the turned camera's basis.
struct HeadTurn {
    V3 eye{0, 0, 0}, target, up;
    double fovY = 60;
    double x = 0, y = 0;
};
HeadTurn TurnedHead(double yaw, double pitch, const Screen& s) {
    const double ry = yaw * uht::kPi / 180, rp = pitch * uht::kPi / 180;
    const double f[3] = {std::sin(ry) * std::cos(rp), std::sin(rp), std::cos(ry) * std::cos(rp)};
    const double u[3] = {-std::sin(ry) * std::sin(rp), std::cos(rp), -std::cos(ry) * std::sin(rp)};
    // The camera's right is forward x up.
    const double r[3] = {f[1] * u[2] - f[2] * u[1], f[2] * u[0] - f[0] * u[2], f[0] * u[1] - f[1] * u[0]};
    HeadTurn t;
    t.target = {f[0] * 100, f[1] * 100, f[2] * 100};
    t.up = {u[0], u[1], u[2]};
    const double tanY = std::tan(t.fovY / 2 * uht::kPi / 180), tanX = tanY * s.PictureShape();
    // The aim is (0, 0, 1): its dot with each axis is that axis's z.
    const double ndcX = r[2] / f[2] / tanX, ndcY = u[2] / f[2] / tanY;
    t.x = s.picture.x + (1 + ndcX) / 2 * s.picture.width;
    t.y = s.picture.y + (1 - ndcY) / 2 * s.picture.height;
    return t;
}

// Where a point of Resident Evil 5's cockpit canvas lands on a `w` by `h`
// screen: the cockpit's own projection of the aim onto it (re5dx9.exe
// 0x9F24C4 to 0x9F2651) turned round. It takes a pixel to the canvas as
// x = 1280 (a px / w - (a - 1) / 2), y = 720 py / h with its byte set, and
// x = 1280 px / w, y = 720 (py / h / a - (1 / a - 1) / 2) with it clear,
// a = (w / h) / (16 / 9).
void CockpitCanvasToScreen(double cx, double cy, double w, double h, bool fitHeight, double& px, double& py) {
    const double a = w / h * 9 / 16;
    if (fitHeight) {
        px = w * (cx / 1280 + (a - 1) / 2) / a;
        py = h * cy / 720;
    } else {
        px = w * cx / 1280;
        py = h * a * (cy / 720 + (1 / a - 1) / 2);
    }
}

void TheCockpitsCrosshairLandsOnTheShotAtEveryShape() {
    const V3 distant{0, 0, 1e6};
    for (const Screen& s : kScreens) {
        // A picture that does not fill the screen puts the crosshair out of place: the cockpit's own projection assumes it does.
        const auto plan = [&](bool settingsRead, std::optional<std::uint32_t> split, bool splitMap = true) {
            const reticle::SpritePlan p = reticle::PlanSprites(s.PictureShape(), s.width, s.height, settingsRead, split, splitMap);
            CHECK(p.why.empty() == (p.fit != reticle::SpriteFit::kUnknown));
            return p.fit;
        };
        CHECK((plan(true, 0u) == reticle::SpriteFit::kScreen) == s.Filled());
        // No settings byte holds at every shape; no cockpit seen yet holds off 16:9.
        CHECK(plan(false, 0u) == reticle::SpriteFit::kUnknown);
        CHECK(plan(false, 1u) == reticle::SpriteFit::kUnknown);
        CHECK((plan(true, std::nullopt) == reticle::SpriteFit::kScreen) == (s.Filled() && s.SixteenByNine()));
        // A split dword set lays the canvas over the panel by its map at every shape, the panel being a part of the screen,
        // and holds when that map was not found.
        CHECK(plan(true, 1u) == reticle::SpriteFit::kSplit);
        CHECK(plan(true, 1u, false) == reticle::SpriteFit::kUnknown);
        CHECK(plan(true, 0u, false) == plan(true, 0u));
        if (!s.Filled()) continue;
        for (const double yaw : kYaws)
            for (const double pitch : kPitches) {
                const HeadTurn t = TurnedHead(yaw, pitch, s);
                const auto ndc = reticle::ProjectNdc(distant, t.eye, t.target, t.up, t.fovY, s.PictureShape());
                CHECK(ndc.has_value());
                if (!ndc) continue;
                for (const bool fitHeight : {true, false}) {
                    const reticle::Move m = reticle::HudMove(*ndc, rendering::FullPicture(s.width, s.height), reticle::SpriteSpace(fitHeight));
                    double px = 0, py = 0;
                    CockpitCanvasToScreen(reticle::kSpriteWidth / 2 + m.x, reticle::kSpriteHeight / 2 + m.y, s.width, s.height, fitHeight, px, py);
                    CHECK(uht::test::Near(px, t.x, 0.5) && uht::test::Near(py, t.y, 0.5));
                    // The move before took the canvas as stretched over the screen at every shape: right at 16:9 only.
                    double ox = 0, oy = 0;
                    CockpitCanvasToScreen(640 + ndc->x * 640, 360 - ndc->y * 360, s.width, s.height, fitHeight, ox, oy);
                    const double missed = std::hypot(ox - t.x, oy - t.y);
                    if (s.SixteenByNine()) CHECK(missed < 0.5);
                    else if ((fitHeight && yaw != 0) || (!fitHeight && pitch != 0)) CHECK(missed > 50);
                }
            }
    }
    CHECK(reticle::PlanSprites(0, 1920, 1080, true, 0u, true).fit == reticle::SpriteFit::kUnknown);
    CHECK(reticle::PlanSprites(16.0 / 9, 0, 0, true, 0u, true).fit == reticle::SpriteFit::kUnknown);
    CHECK(reticle::PlanSprites(16.0 / 9, 0, 0, true, 1u, true).fit == reticle::SpriteFit::kUnknown);
    // The reasons hold no sizes: one window dragged through two sizes is one reason.
    CHECK(reticle::PlanSprites(16.0 / 9, 3440, 1440, true, 0u, true).why == reticle::PlanSprites(16.0 / 9, 5120, 1440, true, 0u, true).why);
    CHECK(reticle::PlanSprites(16.0 / 9, 3440, 1440, true, std::nullopt, true).why ==
          reticle::PlanSprites(16.0 / 9, 5120, 1440, true, std::nullopt, true).why);
}

void TheScopePartsHoldOffSixteenByNine() {
    const V3 distant{0, 0, 1e6};
    for (const Screen& s : kScreens) {
        // How the parts' canvas lies on a screen of another shape was never seen: those put the crosshair out of place.
        const std::string why = reticle::PartsUnsettled(s.PictureShape(), s.width, s.height);
        CHECK(why.empty() == (s.Filled() && s.SixteenByNine()));
        if (!why.empty()) continue;
        for (const double yaw : kYaws)
            for (const double pitch : kPitches) {
                const HeadTurn t = TurnedHead(yaw, pitch, s);
                const auto ndc = reticle::ProjectNdc(distant, t.eye, t.target, t.up, t.fovY, s.PictureShape());
                CHECK(ndc.has_value());
                if (!ndc) continue;
                const reticle::Move m = reticle::HudMove(*ndc, rendering::FullPicture(s.width, s.height), reticle::PartsSpace());
                // 1280x720 stretched over the screen.
                CHECK(uht::test::Near((640 + m.x) * s.width / 1280, t.x, 0.5) && uht::test::Near((360 + m.y) * s.height / 720, t.y, 0.5));
                // The move before, 360 * aspect units to the side edge and 360 to the top, agrees here.
                CHECK(uht::test::Near(m.x, ndc->x * 360 * s.PictureShape(), 1e-6) && uht::test::Near(m.y, -ndc->y * 360, 1e-6));
            }
    }
    CHECK(!reticle::PartsUnsettled(0, 1920, 1080).empty());
    CHECK(!reticle::PartsUnsettled(16.0 / 9, 0, 0).empty());
}

// A split screen's panel: the parts at (x, y) across it are at 640x, 360y on the canvas.
void ThePanelsCrosshairIsOnTheGamesOwnMap() {
    for (const double x : {-0.8, 0.0, 0.5})
        for (const double y : {-0.5, 0.25}) {
            const reticle::Move m = reticle::HudMove({x, y}, reticle::PanelPicture(), reticle::PartsSpace());
            CHECK(uht::test::Near(m.x, 640 * x, 1e-9) && uht::test::Near(m.y, -360 * y, 1e-9));
        }
}

void TheGuiCanvasHoldsOffItsOwnShape() {
    view::Frame frame;
    frame.posed = true;
    frame.cleanEye = {0, 0, 0};
    frame.cleanTarget = {0, 0, 100};
    for (const Screen& s : kScreens) {
        const auto windowSized = std::make_optional(std::make_pair(s.width, s.height));
        // A canvas the window's size settles only where the picture fills the window; one that stays 1280x720 only at 16:9.
        CHECK(reticle::CanvasUnsettled(windowSized, s.PictureShape(), s.width, s.height).empty() == s.Filled());
        CHECK(reticle::CanvasUnsettled(std::make_pair(1280.0, 720.0), s.PictureShape(), s.width, s.height).empty() ==
              (s.Filled() && s.SixteenByNine()));
        if (!s.Filled()) continue;
        for (const double yaw : kYaws)
            for (const double pitch : kPitches) {
                const HeadTurn t = TurnedHead(yaw, pitch, s);
                frame.eye = t.eye;
                frame.target = t.target;
                frame.up = t.up;
                frame.fovY = t.fovY;
                frame.aspect = s.PictureShape();
                const auto shift = reticle::AimShift(frame, rendering::FullPicture(s.width, s.height),
                                                     rendering::HudSpace{s.width, s.height, 0, 0, false, rendering::HudScaleMode::Stretch});
                CHECK(shift.has_value());
                if (!shift) continue;
                // A canvas unit is a pixel of this window.
                CHECK(uht::test::Near(s.width / 2 + shift->x, t.x, 0.5) && uht::test::Near(s.height / 2 + shift->y, t.y, 0.5));
            }
    }
    CHECK(!reticle::CanvasUnsettled(std::nullopt, 16.0 / 9, 1920, 1080).empty());
}

#ifdef _WIN64
void TheCrosshairHudIsMovedAndPutBack() {
    Fake f;
    const std::uintptr_t root = Dti(f, "MtObject", 0, 4);
    Vtable(f, Dti(f, "uCamera", root, 0x80), CreateProperty(f));
    const std::uintptr_t system = Dti(f, "cSystem", root, 0x20);
    const std::uintptr_t sUnit = Dti(f, "sUnit", system, 0x200);
    const std::uintptr_t line = Dti(f, "sUnit::MoveLine", root, 0x20);
    const std::uintptr_t cUnit = Dti(f, "cUnit", root, 0x40);
    const std::uintptr_t gui = Dti(f, "uGUI", cUnit, 0x80);
    const std::uintptr_t hud = Dti(f, "uGUIHudAim", gui, 0x80);
    const std::uintptr_t other = Dti(f, "uGUIHudMap", gui, 0x80);
    const std::uintptr_t view = Dti(f, "sView", system, 0x100);
    Code64 guiFields(f);
    guiFields.Add({0x48, 0x8B, 0xD9});  // mov rbx, rcx
    guiFields.Entry("mPos", 0x14, 0x20, 0);
    const std::uintptr_t guiCp = guiFields.Done();
    Code64 viewFields(f);
    viewFields.Add({0x48, 0x8B, 0xD9});  // mov rbx, rcx
    viewFields.Entry("mVirtualRect", 0x12, 0x40, 0);
    const std::uintptr_t viewCp = viewFields.Done();
    const std::uintptr_t sUnitVt = Vtable(f, sUnit, 0), lineVt = Vtable(f, line, 0);
    const std::uintptr_t hudVt = Vtable(f, hud, guiCp), otherVt = Vtable(f, other, guiCp);
    Vtable(f, gui, guiCp);
    const std::uintptr_t viewVt = Vtable(f, view, viewCp);
    // Units whose mPos is no vector, and one that keeps it at another offset.
    Code64 flatFields(f);
    flatFields.Add({0x48, 0x8B, 0xD9});  // mov rbx, rcx
    flatFields.Entry("mPos", 0x12, 0x20, 0);
    Vtable(f, Dti(f, "uGUIHudFlat", gui, 0x80), flatFields.Done());
    Code64 movedFields(f);
    movedFields.Add({0x48, 0x8B, 0xD9});  // mov rbx, rcx
    movedFields.Entry("mPos", 0x14, 0x30, 0);
    Vtable(f, Dti(f, "uGUIHudMoved", gui, 0x80), movedFields.Done());
    const image::Image img = f.Img();
    const dti::Registry reg = dti::Registry::Read(img);

    // One line of three HUDs, the next at +0x10: the crosshair, a map, a second crosshair.
    alignas(16) std::uintptr_t units[3][0x10] = {};
    const auto at = [&](int i) { return reinterpret_cast<std::uintptr_t>(units[i]); };
    units[0][0] = hudVt, units[1][0] = otherVt, units[2][0] = hudVt;
    units[0][2] = at(1), units[1][2] = at(2);
    // As large as the span sUnit is read over, so nothing past it is read as a line.
    std::vector<std::uintptr_t> object(0x4000 / kP);
    object[0] = sUnitVt;
    object[8] = lineVt, object[9] = at(0), object[10] = at(2);
    f.PutPtr(f.Rw(kP), reinterpret_cast<std::uintptr_t>(object.data()));
    alignas(16) std::uint8_t viewObj[0x100]{};
    std::memcpy(viewObj, &viewVt, sizeof viewVt);
    const std::int32_t rect[4] = {0, 0, 1280, 720};
    std::memcpy(viewObj + 0x40, rect, sizeof rect);
    f.PutPtr(f.Rw(kP), reinterpret_cast<std::uintptr_t>(viewObj));
    state::Singletons singletons(img, reg);

    profile::Reticle section;
    section.gui = {"uGUIHudAim"};
    section.canvas = "sView.mVirtualRect";
    reticle::GuiReticle reticle(img, reg, section, singletons);
    const auto pos = [&](int i) {
        V3 v;
        CHECK(mem::ReadV3(at(i) + 0x20, v));
        return v;
    };

    view::Frame frame;
    frame.posed = true;
    frame.cleanEye = frame.eye = {0, 0, 0};
    frame.cleanTarget = {0, 0, 100};
    frame.target = {100, 0, 100};
    frame.up = {0, 1, 0};
    frame.fovY = 90;
    frame.aspect = 16.0 / 9;
    reticle.Move(frame, 1280, 720);
    // Turned 45 degrees: the aim is 360 canvas units right of the centre.
    CHECK(uht::test::Near(pos(0).x, 360, 0.5) && uht::test::Near(pos(2).x, 360, 0.5) && uht::test::Near(pos(1).x, 0));
    // Moved again, the move is not added twice.
    reticle.Move(frame, 1280, 720);
    CHECK(uht::test::Near(pos(0).x, 360, 0.5));
    // A HUD the walk misses for a frame keeps where it was put and is not moved twice when it is back.
    units[1][2] = 0;
    reticle.Move(frame, 1280, 720);
    CHECK(uht::test::Near(pos(2).x, 360, 0.5));
    units[1][2] = at(2);
    reticle.Move(frame, 1280, 720);
    CHECK(uht::test::Near(pos(2).x, 360, 0.5));
    // A HUD the game moves itself is moved from where the game put it.
    mem::WriteV3(at(0) + 0x20, V3{10, 20, 0});
    reticle.Move(frame, 1280, 720);
    CHECK(uht::test::Near(pos(0).x, 370, 0.5) && uht::test::Near(pos(0).y, 20, 1e-3));
    // Not posed: each goes back to where the game left it.
    frame.posed = false;
    reticle.Move(frame, 1280, 720);
    CHECK(uht::test::Near(pos(0).x, 10) && uht::test::Near(pos(0).y, 20) && uht::test::Near(pos(2).x, 0));
    // A frame drawn unposed from a camera of another shape (a title camera) does not put the crosshair out of place.
    uht::hold::ResetForTest();
    frame.aspect = 1;
    reticle.Move(frame, 1280, 720);
    CHECK(uht::hold::NotInPlace().empty());
    // A posed one does, and it is checked again on unposed frames until the shapes agree.
    frame.posed = true;
    reticle.Move(frame, 1280, 720);
    CHECK(!uht::hold::NotInPlace().empty() && uht::test::Near(pos(2).x, 0));
    frame.posed = false;
    frame.aspect = 16.0 / 9;
    reticle.Move(frame, 1280, 720);
    CHECK(uht::hold::NotInPlace().empty());
    // A canvas that reads as no size also puts them back.
    frame.posed = true;
    reticle.Move(frame, 1280, 720);
    CHECK(uht::test::Near(pos(2).x, 360, 0.5));
    std::memset(viewObj + 0x40, 0, sizeof rect);
    reticle.Move(frame, 1280, 720);
    CHECK(uht::test::Near(pos(2).x, 0));

    // A class that is no unit, or keeps no mPos, is refused.
    section.gui = {"sView"};
    CHECK(uht::test::Throws([&] { reticle::GuiReticle(img, reg, section, singletons); }));
    const auto refusedFor = [&](const char* because) {
        try {
            reticle::GuiReticle(img, reg, section, singletons);
        } catch (const std::exception& e) {
            return std::string(e.what()).find(because) != std::string::npos;
        }
        return false;
    };
    section.gui = {"uGUIHudFlat"};
    CHECK(refusedFor("registers no vector mPos"));
    section.gui = {"uGUIHudAim", "uGUIHudMoved"};
    CHECK(refusedFor("keeps its mPos elsewhere"));
    section.gui = {"uGUIHudAim"};
    section.canvas = "sView.mNothing";
    CHECK(refusedFor("is no rect the game registers"));
}
#endif

void TheShippedProfilesRead() {
    const profile::Profile p = profile::Load(L"" UHT_PROFILES_DIR, L"BH6.exe");
    CHECK(p.name == "Resident Evil 6");
    CHECK(p.players.viewports == 2);
    CHECK(p.ads && p.ads->aiming.size() == 1 && profile::StatusActions::Is(p.ads->aiming[0].text));

    const profile::Profile five = profile::Load(L"" UHT_PROFILES_DIR, L"re5dx9.exe");
    CHECK(five.name == "Resident Evil 5");
    CHECK(five.players.viewports == 2);
    CHECK(five.ads && five.ads->aiming.size() == 1 && five.ads->aiming[0].text == "crosshair.mIsDisp");
}

const std::string kTestHead = "schema = 1\n[game]\nname = \"T\"\nengine = \"mtf\"\nexe = \"t.exe\"\n";
const std::string kTestFollow = "[first_person]\nbone = 4\nfollow = \"uPlayer\"\n";

void AStatusPathIsRead() {
    const auto ads = [](const std::string& path) { return kTestHead + "[ads]\naiming = [\"" + path + "\"]\n"; };
    CHECK(profile::Parse(ads("player.status(cReady, cLoop, !cEnd)") + kTestFollow, "test").ads->aiming.size() == 1);
    const profile::StatusActions a = profile::StatusActions::Parse("player.status(cReady, cLoop,!cEnd)");
    CHECK((a.set == std::vector<std::string>{"cReady", "cLoop"} && a.clear == std::vector<std::string>{"cEnd"}));
    for (const char* bad : {"player.status()", "player.status(!cEnd)", "player.status(cReady", "player.status(cReady,)", "player.status(c Ready)",
                            "player.status(cReady, !!cEnd)"})
        CHECK(uht::test::Throws([&] { profile::Parse(ads(bad) + kTestFollow, "test"); }));
    // The player is the one [first_person] follow finds.
    CHECK(uht::test::Throws([&] { profile::Parse(ads("player.status(cReady)"), "test"); }));
    CHECK(uht::test::Throws([&] {
        profile::Parse(kTestHead + "[[gate]]\nkind = \"class\"\npath = \"player.status(cReady)\"\nforbid = [\"cTalk\"]\nreason = \"r\"\n" + kTestFollow, "test");
    }));
}

void ThePlayersAreRead() {
    CHECK(profile::Parse(kTestHead + kTestFollow, "test").players.viewports == 1);
    CHECK(profile::Parse(kTestHead + kTestFollow + "[players]\nviewports = 2\n", "test").players.viewports == 2);
    for (const char* bad : {"viewports = 1", "viewports = 5", ""})
        CHECK(uht::test::Throws([&] { profile::Parse(kTestHead + kTestFollow + "[players]\n" + bad + "\n", "test"); }));
    CHECK(uht::test::Throws([&] { profile::Parse(kTestHead + "[players]\nviewports = 2\n", "test"); }));
    // A crosshair of sprites moves by each player's view; one of GUIs is player one's alone.
    CHECK(profile::Parse(kTestHead + kTestFollow + "[reticle]\nsprites = \"a\"\nshooter = \"uShooter\"\n[players]\nviewports = 2\n", "test")
              .players.viewports == 2);
    CHECK(uht::test::Throws([&] {
        profile::Parse(kTestHead + kTestFollow + "[reticle]\ngui = [\"uGUIHudA\"]\ncanvas = \"sMhCamera.mVirtualRect\"\n[players]\nviewports = 2\n", "test");
    }));
}

// A test that throws is a failure, and the tests after it still run.
void Run(const char* name, void (*test)()) {
    try {
        test();
    } catch (const std::exception& e) {
        CHECK(false);
        std::printf("%s threw: %s\n", name, e.what());
    }
}

}  // namespace

#ifdef UHT_PRERELEASE_PROFILES_DIR
#include "mtf_tests.prerelease.inc"
#endif

int main() {
    Run("TheRegistryIsWalkedFromItsAnchor", TheRegistryIsWalkedFromItsAnchor);
    Run("GetDtiIsTheSlotUCamerasVtableHoldsItAt", GetDtiIsTheSlotUCamerasVtableHoldsItAt);
    Run("ARegistryWithoutTheAnchorThrows", ARegistryWithoutTheAnchorThrows);
#ifndef _WIN64
    Run("AnInt3ByteInAPushedNumberIsNotTheInitializersStart", AnInt3ByteInAPushedNumberIsNotTheInitializersStart);
#endif
    Run("TheDtiLayoutIsReadFromItsConstructor", TheDtiLayoutIsReadFromItsConstructor);
    Run("TheSystemUpdateIsTheSlotThatSetsTheAspect", TheSystemUpdateIsTheSlotThatSetsTheAspect);
    Run("HowFieldsAreRegisteredIsLearntOffUCamera", HowFieldsAreRegisteredIsLearntOffUCamera);
    Run("ASystemIsFoundByItsStaticPointer", ASystemIsFoundByItsStaticPointer);
    Run("AnAimOnTheCrosshairIsRead", AnAimOnTheCrosshairIsRead);
    Run("APathNeedsAField", APathNeedsAField);
    Run("ASkeletonIsFoundByItsShape", ASkeletonIsFoundByItsShape);
    Run("FirstPersonIsRead", FirstPersonIsRead);
    Run("FirstPersonControlsAreRead", FirstPersonControlsAreRead);
    Run("TheControlsLookAlongTheGamesAngles", TheControlsLookAlongTheGamesAngles);
    Run("AnArchivePathIsRead", AnArchivePathIsRead);
    Run("AUnitsNextIsLearntFromItsLine", AUnitsNextIsLearntFromItsLine);
    Run("TheLiveUnitsAreWalkedOffSUnitsMoveLines", TheLiveUnitsAreWalkedOffSUnitsMoveLines);
    Run("AReticleIsRead", AReticleIsRead);
    Run("ACollisionSectionIsRead", ACollisionSectionIsRead);
    Run("AHeadIsRead", AHeadIsRead);
    Run("TheGamesMemoryIsReadGuarded", TheGamesMemoryIsReadGuarded);
    Run("TheFovAcrossIsWorkedOutFromTheFovHigh", TheFovAcrossIsWorkedOutFromTheFovHigh);
    Run("TheJointsUnderAJointAreFound", TheJointsUnderAJointAreFound);
    Run("AModelsFacingIsReadFromItsQuat", AModelsFacingIsReadFromItsQuat);
    Run("AJointsMatrixIsTurnedAboutAPoint", AJointsMatrixIsTurnedAboutAPoint);
    Run("ASearchReturnsEveryHitOrThrows", ASearchReturnsEveryHitOrThrows);
    Run("FieldsAreReadFromCreateProperty", FieldsAreReadFromCreateProperty);
    Run("ACreatePropertyThatJumpsIsFollowed", ACreatePropertyThatJumpsIsFollowed);
    Run("ATestOfTheAccumulatorKeepsEveryRegister", ATestOfTheAccumulatorKeepsEveryRegister);
#ifdef _WIN64
    Run("AnEntryOffRbpIsRead", AnEntryOffRbpIsRead);
    Run("PushesAndPopsAreAPointerWide", PushesAndPopsAreAPointerWide);
#endif
    Run("AFieldIsFoundUpTheClassChain", AFieldIsFoundUpTheClassChain);
#ifndef _WIN64
    Run("FieldsAreReadAcrossAPush", FieldsAreReadAcrossAPush);
    Run("AFieldIsReadAfterAnAddToThis", AFieldIsReadAfterAnAddToThis);
    Run("AnArchiveFlagIsFoundByTheCodeThatLoadsIt", AnArchiveFlagIsFoundByTheCodeThatLoadsIt);
    Run("AFieldIsFoundByTheSwitchThatReadsIt", AFieldIsFoundByTheSwitchThatReadsIt);
    Run("TheHitIsProjectedOntoTheCanvas", TheHitIsProjectedOntoTheCanvas);
    Run("TheShotsTraceIsFoundFromTheEye", TheShotsTraceIsFoundFromTheEye);
    Run("APointMissedWhenTheTraceWasFoundJoinsIt", APointMissedWhenTheTraceWasFoundJoinsIt);
    Run("TheShotLandsAtTheNearestPointOnTheTrace", TheShotLandsAtTheNearestPointOnTheTrace);
    Run("AShotPastTheTracesEndsIsNotStoppedAtThem", AShotPastTheTracesEndsIsNotStoppedAtThem);
    Run("ANamedHitCountsOnlyOnTheAim", ANamedHitCountsOnlyOnTheAim);
    Run("TheSpriteTransformIsFoundByTheHudCode", TheSpriteTransformIsFoundByTheHudCode);
    Run("ASpritesParentIsReadOffTheTransform", ASpritesParentIsReadOffTheTransform);
    Run("ASpritesPositionIsReadOffTheTransform", ASpritesPositionIsReadOffTheTransform);
    Run("ThePlayCamerasMoveIsFoundByTheEyeItStores", ThePlayCamerasMoveIsFoundByTheEyeItStores);
    Run("TheStatusBitIsFoundByTheActionsThatSetIt", TheStatusBitIsFoundByTheActionsThatSetIt);
    Run("TheCockpitsAnchorIsFoundByItsEasing", TheCockpitsAnchorIsFoundByItsEasing);
    Run("TheCanvasFitIsFoundInTheCockpit", TheCanvasFitIsFoundInTheCockpit);
    Run("TheSplitFitIsFoundInTheCockpit", TheSplitFitIsFoundInTheCockpit);
    Run("TheSplitPanelMapsAsTheCockpitDoes", TheSplitPanelMapsAsTheCockpitDoes);
    Run("EachCrosshairSpriteMovesByItsOwnPlayersView", EachCrosshairSpriteMovesByItsOwnPlayersView);
    Run("TheEasedAnchorIsTakenOutFromWhereTheCleanAimRests", TheEasedAnchorIsTakenOutFromWhereTheCleanAimRests);
    Run("ASpriteBuiltOutsideItsCockpitIsToldItsCockpitFromTheBuildInside", ASpriteBuiltOutsideItsCockpitIsToldItsCockpitFromTheBuildInside);
    Run("AFullListOfBuildersLetsGoOfTheStaleFirstThenTheLongestUnbuilt", AFullListOfBuildersLetsGoOfTheStaleFirstThenTheLongestUnbuilt);
    Run("TheCockpitThatBuiltASpriteLaysItOutAndAnchorsItsMove", TheCockpitThatBuiltASpriteLaysItOutAndAnchorsItsMove);
    Run("InSinglePlayerTheOneCockpitRunLaysOutASpriteWithNoBuilder", InSinglePlayerTheOneCockpitRunLaysOutASpriteWithNoBuilder);
    Run("CockpitsRunLately", CockpitsRunLately);
    Run("AFullMapMakesRoomByTheStaleThenTheOldest", AFullMapMakesRoomByTheStaleThenTheOldest);
    Run("TheSightsAreReadOffEachPlayersOwnCrosshair", TheSightsAreReadOffEachPlayersOwnCrosshair);
    Run("AViewportIsDrawnByItsVisibleFlagElseBitZeroOfItsAttr", AViewportIsDrawnByItsVisibleFlagElseBitZeroOfItsAttr);
    Run("AnMtStringsLayoutIsReadOffItsConstructor", AnMtStringsLayoutIsReadOffItsConstructor);
    Run("ThePartsAreFoundInTheirUnit", ThePartsAreFoundInTheirUnit);
    Run("APartIsMovedOnlyToAFiniteFloat", APartIsMovedOnlyToAFiniteFloat);
    Run("ThePartsMatrixBuildIsFoundByItsShape", ThePartsMatrixBuildIsFoundByItsShape);
    Run("TheCamerasWallCheckIsFoundByItsCall", TheCamerasWallCheckIsFoundByItsCall);
    Run("ANodesSlotsAreReadOffItsCode", ANodesSlotsAreReadOffItsCode);
    Run("TheCamerasGettersAreFoundByTheirShape", TheCamerasGettersAreFoundByTheirShape);
    Run("TheJointsParentsAreRead", TheJointsParentsAreRead);
#endif
    Run("TheJointsParentsAreReadPastTrailingRoots", TheJointsParentsAreReadPastTrailingRoots);
#ifdef _WIN64
    Run("TheActionLayoutIsReadOffTheCode", TheActionLayoutIsReadOffTheCode);
    Run("TheCrosshairHudIsMovedAndPutBack", TheCrosshairHudIsMovedAndPutBack);
#endif
    Run("TheActionPlayingIsReadFromItsController", TheActionPlayingIsReadFromItsController);
    Run("APlayerPathIsRead", APlayerPathIsRead);
    Run("AGuiReticleIsRead", AGuiReticleIsRead);
    Run("TheAimIsShiftedToWhereItIsDrawn", TheAimIsShiftedToWhereItIsDrawn);
    Run("TheCockpitsCrosshairLandsOnTheShotAtEveryShape", TheCockpitsCrosshairLandsOnTheShotAtEveryShape);
    Run("TheScopePartsHoldOffSixteenByNine", TheScopePartsHoldOffSixteenByNine);
    Run("ThePanelsCrosshairIsOnTheGamesOwnMap", ThePanelsCrosshairIsOnTheGamesOwnMap);
    Run("AStatusPathIsRead", AStatusPathIsRead);
    Run("ThePlayersAreRead", ThePlayersAreRead);
    Run("TheGuiCanvasHoldsOffItsOwnShape", TheGuiCanvasHoldsOffItsOwnShape);
    Run("TheShippedProfilesRead", TheShippedProfilesRead);
#ifdef UHT_PRERELEASE_PROFILES_DIR
    uht::test::Run("PrereleaseTests", [] { PrereleaseTests(); });
#endif
    return uht::test::Tally();
}
