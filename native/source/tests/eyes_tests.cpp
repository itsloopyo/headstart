// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// What drawing a frame for each eye needs of the engine, against hand-assembled code in a PE image built in memory
// that has the build's own word size, and the arithmetic of the two views. Each function holds what the finders in
// src/eyes_discovery.cpp read, with the test's own values.

#include <Windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "check.h"
#include "connection.h"
#include "discovery.h"
#include "eyes_discovery.h"
#include "eyes_math.h"
#include "image.h"
#include "view_setup.h"

using namespace uht;
using namespace uht::source;
using test::Near;

namespace {

using Bytes = std::vector<std::uint8_t>;
constexpr std::size_t kWord = sizeof(Va);

Bytes Join(std::initializer_list<Bytes> parts) {
    Bytes all;
    for (const Bytes& p : parts) all.insert(all.end(), p.begin(), p.end());
    return all;
}

template <class T>
Bytes As(T value) {
    Bytes b(sizeof value);
    std::memcpy(b.data(), &value, sizeof value);
    return b;
}

class Fake {
public:
    static constexpr std::uint32_t kText = 0x1000, kData = 0x3000, kSize = 0x5000;

    Fake() {
        base_ = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, kSize, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
        if (!base_) throw std::runtime_error("VirtualAlloc failed");
        auto* const dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base_);
        dos->e_magic = IMAGE_DOS_SIGNATURE;
        dos->e_lfanew = 0x80;
        nt_ = reinterpret_cast<IMAGE_NT_HEADERS*>(base_ + 0x80);
        nt_->Signature = IMAGE_NT_SIGNATURE;
        nt_->FileHeader.Machine = kWord == 8 ? IMAGE_FILE_MACHINE_AMD64 : IMAGE_FILE_MACHINE_I386;
        nt_->FileHeader.NumberOfSections = 2;
        nt_->FileHeader.SizeOfOptionalHeader = sizeof nt_->OptionalHeader;
        nt_->OptionalHeader.SizeOfImage = kSize;
        IMAGE_SECTION_HEADER* const s = IMAGE_FIRST_SECTION(nt_);
        s[0].VirtualAddress = kText, s[0].Misc.VirtualSize = kData - kText, s[0].Characteristics = IMAGE_SCN_MEM_EXECUTE | IMAGE_SCN_MEM_READ;
        s[1].VirtualAddress = kData, s[1].Misc.VirtualSize = kSize - kData, s[1].Characteristics = IMAGE_SCN_MEM_READ | IMAGE_SCN_MEM_WRITE;
        std::memset(base_ + kText, 0xCC, kData - kText);
    }
    ~Fake() { VirtualFree(base_, 0, MEM_RELEASE); }
    Fake(const Fake&) = delete;
    Fake& operator=(const Fake&) = delete;

    Va Base() const { return reinterpret_cast<Va>(base_); }
    Image Map() const { return Image(Base()); }

    // Where the next piece of code goes, 32 bytes of padding after the last.
    Va Next() const { return Base() + text_; }
    Va Code(const Bytes& b) {
        const Va at = Next();
        functions_.push_back({text_, text_ + static_cast<std::uint32_t>(b.size())});
        std::memcpy(base_ + text_, b.data(), b.size());
        text_ = (text_ + static_cast<std::uint32_t>(b.size()) + 47) & ~15u;
        return at;
    }
    Va Data(const Bytes& b) {
        const Va at = Base() + data_;
        std::memcpy(base_ + data_, b.data(), b.size());
        data_ = (data_ + static_cast<std::uint32_t>(b.size()) + 15) & ~15u;
        return at;
    }
    Va Text(const std::string& s) {
        Bytes b(s.begin(), s.end());
        b.push_back(0);
        return Data(b);
    }

    Va Vtable(const std::string& type, const std::vector<Va>& methods, std::uint32_t offset = 0) {
        Bytes name(2 * kWord);
        name.insert(name.end(), type.begin(), type.end());
        name.push_back(0);
        const Va descriptor = Data(name);
        const auto of = [this](Va at) { return static_cast<std::uint32_t>(kWord == 8 ? at - Base() : at); };
        const Va locator = Base() + data_;
        Data(Join({As<std::uint32_t>(kWord == 8), As(offset), As(0u), As(of(descriptor)), As(0u), As(of(locator))}));
        Bytes table = As(locator);
        for (const Va m : methods) table = Join({table, As(m)});
        table.insert(table.end(), kWord, 0);
        return Data(table) + kWord;
    }

    // The table an x64 image has of its functions, with each piece of code so far as one.
    void ListFunctions() {
        const auto unwind = static_cast<std::uint32_t>(Data({1, 0, 0, 0}) - Base());
        Bytes table;
        for (const auto& [begin, end] : functions_) table = Join({table, As(begin), As(end), As(unwind)});
        nt_->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION] = {static_cast<DWORD>(Data(table) - Base()), static_cast<DWORD>(table.size())};
    }

    // An import table of one DLL with these names. The slot of each.
    std::vector<Va> Imports(const std::vector<std::string>& names) {
        Bytes list;
        for (const std::string& n : names) list = Join({list, As(Text("\1\1" + n) - Base())});
        list.insert(list.end(), kWord, 0);
        const Va wanted = Data(list), slots = Data(list);
        IMAGE_IMPORT_DESCRIPTOR d[2]{};
        d[0].OriginalFirstThunk = static_cast<DWORD>(wanted - Base());
        d[0].FirstThunk = static_cast<DWORD>(slots - Base());
        d[0].Name = static_cast<DWORD>(Text("tier0.dll") - Base());
        Bytes b(sizeof d);
        std::memcpy(b.data(), d, sizeof d);
        nt_->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT] = {static_cast<DWORD>(Data(b) - Base()), sizeof d};
        std::vector<Va> out;
        for (std::size_t i = 0; i < names.size(); ++i) out.push_back(slots + i * kWord);
        return out;
    }

