// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// Finding what RoadCraft's engine draws its views with, on a small x64 image built here.

#include "gs/eyes_discovery.h"

#include "test_support.h"

#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <map>
#include <string>
#include <utility>
#include <vector>

using namespace uht::saber;
using saber_test::Check;

namespace {

constexpr unsigned kSize = 0x9000, kRead = 0x5000, kData = 0x6000, kFunctions = 0x8000, kUnwind = 0x5f00;
constexpr std::uint64_t kBase = 0x140000000;

struct Faults {
    bool twoDrawers = false;     // two functions draw views
    bool otherCount = false;     // the drawn frame is not the list that was made
    bool noPlayersView = false;  // no view has the player's flags
    bool noRow = false;          // nothing picks a set of pictures by its size
    bool noStep = false;         // no float is what everything moves on by
    bool noGate = false;         // the simulation is never asked about
    bool noSmoothing = false;    // it is never asked whether edges are smoothed the engine's own way
    bool noRemoving = false;     // no set of pictures is ever taken away
    bool noFlush = false;        // the pictures for an upscaler are transitioned, and no more
    bool twoEnds = false;        // two switches lead past the small pictures
    bool noEnlarging = false;    // every picture of a set is of its size
    bool noCells = false;        // nothing is sized for a view of another size
    bool noNext = false;         // the next frame is not begun within a view
    bool anyNext = false;        // or in any view
    bool noAwait = false;        // or without waiting for it
    bool noTelling = false;      // the copy for the next frame is never let go
    bool noTiles = false;        // nothing sizes the tiles that lights are sorted by
    bool noMeasure = false;      // the shadows' measure is read and never taken
    bool noSlots = false;        // the views are given slots that are not counted
    bool noName = false;         // or no name to know them by
    bool nameElsewhere = false;  // or it is written somewhere else than where the view is made
    bool noClouds = false;       // nothing is kept of the last view's clouds
    bool noKept = false;         // nor of anything else of a view
    bool otherClouds = false;    // they are kept in some other way
    bool noMark = false;         // it is not noted that a picture is taken
    bool noMoving = false;       // a view is not moved for smoothing
    bool oneWay = false;         // or by one number for both ways
    bool oneName = false;        // only one picture of a set is made by its name
    bool noLights = false;       // nothing is filed of the lights that a view shows
    bool otherLights = false;    // or in a table of another kind
    bool noCaster = false;       // no function has the views of all three kinds of light made
    bool anyView = false;        // how the sun stands is worked out for every view
    bool noHud = false;          // the HUD is never left until after the views
    bool noReset = false;        // the back buffers are only ever named with a new swap chain
    unsigned shift = 0;          // members that much further on
};

struct Fixture {
    std::vector<std::uint8_t> bytes = std::vector<std::uint8_t>(kSize);
    std::map<std::string, unsigned> labels;
    std::vector<std::pair<unsigned, std::pair<unsigned, std::string>>> fixups;  // where, and from where to what
    std::vector<std::pair<unsigned, unsigned>> functions;
    unsigned at = 0x1000, data = kData, strings = kRead;

    template <class T>
    void Put(unsigned where, T v) { std::memcpy(bytes.data() + where, &v, sizeof v); }
    void Emit(std::initializer_list<int> code) {
        for (const int b : code) bytes[at++] = static_cast<std::uint8_t>(b);
    }
    void Dword(unsigned v) { Put(at, v), at += 4; }
    void To(const std::string& label, unsigned after = 0) { fixups.push_back({at, {at + 4 + after, label}}), at += 4; }
    void Call(const std::string& label) { Emit({0xe8}), To(label); }
    void Label(const std::string& name) { labels[name] = at; }
    void Begin(const std::string& name) { at = (at + 15) & ~15u, Label(name); }
    void End(const std::string& name) { Emit({0xc3}), functions.emplace_back(labels.at(name), at); }
    void Global(const std::string& name) { labels[name] = data, data += 8; }
    void String(const std::string& name, const char* text) {
        labels[name] = strings;
        std::memcpy(bytes.data() + strings, text, std::strlen(text) + 1), strings += static_cast<unsigned>(std::strlen(text)) + 9;
    }
    void Nothing(const std::string& name) { Begin(name), Emit({0x33, 0xc0}), End(name); }

