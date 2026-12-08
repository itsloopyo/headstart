// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <Windows.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

#include "check.h"
#include "discovery.h"
#include "frame.h"
#include "game.h"
#include "head_turn.h"
#include "profile.h"
#include "registrations.h"
#include "script_api.h"
#include "../../common/tests/profile_dirs.h"

using namespace uht;
using namespace uht::hpl3;
using uht::test::Near;
using uht::test::Throws;

namespace {

// A module image in a vector: code at +0x1000, constant data at +0x3000, one
// function covering all of the code.
constexpr std::uintptr_t kBase = 0x140000000;
constexpr std::uintptr_t kCode = kBase + 0x1000, kCodeEnd = kBase + 0x2000;
constexpr std::uintptr_t kData = kBase + 0x3000, kDataEnd = kBase + 0x4000;

class Image final : public cameraunlock::memory::Memory, public cameraunlock::memory::CodeMap {
public:
    Image() : bytes_(0x4000, 0) {
        map_.base = kBase;
        map_.end = kBase + bytes_.size();
        map_.code.push_back({kCode, kCodeEnd});
        map_.readonly.push_back({kData, kDataEnd});
    }

    bool Read(std::uintptr_t addr, void* out, std::size_t size) const override {
        if (addr < kBase || addr + size > kBase + bytes_.size()) return false;
        std::memcpy(out, bytes_.data() + (addr - kBase), size);
        return true;
    }
    cameraunlock::memory::Range PartAt(std::uintptr_t at) const override { return at >= kCode && at < kCodeEnd ? cameraunlock::memory::Range{kCode, kCodeEnd} : cameraunlock::memory::Range{}; }
    std::uintptr_t RootOf(std::uintptr_t at) const override { return at >= kCode && at < kCodeEnd ? kCode : 0; }
    std::vector<cameraunlock::memory::Range> Parts(std::uintptr_t root) const override {
        return root == kCode ? std::vector<cameraunlock::memory::Range>{{kCode, kCodeEnd}} : std::vector<cameraunlock::memory::Range>{};
    }
    const cameraunlock::memory::ModuleMap& Map() const { return map_; }

    // A NUL-led string in the constant data; returns its address.
    std::uintptr_t String(const char* s) {
        const std::uintptr_t at = data_ + 1;
        std::memcpy(&bytes_[at - kBase], s, std::strlen(s) + 1);
        data_ = at + std::strlen(s) + 1;
        return at;
    }

    // A UTF-16 string in the constant data, 2-aligned; returns its address.
    std::uintptr_t WideString(const wchar_t* s) {
        const std::uintptr_t at = (data_ + 2) & ~std::uintptr_t{1};
        const std::size_t size = (std::wcslen(s) + 1) * sizeof(wchar_t);
        std::memcpy(&bytes_[at - kBase], s, size);
        data_ = at + size;
        return at;
    }

