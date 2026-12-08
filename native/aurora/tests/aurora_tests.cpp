// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <Windows.h>

#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <string>
#include <vector>

#include "check.h"
#include "code.h"
#include "discover.h"
#include "profile.h"

using namespace uht::aurora;
namespace code = ::uht::lionhead::code;
using uht::test::Near;
using uht::test::Throws;

namespace {

// A made-up image: code at kText, strings at kRdata, assembled by hand.
constexpr std::uintptr_t kBase = 0x400000, kText = 0x401000, kRdata = 0x402000, kData = 0x403000, kEnd = 0x404000;

struct Built {
    std::vector<std::uint8_t> bytes = std::vector<std::uint8_t>(kEnd - kBase, 0xCC);
    std::uintptr_t text = kText, rdata = kRdata;

    void Byte(std::uint8_t b) { bytes[text++ - kBase] = b; }
    void Dword(std::uint32_t v) {
        for (int i = 0; i < 4; ++i) Byte(static_cast<std::uint8_t>(v >> (8 * i)));
    }
    std::uintptr_t String(const char* s) {
        const std::uintptr_t at = rdata;
        for (const char* p = s; *p; ++p) bytes[rdata++ - kBase] = static_cast<std::uint8_t>(*p);
        bytes[rdata++ - kBase] = 0;
        return at;
    }
    void Push(std::uint32_t v) {
        Byte(0x68);
        Dword(v);
    }
    void PushEsi() { Byte(0x56); }
    void Call(std::uintptr_t target) {
        Byte(0xE8);
        Dword(static_cast<std::uint32_t>(target - (text + 4)));
    }
    std::uintptr_t Here() const { return text; }

