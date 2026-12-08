// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "interfaces.h"

#include <Windows.h>
#include <Psapi.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <optional>
#include <stdexcept>

#include "lt.h"

namespace uht::lithtech {
namespace {

std::string Hex(std::uintptr_t v) {
    char text[16];
    std::snprintf(text, sizeof text, "0x%08X", static_cast<unsigned>(v));
    return text;
}

// The implementation every connected holder of `name` agrees on, and its version;
// impl 0 while none is connected.
struct Found {
    std::uintptr_t impl = 0;
    std::optional<std::int32_t> version;
    std::size_t holders = 0;
};

std::string VersionText(const std::optional<std::int32_t>& v) {
    return v ? "version " + std::to_string(*v) : std::string("no version");
}

// Where the function at `fn` starts: through the `jmp rel32` a vtable entry may
// be a thunk of, else `fn` itself. Nothing when the jump cannot be read.
std::optional<std::uintptr_t> ThroughThunk(std::uintptr_t fn) {
    constexpr std::uint8_t kJmpRel32 = 0xE9;
    const auto op = Read<std::uint8_t>(fn);
    if (!op || *op != kJmpRel32) return fn;
    const auto rel = Read<std::int32_t>(fn + 1);
    if (!rel) return std::nullopt;
    return fn + 5 + static_cast<std::uintptr_t>(static_cast<std::intptr_t>(*rel));
}

Found Resolve(const std::vector<Module>& modules, const Module& exe, const char* name, std::size_t slots,
              std::vector<std::string>& notes) {
    Found f;
    for (const Module& m : modules) {
        for (const Holder& h : FindHolders(m, name)) {
            if (!h.impl) continue;
            // The executable registers the implementations; only the game
            // modules' holders of the later form, which carry no version to
            // check, say which one the game code calls.
            if (!h.version && m.base == exe.base) continue;
            if (f.impl && (h.impl != f.impl || h.version != f.version))
                throw std::runtime_error(std::string(name) + " holders disagree: " + Hex(f.impl) + " " + VersionText(f.version) +
                                         " against " + Hex(h.impl) + " " + VersionText(h.version) + " in " + m.name);
            f.impl = h.impl;
            f.version = h.version;
            ++f.holders;
        }
    }
    if (!f.impl) return f;
    if (!VtableIn(exe, f.impl, slots))
        throw std::runtime_error(std::string(name) + " at " + Hex(f.impl) + " is not implemented by " + exe.name);
    notes.push_back(std::string(name) + " at " + Hex(f.impl) + ", " + VersionText(f.version) + ", from " +
                    std::to_string(f.holders) + " holder(s)");
    return f;
}

}  // namespace

std::vector<Module> GameModules() {
    std::vector<HMODULE> handles(1024);
    DWORD needed = 0;
    if (!EnumProcessModules(GetCurrentProcess(), handles.data(), static_cast<DWORD>(handles.size() * sizeof(HMODULE)), &needed))
        throw std::runtime_error("EnumProcessModules failed, error " + std::to_string(GetLastError()));
    handles.resize(std::min<std::size_t>(handles.size(), needed / sizeof(HMODULE)));
    const HMODULE exe = GetModuleHandleW(nullptr);
    std::vector<Module> out;
    for (const HMODULE h : handles)
        if (h != exe && GetProcAddress(h, "SetMasterDatabase")) out.push_back(MapModule(h));
    out.push_back(MapModule(exe));
    return out;
}

bool VtableIn(const Module& exe, std::uintptr_t object, std::size_t slots) {
    const auto vtable = Read<std::uint32_t>(object);
    if (!exe.Contains(object) || !vtable || !exe.InReadOnly(*vtable)) return false;
    for (std::size_t i = 0; i < slots; ++i) {
        const auto fn = Read<std::uint32_t>(*vtable + i * 4);
        if (!fn || !exe.Contains(*fn)) return false;
    }
    return true;
}

bool NamesItself(const Module& exe, std::uintptr_t entry, const char* name) {
    const std::optional<std::uintptr_t> start = ThroughThunk(entry);
    if (!start || !exe.Contains(*start)) return false;
    const std::uintptr_t fn = *start;
    std::vector<std::uintptr_t> texts;
    for (const std::uintptr_t t : FindBytes(exe, std::string(name) + std::string(1, '\0')))
        if (exe.InReadOnly(t)) texts.push_back(t);
    if (texts.empty()) return false;
    constexpr std::size_t kBody = 256;
    std::uint8_t body[kBody + 3];
    if (!Read(fn, body, sizeof body)) return false;
    for (std::size_t i = 0; i < kBody; ++i) {
        std::uint32_t v;
        std::memcpy(&v, body + i, 4);
        for (const std::uintptr_t t : texts) {
            if (v == t) return true;
            // The error reports hand the name over through a table of pointers.
            if (exe.Contains(v)) {
                const auto p = Read<std::uint32_t>(v);
                if (p && *p == t) return true;
            }
        }
    }
    return false;
}

namespace shape {

namespace {
bool At(const std::uint8_t* code, std::size_t n, std::size_t i, std::initializer_list<std::uint8_t> bytes) {
    if (i + bytes.size() > n) return false;
    std::size_t k = 0;
    for (const std::uint8_t b : bytes)
        if (code[i + k++] != b) return false;
    return true;
}
}  // namespace

std::optional<bool> ConstantBool(const std::uint8_t* code, std::size_t n) {
    if (At(code, n, 0, {0x32, 0xC0, 0xC3})) return false;
    if (At(code, n, 0, {0xB0, 0x01, 0xC3})) return true;
    return std::nullopt;
}

bool RefusesFourArguments(const std::uint8_t* code, std::size_t n) {
    constexpr std::size_t kWithin = 32;
    for (std::size_t i = 0; i < kWithin && i < n; ++i) {
        if (!At(code, n, i, {0xB8, 0x3C, 0x00, 0x00, 0x00})) continue;
        // The epilogue between them pops what the prologue pushed: a few bytes.
        for (std::size_t j = i + 5; j < i + 5 + 8 && j < kWithin; ++j)
            if (At(code, n, j, {0xC2, 0x10, 0x00})) return true;
    }
    return false;
}

bool LoadsFloatArgument(const std::uint8_t* code, std::size_t n) {
    for (std::size_t i = 0; i < 32 && i < n; ++i)
        if (At(code, n, i, {0xD9, 0x44, 0x24, 0x08})) return true;
    return false;
}

std::optional<std::int32_t> GameModeNone(const std::uint8_t* code, std::size_t n) {
    // mov edx,[esp+4]; mov [edx],ecx; xor eax,eax; ret, then
    // mov eax,[esp+4]; mov dword ptr [eax],imm32; xor eax,eax; ret.
    for (std::size_t i = 0; i < 40 && i < n; ++i) {
        if (!At(code, n, i, {0x8B, 0x54, 0x24, 0x04, 0x89, 0x0A, 0x33, 0xC0, 0xC3, 0x8B, 0x44, 0x24, 0x04, 0xC7, 0x00})) continue;
        if (!At(code, n, i + 19, {0x33, 0xC0, 0xC3})) return std::nullopt;
        std::int32_t v;
        std::memcpy(&v, code + i + 15, 4);
        return v;
    }
    return std::nullopt;
}

bool RunsConsoleString(const std::uint8_t* code, std::size_t n) {
    return At(code, n, 0, {0x8B, 0x44, 0x24, 0x04, 0x50, 0x6A, 0x00, 0x6A, 0xFF, 0xE8}) &&
           At(code, n, 14, {0x83, 0xC4, 0x0C, 0xC2, 0x04, 0x00});
}

bool RefusesInvalidNode(const std::uint8_t* code, std::size_t n) {
    for (std::size_t i = 0; i < 32 && i < n; ++i)
        if (At(code, n, i, {0x81, 0x7D, 0x0C, 0xFF, 0x00, 0x00, 0x00})) return true;
    return false;
}

bool ReadsConsoleFloat(const std::uint8_t* code, std::size_t n) {
    return At(code, n, 0, {0x8B, 0x44, 0x24, 0x04, 0x85, 0xC0, 0x75, 0x09, 0xD9, 0x05}) &&
           At(code, n, 14, {0xC2, 0x04, 0x00, 0xD9, 0x40, 0x1C, 0xC2, 0x04, 0x00});
}

}  // namespace shape

namespace {

constexpr std::size_t kShapeBytes = 48;

// The first bytes of the function at `fn`, through a jmp thunk; empty when they
// are not the executable's.
std::vector<std::uint8_t> CodeOf(const Module& exe, std::uintptr_t entry) {
    if (!exe.Contains(entry)) return {};
    const std::optional<std::uintptr_t> fn = ThroughThunk(entry);
    std::vector<std::uint8_t> code(kShapeBytes);
    if (!fn || !exe.Contains(*fn) || !exe.Contains(*fn + kShapeBytes - 1) || !Read(*fn, code.data(), code.size())) return {};
    return code;
}

// The first of `names` whose slot on the vtable of the object at `object` is
// not the engine's function of that name; nothing when every one is.
template <std::size_t N>
std::optional<lt::fear2::NamedSlot> Misnamed(const Module& exe, std::uintptr_t object, const lt::fear2::NamedSlot (&names)[N]) {
    const auto vtable = *Read<std::uint32_t>(object);
    for (const lt::fear2::NamedSlot& n : names) {
        const auto fn = Read<std::uint32_t>(vtable + n.slot * 4);
        if (!fn || !NamesItself(exe, *fn, n.name)) return n;
    }
    return std::nullopt;
}

std::vector<std::uint8_t> SlotCode(const Module& exe, std::uintptr_t object, std::size_t slot) {
    const auto vtable = Read<std::uint32_t>(object);
    if (!vtable) return {};
    const auto fn = Read<std::uint32_t>(*vtable + slot * 4);
    return fn ? CodeOf(exe, *fn) : std::vector<std::uint8_t>{};
}

std::vector<std::uint8_t> MemberCode(const Module& exe, std::uintptr_t object, std::size_t member) {
    const auto fn = Read<std::uint32_t>(object + member);
    return fn ? CodeOf(exe, *fn) : std::vector<std::uint8_t>{};
}

// Why F.E.A.R. 2's ILTModel at `model` is not the layout lt::fear2 gives;
// empty when it is.
std::string Fear2ModelRefused(const Module& exe, std::uintptr_t model) {
    if (const auto n = Misnamed(exe, model, lt::fear2::kModelNames))
        return std::string(lt::fear2::kModelName) + " slot " + std::to_string(n->slot) + " is not " + n->name;
    for (const std::size_t slot : lt::fear2::kPerNodeSlots) {
        const std::vector<std::uint8_t> code = SlotCode(exe, model, slot);
        if (!shape::RefusesInvalidNode(code.data(), code.size()))
            return std::string(lt::fear2::kModelName) + " slot " + std::to_string(slot) + " does not take a node";
    }
    return {};
}

}  // namespace

lt::FearLayout ReadFearLayout(const Module& exe, std::uintptr_t client, std::vector<std::string>& notes) {
    lt::FearLayout layout;
    const std::string name = lt::kClientName;

    // Perseus Mandate's extra console command moves every slot from
    // RunConsoleString on one later; the console-variable reads must agree.
    const std::size_t run = lt::client_slot::RunConsoleString;
    const auto runHere = SlotCode(exe, client, run), runNext = SlotCode(exe, client, run + 1);
    const bool here = shape::RunsConsoleString(runHere.data(), runHere.size());
    const bool next = shape::RunsConsoleString(runNext.data(), runNext.size());
    if (here == next)
        throw std::runtime_error(name + " slots " + std::to_string(run) + " and " + std::to_string(run + 1) +
                                 (here ? " both" : " neither") + " look like RunConsoleString");
    layout.later = here ? 0 : 1;
    // The slots past Count that the shift reaches must be the executable's too.
    if (!VtableIn(exe, client, lt::client_slot::Count + layout.later))
        throw std::runtime_error(name + "'s vtable does not reach slot " + std::to_string(lt::client_slot::Count + layout.later - 1) +
                                 " in " + exe.name);
    layout.getConsoleVariable = lt::client_slot::GetConsoleVariable + layout.later;
    layout.getConsoleVariableFloat = lt::client_slot::GetConsoleVariableFloat + layout.later;
    layout.isMultiplayerExe = lt::client_slot::IsMultiplayerExe + layout.later;
    const auto floatCode = SlotCode(exe, client, layout.getConsoleVariableFloat);
    if (!shape::ReadsConsoleFloat(floatCode.data(), floatCode.size()))
        throw std::runtime_error(name + " slot " + std::to_string(layout.getConsoleVariableFloat) +
                                 " is not GetConsoleVariableFloat, though RunConsoleString is at slot " +
                                 std::to_string(run + layout.later));

    const auto multiplayer = SlotCode(exe, client, layout.isMultiplayerExe);
    const auto answer = shape::ConstantBool(multiplayer.data(), multiplayer.size());
    layout.multiplayerExe = answer.has_value();

    // FindObjectsInBox and the slot after it trade places between the builds.
    const std::size_t box = lt::client_slot::FindObjectsInBox + layout.later;
    const auto first = SlotCode(exe, client, box), second = SlotCode(exe, client, box + 1);
    const bool atFirst = shape::RefusesFourArguments(first.data(), first.size());
    const bool atSecond = shape::RefusesFourArguments(second.data(), second.size());
    if (atFirst == atSecond)
        throw std::runtime_error(name + " slots " + std::to_string(box) + " and " + std::to_string(box + 1) +
                                 (atFirst ? " both" : " neither") + " look like FindObjectsInBox");
    layout.findObjectsInBox = atFirst ? box : box + 1;

    // As do GetCameraFOV and SetCameraFOV; the setter takes floats.
    const auto get = MemberCode(exe, client, lt::client_member::GetCameraFOV);
    const auto set = MemberCode(exe, client, lt::client_member::SetCameraFOV);
    if (get.empty() || set.empty())
        throw std::runtime_error(name + "'s camera field-of-view members do not point into " + exe.name);
    const bool getSets = shape::LoadsFloatArgument(get.data(), get.size());
    const bool setSets = shape::LoadsFloatArgument(set.data(), set.size());
    if (getSets == setSets)
        throw std::runtime_error(name + "'s camera field-of-view members at +" + std::to_string(lt::client_member::GetCameraFOV) +
                                 " and +" + std::to_string(lt::client_member::SetCameraFOV) + (getSets ? " both" : " neither") +
                                 " take floats; which one reads is not known");
    layout.getCameraFov = getSets ? lt::client_member::SetCameraFOV : lt::client_member::GetCameraFOV;

    layout.expansion = layout.later != 0 || layout.findObjectsInBox != lt::client_slot::FindObjectsInBox ||
                       layout.getCameraFov != lt::client_member::GetCameraFOV;

    // The expansions' engine needs the game mode to tell a match; elsewhere a
    // profile that reads it is refused at install when it is not recognised.
    const auto mode = MemberCode(exe, client, lt::client_member::GetGameMode);
    const auto none = shape::GameModeNone(mode.data(), mode.size());
    if (!none && (!layout.multiplayerExe || layout.expansion))
        throw std::runtime_error(name + " plays single player and multiplayer from one executable and its member at +" +
                                 std::to_string(lt::client_member::GetGameMode) +
                                 " is not GetGameMode as F.E.A.R. builds it, so a multiplayer match could not be told");
    layout.gameMode = none.has_value();
    layout.gameModeNone = none.value_or(0);

    notes.push_back(std::string("F.E.A.R. layout: slots from RunConsoleString ") +
                    (layout.later ? "one later (at " + std::to_string(run + 1) + ")" : std::string("where F.E.A.R. has them")) +
                    ", FindObjectsInBox at slot " + std::to_string(layout.findObjectsInBox) +
                    ", GetCameraFOV at +" + std::to_string(layout.getCameraFov) + ", " +
                    (layout.gameMode ? "GetGameMode at +" + std::to_string(lt::client_member::GetGameMode) +
                                           " (no game: " + std::to_string(layout.gameModeNone) + ")"
                                     : std::string("GetGameMode not recognised")) + ", " +
                    (layout.multiplayerExe ? std::string("IsMultiplayerExe answers ") + (*answer ? "true" : "false")
                                           : std::string("no IsMultiplayerExe (one executable for single player and multiplayer)")));
    return layout;
}

Interfaces FindInterfaces(const std::vector<Module>& modules, const Module& exe) {
    Interfaces out;
    const Found client = Resolve(modules, exe, lt::kClientName, lt::client_slot::Count, out.notes);
    if (!client.impl) return out;
    const Found renderer = Resolve(modules, exe, lt::kRendererName, lt::renderer_slot::Count, out.notes);
    if (!renderer.impl) throw std::runtime_error(std::string("the game code holds no connected ") + lt::kRendererName);
    if (client.version) {
        if (*client.version != lt::kClientVersion)
            throw std::runtime_error(std::string("the game code holds ") + lt::kClientName + " version " +
                                     std::to_string(*client.version) + "; this backend knows version " +
                                     std::to_string(lt::kClientVersion) + " (the F.E.A.R. 1.08 SDK) only");
        if (renderer.version != lt::kRendererVersion)
            throw std::runtime_error(std::string("the game code holds ") + lt::kRendererName + " " +
                                     VersionText(renderer.version) + "; this backend knows version " +
                                     std::to_string(lt::kRendererVersion) + " only");
        for (const std::size_t member : {lt::client_member::GetCameraFOV, lt::client_member::SetCameraFOV,
                                         lt::client_member::GetClientObject}) {
            const auto fn = Read<std::uint32_t>(client.impl + member);
            if (!fn || !exe.Contains(*fn))
                throw std::runtime_error(std::string(lt::kClientName) + "'s function member at +" + std::to_string(member) +
                                         " does not point into " + exe.name);
        }
        out.generation = lt::Generation::Fear;
        out.clientVersion = *client.version;
        out.fear = ReadFearLayout(exe, client.impl, out.notes);
    } else {
        if (renderer.version)
            throw std::runtime_error(std::string("the game code holds ") + lt::kClientName + " without a version but " +
                                     lt::kRendererName + " with " + VersionText(renderer.version));
        if (!VtableIn(exe, client.impl, lt::fear2::client_slot::Count) ||
            !VtableIn(exe, renderer.impl, lt::fear2::renderer_slot::Count))
            throw std::runtime_error(std::string("the unversioned ") + lt::kClientName + " or " + lt::kRendererName +
                                     " is shorter than F.E.A.R. 2's");
        if (const auto n = Misnamed(exe, client.impl, lt::fear2::kClientNames))
            throw std::runtime_error(std::string(lt::kClientName) + " slot " + std::to_string(n->slot) + " is not " + n->name +
                                     " as in F.E.A.R. 2; this layout is not one this backend knows");
        out.generation = lt::Generation::Fear2;
        out.notes.push_back("the unversioned holders and the engine's own names give F.E.A.R. 2's layout");
        const Found model = Resolve(modules, exe, lt::fear2::kModelName, lt::fear2::model_slot::Count, out.notes);
        if (!model.impl) out.modelRefused = std::string("the game code holds no connected ") + lt::fear2::kModelName;
        else if (model.version) out.modelRefused = std::string(lt::fear2::kModelName) + " carries a version, unlike F.E.A.R. 2's";
        else out.modelRefused = Fear2ModelRefused(exe, model.impl);
        if (out.modelRefused.empty()) out.model = model.impl;
        else out.notes.push_back(out.modelRefused + "; the character's head cannot be reached");
    }
    out.client = client.impl;
    out.renderer = renderer.impl;
    return out;
}

}  // namespace uht::lithtech