private:
    std::uint8_t* base_ = nullptr;
    IMAGE_NT_HEADERS* nt_ = nullptr;
    std::uint32_t text_ = kText, data_ = kData;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> functions_;
};

// Code under construction: where it will lie, for what is relative to it.
struct Asm {
    Va at;
    Bytes b;
    Asm& operator()(std::initializer_list<std::uint8_t> bytes) {
        b.insert(b.end(), bytes);
        return *this;
    }
    Asm& Far(std::uint8_t opcode, Va target) {  // call or jmp rel32
        b.push_back(opcode);
        return Word(static_cast<std::uint32_t>(target - (at + b.size() + 4)));
    }
    Asm& CallThrough(Va slot) {  // call [slot]
        b.insert(b.end(), {0xFF, 0x15});
        return Word(static_cast<std::uint32_t>(kWord == 8 ? slot - (at + b.size() + 4) : slot));
    }
    Asm& Word(std::uint32_t v) {
        const Bytes w = As(v);
        b.insert(b.end(), w.begin(), w.end());
        return *this;
    }
};

struct Matrix {
    std::uint32_t flag, top, fov, zNear, aspect;
    std::uint8_t mask = 0;  // 0: the flag is a byte held against 0
    std::uint32_t skipped = ~0u;
};

// The engine's matrix function: the aspect ratio, then the flag, the four edges, the planes and the field of view.
void PutMatrix(Fake& f, const Matrix& m) {
    Asm a{f.Next(), {}};
    const auto fld = [&](std::uint32_t field) { a({0xD9, 0x86}).Word(field); };  // fld dword [esi+field]
    fld(m.aspect);
    for (int i = 0; i < 4; ++i) a({0x90});
    if (m.mask) a({0xF6, 0x86}).Word(m.flag)({m.mask});  // test byte [esi+flag], mask
    else a({0x80, 0xBE}).Word(m.flag)({0x00});           // cmp byte [esi+flag], 0
    a({0x74, 0x40});                                     // je
    for (const std::uint32_t r : {m.top, m.top + 4, m.top + 8, m.top + 12, m.zNear, m.zNear + 4, m.fov})
        if (r != m.skipped) fld(r);
    a.Far(0xE8, f.Next());
    for (int i = 0; i < 4; ++i) a({0x90});
    a({0xC3});
    f.Code(a.b);
    f.Code(Bytes(0x400, 0x90));  // the next is too far on to read this one's fields as its own
}

void TestEyeFields() {
    std::printf("-- the fields of an eye's part of a view\n");
    std::string why;
    {
        Fake f;
        PutMatrix(f, {0x70, 0x74, 0x38, 0x58, 0x6C});
        const auto e = FindEyeFields(f.Map(), why);
        CHECK(e && e->top == 0x74 && e->bottom == 0x78 && e->left == 0x7C && e->right == 0x80);
        CHECK(e && e->flag == 0x70 && e->flagMask == 1 && e->aspect == 0x6C && e->fov == 0x38 && e->zNear == 0x58);
    }
    {
        // One bit of a byte, after the edges.
        Fake f;
        PutMatrix(f, {0xCC, 0xBC, 0x40, 0x50, 0x64, 2});
        const auto e = FindEyeFields(f.Map(), why);
        CHECK(e && e->top == 0xBC && e->right == 0xC8 && e->flag == 0xCC && e->flagMask == 2 && e->aspect == 0x64);
    }
    {
        // The same function twice, as an engine that has it inlined holds it.
        Fake f;
        PutMatrix(f, {0x70, 0x74, 0x38, 0x58, 0x6C});
        PutMatrix(f, {0x70, 0x74, 0x38, 0x58, 0x6C});
        CHECK(FindEyeFields(f.Map(), why).has_value());
    }
    {
        Fake f;
        PutMatrix(f, {0x70, 0x74, 0x38, 0x58, 0x6C});
        PutMatrix(f, {0xCC, 0xBC, 0x40, 0x50, 0x64, 2});
        CHECK(!FindEyeFields(f.Map(), why) && why.find("two different") != std::string::npos);
    }
    {
        // An edge that is not read, and an aspect ratio that is nowhere near the planes.
        Fake f;
        PutMatrix(f, {0x70, 0x74, 0x38, 0x58, 0x6C, 0, 0x7C});
        PutMatrix(f, {0x70, 0x74, 0x38, 0x58, 0x20});
        CHECK(!FindEyeFields(f.Map(), why) && why.find("no code") != std::string::npos);
    }
}

void TestRenderContext() {
    std::printf("-- GetRenderContext\n");
    Fake f;
    const std::vector<Va> tls = f.Imports({"?Set@CThreadLocalBase@@QAEXPAX@Z", "Msg", "?Get@CThreadLocalBase@@QBEPAXXZ"});
    const Va helper = f.Code({0xC3});
    const auto method = [&](bool counts, bool asksMore) {
        Asm a{f.Next(), {}};
        a.CallThrough(tls[2])({0x85, 0xC0, 0x75, 0x06}).CallThrough(tls[0]);  // call Get; test eax, eax; jne; call Set
        if (counts) a({0x8B, 0x10, 0xFF, 0x12});                              // mov edx, [eax]; call [edx]
        if (asksMore) a.Far(0xE8, helper);
        return f.Code(a({0xC3}).b);
    };
    const Va more = method(false, true), plain = method(false, false), counted = method(true, false);
    const Image image = f.Map();
    std::string why;
    ContextGetter g = FindGetRenderContext(image, {helper, more, plain, counted}, why);
    CHECK(g.slot == 2 && !g.counted);
    g = FindGetRenderContext(image, {more, counted}, why);
    CHECK(g.slot == 1 && g.counted);
    CHECK(FindGetRenderContext(image, {helper, more}, why).slot == -1 && why.find("2 methods") != std::string::npos);
    Fake none;
    none.Imports({"Msg"});
    CHECK(FindGetRenderContext(none.Map(), {}, why).slot == -1 && why.find("CThreadLocalBase") != std::string::npos);
}