    void Leaves(const Faults& f) {
        // Picks a row: no unwind entry.
        Begin("pick");
        Emit({0x44, 0x8b, 0x91}), Dword(f.noRow ? 0x40 : 0x2a98 + f.shift);  // mov r10d, [rcx + count]
        Emit({0x48, 0x8b, 0x81}), Dword(0x2a90 + f.shift);                   // mov rax, [rcx + rows]
        Emit({0x39, 0x10, 0x48, 0x05}), Dword(0x9a4 + f.shift);              // cmp [rax], edx; add rax, size
        if (!f.noRow) Emit({0xc7, 0x81}), Dword(0x2aa0 + f.shift), Dword(~0u);  // mov dword [rcx + row], -1
        Emit({0xc3});
        Begin("gate");
        Emit({0x8b, 0x05}), To("simulation");
        Emit({0x0f, 0xba, 0xe0, f.noGate ? 12 : 13, 0x72, 0x03, 0x32, 0xc0, 0xc3, 0xb0, 0x01, 0xc3});  // bt eax, 13; jb; xor al, al; ret; mov al, 1; ret
        Begin("own way");
        Emit({0x48, 0x83, 0xec, 0x28, 0x80, 0x3d}), To("no upscaler", 1), Emit({0x00, 0x74, 0x07, 0x32, 0xc0, 0x48, 0x83, 0xc4, 0x28, 0xc3});  // cmp byte [X], 0; je
        Emit({0x48, 0x8b, 0x0d}), To("settings"), Call("smoothing");                                                                           // mov rcx, [settings]
        Emit({0x85, 0xc0, 0x0f, f.noSmoothing ? 0x95 : 0x94, 0xc0, 0x48, 0x83, 0xc4, 0x28, 0xc3});                                              // test eax, eax; sete al
        Begin("state");
        Emit({0x48, 0x83, 0xb9}), Dword(0x1e0 + f.shift), Emit({0x00, 0x75, 0x03, 0x32, 0xc0, 0xc3, 0xc3});  // cmp qword [rcx + X], 0; jne; xor al, al; ret; ret
        Begin("measure");
        Emit({0x48, 0x8b, 0x05}), To("shadows"), Emit({0x4c, 0x63, 0x90}), Dword(0x201b0);        // mov rax, [shadows]; movsxd r10, [rax + X]
        Emit({0x74, 0x0c, 0x48, 0x81, 0xc1}), Dword((f.noMeasure ? 0x30210 : 0x20210) + f.shift);  // je; add rcx, block
        Emit({0xe9}), To("take measure"), Emit({0xc3});
        Begin("read");
        Emit({0x80, 0x3d}), To("switch", 1), Emit({0x00, 0x74, 0x20, 0x0f, 0xb6, 0x02});             // cmp byte [X], 0; je; movzx eax, byte [rdx]
        Emit({0x48, 0x81, 0xc1}), Dword(0x20210 + f.shift), Emit({0x80, 0xb9}), Dword(0x2a0), Emit({0x00, 0x7e, 0x0d});  // add rcx, block; cmp byte [rcx + count], 0; jle
        Emit({0x80, 0x3d}), To("other float", 1), Emit({0x00, 0x0f, 0x84}), To("read measure"), Emit({0xc3});  // cmp byte [X], 0; je
        Begin("enlarges");
        Emit({0x48, 0x8b, 0x91}), Dword(0x2a90 + f.shift), Emit({0x80, 0xba}), Dword(0x118 + f.shift), Emit({0x00, 0x74, 0x08});  // mov rdx, [rcx + rows]; cmp byte [rdx + X], 0; je
        Emit({0x48, 0x8d, 0x82}), Dword((f.noEnlarging ? 0x120 : 0x11c) + f.shift), Emit({0xc3});                                // lea rax, [rdx + X + 4]; ret
        if (!f.noClouds) {
            Begin("asks for clouds");
            Emit({0x48, 0x8b, 0x91}), Dword(0x2a90 + f.shift);                                     // mov rdx, [rcx + rows]
            Emit({0x48, 0x63, 0x42, 0x0c, 0x48, 0x83, 0xc0, 0x02, 0x48, 0x8d, 0x04, 0xc2, 0xc3});  // movsxd rax, dword [rdx + 12]; add rax, 2; lea rax, [rdx + rax * 8]
        }
        Begin("size cells");
        Emit({0x44, 0x8b, 0xca, 0xc6, 0x81}), Dword(0x200 + f.shift), Emit({f.noCells ? 2 : 1});  // mov r9d, edx; mov byte [rcx + X], 1
        Emit({0x48, 0x8d, 0x91}), Dword(0x1c8 + f.shift), Emit({0xc3});                           // lea rdx, [rcx + size]
        Begin("size of pictures");
        Emit({0x48, 0x63, 0x81}), Dword(0x2aa0 + f.shift), Emit({0x48, 0x69, 0xc0}), Dword(0x9a4 + f.shift);  // movsxd rax, dword [rcx + row]; imul rax, rax, rowSize
        Emit({0x48, 0x03, 0x81}), Dword(0x2a90 + f.shift), Emit({0xc3});                                       // add rax, [rcx + rows]
        Begin("own cells");
        Emit({0xc6, 0x81}), Dword(0x200 + f.shift), Emit({0x00, 0xc3});  // mov byte [rcx + X], 0
        for (int k = 0; k < 24; ++k) Emit({0xcc});
        Begin("back buffer");
        Emit({0x48, 0x8b, 0x0d}), To("device");
        Emit({0x48, 0x63, 0x81}), Dword(0xa3978 + f.shift), Emit({0x48, 0x8b, 0x84, 0xc1}), Dword(0xa3960 + f.shift), Emit({0xc3});
    }

