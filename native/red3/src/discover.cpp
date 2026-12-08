// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "discover.h"

#include <algorithm>
#include <cstring>
#include <stdexcept>
#include <utility>
#include <vector>

namespace uht::red3::found {
namespace {

using cameraunlock::memory::pe::Find;
using cameraunlock::memory::pe::Image;
using cameraunlock::memory::pe::Pattern;
using cameraunlock::memory::pe::Rel32;
using cameraunlock::memory::pe::Rtti;

std::string Hex(std::uint32_t v) {
    char text[16];
    std::snprintf(text, sizeof text, "0x%X", v);
    return text;
}

// The name a builder registers: the text at a `lea rdx, [rip + x]` in one of
// the class builder's two functions, where the builder points past a field's
// "m_" prefix, so "m_player" registers "player".
std::vector<std::uint32_t> NameLeas(const Image& image, const Rtti& rtti, const std::string& cls, const std::string& name) {
    const auto vtables = rtti.Vtables(".?AV" + cls + "ClassBuilder@@");
    if (vtables.empty()) throw std::runtime_error("the game has no " + cls + "ClassBuilder");
    static const Pattern lea("48 8D 15 ?? ?? ?? ??");
    std::vector<std::uint32_t> out;
    for (unsigned slot = 0; slot < 2; ++slot) {
        const std::optional<std::uint32_t> fn = rtti.Slot(vtables.front().rva, slot);
        if (!fn) continue;
        const auto [begin, end] = image.FunctionAt(*fn);
        if (begin != *fn) continue;
        for (const std::uint32_t at : cameraunlock::memory::pe::FindAll(image, begin, end - begin, lea)) {
            const std::uint32_t text = Rel32(image, at + 3);
            if (!image.Rdata().Contains(text, name.size() + 1)) continue;
            if (std::memcmp(image.At(text), name.c_str(), name.size() + 1) == 0) out.push_back(at);
        }
    }
    return out;
}

std::uint32_t OneNameLea(const Image& image, const Rtti& rtti, const std::string& cls, const std::string& name) {
    const std::vector<std::uint32_t> leas = NameLeas(image, rtti, cls, name);
    if (leas.size() != 1)
        throw std::runtime_error(cls + "'s builder registers " + name + " " + std::to_string(leas.size()) + " times, where once was expected");
    return leas.front();
}

// The native registered under the name at `lea`: the member pointer the
// builder builds just before it, {function, this adjustment}.
Native NativeAt(const Image& image, std::uint32_t lea, const std::string& what) {
    // `lea rax, [fn]` before the name, then around the name the function
    // stored to [rbp + s] or [rsp + s] and the adjustment to the next qword:
    // as an immediate, or from the register the builder keeps zero in.
    const std::vector<std::uint32_t> leas = cameraunlock::memory::pe::FindAll(image, lea - 0x40, 0x40, Pattern("48 8D 05 ?? ?? ?? ??"));
    if (leas.empty()) throw std::runtime_error("no member pointer is built before " + what + "'s name");
    const std::uint32_t fnLea = leas.back();
    const std::uint32_t from = fnLea + 7, span = lea + 0x30 - from;
    // The displacement byte of a store through [rbp + d8] or [rsp + d8], and where it is.
    const auto disp = [&](std::uint32_t at, std::uint8_t opcode, std::uint8_t& d, std::uint32_t& next) {
        const std::uint8_t* p = image.At(at);
        if (p[0] != 0x48 || p[1] != opcode) return false;
        if ((p[2] & 0xC7) == 0x45) {
            d = p[3];
            next = at + 4;
            return true;
        }
        if ((p[2] & 0xC7) == 0x44 && p[3] == 0x24) {
            d = p[4];
            next = at + 5;
            return true;
        }
        return false;
    };
    std::optional<std::uint8_t> fnAt;
    for (std::uint32_t at = from; at < from + span && !fnAt; ++at) {
        std::uint8_t d = 0;
        std::uint32_t next = 0;
        // mov [base + d], rax: the reg field is rax's.
        if (disp(at, 0x89, d, next) && (*image.At(at + 2) & 0x38) == 0) fnAt = d;
    }
    if (!fnAt) throw std::runtime_error("the member pointer built before " + what + "'s name is not stored the expected way");
    Native n;
    n.rva = Rel32(image, fnLea + 3);
    bool haveAdjust = false;
    for (std::uint32_t at = from; at < from + span && !haveAdjust; ++at) {
        std::uint8_t d = 0;
        std::uint32_t next = 0;
        if (disp(at, 0xC7, d, next) && d == static_cast<std::uint8_t>(*fnAt + 8)) {
            n.adjust = image.I32(next);
            haveAdjust = true;
        } else if (disp(at, 0x89, d, next) && d == static_cast<std::uint8_t>(*fnAt + 8)) {
            n.adjust = 0;
            haveAdjust = true;
        }
    }
    if (!haveAdjust) throw std::runtime_error("the member pointer built before " + what + "'s name has no this adjustment stored");
    return n;
}

// A native the backend calls with an empty frame: one that takes no
// parameters steps the frame's code past them before it
// reads anything else of the frame.
Native Callable(const Native& n, const Image& image, const std::string& what) {
    if (!Find(image, n.rva, 0x20, Pattern("48 FF 42 30")))
        throw std::runtime_error(what + " (" + Hex(n.rva) + ") does not start the way a native without parameters does");
    return n;
}

Native NativeOf(const Image& image, const Rtti& rtti, const std::string& cls, const std::string& name) {
    return NativeAt(image, OneNameLea(image, rtti, cls, name), cls + "." + name);
}

// A field a builder registers: the offset it writes into the property it
// makes, `mov dword [reg + 0x20], offset`, after the name.
std::uint32_t PropertyOffset(const Image& image, const Rtti& rtti, const std::string& cls, const std::string& name) {
    const std::uint32_t lea = OneNameLea(image, rtti, cls, name);
    for (std::uint32_t at = lea + 7; at < lea + 0xC0; ++at) {
        const std::uint8_t* p = image.At(at);
        if (p[0] == 0xC7 && (p[1] & 0xF8) == 0x40 && p[1] != 0x44 && p[1] != 0x45 && p[2] == 0x20) return image.U32(at + 3);
    }
    throw std::runtime_error(cls + "." + name + " is registered with no offset after it");
}

enum class Operand { Byte, Dword };

// The operand of the first `shape` within the native's first bytes, read at
// `operand`, offset by the native's this adjustment.
std::uint32_t FieldInNative(const Image& image, const Native& n, const char* shape, std::uint32_t operand, Operand size, const std::string& what) {
    const Pattern pattern(shape);
    const std::optional<std::uint32_t> at = Find(image, n.rva, 0x20 + static_cast<std::uint32_t>(pattern.Size()), pattern);
    if (!at) throw std::runtime_error(what + " (" + Hex(n.rva) + ") does not read its field the expected way");
    const std::uint32_t v = size == Operand::Byte ? *image.At(*at + operand) : image.U32(*at + operand);
    return static_cast<std::uint32_t>(static_cast<std::int64_t>(v) + n.adjust);
}

std::optional<std::uint32_t> InFunction(const Image& image, std::uint32_t fn, const char* shape) {
    const auto [begin, end] = image.FunctionAt(fn);
    if (begin == 0) return std::nullopt;
    return Find(image, begin, end - begin, Pattern(shape));
}

View FindView(const Image& image, const Rtti& rtti) {
    View v;
    bool haveHook = false;
    for (const Rtti::Base& b : rtti.Bases(".?AVCGame@@"))
        if (b.name == ".?AVIViewportHook@@") {
            v.hookInGame = static_cast<std::uint32_t>(b.mdisp);
            haveHook = true;
        }
    if (!haveHook) throw std::runtime_error("CGame does not derive from IViewportHook");
    // The hook's this is turned into the game object by IViewportHook's place
    // in CGame, and CGame's and CCommonGame's fields are read from that object.
    int atStart = 0;
    for (const Rtti::Base& b : rtti.Bases(".?AVCR4Game@@")) {
        if ((b.name == ".?AVCGame@@" || b.name == ".?AVCCommonGame@@") && b.mdisp == 0) ++atStart;
        if (b.name == ".?AVIViewportHook@@" && b.mdisp != static_cast<std::int32_t>(v.hookInGame))
            throw std::runtime_error("IViewportHook sits elsewhere in CR4Game than in CGame");
    }
    if (atStart != 2) throw std::runtime_error("CR4Game does not start with CCommonGame and CGame");
    const auto vtableAt = [&](const char* cls) {
        for (const Rtti::Vtable& t : rtti.Vtables(".?AV" + std::string(cls) + "@@"))
            if (t.offset == v.hookInGame) return t.rva;
        throw std::runtime_error(std::string(cls) + " has no IViewportHook vtable at +" + Hex(v.hookInGame));
    };
    // CGame's camera calculation for the viewport: the free camera's copy, else the
    // active world's camera director's.
    static const Pattern calc(
        "80 B9 ?? ?? ?? ?? 00 74 ?? ?? ?? ?? ?? ?? ?? ?? 49 8B C8 ?? ?? ?? ?? ?? ?? ?? E9 ?? ?? ?? ?? "
        "48 8B 81 ?? ?? ?? ?? 48 85 C0 74 ?? 48 8B 48 ?? 48 85 C9 74 ?? 48 8B 89 ?? ?? ?? ?? E9");
    const std::uint32_t gameVtable = vtableAt("CGame");
    std::optional<unsigned> slot;
    std::uint32_t directorFill = 0;
    for (unsigned i = 0; i < 64; ++i) {
        const std::optional<std::uint32_t> fn = rtti.Slot(gameVtable, i);
        if (!fn) break;
        if (!calc.At(image.At(*fn))) continue;
        if (slot) throw std::runtime_error("two of CGame's IViewportHook functions read like the camera calculation");
        slot = i;
        v.freeCamera = image.U32(*fn + 2);
        v.copy = Rel32(image, *fn + 27);
        v.activeWorld = image.U32(*fn + 34);
        v.handleObject = *image.At(*fn + 46);
        if (v.handleObject == 0 || v.handleObject >= 0x80 || v.handleObject % 8)
            throw std::runtime_error("the camera calculation reads a handle's object at +" + Hex(v.handleObject) + ", not a pointer in its block");
        v.director = image.U32(*fn + 55);
        directorFill = Rel32(image, *fn + 60);
    }
    if (!slot) throw std::runtime_error("none of CGame's IViewportHook functions reads like the camera calculation");
    const std::optional<std::uint32_t> r4 = rtti.Slot(vtableAt("CR4Game"), *slot);
    if (!r4) throw std::runtime_error("CR4Game's IViewportHook vtable has no slot " + std::to_string(*slot));
    v.calc = *r4;
    // The director works its last frame data out from the camera it kept and
    // copies it into the camera it fills.
    const std::optional<std::uint32_t> set = InFunction(
        image, directorFill,
        "48 8D 8B ?? ?? ?? ?? C5 F8 57 C0 4C 8D 83 ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? C5 F3 5A C9 E8");
    const std::optional<std::uint32_t> into = InFunction(image, directorFill, "48 8D 93 ?? ?? ?? ?? 48 8D 8F ?? ?? ?? ?? E8");
    if (!set || !into || image.U32(*set + 3) != image.U32(*into + 3))
        throw std::runtime_error("the camera director's fill (" + Hex(directorFill) + ") does not set the camera's last frame data the expected way");
    v.lastFrameSet = Rel32(image, *set + 40);
    v.camera.lastFrame = image.U32(*into + 10);

    // The copy assignment: the position's four dwords at +0, then the rotation.
    const std::optional<std::uint32_t> fields =
        Find(image, v.copy, 0x40, Pattern("8B 02 89 01 ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? 8B 42 0C 89 41 0C C5 FB 10 42 ?? C5 FB 11 41 ?? 8B 42 ??"));
    if (!fields) throw std::runtime_error("The render camera's copy (" + Hex(v.copy) + ") does not copy the position and rotation the expected way");
    v.camera.rotation = *image.At(*fields + 26);
    if (*image.At(*fields + 31) != v.camera.rotation || *image.At(*fields + 34) != v.camera.rotation + 8)
        throw std::runtime_error("The render camera's copy moves the rotation's three angles apart");
    // After the matrices are rebuilt, the copy works out the derived fields
    // from the FOV (through tan), the near plane and the aspect.
    const std::optional<std::uint32_t> derived = InFunction(
        image, v.copy,
        "48 8B CB E8 ?? ?? ?? ?? C5 FA 10 43 ?? C5 FA 59 05 ?? ?? ?? ?? E8 ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? C5 FA 10 5B ?? "
        "?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? C5 EA 59 63 ??");
    if (!derived) throw std::runtime_error("The render camera's copy does not rebuild its matrices and lens the expected way");
    v.camera.fov = *image.At(*derived + 12);
    v.camera.nearPlane = *image.At(*derived + 38);
    v.camera.aspect = *image.At(*derived + 55);
    return v;
}

Gates FindGates(const Image& image, const Rtti& rtti) {
    Gates g;
    const Native paused = NativeOf(image, rtti, "CGame", "IsPaused");
    g.paused = FieldInNative(image, paused, "48 FF 42 30 4D 85 C0 74 ?? 83 B9 ?? ?? ?? ?? 00 0F 95", 11, Operand::Dword, "CGame.IsPaused");
    const Native scene = NativeOf(image, rtti, "CGame", "IsCurrentlyPlayingNonGameplayScene");
    g.nonGameplayScene = FieldInNative(image, scene, "48 FF 42 30 4D 85 C0 74 ?? 0F B6 81 ?? ?? ?? ?? 41 88 00", 12, Operand::Dword,
                                       "CGame.IsCurrentlyPlayingNonGameplayScene");
    g.blackscreen = Callable(NativeOf(image, rtti, "CGame", "IsBlackscreen"), image, "CGame.IsBlackscreen");
    const auto custom = rtti.Vtables(".?AVCCustomCamera@@");
    if (custom.empty() || custom.front().offset != 0) throw std::runtime_error("the game has no CCustomCamera vtable");
    g.customCamera = custom.front().rva;
    const Native topmost = NativeOf(image, rtti, "CCameraDirector", "GetTopmostCameraObject");
    // The last entry of the stack, 0x28 bytes each, its handle block at +8.
    const char* const shape = "48 FF 42 30 45 33 C9 8B 41 ?? 41 8B D9 FF C8 48 8D 14 80 48 8B 41 ?? 48 8B 4C D0 08";
    g.stackCount = FieldInNative(image, topmost, shape, 9, Operand::Byte, "CCameraDirector.GetTopmostCameraObject");
    g.stack = FieldInNative(image, topmost, shape, 22, Operand::Byte, "CCameraDirector.GetTopmostCameraObject");
    return g;
}

Player FindPlayer(const Image& image, const Rtti& rtti) {
    Player p;
    p.handle = PropertyOffset(image, rtti, "CCommonGame", "player");
    const Native alive = NativeOf(image, rtti, "CActor", "GetAliveFlag");
    p.alive = FieldInNative(image, alive, "48 FF 42 30 4D 85 C0 74 ?? 0F B6 81 ?? ?? ?? ?? 41 88 00", 12, Operand::Dword, "CActor.GetAliveFlag");
    const std::uint32_t lea = OneNameLea(image, rtti, "IScriptable", "GetCurrentStateName");
    p.stateName = Callable(NativeAt(image, lea, "IScriptable.GetCurrentStateName"), image, "IScriptable.GetCurrentStateName");
    // Its name goes through the names pool: `call pool; lea rdx, name; mov rcx, rax; call create`.
    if (*image.At(lea - 5) != 0xE8 || !Pattern("48 8B C8 E8").At(image.At(lea + 7)))
        throw std::runtime_error("IScriptable.GetCurrentStateName's name is not made through the names pool the expected way");
    p.namesPool = Rel32(image, lea - 4);
    p.nameCreate = Rel32(image, lea + 11);
    return p;
}

Head FindHead(const Image& image, const Rtti& rtti) {
    Head h;
    h.headBone = Callable(NativeOf(image, rtti, "CActor", "GetHeadBoneIndex"), image, "CActor.GetHeadBoneIndex");
    const Native byIndex = NativeOf(image, rtti, "CEntity", "GetBoneWorldMatrixByIndex");
    if (byIndex.adjust != 0) throw std::runtime_error("CEntity.GetBoneWorldMatrixByIndex is registered with a this adjustment");
    const std::optional<std::uint32_t> call = InFunction(image, byIndex.rva, "48 8B 06 4C 8D 44 24 ?? 48 8B CE FF 90 ?? ?? ?? ??");
    if (!call) throw std::runtime_error("CEntity.GetBoneWorldMatrixByIndex does not call the entity's bone matrix the expected way");
    h.boneMatrixSlot = image.U32(*call + 13);
    return h;
}

Trace FindTrace(const Image& image, const Rtti& rtti) {
    Trace t;
    const Native trace = NativeOf(image, rtti, "CWorld", "StaticTrace");
    const auto in = [&](const char* shape, const char* what) {
        const std::optional<std::uint32_t> at = InFunction(image, trace.rva, shape);
        if (!at) throw std::runtime_error(std::string("CWorld.StaticTrace does not ") + what + " the expected way");
        return *at;
    };
    const std::uint32_t first = in("4C 8B 1D ?? ?? ?? ?? 33 D2 45 8B 43 ?? 45 85 C0 74 ?? 4D 8B 4B ?? 8B 05 ?? ?? ?? ??", "look up its first default group");
    t.groups = Rel32(image, first + 3);
    t.groupCount = *image.At(first + 12);
    t.groupNames = *image.At(first + 21);
    t.defaultGroup[0] = Rel32(image, first + 24);
    const std::uint32_t second = in("33 D2 45 33 D2 45 85 C0 74 ?? 4D 8B 4B ?? 8B 05 ?? ?? ?? ??", "look up its second default group");
    if (*image.At(second + 13) != t.groupNames) throw std::runtime_error("CWorld.StaticTrace reads its two default groups from different tables");
    t.defaultGroup[1] = Rel32(image, second + 16);
    if (trace.adjust != 0) throw std::runtime_error("CWorld.StaticTrace is registered with a this adjustment");
    t.physics = image.U32(in("49 8B 8D ?? ?? ?? ?? 48 85 C9 75", "read the physics world") + 3);
    // The native sets its result up on the stack at [rbp+base] and hands it
    // the trace as its last argument: it copies 32 constant bytes to the
    // result's start, sets one qword of it to -1 and zeroes four other fields,
    // then calls the trace through a virtual slot and copies the hit's
    // position and normal out of it. The offsets are read off those stores.
    const std::uint32_t call = in("C5 FC 28 05 ?? ?? ?? ?? C5 FC 11 45 ?? C5 F8 57 C0 C5 F1 EF C9 48 8D 55 ?? 48 C7 45 ?? FF FF FF FF",
                                  "set its result up");
    // Then the zeroing stores and the result passed at [rsp+28h] from +33, and
    // the virtual call and the two loads of the hit from +89.
    if (!Pattern("C5 FA 11 45 ?? C5 FA 7F 45 ?? C5 FA 7F 4D ?? 48 89 54 24 28 ?? ?? ?? ?? ?? 48 C7 45 ?? 00 00 00 00").At(image.At(call + 33)) ||
        !Pattern("FF 50 ?? C5 F8 28 45 ?? ?? ?? ?? ?? ?? ?? C5 F8 28 45 ??").At(image.At(call + 89)))
        throw std::runtime_error("CWorld.StaticTrace (" + Hex(call) + ") does not hand its result to the physics world's trace and copy the hit out the expected way");
    t.slot = *image.At(call + 91);
    const auto disp = [&](std::uint32_t at) { return static_cast<int>(static_cast<std::int8_t>(*image.At(at))); };
    const int base = disp(call + 24);
    if (disp(call + 12) != base) throw std::runtime_error("CWorld.StaticTrace does not start its result with the 32 bytes it loads");
    const auto field = [&](std::uint32_t at, int size) {
        const int offset = disp(at) - base;
        if (offset < 0) throw std::runtime_error("CWorld.StaticTrace sets up a field before its result");
        t.resultSize = (std::max)(t.resultSize, static_cast<std::uint32_t>(offset + size));
        return static_cast<std::uint32_t>(offset);
    };
    field(call + 12, 32);
    t.resultStart = Rel32(image, call + 4);
    t.resultUnset = field(call + 28, 8);
    // The fields it zeroes after the -1 must leave the -1 whole, as the
    // backend sets the -1 last.
    for (const auto& [at, size] : {std::pair<std::uint32_t, std::uint32_t>{37, 4}, {42, 16}, {47, 16}, {61, 8}}) {
        const std::uint32_t offset = field(call + at, static_cast<int>(size));
        if (offset < t.resultUnset + 8 && t.resultUnset < offset + size)
            throw std::runtime_error("CWorld.StaticTrace zeroes part of the qword it sets to -1");
    }
    t.hitPosition = field(call + 96, 16);
    t.hitNormal = field(call + 107, 16);
    if (t.resultSize > kMostTraceResult) throw std::runtime_error("CWorld.StaticTrace's result is larger than the backend holds");
    if (!image.Rdata().Contains(t.resultStart, 32)) throw std::runtime_error("CWorld.StaticTrace's result does not start from constant bytes");
    return t;
}

Script FindScript(const Image& image, const Native& withParameter) {
    Script s;
    // lea r9, [table]; mov r9, [r9 + r8*8]
    const std::optional<std::uint32_t> table = Find(image, withParameter.rva, 0x60, Pattern("4C 8D 0D ?? ?? ?? ?? 4F 8B 0C C1"));
    if (!table)
        throw std::runtime_error("CMovementAdjustor.Continuous (" + Hex(withParameter.rva) + ") does not look its parameter's handler up the expected way");
    s.opcodes = Rel32(image, *table + 3);
    if (!image.Data().Contains(s.opcodes, 256 * 8))
        throw std::runtime_error("the script handlers' table (" + Hex(s.opcodes) + ") is not in the image's data");
    // mov rcx, [rdx+30h]; lea rax, [rcx+4]; mov [rdx+30h], rax; test r8, r8; jz; mov eax, [rcx]; mov [r8], eax; ret
    const std::vector<std::uint32_t> copies = cameraunlock::memory::pe::FindAll(image, image.Text().rva, image.Text().size,
                                                             Pattern("48 8B 4A 30 48 8D 41 04 48 89 42 30 4D 85 C0 74 05 8B 01 41 89 00 C3"));
    if (copies.size() != 1)
        throw std::runtime_error("the game has " + std::to_string(copies.size()) +
                                 " functions that read like the script handler copying four bytes to a parameter, where one was expected");
    s.copyFour = copies.front();
    return s;
}

Body FindBody(const Image& image, const Rtti& rtti) {
    Body b;
    const auto adjustor = [&](const char* name) { return NativeOf(image, rtti, "CMovementAdjustor", name); };
    b.createRequest = adjustor("CreateNewRequest");
    b.cancelByName = adjustor("CancelByName");
    b.continuous = adjustor("Continuous");
    b.dontEnd = adjustor("DontEnd");
    b.replaceRotation = adjustor("ReplaceRotation");
    b.rotateTo = adjustor("RotateTo");
    b.maxRotationSpeed = adjustor("MaxRotationAdjustmentSpeed");
    b.lockMovement = adjustor("LockMovementInDirection");
    b.script = FindScript(image, b.continuous);

    const Native getRequest = adjustor("GetRequest");
    // mov rcx, [rsi+requests]; mov edx, [rsi+count]; imul rdx, size; add rdx, rcx; cmp rcx, rdx; jz; nop; cmp [rcx+name], eax
    const std::optional<std::uint32_t> walk =
        InFunction(image, getRequest.rva, "48 8B 4E ?? 8B 56 ?? 48 69 D2 ?? ?? ?? ?? 48 03 D1 48 3B CA 74 ?? 66 90 39 41 ??");
    if (!walk) throw std::runtime_error("CMovementAdjustor.GetRequest (" + Hex(getRequest.rva) + ") does not walk its requests the expected way");
    const auto adjusted = [](std::uint32_t v, const Native& n) { return static_cast<std::uint32_t>(static_cast<std::int64_t>(v) + n.adjust); };
    b.requests = adjusted(*image.At(*walk + 3), getRequest);
    b.requestCount = adjusted(*image.At(*walk + 6), getRequest);
    b.requestSize = image.U32(*walk + 10);
    b.requestName = *image.At(*walk + 26);

    const Native agentOf = NativeOf(image, rtti, "CActor", "GetMovingAgentComponent");
    b.movingAgent =
        FieldInNative(image, agentOf, "48 FF 42 30 49 8B F0 48 8B 81 ?? ?? ?? ?? 48 85 C0 75", 10, Operand::Dword, "CActor.GetMovingAgentComponent");
    const auto agent = [&](const char* name) { return NativeOf(image, rtti, "CMovingAgentComponent", name); };
    b.adjustor = FieldInNative(image, agent("GetMovementAdjustor"), "48 FF 42 30 33 C0 48 8B 89 ?? ?? ?? ?? 8B D8 48 85 C9", 9, Operand::Dword,
                               "CMovingAgentComponent.GetMovementAdjustor");
    const Native speed = agent("SetGameplayRelativeMoveSpeed");
    // inc qword [rbx+30h]; vmovss [rdi+speed], xmm0
    const std::optional<std::uint32_t> speedAt = InFunction(image, speed.rva, "48 FF 43 30 C5 FA 11 87 ?? ?? ?? ??");
    if (!speedAt)
        throw std::runtime_error("CMovingAgentComponent.SetGameplayRelativeMoveSpeed (" + Hex(speed.rva) + ") does not keep the speed the expected way");
    b.moveSpeed = adjusted(image.U32(*speedAt + 8), speed);
    const Native unset = agent("UnsetGameplayMoveDirection");
    // inc qword [rdx+30h]; and byte [rcx+flags], 0FDh; mov dword [rcx+direction], 0; ret
    if (!Pattern("48 FF 42 30 80 A1 ?? ?? ?? ?? FD C7 81 ?? ?? ?? ?? 00 00 00 00 C3").At(image.At(unset.rva)))
        throw std::runtime_error("CMovingAgentComponent.UnsetGameplayMoveDirection (" + Hex(unset.rva) + ") does not clear the direction the expected way");
    b.moveDirection = adjusted(image.U32(unset.rva + 13), unset);
    b.setMoveDirection = agent("SetGameplayMoveDirection");
    // vmovss [rdi+direction], xmm0; add rsp, 30h; pop rdi; ret
    const std::optional<std::uint32_t> directionAt = InFunction(image, b.setMoveDirection.rva, "C5 FA 11 87 ?? ?? ?? ?? 48 83 C4 30 5F C3");
    if (!directionAt || adjusted(image.U32(*directionAt + 4), b.setMoveDirection) != b.moveDirection)
        throw std::runtime_error("CMovingAgentComponent.SetGameplayMoveDirection (" + Hex(b.setMoveDirection.rva) +
                                 ") does not keep the direction where UnsetGameplayMoveDirection clears it");

    b.setBehaviorVariable = NativeOf(image, rtti, "CEntity", "SetBehaviorVariable");
    b.setDesiredHeading = NativeOf(image, rtti, "ICustomCameraPivotRotationController", "SetDesiredHeading");
    b.setDesiredPitch = NativeOf(image, rtti, "ICustomCameraPivotRotationController", "SetDesiredPitch");
    b.setAllowAutoRotation = NativeOf(image, rtti, "CCustomCamera", "SetAllowAutoRotation");
    // inc qword [rbx+30h]; mov [rdi+flag], al
    const std::optional<std::uint32_t> allow = InFunction(image, b.setAllowAutoRotation.rva, "48 FF 43 30 88 87 ?? ?? ?? ??");
    if (!allow)
        throw std::runtime_error("CCustomCamera.SetAllowAutoRotation (" + Hex(b.setAllowAutoRotation.rva) + ") does not keep its flag the expected way");
    b.allowAutoRotation = adjusted(image.U32(*allow + 6), b.setAllowAutoRotation);
    return b;
}

Markers FindMarkers(const Image& image, const Rtti& rtti) {
    Markers m;
    m.viewRatio = NativeOf(image, rtti, "CCameraDirector", "WorldVectorToViewRatio");
    // lea rdx, [rsp+position]; call projection; test rdi, rdi; jz; mov [rdi], al
    const std::optional<std::uint32_t> call = InFunction(image, m.viewRatio.rva, "48 8D 54 24 ?? E8 ?? ?? ?? ?? 48 85 FF 74 ?? 88 07");
    if (!call)
        throw std::runtime_error("CCameraDirector.WorldVectorToViewRatio (" + Hex(m.viewRatio.rva) + ") does not hand its position on the expected way");
    m.projectCall = *call + 5;
    m.project = Rel32(image, *call + 6);
    if (!image.Text().Contains(m.project, 16))
        throw std::runtime_error("the projection WorldVectorToViewRatio calls (" + Hex(m.project) + ") is not in the image's code");

    // Where a script function runs its code, with its own frame at [rbp+frame]:
    // mov [rbp+frame+10h], r13; mov [rbp+frame+18h], rdi; mov [rbp+frame+20h], rsi, the function being rdi, and further on
    // movzx eax, byte [rcx]; inc rcx; mov [rbp+frame+30h], rcx; cmp al, 21h
    const std::vector<std::uint32_t> loops = cameraunlock::memory::pe::FindAll(image, image.Text().rva, image.Text().size, Pattern("0F B6 01 48 FF C1 48 89 4D ?? 3C 21"));
    if (loops.size() != 1)
        throw std::runtime_error("the game has " + std::to_string(loops.size()) +
                                 " places that read like a script function running its code, where one was expected");
    const std::uint32_t loop = loops.front();
    const std::uint32_t frame = *image.At(loop + 9) - 0x30u;
    const std::optional<std::uint32_t> fill = Find(image, loop - 0x80, 0x80, Pattern("4C 89 6D ?? 48 89 7D ?? 48 89 75 ??"));
    if (!fill || *image.At(*fill + 3) != frame + 0x10 || *image.At(*fill + 11) != frame + 0x20 || *image.At(*fill + 7) != frame + 0x18)
        throw std::runtime_error("the script function's run (" + Hex(loop) + ") does not fill its frame the expected way");
    m.frameFunction = 0x18;
    m.run = image.FunctionAt(loop).first;
    // mov rdi, rcx: the function is the run's first argument.
    if (m.run == 0 || !Find(image, m.run, loop - m.run, Pattern("48 8B F9")))
        throw std::runtime_error("the script function's run (" + Hex(loop) + ") has no start the image's function table gives, or does not keep its function in rdi");

    // One of CFunction's constructors: mov [rcx+8], rdx; lea rax, [vtable]; mov rdi, rcx; mov [rcx], rax; mov rbx, r9;
    // mov eax, [r8]; mov [rcx+name], eax
    const std::vector<std::uint32_t> makes = cameraunlock::memory::pe::FindAll(image, image.Text().rva, image.Text().size,
                                                            Pattern("48 89 51 08 48 8D 05 ?? ?? ?? ?? 48 8B F9 48 89 01 49 8B D9 41 8B 00 89 41 ??"));
    if (makes.size() != 1)
        throw std::runtime_error("the game has " + std::to_string(makes.size()) +
                                 " functions that read like a script function being made with its name, where one was expected");
    m.functionName = *image.At(makes.front() + 25);
    return m;
}

// The last frame data's set passes the data on unchanged (rcx) to a keep,
// which keeps the frame time it was given (xmm1, in xmm14), stores it and
// marks the data valid at its +0. The set copies the camera's lens to the
// stack before its call to the keep; the time's offset is read off the
// keep's store of it, just before the byte store that marks the data valid.
LastFrame FindLastFrame(const Image& image, const View& v) {
    // Between its frame and the call, nine six-byte vmovss that only move
    // floats from [r8+d8] to [rsp+d8], so rcx reaches the keep unchanged.
    const auto copiesFloats = [&] {
        for (std::uint32_t at = v.lastFrameSet + 4; at < v.lastFrameSet + 58; at += 6) {
            const std::uint8_t* p = image.At(at);
            const bool load = p[0] == 0xC4 && p[1] == 0xC1 && p[2] == 0x7A && p[3] == 0x10 && (p[4] & 0xC7) == 0x40;
            const bool store = p[0] == 0xC5 && p[1] == 0xFA && p[2] == 0x11 && (p[3] & 0xC7) == 0x44 && p[4] == 0x24;
            if (!load && !store) return false;
        }
        return true;
    };
    if (!image.Text().Contains(v.lastFrameSet, 73) || !Pattern("48 83 EC ??").At(image.At(v.lastFrameSet)) || !copiesFloats() ||
        !Pattern("4D 8D 48 ?? C5 FA 11 44 24 20 E8").At(image.At(v.lastFrameSet + 58)))
        throw std::runtime_error("the last frame data's set (" + Hex(v.lastFrameSet) + ") does not pass its data on unchanged the expected way");
    const std::uint32_t keep = Rel32(image, v.lastFrameSet + 69);
    const std::optional<std::uint32_t> kept = InFunction(image, keep, "C5 78 28 F1 48 8B D9");
    if (!kept) throw std::runtime_error("the last frame data's keep (" + Hex(keep) + ") does not keep its frame time and data the expected way");
    const std::optional<std::uint32_t> time = Find(image, *kept, 0x400, Pattern("C5 7A 11 73 ?? C6 03 01"));
    if (!time) throw std::runtime_error("the last frame data's keep (" + Hex(keep) + ") does not store its frame time and mark it valid the expected way");
    LastFrame l;
    l.time = *image.At(*time + 4);
    if (l.time < 4 || l.time >= 0x80 || l.time % 4)
        throw std::runtime_error("the last frame data's time is at +" + Hex(l.time) + ", not a float past its valid byte");
    return l;
}

template <class T, class F>
Part<T> Try(F find) {
    Part<T> p;
    try {
        p.value = find();
    } catch (const std::exception& e) {
        p.why = e.what();
    }
    return p;
}

}  // namespace

Found Discover(const Image& image, const Rtti& rtti) {
    Found f;
    f.view = FindView(image, rtti);
    f.lastFrame = Try<LastFrame>([&] { return FindLastFrame(image, f.view); });
    f.gates = FindGates(image, rtti);
    f.player = Try<Player>([&] { return FindPlayer(image, rtti); });
    f.head = Try<Head>([&] { return FindHead(image, rtti); });
    f.trace = Try<Trace>([&] { return FindTrace(image, rtti); });
    f.body = Try<Body>([&] { return FindBody(image, rtti); });
    f.markers = Try<Markers>([&] { return FindMarkers(image, rtti); });
    return f;
}

}  // namespace uht::red3::found
