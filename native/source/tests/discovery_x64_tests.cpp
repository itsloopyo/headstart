// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// The 64-bit discovery against hand-assembled x64 code in a PE image built in
// memory: code, writable data, RTTI and an exception directory, laid out as
// MSVC lays out an x64 client.dll and engine.dll. Each function holds what
// the finders in src/discovery_x64.cpp read, with the test's own values.

#include <Windows.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

#include "check.h"
#include "discovery.h"
#include "hud_panel.h"
#include "image.h"
#include "netvars.h"

using namespace uht::source;

namespace {

// Bytes of one function, with RIP-relative operands and calls resolved once
// it is placed.
class Asm {
public:
    Asm& operator()(std::initializer_list<std::uint8_t> bytes) {
        bytes_.insert(bytes_.end(), bytes);
        return *this;
    }
    // `head` up to a disp32 naming `target`, then `tail` (an immediate after it).
    Asm& Rip(std::initializer_list<std::uint8_t> head, Va target, std::initializer_list<std::uint8_t> tail = {}) {
        bytes_.insert(bytes_.end(), head);
        const std::size_t at = bytes_.size();
        bytes_.insert(bytes_.end(), 4, 0);
        bytes_.insert(bytes_.end(), tail);
        fixes_.push_back({at, bytes_.size(), target});
        return *this;
    }
    Asm& Call(Va target) { return Rip({0xE8}, target); }

private:
    friend class Fake;
    struct Fix {
        std::size_t disp, end;
        Va target;
    };
    std::vector<std::uint8_t> bytes_;
    std::vector<Fix> fixes_;
};

// A mapped x64 PE: .text, .data and .rdata, the exception directory written
// when the image is read.
class Fake {
public:
    static constexpr std::uint32_t kText = 0x1000, kData = 0x7000, kRdata = 0x8000, kSize = 0xA000;
    static constexpr std::uint32_t kPdata = kRdata, kUnwind = kRdata + 0x800, kRdataFree = kRdata + 0x810;

    Fake() {
        base_ = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, kSize, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
        if (!base_) throw std::runtime_error("VirtualAlloc failed");
        auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base_);
        dos->e_magic = IMAGE_DOS_SIGNATURE;
        dos->e_lfanew = 0x80;
        nt_ = reinterpret_cast<IMAGE_NT_HEADERS64*>(base_ + 0x80);
        nt_->Signature = IMAGE_NT_SIGNATURE;
        nt_->FileHeader.Machine = IMAGE_FILE_MACHINE_AMD64;
        nt_->FileHeader.NumberOfSections = 3;
        nt_->FileHeader.SizeOfOptionalHeader = sizeof(IMAGE_OPTIONAL_HEADER64);
        nt_->OptionalHeader.Magic = IMAGE_NT_OPTIONAL_HDR64_MAGIC;
        nt_->OptionalHeader.ImageBase = Base();
        nt_->OptionalHeader.SizeOfImage = kSize;
        nt_->OptionalHeader.NumberOfRvaAndSizes = IMAGE_NUMBEROF_DIRECTORY_ENTRIES;
        IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt_);
        const auto section = [&](IMAGE_SECTION_HEADER& h, const char* name, std::uint32_t va, std::uint32_t size, DWORD flags) {
            std::memcpy(h.Name, name, std::strlen(name));
            h.VirtualAddress = va;
            h.Misc.VirtualSize = size;
            h.SizeOfRawData = size;
            h.Characteristics = flags;
        };
        section(s[0], ".text", kText, kData - kText, IMAGE_SCN_CNT_CODE | IMAGE_SCN_MEM_EXECUTE | IMAGE_SCN_MEM_READ);
        section(s[1], ".data", kData, kRdata - kData, IMAGE_SCN_CNT_INITIALIZED_DATA | IMAGE_SCN_MEM_READ | IMAGE_SCN_MEM_WRITE);
        section(s[2], ".rdata", kRdata, kSize - kRdata, IMAGE_SCN_CNT_INITIALIZED_DATA | IMAGE_SCN_MEM_READ);
        std::memset(base_ + kText, 0xCC, kData - kText);
    }
    ~Fake() { VirtualFree(base_, 0, MEM_RELEASE); }
    Fake(const Fake&) = delete;
    Fake& operator=(const Fake&) = delete;

    Va Base() const { return reinterpret_cast<Va>(base_); }

    // Places `a` on a 16-byte boundary; a function (not a leaf) is listed in
    // the exception directory, as MSVC lists every function with a frame.
    Va Put(const Asm& a, bool listed = true) {
        text_ = (text_ + 15) & ~15u;
        const Va at = Base() + text_;
        std::memcpy(base_ + text_, a.bytes_.data(), a.bytes_.size());
        for (const Asm::Fix& f : a.fixes_) {
            const auto rel = static_cast<std::int32_t>(static_cast<std::int64_t>(f.target) - static_cast<std::int64_t>(at + f.end));
            std::memcpy(base_ + text_ + f.disp, &rel, sizeof(rel));
        }
        if (listed) functions_.push_back({text_, text_ + static_cast<std::uint32_t>(a.bytes_.size()), {kUnwind}});
        text_ += static_cast<std::uint32_t>(a.bytes_.size());
        return at;
    }
    Va Ret() { return Put(Asm()({0xC3}), false); }

    Va Global() {
        const Va at = Base() + data_;
        data_ += 8;
        return at;
    }

    Va String(const char* s) {
        rdata_ = (rdata_ + 15) & ~15u;
        const Va at = Base() + rdata_;
        std::memcpy(base_ + rdata_, s, std::strlen(s) + 1);
        rdata_ += static_cast<std::uint32_t>(std::strlen(s)) + 1;
        return at;
    }

    // A vtable with x64 RTTI for `typeName`, serving the base at `offset`.
    Va Vtable(const char* typeName, std::uint32_t offset, const std::vector<Va>& methods) {
        auto it = types_.find(typeName);
        if (it == types_.end()) {
            data_ = (data_ + 15) & ~15u;
            const std::uint32_t type = data_;
            std::memcpy(base_ + type + 16, typeName, std::strlen(typeName) + 1);
            data_ += 16 + static_cast<std::uint32_t>(std::strlen(typeName)) + 1;
            it = types_.emplace(typeName, type).first;
        }
        rdata_ = (rdata_ + 15) & ~15u;
        const std::uint32_t locator = rdata_;
        const std::uint32_t col[6] = {1, offset, 0, it->second, 0, locator};
        std::memcpy(base_ + locator, col, sizeof(col));
        rdata_ += sizeof(col);
        rdata_ = (rdata_ + 7) & ~7u;
        const Va locatorVa = Base() + locator;
        std::memcpy(base_ + rdata_, &locatorVa, 8);
        rdata_ += 8;
        const Va table = Base() + rdata_;
        for (Va m : methods) {
            std::memcpy(base_ + rdata_, &m, 8);
            rdata_ += 8;
        }
        rdata_ += 8;  // a null ends it
        return table;
    }

    Image Map() {
        std::sort(functions_.begin(), functions_.end(), [](const RUNTIME_FUNCTION& a, const RUNTIME_FUNCTION& b) {
            return a.BeginAddress < b.BeginAddress;
        });
        if (functions_.size() * sizeof(RUNTIME_FUNCTION) > kUnwind - kPdata) throw std::logic_error("too many functions");
        std::memcpy(base_ + kPdata, functions_.data(), functions_.size() * sizeof(RUNTIME_FUNCTION));
        nt_->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION] = {
            kPdata, static_cast<DWORD>(functions_.size() * sizeof(RUNTIME_FUNCTION))};
        return Image(Base());
    }