    void AddRow(const Faults& f) {
        Begin("add row");
        Emit({0x48, 0x8d, 0x99}), Dword(0x2a90 + f.shift);   // lea rbx, [rcx + rows]
        Emit({0x83, 0xb9}), Dword(0x2a98 + f.shift), Emit({0x00});  // cmp dword [rcx + count], 0
        Emit({0x44, 0x39, 0x40, 0x04});                      // cmp [rax + 4], r8d
        Emit({0x48, 0x05}), Dword(0x9a4 + f.shift);          // add rax, size
        Emit({0xff, 0x43, 0x08});                            // inc dword [rbx + 8]
        for (int k = 0; k < 0x80; ++k) Emit({0x90});
        End("add row");
        Begin("remove row");
        Emit({0x48, 0x8b, 0x81}), Dword(0x2a90 + f.shift);          // mov rax, [rcx + rows]
        Emit({0x48, 0x05}), Dword(0x9a4 + f.shift);                 // add rax, size
        for (int k = 0; k < 0x80; ++k) Emit({0x90});
        if (!f.noRemoving) Emit({0xff, 0x8f});                      // dec dword [rdi + count]
        else Emit({0x8b, 0x8f});
        Dword(0x2a98 + f.shift);
        End("remove row");
    }

    void Commands(const Faults& f) {
        Nothing("commands");
        Begin("transition");
        Emit({0x48, 0x8b, 0xd9});                                      // mov rbx, rcx
        Emit({0x48, 0x8d, 0x8b}), Dword(0xd8), Call("state");  // lea rcx, [rbx + state]
        End("transition");
        Begin("hand over");
        for (const int state : {0xe0, 0xc0, 0xe0, 0xc0, 0xc0}) Emit({0x41, 0xb8}), Dword(state), Call("transition");  // mov r8d, state
        if (!f.noFlush) {
            Emit({0x48, 0x63, 0x4b, 0x40});                                     // movsxd rcx, dword [rbx + depth]
            Emit({0x4c, 0x8d, 0x83}), Dword(0x24e48 + f.shift);                 // lea r8, [rbx + barriers]
            Emit({0x48, 0x8b, 0x43, 0x38, 0x48, 0x63, 0x54, 0x88, 0xfc});       // mov rax, [rbx + queues]; movsxd rdx, [rax + rcx * 4 - 4]
            Emit({0x49, 0x8b, 0x88}), Dword(0x90), Call("commands");            // mov rcx, [r8 + 0x90]
            Emit({0x83, 0x78, 0x08, 0x02});                                     // cmp dword [rax + 8], 2
        }
        End("hand over");
    }

    void DrawView(const Faults& f, const std::string& name) {
        Begin(name);
        Emit({0x48, 0x8d, 0x05}), To("format");  // lea rax, [format]
        const auto step = [&](int modrm) { Emit({0xf3, 0x0f, 0x10, modrm}), To("step"); };  // movss xmm, [step]
        for (int k = 0; k < (f.noStep ? 2 : 9); ++k) step(0x05);
        Emit({0xf3, 0x0f, 0x10, 0x0d}), To("other float");
        Emit({0x48, 0x8b, 0x0d}), To("light"), step(0x1d), Call("light step");  // mov rcx, [light]; movss xmm3, [step]
        Call("gate"), Call("own way");
        for (int k = 0; k < 5; ++k) Call("next frame");
        Call("copies aside"), Emit({0x84, 0xc0, 0x74, 0x1d, 0x48, 0x8b, 0x0d}), To("context"), Emit({0x48, 0x8d, 0x15}), To(f.noTelling ? "format" : "done");  // test al, al; je; mov rcx, [context]; lea rdx, [done]
        Emit({0x41, 0xb8}), Dword(3), Emit({0x48, 0x8b, 0x01, 0xff, 0x90}), Dword(0x1b0 + f.shift);                      // mov r8d, 3; mov rax, [rcx]; call [rax + tell]
        Emit({0x48, 0x8b, 0x0d}), To("shadows"), Call("measure"), Emit({0x48, 0x8b, 0x0d}), To("shadows"), Call("read");
        Emit({0x48, 0x8b, 0x3d}), To("context"), Emit({0x48, 0x63, 0x4f, 0x40});  // mov rdi, [context]; movsxd rcx, dword [rdi + depth]
        Emit({0x48, 0xc1, 0xe9, 0x0e, 0xf6, 0xc1, 0x01});                          // shr rcx, 14; test cl, 1
        Emit({0xc0, 0xe9, 0x04, 0xf6, 0xc1, 0x01, 0x74, 0x0c, 0x48, 0x8b, 0x0d}), To("settings"), Call("hud is early");  // shr cl, 4; test cl, 1; je; mov rcx, [settings]
        Emit({0x0f, 0xb6, 0x08, 0x80, 0xe1, f.noLights ? 0x40 : 0x42, 0x80, 0xf9, 0x02, 0x75, 0x0c});  // movzx ecx, byte [rax]; and cl, 0x42; cmp cl, 2; jne
        Emit({0x48, 0x8b, 0x0d}), To("device"), Call("file results");                                  // mov rcx, [device]
        Call("name"), Emit({0x41, 0xb0, 0x01}), Call("to screen");                                     // mov r8b, 1
        End(name);
    }