    code::Code Read() {
        code::SetCopyOffset(static_cast<std::intptr_t>(reinterpret_cast<std::uintptr_t>(bytes.data()) - kBase));
        code::Image im;
        im.base = kBase;
        im.text = {kText, kRdata};
        im.rdata = {kRdata, kData};
        im.data = {kData, kEnd};
        return code::Code(im);
    }
};

// tolua++'s pattern: a module begun by name, its functions registered as
// `push wrapper; push "name"; push L; call tolua_function`, then the next
// module begun.
void AModulesFunctionsAreReadUpToTheNextModule() {
    Built b;
    const std::uintptr_t beginModule = 0x401800, function = 0x401810, variable = 0x401820;
    const std::uintptr_t camera = b.String("CAurCamera"), other = b.String("COther"), getPosition = b.String("GetPosition"),
                         getViewAngle = b.String("GetViewAngle"), mapFromScreen = b.String("MapFromScreen"), field = b.String("m_fField");
    // A wrapper that calls the camera's vtable slot 0x64.
    const std::uintptr_t wrapper = 0x401900;
    const auto at = [&b](std::uintptr_t where, std::initializer_list<std::uint8_t> code) {
        const std::uintptr_t was = b.text;
        b.text = where;
        for (const std::uint8_t x : code) b.Byte(x);
        b.text = was;
    };
    at(wrapper, {
                    0x8B, 0x07,        // mov eax, [edi]
                    0x8B, 0xCF,        // mov ecx, edi
                    0x8B, 0x50, 0x64,  // mov edx, [eax + 0x64]
                    0xFF, 0xD2,        // call edx
                    0xC3,              // ret
                });
    for (const std::uintptr_t f : {beginModule, function, variable}) at(f, {0xC3});
    b.Push(static_cast<std::uint32_t>(camera));
    b.PushEsi();
    b.Call(beginModule);
    const auto reg = [&](std::uintptr_t fn, std::uintptr_t name, std::uintptr_t through) {
        b.Push(static_cast<std::uint32_t>(fn));
        b.Push(static_cast<std::uint32_t>(name));
        b.PushEsi();
        b.Call(through);
    };
    reg(0x401A00, getPosition, function);
    reg(0x401A10, field, variable);
    reg(0x401A20, mapFromScreen, function);
    reg(0x401A30, mapFromScreen, function);
    reg(wrapper, getViewAngle, function);
    b.Push(static_cast<std::uint32_t>(other));
    b.PushEsi();
    b.Call(beginModule);
    reg(0x401A40, getPosition, function);
    b.Byte(0xC3);
    const code::Code c = b.Read();
    const found::Module m = found::Registrations(c, "CAurCamera", "GetViewAngle");
    CHECK(m.size() == 4);
    CHECK(m.count("GetPosition") && m.at("GetPosition") == 0x401A00);
    CHECK(m.count("MapFromScreen") && m.at("MapFromScreen") == 0x401A20);
    CHECK(m.count("MapFromScreen#2") && m.at("MapFromScreen#2") == 0x401A30);
    CHECK(!m.count("m_fField"));
    CHECK(m.count("GetViewAngle") && found::SlotOf(c, m.at("GetViewAngle"), "GetViewAngle") == 0x64);
    CHECK(Throws([&] { found::Registrations(c, "CAurCamera", "SetFollow"); }));
    CHECK(Throws([&] { found::SlotOf(c, 0x401A00, "nothing"); }));
}

// Each overload of a name is kept, numbered in the order registered.
void EachOverloadIsKept() {
    Built b;
    const std::uintptr_t beginModule = 0x401800, function = 0x401810;
    const std::uintptr_t camera = b.String("CAurCamera"), getViewAngle = b.String("GetViewAngle"), mapFromScreen = b.String("MapFromScreen");
    for (const std::uintptr_t f : {beginModule, function}) b.bytes[f - kBase] = 0xC3;
    b.Push(static_cast<std::uint32_t>(camera));
    b.PushEsi();
    b.Call(beginModule);
    std::uint32_t wrapper = 0x401A00;
    for (const std::uintptr_t name : {mapFromScreen, mapFromScreen, mapFromScreen, getViewAngle}) {
        b.Push(wrapper++);
        b.Push(static_cast<std::uint32_t>(name));
        b.PushEsi();
        b.Call(function);
    }
    b.Byte(0xC3);
    const code::Code c = b.Read();
    const found::Module m = found::Registrations(c, "CAurCamera", "GetViewAngle");
    CHECK(m.size() == 4 && m.count("MapFromScreen") && m.count("MapFromScreen#2") && m.count("MapFromScreen#3"));
}

// What a function pops is read off its first return, through jumps.
void WhatAFunctionPopsIsReadOffItsReturn() {
    Built b;
    const auto at = [&b](std::uintptr_t where, std::initializer_list<std::uint8_t> code) {
        for (const std::uint8_t x : code) b.bytes[where++ - kBase] = x;
    };
    at(0x401000, {
                     0x8B, 0xC1,        // mov eax, ecx
                     0xC2, 0x08, 0x00,  // ret 8
                 });
    at(0x401010, {
                     0x8B, 0x49, 0x10,              // mov ecx, [ecx + 0x10]
                     0xE9, 0x08, 0x00, 0x00, 0x00,  // jmp 0x401020
                 });
    at(0x401020, {
                     0x33, 0xC0,  // xor eax, eax
                     0xC3,        // ret
                 });
    at(0x401030, {
                     0x90,  // nop
                     0x90,  // nop, then padding
                 });
    b.Read();
    CHECK(found::PopsOf(0x401000) == 2);
    CHECK(found::PopsOf(0x401010) == 0);
    CHECK(found::PopsOf(0x401030) == -1);
}

const char* const kHead = "schema = 1\n[game]\nname = \"x\"\nexe = \"x.exe\"\nengine = \"aurora\"\nanticheat = []\n";

void TheProfileReadsFirstPersonAndTheLeansStandoff() {
    const profile::Profile p = profile::Parse(std::string(kHead) +
                                                  "[first_person]\neye_offset_m = [0, 0.1, 0.2]\nfov = 70\nnear_clip_m = 0.04\nhide_parts = [\"head_g\", \"neck_g\"]\nface_view = true\ncamera_mode = 2\n"
                                                  "[hotkeys]\nfirst_person = \"F9\"\n[collision]\nradius_cm = 20\n",
                                              "x.toml");
    CHECK(p.firstPerson && Near(p.firstPerson->eyeOffsetM[2], 0.2) && Near(p.firstPerson->fov, 70) && Near(p.firstPerson->nearClipM, 0.04));
    CHECK((p.firstPerson && p.firstPerson->hideParts == std::vector<std::string>{"head_g", "neck_g"}));
    CHECK(p.firstPerson && p.firstPerson->key == "F9");
    CHECK(p.firstPerson && p.firstPerson->faceView);
    CHECK(p.firstPerson && p.firstPerson->cameraMode == 2);
    CHECK(p.collision.enabled && Near(p.collision.radiusCm, 20));
    const profile::Profile bare = profile::Parse(std::string(kHead) + "[first_person]\neye_offset_m = [0, 0, 0]\n[hotkeys]\nfirst_person = \"F9\"\n", "x.toml");
    CHECK(bare.firstPerson && bare.firstPerson->hideParts.empty() && !bare.firstPerson->faceView && !bare.firstPerson->cameraMode);
}

void TheProfileRefusesWhatItCannotRead() {
    CHECK(Throws([] { profile::Parse(std::string(kHead) + "[[gate]]\nkind = \"while_true\"\npath = \"a.b\"\n", "x.toml"); }));
    CHECK(Throws([] { profile::Parse(std::string(kHead) + "[game2]\n", "x.toml"); }));
    CHECK(Throws([] { profile::Parse(std::string(kHead) + "[first_person]\nface_view = 1\n", "x.toml"); }));
    CHECK(Throws([] { profile::Parse(std::string(kHead) + "[hotkeys]\nfirst_person = \"F9\"\n", "x.toml"); }));
    CHECK(Throws([] { profile::Parse(std::string(kHead) + "[first_person]\neye_offset_m = [0, 2, 0]\n", "x.toml"); }));
    CHECK(Throws([] { profile::Parse(std::string(kHead) + "[first_person]\nnear_clip_m = 0\n", "x.toml"); }));
    CHECK(Throws([] { profile::Parse(std::string(kHead) + "[first_person]\nfov = 180\n", "x.toml"); }));
    CHECK(Throws([] { profile::Parse(std::string(kHead) + "[first_person]\ncamera_mode = 3\n", "x.toml"); }));
    CHECK(Throws([] { profile::Parse(std::string(kHead) + "[first_person]\ncamera_mode = 1.5\n", "x.toml"); }));
    CHECK(Throws([] { profile::Parse(std::string(kHead) + "[[follow]]\ncomponent = \"Torch\"\n", "x.toml"); }));
    CHECK(Throws([] { profile::Parse(std::string(kHead) + "[ads]\naiming = \"aim\"\n", "x.toml"); }));
}

void TheProfileReadsKeepGameFov() {
    const profile::Profile p = profile::Parse(std::string(kHead) + "[view]\nkeep_game_fov = \"the map view is drawn at a fixed FOV\"\n", "x.toml");
    CHECK(p.keepGameFov == "the map view is drawn at a fixed FOV");
}

}  // namespace