private:
    std::uint8_t* base_ = nullptr;
    IMAGE_NT_HEADERS64* nt_ = nullptr;
    std::uint32_t text_ = kText, data_ = kData, rdata_ = kRdataFree;
    std::vector<RUNTIME_FUNCTION> functions_;
    std::map<std::string, std::uint32_t> types_;
};

void TestArguments() {
    std::printf("-- x64: arguments by the slots a method reads\n");
    Fake f;
    const Va getter = f.Put(Asm()({0x8B, 0x41, 0x08})  // mov eax, [rcx+8]
                                ({0xC3}));             // ret
    const Va setter = f.Put(Asm()({0x89, 0x51, 0x08})  // mov [rcx+8], edx
                                ({0xC3}));             // ret
    const Va third = f.Put(Asm()({0x49, 0x8B, 0xC1})  // mov rax, r9
                               ({0xC3}));             // ret
    const Va fourth = f.Put(Asm()({0x8B, 0x44, 0x24, 0x28})  // mov eax, [rsp+0x28]
                                ({0xC3}));                   // ret
    const Va framed = f.Put(Asm()({0x48, 0x83, 0xEC, 0x28})                    // sub rsp, 0x28
                                ({0x8B, 0x44, 0x24, 0x58})                     // mov eax, [rsp+0x58]: the caller's sixth slot
                                ({0x48, 0x83, 0xC4, 0x28})                     // add rsp, 0x28
                                ({0xC3}));                                     // ret
    const Va overwritten = f.Put(Asm()({0x33, 0xD2})  // xor edx, edx
                                     ({0x8B, 0xC2})   // mov eax, edx
                                     ({0xC3}));       // ret
    const Va spills = f.Put(Asm()({0x44, 0x89, 0x4C, 0x24, 0x20})              // mov [rsp+0x20], r9d
                                ({0x44, 0x89, 0x44, 0x24, 0x18})               // mov [rsp+0x18], r8d
                                ({0x48, 0x89, 0x54, 0x24, 0x10})               // mov [rsp+0x10], rdx
                                ({0xC3}));                                     // ret
    // A frame over a page: __chkstk keeps the argument registers, and rsp drops by eax after it.
    const Va chkstk = f.Ret();
    const Va bigFrame = f.Put(Asm()({0xB8, 0x50, 0x21, 0x00, 0x00})                  // mov eax, 0x2150
                                  .Call(chkstk)                                      // call __chkstk
                                  ({0x48, 0x2B, 0xE0})                               // sub rsp, rax
                                  ({0x48, 0x8B, 0xC2})                               // mov rax, rdx
                                  ({0x48, 0x8B, 0x84, 0x24, 0x80, 0x21, 0x00, 0x00})  // mov rax, [rsp+0x2180]: the sixth slot
                                  ({0x48, 0x81, 0xC4, 0x50, 0x21, 0x00, 0x00})       // add rsp, 0x2150
                                  ({0xC3}));                                         // ret
    const Va callClobbers = f.Put(Asm().Call(chkstk)    // call __chkstk
                                  ({0x48, 0x8B, 0xC2})  // mov rax, rdx
                                  ({0xC3}));            // ret
    const Va virtualCall = f.Put(Asm()({0x48, 0x8B, 0x01})  // mov rax, [rcx]
                                     ({0xFF, 0x50, 0x30})   // call [rax+0x30]
                                     ({0xC3}));             // ret
    const Image image = f.Map();
    CHECK(MethodArguments(image, getter, 0x40) == 0);
    CHECK(MethodArguments(image, setter, 0x40) == 1);
    CHECK(MethodArguments(image, third, 0x40) == 3);
    CHECK(MethodArguments(image, fourth, 0x40) == 4);
    CHECK(MethodArguments(image, framed, 0x40) == 5);
    CHECK(MethodArguments(image, overwritten, 0x40) == 0);
    CHECK(MethodArguments(image, spills, 0x40) == 3);
    CHECK(MethodArguments(image, bigFrame, 0x40) == 5);
    CHECK(MethodArguments(image, callClobbers, 0x40) == 0);
    const Walk w = WalkFunction(image, virtualCall, 0x40);
    CHECK(w.thisCalls == std::set<std::uint32_t>{0x30});
    CHECK(w.returns == std::set<std::uint16_t>{0});
    CHECK(image.FunctionOf(framed + 4) == framed);
}

void TestCursorAndCtor() {
    std::printf("-- x64: IsCursorVisible and the stored argument, by shape\n");
    Fake f;
    // The IsCursorVisible shape FindCursorVisible looks for: a byte of `this`
    // compared with 0 and a dword with 1 before the first ret, no call and no
    // argument. The offsets are made up.
    const auto cursor = [](Asm a) {
        return a({0x83, 0xB9, 0x40, 0x01, 0x00, 0x00, 0x01})  // cmp dword ptr [rcx+0x140], 1
                ({0x80, 0xB9, 0x44, 0x01, 0x00, 0x00, 0x00})  // cmp byte ptr [rcx+0x144], 0
                ({0xC3});                                     // ret
    };
    const Va visible = f.Put(cursor(Asm()), false);
    const Va withArgument = f.Put(cursor(Asm()({0x85, 0xD2})), false);  // test edx, edx first
    const Va callee = f.Ret();
    // A constructor taking an index, by what StoredArgumentField reads of it:
    // `this` and the index kept in rdi and ebx across a call, then the store.
    const auto ctor = [&](std::uint8_t storeRex) {
        return f.Put(Asm()({0x48, 0x8B, 0xF9})                    // mov rdi, rcx
                     ({0x8B, 0xDA})                               // mov ebx, edx
                     .Call(callee)                                // call
                     ({storeRex, 0x89, 0x5F, 0x0C})               // mov [rdi+0xc], ebx (rbx with REX.W)
                     ({0xC3}));                                   // ret
    };
    const Va stores = ctor(0x40);
    const Va storesQword = ctor(0x48);
    const Image image = f.Map();
    CHECK(FindCursorVisible(image, {withArgument, visible}) == 1);
    CHECK(FindCursorVisible(image, {visible, visible}) == -1);
    CHECK(FindCursorVisible(image, {stores}) == -1);
    CHECK(StoredArgumentField(image, stores) == 0xC);
    CHECK(StoredArgumentField(image, storesQword) == 0);
    CHECK(StoredArgumentField(image, visible) == 0);
}