    void DrawScene(const Faults& f) {
        Begin("draw scene");
        Emit({0x48, 0x8b, 0x0d}), To("pictures"), Call("pick");
        Emit({0x48, 0x8d, 0x0d}), To("cells"), Call("size cells");                          // lea rcx, [cells]
        if (!f.noTiles) Emit({0x48, 0x8b, 0xcb}), Call("size tiles");                       // mov rcx, rbx
        const auto take = [&](int which) { Emit({0x48, 0x8b, 0x0d}), To("pictures"), Emit({0x45, 0x33, 0xc0, 0x41, 0x8d, 0x50, which}), Call("take picture"); };  // xor r8d, r8d; lea edx, [r8 + X]
        take(0x36), Emit({0x48, 0x89, 0x83}), Dword(0x128 + f.shift);                       // mov [rbx + finishes], rax
        Emit({0x48, 0x8b, 0x93}), Dword(0x128 + f.shift);                                   // mov rdx, [rbx + finishes]
        Emit({0x48, 0x85, 0xd2, 0x74, 0x0c, 0x48, 0x8b, 0x0d}), To("pictures"), Call("give picture");  // test rdx, rdx; je
        Emit({0x48, 0x8d, 0x0d}), To("cells"), Call("own cells");
        if (!f.noTiles) Emit({0x48, 0x8b, 0xcb}), Call("size tiles");
        take(0x37), Emit({0x4c, 0x8b, 0xe8});                                               // mov r13, rax
        Emit({0x33, 0xf6, 0x48, 0x8b, 0x0d}), To("frame");                                  // xor esi, esi; mov rcx, [frame]
        Emit({0x39, 0xb1}), Dword(0x2ad78 + f.shift + (f.otherCount ? 8 : 0));              // cmp [rcx + count], esi
        Emit({0x48, 0x8b, 0x84, 0x0e}), Dword(0x178);                                       // mov rax, [rsi + rcx + views]
        Emit({0x48, 0xa9}), Dword(0x50000044);                                              // test rax, flags
        Emit({0x0f, 0x10, 0x06, 0x0f, 0x11, 0x83}), Dword(0x178 + f.shift);                 // movups xmm0, [rsi]; movups [rbx + last], xmm0
        Emit({0x0f, 0x10, 0x4e, 0x10, 0x0f, 0x11, 0x8b}), Dword(0x188 + f.shift);           // movups xmm1, [rsi + 16]; movups [rbx + last + 16], xmm1
        Call("draw view");
        if (!f.noHud) Call("hud");
        Emit({0x0f, 0x10, 0x83}), Dword(0x1d0 + f.shift), Emit({0x0f, 0x11, 0x06});         // movups xmm0, [rbx + next]; movups [rsi], xmm0
        Emit({0x49, 0x83, 0xc6, f.noKept ? 0x60 : 0x58});                                   // add r14, next - last
        Emit({0x48, 0x81, 0xc6}), Dword(0xab0 + f.shift);                                   // add rsi, size
        End("draw scene");
    }

    void NextFrame(const Faults& f) {
        Begin("next frame");
        Emit({0x0f, 0xb6, 0x01, 0xc0, 0xe8, f.anyNext ? 0x05 : 0x04, 0xa8, 0x01, 0x74, 0x10});  // movzx eax, byte [rcx]; shr al, 4; test al, 1; je
        Emit({0x80, 0x3d}), To("loading", 1), Emit({0x00, 0x74, 0x09, 0x80, 0x3d}), To("paused", 1), Emit({0x00, 0x75, 0x10});  // cmp byte [loading], 0; je; cmp byte [paused], 0; jne
        Emit({0x80, 0xbf}), Dword(0x664 + f.shift), Emit({0x00, 0x75, 0x07});            // cmp byte [rdi + begun], 0; jne
        if (!f.noAwait) Emit({0x48, 0x8d, 0x15}), To("ready"), Emit({0x48, 0x8d, 0x0d}), To("waiter"), Call("await");  // lea rdx, [ready]; lea rcx, [waiter]
        Emit({0xc6, 0x87}), Dword((f.noNext ? 0x660 : 0x664) + f.shift), Emit({0x01});  // mov byte [rdi + begun], 1
        End("next frame");
    }

    void SizeTiles() {
        Begin("size tiles");
        Call("size of pictures"), Emit({0x48, 0x8b, 0x10}), Call("size of pictures"), Emit({0x48, 0x8b, 0x10});  // mov rdx, [rax]
        End("size tiles");
    }

    void TakePicture(const Faults& f) {
        Begin("take picture");
        Emit({0x48, 0x69, 0xc1}), Dword(0x9a4 + f.shift), Emit({0x48, 0x03, 0x86}), Dword(0x2a90 + f.shift);  // imul rax, rcx, row; add rax, [rsi + rows]
        Emit({0x49, 0x69, 0xf9}), Dword(0x4f8 + f.shift), Emit({0x48, 0x03, 0xbe}), Dword(0x2aa8 + f.shift);  // imul rdi, r9, entry; add rdi, [rsi + table]
        Emit({0x4c, 0x8b, 0x94, 0xcf}), Dword(0x2e0 + f.shift);                                               // mov r10, [rdi + rcx * 8 + held]
        Emit({0xc6, 0x07, f.noMark ? 0 : 1});                                                                 // mov byte [rdi], 1
        End("take picture");
    }