    // Code, assembled in place.
    std::uintptr_t Here() const { return code_; }
    void Emit(std::initializer_list<std::uint8_t> b) {
        for (const std::uint8_t x : b) bytes_[code_++ - kBase] = x;
    }
    // An instruction ending in a RIP-relative disp32 to `target`.
    void Rip(std::initializer_list<std::uint8_t> head, std::uintptr_t target) {
        Emit(head);
        const auto disp = static_cast<std::int32_t>(static_cast<std::int64_t>(target) - static_cast<std::int64_t>(code_ + 4));
        std::memcpy(&bytes_[code_ - kBase], &disp, 4);
        code_ += 4;
    }
    void Call(std::uintptr_t target) { Rip({0xE8}, target); }
    void LeaRcxRsp(std::uint8_t d) { Emit({0x48, 0x8D, 0x4C, 0x24, d}); }
    void Fill(std::uintptr_t at, std::uint8_t b) { bytes_[at - kBase] = b; }

private:
    std::vector<std::uint8_t> bytes_;
    cameraunlock::memory::ModuleMap map_;
    std::uintptr_t code_ = kCode;
    std::uintptr_t data_ = kData;
};

void ScriptApiParsing() {
    CHECK(FunctionName("const cVector3f& GetPosition()const") == "GetPosition");
    CHECK(FunctionName("void SetRotateMode(eCameraRotateMode aMode, float afFadeTime = 0.f)") == "SetRotateMode");
    CHECK(FunctionName("cCamera@ GetCamera ()") == "GetCamera");
    CHECK(FunctionName("no bracket").empty());

    const ScriptApi api = ParseScriptApi(
        "/* a comment\n"
        "   void NotAFunction(); */\n"
        "enum eCameraRotateMode\n"
        "{\n"
        "\teCameraRotateMode_EulerAngles,\n"
        "\teCameraRotateMode_Matrix,\n"
        "}\n"
        "\n"
        "class cCamera\r\n"
        "{\r\n"
        "\tconst cVector3f& GetPosition(const);\r\n"
        "\tvoid SetPosition(const cVector3f&in avPos);\r\n"
        "\tfloat GetFOV();\r\n"
        "};\r\n"
        "\n"
        "\t// the cLux group\n"
        "\tcLuxPlayer@ cLux_GetPlayer();\n"
        "\tbool cLux_GetGamePaused();\n"
        "\tvoid NoGroup();\n");
    const auto* camera = api.Of("cCamera");
    CHECK(camera && camera->size() == 3);
    CHECK(camera && (*camera)[0] == "GetPosition" && (*camera)[2] == "GetFOV");
    const auto* lux = api.Of("cLux");
    CHECK(lux && lux->size() == 2 && (*lux)[0] == "GetPlayer" && (*lux)[1] == "GetGamePaused");
    CHECK(!api.Of("eCameraRotateMode"));
    CHECK(api.owners.size() == 2);
    CHECK(api.EnumValue("eCameraRotateMode", "eCameraRotateMode_Matrix") == 1);
    CHECK(api.EnumValue("eCameraRotateMode", "eCameraRotateMode_EulerAngles") == 0);
    CHECK(!api.EnumValue("eCameraRotateMode", "eCameraRotateMode_Nothing"));
    CHECK(!api.EnumValue("eNothing", "eCameraRotateMode_Matrix"));

    // Numbered values, and the ones after them counting on; the last one with
    // no comma after it (SOMA's eLuxEntityType ends that way).
    const ScriptApi numbered = ParseScriptApi(
        "enum ePlayerState\n{\n\tePlayerState_Normal=0,\n\tePlayerState_Null=1,\n\tePlayerState_Gap = 10,\n"
        "\tePlayerState_After,\n\tePlayerState_LastEnum\n\n};\n"
        "class cCamera\n{\n\tfloat GetFOV();\n};\n");
    CHECK(numbered.EnumValue("ePlayerState", "ePlayerState_Null") == 1);
    CHECK(numbered.EnumValue("ePlayerState", "ePlayerState_After") == 11);
    CHECK(numbered.EnumValue("ePlayerState", "ePlayerState_LastEnum") == 12);
    CHECK(numbered.Of("cCamera") && numbered.Of("cCamera")->size() == 1);
    // After a value given as an expression, unnumbered values are unknown
    // until a plain number comes again.
    const ScriptApi expr = ParseScriptApi(
        "enum eFlags\n{\n\teFlags_A = 1,\n\teFlags_B = 1 << 2,\n\teFlags_C,\n\teFlags_D = 9,\n\teFlags_E\n};\n");
    CHECK(expr.EnumValue("eFlags", "eFlags_A") == 1);
    CHECK(!expr.EnumValue("eFlags", "eFlags_B") && !expr.EnumValue("eFlags", "eFlags_C"));
    CHECK(expr.EnumValue("eFlags", "eFlags_E") == 10);
    // A comment after a value is dropped; two values on one line leave the
    // count unknown until a plain number, never shifted.
    const ScriptApi odd = ParseScriptApi(
        "enum eOdd\n{\n\teOdd_A, // first\n\teOdd_B,\n\teOdd_C, eOdd_D,\n\teOdd_E,\n\teOdd_F = 7,\n\teOdd_G\n};\n");
    CHECK(odd.EnumValue("eOdd", "eOdd_A") == 0 && odd.EnumValue("eOdd", "eOdd_B") == 1);
    CHECK(!odd.EnumValue("eOdd", "eOdd_C") && !odd.EnumValue("eOdd", "eOdd_D") && !odd.EnumValue("eOdd", "eOdd_E"));
    CHECK(odd.EnumValue("eOdd", "eOdd_G") == 8);
}

void Declarations() {
    CHECK(LooksLikeDeclaration("bool IsActive()"));
    CHECK(LooksLikeDeclaration("const cVector3f& GetPosition() const"));
    CHECK(LooksLikeDeclaration("const cVector3f& GetPosition()const"));
    CHECK(LooksLikeDeclaration("void SetFOV(float afAngle)"));
    CHECK(!LooksLikeDeclaration("GetPosition()"));  // no return type
    CHECK(!LooksLikeDeclaration("(abc)"));
    CHECK(!LooksLikeDeclaration("void f)"));
    CHECK(!LooksLikeDeclaration(")"));
    CHECK(!LooksLikeDeclaration("hello world"));
    CHECK(!LooksLikeDeclaration("void f() constant"));
    CHECK(!LooksLikeDeclaration("void 9f()"));
    CHECK(!LooksLikeDeclaration("void f(\x01)"));
}

// The three statement shapes the engine's registrations compile to.
void RegistrationShapes() {
    Image img;
    const std::uintptr_t declA = img.String("bool IsActive()");
    const std::uintptr_t declB = img.String("cCamera@ GetCamera()");
    const std::uintptr_t declC = img.String("void SetActive(bool abX)");
    const std::uintptr_t declD = img.String("float GetFOV()");
    const std::uintptr_t helper = kCode + 0xF00, fnA = kCode + 0xA00, fnB = kCode + 0xA10, fnC = kCode + 0xA20,
                         fnD = kCode + 0xA30, junk = kCode + 0xA40;
    img.Fill(helper, 0xC3);

    // A: declaration handed to a constructor, the function loaded after it,
    // the temporary destroyed last.
    img.Rip({0x48, 0x8D, 0x15}, declA);
    img.LeaRcxRsp(0x40);
    img.Call(helper);
    img.Rip({0x48, 0x8D, 0x15}, fnA);
    img.LeaRcxRsp(0x60);
    img.Call(helper);
    img.Emit({0x48, 0x8B, 0xD0});  // mov rdx, rax
    img.LeaRcxRsp(0x40);
    img.Call(helper);
    img.LeaRcxRsp(0x40);
    img.Call(helper);

    // B: a setup call loading another code address, then the function hoisted
    // above the declaration.
    img.Rip({0x48, 0x8D, 0x0D}, junk);  // lea rcx, [rip+junk]
    img.Call(helper);
    img.Rip({0x48, 0x8D, 0x05}, fnB);   // lea rax, [rip+fnB]
    img.Emit({0x48, 0x89, 0x44, 0x24, 0x20});
    img.Rip({0x48, 0x8D, 0x15}, declB);
    img.LeaRcxRsp(0x48);
    img.Call(helper);
    img.LeaRcxRsp(0x48);
    img.Call(helper);

    // C and D: the string constructor inlined. The function is stored first,
    // the string's buffer allocated, the declaration copied in with an SSE
    // load, the registering call takes the string, and it is freed inline.
    for (const auto [fn, decl] : {std::pair{fnC, declC}, std::pair{fnD, declD}}) {
        img.Rip({0x48, 0x8D, 0x05}, fn);
        img.Emit({0x48, 0x89, 0x44, 0x24, 0x20});
        img.LeaRcxRsp(0x30);
        img.Call(helper);
        img.Rip({0x0F, 0x10, 0x05}, decl);  // movups xmm0, [rip+decl]
        img.Emit({0x48, 0x8D, 0x54, 0x24, 0x50});
        img.LeaRcxRsp(0x30);
        img.Call(helper);
        img.Emit({0x48, 0x8B, 0x4C, 0x24, 0x30});  // mov rcx, [rsp+0x30]
        img.Call(helper);
    }
    img.Emit({0xC3});

    const RegistrationScan scan = ScanRegistrations(img, img.Map(), img);
    CHECK(scan.functionsScanned == 1);
    CHECK(scan.all.size() == 4);
    if (scan.all.size() != 4) return;
    CHECK(scan.all[0].name == "IsActive" && scan.all[0].function == fnA);
    CHECK(scan.all[1].name == "GetCamera" && scan.all[1].function == fnB);
    CHECK(scan.all[2].name == "SetActive" && scan.all[2].function == fnC);
    CHECK(scan.all[3].name == "GetFOV" && scan.all[3].function == fnD);
}

// Statements that make their string on the slot before the declaration is read
// (construct empty, assign the declaration, register, destroy), the function
// hoisted above it. Each one's last call on the slot before the next
// declaration is the next statement's making, so the next function must not be
// taken (Rebirth's iLuxEntity block got GetMeshEntity's neighbour that way).
void RegistrationMadeBefore() {
    Image img;
    const std::uintptr_t helper = kCode + 0xF00;
    img.Fill(helper, 0xC3);
    const char* names[] = {"int GetBodyNum()", "cMeshEntity@ GetMeshEntity()", "cMaterial@ GetBaseMaterial()"};
    std::uintptr_t decls[3], fns[3];
    for (int n = 0; n < 3; ++n) decls[n] = img.String(names[n]), fns[n] = kCode + 0xA00 + 0x10 * n;
    for (int n = 0; n < 3; ++n) {
        img.Rip({0x48, 0x8D, 0x05}, fns[n]);  // lea rax, [rip+fn]
        img.Emit({0x48, 0x89, 0x44, 0x24, 0x20});
        img.LeaRcxRsp(0x68);
        img.Call(helper);  // make
        img.Rip({0x48, 0x8D, 0x15}, decls[n]);
        img.LeaRcxRsp(0x68);
        img.Call(helper);  // assign
        img.Emit({0x48, 0x8D, 0x54, 0x24, 0x40});
        img.LeaRcxRsp(0x68);
        img.Call(helper);  // register
        img.LeaRcxRsp(0x68);
        img.Call(helper);  // destroy
    }
    img.Emit({0xC3});

    const RegistrationScan scan = ScanRegistrations(img, img.Map(), img);
    CHECK(scan.all.size() == 3);
    if (scan.all.size() != 3) return;
    for (int n = 0; n < 3; ++n) CHECK(scan.all[n].function == fns[n]);
}

// The first function hoisted above its declaration and each next statement's
// function scheduled above this one's destructor: each statement keeps the one
// loaded before its declaration.
void RegistrationNextLoadEarly() {
    Image img;
    const std::uintptr_t helper = kCode + 0xF00;
    img.Fill(helper, 0xC3);
    const char* names[] = {"bool IsActive()", "float GetFOV()", "void SetActive(bool abX)"};
    std::uintptr_t decls[3], fns[3];
    for (int n = 0; n < 3; ++n) decls[n] = img.String(names[n]), fns[n] = kCode + 0xA00 + 0x10 * n;
    img.Rip({0x48, 0x8D, 0x05}, fns[0]);
    for (int n = 0; n < 3; ++n) {
        img.Rip({0x48, 0x8D, 0x15}, decls[n]);
        img.LeaRcxRsp(0x40);
        img.Call(helper);              // construct
        img.Emit({0x48, 0x8B, 0xCB});  // mov rcx, rbx
        img.Call(helper);              // register
        if (n + 1 < 3) img.Rip({0x48, 0x8D, 0x05}, fns[n + 1]);  // the next function, early
        img.LeaRcxRsp(0x40);
        img.Call(helper);  // destroy
    }
    img.Emit({0xC3});

    const RegistrationScan scan = ScanRegistrations(img, img.Map(), img);
    CHECK(scan.all.size() == 3);
    if (scan.all.size() != 3) return;
    for (int n = 0; n < 3; ++n) CHECK(scan.all[n].function == fns[n]);
}

// Each function loaded after its string is made, for a registering call no
// event shows (an indirect call): the load before the destructor is this
// statement's own, not the next one's making, so nothing is cut back.
void RegistrationLateLoadIndirect() {
    Image img;
    const std::uintptr_t helper = kCode + 0xF00;
    img.Fill(helper, 0xC3);
    const char* names[] = {"bool IsActive()", "float GetFOV()", "void SetActive(bool abX)"};
    std::uintptr_t decls[3], fns[3];
    for (int n = 0; n < 3; ++n) decls[n] = img.String(names[n]), fns[n] = kCode + 0xA00 + 0x10 * n;
    for (int n = 0; n < 3; ++n) {
        img.Rip({0x48, 0x8D, 0x15}, decls[n]);
        img.LeaRcxRsp(0x40);
        img.Call(helper);                     // construct
        img.Rip({0x48, 0x8D, 0x05}, fns[n]);  // lea rax, [rip+fn]
        img.Emit({0xFF, 0x50, 0x10});         // call [rax+0x10], register
        img.LeaRcxRsp(0x40);
        img.Call(helper);                     // destroy
    }
    img.Emit({0xC3});

    const RegistrationScan scan = ScanRegistrations(img, img.Map(), img);
    CHECK(scan.all.size() == 3);
    if (scan.all.size() != 3) return;
    for (int n = 0; n < 3; ++n) CHECK(scan.all[n].function == fns[n]);
}

// A setup load before the first declaration, then each statement's own
// function and the next one's both loaded between its making and its
// destructor: cutting back would hand the first statement the setup load, so
// with two loads there it is not cut, and none takes another's function.
void RegistrationTwoLoadsInside() {
    Image img;
    const std::uintptr_t helper = kCode + 0xF00;
    img.Fill(helper, 0xC3);
    const char* names[] = {"bool IsActive()", "float GetFOV()", "void SetActive(bool abX)"};
    std::uintptr_t decls[3], fns[3];
    for (int n = 0; n < 3; ++n) decls[n] = img.String(names[n]), fns[n] = kCode + 0xA00 + 0x10 * n;
    const std::uintptr_t setup = kCode + 0xB00;
    img.Rip({0x48, 0x8D, 0x05}, setup);
    for (int n = 0; n < 3; ++n) {
        img.Rip({0x48, 0x8D, 0x15}, decls[n]);
        img.LeaRcxRsp(0x40);
        img.Call(helper);                     // construct
        img.Rip({0x48, 0x8D, 0x05}, fns[n]);  // this statement's function
        img.Emit({0x48, 0x8B, 0xCB});         // mov rcx, rbx
        img.Call(helper);                     // register
        if (n + 1 < 3) img.Rip({0x48, 0x8D, 0x05}, fns[n + 1]);  // the next function, early
        img.LeaRcxRsp(0x40);
        img.Call(helper);  // destroy
    }
    img.Emit({0xC3});

    const RegistrationScan scan = ScanRegistrations(img, img.Map(), img);
    CHECK(scan.all.size() == 3);
    if (scan.all.size() != 3) return;
    for (int n = 0; n < 3; ++n) CHECK(scan.all[n].function == fns[n] || scan.all[n].function == 0);
    CHECK(scan.all[0].function != setup);
}

// Statements on one slot back to back whose registering call takes the engine
// in rcx, not the string: the call on the slot right before a declaration is
// then the previous statement's destructor, not this one's making.
void RegistrationSlotBackToBack() {
    Image img;
    const std::uintptr_t helper = kCode + 0xF00;
    img.Fill(helper, 0xC3);
    const char* names[] = {"bool IsActive()", "float GetFOV()", "void SetActive(bool abX)"};
    std::uintptr_t decls[3], fns[3];
    for (int n = 0; n < 3; ++n) decls[n] = img.String(names[n]), fns[n] = kCode + 0xA00 + 0x10 * n;
    for (int n = 0; n < 3; ++n) {
        img.Rip({0x48, 0x8D, 0x15}, decls[n]);
        img.LeaRcxRsp(0x40);
        img.Call(helper);                     // construct
        img.Rip({0x48, 0x8D, 0x05}, fns[n]);  // lea rax, [rip+fn]
        img.Emit({0x48, 0x8B, 0xCB});         // mov rcx, rbx
        img.Call(helper);                     // register
        img.LeaRcxRsp(0x40);
        img.Call(helper);                     // destroy
    }
    img.Emit({0xC3});

    const RegistrationScan scan = ScanRegistrations(img, img.Map(), img);
    CHECK(scan.all.size() == 3);
    if (scan.all.size() != 3) return;
    for (int n = 0; n < 3; ++n) CHECK(scan.all[n].function == fns[n]);
}

// The engine's one call to its listing writer, in the shapes the games compile
// it to, after a call of the same shape that writes another file.
void ListingWriterSite() {
    enum Shape { RbpSlotRax, RspSlotR11, GlobalInRcx };
    for (const Shape shape : {RbpSlotRax, RspSlotR11, GlobalInRcx}) {
        for (const bool sameSlot : {true, false}) {
            Image img;
            const std::uintptr_t other = img.WideString(L"hps.xml");
            const std::uintptr_t name = img.WideString(L"hps_api.hps");
            const std::uintptr_t global = kData + 0x800, construct = kCode + 0xE00, otherWriter = kCode + 0xE80,
                                 writer = kCode + 0xF00;
            for (const std::uintptr_t at : {construct, otherWriter, writer}) img.Fill(at, 0xC3);
            const std::int32_t offset = shape == RspSlotR11 ? 0x100 : 0x148;
            const auto site = [&](std::uintptr_t text, std::uintptr_t target, bool argInSlot) {
                const std::uint8_t slot = shape == RbpSlotRax ? 0xE0 : 0x20, wrong = slot + 0x20;
                const std::uint8_t disp[4] = {static_cast<std::uint8_t>(offset), static_cast<std::uint8_t>(offset >> 8), 0, 0};
                const auto leaRdx = [&] {
                    if (shape == RbpSlotRax) img.Emit({0x48, 0x8D, 0x55, argInSlot ? slot : wrong});
                    else img.Emit({0x48, 0x8D, 0x54, 0x24, argInSlot ? slot : wrong});
                };
                img.Rip({0x48, 0x8D, 0x15}, text);  // lea rdx, [rip+text]
                if (shape == RbpSlotRax) img.Emit({0x48, 0x8D, 0x4D, slot});
                else img.LeaRcxRsp(slot);
                img.Call(construct);
                switch (shape) {
                    case RbpSlotRax:
                        img.Rip({0x48, 0x8B, 0x05}, global);  // mov rax, [rip+global]
                        leaRdx();
                        img.Emit({0x48, 0x8B, 0x08});         // mov rcx, [rax]
                        break;
                    case RspSlotR11:
                        img.Rip({0x4C, 0x8B, 0x1D}, global);  // mov r11, [rip+global]
                        leaRdx();
                        img.Emit({0x49, 0x8B, 0x0B});         // mov rcx, [r11]
                        break;
                    case GlobalInRcx:
                        img.Rip({0x48, 0x8B, 0x0D}, global);  // mov rcx, [rip+global]
                        img.Emit({0x48, 0x8B, 0x09});         // mov rcx, [rcx]
                        leaRdx();
                        break;
                }
                img.Emit({0x48, 0x8B, 0x89, disp[0], disp[1], disp[2], disp[3]});  // mov rcx, [rcx+offset]
                img.Call(target);
            };
            site(other, otherWriter, true);
            site(name, writer, sameSlot);
            img.Emit({0xC3});

            const std::optional<ListingWriter> w = FindListingWriter(img, img.Map(), img);
            if (!sameSlot) {
                CHECK(!w);
                continue;
            }
            CHECK(w.has_value());
            if (!w) continue;
            CHECK(w->global == global);
            CHECK(w->offset == offset);
            CHECK(w->writer == writer);
        }
    }

    // The name in the constant data with no call that writes it.
    Image img;
    img.WideString(L"hps_api.hps");
    img.Emit({0xC3});
    CHECK(!FindListingWriter(img, img.Map(), img));
}

Registration Reg(const std::string& decl, std::uintptr_t fn) { return {decl, FunctionName(decl), fn, 0}; }

// Two classes register a GetCamera; the run of names around each tells them apart.
Registry TwoCameras() {
    RegistrationScan scan;
    for (const char* d : {"void SetActive(bool abX)", "bool IsActive()", "bool IsDead()", "float GetDefaultFOV()",
                          "void Flip()", "int GetCurrentStateId()", "void SetCamera(cCamera@ a)", "cCamera@ GetCamera()",
                          "void Update(float afTimeStep)", "void Reset()"})
        scan.all.push_back(Reg(d, 0x1000 + scan.all.size()));
    for (const char* d : {"void SetVisible(bool abX)", "bool IsVisible()", "void SetIsListener(bool abX)",
                          "bool IsListener()", "void SetCamera(cCamera@ a)", "cCamera@ GetCamera()",
                          "void SetWorld(cWorld@ a)", "cWorld@ GetWorld()", "void SetRenderer(iRenderer@ a)"})
        scan.all.push_back(Reg(d, 0x2000 + scan.all.size()));
    ScriptApi api;
    api.owners["cLuxPlayer"] = {"SetActive", "IsActive", "IsDead", "GetDefaultFOV", "Flip", "GetCurrentStateId",
                                "SetCamera", "GetCamera", "Update", "Reset"};
    api.owners["cViewport"] = {"SetVisible", "IsVisible", "SetIsListener", "IsListener", "SetCamera",
                               "GetCamera", "SetWorld", "GetWorld", "SetRenderer"};
    api.owners["cLux"] = {"GetPlayer"};
    return Registry(std::move(scan), std::move(api));
}

void RegistryWindows() {
    const Registry r = TwoCameras();
    std::string why;
    const Registration* player = r.Find("cLuxPlayer", "GetCamera", why);
    CHECK(player && player->function == 0x1007);
    const Registration* viewport = r.Find("cViewport", "GetCamera", why);
    CHECK(viewport && viewport->function == 0x200f);
    CHECK(!r.Find("cLuxPlayer", "Missing", why) && why.find("lists no cLuxPlayer::Missing") != std::string::npos);
    CHECK(!r.Find("cNothing", "GetCamera", why) && why.find("lists no cNothing") != std::string::npos);
    // Listed, but nowhere in the scan.
    CHECK(!r.Find("cLux", "GetPlayer", why));

    // Two light classes register their shared base's methods with the same
    // neighbours. The tie names one function, so either registration answers;
    // once the functions differ there is no telling which is meant.
    const auto sharedBase = [](std::uintptr_t secondName) {
        RegistrationScan scan;
        const char* decls[] = {"tID GetID()", "const tString& GetName()", "void SetName(const tString&in a)",
                               "bool HasParent()", "bool IsActive()", "void SetActive(bool a)", "void Reset()"};
        for (int block = 0; block < 2; ++block)
            for (const char* d : decls) {
                const std::string decl = d;
                scan.all.push_back(Reg(decl, block == 1 && decl.find("GetName") != std::string::npos ? secondName
                                                                                                 : 0x5000 + scan.all.size() % 7));
            }
        ScriptApi api;
        api.owners["iLight"] = {"GetID", "GetName", "SetName", "HasParent", "IsActive", "SetActive", "Reset"};
        return Registry(std::move(scan), std::move(api));
    };
    const Registry same = sharedBase(0x5001);
    const Registration* name = same.Find("iLight", "GetName", why);
    CHECK(name && name->function == 0x5001);
    const Registry differ = sharedBase(0x6001);
    CHECK(!differ.Find("iLight", "GetName", why) && why.find("different functions") != std::string::npos);

    // A wrapper that keeps `this` in rbx, allocates, then takes [rbx+0x340];
    // the allocation's size in ecx and the pointer it returns are not `this`.
    Image image;
    const std::uintptr_t wrapper = image.Here();
    image.Emit({0x48, 0x89, 0xCB});                    // mov rbx, rcx
    image.Emit({0xB9, 0x30, 0, 0, 0});                 // mov ecx, 0x30
    image.Call(kCode + 0x800);
    image.Emit({0x48, 0x8D, 0x48, 0x08});              // lea rcx, [rax+8]
    image.Emit({0x48, 0x8D, 0x83, 0x40, 0x03, 0, 0});  // lea rax, [rbx+0x340]
    image.Emit({0xC3});
    CHECK(MemberAddressTaken(image, wrapper) == 0x340u);
    const std::uintptr_t direct = image.Here();
    image.Emit({0x48, 0x8D, 0x41, 0x10});              // lea rax, [rcx+0x10]
    image.Emit({0xC3});
    CHECK(MemberAddressTaken(image, direct) == 0x10u);
    const std::uintptr_t none = image.Here();
    image.Emit({0x48, 0x8D, 0x42, 0x10});              // lea rax, [rdx+0x10]
    image.Emit({0xC3});
    CHECK(!MemberAddressTaken(image, none));
}

// The three ways SOMA's cCamera setters were seen to raise their rebuild bytes
// (Soma.exe, 2021-09-27): straight through rcx, through rcx moved on to a
// member before a tail jump, and through rbx kept across a call. Each setter
// here is assembled by hand to store that way; the offsets, the instructions
// and their order are this test's own.
void SetterRebuildBytes() {
    using V = std::vector<std::uint32_t>;
    Image image;
    const std::uintptr_t direct = image.Here();
    image.Emit({0xF3, 0x0F, 0x11, 0x49, 0x30});                          // movss [rcx+0x30], xmm1
    image.Emit({0xC6, 0x81, 0xA1, 0x03, 0, 0, 0x01});                    // mov byte [rcx+0x3a1], 1
    image.Emit({0x66, 0xC7, 0x81, 0xA3, 0x03, 0, 0, 0x01, 0x01});        // mov word [rcx+0x3a3], 0x101
    image.Emit({0xC6, 0x81, 0xA6, 0x03, 0, 0, 0x01});                    // mov byte [rcx+0x3a6], 1
    image.Emit({0xC3});
    CHECK(RaisedBytes(image, direct) == V({0x3a1, 0x3a3, 0x3a4, 0x3a6}));

    // The camera moved on by 0x60 to a member, then a tail jump; the next
    // function's store is not this one's.
    const std::uintptr_t movedOn = image.Here();
    image.Emit({0x48, 0x83, 0xC1, 0x60});                                // add rcx, 0x60
    image.Emit({0x66, 0xC7, 0x81, 0x41, 0x03, 0, 0, 0x01, 0x01});        // mov word [rcx+0x341], 0x101
    image.Emit({0xC6, 0x81, 0x46, 0x03, 0, 0, 0x01});                    // mov byte [rcx+0x346], 1
    image.Emit({0xE9, 0x80, 0x00, 0, 0});                                // jmp
    image.Emit({0xCC, 0xCC});
    image.Emit({0xC6, 0x81, 0xA3, 0x03, 0, 0, 0x01});                    // mov byte [rcx+0x3a3], 1
    image.Emit({0xC3});
    CHECK(RaisedBytes(image, movedOn) == V({0x3a1, 0x3a2, 0x3a6}));

    // `this` kept in rbx across a call; rcx no longer holds it after.
    const std::uintptr_t kept = image.Here();
    image.Emit({0x48, 0x8B, 0xD9});                                      // mov rbx, rcx
    image.Emit({0x48, 0x8D, 0x8B, 0x9C, 0x00, 0, 0});                    // lea rcx, [rbx+0x9c]
    image.Call(kCode + 0x800);
    image.Emit({0xC6, 0x81, 0x80, 0x00, 0, 0, 0x01});                    // mov byte [rcx+0x80], 1
    image.Emit({0x66, 0xC7, 0x83, 0xA3, 0x03, 0, 0, 0x01, 0x01});        // mov word [rbx+0x3a3], 0x101
    image.Emit({0xC6, 0x83, 0xA6, 0x03, 0, 0, 0x01});                    // mov byte [rbx+0x3a6], 1
    image.Emit({0xC3});
    CHECK(RaisedBytes(image, kept) == V({0x3a3, 0x3a4, 0x3a6}));
}

void Getters() {
    const Registry r = TwoCameras();
    const Getter active(r, ParsePath("player.IsActive"));
    CHECK(active.Of().owner == "cLuxPlayer");
    CHECK(!active.Read(0));  // no player, nothing to read
    CHECK(!Throws([&] { Getter(r, ParsePath("player.GetCurrentStateId")); }));
    CHECK(!Throws([&] { Getter(r, ParsePath("player.GetDefaultFOV")); }));
    CHECK(Throws([&] { Getter(r, ParsePath("player.SetActive")); }));   // takes arguments
    CHECK(Throws([&] { Getter(r, ParsePath("player.GetCamera")); }));   // returns an object
    CHECK(Throws([&] { Getter(r, ParsePath("player.Nothing")); }));
    CHECK(Throws([&] { Getter(r, ParsePath("light.Spot*")); }));
    // A comparison reads nothing with no object to read, like the value it compares.
    const Getter state(r, ParsePath("player.GetCurrentStateId == 67"));
    CHECK(!state.Read(0));
    // The config file's GetFloat is not in this listing.
    CHECK(Throws([&] { Getter(r, ParsePath("config.Gameplay.FOV")); }));
}

void ObjectLastWrappers() {
    Image img;
    // What cLuxMap::GetEntityByName's wrapper does in the three games: the map
    // comes last and is moved to the front. The moves are this test's own.
    const std::uintptr_t wrapper = img.Here();
    img.Emit({0x4D, 0x89, 0xCA});  // mov r10, r9
    img.Emit({0x4D, 0x89, 0xC1});  // mov r9, r8
    img.Emit({0x41, 0x89, 0xD0});  // mov r8d, edx
    img.Emit({0x48, 0x89, 0xCA});  // mov rdx, rcx
    img.Emit({0x4C, 0x89, 0xD1});  // mov rcx, r10
    const std::uintptr_t target = kCode + 0x800;
    img.Rip({0xE9}, target);       // jmp target
    CHECK(ObjectLastTarget(img, wrapper, 4) == target);
    CHECK(!ObjectLastTarget(img, wrapper, 3));

    // A member function that does its own work is not a wrapper.
    const std::uintptr_t member = img.Here();
    img.Emit({0x48, 0x89, 0x5C, 0x24, 0x08});  // mov [rsp+8], rbx
    img.Emit({0x48, 0x8B, 0xD9});              // mov rbx, rcx
    img.Rip({0xE9}, target);
    CHECK(!ObjectLastTarget(img, member, 4));

    // Moves that leave the arguments where they were are not one either.
    const std::uintptr_t straight = img.Here();
    img.Emit({0x48, 0x8B, 0xC1});  // mov rax, rcx
    img.Emit({0x48, 0x8B, 0xC8});  // mov rcx, rax
    img.Rip({0xE9}, target);
    CHECK(!ObjectLastTarget(img, straight, 4));
}

// A cMatrixf from a rotation and a translation.
void Matrix(const Rot3& r, const double t[3], float m[16]) {
    for (int row = 0; row < 4; ++row)
        for (int col = 0; col < 4; ++col)
            m[row * 4 + col] = row < 3 && col < 3 ? static_cast<float>(r.m[row * 3 + col])
                               : row < 3          ? static_cast<float>(t[row])
                               : col == 3         ? 1.0f
                                                  : 0.0f;
}

void MatMul(const float a[16], const float b[16], float out[16]) {
    for (int row = 0; row < 4; ++row)
        for (int col = 0; col < 4; ++col) {
            double v = 0;
            for (int k = 0; k < 4; ++k) v += static_cast<double>(a[row * 4 + k]) * b[k * 4 + col];
            out[row * 4 + col] = static_cast<float>(v);
        }
}

bool SameRot(const Rot3& a, const Rot3& b, double eps = 1e-4) {
    for (int i = 0; i < 9; ++i)
        if (std::fabs(a.m[i] - b.m[i]) > eps) return false;
    return true;
}

void HeadTurn() {
    // A body facing 40 degrees left, looking 10 degrees down; the head turned
    // 30 degrees right and 15 up.
    CameraPose clean;
    clean.yaw = 40 * kDeg, clean.pitch = -10 * kDeg;
    CameraPose drawn = clean;
    const Rot3 c = Compose(clean.yaw, clean.pitch, clean.roll);
    const Rot3 d = Mul(c, Compose(-30 * kDeg, 15 * kDeg, 0));
    Decompose(d, drawn.yaw, drawn.pitch, drawn.roll);
    const Rot3 turn = hpl3::head::WorldTurn(clean, drawn);
    // The turn carries the clean view onto the drawn one.
    CHECK(SameRot(Mul(turn, c), d));

    // Held to a neck's limits: a 120 degree yaw turns the head 80.
    CameraPose wide = clean;
    const Rot3 f = Mul(c, Compose(120 * kDeg, 0, 0));
    Decompose(f, wide.yaw, wide.pitch, wide.roll);
    CHECK(SameRot(Mul(hpl3::head::WorldTurn(clean, wide), c), Mul(c, Compose(80 * kDeg, 0, 0))));
    // Straight ahead, no turn.
    CHECK(SameRot(hpl3::head::WorldTurn(clean, clean), Rot3{{1, 0, 0, 0, 1, 0, 0, 0, 1}}));

    // A scaled, turned parent and a bone below it: the new local turns the
    // bone's world rotation by the turn about its own joint and keeps its place.
    const double pt[3] = {1, 2, 3}, lt[3] = {0.1, 0.3, -0.05};
    Rot3 parentRot = Compose(0.7, 0.2, -0.1);
    for (int i = 0; i < 9; ++i) parentRot.m[i] *= 1.3;
    float parent[16], local[16], world[16];
    Matrix(parentRot, pt, parent);
    Matrix(Compose(-0.4, 0.5, 0.3), lt, local);
    MatMul(parent, local, world);
    float turned[16], after[16];
    hpl3::head::TurnedLocal(local, world, turn, turned);
    MatMul(parent, turned, after);
    CHECK(SameRot(hpl3::RotationOf(after), Mul(turn, hpl3::RotationOf(world)), 1e-3));
    CHECK(Near(after[3], world[3], 1e-4) && Near(after[7], world[7], 1e-4) && Near(after[11], world[11], 1e-4));
    CHECK(turned[3] == local[3] && turned[7] == local[7] && turned[11] == local[11]);
}

void Paths() {
    const Path a = ParsePath("player.GetCurrentStateId");
    CHECK(a.root == Path::Root::Player && a.owner == "cLuxPlayer" && a.name == "GetCurrentStateId");
    const Path b = ParsePath("cLux.IsLoadingScreenVisible");
    CHECK(b.root == Path::Root::Global && b.owner == "cLux" && b.name == "IsLoadingScreenVisible");
    const Path cfg = ParsePath("config.Gameplay.FOV");
    CHECK(cfg.root == Path::Root::Config && cfg.owner == "cConfigFile" && cfg.name == "GetFloat" &&
          cfg.level == "Gameplay" && cfg.key == "FOV" && !cfg.equals);
    const Path cmp = ParsePath("player.GetCurrentStateId == 67");
    CHECK(cmp.root == Path::Root::Player && cmp.name == "GetCurrentStateId" && cmp.equals == 67.0 &&
          cmp.text == "player.GetCurrentStateId == 67");
    CHECK(ParsePath("player.GetCurrentStateId==-1").equals == -1.0);
    CHECK(Throws([] { ParsePath("player.GetCurrentStateId == x"); }));
    CHECK(Throws([] { ParsePath("player.GetCurrentStateId =="); }));
    CHECK(Throws([] { ParsePath("light.Spot* == 1"); }));
    CHECK(Throws([] { ParsePath("config.FOV"); }));
    CHECK(Throws([] { ParsePath("config.Gameplay.F.O.V"); }));
    const Path c = ParsePath("light.SpotLight_*");
    CHECK(c.root == Path::Root::Light && c.name == "SpotLight_*");
    CHECK(ParsePath("camera.GetFOV").owner == "cCamera");
    CHECK(ParsePath("viewport.IsVisible").owner == "cViewport");
    CHECK(ParsePath("map.GetName").owner == "cLuxMap");
    CHECK(Throws([] { ParsePath("player"); }));
    CHECK(Throws([] { ParsePath(".x"); }));
    CHECK(Throws([] { ParsePath("player."); }));
    CHECK(Throws([] { ParsePath("player.Get.X"); }));
    CHECK(Throws([] { ParsePath("light.a.b"); }));
    CHECK(Throws([] { ParsePath("9x.Get"); }));

    CHECK(NameMatches("SpotLight_1", "SpotLight_1"));
    CHECK(NameMatches("Spot*", "SpotLight_1"));
    CHECK(NameMatches("*light*", "Spotlight_noshadows"));
    CHECK(NameMatches("*", ""));
    CHECK(NameMatches("a*b*c", "aXbYbZc"));
    CHECK(NameMatches("*Spotlight_noshadows", "1_DynamoLantern_0_Held_SpotLight_noshadows"));
    CHECK(!NameMatches("Spot*", "PointLight"));
    CHECK(!NameMatches("SpotLight_1", "SpotLight_10"));
    CHECK(!NameMatches("a*b", "aXbY"));
}

void Profiles() {
    const Profile p = Parse(R"(
schema = 1
[game]
engine = "hpl3"
exe = "Game.exe"
[[gate]]
kind = "while_equals"
path = "player.GetCurrentStateId"
value = 20
reason = "cutscene"
[gates]
paused = false
[collision]
radius_cm = 12
[[follow]]
component = "light.SpotLight_*"
[reticle]
sprites = ["crosshair_*"]
)",
                            "test.toml");
    CHECK(p.gates.size() == 1 && p.gates[0].path.root == Path::Root::Player && p.gates[0].value == 20);
    CHECK(!p.pausedGate && p.playerActiveGate && p.playerCameraGate);
    CHECK(Near(p.collision.radiusCm, 12));
    CHECK(p.follows.size() == 1 && p.follows[0].component.name == "SpotLight_*" && !p.lightMultiplier);
    CHECK(p.reticle && p.reticle->sprites.size() == 1);