// A tolua++ constant's registration as LuaInt reads it: the number is loaded
// (fldz, fld1 or fld qword [address]) and stored as the double argument, then
// the name and the Lua state are pushed and the registrar called.
void ALuaConstantIsReadOffItsRegistration() {
    Built b;
    const std::uintptr_t constant = 0x401800, other = 0x401810;
    for (const std::uintptr_t f : {constant, other}) b.bytes[f - kBase] = 0xC3;
    const std::uintptr_t none = b.String("CST_NONE"), standard = b.String("CST_STANDARD"), three = b.String("CST_THREE"),
                         elsewhere = b.String("CST_ELSEWHERE"), half = b.String("CST_HALF"), twice = b.String("CST_TWICE");
    b.bytes[b.rdata++ - kBase] = 0x40;  // the last byte of a double packed before the name
    const std::uintptr_t packed = b.String("CST_PACKED");
    const std::uintptr_t threeValue = 0x402800, halfValue = 0x402808;
    const double values[] = {3.0, 0.5};
    std::memcpy(&b.bytes[threeValue - kBase], &values[0], 8);
    std::memcpy(&b.bytes[halfValue - kBase], &values[1], 8);
    b.text = 0x401900;
    const auto store = [&] {
        for (const int x : {0x83, 0xC4, 0x08}) b.Byte(static_cast<std::uint8_t>(x));  // add esp, 8
        for (const int x : {0xDD, 0x1C, 0x24}) b.Byte(static_cast<std::uint8_t>(x));  // fstp qword [esp]
    };
    const auto reg = [&](std::uintptr_t name, std::uintptr_t through) {
        b.Push(static_cast<std::uint32_t>(name));
        b.PushEsi();
        b.Call(through);
    };
    const auto fldAt = [&](std::uintptr_t at) {
        b.Byte(0xDD);
        b.Byte(0x05);
        b.Dword(static_cast<std::uint32_t>(at));
    };
    const auto fldz = [&] { b.Byte(0xD9); b.Byte(0xEE); };
    const auto fld1 = [&] { b.Byte(0xD9); b.Byte(0xE8); };
    fldz();
    store();
    reg(none, constant);
    fld1();
    store();
    reg(standard, constant);
    fldAt(threeValue);
    store();
    reg(three, constant);
    fld1();
    store();
    reg(elsewhere, other);
    fldAt(halfValue);
    store();
    reg(half, constant);
    fldz();
    store();
    reg(twice, constant);
    fld1();
    store();
    reg(twice, constant);
    fld1();
    store();
    reg(packed, constant);
    b.Byte(0xC3);
    const code::Code c = b.Read();
    std::uintptr_t registrar = 0;
    CHECK(found::LuaInt(c, "CST_NONE", registrar) == 0);
    CHECK(registrar == constant);
    CHECK(found::LuaInt(c, "CST_STANDARD", registrar) == 1);
    CHECK(found::LuaInt(c, "CST_THREE", registrar) == 3);
    CHECK(Throws([&] { found::LuaInt(c, "CST_ELSEWHERE", registrar); }));
    CHECK(Throws([&] { found::LuaInt(c, "CST_HALF", registrar); }));
    CHECK(Throws([&] { found::LuaInt(c, "CST_TWICE", registrar); }));
    CHECK(Throws([&] { found::LuaInt(c, "CST_MISSING", registrar); }));
    CHECK(found::LuaInt(c, "CST_PACKED", registrar) == 1);
}

