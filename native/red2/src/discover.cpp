// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "discover.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>
#include <stdexcept>
#include <vector>

namespace uht::red2::found {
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

// The game's native names are ASCII.
std::string Narrow(const std::wstring& w) {
    std::string out;
    for (const wchar_t c : w) out += static_cast<char>(c);
    return out;
}

// How far before the name's push the registration builds the member pointer.
constexpr std::uint32_t kRegistrationReach = 0x40;

// The adjustment the registration stores at [ebp-10h] last before the name's
// push: an immediate, or a register the window shows is zero (xored, or the
// one the allocation's result was compared against for null).
std::optional<std::int32_t> AdjustBefore(const Image& image, std::uint32_t push) {
    const std::uint32_t from = push - kRegistrationReach;
    for (std::uint32_t at = push; at-- > from;) {
        const std::uint8_t* p = image.At(at);
        if (p[0] == 0xC7 && p[1] == 0x45 && p[2] == 0xF0) return image.I32(at + 3);
        if (p[0] != 0x89 || (p[1] & 0xC7) != 0x45 || p[2] != 0xF0) continue;
        const std::uint8_t reg = (p[1] >> 3) & 7;
        const std::uint8_t self = static_cast<std::uint8_t>(0xC0 | reg << 3 | reg);
        for (std::uint32_t z = from; z + 2 <= at; ++z) {
            const std::uint8_t* q = image.At(z);
            if ((q[0] == 0x33 || q[0] == 0x31) && q[1] == self) return 0;
            if (q[0] == 0x3B && q[1] == (0xC0 | reg) && z + 3 <= at && q[2] == 0x74) return 0;
        }
        return std::nullopt;
    }
    return std::nullopt;
}

}  // namespace

Native NativeNamed(const Image& image, const std::wstring& name) {
    const cameraunlock::memory::pe::Section& r = image.Rdata();
    const std::uint8_t* base = image.At(0);
    const std::size_t n = (name.size() + 1) * sizeof(wchar_t);
    std::optional<Native> found;
    for (std::uint32_t text = r.rva + 2; text + n <= r.rva + r.size; text += 2) {
        if (base[text - 1] != 0 || base[text - 2] != 0 || std::memcmp(base + text, name.c_str(), n) != 0) continue;
        for (const std::uint32_t push : cameraunlock::memory::pe::Pushes(image, text)) {
            const std::vector<std::uint32_t> stores = cameraunlock::memory::pe::FindAll(image, push - kRegistrationReach, kRegistrationReach, Pattern("C7 45 EC"));
            if (stores.empty()) continue;
            const std::uint32_t store = stores.back();
            const std::optional<std::uint32_t> fn = image.RvaOf(image.U32(store + 3));
            if (!fn || !image.Text().Contains(*fn)) continue;
            const std::optional<std::int32_t> adjust = AdjustBefore(image, push);
            if (!adjust) continue;
            if (found) throw std::runtime_error("the game registers two natives as " + Narrow(name));
            found = Native{*fn, *adjust, push};
        }
    }
    if (!found) throw std::runtime_error("the game registers no native as " + Narrow(name));
    return *found;
}