void TestCallQueue() {
    std::printf("-- the material system's call queue\n");
    std::string why;
    const Bytes field = kWord == 8 ? Bytes{0x48, 0x8D, 0x41, 0x40, 0xC3} : Bytes{0x8D, 0x41, 0x40, 0xC3};  // lea eax, [ecx+0x40]; ret
    const Bytes null{0x33, 0xC0, 0xC3};                                                                    // xor eax, eax; ret
    const char* const kQueued = ".?AVCMatQueuedRenderContext@@";
    const char* const kDirect = ".?AVCMatRenderContext@@";
    {
        Fake f;
        const Va own = f.Code(field), none = f.Code(null), other = f.Code({0xC3});
        // A slot where both answer a field, and one where both answer null, come first.
        const Va queued = f.Vtable(kQueued, {other, own, none, own}), direct = f.Vtable(kDirect, {other, own, none, none});
        const Va queue = f.Vtable(".?AVCCallQueueExternal@CMatQueuedRenderContext@@", {other});
        const CallQueue q = FindCallQueue(f.Map(), why);
        CHECK(q.slot == 3 && q.queueVtable == queue && !q.enqueue);
        CHECK((q.contexts == std::vector<Va>{queued, direct}));
    }
#ifndef _WIN64
    {
        // IMatRenderContext::Flush as Portal has it, as Left 4 Dead 2 has it, and one that calls another thing the second time.
        const auto flush = [&](std::uint8_t second, bool nothing) {
            Fake f;
            const Va own = f.Code(field), none = f.Code(null), other = f.Code({0xC3});
            const Bytes code{0x55, 0x8B, 0xEC, 0x8B, 0x0D, 0x44, 0x45, 0x12, 0x10, 0x8B, 0x01, 0xFF, 0x90, 0xCC, 0x01, 0, 0, 0x80, 0x7D, 0x08, 0x00, 0x74, 0x0E,
                             0x8B, 0x0D, 0x44, 0x45, 0x12, 0x10, 0x8B, 0x01, 0xFF, 0x90, second, 0x01, 0, 0, 0x5D, 0xC2, 0x04, 0x00};
            const Va drawn = f.Code(nothing ? Bytes{0xC2, 0x04, 0x00} : code);
            f.Vtable(kQueued, {other, other, other, other, other, own}), f.Vtable(kDirect, {other, other, other, other, drawn, none});
            f.Vtable(".?AVCCallQueueExternal@CMatQueuedRenderContext@@", {other});
            const CallQueue q = FindCallQueue(f.Map(), why);
            CHECK(q.slot == 5);
            return q.flush;
        };
        CHECK(flush(0xCC, false) == 4 && flush(0xD0, false) == -1 && flush(0, true) == -1);
    }
#endif
    {
        // The queued context answers its own queue as well. The one for others is where the constructor puts that class.
        Fake f;
        const Bytes inner = kWord == 8 ? Bytes{0x48, 0x8D, 0x41, 0x20, 0xC3} : Bytes{0x8D, 0x41, 0x20, 0xC3};
        const Va own = f.Code(field), engines = f.Code(inner), none = f.Code(null);
        f.Vtable(kQueued, {engines, own}), f.Vtable(kDirect, {none, none});
        const Va queue = f.Vtable(".?AVCCallQueueExternal@CMatQueuedRenderContext@@", {none});
        CHECK(FindCallQueue(f.Map(), why).slot == -1 && why.find("more than one") != std::string::npos);
        if (kWord == 4) {
            f.Code(Join({{0xC7, 0x46, 0x40}, As(static_cast<std::uint32_t>(queue)), {0xC3}}));  // mov dword [esi+0x40], the class
            CHECK(FindCallQueue(f.Map(), why).slot == 1);
            f.Code(Join({{0xC7, 0x86}, As(0x20u), As(static_cast<std::uint32_t>(queue)), {0xC3}}));
            CHECK(FindCallQueue(f.Map(), why).slot == -1);
        }
    }
    {
        // Two methods that answer the same one, as Garry's Mod has them.
        Fake f;
        const Va own = f.Code(field), none = f.Code(null);
        f.Vtable(kQueued, {own, own}), f.Vtable(kDirect, {none, none});
        f.Vtable(".?AVCCallQueueExternal@CMatQueuedRenderContext@@", {none});
        CHECK(FindCallQueue(f.Map(), why).slot == 0);
    }
    // No class of its own: the function that the context's queued calls end in.
    const auto built = [&](int first, int second) {
        Fake f;
        const Va own = f.Code(field), none = f.Code(null), enqueue = f.Code({0xC3}), another = f.Code({0xC3});
        std::vector<Va> methods{own};
        const auto calls = [&](Va target, std::uint8_t how) {
            Asm a{f.Next(), {}};
            methods.push_back(f.Code(a({0x90}).Far(how, target)({0xC3}).b));
        };
        for (int i = 0; i < first; ++i) calls(enqueue, i % 2 ? 0xE9 : 0xE8);
        for (int i = 0; i < second; ++i) calls(another, 0xE8);
        f.Vtable(kQueued, methods);
        f.Vtable(kDirect, {none});
        const CallQueue q = FindCallQueue(f.Map(), why);
        return q.slot == 0 && !q.queueVtable && q.enqueue == enqueue;
    };
    CHECK(built(8, 3));
    CHECK(!built(5, 5) && why.find("no one function") != std::string::npos);
    {
        Fake f;
        const Va own = f.Code(field);
        f.Vtable(kQueued, {own});
        CHECK(FindCallQueue(f.Map(), why).slot == -1 && why.find("no single") != std::string::npos);
        f.Vtable(kDirect, {own});
        CHECK(FindCallQueue(f.Map(), why).slot == -1 && why.find("no method") != std::string::npos);
    }
}

