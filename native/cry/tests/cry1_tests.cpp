// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// CryEngine 1 discovery on synthetic 32-bit modules written by hand from what
// each finder reads, the frame conversion and the shipped profile.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <stdexcept>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include <Windows.h>

#include "check.h"
#include "cry1_discovery.h"
#include "cry1_frame.h"
#include "cry1_weapon.h"
#include "cry_profile.h"
#include <cameraunlock/memory/process_memory.h>

namespace {

using namespace uht;
using test::Near;

class Image final : public cameraunlock::memory::Memory {
public:
    static constexpr std::uintptr_t kBase = 0x36500000;
    static constexpr std::size_t kCode = 0x2000, kConst = 0x1000;

    Image() : bytes_(kCode + kConst, 0xCC) {
        module.base = kBase;
        module.end = kBase + bytes_.size();
        module.code.push_back({kBase, kBase + kCode});
        module.readonly.push_back({kBase + kCode, kBase + kCode + kConst});
        code_ = kBase + 0x10;
        const_ = kBase + kCode;
    }
    bool Read(std::uintptr_t addr, void* out, std::size_t size) const override {
        if (addr < kBase || addr + size > kBase + bytes_.size()) return false;
        std::memcpy(out, bytes_.data() + (addr - kBase), size);
        return true;
    }
    std::uintptr_t Code(const std::vector<std::uint8_t>& b) {
        const std::uintptr_t at = code_;
        std::memcpy(bytes_.data() + (at - kBase), b.data(), b.size());
        code_ += (b.size() + 15) & ~std::size_t{15};
        return at;
    }
    std::uintptr_t Const(const std::vector<std::uint8_t>& b) {
        const std::uintptr_t at = const_;
        std::memcpy(bytes_.data() + (at - kBase), b.data(), b.size());
        const_ += (b.size() + 3) & ~std::size_t{3};
        return at;
    }
    std::uintptr_t String(const std::string& s) {
        std::vector<std::uint8_t> b(s.begin(), s.end());
        b.push_back(0);
        // A NUL before it, as a string table has.
        Const({0, 0, 0, 0});
        return Const(b);
    }
    cameraunlock::memory::ModuleMap module;

private:
    std::vector<std::uint8_t> bytes_;
    std::uintptr_t code_ = 0, const_ = 0;
};

std::vector<std::uint8_t> Le(std::uint32_t v) {
    return {static_cast<std::uint8_t>(v), static_cast<std::uint8_t>(v >> 8), static_cast<std::uint8_t>(v >> 16),
            static_cast<std::uint8_t>(v >> 24)};
}
std::vector<std::uint8_t> Cat(std::initializer_list<std::vector<std::uint8_t>> parts) {
    std::vector<std::uint8_t> out;
    for (const auto& p : parts) out.insert(out.end(), p.begin(), p.end());
    return out;
}

constexpr std::uint32_t kCamera = 0x24A8;

// A CSystem's vtable and the functions in it, written by hand from what
// FindSystem reads; the shape was seen in Far Cry's CrySystem.dll. RenderBegin,
// Render (takes the view camera and reads its x at once), RenderEnd (takes it
// later, past a return), a getter, then SetViewCamera and GetViewCamera.
struct SystemImage {
    Image img;
    std::uintptr_t vtable = 0, render = 0;
    explicit SystemImage(bool twoRenders = false) {
        const std::uintptr_t begin = img.Code({0xC3});     // ret
        render = img.Code(Cat({{0x8D, 0x8E}, Le(kCamera),  // lea ecx, [esi+camera]
                               {0xD9, 0x01},               // fld dword [ecx]
                               {0xC3}}));                  // ret
        // A return comes before its use of the camera: a straight read must
        // stop at the return.
        const std::uintptr_t end = twoRenders ? img.Code(Cat({{0x8D, 0x8E}, Le(kCamera),  // lea ecx, [esi+camera]
                                                              {0xD9, 0x01},               // fld dword [ecx]
                                                              {0xC3}}))                   // ret
                                              : img.Code(Cat({{0xC3},                     // ret
                                                              {0x8D, 0x8E}, Le(kCamera),  // lea ecx, [esi+camera]
                                                              {0xD9, 0x01},               // fld dword [ecx]
                                                              {0xC3}}));                  // ret
        const std::uintptr_t getter = img.Code(Cat({{0x8B, 0x81}, Le(0x2C10),  // mov eax, [ecx+0x2C10]
                                                    {0xC3}}));                 // ret
        const std::uintptr_t setCam = img.Code(Cat({{0x81, 0xC1}, Le(kCamera),  // add ecx, camera
                                                    {0xE9}, Le(0x100)}));       // jmp +0x100
        const std::uintptr_t getCam = img.Code(Cat({{0x8D, 0x81}, Le(kCamera),  // lea eax, [ecx+camera]
                                                    {0xC3}}));                  // ret
        vtable = img.Const(Cat({Le(begin), Le(render), Le(end), Le(getter), Le(setCam), Le(getCam)}));
        // The constructor stores it, and another vtable far below.
        img.Code(Cat({{0xC7, 0x06}, Le(static_cast<std::uint32_t>(vtable)),  // mov dword [esi], the vtable
                      {0xC7, 0x06}, Le(Image::kBase + 0x10),                 // mov dword [esi], another
                      {0xC3}}));                                             // ret
    }
};

void SystemTests() {
    {
        SystemImage s;
        const auto f = cry1::FindSystem(s.img, s.img.module);
        CHECK(f.value.has_value());
        if (f.value) {
            CHECK(f.value->vtable == s.vtable);
            CHECK(f.value->cameraOffset == kCamera);
            CHECK(f.value->setViewCameraSlot == 0x10);
            CHECK(f.value->renderSlot == 4);
            CHECK(f.value->render == s.render);
            CHECK(f.value->getterFields.size() == 1 && f.value->getterFields[0] == 0x2C10);
        }
    }
    {
        // Two slots that read the camera straight away: refused, not guessed at.
        SystemImage s(true);
        const auto f = cry1::FindSystem(s.img, s.img.module);
        CHECK(!f.value.has_value());
        CHECK(f.why.find("not one") != std::string::npos);
    }
    {
        Image empty;
        CHECK(!cry1::FindSystem(empty, empty.module).value);
    }
}

void GameTests() {
    Image img;
    // A script binding that names itself and then asks its IGame, written by
    // hand from what FindGameSlots reads: the IGame is at +0x10 of the binding,
    // as seen in Far Cry 1.4's CryGame.dll.
    const auto binding = [&](const char* name, std::uint32_t slot) {
        const std::uintptr_t str = img.String(name);
        img.Code(Cat({{0x68}, Le(static_cast<std::uint32_t>(str)),  // push the binding's name
                      {0x8B, 0x4B, 0x10},                           // mov ecx, [ebx+0x10]
                      {0xFF, 0x90}, Le(slot),                       // call [eax+slot]
                      {0xC3}}));                                    // ret
    };
    binding("CScriptObjectGame::IsInMenu", 0xF4);
    binding("CScriptObjectGame::IsMultiplayer", 0xE4);
    const auto f = cry1::FindGameSlots(img, img.module);
    CHECK(f.value.has_value());
    if (f.value) {
        CHECK(f.value->isInMenu == 0xF4);
        CHECK(f.value->isMultiplayer == 0xE4);
    }
    Image missing;
    CHECK(!cry1::FindGameSlots(missing, missing.module).value);
}

void ScriptTests() {
    Image img;
    const std::uintptr_t str = img.String("__script_buffer__");
    const std::uintptr_t fn = img.Code(Cat({{0xC2, 0x04, 0x00, 0x56, 0x68}, Le(static_cast<std::uint32_t>(str)), {0xC2, 0x08, 0x00}})) + 3;
    const auto f = cry1::FindScript(img, img.module);
    CHECK(f.value && f.value->executeBuffer == fn);

    Image bad;
    const std::uintptr_t s2 = bad.String("__script_buffer__");
    bad.Code(Cat({{0x90, 0x90, 0x90, 0x57, 0x68}, Le(static_cast<std::uint32_t>(s2))}));
    CHECK(!cry1::FindScript(bad, bad.module).value);
}

// System:RayWorldIntersection filling its table of a hit, written by hand from
// what FindRayHit reads; the order was seen in Far Cry 1.4's CrySystem.dll.
// "pos" named, the register holding the hit's normal pushed and then a push
// from memory before "normal" is named, the distance loaded through that
// register and another register pushed before "dist" is named.
// fldModrm and fldDisp make the distance's load: 0x47, 0xE0 is fld [edi-0x20].
std::vector<std::uint8_t> RayHitCode(std::uintptr_t pos, std::uintptr_t normal, std::uintptr_t dist, bool pushEdi,
                                     std::uint8_t fldModrm = 0x47, std::uint8_t fldDisp = 0xE0) {
    return Cat({{0x68}, Le(static_cast<std::uint32_t>(pos)),         // push "pos"
                {static_cast<std::uint8_t>(pushEdi ? 0x57 : 0x90)},  // push edi, or a nop
                {0xFF, 0x75, 0xE8},                                  // push dword [ebp-0x18]
                {0x68}, Le(static_cast<std::uint32_t>(normal)),      // push "normal"
                {0xD9, fldModrm, fldDisp},                           // fld dword [edi-0x20]
                {0x50},                                              // push eax
                {0x68}, Le(static_cast<std::uint32_t>(dist)),        // push "dist"
                {0xC3}});                                            // ret
}

void RayHitTests() {
    Image img;
    const std::uintptr_t pos = img.String("pos"), normal = img.String("normal"), dist = img.String("dist");
    img.Code(RayHitCode(pos, normal, dist, true));
    const auto f = cry1::FindRayHit(img, img.module);
    CHECK(f.value && f.value->normal == 0x20);
    // With no register pushed for the normal, nothing says where it is.
    Image none;
    const std::uintptr_t pos2 = none.String("pos"), normal2 = none.String("normal"), dist2 = none.String("dist");
    none.Code(RayHitCode(pos2, normal2, dist2, false));
    CHECK(!cry1::FindRayHit(none, none.module).value);
    // Two bindings that both read a normal are not one answer.
    Image twice;
    const std::uintptr_t pos3 = twice.String("pos"), normal3 = twice.String("normal"), dist3 = twice.String("dist");
    twice.Code(RayHitCode(pos3, normal3, dist3, true));
    twice.Code(RayHitCode(pos3, normal3, dist3, true));
    CHECK(!cry1::FindRayHit(twice, twice.module).value);
    // The distance read through another register (fld [esi-0x20]) is not the
    // normal's hit.
    Image otherReg;
    const std::uintptr_t pos4 = otherReg.String("pos"), normal4 = otherReg.String("normal"), dist4 = otherReg.String("dist");
    otherReg.Code(RayHitCode(pos4, normal4, dist4, true, 0x46, 0xE0));
    CHECK(!cry1::FindRayHit(otherReg, otherReg.module).value);
    // Nor a distance further than a hit's 0x40 bytes before the normal
    // (fld [edi-0x44]).
    Image distant;
    const std::uintptr_t pos5 = distant.String("pos"), normal5 = distant.String("normal"), dist5 = distant.String("dist");
    distant.Code(RayHitCode(pos5, normal5, dist5, true, 0x47, 0xBC));
    CHECK(!cry1::FindRayHit(distant, distant.module).value);
}

void PhysicsTests() {
    Image img;
    const std::uintptr_t str = img.String("CScriptObjectSystem::RayTraceCheck");
    const std::uintptr_t fmt = img.String("%s: %d arguments passed, 4 expected");
    // Written by hand from what FindPhysics reads. A store and a load sit
    // between the push of the flags and the push of the object types, which
    // Far Cry 1.4's CrySystem.dll was seen to have there.
    img.Code(Cat({{0x68}, Le(static_cast<std::uint32_t>(str)),  // push the binding's name
                  {0x68}, Le(static_cast<std::uint32_t>(fmt)),  // push the format
                  {0x6A, 0x00},                                 // push 0
                  {0x53},                                       // push ebx
                  {0x6A, 0x4F},                                 // push 0x4F
                  {0xD9, 0x55, 0xD4},                           // fst dword [ebp-0x2C]
                  {0x8B, 0x07},                                 // mov eax, [edi]
                  {0x68, 0x01, 0x01, 0x00, 0x00},               // push 0x101
                  {0x8D, 0x55, 0xE0},                           // lea edx, [ebp-0x20]
                  {0xFF, 0x50, 0x68},                           // call [eax+0x68]
                  {0xC3}}));                                    // ret
    // A push between the flags and the objtypes means the imm8 was not the flags.
    Image other;
    const std::uintptr_t str2 = other.String("CScriptObjectSystem::RayTraceCheck");
    other.Code(Cat({{0x68}, Le(static_cast<std::uint32_t>(str2)),  // push the binding's name
                    {0x6A, 0x4F},                    // push 0x4f
                    {0x52},                          // push edx
                    {0x68, 0x01, 0x01, 0x00, 0x00},  // push 0x101
                    {0xFF, 0x50, 0x68},              // call [eax+0x68]
                    {0xC3}}));                       // ret
    CHECK(!cry1::FindPhysics(other, other.module).value);
    const auto f = cry1::FindPhysics(img, img.module);
    CHECK(f.value.has_value());
    if (f.value) {
        CHECK(f.value->rayWorldIntersectionSlot == 0x68);
        CHECK(f.value->objectTypes == 0x101);
        CHECK(f.value->flags == 0x4F);
    }
}

void ConsoleTests() {
    // Game:GetVariable, written by hand from what FindConsole reads; the order
    // was seen in Far Cry 1.4's CryGame.dll. A frame, another call, the console
    // asked of the system and the variable of the console last before the
    // unknown-name error, then the variable's type counted down to a value
    // getter for each type, the last branch in its long form.
    const char* error = "GetVariable invalid variable name \"%s\": no such variable found";
    const auto build = [&](Image& img, bool typeSwitch) {
        const std::uint32_t str = static_cast<std::uint32_t>(img.String(error));
        img.Code(Cat({{0x55},                                                 // push ebp
                      {0x8B, 0xEC},                                           // mov ebp, esp
                      {0xFF, 0x50, 0x24},                                     // call [eax+0x24]
                      {0xFF, 0x52, 0x60},                                     // call [edx+0x60]
                      {0xFF, 0x52, 0x50},                                     // call [edx+0x50]
                      {0x68}, Le(str),                                        // push the error's text
                      {0xFF, 0x52, 0x30},                                     // call [edx+0x30]
                      {static_cast<std::uint8_t>(typeSwitch ? 0x48 : 0x90)},  // dec eax, or a nop
                      {0x74, 0x12},                                           // je int
                      {0x48},                                                 // dec eax
                      {0x74, 0x0B},                                           // je float
                      {0x48},                                                 // dec eax
                      {0x0F, 0x85, 0x0B, 0x00, 0x00, 0x00},                   // jne done
                      {0xFF, 0x52, 0x0C},                                     // call [edx+0x0C]
                      {0xC3},                                                 // ret
                      {0xFF, 0x52, 0x08},                                     // float: call [edx+0x08]
                      {0xC3},                                                 // ret
                      {0xFF, 0x52, 0x04},                                     // int: call [edx+0x04]
                      {0xC3}}));                                              // done: ret
    };
    Image img;
    build(img, true);
    const auto c = cry1::FindConsole(img, img.module);
    CHECK(c.value.has_value());
    if (!c.value) std::printf("FindConsole: %s\n", c.why.c_str());
    if (c.value) {
        CHECK(c.value->systemConsoleSlot == 0x60);
        CHECK(c.value->getCVarSlot == 0x50);
        CHECK(c.value->typeSlot == 0x30);
        CHECK(c.value->intSlot == 0x04);
        CHECK(c.value->floatSlot == 0x08);
        CHECK(c.value->stringSlot == 0x0C);
    }
    // Without the switch on the type there is no telling the getters apart.
    Image bad;
    build(bad, false);
    CHECK(!cry1::FindConsole(bad, bad.module).value);
    Image missing;
    CHECK(!cry1::FindConsole(missing, missing.module).value);
}

void FlashlightTests() {
    // CPlayer::ProceedFLight from the push of its own name, written by hand
    // from what FindFlashlight reads; the order was seen in Far Cry 1.4's
    // CryGame.dll. The projector's angles are added to edi, the 3D engine is
    // asked of the system, and the light is pushed from the player last before
    // the 3D engine's call through edx. A call through edx after a push from
    // the player's first bytes, a call at another slot and a small add to edi
    // come first. lightPush is the ModRM of the light's push, 0xB3 for
    // push dword [ebx+disp32]. Returns where the 3D engine's call returns to.
    const auto build = [](Image& img, std::uint8_t lightPush) {
        const std::uint32_t str = static_cast<std::uint32_t>(img.String("CPlayer::ProceedFLight"));
        std::vector<std::uint8_t> code = Cat({{0x68}, Le(str),                            // push the function's name
                                              {0xFF, 0x73, 0x08},                         // push dword [ebx+0x08]
                                              {0xFF, 0x92, 0x40, 0x01, 0x00, 0x00},       // call [edx+0x140]
                                              {0xFF, 0x50, 0x08},                         // call [eax+0x08]
                                              {0x83, 0xC7, 0x08},                         // add edi, 8
                                              {0x81, 0xC7, 0x58, 0x01, 0x00, 0x00},       // add edi, 0x158
                                              {0xFF, 0x50, 0x68},                         // call [eax+0x68]
                                              {0xFF, lightPush, 0x44, 0x04, 0x00, 0x00},  // push dword [ebx+0x444]
                                              {0xFF, 0x92, 0x50, 0x01, 0x00, 0x00}});     // call [edx+0x150]
        const std::size_t returnAt = code.size();
        code.push_back(0xC3);  // ret
        return img.Code(code) + returnAt;
    };
    Image img;
    const std::uintptr_t returnsTo = build(img, 0xB3);
    const auto f = cry1::FindFlashlight(img, img.module);
    CHECK(f.value.has_value());
    if (!f.value) std::printf("FindFlashlight: %s\n", f.why.c_str());
    if (f.value) {
        CHECK(f.value->system3DEngineSlot == 0x68);
        CHECK(f.value->addLightSlot == 0x150);
        CHECK(f.value->projectorAngles == 0x158);
        CHECK(f.value->addLightReturn == returnsTo);
    }
    // With the light's push gone there is no telling the 3D engine call apart.
    Image bad;
    build(bad, 0xB0);  // push dword [eax+disp32]
    CHECK(!cry1::FindFlashlight(bad, bad.module).value);
}

void EntitySlotsTests() {
    // Sites written by hand from what FindEntitySlots reads: a and b ask the
    // system for its entity system (`call [reg+0x84]`) and look an entity up by
    // a 16-bit id; c pushes a 32-bit value, which is not counted. Far Cry 1.4's
    // CryGame.dll was seen to look entities up both ways.
    const std::vector<std::uint8_t> a = Cat({{0xFF, 0x90, 0x84, 0x00, 0x00, 0x00},  // call [eax+0x84]
                                             {0x0F, 0xB7, 0x53, 0x0A},              // movzx edx, word [ebx+0x0A]
                                             {0x8B, 0xC8},                          // mov ecx, eax
                                             {0xFF, 0x50, 0x18},                    // call [eax+0x18]
                                             {0x8B, 0xF8}});                        // mov edi, eax
    const std::vector<std::uint8_t> b = Cat({{0xFF, 0x92, 0x84, 0x00, 0x00, 0x00},  // call [edx+0x84]
                                             {0x66, 0x8B, 0x46, 0x06},              // mov ax, [esi+0x06]
                                             {0x8B, 0xCF},                          // mov ecx, edi
                                             {0xFF, 0x52, 0x18},                    // call [edx+0x18]
                                             {0x3B, 0xC3}});                        // cmp eax, ebx
    const std::vector<std::uint8_t> c = Cat({{0xFF, 0x90, 0x84, 0x00, 0x00, 0x00},  // call [eax+0x84]
                                             {0x8B, 0xC8},                          // mov ecx, eax
                                             {0xFF, 0x75, 0x0C},                    // push dword [ebp+0x0C]
                                             {0xFF, 0x52, 0x18},                    // call [edx+0x18]
                                             {0x8B, 0xD8}});                        // mov ebx, eax
    const auto join = [](std::initializer_list<const std::vector<std::uint8_t>*> parts) {
        std::vector<std::uint8_t> out;
        for (const auto* p : parts) {
            out.insert(out.end(), p->begin(), p->end());
            out.push_back(0xC3);
        }
        return out;
    };
    {
        Image img;
        img.Code(join({&a, &b, &a, &c}));
        const auto e = cry1::FindEntitySlots(img, img.module);
        CHECK(e.value && e.value->IdCallAfter(0x84) == 0x18u && e.value->idCalls.size() == 1);
        if (!e.value) std::printf("FindEntitySlots: %s\n", e.why.c_str());
    }
    {
        // Two sites are not enough.
        Image img;
        img.Code(join({&a, &b, &c}));
        CHECK(!cry1::FindEntitySlots(img, img.module).value);
    }
    {
        // A site calling another slot with an id makes the slot unsure.
        std::vector<std::uint8_t> other = a;
        other[other.size() - 3] = 0x1C;
        Image img;
        img.Code(join({&a, &b, &a, &other}));
        CHECK(!cry1::FindEntitySlots(img, img.module).value);
    }
    {
        // A call whose answer nobody reads is not a lookup.
        std::vector<std::uint8_t> unread = a;
        unread.resize(unread.size() - 2);
        Image img;
        img.Code(join({&unread, &unread, &unread}));
        CHECK(!cry1::FindEntitySlots(img, img.module).value);
    }
    Image missing;
    CHECK(!cry1::FindEntitySlots(missing, missing.module).value);
}

// The renderer's near pass from its GetCamera call to its SetCamera call, and
// IRenderer::SetCamera, written by hand from what FindNearPass reads; the
// shapes were seen in Far Cry 1.4's XRenderD3D9.dll. The camera asked for at
// slot 0x94, a 1 cm near and a 40 m far plane stored, the FOV loaded off the
// stack and scaled by a constant with a register load between the two, and the
// camera handed back at slot 0x90; SetCamera copying 16 dwords from the
// camera's +0x194 and multiplying its +0x30 by its +0x48, after a load that is
// divided.
// The fmul's constant is pointed at the image's own.
const std::vector<std::uint8_t> kNearSite = Cat({{0xFF, 0x90, 0x94, 0x00, 0x00, 0x00},              // call [eax+0x94]
                                                 {0xC7, 0x44, 0x24, 0x20, 0x0A, 0xD7, 0x23, 0x3C},  // mov dword [esp+0x20], 0.01f
                                                 {0xC7, 0x44, 0x24, 0x24, 0x00, 0x00, 0x20, 0x42},  // mov dword [esp+0x24], 40.0f
                                                 {0xD9, 0x44, 0x24, 0x10},                          // fld dword [esp+0x10]
                                                 {0x8B, 0x03},                                      // mov eax, [ebx]
                                                 {0xD8, 0x0D, 0x00, 0x00, 0x00, 0x00},              // fmul dword [the scale]
                                                 {0xFF, 0x90, 0x90, 0x00, 0x00, 0x00}});            // call [eax+0x90]
constexpr std::size_t kNearScaleAt = 30;  // the fmul's address operand
constexpr std::size_t kNearFarAt = 18;    // the 40 m far plane's immediate
const std::vector<std::uint8_t> kSetCamera = Cat({{0x8D, 0xB2, 0x94, 0x01, 0x00, 0x00},  // lea esi, [edx+0x194]
                                                  {0xB9, 0x10, 0x00, 0x00, 0x00},        // mov ecx, 0x10
                                                  {0xF3, 0xA5},                          // rep movsd
                                                  {0xD9, 0x42, 0x34},                    // fld dword [edx+0x34]
                                                  {0xD8, 0x72, 0x48},                    // fdiv dword [edx+0x48]
                                                  {0xD9, 0x42, 0x30},                    // fld dword [edx+0x30]
                                                  {0xD8, 0x4A, 0x48},                    // fmul dword [edx+0x48]
                                                  {0xC3}});                              // ret
constexpr std::size_t kSetCameraRepAt = 11;  // rep movsd

struct RendererImage {
    Image img;
    std::uintptr_t site = 0, setCamera = 0;
    RendererImage(std::vector<std::uint8_t> nearSite, const std::vector<std::uint8_t>& setCam, bool twoSites = false) {
        const float scale = 0.6666f;
        std::vector<std::uint8_t> s(4);
        std::memcpy(s.data(), &scale, 4);
        const std::uint32_t at = static_cast<std::uint32_t>(img.Const(s));
        std::memcpy(&nearSite[kNearScaleAt], &at, 4);
        nearSite.push_back(0xC3);
        site = img.Code(nearSite);
        if (twoSites) img.Code(nearSite);
        setCamera = img.Code(setCam);
        const std::uintptr_t getCamera = img.Code(Cat({{0x8D, 0x81}, Le(0x16D84), {0xC3}}));
        // A base class's pure entry beside the same GetCamera, then the renderer's own.
        const std::uintptr_t pure = img.Code({0x6A, 0x19, 0xC3});
        img.Const(Cat({Le(static_cast<std::uint32_t>(pure)), Le(static_cast<std::uint32_t>(getCamera))}));
        img.Const(Cat({Le(static_cast<std::uint32_t>(setCamera)), Le(static_cast<std::uint32_t>(getCamera))}));
    }
};

void NearPassTests() {
    {
        RendererImage r(kNearSite, kSetCamera);
        const auto f = cry1::FindNearPass(r.img, r.img.module);
        CHECK(f.value.has_value());
        if (!f.value) std::printf("FindNearPass: %s\n", f.why.c_str());
        if (f.value) {
            CHECK(f.value->getCameraSlot == 0x94 && f.value->setCameraSlot == 0x90);
            CHECK(f.value->setCamera == r.setCamera);
            CHECK(f.value->setCameraReturn == r.site + kNearSite.size());
            CHECK(Near(f.value->fovScale, 0.6666, 1e-6));
            CHECK(f.value->viewMatrix == 0x194 && f.value->fov == 0x30 && f.value->projRatio == 0x48);
        }
    }
    {
        // No far plane: not the near pass.
        std::vector<std::uint8_t> site = kNearSite;
        CHECK(site[kNearFarAt] == 0x00 && site[kNearFarAt + 2] == 0x20 && site[kNearFarAt + 3] == 0x42);
        site[kNearFarAt + 3] = 0x43;
        RendererImage r(site, kSetCamera);
        CHECK(!cry1::FindNearPass(r.img, r.img.module).value);
    }
    {
        RendererImage r(kNearSite, kSetCamera, true);
        CHECK(!cry1::FindNearPass(r.img, r.img.module).value);
    }
    {
        // A SetCamera that copies no view matrix is not taken.
        std::vector<std::uint8_t> set = kSetCamera;
        CHECK(set[kSetCameraRepAt] == 0xF3 && set[kSetCameraRepAt + 1] == 0xA5);
        set[kSetCameraRepAt] = set[kSetCameraRepAt + 1] = 0x90;
        RendererImage r(kNearSite, set);
        const auto f = cry1::FindNearPass(r.img, r.img.module);
        CHECK(!f.value && f.why.find("not one") != std::string::npos);
    }
}

// The shape CCamera::Update has: the viewport size stored from the stack, the
// angles loaded and one turned to radians, the place loaded and negated,
// with the test's own offsets and two pushes as decoys between the loads.
void CameraLayoutTests() {
    const auto build = [](Image& img, std::uint8_t angles, bool negate) {
        const float deg = static_cast<float>(3.14159265358979323846 / 180.0);
        std::vector<std::uint8_t> c(4);
        std::memcpy(c.data(), &deg, 4);
        const std::uint32_t at = static_cast<std::uint32_t>(img.Const(c));
        std::vector<std::uint8_t> place;
        for (const std::uint8_t d : {std::uint8_t{0x00}, std::uint8_t{0x04}, std::uint8_t{0x08}}) {
            place.insert(place.end(), {0xD9, 0x47, d});  // fld dword [edi+d]
            if (negate) place.insert(place.end(), {0xD9, 0xE0});  // fchs
        }
        img.Code(Cat({{0xDB, 0x84, 0x24}, Le(0x150),             // fild dword [esp+0x150]
                      {0xD9, 0x5F, 0x60},                       // fstp dword [edi+0x60]
                      {0xDB, 0x84, 0x24}, Le(0x154),             // fild dword [esp+0x154]
                      {0xD9, 0x5F, 0x64},                       // fstp dword [edi+0x64]
                      {0xD9, 0x47, angles},                      // fld dword [edi+angles]
                      {0x53},                                    // push ebx
                      {0xD9, 0x47, static_cast<std::uint8_t>(angles + 4)},  // fld dword [edi+angles+4]
                      {0x55},                                    // push ebp
                      {0xD9, 0x47, static_cast<std::uint8_t>(angles + 8)},  // fld dword [edi+angles+8]
                      {0xD8, 0x0D}, Le(at),                      // fmul dword [pi / 180]
                      place,
                      {0xC3}}));
    };
    {
        Image img;
        build(img, 0x1C, true);
        const auto f = cry1::FindCameraLayout(img, img.module);
        CHECK(f.value && f.value->position == 0 && f.value->angles == 0x1C && f.value->width == 0x60 && f.value->height == 0x64);
        if (!f.value) std::printf("FindCameraLayout: %s\n", f.why.c_str());
    }
    {
        Image img;
        build(img, 0x24, true);
        const auto f = cry1::FindCameraLayout(img, img.module);
        CHECK(f.value && f.value->angles == 0x24);
    }
    {
        Image img;
        build(img, 0x1C, false);
        const auto f = cry1::FindCameraLayout(img, img.module);
        CHECK(!f.value && f.why.find("0 places") != std::string::npos);
    }
    {
        // Update kept twice, the same layout in both: one answer.
        Image img;
        build(img, 0x1C, true);
        build(img, 0x1C, true);
        const auto f = cry1::FindCameraLayout(img, img.module);
        CHECK(f.value && f.value->angles == 0x1C);
    }
    {
        // Two layouts that differ: not told apart.
        Image img;
        build(img, 0x1C, true);
        build(img, 0x24, true);
        const auto f = cry1::FindCameraLayout(img, img.module);
        CHECK(!f.value && f.why.find("2 places") != std::string::npos);
    }
    {
        // Angles read where the place is: not a camera.
        Image img;
        build(img, 0x00, true);
        const auto f = cry1::FindCameraLayout(img, img.module);
        CHECK(!f.value && f.why.find("0 places") != std::string::npos);
    }
}

void WeaponTests() {
    using namespace cry1;
    using weapon::Axes;
    using frame::CryVec;
    constexpr double kPi = 3.14159265358979323846;
    // The live frustum in the Training level at FOV 90 and 800x600: near 0.25,
    // half width 0.2227, half height 0.1670 (CCamera +0x50, +0x4C, +0x54), so
    // a CCamera's FOV is neither the horizontal nor the vertical angle.
    const weapon::Tangents t = weapon::HalfTangents(kPi / 2, 0.75);
    CHECK(Near(t.x, 0.2227 / 0.25, 1e-3) && Near(t.y, 0.1670 / 0.25, 1e-3));
    CHECK(Near(weapon::TanRatio(0.6666 * kPi / 2, 0.75, 0.6666), t.y / std::tan(0.6666 * kPi / 2 * 0.75 / 2), 1e-9));

    const auto apply = [](const float m[16], const CryVec& p) {
        std::array<double, 3> v{};
        for (int j = 0; j < 3; ++j) v[j] = double(p.x) * m[0 * 4 + j] + double(p.y) * m[1 * 4 + j] + double(p.z) * m[2 * 4 + j] + m[3 * 4 + j];
        return v;
    };
    const auto turn = [](const float m[16], const CryVec& d) {
        std::array<double, 3> v{};
        for (int j = 0; j < 3; ++j) v[j] = double(d.x) * m[0 * 4 + j] + double(d.y) * m[1 * 4 + j] + double(d.z) * m[2 * 4 + j];
        return v;
    };
    // Screen x and y of a view-space point through a projection's tangents.
    const auto ndc = [](const std::array<double, 3>& v, const weapon::Tangents& tt) {
        return std::array<double, 2>{v[0] / -v[2] / tt.x, v[1] / -v[2] / tt.y};
    };

    // The view matrix: a point ahead is on -z, one to the right on +x, one above on +y.
    const CryVec eye{10.0f, -20.0f, 30.0f};
    const Rot cleanRot = frame::AngToShared(CryVec{-10.0f, 0.0f, 35.0f});
    const Axes a = weapon::AxesOf(cleanRot);
    float m[16];
    weapon::ViewMatrix(eye, a, m);
    const auto at = [&](const CryVec& d, float k) { return CryVec{eye.x + d.x * k, eye.y + d.y * k, eye.z + d.z * k}; };
    const auto ahead = apply(m, at(a.f, 5));
    CHECK(Near(ahead[0], 0, 1e-4) && Near(ahead[1], 0, 1e-4) && Near(ahead[2], -5, 1e-4));
    CHECK(Near(apply(m, at(a.r, 2))[0], 2, 1e-4) && Near(apply(m, at(a.u, 3))[1], 3, 1e-4));
    CHECK(weapon::IsViewOf(m, eye, a));
    float transposed[16];
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) transposed[j * 4 + i] = m[i * 4 + j];
    CHECK(!weapon::IsViewOf(transposed, eye, a));
    // Axes 2e-4 off ours, 1 km out, move the last row's terms by more than 15
    // cm in all: still the view of that eye. An eye 10 cm away is not, nor axes
    // 0.2 degrees off.
    const CryVec training{298.2f, 988.38f, 21.69f};
    const Axes rolled = weapon::AxesOf(frame::AngToShared(CryVec{0.0f, 15.0f, 20.0f}));
    const Axes engine = weapon::AxesOf(frame::AngToShared(CryVec{0.0f, 15.0f, 20.012f}));
    float live[16];
    weapon::ViewMatrix(training, engine, live);
    float ours[16];
    weapon::ViewMatrix(training, rolled, ours);
    CHECK(std::fabs(live[12] - ours[12]) + std::fabs(live[13] - ours[13]) + std::fabs(live[14] - ours[14]) > 0.15);
    CHECK(weapon::IsViewOf(live, training, rolled));
    CHECK(!weapon::IsViewOf(live, CryVec{training.x + 0.1f, training.y, training.z}, rolled));
    CHECK(!weapon::IsViewOf(live, training, weapon::AxesOf(frame::AngToShared(CryVec{0.0f, 15.0f, 20.2f}))));