void TestEngineClient() {
    std::printf("-- x64: IVEngineClient's getters by shape\n");
    Fake f;
    const Va signon = f.Global(), maxClients = f.Global(), local = f.Global();
    std::vector<Va> methods;
    for (int i = 0; i < 30; ++i) {
        if (i == 12)
            methods.push_back(f.Put(Asm().Rip({0x8B, 0x05}, local)  // mov eax, [local]
                                        ({0xFF, 0xC0})              // inc eax
                                        ({0xC3}),                   // ret
                                    false));
        else if (i == 21)
            methods.push_back(f.Put(Asm().Rip({0x8B, 0x05}, maxClients)  // mov eax, [max]
                                        ({0xC3}),                        // ret
                                    false));
        else if (i == 8)
            methods.push_back(f.Put(Asm()({0x8B, 0xC2})                       // mov eax, edx
                                        .Rip({0x3B, 0x05}, maxClients)        // cmp eax, [max]
                                        ({0x0F, 0x9C, 0xC0})                  // setl al
                                        ({0xC3}),                             // ret
                                    false));
        else if (i == 26)
            methods.push_back(f.Put(Asm().Rip({0x83, 0x3D}, signon, {0x06})  // cmp dword ptr [signon], 6
                                        ({0x0F, 0x94, 0xC0})                 // sete al
                                        ({0xC3}),                            // ret
                                    false));
        else
            methods.push_back(f.Put(Asm()({0x32, 0xC0})  // xor al, al
                                        ({0xC3}),        // ret
                                    false));
    }
    const Image image = f.Map();
    const EngineClientMethods m = FindEngineClientMethods(image, methods, "test");
    CHECK(m.inGameSlot == 26);
    CHECK(m.isInGame == methods[26] && m.getMaxClients == methods[21] && m.getLocalPlayer == methods[12]);
    std::vector<Va> twice = methods;
    twice[27] = methods[26];
    CHECK(FindSignonTest(image, twice, 6) == -1);
    CHECK(uht::test::Throws([&] { FindEngineClientMethods(image, twice, "test"); }));
    // Nothing compares a player index with the global: no GetMaxClients.
    std::vector<Va> uncompared = methods;
    uncompared[8] = methods[0];
    CHECK(uht::test::Throws([&] { FindEngineClientMethods(image, uncompared, "test"); }));
}

void TestEngineClientByCall() {
    std::printf("-- x64: IVEngineClient's getters reaching the client state through a call\n");
    Fake f;
    const Va state = f.Global(), other = f.Global();
    const Va base = f.Put(Asm().Rip({0x48, 0x8D, 0x05}, state)({0xC3}), false);   // lea rax, [state]; ret
    const Va local = f.Put(Asm().Rip({0x48, 0x8D, 0x05}, other)({0xC3}), false);  // lea rax, [other]; ret
    const Va maxClients = f.Put(Asm()({0x48, 0x83, 0xEC, 0x28})                // sub rsp, 0x28
                                    .Call(base)                                // call
                                    ({0x8B, 0x80, 0x58, 0x01, 0x00, 0x00})     // mov eax, [rax+0x158]
                                    ({0x48, 0x83, 0xC4, 0x28})                 // add rsp, 0x28
                                    ({0xC3}));                                 // ret
    const Va signon = f.Put(Asm()({0x48, 0x83, 0xEC, 0x28})                    // sub rsp, 0x28
                                .Call(base)                                    // call
                                ({0x8B, 0x40, 0x68})                           // mov eax, [rax+0x68]
                                ({0x48, 0x83, 0xC4, 0x28})                     // add rsp, 0x28
                                ({0xC3}));                                     // ret
    const Va localPlayer = f.Put(Asm()({0x48, 0x83, 0xEC, 0x28})               // sub rsp, 0x28
                                     ({0x83, 0xC9, 0xFF})                      // or ecx, -1
                                     .Call(local)                              // call
                                     ({0x8B, 0x80, 0xD8, 0x00, 0x00, 0x00})    // mov eax, [rax+0xd8]
                                     ({0xFF, 0xC0})                            // inc eax
                                     ({0x48, 0x83, 0xC4, 0x28})                // add rsp, 0x28
                                     ({0xC3}));                                // ret
    const Va checks = f.Put(Asm()({0x53})                                      // push rbx
                                ({0x48, 0x83, 0xEC, 0x20})                     // sub rsp, 0x20
                                ({0x8B, 0xDA})                                 // mov ebx, edx
                                .Call(base)                                    // call
                                ({0x3B, 0x98, 0x58, 0x01, 0x00, 0x00})         // cmp ebx, [rax+0x158]
                                ({0x0F, 0x9C, 0xC0})                           // setl al
                                ({0x48, 0x83, 0xC4, 0x20})                     // add rsp, 0x20
                                ({0x5B})                                       // pop rbx
                                ({0xC3}));                                     // ret
    const Va nothing = f.Put(Asm()({0x32, 0xC0})({0xC3}), false);              // xor al, al; ret
    const Image image = f.Map();
    std::string why;
    const EngineClientGetters g = FindEngineClientGetters(image, {nothing, signon, checks, localPlayer, maxClients}, why);
    CHECK(g.getMaxClients == maxClients && g.getLocalPlayer == localPlayer);
    CHECK(!FindEngineClientGetters(image, {nothing, signon, localPlayer, maxClients}, why).getMaxClients);
    CHECK(why.find("0 methods return") != std::string::npos);
}