void TestVguiPaint() {
    std::printf("-- the engine's vgui Paint\n");
    Fake f;
    const Va vgui = f.Data(Bytes(8)), other = f.Data(Bytes(8));
    const auto accessor = [&](Va object) {
        Asm a{f.Next(), {}};
        if (kWord == 8) a({0x48, 0x8D, 0x05}).Word(static_cast<std::uint32_t>(object - (a.at + 7)));  // lea rax, [rip+object]
        else a({0xB8}).Word(static_cast<std::uint32_t>(object));                                       // mov eax, object
        return f.Code(a({0xC3}).b);
    };
    const Va getVgui = accessor(vgui), getOther = accessor(other);
    const auto forwards = [&](Va get, std::uint8_t slot, bool argument) {
        Asm a{f.Next(), {}};
        const auto entry = static_cast<std::uint8_t>(slot * kWord);
        if (kWord == 8) {
            if (argument) a({0x8B, 0xDA});                           // mov ebx, edx
            a.Far(0xE8, get)({0x48, 0x8B, 0x10, 0x48, 0x8B, 0xC8});  // call get; mov rdx, [rax]; mov rcx, rax
        } else {
            if (argument) a({0x55, 0x8B, 0xEC});                     // push ebp; mov ebp, esp
            a.Far(0xE8, get)({0x8B, 0x10, 0x8B, 0xC8});              // call get; mov edx, [eax]; mov ecx, eax
            if (argument) a({0x5D});                                 // pop ebp
        }
        return f.Code(a({0xFF, 0x62, entry}).b);                     // jmp [edx+entry]
    };
    const Va paint = forwards(getVgui, 13, true), postInit = forwards(getVgui, 5, false), ofOther = forwards(getOther, 9, true);
    const Image image = f.Map();
    std::string why;
    CHECK(FindVguiPaint(image, {postInit, ofOther, paint}, vgui, why) == 13);
    CHECK(FindVguiPaint(image, {postInit, paint}, 0, why) == 13);
    CHECK(FindVguiPaint(image, {ofOther, paint}, 0, why) == -1 && why.starts_with("2 slots"));
    CHECK(FindVguiPaint(image, {postInit}, vgui, why) == -1 && why.starts_with("0 slots"));
}

// The renderer's methods as FindWorldLists reads them, in the shape each build's compiler gives them.
struct Renderer {
    static constexpr std::uint32_t kSize = 0x18C, kCount = 0xE8, kStack = 0xD8;

    Fake f;
    Va said = 0;

    // The top of the stack, and `on` bytes further.
    Va Top(std::uint32_t on = 0) {
        Asm a{f.Next(), {}};
        if (kWord == 8) {
            a({0x8B, 0x81}).Word(kCount)({0xFF, 0xC8, 0x48, 0x69, 0xC0}).Word(kSize);  // mov eax, [rcx+count]; dec eax; imul rax, rax, size
            a({0x48, 0x03, 0x81}).Word(kStack);                                        // add rax, [rcx+stack]
            if (on) a({0x48, 0x83, 0xC0, static_cast<std::uint8_t>(on)});              // add rax, on
        } else {
            a({0x69, 0x91}).Word(kCount).Word(kSize)({0x8B, 0x81}).Word(kStack);  // imul edx, [ecx+count], size; mov eax, [ecx+stack]
            a({0x05}).Word(on - kSize)({0x03, 0xC2});                             // add eax, on - size; add eax, edx
        }
        return f.Code(a({0xC3}).b);
    }
    // Takes `arguments`, names `size` and calls `callee`.
    Va Method(int arguments, std::uint32_t size, Va callee = 0) {
        Asm a{f.Next(), {}};
        if (kWord == 8) {
            if (arguments > 3) a({0x48, 0x8B, 0x44, 0x24, static_cast<std::uint8_t>(8 + 8 * arguments)});  // mov rax, [rsp+the last]
            else if (arguments == 3) a({0x4C, 0x89, 0xC8});                                                 // mov rax, r9
            else if (arguments == 2) a({0x4C, 0x89, 0xC0});                                                 // mov rax, r8
            else a({0x48, 0x89, 0xD0});                                                                     // mov rax, rdx
        }
        if (size) a({0x69, 0x89}).Word(kCount).Word(size);  // imul ecx, [ecx+count], size
        if (callee) a.Far(0xE8, callee);
        if (kWord == 8) a({0xC3});
        else a({0xC2, static_cast<std::uint8_t>(4 * arguments), 0});
        return f.Code(a.b);
    }
    Va Names(Va text) {
        Asm a{f.Next(), {}};
        if (kWord == 8) a({0x48, 0x8D, 0x0D}).Word(static_cast<std::uint32_t>(text - (a.at + 7)));  // lea rcx, [rip+text]
        else a({0x68}).Word(static_cast<std::uint32_t>(text))({0x58});                              // push text; pop eax
        return f.Code(a({0xC3}).b);
    }
};

void TestWorldLists() {
    std::printf("-- the renderer's list of what the world draws\n");
    std::string why;
    for (const int context : {0, 1}) {
        Renderer r;
        const Va areas = r.Names(r.f.Text("(%d), Viewer area: (solid space)")), sort = r.Method(1, 0, areas);
        const Va origin = r.Top(0x40), top = r.Top(), build = r.Method(6, 0, sort), push = r.Method(5 + context, Renderer::kSize);
        const Va shorter = r.Method(4 + context, 0, push), push2d = r.Method(4 + context, Renderer::kSize), pop = r.Method(1 + context, Renderer::kSize);
        const Image image = r.f.Map();
        const std::vector<Va> all{build, origin, top, push, shorter, push2d, pop, r.Method(1 + context, 0)};
        const WorldLists w = FindWorldLists(image, all, 3, 5 + context, why);
        CHECK(w.build == build && w.current == top && w.pop == pop && w.viewSize == Renderer::kSize);
        CHECK(w.pushArguments == 5 + context && w.popArguments == 1 + context);
        const auto without = [&](Va one) {
            std::vector<Va> some = all;
            std::ranges::replace(some, one, shorter);
            return FindWorldLists(image, some, 3, 5 + context, why).build == 0;
        };
        CHECK(without(top) && why.starts_with("0 methods"));
        CHECK(without(build) && why.find("list the world") != std::string::npos);
        // The next that takes one argument does nothing with the stack.
        CHECK(without(pop) && why.find("off its stack") != std::string::npos);
        std::vector<Va> twice = all;
        twice.push_back(r.Method(6, 0, sort));
        CHECK(!FindWorldLists(r.f.Map(), twice, 3, 5 + context, why).build && why.starts_with("2 methods"));
    }
}