    // With no pose the near pass keeps the view it was handed.
    float same[16];
    weapon::WeaponView(eye, a, eye, a, 1.6, same);
    for (int i = 0; i < 16; ++i) CHECK(Near(same[i], m[i], 1e-4));

    // A head turn and lean: the clean aim lands, through the near pass's
    // projection, where the world's projection of the drawn view puts it.
    const double fov = kPi / 2, ratio = 1080.0 / 1920.0, scale = 0.6666;
    const weapon::Tangents world = weapon::HalfTangents(fov, ratio), nearT = weapon::HalfTangents(fov * scale, ratio);
    const double tanRatio = weapon::TanRatio(fov * scale, ratio, scale);
    const Axes drawn = weapon::AxesOf(Rot{cleanRot.pitch + 10, cleanRot.yaw - 25, cleanRot.roll + 6});
    const CryVec drawnEye{eye.x + 0.1f, eye.y + 0.05f, eye.z - 0.03f};
    float drawnM[16], weaponM[16];
    weapon::ViewMatrix(drawnEye, drawn, drawnM);
    weapon::WeaponView(eye, a, drawnEye, drawn, tanRatio, weaponM);
    const auto inWorld = ndc(turn(drawnM, a.f), world), inNear = ndc(turn(weaponM, a.f), nearT);
    CHECK(Near(inWorld[0], inNear[0], 1e-5) && Near(inWorld[1], inNear[1], 1e-5));
    // Drawn through the view it was handed, the aim lands the tangents' ratio further out.
    const auto handed = ndc(turn(drawnM, a.f), nearT);
    CHECK(Near(handed[0], inWorld[0] * tanRatio, 1e-5) && std::fabs(handed[0]) > 0.3);
    // The turned view is still a rotation: its right and up columns are square.
    CHECK(Near(weapon::Dot({weaponM[0], weaponM[4], weaponM[8]}, {weaponM[1], weaponM[5], weaponM[9]}), 0, 1e-6));