void TestStaticPropAndEntityList() {
    std::printf("-- x64: IsStaticProp's handle test and IClientEntityList's lookups, by shape\n");
    Fake f;
    const Va masked = f.Put(Asm()({0x48, 0x83, 0xEC, 0x28})                    // sub rsp, 0x28
                                ({0x48, 0x8B, 0x02})                           // mov rax, [rdx]
                                ({0x48, 0x8B, 0xCA})                           // mov rcx, rdx
                                ({0xFF, 0x50, 0x10})                           // call [rax+0x10]
                                ({0x8B, 0x00})                                 // mov eax, [rax]
                                ({0x25, 0x00, 0xF0, 0xFF, 0xFF})               // and eax, 0xfffff000
                                ({0x3D, 0x00, 0x00, 0x00, 0x40})               // cmp eax, 0x40000000
                                ({0x0F, 0x94, 0xC0})                           // sete al
                                ({0x48, 0x83, 0xC4, 0x28})                     // add rsp, 0x28
                                ({0xC3}));                                     // ret
    const Va bit = f.Put(Asm()({0x48, 0x83, 0xEC, 0x28})                       // sub rsp, 0x28
                             ({0x48, 0x8B, 0x02})                              // mov rax, [rdx]
                             ({0x48, 0x8B, 0xCA})                              // mov rcx, rdx
                             ({0x4C, 0x8B, 0x40, 0x08})                        // mov r8, [rax+8]
                             ({0x41, 0xFF, 0xD0})                              // call r8
                             ({0xF7, 0x00, 0x00, 0x00, 0x00, 0x40})            // test dword ptr [rax], 0x40000000
                             ({0x0F, 0x95, 0xC0})                              // setne al
                             ({0x48, 0x83, 0xC4, 0x28})                        // add rsp, 0x28
                             ({0xC3}));                                        // ret
    // EntityCacheInfo_t is 16 bytes on x64: the index scaled by a shift, `this` as the SIB index.
    const Va networkable = f.Put(Asm()({0x48, 0x63, 0xC2})                     // movsxd rax, edx
                                     ({0x48, 0xC1, 0xE0, 0x04})                // shl rax, 4
                                     ({0x48, 0x8B, 0x44, 0x08, 0x28})          // mov rax, [rax+rcx+0x28]
                                     ({0xC3}),                                 // ret
                                 false);
    const Va unknown = f.Put(Asm()({0x8B, 0x02})                               // mov eax, [rdx]
                                 ({0x25, 0xFF, 0x0F, 0x00, 0x00})              // and eax, 0xfff
                                 ({0x48, 0x8B, 0x04, 0xC1})                    // mov rax, [rcx+rax*8]
                                 ({0xC3}),                                     // ret
                             false);
    const auto fromHandle = [&](std::uint8_t call) {
        return f.Put(Asm()({0x48, 0x83, 0xEC, 0x28})                           // sub rsp, 0x28
                         ({0x48, 0x8B, 0x01})                                  // mov rax, [rcx]
                         ({0xFF, 0x50, 0x10})                                  // call [rax+0x10]
                         ({0x48, 0x8B, 0xC8})                                  // mov rcx, rax
                         ({0x48, 0x8B, 0x10})                                  // mov rdx, [rax]
                         ({0xFF, 0x52, call})                                  // call [rdx+call]
                         ({0x48, 0x83, 0xC4, 0x28})                            // add rsp, 0x28
                         ({0xC3}));                                            // ret
    };
    const Va networkableFromHandle = fromHandle(0x20);
    const Va entityFromHandle = fromHandle(0x28);
    const Va entity = f.Put(Asm()({0x48, 0x63, 0xC2})                          // movsxd rax, edx
                                ({0x48, 0x8B, 0x0C, 0xC1})                     // mov rcx, [rcx+rax*8]
                                ({0x48, 0x8B, 0x01})                           // mov rax, [rcx]
                                ({0xFF, 0x60, 0x28}),                          // jmp [rax+0x28]
                            false);
    const Va entityNullFirst = f.Put(Asm()({0x48, 0x63, 0xC2})                 // movsxd rax, edx
                                         ({0x48, 0xC1, 0xE0, 0x04})            // shl rax, 4
                                         ({0x48, 0x8B, 0x0C, 0x08})            // mov rcx, [rax+rcx]
                                         ({0x48, 0x85, 0xC9})                  // test rcx, rcx
                                         ({0x75, 0x03})                        // jne has
                                         ({0x33, 0xC0})                        // xor eax, eax
                                         ({0xC3})                              // ret
                                         ({0x48, 0x8B, 0x01})                  // has: mov rax, [rcx]
                                         ({0xFF, 0x60, 0x28}),                 // jmp [rax+0x28]
                                     false);
    const Va count = f.Put(Asm()({0x8B, 0x41, 0x18})({0xC3}), false);         // mov eax, [rcx+0x18]; ret
    const Image image = f.Map();

    std::optional<StaticPropTest> t = ReadStaticPropTest(image, masked);
    CHECK(t && t->refHandleSlot == 2 && t->mask == 0xFFFFF000 && t->value == 0x40000000);
    t = ReadStaticPropTest(image, bit);
    CHECK(t && t->refHandleSlot == 1 && t->mask == 0x40000000 && t->value == 0x40000000);
    CHECK(!ReadStaticPropTest(image, networkable));

    std::string why;
    EntityListMethods m = FindEntityListMethods(image, {networkable, networkableFromHandle, unknown, entity, entityFromHandle, count}, why);
    CHECK(m.networkable == 0 && m.networkableFromHandle == 1 && m.unknownFromHandle == 2 && m.entity == 3 && m.entityFromHandle == 4);
    m = FindEntityListMethods(image, {entityFromHandle, count, unknown, networkableFromHandle, networkable, entity}, why);
    CHECK(m.networkable == 4 && m.networkableFromHandle == 3 && m.unknownFromHandle == 2 && m.entity == 5 && m.entityFromHandle == 0);
    CHECK(FindEntityListMethods(image, {networkable, networkableFromHandle, unknown, count, entityFromHandle}, why).entity < 0);
    m = FindEntityListMethods(image, {networkable, networkableFromHandle, unknown, entityNullFirst, entityFromHandle, count}, why);
    CHECK(m.networkable == 0 && m.entity == 3 && m.entityFromHandle == 4);
}

void TestClasses() {
    std::printf("-- x64: GetAllClasses and GetClientClass by shape\n");
    Fake f;
    const Va head = f.Global(), clientClass = f.Global();
    const Va readOnly = f.String("not writable");
    const Va loadsHead = f.Put(Asm().Rip({0x48, 0x8B, 0x05}, head)  // mov rax, [head]
                                   ({0xC3}),                        // ret
                               false);
    const Va loadsConstant = f.Put(Asm().Rip({0x48, 0x8B, 0x05}, readOnly)  // mov rax, [readOnly], in .rdata
                                       ({0xC3}),                            // ret
                                   false);
    const Va other = f.Put(Asm()({0x33, 0xC0})  // xor eax, eax
                               ({0xC3}),        // ret
                           false);
    const Va returnsClass = f.Put(Asm().Rip({0x48, 0x8D, 0x05}, clientClass)  // lea rax, [class]
                                      ({0xC3}),                               // ret
                                  false);
    f.Vtable(".?AVC_BaseEntity@@", 0, {other, other, other, other});
    f.Vtable(".?AVC_BaseEntity@@", 8, {other, other});
    f.Vtable(".?AVC_BaseEntity@@", 16, {other, other, returnsClass, other});
    const Image image = f.Map();
    CHECK(FindGetAllClasses(image, {other, loadsConstant, other, loadsHead}) == 3);
    CHECK(FindGetAllClasses(image, {loadsHead, loadsHead}) == -1);
    CHECK(FindGetAllClasses(image, {loadsConstant}) == -1);
    const GetClientClassMethod g = FindGetClientClass(image);
    CHECK(g.slot == 2 && g.clientClass == clientClass);
}