void TestMotionBlur() {
    std::printf("-- the client's motion blur\n");
    std::string why;
    Renderer r;
    const Va text = r.f.Text("dev/motion_blur"), other = r.Method(0, 0), blur = r.Names(text);
    r.Method(1, 0, other), r.Method(1, 0, blur);
    r.f.ListFunctions();
    CHECK(FindMotionBlur(r.f.Map(), why) == blur);
#ifndef _WIN64
    {
        // What reads as a call into the middle of the function, and one before it that runs on into it.
        Renderer m;
        const Va named = m.f.Text("dev/motion_blur");
        m.Method(0, 0);
        const Va at = m.f.Next();
        Asm a{at, {}};
        for (int i = 0; i < 40; ++i) a({0x90});
        a({0x68}).Word(static_cast<std::uint32_t>(named))({0x58, 0xC3});
        m.f.Code(a.b);
        m.Method(1, 0, at), m.Method(1, 0, at + 16);
        CHECK(FindMotionBlur(m.f.Map(), why) == at);
    }
#endif
    // One of two functions that name it.
    r.Method(1, 0, r.Names(text));
    r.f.ListFunctions();
    CHECK(!FindMotionBlur(r.f.Map(), why) && why.starts_with("2 functions"));
    Fake none;
    CHECK(!FindMotionBlur(none.Map(), why) && why.find("not one dev/motion_blur") != std::string::npos);
}

// Left 4 Dead 2's two, as its client has them.
void TestDrawnThisFrame() {
    std::printf("-- who the glow asks after\n");
    std::string why;
    Fake none;
    CHECK(FindDrawnThisFrame(none.Map(), why).empty() && why.empty());

    Fake f;
    f.Text("glow_player");
    CHECK(FindDrawnThisFrame(f.Map(), why).empty() && why.starts_with("0 functions"));
#ifndef _WIN64
    const auto globals = static_cast<std::uint32_t>(f.Data(Bytes(16))), engine = static_cast<std::uint32_t>(f.Data(Bytes(16)));
    const auto asks = [&](std::uint32_t field, std::uint8_t sib, std::uint8_t of) {
        Asm a{f.Next(), {}};
        a({0x56, 0x8B, 0xF1, 0x8B, 0x0D}).Word(engine)({0x8B, 0x01, 0x8B, 0x90}).Word(0x1F8);  // push esi; mov esi, ecx; mov ecx, [engine]; mov eax, [ecx]; mov edx, [eax+0x1f8]
        a({0xFF, 0xD2, 0x8B, 0x84, sib}).Word(field)({0x8B, 0x15}).Word(globals);               // call edx; mov eax, [esi+eax*4+field]; mov edx, [globals]
        return f.Code(a({0x33, 0xC9, 0x3B, 0x42, of, 0x5E, 0x0F, 0x94, 0xC0, 0xC3}).b);          // xor ecx, ecx; cmp eax, [edx+of]; pop esi; sete al; ret
    };
    f.Code(Bytes(64, 0x90));  // neither is the first of the client's code
    const Va survivor = asks(0x1BAC, 0x86, 4);
    asks(0x1BAC, 0x86, 8), asks(0x1BAC, 0x06, 4);  // another field of the globals, and one that is not of a list
    CHECK(FindDrawnThisFrame(f.Map(), why).empty() && why.starts_with("1 functions"));
    const Va infected = asks(0x1304, 0x86, 4);
    CHECK(FindDrawnThisFrame(f.Map(), why) == (std::vector<Va>{survivor, infected}));
    asks(0x1404, 0x86, 4);
    CHECK(FindDrawnThisFrame(f.Map(), why).empty() && why.starts_with("3 functions"));
#endif
}