namespace {

// One option the game registers in one of its enums under the UTF-16
// `name`: the registration pushes the name, makes a CName of it, then hands
// the enum global (loaded into edx), the name and the option's value (set in
// eax by one of three short forms) to the enum's add function.
struct EnumOption {
    std::uint32_t value = 0, enumGlobal = 0, add = 0;
};

EnumOption EnumOptionNamed(const Image& image, const std::wstring& name) {
    const cameraunlock::memory::pe::Section& r = image.Rdata();
    const std::uint8_t* base = image.At(0);
    const std::size_t n = (name.size() + 1) * sizeof(wchar_t);
    std::vector<EnumOption> found;
    for (std::uint32_t text = r.rva + 2; text + n <= r.rva + r.size; text += 2) {
        if (base[text - 1] != 0 || base[text - 2] != 0 || std::memcmp(base + text, name.c_str(), n) != 0) continue;
        for (const std::uint32_t push : cameraunlock::memory::pe::Pushes(image, text)) {
            const std::optional<std::uint32_t> handed = Find(image, push + 5, 0x20, Pattern("8B 15 ?? ?? ?? ?? 8D 45 FC 50"));
            if (!handed) continue;
            const std::uint32_t v = *handed + 10;
            const std::uint8_t* p = image.At(v);
            std::uint32_t call = 0;
            EnumOption o;
            if (Pattern("33 C0 40 E8").At(p)) {
                o.value = 1;
                call = v + 3;
            } else if (Pattern("6A ?? 58 E8").At(p)) {
                o.value = static_cast<std::uint32_t>(static_cast<std::int8_t>(p[1]));
                call = v + 3;
            } else if (Pattern("B8 ?? ?? ?? ?? E8").At(p)) {
                o.value = image.U32(v + 1);
                call = v + 5;
            } else {
                continue;
            }
            o.enumGlobal = image.U32(*handed + 2);
            o.add = Rel32(image, call + 1);
            found.push_back(o);
        }
    }
    if (found.size() != 1)
        throw std::runtime_error("the game registers " + std::to_string(found.size()) + " enum options as " + Narrow(name) + ", not one");
    return found[0];
}

// The offset a disp8 at `at` names, refusing a negative one.
std::uint32_t Disp8Offset(const Image& image, std::uint32_t at, const char* what) {
    const std::uint8_t d = *image.At(at);
    if (d >= 0x80) throw std::runtime_error(std::string(what) + " is read at a negative offset (" + Hex(at) + ")");
    return d;
}

// The frame's code pointer as the native at `at` steps it past its
// parameters: `inc dword [r + n]` with r the frame it loaded from [ebp+8]
// (`mov r, [ebp+8]` at `load`).
std::optional<std::uint32_t> FrameCode(const Image& image, std::uint32_t load, std::uint32_t inc) {
    const std::uint8_t* l = image.At(load);
    const std::uint8_t* i = image.At(inc);
    if (l[0] != 0x8B || (l[1] & 0xC7) != 0x45 || l[2] != 0x08) return std::nullopt;
    const std::uint8_t frame = (l[1] >> 3) & 7;
    if (i[0] != 0xFF || i[1] != (0x40 | frame)) return std::nullopt;
    const std::uint32_t code = i[2];
    if (code >= 0x80 || code + sizeof(std::uint32_t) > kScriptFrameBytes) return std::nullopt;
    return code;
}

// A native the backend calls with a frame of its own: one that takes no
// parameters steps the frame's code past them (`inc dword [frame + n]`) before it reads anything else of the frame.
Native Callable(Native n, const Image& image, const std::wstring& name) {
    const std::optional<std::uint32_t> code = Pattern("55 8B EC").At(image.At(n.rva)) ? FrameCode(image, n.rva + 3, n.rva + 6) : std::nullopt;
    if (!code) throw std::runtime_error(Narrow(name) + " (" + Hex(n.rva) + ") does not start the way a native without parameters does");
    if (n.adjust != 0) throw std::runtime_error(Narrow(name) + " is registered with a this adjustment");
    n.frameCode = *code;
    return n;
}

Native CallableNamed(const Image& image, const std::wstring& name) { return Callable(NativeNamed(image, name), image, name); }

enum class Operand { Byte, Dword };

// The operand at `operand` of the native when it starts with `shape`.
std::uint32_t FieldInNative(const Image& image, const std::wstring& name, const char* shape, std::uint32_t operand, Operand size) {
    const Native n = CallableNamed(image, name);
    if (!Pattern(shape).At(image.At(n.rva)))
        throw std::runtime_error(Narrow(name) + " (" + Hex(n.rva) + ") does not read its field the expected way");
    return size == Operand::Byte ? *image.At(n.rva + operand) : image.U32(n.rva + operand);
}

// The first of the `call rel32`s in [from, from + span) whose target starts with `shape`.
std::optional<std::uint32_t> CallTo(const Image& image, std::uint32_t from, std::uint32_t span, const Pattern& shape) {
    for (std::uint32_t at = from; at + 5 <= from + span; ++at) {
        if (*image.At(at) != 0xE8) continue;
        const std::uint32_t target = Rel32(image, at + 1);
        if (image.Text().Contains(target, shape.Size()) && shape.At(image.At(target))) return target;
    }
    return std::nullopt;
}

// A slot that only frames a jump on (`push ebp; mov ebp, esp; pop ebp; jmp`)
// or jumps, followed to where it goes.
std::uint32_t Past(const Image& image, std::uint32_t fn) {
    if (Pattern("55 8B EC 5D E9").At(image.At(fn))) fn = Rel32(image, fn + 5);
    return cameraunlock::memory::pe::Through(image, fn);
}

std::uint32_t PrimaryVtable(const Rtti& rtti, const char* cls) {
    const auto vtables = rtti.Vtables(cls);
    if (vtables.empty() || vtables.front().offset != 0) throw std::runtime_error(std::string("the game has no vtable for ") + cls);
    return vtables.front().rva;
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
    bool gameAtStart = false;
    for (const Rtti::Base& b : rtti.Bases(".?AVCWitcherGame@@")) {
        if (b.name == ".?AVCGame@@" && b.mdisp == 0) gameAtStart = true;
        if (b.name == ".?AVIViewportHook@@" && b.mdisp != static_cast<std::int32_t>(v.hookInGame))
            throw std::runtime_error("IViewportHook sits elsewhere in CWitcherGame than in CGame");
    }
    if (!gameAtStart) throw std::runtime_error("CWitcherGame does not start with CGame");

    // CGame's calculation: when the active camera's holder and its component
    // are there, the aspect from the viewport's width and height, then the
    // component's virtual that fills the camera, called with (camera, viewport).
    static const Pattern calc("55 8B EC 8B 41 ?? 85 C0 74 ?? 8B 08 85 C9 74 ?? 8B 45 08 8B 50 0C DB 40 0C");
    static const Pattern fill("8B 11 50 FF 75 0C D9 99 ?? ?? ?? ?? FF 92 ?? ?? ?? ?? 5D C2 08 00");
    const std::uint32_t gameVtable = rtti.VtableAt(".?AVCGame@@", v.hookInGame);
    const std::uint32_t witcherVtable = rtti.VtableAt(".?AVCWitcherGame@@", v.hookInGame);
    std::optional<std::uint32_t> fillSlot;
    for (unsigned i = 0; i < 32; ++i) {
        const std::optional<std::uint32_t> fn = rtti.Slot(gameVtable, i);
        if (!fn) break;
        if (!calc.At(image.At(*fn))) continue;
        const std::optional<std::uint32_t> call = Find(image, *fn, 0x60, fill);
        if (!call) continue;
        if (v.calc) throw std::runtime_error("two of CGame's IViewportHook functions read like the camera calculation");
        const std::optional<std::uint32_t> witcher = rtti.Slot(witcherVtable, i);
        if (!witcher || Past(image, *witcher) != *fn)
            throw std::runtime_error("CWitcherGame's IViewportHook slot " + std::to_string(i) + " does not run CGame's camera calculation");
        v.calc = *fn;
        v.cameras = *image.At(*fn + 5);
        fillSlot = image.U32(*call + 14);
    }
    if (!v.calc) throw std::runtime_error("none of CGame's IViewportHook functions reads like the camera calculation");

    // The component's fill passes the viewport's width and height on to the
    // virtual that builds the camera, which sets it through the render camera's setter.
    const std::uint32_t component = PrimaryVtable(rtti, ".?AVCCameraComponent@@");
    const std::optional<std::uint32_t> filler = rtti.Slot(component, *fillSlot / 4);
    static const Pattern pass("55 8B EC 8B 45 0C FF 70 10 8B 11 FF 70 0C FF 75 08 FF 92");
    if (!filler || *fillSlot % 4 || !pass.At(image.At(*filler)))
        throw std::runtime_error("CCameraComponent's camera fill (slot " + Hex(*fillSlot) + ") does not pass the viewport's size on the expected way");
    const std::uint32_t buildSlot = image.U32(*filler + 19);
    const std::optional<std::uint32_t> build = rtti.Slot(component, buildSlot / 4);
    if (!build || buildSlot % 4) throw std::runtime_error("CCameraComponent has no camera build at slot " + Hex(buildSlot));
    static const Pattern setter(
        "55 8B EC ?? ?? ?? ?? F3 0F 11 43 ?? ?? ?? ?? ?? ?? F3 0F 11 43 ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? "
        "8D 7B ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? F3 0F 11 43 ?? ?? ?? ?? ?? ?? F3 0F 11 43 ?? ?? ?? ?? ?? ?? F3 0F 11 43 ?? E8");
    const std::optional<std::uint32_t> set = CallTo(image, *build, 0x400, setter);
    if (!set) throw std::runtime_error("CCameraComponent's camera build (" + Hex(*build) + ") does not call the render camera's setter");
    if (!Find(image, *set, 0x200, Pattern("5B 5D C2 14 00")))
        throw std::runtime_error("The render camera's setter (" + Hex(*set) + ") does not return popping its five stack arguments");
    v.setter = *set;
    Camera& c = v.camera;
    c.fov = *image.At(*set + 11);
    c.aspect = *image.At(*set + 21);
    c.rotation = *image.At(*set + 49);
    c.nearPlane = *image.At(*set + 64);
    c.farPlane = *image.At(*set + 74);
    c.extra = *image.At(*set + 84);
    // The position (eax = the first pointer) goes in float by float, `fld
    // [eax+4k]` then `fstp [ebx+p+4k]`, from +0x16, between the setter's
    // other moves.
    const auto storedAt = [&](std::uint32_t at) -> std::optional<std::uint32_t> {
        const std::uint8_t* p = image.At(at);
        if (p[0] != 0xD9) return std::nullopt;
        if (p[1] == 0x1B) return 0;
        if (p[1] == 0x5B) return p[2];
        return std::nullopt;
    };
    static const Pattern position("D9 00 ?? ?? ?? ?? ?? D9 ?? D9 40 04 ?? D9 ?? ?? ?? D9 40 08 ?? ?? D9 ?? ?? ?? ?? ?? D9 40 0C ?? D9 ?? ??");
    const std::optional<std::uint32_t> first = position.At(image.At(*set + 0x16)) ? storedAt(*set + 0x1D) : std::nullopt;
    if (!first || storedAt(*set + 0x23) != *first + 4 || storedAt(*set + 0x2C) != *first + 8 || storedAt(*set + 0x36) != *first + 12)
        throw std::runtime_error("The render camera's setter (" + Hex(*set) + ") does not copy the position float by float the expected way");
    c.position = *first;
    const std::optional<std::uint32_t> cleared = Find(image, *set + 85, 0x80, Pattern("83 A3 ?? ?? ?? ?? 00 83 A3 ?? ?? ?? ?? 00"));
    if (!cleared) throw std::runtime_error("The render camera's setter (" + Hex(*set) + ") does not clear its two kept fields the expected way");
    c.kept[0] = image.U32(*cleared + 2);
    c.kept[1] = image.U32(*cleared + 9);
    return v;
}

Gates FindGates(const Image& image, const Rtti& rtti) {
    Gates g;
    g.paused = CallableNamed(image, L"IsPaused");
    g.activelyPaused = CallableNamed(image, L"IsActivelyPaused");
    g.blackscreen = CallableNamed(image, L"IsBlackscreen");
    g.nonGameplayScene = CallableNamed(image, L"IsCurrentlyPlayingNonGameplayScene");
    g.freeCamera = CallableNamed(image, L"IsFreeCameraEnabled");
    g.staticCamera = CallableNamed(image, L"IsAnyStaticCameraActive");
    g.world = FieldInNative(image, L"GetWorld", "55 8B EC 8B 45 08 FF 40 ?? 8B 41 ?? 56 57 85 C0", 11, Operand::Byte);
    g.parent = FieldInNative(image, L"GetParent", "55 8B EC 8B 45 08 FF 40 ?? 8B 41 ?? 56 8D 75 08 E8", 11, Operand::Byte);
    g.gameCamera = PrimaryVtable(rtti, ".?AVCCamera@@");
    return g;
}

Player FindPlayer(const Image& image) {
    Player p;
    p.player = FieldInNative(image, L"GetPlayer", "55 8B EC 8B 45 08 FF 40 ?? 8B 81 ?? ?? ?? ?? 56 8D 75 08 E8", 11, Operand::Dword);
    p.alive = FieldInNative(image, L"IsAlive", "55 8B EC 8B 45 08 FF 40 ?? 8B 45 0C 85 C0 74 ?? 8A 89 ?? ?? ?? ?? 88 08", 18, Operand::Dword);
    p.stateName = CallableNamed(image, L"GetCurrentStateName");
    // A registration makes the name it pushes into a CName straight after:
    // `push name; push eax; ...; call create`, a stdcall (out, text).
    const std::optional<std::uint32_t> create = CallTo(image, p.stateName.registration + 5, 0x10, Pattern("55 8B EC 6A 00 FF 75 0C E8"));
    if (!create) throw std::runtime_error("GetCurrentStateName's registration does not make its CName the expected way");
    if (!Find(image, *create, 0x40, Pattern("5D C2 08 00")))
        throw std::runtime_error("the CName create (" + Hex(*create) + ") does not return popping its two arguments");
    p.nameCreate = *create;
    return p;
}

Head FindHead(const Image& image) {
    Head h;
    const Native index = NativeNamed(image, L"GetBoneIndex");
    const std::optional<std::uint32_t> byName = Find(image, index.rva, 0x80,
                                                     Pattern("8B 07 8B CF ?? ?? ?? FF 90 ?? ?? ?? ?? ?? ?? ?? ?? 8B 10 8B C8 FF 92 ?? ?? ?? ?? 8B F0 "
                                                             "?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? 8B 16 ?? 8B CE FF 52 ??"));
    if (!byName) throw std::runtime_error("CEntity.GetBoneIndex does not look its bone up the expected way");
    h.animated = image.U32(*byName + 9);
    h.skeleton = image.U32(*byName + 23);
    h.boneByName = *image.At(*byName + 53);
    const Native matrix = NativeNamed(image, L"GetBoneWorldMatrixByIndex");
    const std::optional<std::uint32_t> world = Find(image, matrix.rva, 0x80,
                                                    Pattern("FF 90 ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? 8B 10 8B C8 FF 92 ?? ?? ?? ?? ?? ?? ?? ?? "
                                                            "?? ?? ?? ?? 8B 10 ?? ?? ?? ?? ?? 8B C8 FF 52 ??"));
    if (!world) throw std::runtime_error("CEntity.GetBoneWorldMatrixByIndex does not read its bone the expected way");
    if (image.U32(*world + 2) != h.animated || image.U32(*world + 23) != h.skeleton)
        throw std::runtime_error("CEntity.GetBoneIndex and GetBoneWorldMatrixByIndex reach the skeleton through different slots");
    h.boneMatrix = *image.At(*world + 46);
    if (index.adjust != 0 || matrix.adjust != 0) throw std::runtime_error("CEntity's bone natives are registered with a this adjustment");
    return h;
}

// The result CWorld.StaticTrace hands the trace, read off the native: once
// it has a physics world (past the branch that ends `setup`) it pushes the
// trace's three stack arguments, sets dwords of its frame to zero, one (a
// float constant), -1 and 0, points esi at the result and calls the trace.
// After it, it copies the hit's position Vector float by float through the
// pointer it keeps for its position out parameter and the normal through
// ebx, the normal out parameter. Offsets are taken from esp where the hit
// path starts, which the trace gives back by popping its 12 bytes of
// arguments.
void ReadTraceResult(const Image& image, std::uint32_t native, std::uint32_t setup, Trace& t) {
    const auto fail = [&](std::uint32_t at, const char* what) {
        return std::runtime_error("CWorld.StaticTrace (" + Hex(native) + ") " + what + " at " + Hex(at));
    };
    // sub esp, frame: the native's frame, which holds the whole result.
    if (!Pattern("55 8B EC 83 E4 F0 81 EC").At(image.At(native))) throw fail(native, "does not set up an aligned frame");
    const std::uint32_t frame = image.U32(native + 8);
    if (frame > kTraceResultBytes) throw fail(native, "has a frame larger than the result the backend sets up");
    std::uint32_t at = setup + 30 + static_cast<std::uint32_t>(static_cast<std::int32_t>(static_cast<std::int8_t>(*image.At(setup + 29))));
    std::int32_t depth = 0;
    std::optional<std::int32_t> result;
    std::map<int, std::uint32_t> xmm;
    std::map<std::int32_t, std::uint32_t> stored;
    const auto stackDisp = [&](const std::uint8_t* p, bool wide) {
        return wide ? static_cast<std::int32_t>(image.U32(static_cast<std::uint32_t>(p - image.At(0)))) : static_cast<std::int32_t>(static_cast<std::int8_t>(p[0]));
    };
    for (const std::uint32_t end = at + 0x100;; ) {
        if (at >= end) throw fail(at, "does not reach the trace's call");
        const std::uint8_t* p = image.At(at);
        if (p[0] == 0xE8) {
            if (Rel32(image, at + 1) != t.fn) throw fail(at, "calls something else before the trace");
            at += 5;
            break;
        }
        if (p[0] >= 0x50 && p[0] <= 0x57) {
            depth += 4;
            at += 1;
        } else if (p[0] == 0xFF && p[1] == 0x74 && p[2] == 0x24) {
            depth += 4;
            at += 4;
        } else if (p[0] == 0x0F && p[1] == 0x57 && (p[2] & 0xC0) == 0xC0 && ((p[2] >> 3) & 7) == (p[2] & 7)) {
            xmm[p[2] & 7] = 0;
            at += 3;
        } else if (p[0] == 0xF3 && p[1] == 0x0F && p[2] == 0x10 && (p[3] & 0xC7) == 0x05) {
            const std::optional<std::uint32_t> constant = image.RvaOf(image.U32(at + 4));
            if (!constant || !image.Rdata().Contains(*constant, 4)) throw fail(at, "loads a float from outside .rdata");
            xmm[(p[3] >> 3) & 7] = image.U32(*constant);
            at += 8;
        } else if (p[0] == 0x83 && (p[1] == 0x8C || p[1] == 0xA4 || p[1] == 0x4C || p[1] == 0x64) && p[2] == 0x24) {
            const bool wide = p[1] == 0x8C || p[1] == 0xA4;
            const std::int32_t d = stackDisp(p + 3, wide);
            const std::uint8_t imm = p[wide ? 7 : 4];
            const bool orAll = (p[1] & 0x38) == 0x08 && imm == 0xFF;
            const bool andNone = (p[1] & 0x38) == 0x20 && imm == 0;
            if (!orAll && !andNone) throw fail(at, "sets a dword of its result to something other than -1 or 0");
            stored[d - depth] = orAll ? 0xFFFFFFFFu : 0;
            at += wide ? 8 : 5;
        } else if (p[0] == 0x8D && (p[1] == 0x74 || p[1] == 0xB4) && p[2] == 0x24) {
            result = stackDisp(p + 3, p[1] == 0xB4) - depth;
            at += p[1] == 0xB4 ? 7 : 4;
        } else if (p[0] == 0xF3 && p[1] == 0x0F && p[2] == 0x11 && (p[3] & 0xC7) == 0x44 && p[4] == 0x24) {
            const auto value = xmm.find((p[3] >> 3) & 7);
            if (value == xmm.end()) throw fail(at, "stores a float it did not set");
            stored[stackDisp(p + 5, false) - depth] = value->second;
            at += 6;
        } else if (p[0] == 0xF3 && p[1] == 0x0F && p[2] == 0x11 && (p[3] & 0xC7) == 0x84 && p[4] == 0x24) {
            const auto value = xmm.find((p[3] >> 3) & 7);
            if (value == xmm.end()) throw fail(at, "stores a float it did not set");
            stored[stackDisp(p + 5, true) - depth] = value->second;
            at += 9;
        } else {
            throw fail(at, "sets up the trace's result in a way the backend does not read");
        }
    }
    if (!result || depth != 12) throw fail(at, "does not point esi at its result and push three arguments");
    for (const auto& [offset, value] : stored) {
        if (offset < *result || offset + 4 > *result + static_cast<std::int32_t>(frame)) throw fail(at, "sets a dword outside its result");
        t.initial.emplace_back(static_cast<std::uint32_t>(offset - *result), value);
    }
    // The copy out, esp back where the hit path started.
    std::map<std::int32_t, std::int32_t> position, normal;  // by the float's place in the Vector, from where in the frame
    bool ecxIsPosition = false;
    std::optional<std::int32_t> loaded;
    for (const std::uint32_t end = at + 0x80;; ) {
        if (at >= end) throw fail(at, "does not copy the hit's position and normal out the expected way");
        const std::uint8_t* p = image.At(at);
        if (p[0] == 0x85 && p[1] == 0xC9) break;
        if (p[0] == 0x8B && p[1] == 0x4C && p[2] == 0x24) {
            ecxIsPosition = true;
            at += 4;
        } else if (p[0] == 0x8B && p[1] == 0x4D) {
            ecxIsPosition = false;
            at += 3;
        } else if (p[0] == 0xF3 && p[1] == 0x0F && p[2] == 0x10 && (p[3] == 0x44 || p[3] == 0x84) && p[4] == 0x24) {
            loaded = stackDisp(p + 5, p[3] == 0x84);
            at += p[3] == 0x84 ? 9 : 6;
        } else if (p[0] == 0xF3 && p[1] == 0x0F && p[2] == 0x11 && (p[3] == 0x01 || p[3] == 0x41 || p[3] == 0x03 || p[3] == 0x43)) {
            const bool toEcx = p[3] == 0x01 || p[3] == 0x41;
            const std::int32_t k = (p[3] & 0x40) ? static_cast<std::int8_t>(p[4]) : 0;
            if (!loaded || (toEcx && !ecxIsPosition)) throw fail(at, "copies out a float it did not load from its result");
            (toEcx ? position : normal)[k] = *loaded;
            loaded.reset();
            at += (p[3] & 0x40) ? 5 : 4;
        } else {
            throw fail(at, "copies the hit out in a way the backend does not read");
        }
    }
    const auto vector = [&](const std::map<std::int32_t, std::int32_t>& v, const char* what) {
        for (std::int32_t k = 0; k < 4; ++k)
            if (!v.count(4 * k) || v.at(4 * k) != v.at(0) + 4 * k) throw fail(at, what);
        if (v.size() != 4 || v.at(0) < *result || v.at(0) + 16 > *result + static_cast<std::int32_t>(frame)) throw fail(at, what);
        return static_cast<std::uint32_t>(v.at(0) - *result);
    };
    t.positionAt = vector(position, "does not copy out the position as one Vector from its result");
    t.normalAt = vector(normal, "does not copy out the normal as one Vector from its result");
}

Trace FindTrace(const Image& image) {
    Trace t;
    const Native trace = NativeNamed(image, L"StaticTrace");
    if (trace.adjust != 0) throw std::runtime_error("CWorld.StaticTrace is registered with a this adjustment");
    // The layer is set before the parameters are read, so it stands when the
    // script leaves it out; then the physics world is read from the world.
    const std::optional<std::uint32_t> setup =
        Find(image, trace.rva, 0x400, Pattern("C7 44 24 ?? ?? ?? ?? ?? E8 ?? ?? ?? ?? FF 46 ?? 8B 44 24 ?? 8B 80 ?? ?? ?? ?? 85 C0 75"));
    if (!setup) throw std::runtime_error("CWorld.StaticTrace does not set its default layer and read the physics world the expected way");
    t.layer = image.U32(*setup + 4);
    t.physics = image.U32(*setup + 22);
    // The trace: a frame of its own on ebx, the first point (aligned) and the
    // layer from the stack, the second point from edi.
    static const Pattern shape("53 8B DC 51 51 83 E4 F0 83 C4 04 55 8B 6B 04 89 6C 24 04 8B EC");
    const std::optional<std::uint32_t> fn = CallTo(image, *setup, 0x200, shape);
    if (!fn) throw std::runtime_error("CWorld.StaticTrace does not call the physics world's trace the expected way");
    const std::optional<std::uint32_t> first = Find(image, *fn, 0x60, Pattern("8B 43 0C"));
    if (!first || !Find(image, *first, 0x20, Pattern("0F 28 00")) || !Find(image, *fn, 0x60, Pattern("8B 43 10")) ||
        !Find(image, *fn, 0x60, Pattern("8B 43 08")) || !Find(image, *fn, 0x60, Pattern("0F 28 07")) ||
        !Find(image, *fn, 0x200, Pattern("F3 0F 11 46")))
        throw std::runtime_error("the physics world's trace (" + Hex(*fn) + ") does not take its points and layer the expected way");
    if (!Find(image, *fn, 0x200, Pattern("8B E5 5D 8B E3 5B C2 0C 00")))
        throw std::runtime_error("the physics world's trace (" + Hex(*fn) + ") does not return popping its three stack arguments");
    t.fn = *fn;
    ReadTraceResult(image, trace.rva, *setup, t);
    return t;
}

LookAt FindLookAt(const Image& image, const Rtti& rtti) {
    LookAt l;
    const Native native = NativeNamed(image, L"EnableStaticLookAt");
    if (native.adjust != 0) throw std::runtime_error("CActor.EnableStaticLookAt is registered with a this adjustment");
    const std::uint8_t* fn = image.At(native.rva);
    // The parameters read: the target Vector into [esp+v], then the duration
    // into [esp+d], each through lea eax, [esp+x]; push eax; push [esi+8].
    // Then, with the request at [esp+r] once the constructor has popped the 0
    // pushed for it, the duration and the target's x, y and z are copied in,
    // edi pushed, the vtable stored, the target's w copied, the request handed
    // on and its member let go. The copies are nine movss through
    // [esp+disp8] from +0x4D, a load and a store in turn.
    const auto copies = [&] {
        for (std::uint32_t i = 0; i < 9; ++i) {
            const std::uint8_t* p = fn + 0x4D + 6 * i;
            if (p[0] != 0xF3 || p[1] != 0x0F || p[2] != (i % 2 ? 0x11 : 0x10) || p[3] != 0x44 || p[4] != 0x24) return false;
        }
        return true;
    };
    if (!Pattern("55 8B EC 83 E4 F0").At(fn) || !Pattern("8D 44 24 ?? 50 FF 76 08").At(fn + 0x0E) ||
        !Pattern("8D 44 24 ?? 50 FF 76 08").At(fn + 0x27) || !Pattern("FF 46 ?? 6A 00 6A ?? 58 8D 74 24 ?? E8").At(fn + 0x3C) || !copies() ||
        !Pattern("57 C7 44 24 ?? ?? ?? ?? ?? F3 0F 11 44 24 ?? E8 ?? ?? ?? ?? 8D 44 24 ?? E8").At(fn + 0x83))
        throw std::runtime_error("CActor.EnableStaticLookAt (" + Hex(native.rva) + ") does not build its request the expected way");
    const auto disp = [&](std::uint32_t at) { return static_cast<int>(static_cast<std::int8_t>(*image.At(native.rva + at))); };
    const int vector = disp(0x11), duration = disp(0x2A);
    const int request = disp(0x47) - 4;
    // The game's own request runs past what the native writes, so the
    // backend's copy keeps half its room past the duration.
    const auto field = [&](int esp, const char* what) {
        if (esp < request || esp - request + 4 > static_cast<int>(kLookAtRequestBytes / 2))
            throw std::runtime_error(std::string("CActor.EnableStaticLookAt puts the ") + what + " outside its request");
        return static_cast<std::uint32_t>(esp - request);
    };
    if (disp(0x52) != duration || disp(0x5E) != vector || disp(0x6A) != vector + 4 || disp(0x76) != vector + 8 || disp(0x82) != vector + 12)
        throw std::runtime_error("CActor.EnableStaticLookAt does not copy the target and duration it reads into its request");
    l.durationAt = field(disp(0x58), "duration");
    l.targetAt = field(disp(0x64), "target");
    if (field(disp(0x70), "target's y") != l.targetAt + 4 || field(disp(0x7C), "target's z") != l.targetAt + 8 ||
        field(disp(0x91) - 4, "target's w") != l.targetAt + 12 || disp(0x87) - 4 != request)
        throw std::runtime_error("CActor.EnableStaticLookAt does not lay its request's target out as a Vector after its vtable at +0");
    l.memberAt = field(disp(0x9A), "member it lets go");
    l.source = *image.At(native.rva + 0x42);
    if (l.source == 1 || l.source == 3)
        throw std::runtime_error("CActor.EnableStaticLookAt passes source " + std::to_string(l.source) +
                                 ", one the look-at controller takes whatever is active");
    l.construct = Rel32(image, native.rva + 0x49);
    const std::optional<std::uint32_t> vtable = image.RvaOf(image.U32(native.rva + 0x88));
    if (!vtable || !image.Rdata().Contains(*vtable)) throw std::runtime_error("CActor.EnableStaticLookAt's request vtable is not in .rdata");
    l.vtable = *vtable;
    l.handOn = Rel32(image, native.rva + 0x93);
    l.destroyMember = cameraunlock::memory::pe::Through(image, Rel32(image, native.rva + 0x9C));
    const std::optional<std::uint32_t> delay = Find(image, l.construct, 0x60, Pattern("F3 0F 11 46 ?? 8B C6 5D C2 04 00"));
    if (!Pattern("55 8B EC 0F 57 C0 89 46 04 8B 45 08 89 46 08").At(image.At(l.construct)) || !delay)
        throw std::runtime_error("the look-at request's constructor (" + Hex(l.construct) +
                                 ") does not store the source at +4, the target type at +8 and then its delay the expected way");
    l.delayAt = *image.At(*delay + 4);
    if (l.delayAt < 0x0C) throw std::runtime_error("the look-at request's constructor stores its delay over its source or target type");
    if (l.delayAt + 4 > l.memberAt || l.memberAt + 4 > l.targetAt || l.targetAt + 16 > l.durationAt)
        throw std::runtime_error("the look-at request's delay, member, target and duration are not laid out one after another");
    if (!Pattern("55 8B EC 51 8B 06 8B CE FF 10 84 C0 74 ?? 8B 45 08 56 05 ?? ?? ?? ?? E8").At(image.At(l.handOn)))
        throw std::runtime_error("the look-at hand-on (" + Hex(l.handOn) + ") does not check the request and give it to the actor's controller the expected way");
    l.controller = image.U32(l.handOn + 0x13);
    // The controller's add asks whether it takes the request before it builds the item.
    const std::uint32_t add = Rel32(image, l.handOn + 0x18);
    if (!Pattern("55 8B EC 51 56 57 FF 75 08 8B F0 E8 ?? ?? ?? ?? 84 C0 74 18").At(image.At(add)))
        throw std::runtime_error("the look-at controller's add (" + Hex(add) + ") does not ask first whether it takes the request");
    // Sources 1 and 3 always pass; any other is turned down when an active item matches it.
    const std::uint32_t takes = Rel32(image, add + 0xC);
    if (!Pattern("55 8B EC ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? 83 F9 01 74 ?? 83 F9 03 74 ?? "
                 "?? ?? 39 7E ?? ?? ?? 8B 46 ?? 8B 04 B8 ?? ?? E8")
             .At(image.At(takes)))
        throw std::runtime_error("the look-at controller's check (" + Hex(takes) + ") does not walk its active items the expected way");
    l.count = *image.At(takes + 0x29);
    l.list = *image.At(takes + 0x2E);
    // An item matches when it has a target, its source is the request's (the
    // request's +4, where its constructor stores the source) and its target's
    // type is the request's. The target and source offsets are read off the
    // match's compares.
    const std::uint32_t matches = Rel32(image, takes + 0x35);
    if (!Pattern("83 78 ?? 00 75 03 32 C0 C3 8B 50 ?? 3B 51 04 75 15").At(image.At(matches)))
        throw std::runtime_error("the look-at item match (" + Hex(matches) + ") does not read the item's target and source");
    l.itemTarget = Disp8Offset(image, matches + 2, "the look-at item's target");
    l.itemSource = Disp8Offset(image, matches + 11, "the look-at item's source");
    // The item's update (esi = item) adds the frame's time to the item's
    // seconds and ends it when they pass its duration; the seconds' offset is
    // read off the load and the store back.
    const std::vector<std::uint32_t> updates =
        FindAll(image, image.Text().rva, image.Text().size,
                Pattern("F3 0F 10 4E ?? 0F 2F 0D ?? ?? ?? ?? 76 ?? F3 0F 10 46 ?? F3 0F 58 45 08 0F 2F C1 F3 0F 11 46 ??"));
    if (updates.size() != 1)
        throw std::runtime_error("the look-at item's update, which runs its seconds up to its duration, is found " + std::to_string(updates.size()) +
                                 " times, not once");
    if (*image.At(updates[0] + 18) != *image.At(updates[0] + 31) || *image.At(updates[0] + 18) == *image.At(updates[0] + 4))
        throw std::runtime_error("the look-at item's update (" + Hex(updates[0]) + ") does not store its seconds back where it read them, apart from its duration");
    l.itemSeconds = Disp8Offset(image, updates[0] + 18, "the look-at item's seconds");
    if (l.itemSeconds == l.itemTarget || l.itemSeconds == l.itemSource || l.itemTarget == l.itemSource)
        throw std::runtime_error("the look-at item's target, source and seconds share an offset");
    // The point target's constructor (eax = target, ecx = the point): `fld
    // [ecx]; mov dword [eax], vtable; fstp [eax+point]`.
    const std::vector<std::uint32_t> points = FindAll(
        image, image.Text().rva, image.Text().size,
        Pattern("D9 01 C7 00 ?? ?? ?? ?? D9 58 ??"));
    l.pointTarget = rtti.VtableAt(".?AVCLookAtTargetStatic@@", 0);
    std::vector<std::uint32_t> constructors;
    for (const std::uint32_t at : points)
        if (image.RvaOf(image.U32(at + 4)) == l.pointTarget) constructors.push_back(at);
    if (constructors.size() != 1)
        throw std::runtime_error("CLookAtTargetStatic's constructor, which puts its vtable and then the point in, is found " +
                                 std::to_string(constructors.size()) + " times, not once");
    l.pointInTarget = Disp8Offset(image, constructors[0] + 10, "CLookAtTargetStatic's point");
    if (l.pointInTarget < sizeof(std::uint32_t)) throw std::runtime_error("CLookAtTargetStatic's point is stored over its vtable");
    if (!Pattern("57 8B F8 8B 07 85 C0").At(image.At(l.destroyMember)))
        throw std::runtime_error("the look-at request's member destructor (" + Hex(l.destroyMember) + ") does not take it in eax");
    l.heading = NativeNamed(image, L"GetHeading");
    const std::optional<std::uint32_t> headingCode =
        Pattern("55 8B EC 8B 45 08 83 EC ??").At(image.At(l.heading.rva)) ? FrameCode(image, l.heading.rva + 3, l.heading.rva + 9) : std::nullopt;
    if (l.heading.adjust != 0 || !headingCode)
        throw std::runtime_error("CNode.GetHeading (" + Hex(l.heading.rva) + ") does not start the way a native without parameters does");
    l.heading.frameCode = *headingCode;
    return l;
}

Walk FindWalk(const Image& image) {
    Walk w;
    const Native orientation = NativeNamed(image, L"SetOrientationGoal");
    w.speedGoal = NativeNamed(image, L"SetSpeedGoal");
    if (orientation.adjust != 0 || w.speedGoal.adjust != 0)
        throw std::runtime_error("SetOrientationGoal or SetSpeedGoal is registered with a this adjustment");
    // SetOrientationGoal keeps the targeter in ebx and takes the goal from a
    // global, then gets the agent from the handle in the targeter (whose
    // offset is read off the call) and calls the orientation setter with
    // alwaysSet, the orientation and the agent on the stack and al = 1.
    const std::uint8_t* fn = image.At(orientation.rva);
    if (!Pattern("55 8B EC 83 E4 F0 81 EC ?? ?? ?? ?? 53 56 57 8D 44 24 ?? 8B D9 E8").At(fn))
        throw std::runtime_error("SetOrientationGoal (" + Hex(orientation.rva) + ") does not keep its targeter in ebx");
    const std::optional<std::uint32_t> goalRead = Find(image, orientation.rva, 0x60, Pattern("A1 ?? ?? ?? ?? 8B F0 85 C0 75 04"));
    const std::optional<std::uint32_t> call =
        Find(image, orientation.rva, 0xA0, Pattern("8D 43 ?? E8 ?? ?? ?? ?? 85 C0 74 ?? FF 74 24 ?? D9 44 24 ?? 51 D9 1C 24 50 B0 01 E8"));
    if (!goalRead || !call) throw std::runtime_error("SetOrientationGoal (" + Hex(orientation.rva) + ") does not set the goal's orientation the expected way");
    // SetSpeedGoal hands the goal to the speed setter in eax; the setter
    // writes a flag of the goal at +0x13 first.
    const std::optional<std::uint32_t> speedCall = Find(image, w.speedGoal.rva, 0x80, Pattern("F3 0F 10 64 24 ?? 8B C7 E8"));
    if (!speedCall) throw std::runtime_error("SetSpeedGoal (" + Hex(w.speedGoal.rva) + ") does not hand the goal to a setter in eax");
    w.speedSetter = Rel32(image, *speedCall + 9);
    if (!image.Text().Contains(w.speedSetter, 10) || !Pattern("55 8B EC 83 E4 F8 C6 40 13 01").At(image.At(w.speedSetter)))
        throw std::runtime_error("the goal's speed setter (" + Hex(w.speedSetter) + ") does not take the goal in eax");
    w.agentInTargeter = *image.At(*call + 2);
    const std::uint32_t handleGet = Rel32(image, *call + 4);
    if (!image.Text().Contains(handleGet, 10) || !Pattern("8B 00 85 C0 74 04 8B 40 ?? C3").At(image.At(handleGet)))
        throw std::runtime_error("the targeter's agent handle is not read as [[handle] + n]");
    w.agentInHandle = Disp8Offset(image, handleGet + 8, "the agent in its handle");
    w.orientationSetter = Rel32(image, *call + 28);
    // The orientation setter stores al and the alwaysSet byte into the goal
    // and then the orientation, whose offset is read off that last store.
    if (!image.Text().Contains(w.orientationSetter, 0x80) ||
        !Pattern("55 8B EC F3 0F 10 45 0C 88 46 ?? 8B 45 08 53 8A 5D 10 83 C0 70 88 5E ?? F3 0F 11 46 ??").At(image.At(w.orientationSetter)) ||
        !Find(image, w.orientationSetter, 0x80, Pattern("5B 5D C2 0C 00")))
        throw std::runtime_error("the goal's orientation setter (" + Hex(w.orientationSetter) + ") does not take esi, al and three stack values");
    w.orientationInGoal = *image.At(w.orientationSetter + 28);
    w.heading = NativeNamed(image, L"GetHeading");
    const std::optional<std::uint32_t> headingCode =
        Pattern("55 8B EC 8B 45 08 83 EC ??").At(image.At(w.heading.rva)) ? FrameCode(image, w.heading.rva + 3, w.heading.rva + 9) : std::nullopt;
    if (w.heading.adjust != 0 || !headingCode)
        throw std::runtime_error("CNode.GetHeading (" + Hex(w.heading.rva) + ") does not start the way a native without parameters does");
    w.heading.frameCode = *headingCode;
    return w;
}

Hide FindHide(const Image& image, const Rtti& rtti) {
    Hide h;
    // CEntity.GetComponent hands the name to a search, which walks the
    // entity's array of components against its count and reads each
    // component's name at a fixed offset; the offsets are read off the loop.
    const Native get = NativeNamed(image, L"GetComponent");
    const std::optional<std::uint32_t> call = Find(image, get.rva, 0x80, Pattern("6A 01 8D 44 24 ?? 50 8B C3 E8"));
    if (get.adjust != 0 || !call) throw std::runtime_error("CEntity.GetComponent (" + Hex(get.rva) + ") does not hand the name to a search");
    const std::uint32_t search = Rel32(image, *call + 10);
    const std::optional<std::uint32_t> loop =
        Find(image, search, 0x60, Pattern("39 BE ?? ?? ?? ?? 76 ?? 8B 86 ?? ?? ?? ?? 8B 04 B8 83 C0 ??"));
    if (!loop) throw std::runtime_error("the entity's component search (" + Hex(search) + ") does not walk an array of components");
    h.componentsInEntity = image.U32(*loop + 10);
    h.nameInComponent = *image.At(*loop + 19);
    if (image.U32(*loop + 2) != h.componentsInEntity + 4)
        throw std::runtime_error("the entity's component count is not right after its components");
    // CDrawableComponent.SetVisible hands the component to a setter in eax,
    // which first compares its stack byte with the drawn bit of the
    // component's flags; the flags' offset is read off that compare.
    const Native visible = NativeNamed(image, L"SetVisible");
    const std::optional<std::uint32_t> set = Find(image, visible.rva, 0x40, Pattern("FF 46 ?? 8B C7 E8"));
    if (visible.adjust != 0 || !set) throw std::runtime_error("CDrawableComponent.SetVisible (" + Hex(visible.rva) + ") does not hand the component to a setter in eax");
    h.setVisible = Rel32(image, *set + 6);
    if (!image.Text().Contains(h.setVisible, 0x40) || !Pattern("55 8B EC 8A 88 ?? ?? ?? ?? 80 E1 ?? 38 4D 08").At(image.At(h.setVisible)) ||
        !Find(image, h.setVisible, 0x40, Pattern("5D C2 04 00")))
        throw std::runtime_error("the drawable's visibility setter (" + Hex(h.setVisible) + ") does not take eax and one stack byte");
    h.drawableFlags = image.U32(h.setVisible + 5);
    // The flags are the game's EDrawableFlags; the setter tests the drawn bit
    // as `and cl, bit` on the flags' low byte.
    const EnumOption drawn = EnumOptionNamed(image, L"DF_IsVisible");
    const EnumOption shadow = EnumOptionNamed(image, L"DF_CastShadowsWhenNotVisible");
    if (drawn.enumGlobal != shadow.enumGlobal || drawn.add != shadow.add)
        throw std::runtime_error("DF_IsVisible and DF_CastShadowsWhenNotVisible are registered in different enums");
    const auto oneBit = [](std::uint32_t v) { return v != 0 && (v & (v - 1)) == 0 && v <= 0x8000; };
    if (!oneBit(drawn.value) || !oneBit(shadow.value) || drawn.value == shadow.value || *image.At(h.setVisible + 11) != drawn.value)
        throw std::runtime_error("the drawable's flags DF_IsVisible (" + Hex(drawn.value) + ") and DF_CastShadowsWhenNotVisible (" +
                                 Hex(shadow.value) + ") are not two bits of its flags word with the setter testing the first");
    h.drawn = static_cast<std::uint16_t>(drawn.value);
    h.shadowWhileHidden = static_cast<std::uint16_t>(shadow.value);
    h.drawables = rtti.PrimaryVtablesFrom(".?AVCDrawableComponent@@");
    if (h.drawables.empty()) throw std::runtime_error("the game has no CDrawableComponent class");
    h.inventory = rtti.VtableAt(".?AVCInventoryComponent@@", 0);
    // GetItemEntityUnsafe hands the item to an entity getter, which finds the
    // item, reads its proxy and resolves it through the proxy manager; the
    // item find, the proxy's offset, the manager's getter and the resolve
    // are read off it.
    const Native unsafe = NativeNamed(image, L"GetItemEntityUnsafe");
    const std::optional<std::uint32_t> entityCall = Find(image, unsafe.rva, 0x40, Pattern("FF 75 FC FF 47 ?? E8"));
    if (unsafe.adjust != 0 || !entityCall)
        throw std::runtime_error("CInventoryComponent.GetItemEntityUnsafe (" + Hex(unsafe.rva) + ") does not hand the item to an entity getter");
    const std::uint32_t entity = Rel32(image, *entityCall + 7);
    if (!image.Text().Contains(entity, 0x28) ||
        !Pattern("55 8B EC FF 75 08 E8 ?? ?? ?? ?? 85 C0 ?? ?? ?? ?? ?? ?? 8B 40 ?? 85 C0 74 ?? 50 E8 ?? ?? ?? ?? 50 E8").At(image.At(entity)))
        throw std::runtime_error("the item's entity getter (" + Hex(entity) + ") does not resolve the item's proxy the expected way");
    h.proxyInItem = *image.At(entity + 21);
    const std::uint32_t manager = Rel32(image, entity + 28);
    if (!image.Text().Contains(manager, 14) || !Pattern("A1 ?? ?? ?? ?? 85 C0 75 05 E8").At(image.At(manager)))
        throw std::runtime_error("the proxy manager's getter (" + Hex(manager) + ") is not a lazily made global");
    const std::optional<std::uint32_t> global = image.RvaOf(image.U32(manager + 1));
    if (!global || !image.Data().Contains(*global, 4)) throw std::runtime_error("the proxy manager is not a global in .data");
    h.proxyManager = *global;
    h.entityOfProxy = Rel32(image, entity + 34);
    if (!image.Text().Contains(h.entityOfProxy, 0x30) || !Pattern("55 8B EC 8D 45 0C 50 8B 45 08 E8").At(image.At(h.entityOfProxy)) ||
        !Find(image, h.entityOfProxy, 0x30, Pattern("C2 08 00")))
        throw std::runtime_error("the proxy's entity resolve (" + Hex(h.entityOfProxy) + ") does not pop two arguments");
    // The item find turns the item into an index, checks it against the
    // inventory's count and scales it by the item size into the items array;
    // the count, size and array offsets are read off it.
    const std::uint32_t find = Rel32(image, entity + 7);
    if (!image.Text().Contains(find, 0x24) ||
        !Pattern("55 8B EC FF 75 08 8B CE E8 ?? ?? ?? ?? 85 C0 78 13 3B 86 ?? ?? ?? ?? 7D 0B 6B C0 ?? 03 86").At(image.At(find)))
        throw std::runtime_error("the inventory's item find (" + Hex(find) + ") does not index an array of items");
    h.itemsInInventory = image.U32(find + 30);
    h.itemSize = *image.At(find + 27);
    if (image.U32(find + 19) != h.itemsInInventory + 4) throw std::runtime_error("the inventory's item count is not right after its items");
    // GetItemByCategory's search compares each item's category with the one
    // asked for and, when mountOnly is set, tests the item's mounted bit; the
    // category and flags offsets and the mask are read off it.
    const Native byCategory = NativeNamed(image, L"GetItemByCategory");
    const std::optional<std::uint32_t> searchCall = Find(image, byCategory.rva, 0x80, Pattern("8D 45 F4 50 E8"));
    if (byCategory.adjust != 0 || !searchCall)
        throw std::runtime_error("CInventoryComponent.GetItemByCategory (" + Hex(byCategory.rva) + ") does not hand the category to a search");
    const std::uint32_t categorySearch = Rel32(image, *searchCall + 5);
    const std::optional<std::uint32_t> test =
        Find(image, categorySearch, 0x40, Pattern("8B 43 ?? 3B 45 0C 75 ?? 80 7D 10 00 74 06 F6 43 ?? ?? 74"));
    if (!test) throw std::runtime_error("the inventory's category search (" + Hex(categorySearch) + ") does not compare the category and the mounted flag");
    h.categoryInItem = *image.At(*test + 2);
    h.flagsInItem = *image.At(*test + 16);
    h.mountedMask = *image.At(*test + 17);
    return h;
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
    f.gates = FindGates(image, rtti);
    f.player = Try<Player>([&] { return FindPlayer(image); });
    f.head = Try<Head>([&] { return FindHead(image); });
    f.trace = Try<Trace>([&] { return FindTrace(image); });
    f.lookAt = Try<LookAt>([&] { return FindLookAt(image, rtti); });
    f.walk = Try<Walk>([&] { return FindWalk(image); });
    f.hide = Try<Hide>([&] { return FindHide(image, rtti); });
    return f;
}

}  // namespace uht::red2::found