    const auto refuses = [](const char* body) {
        return Throws([&] { Parse(std::string("schema = 1\n") + body, "bad.toml"); });
    };
    CHECK(refuses("[[gate]]\nkind = \"class\"\npath = \"player\"\nforbid = [\"x\"]\n"));
    CHECK(refuses("[[gate]]\nkind = \"view_near\"\npath = \"player.IsActive\"\n"));
    CHECK(refuses("[[gate]]\nkind = \"while_true\"\npath = \"light.Lamp\"\n"));
    CHECK(refuses("[[follow]]\ncomponent = \"player.IsActive\"\n"));
    CHECK(refuses("[reticle]\ndistance_m = 50\n"));
    CHECK(Parse("schema = 1\n[reticle]\ncentred_gui = true\n", "gui.toml").reticle->centredGui);
    CHECK(refuses("[gates]\npauzed = false\n"));
    CHECK(refuses("[game]\nengine = \"unreal\"\n"));

    const Profile h = Parse(R"(
schema = 1
[head]
body = "PlayerBody_*"
neck = "j_Neck"
bone = "j_Head"
[zoom]
base = "config.Gameplay.FOV"
base_unit = "degrees"
[ads]
aiming = ["player.GetCurrentStateId == 67"]
[absent]
crosshair = "no crosshair"
)",
                            "head.toml");
    CHECK(h.head && h.head->body == "PlayerBody_*" && h.head->neck == "j_Neck" && h.head->bone == "j_Head" &&
          Near(h.head->neckShare, 0.4));
    CHECK(h.zoomBaseDegrees && h.zoom.base && h.zoom.base->root == Path::Root::Config);
    CHECK(h.ads && h.ads->aiming[0].equals == 67.0);
    CHECK(h.absent.size() == 1 && h.absent.at("crosshair") == "no crosshair");
    CHECK(!Parse("schema = 1\n[zoom]\nbase = \"player.GetDefaultFOV\"\n", "r.toml").zoomBaseDegrees);
    CHECK(refuses("[head]\nbody = \"PlayerBody_*\"\nneck = \"j_Neck\"\n"));
    CHECK(refuses("[head]\nbody = \"A_*_*\"\nneck = \"n\"\nbone = \"b\"\n"));
    CHECK(refuses("[head]\nbody = \"A\"\nneck = \"n\"\nbone = \"b\"\nneck_share = 2\n"));
    CHECK(refuses("[zoom]\nbase_unit = \"degrees\"\n"));
    CHECK(refuses("[zoom]\nbase = \"player.GetDefaultFOV\"\nbase_unit = \"turns\"\n"));
    CHECK(refuses("[zoom]\nbase = \"player.GetCurrentStateId == 3\"\n"));
    CHECK(refuses("[absent]\nzoom = \"none\"\n"));
    CHECK(refuses("[absent]\nads = \"\"\n"));
    CHECK(refuses("[absent]\ncrosshair = \"none\"\n[reticle]\nsprites = [\"x\"]\n"));
    CHECK(refuses("[absent]\nhead = \"none\"\n[head]\nbody = \"A\"\nneck = \"n\"\nbone = \"b\"\n"));
}