void TestRenderAndCrosshair() {
    std::printf("-- x64: CViewRender::RenderView and GetDrawPosition\n");
    Fake f;
    const Va marker = f.String("CViewRender::Render");
    const Va nothing = f.Ret();
    // RenderView(view, clearFlags, whatToDraw): spills rdx, r8d and r9d.
    const Va renderView = f.Put(Asm()({0x44, 0x89, 0x4C, 0x24, 0x20})  // mov [rsp+0x20], r9d
                                ({0x44, 0x89, 0x44, 0x24, 0x18})       // mov [rsp+0x18], r8d
                                ({0x48, 0x89, 0x54, 0x24, 0x10})       // mov [rsp+0x10], rdx
                                ({0x48, 0x83, 0xEC, 0x28})             // sub rsp, 0x28
                                ({0x48, 0x83, 0xC4, 0x28})             // add rsp, 0x28
                                ({0xC3}));                             // ret
    const Va oneArgument = f.Put(Asm()({0x89, 0x51, 0x08})  // mov [rcx+8], edx
                                     ({0xC3}),              // ret
                                 false);
    const Va threeNotCalled = f.Put(Asm()({0x49, 0x8B, 0xC1})  // mov rax, r9
                                        ({0xC3}),              // ret
                                    false);
    // Render: opens its span, then calls slot 10 and slot 6 on itself.
    const Va render = f.Put(Asm()({0x40, 0x53})                          // push rbx
                            ({0x48, 0x83, 0xEC, 0x40})                   // sub rsp, 0x40
                            ({0x48, 0x8B, 0xD9})                         // mov rbx, rcx
                            .Rip({0x48, 0x8D, 0x0D}, marker)             // lea rcx, [marker]
                            .Call(nothing)                               // call
                            ({0x48, 0x8B, 0x03})                         // mov rax, [rbx]
                            ({0x48, 0x8B, 0xCB})                         // mov rcx, rbx
                            ({0xBA, 0x01, 0x00, 0x00, 0x00})             // mov edx, 1
                            ({0xFF, 0x50, 0x50})                         // call [rax+0x50]
                            ({0x48, 0x8B, 0x03})                         // mov rax, [rbx]
                            ({0x48, 0x8B, 0xCB})                         // mov rcx, rbx
                            ({0x45, 0x33, 0xC9})                         // xor r9d, r9d
                            ({0x45, 0x33, 0xC0})                         // xor r8d, r8d
                            ({0x48, 0x8D, 0x54, 0x24, 0x20})             // lea rdx, [rsp+0x20]
                            ({0xFF, 0x50, 0x30})                         // call [rax+0x30]
                            ({0x48, 0x83, 0xC4, 0x40})                   // add rsp, 0x40
                            ({0x5B})                                     // pop rbx
                            ({0xC3}));                                   // ret
    std::vector<Va> methods(12, nothing);
    methods[5] = render;
    methods[6] = renderView;
    methods[7] = threeNotCalled;
    methods[10] = oneArgument;
    const Va table = f.Vtable(".?AVCViewRender@@", 0, methods);
    f.Vtable(".?AVCViewRender@@", 8, {nothing, nothing});

    // GetDrawPosition(float* x, float* y, bool* behind, const QAngle* offset), tracing with MASK_SHOT.
    const Va getDrawPosition = f.Put(Asm()({0x4C, 0x89, 0x4C, 0x24, 0x20})  // mov [rsp+0x20], r9
                                     ({0x4C, 0x89, 0x44, 0x24, 0x18})       // mov [rsp+0x18], r8
                                     ({0x48, 0x89, 0x54, 0x24, 0x10})       // mov [rsp+0x10], rdx
                                     ({0x48, 0x89, 0x4C, 0x24, 0x08})       // mov [rsp+8], rcx
                                     ({0x41, 0xB8, 0x03, 0x40, 0x00, 0x46})  // mov r8d, 0x46004003
                                     ({0xC3}));                             // ret
    // MASK_SHOT, but reads nothing.
    const Va otherTrace = f.Put(Asm()({0x41, 0xB8, 0x03, 0x40, 0x00, 0x46})  // mov r8d, 0x46004003
                                    ({0xC3}),                                // ret
                                false);
    const Va paint = f.Put(Asm()({0x48, 0x83, 0xEC, 0x28})  // sub rsp, 0x28
                           .Call(getDrawPosition)           // call getDrawPosition
                           .Call(otherTrace)                // call otherTrace
                           ({0x48, 0x83, 0xC4, 0x28})       // add rsp, 0x28
                           ({0xC3}));                       // ret
    f.Vtable(".?AVCHudCrosshair@@", 0, {nothing, nothing});
    const Va panel = f.Vtable(".?AVCHudCrosshair@@", 64, {nothing, paint, nothing});
    const Image image = f.Map();

    const RenderBoundary b = FindRenderBoundary(image);
    CHECK(b.vtable == table && b.render == render && b.renderView == renderView);
    CHECK(b.arguments == 3 && b.renderViewSlot == 6);
    std::string why;
    CHECK(FindCrosshair(image, why) == getDrawPosition);
    // With no CHUDQuickInfo, the quick info stays centred.
    const PaintedCrosshair centred = FindQuickInfo(image, getDrawPosition, why);
    CHECK(centred.paints.empty() && why.find("CHUDQuickInfo") != std::string::npos);
    // The crosshair's own Paint is known all the same, for the slot it is in.
    CHECK(centred.panel.method == paint && centred.panel.vtable == panel);
}

void TestFlashlight() {
    std::printf("-- x64: Garry's Mod's CFlashlightEffect and the shadow manager\n");
    Fake f;
    const Va nothing = f.Ret();
    const Va shadowManager = f.Global();
    // UpdateLight(pos, dir, right, up, distance, flag): reads its sixth slot. It
    // hands the light to the shadow manager: CreateFlashlight(state) at +0x98,
    // UpdateFlashlightState(handle, state) at +0xa0, and a call at +0xb0 with
    // a constant beside the state, which is neither.
    const Va update = f.Put(Asm()({0x40, 0x55})                                             // push rbp
                            ({0x48, 0x8B, 0xEC})                                            // mov rbp, rsp
                            ({0x48, 0x83, 0xEC, 0x60})                                      // sub rsp, 0x60
                            ({0x48, 0x89, 0x74, 0x24, 0x10})                                // mov [rsp+0x10], rsi
                            ({0x48, 0x8B, 0xF1})                                            // mov rsi, rcx
                            ({0x8B, 0x45, 0x40})                                            // mov eax, [rbp+0x40]: the flag
                            .Rip({0x48, 0x8B, 0x0D}, shadowManager)                          // mov rcx, [manager]
                            ({0x48, 0x8D, 0x55, 0xC0})                                      // lea rdx, [rbp-0x40]
                            ({0x48, 0x8B, 0x01})                                            // mov rax, [rcx]
                            ({0xFF, 0x90, 0x98, 0x00, 0x00, 0x00})                          // call [rax+0x98]
                            .Rip({0x48, 0x8B, 0x0D}, shadowManager)                          // mov rcx, [manager]
                            ({0x4C, 0x8D, 0x45, 0xC0})                                      // lea r8, [rbp-0x40]
                            ({0x0F, 0xB7, 0x56, 0x10})                                      // movzx edx, word ptr [rsi+0x10]
                            ({0x48, 0x8B, 0x01})                                            // mov rax, [rcx]
                            ({0xFF, 0x90, 0xA0, 0x00, 0x00, 0x00})                          // call [rax+0xa0]
                            .Rip({0x48, 0x8B, 0x0D}, shadowManager)                          // mov rcx, [manager]
                            ({0x48, 0x8D, 0x55, 0xC0})                                      // lea rdx, [rbp-0x40]
                            ({0x41, 0xB0, 0x01})                                            // mov r8b, 1
                            ({0x48, 0x8B, 0x01})                                            // mov rax, [rcx]
                            ({0xFF, 0x90, 0xB0, 0x00, 0x00, 0x00})                          // call [rax+0xb0]
                            ({0x48, 0x8B, 0x74, 0x24, 0x10})                                // mov rsi, [rsp+0x10]
                            ({0x48, 0x83, 0xC4, 0x60})                                      // add rsp, 0x60
                            ({0x5D})                                                        // pop rbp
                            ({0xC3}));                                                      // ret
    // Takes the delete flag.
    const Va destructor = f.Put(Asm()({0x8B, 0xC2})  // mov eax, edx
                                    ({0xC3}),        // ret
                                false);
    const Va table = f.Vtable(".?AVCFlashlightEffect@@", 0, {destructor, update});
    // CFlashlightEffect(int entIndex) names the vtable and stores the index at +0xc;
    // the default constructor stores zero there.
    f.Put(Asm().Rip({0x48, 0x8D, 0x05}, table)    // lea rax, [vtable]
              ({0x48, 0x8B, 0xF9})                // mov rdi, rcx
              ({0x8B, 0xDA})                      // mov ebx, edx
              .Call(nothing)                      // call
              ({0x89, 0x5F, 0x0C})                // mov [rdi+0xc], ebx
              ({0xC3}));                          // ret
    f.Put(Asm()({0x48, 0x83, 0xEC, 0x28})       // sub rsp, 0x28
              .Rip({0x48, 0x8D, 0x05}, table)  // lea rax, [vtable]
              ({0x48, 0x89, 0x01})              // mov [rcx], rax
              ({0x33, 0xC0})                    // xor eax, eax
              ({0x89, 0x41, 0x0C})              // mov [rcx+0xc], eax
              ({0x48, 0x83, 0xC4, 0x28})        // add rsp, 0x28
              ({0xC3}));                        // ret
    const Image image = f.Map();

    std::string why;
    const Flashlight light = FindFlashlight(image, why);
    CHECK(light.updateLights == std::vector<Va>{update});
    CHECK(!light.byEntity && light.ownerField == 0xC);
    const FlashlightShadow shadow = FindFlashlightShadow(image, light.updateLights, why);
    CHECK(shadow.holder == shadowManager && shadow.create == 0x98 && shadow.update == 0xA0);
}