#ifdef UHT_PRERELEASE_PROFILES_DIR
#include "aurora_tests.prerelease.inc"
#endif

int main() {
    uht::test::Run("AModulesFunctionsAreReadUpToTheNextModule", [] { AModulesFunctionsAreReadUpToTheNextModule(); });
    uht::test::Run("ALuaConstantIsReadOffItsRegistration", [] { ALuaConstantIsReadOffItsRegistration(); });
    uht::test::Run("EachOverloadIsKept", [] { EachOverloadIsKept(); });
    uht::test::Run("WhatAFunctionPopsIsReadOffItsReturn", [] { WhatAFunctionPopsIsReadOffItsReturn(); });
    uht::test::Run("TheProfileReadsFirstPersonAndTheLeansStandoff", [] { TheProfileReadsFirstPersonAndTheLeansStandoff(); });
    uht::test::Run("TheProfileRefusesWhatItCannotRead", [] { TheProfileRefusesWhatItCannotRead(); });
    uht::test::Run("TheProfileReadsKeepGameFov", [] { TheProfileReadsKeepGameFov(); });
#ifdef UHT_PRERELEASE_PROFILES_DIR
    uht::test::Run("PrereleaseTests", [] { PrereleaseTests(); });
#endif
    return uht::test::Tally();
}