void BundledProfiles() {
    int read = 0;
    for (const auto& entry : ShippedProfiles(UHT_PROFILES_DIR)) {
        if (entry.path().extension() != ".toml") continue;
        std::ifstream in(entry.path(), std::ios::binary);
        std::stringstream text;
        text << in.rdbuf();
        const bool parses = !Throws([&] { Parse(text.str(), entry.path().string()); });
        CHECK(parses);
        if (!parses) std::printf("  %s does not parse\n", entry.path().string().c_str());
        ++read;
    }
    CHECK(read > 0);
    const Profile soma = Load(std::filesystem::path(UHT_PROFILES_DIR).wstring(), L"Soma.exe");
    CHECK(!soma.head && soma.absent.count("head") == 1 && soma.absent.count("ads") == 1);
    CHECK(soma.reticle && soma.reticle->centredGui && soma.reticle->sprites.empty());
}

void Frame() {
    {
        // SetRotation writes only the rotation part; RotationOf reads it back.
        float m[16];
        for (int i = 0; i < 16; ++i) m[i] = static_cast<float>(i + 1);
        const Rot3 r = Compose(0.4, -0.2, 0.1);
        SetRotation(m, r);
        const Rot3 back = RotationOf(m);
        for (int i = 0; i < 9; ++i) CHECK(back.m[i] == static_cast<double>(static_cast<float>(r.m[i])));
        CHECK(m[3] == 4 && m[7] == 8 && m[11] == 12 && m[12] == 13 && m[15] == 16);
        const double p[3] = {1, 2, 3};
        CHECK(Near(SquaredDistance(m, p), 9 + 36 + 81));
    }
    CameraPose p;
    p.pitch = 0.3, p.yaw = -1.1, p.roll = 0.2;
    p.pos[0] = 1.5, p.pos[1] = -2.0, p.pos[2] = 7.25;
    const Vec3 v = ToShared(p.pos);
    CHECK(Near(v.x, -725) && Near(v.y, 150) && Near(v.z, -200));
    double back[3];
    FromShared(v, back);
    CHECK(Near(back[0], 1.5) && Near(back[1], -2.0) && Near(back[2], 7.25));
    CameraPose q;
    FromShared(ToShared(p), q);
    CHECK(Near(q.pitch, 0.3) && Near(q.yaw, -1.1) && Near(q.roll, 0.2));

    // HPL3 looks down -Z at zero angles; a positive yaw turns it left (-X),
    // which is a negative yaw in the shared frame.
    double f[3];
    Forward(0, 0, f);
    CHECK(Near(f[0], 0) && Near(f[1], 0) && Near(f[2], -1));
    Forward(kPi / 2, 0, f);
    CHECK(Near(f[0], -1) && Near(f[2], 0));
    CameraPose left;
    left.yaw = kPi / 2;
    CHECK(Near(ToShared(left).yaw, -90));
    // A forward step in the shared frame (+X) is -Z in HPL3.
    FromShared(Vec3{100, 0, 0}, back);
    CHECK(Near(back[2], -1));
    // The camera's backward axis is Compose's third column.
    const Rot3 r = Compose(0.4, -0.2, 0.1);
    Forward(0.4, -0.2, f);
    CHECK(Near(-r.m[2], f[0]) && Near(-r.m[5], f[1]) && Near(-r.m[8], f[2]));
    // A positive roll lifts the right side, which the shared frame calls negative.
    const Rot3 rolled = Compose(0, 0, 0.3);
    CHECK(rolled.m[3] > 0);
    CameraPose rolledPose;
    rolledPose.roll = 0.3;
    CHECK(ToShared(rolledPose).roll < 0);

    double yaw, pitch, roll;
    Decompose(r, yaw, pitch, roll);
    CHECK(Near(yaw, 0.4) && Near(pitch, -0.2) && Near(roll, 0.1));
    float m[16];
    ToCameraMatrix(r, m);
    CHECK(m[15] == 1.0f && m[3] == 0.0f && m[12] == 0.0f);
    Decompose(FromCameraMatrix(m), yaw, pitch, roll);
    CHECK(Near(yaw, 0.4, 1e-5) && Near(pitch, -0.2, 1e-5) && Near(roll, 0.1, 1e-5));

    Rot up{95, 0, 0};
    CameraPose clamped;
    FromShared(up, clamped);
    CHECK(Near(clamped.pitch, kMaxPitchDeg * kDeg));

    // A view the pose code gave back unchanged poses nothing, though the way
    // to degrees and back moves some of these and the clamp pulls the last,
    // a camera looking straight down.
    bool degreesMoveOne = false;
    for (const float angle : {0.3f, -0.7f, 1.1f, 0.123f, -1.5707964f}) {
        CameraPose game;
        game.pitch = angle, game.yaw = static_cast<float>(angle * 2.3), game.roll = static_cast<float>(angle * 0.1);
        game.pos[0] = 1.3f, game.pos[1] = -2.7f, game.pos[2] = 7.1f;
        const Vec3 at = ToShared(game.pos);
        const Rot turn = ToShared(game);
        CameraPose round = game;
        FromShared(at, round.pos);
        FromShared(turn, round);
        degreesMoveOne |= round.pitch != game.pitch || round.yaw != game.yaw || round.roll != game.roll ||
                          round.pos[0] != game.pos[0] || round.pos[1] != game.pos[1] || round.pos[2] != game.pos[2];
        CHECK(!Posed(game, at, turn, at, turn));
        const std::optional<CameraPose> turned = Posed(game, at, turn, at, Rot{turn.pitch, turn.yaw + 10, turn.roll});
        CHECK(turned && Near(turned->yaw, game.yaw - 10 * kDeg));
    }
    CHECK(degreesMoveOne);

    // A point straight ahead of the eye is the middle of the picture.
    CameraPose eye;
    eye.pos[0] = 1, eye.pos[1] = 2, eye.pos[2] = 3;
    double x = 9, y = 9;
    double ahead[3] = {1, 2, -7};
    CHECK(Project(eye, ahead, kPi / 2, 2.0, x, y) && Near(x, 0) && Near(y, 0));
    // With a 90 degree vertical field, a point 45 degrees up lands on the top
    // edge, and one 45 degrees right at half the width when the frame is twice
    // as wide as it is tall.
    double above[3] = {1, 12, -7};
    CHECK(Project(eye, above, kPi / 2, 2.0, x, y) && Near(x, 0) && Near(y, 1));
    double right[3] = {11, 2, -7};
    CHECK(Project(eye, right, kPi / 2, 2.0, x, y) && Near(x, 0.5) && Near(y, 0));
    // Turning the head right (a negative HPL3 yaw) moves the aim left in the picture.
    CameraPose turned = eye;
    turned.yaw = -0.3;
    CHECK(Project(turned, ahead, kPi / 2, 2.0, x, y) && x < 0 && Near(y, 0));
    // Looking up moves it down; rolling the right side up turns it with the frame.
    CameraPose lookingUp = eye;
    lookingUp.pitch = 0.3;
    CHECK(Project(lookingUp, ahead, kPi / 2, 2.0, x, y) && y < 0 && Near(x, 0));
    // A lean right moves a near point left more than a far one.
    CameraPose leaned = eye;
    leaned.pos[0] += 0.15;
    double nearPoint[3] = {1, 2, 2};
    double nx = 0, ny = 0, fx = 0, fy = 0;
    CHECK(Project(leaned, nearPoint, kPi / 2, 2.0, nx, ny) && Project(leaned, ahead, kPi / 2, 2.0, fx, fy));
    CHECK(nx < fx && fx < 0);
    // A light following the head at 1.5x: a 20 degree head turn from a view
    // already turned and pitched carries the clean forward to the drawn view's
    // yaw plus half as far again.
    {
        CameraPose c, d;
        c.yaw = 0.7, c.pitch = 0.2;
        d = c;
        d.yaw = 0.7 + 20 * kDeg;
        const Rot3 turn = FollowTurn(c, d, 1.5);
        double cf[3], want[3];
        Forward(c.yaw, c.pitch, cf);
        Forward(0.7 + 30 * kDeg, c.pitch, want);
        double got[3] = {0, 0, 0};
        for (int i = 0; i < 3; ++i)
            for (int k = 0; k < 3; ++k) got[i] += turn.m[i * 3 + k] * cf[k];
        CHECK(Near(got[0], want[0], 1e-9) && Near(got[1], want[1], 1e-9) && Near(got[2], want[2], 1e-9));
        // No head turn, no light turn; a multiplier of one is the head's own turn.
        const Rot3 none = FollowTurn(c, c, 1.5);
        CHECK(Near(none.m[0], 1) && Near(none.m[4], 1) && Near(none.m[8], 1));
        const Rot3 same = FollowTurn(c, d, 1.0);
        const Rot3 direct = Mul(Compose(d.yaw, d.pitch, d.roll), Transpose(Compose(c.yaw, c.pitch, c.roll)));
        bool equal = true;
        for (int i = 0; i < 9; ++i) equal = equal && Near(same.m[i], direct.m[i], 1e-9);
        CHECK(equal);
    }

    // Behind the eye there is nowhere to draw it.
    double behind[3] = {1, 2, 13};
    CHECK(!Project(eye, behind, kPi / 2, 2.0, x, y));
}

}  // namespace