void TestTraceAndPush() {
    std::printf("-- x64: TraceRay, IVRenderView::Push3DView and the renderer's\n");
    Fake f;
    const Va marker = f.String("TraceRay");
    const Va renderer = f.Global();
    const Va nothing = f.Ret();
    // TraceRay(ray, mask, filter, trace): reads its fifth slot and tests Ray_t+0x40.
    const Va traceRay = f.Put(Asm()({0x48, 0x89, 0x5C, 0x24, 0x08})                          // mov [rsp+8], rbx
                              ({0x48, 0x83, 0xEC, 0x20})                                    // sub rsp, 0x20
                              ({0x48, 0x8B, 0xF2})                                          // mov rsi, rdx
                              ({0x48, 0x8B, 0x5C, 0x24, 0x48})                              // mov rbx, [rsp+0x48]: trace
                              ({0x8A, 0x43, 0x37})                                          // mov al, [rbx+0x37]: startsolid
                              ({0xF3, 0x0F, 0x10, 0x43, 0x2C})                              // movss xmm0, [rbx+0x2c]: fraction
                              .Rip({0x48, 0x8D, 0x0D}, marker)                               // lea rcx, ["TraceRay"]
                              .Call(nothing)                                                // call
                              ({0x4D, 0x8B, 0xC1})                                          // mov r8, r9
                              ({0x80, 0x7E, 0x40, 0x00})                                    // cmp byte ptr [rsi+0x40], 0
                              ({0x48, 0x8B, 0x5C, 0x24, 0x30})                              // mov rbx, [rsp+0x30]
                              ({0x48, 0x83, 0xC4, 0x20})                                    // add rsp, 0x20
                              ({0xC3}));                                                    // ret
    // A Ray_t with the world axis transform pointer first, m_IsRay at +0x48.
    const Va traceRayAfterAxis = f.Put(Asm()({0x48, 0x83, 0xEC, 0x28})  // sub rsp, 0x28
                                       ({0x48, 0x8B, 0xF2})                        // mov rsi, rdx
                                       ({0x48, 0x8B, 0x44, 0x24, 0x50})            // mov rax, [rsp+0x50]: trace
                                       ({0x8A, 0x48, 0x36})                        // mov cl, [rax+0x36]: allsolid
                                       ({0xF3, 0x0F, 0x10, 0x48, 0x2C})            // movss xmm1, [rax+0x2c]: fraction
                                       ({0x8A, 0x48, 0x37})                        // mov cl, [rax+0x37]: startsolid
                                       .Rip({0x48, 0x8D, 0x0D}, marker)            // lea rcx, ["TraceRay"]
                                       ({0x80, 0x7E, 0x48, 0x00})                  // cmp byte ptr [rsi+0x48], 0
                                       ({0x48, 0x83, 0xC4, 0x28})                  // add rsp, 0x28
                                       ({0xC3}));                                  // ret
    const Va traceRayBlind = f.Put(Asm()({0x48, 0x83, 0xEC, 0x28})  // sub rsp, 0x28
                                   ({0x48, 0x8B, 0x44, 0x24, 0x50})            // mov rax, [rsp+0x50]: trace, never read
                                   ({0x48, 0x8B, 0xF2})                        // mov rsi, rdx
                                   .Rip({0x48, 0x8D, 0x0D}, marker)            // lea rcx, ["TraceRay"]
                                   ({0x80, 0x7E, 0x40, 0x00})                  // cmp byte ptr [rsi+0x40], 0
                                   ({0x48, 0x83, 0xC4, 0x28})                  // add rsp, 0x28
                                   ({0xC3}));                                  // ret
    const Va traceRayStartSolidWritten = f.Put(Asm()({0x48, 0x8B, 0x44, 0x24, 0x28})  // mov rax, [rsp+0x28]: trace
                                               ({0x80, 0x78, 0x36, 0x00})        // cmp byte ptr [rax+0x36], 0
                                               ({0x0F, 0x95, 0x40, 0x37})        // setne byte ptr [rax+0x37]
                                               ({0xF3, 0x0F, 0x10, 0x40, 0x2C})  // movss xmm0, [rax+0x2c]
                                               ({0xC3}),                         // ret
                                           false);
    // The trace kept in rsi across accumulator compares and tests, which write
    // no register, and an and, which writes only eax.
    const Va traceRayAccumulator = f.Put(Asm()({0x48, 0x8B, 0x74, 0x24, 0x28})        // mov rsi, [rsp+0x28]: trace
                                         ({0x3D, 0x00, 0x01, 0x00, 0x00})          // cmp eax, 0x100
                                         ({0xA8, 0x01})                            // test al, 1
                                         ({0x25, 0x00, 0x01, 0x00, 0x00})          // and eax, 0x100
                                         ({0x80, 0x7E, 0x37, 0x00})                // cmp byte ptr [rsi+0x37], 0
                                         ({0xF3, 0x0F, 0x10, 0x46, 0x2C})          // movss xmm0, [rsi+0x2c]
                                         ({0xC3}),                                 // ret
                                     false);
    const Va clipRay = f.Put(Asm()({0x80, 0x7A, 0x40, 0x00})  // cmp byte ptr [rdx+0x40], 0
                                 ({0xC3}),                    // ret
                             false);
    // IVRenderView::Push3DView(view, clearFlags, target, frustum): the renderer
    // with the same four and a null depth texture; a tail jump beside it.
    const Va push = f.Put(Asm()({0x48, 0x83, 0xEC, 0x38})                               // sub rsp, 0x38
                          .Rip({0x48, 0x8B, 0x0D}, renderer)                            // mov rcx, [renderer]
                          ({0x48, 0x8B, 0x44, 0x24, 0x60})                              // mov rax, [rsp+0x60]
                          ({0x48, 0xC7, 0x44, 0x24, 0x28, 0x00, 0x00, 0x00, 0x00})      // mov qword ptr [rsp+0x28], 0
                          ({0x48, 0x89, 0x44, 0x24, 0x20})                              // mov [rsp+0x20], rax
                          ({0x4C, 0x8B, 0x11})                                          // mov r10, [rcx]
                          ({0x41, 0xFF, 0x92, 0xB8, 0x00, 0x00, 0x00})                  // call [r10+0xb8]
                          ({0x48, 0x83, 0xC4, 0x38})                                    // add rsp, 0x38
                          ({0xC3}));                                                    // ret
    const Va tail = f.Put(Asm().Rip({0x48, 0x8B, 0x0D}, renderer)           // mov rcx, [renderer]
                              ({0x4C, 0x8B, 0x11})                          // mov r10, [rcx]
                              ({0x49, 0xFF, 0xA2, 0xB8, 0x00, 0x00, 0x00}),  // jmp [r10+0xb8]
                          false);
    const Va changesFlags = f.Put(Asm()({0x48, 0x83, 0xEC, 0x38})                   // sub rsp, 0x38
                                  .Rip({0x48, 0x8B, 0x0D}, renderer)                // mov rcx, [renderer]
                                  ({0x48, 0x8B, 0x44, 0x24, 0x60})                  // mov rax, [rsp+0x60]
                                  ({0x48, 0x89, 0x44, 0x24, 0x20})                  // mov [rsp+0x20], rax
                                  ({0xBA, 0x01, 0x00, 0x00, 0x00})                  // mov edx, 1
                                  ({0x4C, 0x8B, 0x11})                              // mov r10, [rcx]
                                  ({0x41, 0xFF, 0x92, 0xC0, 0x00, 0x00, 0x00})      // call [r10+0xc0]
                                  ({0x48, 0x83, 0xC4, 0x38})                        // add rsp, 0x38
                                  ({0xC3}));                                        // ret
    // The renderer's Push3DView: the view kept in rbx and handed on.
    const Va pushView = f.Put(Asm()({0x48, 0x89, 0x5C, 0x24, 0x08})  // mov [rsp+8], rbx
                                  ({0x57})                          // push rdi
                                  ({0x48, 0x83, 0xEC, 0x20})        // sub rsp, 0x20
                                  ({0x48, 0x8B, 0xDA})              // mov rbx, rdx
                                  ({0x48, 0x8B, 0xF9})              // mov rdi, rcx
                                  .Call(nothing)                    // call
                                  ({0x48, 0x8B, 0xD3})              // mov rdx, rbx
                                  ({0x48, 0x8B, 0xCF})              // mov rcx, rdi
                                  .Call(nothing)                    // call
                                  ({0x48, 0x8B, 0x5C, 0x24, 0x30})  // mov rbx, [rsp+0x30]
                                  ({0x48, 0x83, 0xC4, 0x20})        // add rsp, 0x20
                                  ({0x5F})                          // pop rdi
                                  ({0xC3}));                        // ret
    const Va pushSecond = f.Put(Asm()({0x53})                   // push rbx
                                    ({0x48, 0x83, 0xEC, 0x20})  // sub rsp, 0x20
                                    ({0x49, 0x8B, 0xD8})        // mov rbx, r8
                                    .Call(nothing)              // call
                                    ({0x48, 0x8B, 0xD3})        // mov rdx, rbx
                                    .Call(nothing)              // call
                                    ({0x48, 0x83, 0xC4, 0x20})  // add rsp, 0x20
                                    ({0x5B})                    // pop rbx
                                    ({0xC3}));                  // ret
    const Image image = f.Map();

    std::string why;
    const std::vector<Va> methods = {nothing, clipRay, nothing, nothing, traceRay};
    const TraceRayMethod t = FindTraceRay(image, methods, "test");
    CHECK(t.traceRay == traceRay && t.rayFlags == 0x40);
    std::optional<TraceLayout> layout = FindTraceLayout(image, t.traceRay, methods, why);
    CHECK(layout && layout->fraction == 0x2C && layout->startSolid == 0x37);
    const TraceRayMethod afterAxis = FindTraceRay(image, {nothing, traceRayAfterAxis}, "test");
    CHECK(afterAxis.traceRay == traceRayAfterAxis && afterAxis.rayFlags == 0x48);
    layout = FindTraceLayout(image, afterAxis.traceRay, {nothing, traceRayAfterAxis}, why);
    CHECK(layout && layout->fraction == 0x2C && layout->startSolid == 0x37);
    // startsolid only written, by setne into the trace.
    layout = FindTraceLayout(image, traceRayStartSolidWritten, {}, why);
    CHECK(layout && layout->fraction == 0x2C && layout->startSolid == 0x37);
    layout = FindTraceLayout(image, traceRayAccumulator, {}, why);
    CHECK(layout && layout->fraction == 0x2C && layout->startSolid == 0x37);
    // Nothing read of the trace: TraceRay is still found, and where its fields
    // are is a reason, not a throw, so only the traces go off.
    const TraceRayMethod blind = FindTraceRay(image, {nothing, traceRayBlind}, "test");
    CHECK(blind.traceRay == traceRayBlind);
    why.clear();
    CHECK(!FindTraceLayout(image, blind.traceRay, {nothing, traceRayBlind}, why));
    CHECK(why.find("TraceRay at ") == 0);
    const RendererPush p = FindPush3DView(image, {nothing, tail, push, changesFlags}, why);
    CHECK(p.holder == renderer && p.offset == 0xB8 && p.arguments == 4);
    CHECK(!FindPush3DView(image, {tail, changesFlags}, why).holder);
    CHECK(FindPushedView(image, pushView) == 0);
    CHECK(FindPushedView(image, pushSecond) == 1);
}