// Left 4 Dead 2's proxy, as its client has it, and The Stanley Parable's, whose vtable goes through a table of jumps.
void TestEdgeBlur() {
    std::printf("-- the blurred edges of the client's last pass\n");
    std::string why;
    Fake none;
    CHECK(!FindEdgeBlur(none.Map(), why).bind && why.empty());
    Fake alone;
    alone.Text("$blurredVignetteEnable");
    CHECK(!FindEdgeBlur(alone.Map(), why).bind && why.starts_with("0 places"));
#ifndef _WIN64
    for (const bool jumps : {false, true}) {
        Fake f;
        const auto middleName = static_cast<std::uint32_t>(f.Text("$localContrastScale")), edgeName = static_cast<std::uint32_t>(f.Text("$localContrastEdgeScale"));
        const auto name = static_cast<std::uint32_t>(f.Text("$blurredVignetteEnable"));
        Asm a{f.Next(), {}};
        a({0x56, 0x57, 0x8B, 0xF9, 0x89, 0x47, 0x24});  // push esi; push edi; mov edi, ecx; mov [edi+0x24], eax
        for (const auto& [text, field] : {std::pair{middleName, 0x28}, {edgeName, 0x2C}, {name, 0x38}})
            a({0x6A, 0x00, 0x68}).Word(text)({0x8B, 0xCE, 0xFF, 0xD2, 0x89, 0x47, static_cast<std::uint8_t>(field)});  // push 0; push text; mov ecx, esi; call edx; mov [edi+field], eax
        a({0x89, 0x47, 0x3C, 0x5F, 0x5E, 0xC2, 0x08, 0x00});                                                           // mov [edi+0x3c], eax; pop edi; pop esi; ret 8
        const Va init = f.Code(a.b), other = f.Code({0x33, 0xC0, 0xC3});
        Asm b{f.Next(), {}};
        const auto middle = static_cast<std::uint32_t>(middleName), atEdges = static_cast<std::uint32_t>(edgeName);
        b({0x56, 0x8B, 0xF1});  // push esi; mov esi, ecx
        if (!jumps) {
            // mov ecx, [esi+field]; fld [edi*4+value]; mov edx, [ecx]; mov eax, [edx+0xc]; push ecx; fstp [esp]; call eax
            b({0x8B, 0x4E, 0x28, 0xD9, 0x04, 0xBD}).Word(middle)({0x8B, 0x11, 0x8B, 0x42, 0x0C, 0x51, 0xD9, 0x1C, 0x24, 0xFF, 0xD0});
            b({0x8B, 0x4E, 0x2C, 0xD9, 0x04, 0xBD}).Word(atEdges)({0x8B, 0x11, 0x8B, 0x42, 0x0C, 0x51, 0xD9, 0x1C, 0x24, 0xFF, 0xD0});
        } else {
            // mov ecx, [esi+field]; mov eax, [ecx]; mov eax, [eax+0x10]; mov edx, edi; imul edx, edx, 0x2c; movss xmm0, [edx+value]; push ecx; movss [esp], xmm0; call eax
            b({0x8B, 0x4E, 0x28, 0x8B, 0x01, 0x8B, 0x40, 0x10, 0x8B, 0xD7, 0x6B, 0xD2, 0x2C, 0xF3, 0x0F, 0x10, 0x82}).Word(middle)({0x51, 0xF3, 0x0F, 0x11, 0x04, 0x24, 0xFF, 0xD0});
            b({0x8B, 0x4E, 0x2C, 0x8B, 0x01, 0x8B, 0x40, 0x10, 0x8B, 0xD7, 0x6B, 0xD2, 0x2C, 0xF3, 0x0F, 0x10, 0x82}).Word(atEdges)({0x51, 0xF3, 0x0F, 0x11, 0x04, 0x24, 0xFF, 0xD0});
        }
        // mov ecx, [esi+0x38]; mov edx, [ecx]; push eax; mov eax, [edx+slot]; call eax; pop esi; ret 4
        const std::uint8_t whole = jumps ? 0x14 : 0x10;
        b({0x8B, 0x4E, 0x38, 0x8B, 0x11, 0x50, 0x8B, 0x42, whole, 0xFF, 0xD0, 0x5E, 0xC2, 0x04, 0x00});
        const Va bind = f.Code(b.b);
        std::vector<Va> methods{init, other, bind};
        if (jumps) {
            const Va at = f.Next();
            Asm table{at, {}};
            for (std::size_t i = 0; i < methods.size(); ++i) {
                table({0xE9}).Word(static_cast<std::uint32_t>(methods[i] - (at + 5 * i + 5)));
                methods[i] = at + 5 * i;
            }
            f.Code(table.b);
        }
        constexpr char kClass[] = ".?AVCEnginePostMaterialProxy@@";
        f.Vtable(kClass, {methods[0], methods[1], methods[1]});
        CHECK(!FindEdgeBlur(f.Map(), why).bind && why.starts_with("0 places"));
        f.Vtable(kClass, methods, 4);
        const EdgeBlur found = FindEdgeBlur(f.Map(), why);
        CHECK(found.bind == bind && found.enable == 0x38 && found.set == (jumps ? 5 : 4));
        CHECK(found.edge == 0x2C && found.setFloat == (jumps ? 4 : 3) && found.middle == middle && found.atEdges == atEdges);
        f.Vtable(kClass, methods, 8);
        CHECK(!FindEdgeBlur(f.Map(), why).bind && why.starts_with("2 places"));
    }
#endif
}

// The slot of a panel's Paint is known by the crosshair's also where the crosshair itself cannot be moved.
void TestPanelKept() {
    std::printf("-- the crosshair's own Paint, where the quick info's is of no use\n");
    for (const bool own : {true, false}) {
        Fake f;
        const Va nothing = f.Code({0x33, 0xC0, 0xC3}), draw = f.Code({0xC3});
        // mov eax, MASK_SHOT; call draw; ret
        const Va paint = f.Code(Join({{0xB8, 0x03, 0x40, 0x00, 0x46, 0xE8}, As(static_cast<std::uint32_t>(draw - (f.Next() + 10))), {0xC3}}));
        const Va quick = own ? f.Code({0x33, 0xC9, 0xC3}) : nothing;
        const Va panel = f.Vtable(".?AVCHudCrosshair@@", {nothing, paint, nothing}, 0x38);
        f.Vtable(".?AVCHUDQuickInfo@@", {nothing, quick, nothing}, 0x38);
        f.ListFunctions();
        std::string why;
        const PaintedCrosshair info = FindQuickInfo(f.Map(), draw, why);
        CHECK(info.paints.empty() && !info.getScreenSize && !why.empty());
        CHECK(info.panel.method == paint && info.panel.vtable == panel);
#ifndef _WIN64  // which looks for no such crosshair
        why.clear();
        const PaintedCrosshair painted = FindPaintedCrosshair(f.Map(), why);
        CHECK(painted.paints.empty() && !painted.getScreenSize && !why.empty());
        CHECK(painted.panel.method == paint && painted.panel.vtable == panel);
#endif
    }
}

// The panel of Left 4 Dead 2's scope and of the suit's zoom, by the slot of a Paint that is known.
void TestZoomPicture() {
    std::printf("-- what a zoom lays over the screen\n");
    const auto build = [](const char* name, bool own, bool swapped) {
        auto f = std::make_unique<Fake>();
        const auto method = [&] { return f->Code({0x33, 0xC0, 0xC3}); };
        std::vector<Va> panel;
        for (int i = 0; i < 9; ++i) panel.push_back(method());
        std::vector<Va> known = panel, zoom = panel;
        known[5] = method(), known[2] = method();
        if (own) zoom[5] = method();
        const Va table = f->Vtable(".?AVCHudCrosshair@@", known, 0x38);
        f->Vtable(".?AVPanel@vgui@@", panel);
        // The HUD element's own table comes first or last, and is as long as you like.
        const std::vector<Va> element(9, method());
        if (swapped) f->Vtable(name, element, 0x14C);
        f->Vtable(name, zoom);
        if (!swapped) f->Vtable(name, element, 0x14C);
        std::string why;
        const Va found = FindZoomPicture(f->Map(), known[5], table, why);
        CHECK(!FindZoomPicture(f->Map(), known[5] + 1, table, why) && why == "no HUD panel's Paint is known");
        return std::pair(found, zoom[5]);
    };
    for (const char* name : {".?AVCHudScope@@", ".?AVCHudZoom@@"})
        for (const bool swapped : {false, true}) {
            const auto [found, paint] = build(name, true, swapped);
            CHECK(found == paint);
            CHECK(!build(name, false, swapped).first);
        }
    CHECK(!build(".?AVCHudHealth@@", true, false).first);
}