// Stand-ins shaped like the game's lights, so the test binary's own RTTI is
// what RttiBaseOffset reads: iEntity3D a second base, behind iRenderable.
namespace hpl {
class iRenderable {
public:
    virtual ~iRenderable() = default;
    double fields[14] = {};
};
class iEntity3D {
public:
    virtual ~iEntity3D() = default;
    float local[16] = {};
};
class iLight : public iRenderable, public iEntity3D {};
class cLightSpot : public iLight {};
}  // namespace hpl

namespace {

void Rtti() {
    hpl::cLightSpot spot;
    const auto object = reinterpret_cast<std::uintptr_t>(&spot);
    const auto entity = reinterpret_cast<std::uintptr_t>(static_cast<hpl::iEntity3D*>(&spot));
    CHECK(entity > object);
    CHECK(RttiClassName(object) == ".?AVcLightSpot@hpl@@");
    const auto offset = RttiBaseOffset(object, ".?AViEntity3D@hpl@@");
    CHECK(offset && *offset == entity - object);
    CHECK(RttiBaseOffset(object, ".?AViRenderable@hpl@@") == std::optional<std::uint32_t>(0));
    CHECK(!RttiBaseOffset(object, ".?AVcLightPoint@hpl@@"));
}

}  // namespace

namespace {

// A game image for Discover: every registration it looks up, in blocks by
// owner as the listing gives them, over accessor bodies shaped as the
// engine's. `drop` leaves that owner out of the listing.
struct DiscoverRig {
    Image img;
    RegistrationScan scan;
    ScriptApi api;
    std::uintptr_t renderViewport = 0, entityMember = 0;
    std::uintptr_t next = kCode + 0xE00;  // functions Discover only takes the address of