    // A sideways lean with the head straight: the weapon moves by the parallax
    // the world's projection gives it, not the near pass's larger one.
    const CryVec side{eye.x + a.r.x * 0.2f, eye.y + a.r.y * 0.2f, eye.z + a.r.z * 0.2f};
    weapon::WeaponView(eye, a, side, a, tanRatio, weaponM);
    const CryVec gun = at(a.f, 0.5f);
    const auto moved = ndc(apply(weaponM, gun), nearT), still = ndc(apply(m, gun), nearT);
    CHECK(Near(moved[0] - still[0], -0.2 / 0.5 / world.x, 1e-4));
    // Within float rounding of an eye 30 m from the origin.
    CHECK(Near(moved[1], still[1], 1e-4));
}

void FrameTests() {
    using namespace cry1::frame;
    // Cry faces -Y at yaw 0 with right along -X (Scripts/common.lua
    // ConvertToRadAngles gives (0, -1, 0) for zero angles).
    const CryVec p{1.5f, -2.0f, 30.25f};
    const Vec3 s = PosToShared(p);
    CHECK(Near(s.x, 200.0) && Near(s.y, -150.0) && Near(s.z, 3025.0));
    const CryVec back = PosFromShared(s);
    CHECK(Near(back.x, 1.5, 1e-5) && Near(back.y, -2.0, 1e-5) && Near(back.z, 30.25, 1e-4));
    const CryVec fwd = DirFromShared(Vec3{1, 0, 0}), right = DirFromShared(Vec3{0, 1, 0});
    CHECK(Near(fwd.x, 0) && Near(fwd.y, -1) && Near(fwd.z, 0));
    CHECK(Near(right.x, -1) && Near(right.y, 0) && Near(right.z, 0));
    const Vec3 tilted = DirToShared(DirFromShared(Vec3{0.6, -0.48, 0.64}));
    CHECK(Near(tilted.x, 0.6, 1e-6) && Near(tilted.y, -0.48, 1e-6) && Near(tilted.z, 0.64, 1e-6));
    const Vec3 up = DirToShared(CryVec{0, 0, 1});
    CHECK(Near(up.x, 0) && Near(up.y, 0) && Near(up.z, 1));
    // Yaw to the left in Cry is a negative shared yaw, Cry's pitch looks down
    // (ConvertToRadAngles: the direction's height is -sin(x)), and Cry's roll
    // tips the view the other way to the shared roll (seen in game).
    const Rot r = AngToShared(CryVec{10.0f, 0.0f, 30.0f});
    CHECK(Near(r.pitch, -10, 1e-9) && Near(r.yaw, -30, 1e-9) && Near(r.roll, 0, 1e-9));
    const Rot rolled = AngToShared(CryVec{0.0f, 5.0f, 30.0f});
    CHECK(Near(rolled.pitch, 0, 1e-9) && Near(rolled.yaw, -30, 1e-9) && Near(rolled.roll, -5, 1e-9));
    const Rot steep = AngToShared(CryVec{-89.95f, 0.0f, 30.0f});
    CHECK(Near(steep.pitch, 89.95, 1e-4) && Near(steep.yaw, -30, 1e-9) && Near(steep.roll, 0, 1e-9));
    // With both a roll and a pitch the engine turns yaw, roll, then pitch: the
    // view matrix Far Cry built in Training for (-9.395, 0.891, 72.07), its
    // right, up and back columns as it logged them.
    {
        namespace cu = ::cameraunlock::unreal;
        const double logged[3][3] = {{-0.3078, -0.1505, -0.9395}, {-0.9513, 0.0648, 0.3013}, {0.0156, 0.9865, -0.1632}};
        const Rot e = AngToShared(CryVec{-9.395f, 0.891f, 72.07f});
        const cu::FQuat4d q = cu::QuatFromEulerDeg(e.pitch, e.yaw, e.roll);
        const auto cry = [&](const cu::FVector& v) {
            const cu::FVector w = cu::QuatRotateVec(q, v);
            return DirFromShared(Vec3{w.X, w.Y, w.Z});
        };
        const CryVec ahead = cry({1, 0, 0}), side = cry({0, 1, 0}), above = cry({0, 0, 1});
        const CryVec cols[3] = {side, above, {-ahead.x, -ahead.y, -ahead.z}};
        for (int j = 0; j < 3; ++j)
            CHECK(Near(cols[j].x, logged[0][j], 2e-4) && Near(cols[j].y, logged[1][j], 2e-4) && Near(cols[j].z, logged[2][j], 2e-4));
    }
    for (const CryVec a : {CryVec{10.0f, 5.0f, 30.0f}, CryVec{-35.0f, -12.0f, 725.0f}, CryVec{60.0f, 20.0f, -140.0f}}) {
        const CryVec again = AngFromShared(AngToShared(a), a);
        CHECK(Near(again.x, a.x, 1e-4) && Near(again.y, a.y, 1e-4) && Near(again.z, a.z, 1e-3));
    }
    // The facing the shared angles give is the one the game's
    // Scripts/common.lua ConvertToRadAngles gives for the same angles:
    // (cos x sin z, -cos x cos z, -sin x).
    namespace cu = ::cameraunlock::unreal;
    const double kRad = 3.14159265358979323846 / 180.0;
    for (const CryVec a : {CryVec{0, 0, 0}, CryVec{20, 0, 0}, CryVec{-35, 0, 90}, CryVec{15, 0, -120}, CryVec{-60, 0, 725}}) {
        const double pitch = a.x * kRad, yaw = a.z * kRad;
        const double lx = std::cos(pitch) * std::sin(yaw), ly = -std::cos(pitch) * std::cos(yaw), lz = -std::sin(pitch);
        const Rot sr = AngToShared(a);
        const cu::FVector f = cu::QuatRotateVec(cu::QuatFromEulerDeg(sr.pitch, sr.yaw, sr.roll), {1, 0, 0});
        const CryVec d = DirFromShared(Vec3{f.X, f.Y, f.Z});
        CHECK(Near(d.x, lx, 1e-5) && Near(d.y, ly, 1e-5) && Near(d.z, lz, 1e-5));
    }
    // The write keeps the game's own winding of its yaw.
    const CryVec a = AngFromShared(Rot{0, -(725.0 + 20.0), 0}, CryVec{0, 0, 725.0f});
    CHECK(Near(a.z, 745.0, 1e-3));
    const CryVec b = AngFromShared(Rot{0, 170.0, 0}, CryVec{0, 0, 175.0f});
    CHECK(Near(b.z, 190.0, 1e-3));
}