    // Which numbers a view is moved by, as parts of a pixel of the size it is drawn at.
    void Moves(const Faults& f) {
        const int drawn = static_cast<int>(0x44 + f.shift % 0x20), shown = drawn + 8;
        Emit({0x4c, 0x8b, 0x35}), To("device");                                                           // mov r14, [device]
        Emit({0x45, 0x8b, 0x46, shown, 0x48, 0x8d, 0x0d}), To("light"), Emit({0x41, 0x8b, 0x56, drawn});  // mov r8d, [r14 + shown]; lea rcx, [light]; mov edx, [r14 + drawn]
        Call("name");
        Emit({0xba}), Dword(1), Emit({0x8b, 0xcf}), Call("sequence");                                     // mov edx, 1; mov ecx, edi
        if (!f.oneWay) Emit({0x33, 0xd2});                                                                // xor edx, edx
        Emit({0x8b, 0xcf, 0x0f, 0x28, 0xf0}), Call("sequence");                                           // mov ecx, edi; movaps xmm6, xmm0
        Emit({0xf3, 0x41, 0x0f, 0x2a, 0x46, drawn, 0xf3, 0x41, 0x0f, 0x2a, 0x46, drawn + 4});             // cvtsi2ss xmm0, dword [r14 + drawn]; and the next
        if (f.noMoving) Emit({0x90});
        Emit({0x49, 0x89, 0xbd}), Dword(0x6c0 + f.shift);                                                 // mov [r13 + moved], rdi
    }

    void Names(const Faults& f) {
        const auto make = [&] { Emit({0x48, 0x8b, 0x0d}), To("all pictures"), Emit({0x41, 0xb1, 0x01}), Call("create named"); };  // mov rcx, [all]; mov r9b, 1
        Begin("names");
        Emit({0x48, 0x8d, 0x15}), To("name of a size"), Call("name");  // lea rdx, [format]
        make(), Label("named");
        if (!f.oneName) make(), Label("named again");
        End("names");
    }

    void LightResults(const Faults& f) {
        const unsigned marked = 0x2010 + f.shift;
        Begin("add result");
        Emit({0x42, 0x89, 0x84, 0x93}), Dword(marked * 8 * 0x28);  // mov [rbx + r10 * 4 + marks], eax
        End("add result");
        Begin("empty");
        Emit({0xff, 0x25}), To("results");  // jmp [memset], which has no unwind entry
        Begin("file results");
        Emit({0x48, 0x8b, 0x0d}), To("results");                                          // mov rcx, [results]
        Emit({0x41, 0xb8}), Dword(marked), Emit({0x48, 0x81, 0xc1}), Dword(marked * 8 * (f.otherLights ? 0x48 : 0x28));  // mov r8d, bytes; add rcx, marks
        Call("empty"), Call("add result");
        End("file results");
    }

    void Clouds(const Faults& f) {
        Begin("begin clouds");
        Emit({0x48, 0x8b, 0x0d}), To("pictures"), Call("asks for clouds");
        Emit({0x8b, 0x4b, 0x60, 0x48, 0x8b, 0x00, 0x48, 0x89, 0x44, 0xcb, 0x40});  // mov ecx, [rbx + 0x60]; mov rax, [rax]; mov [rbx + rcx * 8 + 0x40], rax
        for (const int pictures : {0x20, f.otherClouds ? 0x38 : 0x30}) {
            Emit({0x48, 0x8b, 0x54, 0xc3, pictures, 0x48, 0x8b, 0x0d}), To("pictures");  // mov rdx, [rbx + rax * 8 + X]; mov rcx, [pictures]
            Call("give picture");
        }
        End("begin clouds");
        Begin("a view's clouds");
        Emit({0x48, 0x8b, 0xd3, 0x48, 0x8d, 0x0d}), To("clouds"), Call("begin clouds");  // mov rdx, rbx; lea rcx, [clouds]
        End("a view's clouds");
    }

    void Sun(const Faults& f) {
        Begin("how the sun stands");
        Emit({0x4d, 0x8b, 0xf0});                                               // mov r14, r8
        Emit({0x49, 0x8d, 0x9e}), Dword(0x80 + f.shift);                        // lea rbx, [r14 + place]
        Emit({0x4d, 0x8d, 0xae}), Dword(0x8c + f.shift);                        // lea r13, [r14 + direction]
        End("how the sun stands");
        Begin("ready lights");
        Call("name");
        if (!f.anyView) Emit({0x83, 0xbc, 0x24}), Dword(0x88), Emit({0x00, 0x75, 0x05});  // cmp dword [rsp + view], 0; jne
        Call("how the sun stands");
        End("ready lights");
        for (const char* name : {"sun's views", "lamp's views", "bulb's views"}) Begin(name), Call("make view"), End(name);
        Begin("cast");
        Emit({0x49, 0x8d, 0xbe}), Dword(0x90 + f.shift);  // lea rdi, [r14 + count]
        Call("ready lights");
        Emit({0x83, 0x3f, 0x00, 0x7e, 0x02, 0x33, 0xc0});  // cmp dword [rdi], 0; jle; xor eax, eax
        Emit({0x48, 0x83, 0xc7, 0x10, 0x8b, 0x87}), Dword(0xa4 + f.shift);  // add rdi, 16; mov eax, [rdi + kind]
        Call("sun's views"), Call("lamp's views");
        if (!f.noCaster) Call("bulb's views");
        Emit({0x48, 0x81, 0xc7}), Dword(0xfb0 + f.shift), Emit({0x48, 0x81, 0xc7}), Dword(0x3ed0 + f.shift);  // add rdi, a light; add rdi, a view
        End("cast");
    }