    std::uintptr_t Body(std::initializer_list<std::uint8_t> b) {
        const std::uintptr_t at = img.Here();
        img.Emit(b);
        return at;
    }
    void Block(const std::string& owner, std::initializer_list<std::pair<const char*, std::uintptr_t>> regs) {
        for (const auto& [decl, fn] : regs) {
            scan.all.push_back(Reg(decl, fn ? fn : next++));
            api.owners[owner].push_back(FunctionName(decl));
        }
    }

    explicit DiscoverRig(const std::string& drop = {}) {
        const std::uintptr_t frustum = kCode + 0xD00;
        img.Fill(frustum, 0xC3);
        // cScene::RenderViewport: the viewport's camera into rcx, then the frustum.
        renderViewport = img.Here();
        img.Emit({0x48, 0x8B, 0x4A, 0x10});  // mov rcx, [rdx+0x10]
        img.Call(frustum);
        img.Emit({0xC3});
        const auto movss = [&](std::uint8_t d) { return Body({0xF3, 0x0F, 0x10, 0x41, d, 0xC3}); };
        const auto leaRax = [&](std::uint8_t lo, std::uint8_t hi) {
            return Body({0x48, 0x8D, 0x81, lo, hi, 0, 0, 0xC3});
        };
        const auto movRax = [&](std::uint8_t d) { return Body({0x48, 0x8B, 0x41, d, 0xC3}); };
        const auto raise = [&](std::uint8_t lo, std::uint8_t hi) {
            return Body({0xC6, 0x81, lo, hi, 0, 0, 0x01, 0xC3});
        };
        const std::uintptr_t rotateMode = Body({0x8B, 0x41, 0x70, 0xC3});  // mov eax, [rcx+0x70]
        const std::uintptr_t rotateThunk = img.Here();
        img.Rip({0xE9}, rotateMode);
        const std::uintptr_t setPosition = Body({0xC6, 0x81, 0x09, 0x07, 0, 0, 0x01,  // mov byte [rcx+0x709], 1
                                                 0xC6, 0x81, 0x0B, 0x07, 0, 0, 0x01,  // mov byte [rcx+0x70b], 1
                                                 0xC3});
        const std::uintptr_t byName = img.Here();
        img.Emit({0x4D, 0x89, 0xCA,   // mov r10, r9
                  0x4D, 0x89, 0xC1,   // mov r9, r8
                  0x41, 0x89, 0xD0,   // mov r8d, edx
                  0x48, 0x89, 0xCA,   // mov rdx, rcx
                  0x4C, 0x89, 0xD1}); // mov rcx, r10
        entityMember = kCode + 0xC00;
        img.Rip({0xE9}, entityMember);

        Block("cCamera", {{"const cVector3f& GetPosition()", leaRax(0x40, 0)},
                          {"float GetPitch()", movss(0x50)},
                          {"float GetYaw()", movss(0x54)},
                          {"float GetRoll()", movss(0x58)},
                          {"float GetFOV()", movss(0x60)},
                          {"float GetAspect()", movss(0x64)},
                          {"const cMatrixf& GetRotationMatrix()", leaRax(0x80, 0)},
                          {"eCameraRotateMode GetRotateMode()", rotateThunk},
                          {"void SetRoll(float afX)", raise(0x0A, 0x07)},
                          {"void SetPosition(const cVector3f&in avPos)", setPosition},
                          {"void SetRotationMatrix(const cMatrixf&in a)", raise(0x20, 0x07)},
                          {"void SetFOV(float afX)", raise(0x30, 0x07)},
                          {"cFrustum@ GetExtendedFrustum()", frustum}});
        Block("cViewport", {{"cVector2l GetSize()", 0}, {"cCamera@ GetCamera()", movRax(0x10)}, {"cScene@ GetScene()", 0}});
        Block("cLuxPlayer", {{"bool IsActive()", 0}, {"cCamera@ GetCamera()", movRax(0x28)}, {"float GetHealth()", 0}});
        Block("cLux", {{"cLuxPlayer@ GetPlayer()", 0},
                       {"bool GetGamePaused()", 0},
                       {"cViewport@ GetViewport()", 0},
                       {"cLuxMap@ GetCurrentMap()", 0},
                       {"iPhysicsBody@ GetClosestBody(const cVector3f&in, const cVector3f&in, float)", 0},
                       {"const cVector2f& GetHudVirtualSize()", 0},
                       {"cGuiSet@ GetGameHudSet()", 0},
                       {"const cVector2f& GetHudVirtualCenterSize()", 0}});
        Block("cImGui", {{"void DrawFont(const tString&in)", 0},
                         {"void DrawGfx(const cImGuiGfx&in, const cVector3f&in, const cVector2f&in)", 0},
                         {"void DrawRect()", 0}});
        Block("cImGuiGfx", {{"const tString& GetFile()", 0}});
        Block("cGuiSet", {{"void DrawFont(const tString&in)", 0},
                          {"void DrawGfx(cGuiGfxElement@ apGfx, const cVector3f &in avPos)", 0},
                          {"void SetDrawOffset(const cVector3f&in)", 0}});
        Block("cGuiGfxElement", {{"const cVector2f& GetImageSize()", 0}});
        Block("cLuxMap", {{"cWorld@ GetWorld()", movRax(0x30)},
                          {"iLuxEntity@ GetEntityByName(const tString&in, eLuxEntityType, const tString&in)", byName},
                          {"int GetNumberOfEntities()", 0}});
        Block("cWorld", {{"cLightListIterator@ GetLightIterator()", leaRax(0x40, 0x03)}});
        Block("iLight", {{"const tString& GetName()", 0},
                         {"cMatrixf& GetLocalMatrix()", leaRax(0x48, 0)},
                         {"cMatrixf& GetWorldMatrix()", leaRax(0x88, 0)},
                         {"void SetMatrix(const cMatrixf&in a)", 0},
                         {"void SetWorldMatrix(const cMatrixf&in a)", 0}});
        Block("iLuxEntity", {{"cMeshEntity@ GetMeshEntity()", 0}});
        Block("cMeshEntity", {{"cBoneState@ GetBoneStateFromName(const tString&in)", 0}, {"void ResetGraphicsUpdated()", 0}});
        Block("cBoneState", {{"cMatrixf& GetLocalMatrix()", leaRax(0x50, 0)},
                             {"cMatrixf& GetWorldMatrix()", leaRax(0x90, 0)},
                             {"cNode3D@ GetParent()", movRax(0x20)},
                             {"void SetMatrix(const cMatrixf&in, bool abSetChildrenUpdated)", 0}});
        api.enums["eLuxEntityType"] = {{"eLuxEntityType_Agent", 0}, {"eLuxEntityType_LastEnum", 9}};
        api.enums["eCameraRotateMode"] = {{"eCameraRotateMode_EulerAngles", 0}, {"eCameraRotateMode_Matrix", 1}};
        api.owners.erase(drop);
    }