// CRY1_GAME_DIR names a Far Cry Bin32 folder: discovery runs on its DLLs,
// mapped without running them, and must find what Far Cry 1.4 (Steam build
// 252080) was read to have.
void InstalledGame(const std::string& dir) {
    const auto map = [&](const char* name) {
        const std::string path = dir + "\\" + name;
        const HMODULE h = LoadLibraryExA(path.c_str(), nullptr, DONT_RESOLVE_DLL_REFERENCES);
        if (!h) throw std::runtime_error("cannot map " + path);
        return std::make_unique<cameraunlock::memory::LoadedModule>(reinterpret_cast<std::uintptr_t>(h));
    };
    const cameraunlock::memory::ProcessMemory mem;
    const auto sys = map("CrySystem.dll"), game = map("CryGame.dll"), script = map("CryScriptSystem.dll");
    const auto engine3d = map("Cry3DEngine.dll");
    const auto cam = cry1::FindCameraLayout(mem, engine3d->Map());
    CHECK(cam.value && cam.value->position == 0 && cam.value->angles == 0x18 && cam.value->width == 0x40 && cam.value->height == 0x44);
    if (!cam.value) std::printf("FindCameraLayout: %s\n", cam.why.c_str());
    const auto s = cry1::FindSystem(mem, sys->Map());
    CHECK(s.value.has_value());
    if (!s.value) std::printf("FindSystem: %s\n", s.why.c_str());
    if (s.value) {
        CHECK(s.value->cameraOffset == 0x24A8);
        CHECK(s.value->renderSlot == 0x14);
        CHECK(s.value->setViewCameraSlot == 0xD0);
        CHECK(s.value->vtable - sys->Map().base == 0x6C958);
        CHECK(std::find(s.value->getterFields.begin(), s.value->getterFields.end(), 0x2C10u) != s.value->getterFields.end());
    }
    const auto g = cry1::FindGameSlots(mem, game->Map());
    CHECK(g.value && g.value->isInMenu == 0xF4 && g.value->isMultiplayer == 0xE4);
    if (!g.value) std::printf("FindGameSlots: %s\n", g.why.c_str());
    const auto sc = cry1::FindScript(mem, script->Map());
    CHECK(sc.value && sc.value->executeBuffer - script->Map().base == 0x4E1D);
    const auto ph = cry1::FindPhysics(mem, sys->Map());
    CHECK(ph.value && ph.value->rayWorldIntersectionSlot == 0x68 && ph.value->objectTypes == 0x101 && ph.value->flags == 0x4F);
    if (!ph.value) std::printf("FindPhysics: %s\n", ph.why.c_str());
    const auto rh = cry1::FindRayHit(mem, sys->Map());
    CHECK(rh.value && rh.value->normal == 0x20);
    if (!rh.value) std::printf("FindRayHit: %s\n", rh.why.c_str());
    const auto co = cry1::FindConsole(mem, game->Map());
    CHECK(co.value && co.value->systemConsoleSlot == 0x60 && co.value->getCVarSlot == 0x50 && co.value->typeSlot == 0x30 &&
          co.value->intSlot == 4 && co.value->floatSlot == 8 && co.value->stringSlot == 0xC);
    if (!co.value) std::printf("FindConsole: %s\n", co.why.c_str());
    const auto fl = cry1::FindFlashlight(mem, game->Map());
    CHECK(fl.value && fl.value->system3DEngineSlot == 0x68 && fl.value->addLightSlot == 0x150 && fl.value->projectorAngles == 0x158 &&
          fl.value->addLightReturn - game->Map().base == 0xB4F80);
    if (!fl.value) std::printf("FindFlashlight: %s\n", fl.why.c_str());
    const auto es = cry1::FindEntitySlots(mem, game->Map());
    CHECK(es.value && es.value->IdCallAfter(0x84) == 0x18u);
    // ISystem slot 0x84 is GetIEntitySystem, the getter of CSystem +0x2728.
    CHECK(std::find(s.value->getterSlots.begin(), s.value->getterSlots.end(), std::make_pair(0x84u, 0x2728u)) != s.value->getterSlots.end());
    if (!es.value) std::printf("FindEntitySlots: %s\n", es.why.c_str());
    // Both renderers r_Driver can pick.
    const struct {
        const char* dll;
        std::uintptr_t setCamera, setCameraReturn;
    } renderers[] = {{"XRenderD3D9.dll", 0x68A60, 0x2A5E9}, {"XRenderOGL.dll", 0x4B80, 0x43FFF}};
    for (const auto& r : renderers) {
        const auto rm = map(r.dll);
        const auto np = cry1::FindNearPass(mem, rm->Map());
        CHECK(np.value.has_value());
        if (!np.value) {
            std::printf("FindNearPass (%s): %s\n", r.dll, np.why.c_str());
            continue;
        }
        CHECK(np.value->getCameraSlot == 0x94 && np.value->setCameraSlot == 0x90);
        CHECK(np.value->setCamera - rm->Map().base == r.setCamera);
        CHECK(np.value->setCameraReturn - rm->Map().base == r.setCameraReturn);
        CHECK(Near(np.value->fovScale, 0.6666, 1e-6));
        CHECK(np.value->viewMatrix == 0x194 && np.value->fov == 0x30 && np.value->projRatio == 0x48);
    }
}

}  // namespace