    void MakeView(const Faults& f) {
        Begin("make view");
        Emit({0x48, 0x8d, 0x05}), To("full");
        Emit({0x83, 0xb9}), Dword(0x2ac08 + f.shift), Emit({0x40});  // cmp dword [rcx + count], 64
        Emit({0x83, 0xff, 0xff, 0x75, 0x0f});                                 // cmp edi, -1; jne
        Emit({0x8b, 0xb9}), Dword(0x2af18 + f.shift), Emit({0x8d, 0x47, 0x01});  // mov edi, [rcx + slots]; lea eax, [rdi + 1]
        Emit({0x89, 0x81}), Dword(0x2af18 + f.shift + (f.noSlots ? 4 : 0));     // mov [rcx + slots], eax
        Emit({0x48, 0xc1, 0xe1, 0x20, 0x48, 0x0b, 0xc8});                    // shl rcx, 32; or rcx, rax
        if (f.nameElsewhere) Emit({0x48, 0x89, 0x4e, 0xf0});                 // mov [rsi - 0x10], rcx
        else if (!f.noName) Emit({0x48, 0x89, 0x4d, 0xf0});                       // mov [rbp - 0x10], rcx
        Emit({0x48, 0x8d, 0x55, 0xe0, 0x41, 0xb8}), Dword(0xab0 + f.shift);  // lea rdx, [rbp - 0x20]; mov r8d, size
        End("make view");
        Begin("small picture");
        Emit({0x48, 0x8d, 0x05}), To("full");
        Emit({0x41, 0xb8}), Dword(0x43), Call("make view");
        End("small picture");
        Begin("build");
        Emit({0x8b, 0x05}), To("callbacks"), Emit({0x8b, 0xf0, 0x85, 0xc0, 0x7e, 0x02, 0x33, 0xc0});  // mov eax, [callbacks]; mov esi, eax; test eax, eax; jle
        Emit({0x41, 0xb8}), Dword(f.noPlayersView ? 0x3f7c003 : 0x3f7c013), Call("make view");
        Label("made");
        Emit({0x45, 0x38, 0xa7}), Dword(0x654 + f.shift);  // cmp [r15 + hasKept], r12b
        Emit({0x74, 0x08});                                // je
        Emit({0x41, 0x0f, 0x10, 0x87}), Dword(0x408 + f.shift);  // movups xmm0, [r15 + kept]
        Moves(f);
        for (int k = 0; k < (f.twoEnds ? 2 : 1); ++k) {
            if (!k) Label("small");
            Emit({0x44, 0x38, 0x25}), To("switch"), Emit({0x0f, 0x85}), To("none");  // cmp [switch], r12b; jne
        }
        Emit({0x48, 0x8b, 0x05}), To("other float");
        Label("none");
        End("build");
    }