    Result Run() const { return Discover(img, img.Map(), img, Registry(scan, api)); }
};

std::string Joined(const std::vector<std::string>& notes) {
    std::string s;
    for (const std::string& n : notes) s += n + "\n";
    return s;
}

// What Discover finds and the notes it logs for the log, pinned before its
// steps were split into functions of their own.
void DiscoverWhole() {
    const DiscoverRig rig;
    const Result r = rig.Run();
    CHECK(r.found.has_value());
    if (!r.found) {
        std::printf("discover: %s\n", r.why.c_str());
        return;
    }
    const Discovery& d = *r.found;
    CHECK(d.camera.position == 0x40 && d.camera.pitch == 0x50 && d.camera.yaw == 0x54 && d.camera.roll == 0x58);
    CHECK(d.camera.fov == 0x60 && d.camera.aspect == 0x64 && d.camera.rotationMatrix == 0x80 &&
          d.camera.rotateMode == 0x70 && d.camera.rotateModeMatrix == 1);
    CHECK(d.camera.poseDirty == std::vector<std::uint32_t>({0x709, 0x70a, 0x70b}));
    CHECK(d.camera.matrixDirty == std::vector<std::uint32_t>({0x720}));
    CHECK(d.camera.fovDirty == std::vector<std::uint32_t>({0x730}));
    CHECK(d.viewportCamera == 0x10 && d.playerCamera == 0x28);
    CHECK(d.renderViewport == rig.renderViewport);
    CHECK(d.getPlayer && d.playerIsActive && d.getGamePaused && d.getViewport && d.getCurrentMap && d.closestBody);
    CHECK(d.hudMissing.empty() && d.drawGfx && d.gfxFile && d.hudVirtualSize);
    CHECK(d.guiMissing.empty() && d.guiDrawGfx && d.guiImageSize && d.gameHudSet && d.hudCenterSize);
    CHECK(d.lightsMissing.empty() && d.mapWorld == 0x30 && d.worldLights == 0x340 && d.lightLocalMatrix == 0x48 &&
          d.lightWorldMatrix == 0x88 && d.lightName && d.lightSetMatrix && d.lightSetWorldMatrix);
    CHECK(d.bodyMissing.empty() && d.entityByName == rig.entityMember && d.entityTypeAny == 9 && d.meshEntity &&
          d.boneFromName && d.resetGraphics && d.boneSetMatrix);
    CHECK(d.boneLocalMatrix == 0x50 && d.boneWorldMatrix == 0x90 && d.boneParent == 0x20);
    const std::string notes = Joined(r.notes);
    const std::string want =
        "cCamera::SetFOV raises 0x730 (GameFov)\n"
        "cCamera: GetPosition +0x40, GetPitch +0x50, GetYaw +0x54, GetRoll +0x58, GetFOV +0x60, GetAspect +0x64, GetRotationMatrix +0x80, GetRotateMode +0x70 (matrix 1); rebuild bytes 0x709 0x70a 0x70b (pose), 0x720 (matrix)\n"
        "cViewport::GetCamera +0x10, cLuxPlayer::GetCamera +0x28\n"
        "cLux::GetPlayer at RVA 0x1e04\n"
        "cLuxPlayer::IsActive at RVA 0x1e02\n"
        "cLux::GetGamePaused at RVA 0x1e05\n"
        "cLux::GetViewport at RVA 0x1e06\n"
        "cLux::GetCurrentMap at RVA 0x1e07\n"
        "cLux::GetClosestBody at RVA 0x1e08\n"
        "cScene::RenderViewport at RVA 0x1000\n"
        "cImGui::DrawGfx at RVA 0x1e0d\n"
        "cImGuiGfx::GetFile at RVA 0x1e0f\n"
        "cLux::GetHudVirtualSize at RVA 0x1e09\n"
        "cGuiSet::DrawGfx at RVA 0x1e11\n"
        "cGuiGfxElement::GetImageSize at RVA 0x1e13\n"
        "cLux::GetGameHudSet at RVA 0x1e0a\n"
        "cLux::GetHudVirtualCenterSize at RVA 0x1e0b\n"
        "iLight::GetName at RVA 0x1e15\n"
        "iLight::SetMatrix at RVA 0x1e16\n"
        "iLight::SetWorldMatrix at RVA 0x1e17\n"
        "lights: cLuxMap::GetWorld +0x30, cWorld's light list +0x340, iLight local matrix +0x48, world +0x88\n"
        "cLuxMap::GetEntityByName's member function at RVA 0x1c00\n"
        "iLuxEntity::GetMeshEntity at RVA 0x1e18\n"
        "cMeshEntity::GetBoneStateFromName at RVA 0x1e19\n"
        "cBoneState::SetMatrix at RVA 0x1e1b\n"
        "body: eLuxEntityType_LastEnum 9, cBoneState local matrix +0x50, world +0x90, parent +0x20\n";
    CHECK(notes == want);
    if (notes != want) std::printf("discover notes:\n%s", notes.c_str());
}

// An optional set the game does not register is zeroed and named; a required
// one stops discovery with the reason.
void DiscoverMissing() {
    const auto run = [](const std::string& drop) { return DiscoverRig(drop).Run(); };
    {
        const Result r = run("cImGuiGfx");
        CHECK(r.found && r.found->hudMissing == "the game's script API listing lists no cImGuiGfx");
        CHECK(r.found && !r.found->drawGfx && !r.found->gfxFile && !r.found->hudVirtualSize);
        CHECK(r.found && r.found->guiMissing.empty());
    }
    {
        const Result r = run("cGuiGfxElement");
        CHECK(r.found && r.found->guiMissing == "the game's script API listing lists no cGuiGfxElement");
        CHECK(r.found && !r.found->guiDrawGfx && !r.found->guiImageSize && !r.found->gameHudSet &&
              !r.found->hudCenterSize);
    }
    {
        const Result r = run("cWorld");
        CHECK(r.found && r.found->lightsMissing == "the game's script API listing lists no cWorld");
        CHECK(r.found && !r.found->mapWorld && !r.found->lightName && !r.found->lightSetWorldMatrix);
        CHECK(r.found && r.found->bodyMissing.empty());
    }
    {
        const Result r = run("cBoneState");
        CHECK(r.found && r.found->bodyMissing == "the game's script API listing lists no cBoneState");
        CHECK(r.found && !r.found->entityByName && !r.found->meshEntity && !r.found->boneSetMatrix &&
              !r.found->entityTypeAny && !r.found->boneLocalMatrix);
        CHECK(r.found && r.found->lightsMissing.empty());
    }
    for (const char* required : {"cCamera", "cViewport", "cLuxPlayer", "cLux"}) {
        const Result r = run(required);
        CHECK(!r.found && r.why == std::string("the game's script API listing lists no ") + required);
    }
    {
        DiscoverRig rig;
        rig.api.enums.erase("eCameraRotateMode");
        const Result r = rig.Run();
        CHECK(!r.found && r.why == "the game's script API listing has no eCameraRotateMode_Matrix");
    }
    {
        // The number is the listing's, whatever it is.
        DiscoverRig rig;
        rig.api.enums["eCameraRotateMode"] = {{"eCameraRotateMode_EulerAngles", 0}, {"eCameraRotateMode_Matrix", 2}};
        const Result r = rig.Run();
        CHECK(r.found && r.found->camera.rotateModeMatrix == 2);
    }
    const auto noted = [](const Result& r, const std::string& line) {
        for (const std::string& n : r.notes)
            if (n == line) return true;
        return false;
    };
    CHECK(noted(run("cImGuiGfx"), "no crosshair hook: the game's script API listing lists no cImGuiGfx"));
    CHECK(noted(run("cGuiGfxElement"), "no GUI crosshair hook: the game's script API listing lists no cGuiGfxElement"));
    CHECK(noted(run("cWorld"), "no light follow: the game's script API listing lists no cWorld"));
    CHECK(noted(run("cBoneState"), "no body turn: the game's script API listing lists no cBoneState"));

    // A registration found by name but declared in another shape.
    const auto redeclared = [](const std::string& from, const std::string& to) {
        DiscoverRig rig;
        for (Registration& reg : rig.scan.all)
            if (reg.decl == from) reg.decl = to;
        return rig.Run();
    };
    {
        const Result r = redeclared("const tString& GetFile()", "tString GetFile()");
        CHECK(r.found && r.found->hudMissing == "cImGuiGfx::GetFile is registered as 'tString GetFile()'");
    }
    {
        const Result r = redeclared("cGuiSet@ GetGameHudSet()", "cGuiSet GetGameHudSet()");
        CHECK(r.found && r.found->guiMissing == "cLux::GetGameHudSet is registered as 'cGuiSet GetGameHudSet()'");
    }
    {
        const Result r = redeclared("const tString& GetName()", "tString GetName()");
        CHECK(r.found && r.found->lightsMissing == "iLight::GetName is registered as 'tString GetName()'");
        CHECK(r.found && !r.found->lightSetMatrix && !r.found->lightSetWorldMatrix);
    }
    {
        const Result r = redeclared("void ResetGraphicsUpdated()", "bool ResetGraphicsUpdated()");
        CHECK(r.found && r.found->bodyMissing == "cMeshEntity::ResetGraphicsUpdated is registered as 'bool ResetGraphicsUpdated()'");
        CHECK(r.found && !r.found->meshEntity && !r.found->boneFromName);
    }
    {
        // No setter for the FOV: tracking goes on, GameFov is not drawn.
        DiscoverRig rig;
        for (Registration& reg : rig.scan.all)
            if (reg.name == "SetFOV") reg.name = "SetFOVX";
        const Result r = rig.Run();
        CHECK(r.found && r.found->camera.fovDirty.empty());
        CHECK(!r.notes.empty() && r.notes.front().rfind("cCamera::SetFOV is not registered (", 0) == 0);
    }
}

}  // namespace