#ifdef UHT_PRERELEASE_PROFILES_DIR
#include "cry1_tests.prerelease.inc"
#endif

int main() {
    uht::test::Run("SystemTests", [] { SystemTests(); });
    uht::test::Run("GameTests", [] { GameTests(); });
    uht::test::Run("ScriptTests", [] { ScriptTests(); });
    uht::test::Run("PhysicsTests", [] { PhysicsTests(); });
    uht::test::Run("RayHitTests", [] { RayHitTests(); });
    uht::test::Run("ConsoleTests", [] { ConsoleTests(); });
    uht::test::Run("FlashlightTests", [] { FlashlightTests(); });
    uht::test::Run("EntitySlotsTests", [] { EntitySlotsTests(); });
    uht::test::Run("NearPassTests", [] { NearPassTests(); });
    uht::test::Run("CameraLayoutTests", [] { CameraLayoutTests(); });
    uht::test::Run("WeaponTests", [] { WeaponTests(); });
    uht::test::Run("FrameTests", [] { FrameTests(); });
#ifdef UHT_PRERELEASE_PROFILES_DIR
    uht::test::Run("PrereleaseTests", [] { PrereleaseTests(); });
#endif
    if (const char* dir = std::getenv("CRY1_GAME_DIR"); dir && *dir) {
        try {
            InstalledGame(dir);
        } catch (const std::exception& e) {
            CHECK(false);
            std::printf("InstalledGame: %s\n", e.what());
        }
    } else {
        std::printf("No Far Cry folder named in CRY1_GAME_DIR: the installed-game check did not run.\n");
    }
    return test::Tally();
}