    explicit Fixture(const Faults& f) {
        Put<std::uint16_t>(0, 0x5a4d), Put<unsigned>(0x3c, 0x80), Put<unsigned>(0x80, 0x4550), Put<std::uint16_t>(0x84, 0x8664);
        Put<std::uint16_t>(0x86, 4), Put<std::uint16_t>(0x94, 240), Put<std::uint16_t>(0x98, 0x20b), Put<unsigned>(0x98 + 56, kSize);
        const struct {
            const char* name;
            unsigned begin, size, flags;
        } sections[] = {{".text", 0x1000, 0x4000, 0x60000020}, {".rdata", kRead, 0x1000, 0x40000040}, {".data", kData, 0x2000, 0xc0000040},
                        {".pdata", kFunctions, 0x1000, 0x40000040}};
        unsigned header = 0x98 + 240;
        for (const auto& s : sections) {
            std::memcpy(bytes.data() + header, s.name, std::strlen(s.name));
            Put(header + 8, s.size), Put(header + 12, s.begin), Put(header + 36, s.flags), header += 40;
        }
        bytes[kUnwind] = 1;
        String("format", "Render View: Cam%d | %s | %dx%d");
        String("done", "INST_DATA_WORK_FINISHED");
        String("name of a back buffer", "__PC_BACK_BUFFER_%d__");
        String("name of a size", "%s %dx%d %d");
        String("full", "PIP camera cannot be created, because camList is full");
        for (const char* name : {"frame", "pictures", "context", "device", "light", "step", "other float", "simulation", "callbacks", "switch", "settings", "no upscaler", "shadows", "cells", "clouds", "loading", "paused", "ready", "waiter", "results", "all pictures"}) Global(name);
        Leaves(f);
        for (const char* name : {"light step", "name", "to screen", "smoothing", "take measure", "give picture", "sequence", "create named", "hud is early", "await", "copies aside"}) Nothing(name);
        Begin("hud"), Emit({0x48, 0x8b, 0x0d}), To("settings"), Call("hud is early"), End("hud");
        Begin("name back buffers"), Emit({0x48, 0x8d, 0x0d}), To("name of a back buffer"), End("name back buffers");  // lea rcx, [name]
        Begin("make swap chain"), Call("name back buffers"), End("make swap chain");
        Begin("reset"), Call("name back buffers"), Call(f.noReset ? "name" : "make swap chain"), End("reset");
        Begin("read measure");
        Emit({0x4c, 0x8d, 0x43, 0x30, 0x49, 0x63, 0x80}), Dword(0x12c);  // lea r8, [rbx + 0x30]; movsxd rax, dword [r8 + X]
        Emit({0x33, 0xf6, 0x45, 0x89, 0x88}), Dword(0x12c);              // xor esi, esi; mov [r8 + X], r9d
        End("read measure");
        AddRow(f), Commands(f), NextFrame(f), SizeTiles(), TakePicture(f), LightResults(f), Names(f);
        DrawView(f, "draw view");
        if (f.twoDrawers) DrawView(f, "draw view too");
        DrawScene(f), MakeView(f), Sun(f);
        if (!f.noClouds) Clouds(f);
        for (const auto& [where, target] : fixups) Put(where, labels.at(target.second) - target.first);
        unsigned record = kFunctions;
        for (const auto& [begin, end] : functions) Put(record, begin), Put(record + 4, end), Put(record + 8, kUnwind), record += 12;
        Put<unsigned>(0x98 + 136, kFunctions), Put<unsigned>(0x98 + 140, record - kFunctions);
    }
    x64::ImageView View() const { return {bytes.data(), bytes.size(), kBase}; }
};

void Finds(unsigned shift) {
    const Fixture f({.shift = shift});
    const auto at = [&](const char* name) { return f.labels.at(name); };
    gs::EyesCode c;
    if (!Check(gs::DiscoverEyes(f.View(), c), "everything is found")) return void(std::printf("  %s\n", c.error.c_str()));
    Check(c.makeView == at("make view") && c.buildFrame == at("build") && c.playerViewReturn == at("made") && c.playerViewFlags == 0x3f7c013,
          "the call that makes the player's view, and not the one for a small picture");
    Check(c.listCount == 0x2ac08 + shift && c.listSlots == 0x2af18 + shift && c.viewName == 0x10 && c.kept == 0x408 + shift && c.hasKept == 0x654 + shift, "the list, and what is kept of the last frame's");
    Check(c.cameraCallbacks == at("callbacks") && c.smallPictures == at("small") && c.noSmallPictures == at("none"), "where the small pictures are left out");
    Check(c.drawView == at("draw view") && c.drawScene == at("draw scene") && c.toScreen == at("to screen"), "what draws a view and puts it on the screen");
    Check(c.frame == at("frame") && c.views == 0x178 && c.viewCount == 0x2ad78 + shift && c.viewSize == 0xab0 + shift, "the frame's views");
    Check(c.timeStep == at("step") && c.stepLight == at("light step") && c.simulates == at("gate"), "what moves on by a frame");
    Check(c.beginNext == at("next frame") && c.nextBegun == 0x664 + shift, "what begins the next frame");
    Check(c.awaitNext == at("await") && c.nextWaiter == at("waiter") && c.nextReady == at("ready") && c.nextHeld[0] == at("loading") && c.nextHeld[1] == at("paused"),
          "and what it waits for");
    Check(c.measureShadows == at("measure") && c.cascades == 0x204b0 + shift && c.measured == 0x2036c + shift, "how the shadows are measured");
    Check(c.readyLights == at("ready lights") && c.sun.count == 0x90 + shift && c.sun.first == 0xa0 + shift && c.sun.kind == 0xa4 + shift && c.sun.place == 0x80 + shift &&
              c.sun.lightSize == 0xfb0 + shift && c.sun.viewSize == 0x3ed0 + shift,
          "the sun of each view");
    Check(c.hudIsEarly == at("hud is early"), "when the HUD is drawn");
    Check(c.createNamed == at("create named") && c.namedReturns[0] == at("named") && c.namedReturns[1] == at("named again"), "how the pictures of a set are named");
    Check(c.fileResults == at("file results") && c.addResult == at("add result") && c.results == at("results") && c.resultMarks == (0x2010 + shift) * 8 * 0x28, "how much of each light a view shows");
    Check(c.smoothing == at("smoothing") && c.settings == at("settings"), "how edges are smoothed");
    Check(c.reset == at("reset"), "what fits the back buffers to the window, and not what makes a swap chain");
    Check(c.pictures == at("pictures") && c.rows == 0x2a90 + shift && c.rowCount == 0x2a98 + shift && c.row == 0x2aa0 + shift && c.rowSize == 0x9a4 + shift &&
              c.addRow == at("add row") && c.removeRow == at("remove row"),
          "the sets of pictures, and what adds one and takes one away");
    Check(c.enlarges == 0x118 + shift, "whether some of a set are of another size");
    Check(c.cells == at("cells") && c.sizeCells == at("size cells") && c.ownCells == at("own cells") && c.cellSize == 0x1c8 + shift && c.cellsOn == 0x200 + shift,
          "the buffers for a view of another size");
    Check(c.sizeTiles == at("size tiles"), "and the tiles that lights are sorted by");
    Check(c.clouds == at("clouds") && c.cloudsFrom == 0x20 && c.cloudsTo == 0x64, "what is kept of the last view's clouds");
    Check(c.last == 0x178 + shift && c.next == 0x1d0 + shift, "and of the rest of a view");
    Check(c.takePicture == at("take picture") && c.givePicture == at("give picture") && c.finishes == 0x128 + shift && c.finish == 0x37, "the picture a view is finished with");
    Check(c.table == 0x2aa8 + shift && c.entrySize == 0x4f8 + shift && c.held == 0x2e0 + shift, "where it is told which pictures are taken");
    Check(c.sequence == at("sequence") && c.moved == 0x6c0 + shift && c.drawnSize == 0x44 + shift % 0x20 && c.shownSize == 0x4c + shift % 0x20, "how a view is moved for smoothing");
    Check(c.copiesAside == at("copies aside") && c.tell == 0x1b0 + shift && c.doneMode == 3 && c.doneName == at("done"), "how the copy for the next frame is let go");
    Check(c.context == at("context") && c.transition == at("transition") && c.commands == at("commands"), "the commands being recorded");
    Check(c.queues == 0x38 && c.queueDepth == 0x40 && c.barriers == 0x24e48 + shift && c.barrierContext == 0x24ed8 + shift, "their queue and barriers");
    Check(c.native == 0x2b8 + shift && c.device == at("device") && c.backBuffers == 0xa3960 + shift && c.backBuffer == 0xa3978 + shift, "and the back buffer");
}

void Rejects(const Faults& faults, const char* why, const char* what) {
    const Fixture f(faults);
    gs::EyesCode c;
    const bool found = gs::DiscoverEyes(f.View(), c);
    if (!Check(!found && c.error == why && !c.drawView, what)) std::printf("  %s\n", c.error.c_str());
}

}  // namespace