void TestSplitScreen() {
    std::printf("-- x64: split screen\n");
    {
        Fake f;
        const Image image = f.Map();
        std::string why;
        const SplitScreenMethods s = FindSplitScreen(image, {}, why);
        CHECK(!s.engineHasOne && !s.vtable);
    }
    Fake f;
    const Va manager = f.Global();
    const Va none = f.Put(Asm()({0x8B, 0x41, 0x08})  // mov eax, [rcx+8]
                           ({0xC3}),                 // ret
                          false);
    const Va two = f.Put(Asm()({0x41, 0x8B, 0xC0})  // mov eax, r8d
                          ({0xC3}),                 // ret
                         false);
    // Slots 5 to 11 each get a function of their own, so a slot picked wrongly is seen.
    const auto noneAt = [&](std::uint8_t disp) { return f.Put(Asm()({0x8B, 0x41, disp})({0xC3}), false); };  // mov eax, [rcx+disp]; ret
    const auto oneWith = [&](int nops) {
        Asm code;
        for (int i = 0; i < nops; ++i) code({0x90});  // nop
        return f.Put(code({0x8B, 0xC2})({0xC3}), false);  // mov eax, edx; ret
    };
    const Va getActive = noneAt(0x08), setActive = oneWith(1), isValid = oneWith(2), firstValid = noneAt(0x10);
    const Va nextValid = oneWith(3), getNum = noneAt(0x18), playerEntity = oneWith(4);
    std::vector<Va> methods = {none, none, two, two, two, getActive, setActive, isValid, firstValid, nextValid, getNum, playerEntity};
    const Va table = f.Vtable(".?AVCSplitScreen@@", 0, methods);
    // IVEngineClient::GetActiveSplitScreenPlayerSlot.
    const Va forward = f.Put(Asm().Rip({0x48, 0x8B, 0x0D}, manager)  // mov rcx, [rip+manager]
                              ({0x48, 0x8B, 0x01})                   // mov rax, [rcx]
                              ({0x48, 0xFF, 0x60, 0x28}),            // jmp [rax+0x28]
                             false);
    const Image image = f.Map();
    std::string why;
    const SplitScreenMethods s = FindSplitScreen(image, {none, forward, none}, why);
    CHECK(s.vtable == table && s.holder == manager && s.getActive == getActive && s.isValid == isValid && s.playerEntity == playerEntity);
}