// The engine's client, whose state is where the globals are or behind one of them.
void TestConnection() {
    std::printf("-- where the engine has its connection to a server\n");
    std::string why;
    for (const bool behind : {false, true}) {
        Fake f;
        const Va data = f.Data(Bytes(0x100)), holder = f.Data(Bytes(kWord));
        const auto load = [&](Va from) {  // mov eax, [from]
            Asm a{f.Next(), {}};
            if (kWord == 8) return a({0x48, 0x8B, 0x05}).Word(static_cast<std::uint32_t>(from - (a.at + 7)));
            return a({0xA1}).Word(static_cast<std::uint32_t>(from));
        };
        const Va state = f.Code(load(holder)({0x83, 0xC0, 0x08, 0xC3}).b);  // add eax, 8; ret
        const auto field = [&](std::uint8_t at) {
            if (!behind) return f.Code(load(data + at)({0xC3}).b);
            Asm a{f.Next(), {}};
            return f.Code(a.Far(0xE8, state)({0x8B, 0x40, at, 0xC3}).b);  // call state; mov eax, [eax+at]; ret
        };
        const auto signedOn = [&](std::uint8_t how) {
            Asm a{f.Next(), {}};
            if (behind) a.Far(0xE8, state)({0x83, 0x78, 0x68, how});  // cmp dword [eax+0x68], how
            else if (kWord == 8) a({0x83, 0x3D}).Word(static_cast<std::uint32_t>(data + 0x68 - (a.at + 7)))({how});
            else a({0x83, 0x3D}).Word(static_cast<std::uint32_t>(data + 0x68))({how});
            return f.Code(a({0x0F, 0x94, 0xC0, 0xC3}).b);  // sete al; ret
        };
        const Va inGame = signedOn(6), after = field(0x70), channel = field(0x10);
        const auto asks = [&](std::uint8_t kind, std::uint32_t address) {
            const Va kinds = f.Code({0x33, 0xC0, 0x83, 0x39, kind, 0x0F, 0x94, 0xC0, 0xC3});  // xor eax, eax; cmp dword [ecx], kind; sete al; ret
            Asm a{f.Next(), {}};
            if (kWord == 8) a({0x48});
            return f.Code(a({0x81, 0xC1}).Word(address).Far(0xE9, kinds).b);  // add ecx, address; jmp kinds
        };
        const Va other = asks(3, 0x98), loops = asks(1, 0x98);
        const Va table = f.Vtable(".?AVCNetChan@@", {after, other, loops});
        const Image image = f.Map();
        ConnectionFields c = FindConnection(image, {after, inGame, channel}, inGame, why);
        CHECK(c.channelVtable == table && c.address == 0x98);
        if (behind) CHECK(c.holder == holder && c.signon == 0x70 && c.channel == 0x18);
        else CHECK(!c.holder && c.signon == data + 0x68 && c.channel == data + 0x10);
        CHECK(!FindConnection(image, {after, inGame}, inGame, why).channelVtable && why.starts_with("0 methods"));
        CHECK(!FindConnection(f.Map(), {channel, field(0x18)}, inGame, why).channelVtable && why.starts_with("2 methods"));
        CHECK(!FindConnection(image, {channel}, channel, why).channelVtable && why.find("signed on") != std::string::npos);
        // A second kind of channel.
        f.Vtable(".?AVCNetChan@@", {loops});
        CHECK(!FindConnection(f.Map(), {channel}, inGame, why).channelVtable && why.find("2 kinds") != std::string::npos);
    }
}

// A lens like a headset's: further out than in, and further down than up.
vr::View Lenses() {
    vr::View v;
    const auto rad = [](double tangent) { return static_cast<float>(std::atan(tangent)); };
    v.eyes[0].fov = {rad(-1.4), rad(0.9), rad(1.0), rad(-1.2)};
    v.eyes[1].fov = {rad(-0.9), rad(1.4), rad(1.0), rad(-1.2)};
    return v;
}

void TestEyeParts() {
    std::printf("-- each eye's part of the view the engine culls by\n");
    const vr::View v = Lenses();
    const Symmetric all = Around(v);
    CHECK(Near(all.across, 1.4, 1e-5) && Near(all.up, 1.2, 1e-5));
    CHECK(Near(std::tan(all.Fov() * 3.14159265358979323846 / 360), 1.4, 1e-4) && Near(all.Aspect(), 1.4 / 1.2, 1e-5));
    const Part left = PartOf(v.eyes[0].fov, all), right = PartOf(v.eyes[1].fov, all);
    // The shares give the lens's own edges back.
    CHECK(Near((left.left * 2 - 1) * all.across, -1.4, 1e-5) && Near((left.right * 2 - 1) * all.across, 0.9, 1e-5));
    CHECK(Near((left.top * 2 - 1) * all.up, 1.0, 1e-5) && Near((left.bottom * 2 - 1) * all.up, -1.2, 1e-5));
    CHECK(Near(left.left, 0) && Near(right.right, 1) && Near(right.left, 1 - left.right, 1e-5));
    // Upside down, what the lens has more of below is above; twice is as it was.
    const Part down = UpsideDown(left), again = UpsideDown(down);
    CHECK(Near(down.top, 1, 1e-5) && Near(down.bottom, 1 - left.top) && down.left == left.left && down.right == left.right);
    CHECK(Near(again.top, left.top) && Near(again.bottom, left.bottom));
}