int main() {
    saber_test::Run("found", [] { Finds(0); });
    saber_test::Run("found with other members", [] { Finds(0x48); });
    saber_test::Run("refused", [] {
        Rejects({.noSlots = true}, "the count of the views' slots was not found", "an engine that does not count the slots of its views is refused");
        Rejects({.noName = true}, "what a view is known by was not found", "and one that does not tell its views apart by their slots");
        Rejects({.nameElsewhere = true}, "what a view is known by was not found", "nor one that writes that somewhere else than in the view");
        Rejects({.noClouds = true}, "how large the clouds are was not found", "an engine whose clouds are not found is refused");
        Rejects({.oneName = true}, "what makes a picture by its name was not found", "and one that names the pictures of a set in some other way");
        Rejects({.noLights = true}, "what files how much of a light is seen was not found", "and one that files nothing of the lights that a view shows");
        Rejects({.otherLights = true}, "how much of each light is seen was not found", "or in some other way");
        Rejects({.noMark = true}, "whether a picture is taken was not found", "and one that does not tell which pictures are taken");
        Rejects({.noMoving = true}, "how far a view is moved for smoothing was not found", "and one that moves no view for smoothing");
        Rejects({.oneWay = true}, "the sequence that a view is moved by was not found", "or moves it by something else");
        Rejects({.noKept = true}, "what a view keeps for the next frame was not found", "and one whose views keep nothing");
        Rejects({.otherClouds = true}, "the clouds' pictures were not found", "clouds that are kept in some other way are refused");
        Rejects({.twoDrawers = true}, "the function that draws a view is ambiguous", "two functions that draw views are refused");
        Rejects({.otherCount = true}, "the frame's views are not the list that the game made", "so is a frame that is not the list");
        Rejects({.noPlayersView = true}, "the call that makes the player's view was not found", "and a game that makes no view for the player");
        Rejects({.noRow = true}, "the function that picks a size of pictures was not found", "and one with no sets of pictures");
        Rejects({.noStep = true}, "the time step was not found", "and one with no time step");
        Rejects({.noGate = true}, "the simulation on the graphics card was not found", "and one that never asks whether to simulate");
        Rejects({.noEnlarging = true}, "whether some pictures are of another size was not found", "and one that does not say how large its pictures are");
        Rejects({.noCells = true}, "what sizes the cells of a view's picture was not found", "and one with no buffers for a view of another size");
        Rejects({.anyNext = true}, "what begins the next frame was not found", "or it is begun in every view");
        Rejects({.noAwait = true}, "how the next frame is waited for was not found", "or it is not waited for");
        Rejects({.noTelling = true}, "how the copy for the next frame is let go was not found", "or the copy for the next frame is never let go");
        Rejects({.noNext = true}, "what begins the next frame was not found", "or nothing begins the next frame");
        Rejects({.noTiles = true}, "what sizes the tiles that lights are sorted by was not found", "or no tiles for its lights");
        Rejects({.noMeasure = true}, "what measures the shadows was not found", "and one whose shadows are measured somewhere else");
        Rejects({.noHud = true}, "when the HUD is drawn was not found", "and one whose HUD is only drawn early");
        Rejects({.noCaster = true}, "what casts the shadows was not found", "and one whose lights' views are made somewhere else");
        Rejects({.anyView = true}, "how the sun stands was not found", "and one that works out for each view how the sun stands");
        Rejects({.noSmoothing = true}, "how edges are smoothed was not found", "and one that never asks how to smooth edges");
        Rejects({.noReset = true}, "what fits the back buffers to the window was not found", "and one that never fits its back buffers to the window");
        Rejects({.noRemoving = true}, "the function that takes a size of pictures away was not found", "and one that never takes a set of pictures away");
        Rejects({.noFlush = true}, "the engine's command list was not found", "and one whose commands are not found");
        Rejects({.twoEnds = true}, "where the small pictures begin was not found", "and one where two switches could be the small pictures'");
    });
    return saber_test::Summary("gs_eyes_discovery");
}