void TestStoreWidth() {
    std::printf("-- x64: receive proxy widths\n");
    Fake f;
    const Va int8 = f.Put(Asm()({0x8B, 0x41, 0x08})  // mov eax, [rcx+8]
                           ({0x41, 0x88, 0x00})      // mov [r8], al
                           ({0xC3}),                 // ret
                          false);
    const Va int16 = f.Put(Asm()({0x0F, 0xB7, 0x41, 0x08})  // movzx eax, word [rcx+8]
                            ({0x66, 0x41, 0x89, 0x00})      // mov [r8], ax
                            ({0xC3}),                       // ret
                           false);
    const Va int32 = f.Put(Asm()({0x8B, 0x41, 0x08})  // mov eax, [rcx+8]
                            ({0x41, 0x89, 0x00})      // mov [r8], eax
                            ({0xC3}),                 // ret
                           false);
    const Va spills = f.Put(Asm()({0x48, 0x89, 0x5C, 0x24, 0x08})  // mov [rsp+8], rbx
                             ({0x8B, 0x41, 0x08})                  // mov eax, [rcx+8]
                             ({0x41, 0x88, 0x00})                  // mov [r8], al
                             ({0xC3}),                             // ret
                            false);
    const Va forwards = f.Put(Asm()({0x48, 0x83, 0xEC, 0x28})  // sub rsp, 0x28
                                  .Call(int16)                   // call int16
                                  ({0x48, 0x83, 0xC4, 0x28})     // add rsp, 0x28
                                  ({0xC3}));                     // ret
    const Va misforwards = f.Put(Asm()({0x48, 0x83, 0xEC, 0x28})  // sub rsp, 0x28
                                     ({0x33, 0xD2})               // xor edx, edx
                                     .Call(int16)                 // call int16
                                     ({0x48, 0x83, 0xC4, 0x28})   // add rsp, 0x28
                                     ({0xC3}));                   // ret
    const Va forwardThenStore = f.Put(Asm()({0x53})                                // push rbx
                                          ({0x48, 0x83, 0xEC, 0x20})               // sub rsp, 0x20
                                          ({0x49, 0x8B, 0xD8})                     // mov rbx, r8
                                          .Call(int16)                             // call int16
                                          ({0xC7, 0x03, 0x00, 0x00, 0x00, 0x00})  // mov dword [rbx], 0
                                          ({0x48, 0x83, 0xC4, 0x20})               // add rsp, 0x20
                                          ({0x5B})                                 // pop rbx
                                          ({0xC3}));                               // ret
    // Stores, then hands the change on through a vtable.
    const Va tailJumps = f.Put(Asm()({0x8B, 0x41, 0x08})        // mov eax, [rcx+8]
                                ({0x41, 0x89, 0x00})            // mov [r8], eax
                                ({0x48, 0x8B, 0x0A})            // mov rcx, [rdx]
                                ({0x48, 0x8B, 0x01})            // mov rax, [rcx]
                                ({0x48, 0xFF, 0x60, 0x10}),     // jmp [rax+0x10]
                               false);
    const Va switches = f.Put(Asm()({0x8B, 0x41, 0x08})  // mov eax, [rcx+8]
                               ({0x41, 0x89, 0x00})      // mov [r8], eax
                               ({0xFF, 0x24, 0xC1}),     // jmp [rcx+rax*8]
                              false);
    const Image image = f.Map();
    CHECK(StoreWidth(image, int8) == 1);
    CHECK(StoreWidth(image, int16) == 2);
    CHECK(StoreWidth(image, int32) == 4);
    CHECK(StoreWidth(image, spills) == 1);
    CHECK(StoreWidth(image, forwards) == 2);
    CHECK(StoreWidth(image, misforwards) == 0);
    CHECK(StoreWidth(image, forwardThenStore) == 0);
    CHECK(StoreWidth(image, tailJumps) == 4);
    CHECK(StoreWidth(image, switches) == 0);
}

void TestFieldGetters() {
    std::printf("-- x64: field getters\n");
    Fake f;
    const Va nearGetter = f.Put(Asm()({0x48, 0x8B, 0x41, 0x50, 0xC3}), false);                    // mov rax, [rcx+0x50]; ret
    const Va farGetter = f.Put(Asm()({0x48, 0x8B, 0x81, 0x58, 0x01, 0x00, 0x00, 0xC3}), false);    // mov rax, [rcx+0x158]; ret
    const Va dwordGetter = f.Put(Asm()({0x8B, 0x41, 0x2C, 0xC3}), false);                           // mov eax, [rcx+0x2c]; ret
    const Va otherObject = f.Put(Asm()({0x48, 0x8B, 0x42, 0x2C, 0xC3}), false);                     // mov rax, [rdx+0x2c]; ret
    const Image image = f.Map();
    CHECK((FieldGetters(image, {dwordGetter, nearGetter, otherObject, farGetter, nearGetter}) == std::vector<std::int32_t>{0x50, 0x158}));
}

}  // namespace

void TestX64Discovery() {
    TestArguments();
    TestCursorAndCtor();
    TestEngineClient();
    TestEngineClientByCall();
    TestStaticPropAndEntityList();
    TestClasses();
    TestRenderAndCrosshair();
    TestFlashlight();
    TestTraceAndPush();
    TestSplitScreen();
    TestStoreWidth();
    TestFieldGetters();
}