void TestPutPart() {
    std::printf("-- an eye's part in CViewSetup\n");
    EyeFields f;
    f.top = 0x20, f.bottom = 0x24, f.left = 0x28, f.right = 0x2C, f.flag = 0x30, f.flagMask = 2, f.aspect = 0x10;
    CHECK(SpanOf(f) == 0x31);
    std::uint8_t setup[0x40];
    std::memset(setup, 0x55, sizeof setup);
    setup[0x30] = 0x05;
    CHECK(!IsCut(setup, f));
    PutPart(setup, f, {0.9f, 0.1f, 0.2f, 0.8f}, 1.25f);
    const auto at = [&](std::uint32_t offset) {
        float v;
        std::memcpy(&v, setup + offset, 4);
        return v;
    };
    CHECK(at(0x20) == 0.9f && at(0x24) == 0.1f && at(0x28) == 0.2f && at(0x2C) == 0.8f && at(0x10) == 1.25f);
    CHECK(IsCut(setup, f) && setup[0x30] == 0x07 && setup[0x31] == 0x55 && setup[0x1F] == 0x55);
    PutWhole(setup, f);
    CHECK(!IsCut(setup, f) && setup[0x30] == 0x05);
    const auto shaped = [&](float aspect) {
        Put(setup, f.aspect, aspect);
        return IsShape(setup, f, 1920, 1080);
    };
    CHECK(shaped(0) && shaped(16.0f / 9) && shaped(4.0f / 3) && !shaped(90) && !shaped(0.01f) && !shaped(-1.78f) && !shaped(std::nanf("")));
}

void TestPushedPart() {
    std::printf("-- the views RenderView makes out of a lens's\n");
    const Part lens{0.9f, 0.0f, 0.0f, 0.8f};
    const Stood eye{{100, 200, 64}, {20, 90, 3}};
    const auto same = [](const std::optional<Part>& a, const Part& b) {
        return a && a->top == b.top && a->bottom == b.bottom && a->left == b.left && a->right == b.right;
    };
    // The world, its sky or the held weapon, wherever they are drawn from.
    CHECK(same(PartOfPushed(eye, 100, eye, 100, lens), lens));
    CHECK(same(PartOfPushed({{6.25, 12.5, 4}, eye.angles}, 100, eye, 100, lens), lens));
    // The reflection in water below the eye is upside down, whichever way round its angles are counted.
    CHECK(same(PartOfPushed({{100, 200, -64}, {-20, 90, -3}}, 100, eye, 100, lens), UpsideDown(lens)));
    CHECK(same(PartOfPushed({{100, 200, -64}, {340, -270, 357}}, 100, eye, 100, lens), UpsideDown(lens)));
    // Through a portal in the floor right under one in the ceiling, the world is seen from as straight above and the right way up.
    CHECK(same(PartOfPushed({{100, 200, 320}, eye.angles}, 100, eye, 100, lens), lens));
    CHECK(same(PartOfPushed({{100, 200, 320}, {-20, 60, -3}}, 100, eye, 100, lens), lens));
    // The angles of a level eye are those of its reflection.
    const Stood level{{100, 200, 64}, {0, 90, 0}};
    CHECK(same(PartOfPushed({{100, 200, 320}, level.angles}, 100, level, 100, lens), lens));
    CHECK(same(PartOfPushed({{100, 200, -64}, level.angles}, 100, level, 100, lens), UpsideDown(lens)));
    // A monitor's picture is seen through no lens, even from a camera above the eye.
    CHECK(!PartOfPushed({{5, 5, 5}, eye.angles}, 40, eye, 100, lens));
    CHECK(!PartOfPushed({{100, 200, 300}, {-20, 90, -3}}, 40, eye, 100, lens));
}

void TestWeaponSeparation() {
    std::printf("-- the held weapon's place in the right eye\n");
    CHECK(Near(WeaponSeparation(2.5, 90, 90), 2.5));
    // A point as far off shifts by as many pixels in the weapon's pass as in the world's.
    constexpr double kHalf = 3.14159265358979323846 / 360;
    const double world = 2.5 / std::tan(100 * kHalf), weapon = WeaponSeparation(2.5, 100, 54) / std::tan(54 * kHalf);
    CHECK(Near(world, weapon) && WeaponSeparation(2.5, 100, 54) < 2.5);
}

void TestCutForWindow() {
    std::printf("-- the window's share of an eye's picture\n");
    const auto is = [](const Cut& c, long l, long t, long r, long b) { return c.left == l && c.top == t && c.right == r && c.bottom == b; };
    // A 1600 x 900 picture that shows a square: its middle 9/16 of the height is as wide as the window.
    CHECK(is(CutForWindow(1600, 900, 1.0), 0, 197, 1600, 703));
    CHECK(is(CutForWindow(1600, 900, 1600.0 / 900), 0, 0, 1600, 900));
    CHECK(is(CutForWindow(1600, 900, 3200.0 / 900), 400, 0, 1200, 900));
}

void TestRightOf() {
    std::printf("-- the right of a view\n");
    // Source's +Y is to the left.
    const Vec3 r = RightOf({0, 0, 0}), turned = RightOf({30, 90, 0});
    CHECK(Near(r.x, 0) && Near(r.y, -1) && Near(r.z, 0));
    CHECK(Near(turned.x, 1) && Near(turned.y, 0) && Near(turned.z, 0));
    // Rolled clockwise, the right is lower.
    CHECK(Near(RightOf({0, 0, 90}).z, -1));
}

}  // namespace

void EyesTests() {
    TestEyeFields();
    TestRenderContext();
    TestCallQueue();
    TestVguiPaint();
    TestWorldLists();
    TestMotionBlur();
    TestDrawnThisFrame();
    TestEdgeBlur();
    TestPanelKept();
    TestZoomPicture();
    TestConnection();
    TestEyeParts();
    TestPutPart();
    TestPushedPart();
    TestWeaponSeparation();
    TestCutForWindow();
    TestRightOf();
}