#ifdef UHT_PRERELEASE_PROFILES_DIR
#include "hpl3_tests.prerelease.inc"
#endif

int main() {
    uht::test::Run("ScriptApiParsing", [] { ScriptApiParsing(); });
    uht::test::Run("Declarations", [] { Declarations(); });
    uht::test::Run("RegistrationShapes", [] { RegistrationShapes(); });
    uht::test::Run("RegistrationMadeBefore", [] { RegistrationMadeBefore(); });
    uht::test::Run("RegistrationSlotBackToBack", [] { RegistrationSlotBackToBack(); });
    uht::test::Run("RegistrationNextLoadEarly", [] { RegistrationNextLoadEarly(); });
    uht::test::Run("RegistrationLateLoadIndirect", [] { RegistrationLateLoadIndirect(); });
    uht::test::Run("RegistrationTwoLoadsInside", [] { RegistrationTwoLoadsInside(); });
    uht::test::Run("ListingWriterSite", [] { ListingWriterSite(); });
    uht::test::Run("RegistryWindows", [] { RegistryWindows(); });
    uht::test::Run("SetterRebuildBytes", [] { SetterRebuildBytes(); });
    uht::test::Run("Getters", [] { Getters(); });
    uht::test::Run("ObjectLastWrappers", [] { ObjectLastWrappers(); });
    uht::test::Run("HeadTurn", [] { HeadTurn(); });
    uht::test::Run("Paths", [] { Paths(); });
    uht::test::Run("Profiles", [] { Profiles(); });
    uht::test::Run("BundledProfiles", [] { BundledProfiles(); });
    uht::test::Run("Frame", [] { Frame(); });
    uht::test::Run("Rtti", [] { Rtti(); });
    uht::test::Run("DiscoverWhole", [] { DiscoverWhole(); });
    uht::test::Run("DiscoverMissing", [] { DiscoverMissing(); });
#ifdef UHT_PRERELEASE_PROFILES_DIR
    uht::test::Run("PrereleaseTests", [] { PrereleaseTests(); });
#endif
    return uht::test::Tally();
}
