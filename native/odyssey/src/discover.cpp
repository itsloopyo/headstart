// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "discover.h"
#include "resources.h"

#include <algorithm>
#include <cstdio>
#include <stdexcept>
#include <utility>
#include <vector>

namespace uht::odyssey::found {
namespace {

using cameraunlock::memory::pe::Find;
using cameraunlock::memory::pe::FindAll;
using cameraunlock::memory::pe::FindLast;
using cameraunlock::memory::pe::Image;
using cameraunlock::memory::pe::Pattern;
using cameraunlock::memory::pe::Rel32;

std::string Hex(std::uint32_t v) {
    char text[16];
    std::snprintf(text, sizeof text, "0x%X", v);
    return text;
}

std::uint32_t Slot(const Image& image, const char* dll, const char* function) {
    const std::optional<std::uint32_t> slot = cameraunlock::memory::pe::ImportSlot(image, dll, function);
    if (!slot) throw std::runtime_error(std::string("the game does not import ") + function + " from " + dll);
    return *slot;
}

// The one `jmp dword [slot]` in .text: how the code calls an import it calls
// from one place.
std::uint32_t JumpThrough(const Image& image, std::uint32_t slot, const char* what) {
    std::vector<std::uint32_t> at;
    for (const std::uint32_t j : FindAll(image, image.Text().rva, image.Text().size, Pattern("FF 25")))
        if (image.U32(j + 2) == image.PointerOf(slot)) at.push_back(j);
    if (at.size() != 1) throw std::runtime_error(std::string("the game jumps to ") + what + " from " + std::to_string(at.size()) + " places, not one");
    return at[0];
}

std::uint32_t OnlyCall(const Image& image, std::uint32_t target, const char* what) {
    const std::vector<std::uint32_t> calls = cameraunlock::memory::pe::CallsTo(image, target);
    if (calls.size() != 1) throw std::runtime_error(std::string(what) + " (" + Hex(target) + ") is called from " + std::to_string(calls.size()) + " places, not one");
    return calls[0];
}

// The function a short wrapper around `call` starts at: the one call target
// in the `reach` bytes before it.
std::uint32_t WrapperOf(const Image& image, std::uint32_t call, std::uint32_t reach, const char* what) {
    const std::vector<std::uint32_t> starts = cameraunlock::memory::pe::CallTargetsIn(image, call - reach, reach);
    if (starts.size() != 1) throw std::runtime_error(std::string("no single function wraps ") + what + " (" + std::to_string(starts.size()) + " starts)");
    return starts[0];
}

// A function with an exception frame (`push -1; push handler; mov eax, fs:[0]`)
// that holds `inside`: the nearest such start before it.
std::uint32_t FramedStart(const Image& image, std::uint32_t inside, std::uint32_t reach, const char* what) {
    const std::optional<std::uint32_t> at = FindLast(image, inside - reach, reach, Pattern("6A FF 68 ?? ?? ?? ?? 64 A1 00 00 00 00"));
    if (!at) throw std::runtime_error(std::string("no framed start before ") + what + " (" + Hex(inside) + ")");
    return *at;
}

Camera FindCamera(const Image& image) {
    Camera c;
    const std::uint32_t perspective = Slot(image, "GLU32.dll", "gluPerspective");
    const std::uint32_t multiply = Slot(image, "OPENGL32.dll", "glMultMatrixf");
    const std::uint32_t thunk = JumpThrough(image, perspective, "gluPerspective");
    const std::uint32_t wrapper = WrapperOf(image, OnlyCall(image, thunk, "gluPerspective's thunk"), 0x40, "gluPerspective's call");
    // The draw passes the FOV last: `fld dword [esi + fov]; fstp qword [esp]; call wrapper`,
    // after the near plane: `fld dword [esi + near]; fstp qword [esp + 10h]`.
    const std::uint32_t site = OnlyCall(image, wrapper, "gluPerspective's wrapper");
    if (!Pattern("D9 86 ?? ?? ?? ?? DD 1C 24 E8").At(image.At(site - 9)))
        throw std::runtime_error("the camera's draw does not hand gluPerspective a FOV from the camera (" + Hex(site) + ")");
    c.fov = image.U32(site - 7);
    const std::optional<std::uint32_t> nearAt = FindLast(image, site - 0x20, 0x20, Pattern("D9 86 ?? ?? ?? ?? DD 5C 24 10"));
    if (!nearAt) throw std::runtime_error("the camera's draw does not hand gluPerspective a near plane from the camera");
    c.nearPlane = image.U32(*nearAt + 2);
    // The draw is a virtual: the nearest function before the call that a
    // vtable in .rdata points at, framed `push ebp; mov ebp, esp; and esp, -8`.
    const cameraunlock::memory::pe::Section& r = image.Rdata();
    std::uint32_t best = 0;
    for (std::uint32_t at = r.rva; at + 4 <= r.rva + r.size; at += 4) {
        const std::optional<std::uint32_t> fn = image.RvaOf(image.U32(at));
        if (fn && *fn <= site && site - *fn < 0x800 && *fn > best && Pattern("55 8B EC 83 E4 F8").At(image.At(*fn))) best = *fn;
    }
    if (!best) throw std::runtime_error("no virtual holds the camera's call to gluPerspective (" + Hex(site) + ")");
    c.draw = best;
    if (!Pattern("8B 46 ?? 85 C0").At(image.At(c.draw + 14))) throw std::runtime_error("the camera's draw does not start by testing its scene");
    c.scene = *image.At(c.draw + 16);
    // The aspect: `push GL_VIEWPORT; call [glGetIntegerv]`, then the camera's
    // own viewport size if it has one: `mov eax, [esi + width]; test eax,
    // eax; jnz; mov ecx, [esi + height]; test ecx, ecx`.
    const std::optional<std::uint32_t> viewport =
        Find(image, c.draw, 0x100, Pattern("68 A2 0B 00 00 FF 15 ?? ?? ?? ?? 8B 86 ?? ?? ?? ?? 85 C0 75 ?? 8B 8E ?? ?? ?? ?? 85 C9"));
    if (!viewport) throw std::runtime_error("the camera's draw does not take its aspect from the GL viewport or its own");
    c.viewportWidth = image.U32(*viewport + 13);
    c.viewportHeight = image.U32(*viewport + 23);
    // The view: `lea edx, [esi + orientation]; push edx; lea eax, [esi + position];
    // push eax; call` a function that hands the matrix to glMultMatrixf.
    std::vector<std::uint32_t> views;
    for (const std::uint32_t at : FindAll(image, site, 0x800, Pattern("8D 96 ?? ?? ?? ?? 52 8D 46 ?? 50 E8"))) {
        const std::uint32_t fn = Rel32(image, at + 12);
        if (!image.Text().Contains(fn, 0x100)) continue;
        for (const std::uint32_t call : FindAll(image, fn, 0x100, Pattern("FF 15")))
            if (image.U32(call + 2) == image.PointerOf(multiply)) {
                views.push_back(at);
                break;
            }
    }
    if (views.size() != 1) throw std::runtime_error("the camera's draw builds its view in " + std::to_string(views.size()) + " places, not one");
    c.orientation = image.U32(views[0] + 2);
    c.position = *image.At(views[0] + 9);
    // The rest of the camera's vtable: the draw is its third slot, the
    // projection of a world point to the screen its eleventh, the turn of a
    // screen point into a direction its twelfth, and the pick under a screen
    // point (which calls that turn as slot 0x2C) its thirteenth.
    std::vector<std::uint32_t> slots;
    for (std::uint32_t at = r.rva; at + 4 <= r.rva + r.size; at += 4)
        if (image.U32(at) == image.PointerOf(c.draw)) slots.push_back(at);
    if (slots.size() != 1) throw std::runtime_error("the camera's draw sits in " + std::to_string(slots.size()) + " vtable slots, not one");
    const std::uint32_t vtable = slots[0] - 8;
    const auto slot = [&](unsigned i) {
        const std::optional<std::uint32_t> fn = image.RvaOf(image.U32(vtable + 4 * i));
        if (!fn || !image.Text().Contains(*fn)) throw std::runtime_error("the camera's vtable slot " + std::to_string(i) + " is not code");
        return *fn;
    };
    c.project = slot(10);
    c.unproject = slot(11);
    c.pick = slot(12);
    // `fsub dword [esi + position]`, then `ret 14h`.
    const std::optional<std::uint32_t> fsub = Find(image, c.project, 0x80, Pattern("D8 66"));
    if (!fsub || *image.At(*fsub + 2) != c.position || !Find(image, c.project, 0x300, Pattern("C2 14 00")))
        throw std::runtime_error("the camera's slot 10 (" + Hex(c.project) + ") does not project from the camera's position");
    // `add esi, orientation`, then `ret 0Ch`.
    const std::optional<std::uint32_t> add = Find(image, c.unproject, 0x100, Pattern("81 C6"));
    if (!add || image.U32(*add + 2) != c.orientation || !Find(image, c.unproject, 0x200, Pattern("C2 0C 00")))
        throw std::runtime_error("the camera's slot 11 (" + Hex(c.unproject) + ") does not turn a screen point by the camera's orientation");
    const std::optional<std::uint32_t> pickEnd = Find(image, c.pick, 0x200, Pattern("C2 10 00"));
    if (!Find(image, c.pick, 0x80, Pattern("FF 50 2C")) || !pickEnd)
        throw std::runtime_error("the camera's slot 12 (" + Hex(c.pick) + ") does not pick through slot 11");
    // The pick casts from the near plane to the far one through its scene:
    // `mov ecx, [esi + scene]; ...; call [edx + ray]`, the scene's segment
    // query, which the chase camera also keeps itself out of walls with.
    std::vector<std::uint32_t> rays;
    for (const std::uint32_t at : FindAll(image, c.pick, *pickEnd - c.pick, Pattern("8B 4E"))) {
        if (*image.At(at + 2) != c.scene) continue;
        if (const std::optional<std::uint32_t> call = Find(image, at, *pickEnd - at, Pattern("FF 52"))) rays.push_back(*image.At(*call + 2));
    }
    if (rays.empty()) throw std::runtime_error("the camera's pick (" + Hex(c.pick) + ") casts through no slot of its scene");
    for (const std::uint32_t other : rays)
        if (other != rays[0]) throw std::runtime_error("the camera's pick (" + Hex(c.pick) + ") calls more than one slot of its scene");
    c.ray = rays[0];
    return c;
}

}  // namespace

InputClasses FindInputClasses(const Image& image) {
    InputClasses c;
    const std::pair<const char*, int*> names[] = {{"ICPC", &c.pc},         {"ICMiniGame", &c.miniGame}, {"ICPCGUI", &c.gui},
                                                  {"ICDialog", &c.dialog}, {"ICFreeLook", &c.freeLook}, {"ICMovie", &c.movie}};
    std::uint32_t seen = 0;
    for (const auto& [name, out] : names) {
        const std::optional<std::uint32_t> text = cameraunlock::memory::pe::UniqueString(image, name);
        if (!text) throw std::runtime_error(std::string("the game has no single \"") + name + "\" string");
        // After the column's name is pushed, the first `or dword [reg + d32], imm8` sets its class's bit.
        std::vector<std::uint8_t> bits;
        for (const std::uint32_t push : cameraunlock::memory::pe::Pushes(image, *text)) {
            for (std::uint32_t at = push + 5; at + 7 <= push + 0x80 && image.Text().Contains(at, 7); ++at) {
                const std::uint8_t* p = image.At(at);
                if (p[0] != 0x83 || (p[1] & 0xF8) != 0x88 || (p[1] & 7) == 4) continue;
                bits.push_back(p[6]);
                break;
            }
        }
        if (bits.size() != 1 || bits[0] == 0 || (bits[0] & (bits[0] - 1)) != 0)
            throw std::runtime_error(std::string("the \"") + name + "\" column sets " + std::to_string(bits.size()) +
                                     " class bits, not one bit once");
        if (seen & bits[0]) throw std::runtime_error(std::string("the \"") + name + "\" column sets a bit another class sets");
        seen |= bits[0];
        int index = 0;
        while ((1u << index) != bits[0]) ++index;
        *out = index;
    }
    return c;
}

namespace {

Client FindClient(const Image& image) {
    Client c;
    c.classes = FindInputClasses(image);
    const std::optional<std::uint32_t> text = cameraunlock::memory::pe::UniqueString(image, "CExoInputInternal::GetEvents() Invalid InputClass parameter");
    if (!text) throw std::runtime_error("the game has no single GetEvents error string");
    const std::vector<std::uint32_t> pushes = cameraunlock::memory::pe::Pushes(image, *text);
    if (pushes.size() != 1) throw std::runtime_error("GetEvents' error string is pushed " + std::to_string(pushes.size()) + " times, not once");
    const std::uint32_t getEvents = FramedStart(image, pushes[0], 0x200, "GetEvents' error");
    const std::uint32_t wrapper = WrapperOf(image, OnlyCall(image, getEvents, "GetEvents"), 0x40, "GetEvents' call");
    // The client's input step asks for its class: `mov ecx, [esi + class]; push ecx; ...; call`.
    const std::uint32_t ask = OnlyCall(image, wrapper, "GetEvents' wrapper");
    const std::optional<std::uint32_t> load = FindLast(image, ask - 0x20, 0x20, Pattern("8B 8E ?? ?? ?? ?? 51"));
    if (!load) throw std::runtime_error("the client does not ask for its own input class (" + Hex(ask) + ")");
    c.inputClass = image.U32(*load + 2);
    // That step runs from the client's frame, which the app manager reaches
    // through a stub on the client (`mov ecx, [ecx + 4]; jmp frame`), called
    // from the main loop as `mov reg, [manager]; mov ecx, [reg + 4]; ...; call stub`.
    const std::uint32_t step = FramedStart(image, ask, 0x200, "the client's input step");
    const std::vector<std::uint32_t> steps = cameraunlock::memory::pe::CallsTo(image, step);
    if (steps.empty()) throw std::runtime_error("nothing calls the client's input step (" + Hex(step) + ")");
    const std::optional<std::uint32_t> frame = FindLast(image, steps[0] - 0x1000, 0x1000, Pattern("55 8B EC 83 E4 F8"));
    if (!frame) throw std::runtime_error("the client's input step is called from no framed function");
    for (const std::uint32_t s : steps)
        if (s < *frame || s - *frame > 0x2000) throw std::runtime_error("the client's input step is called from more than its frame");
    std::vector<std::uint32_t> stubs;
    for (const std::uint32_t at : FindAll(image, image.Text().rva, image.Text().size, Pattern("8B 49 ?? E9")))
        if (Rel32(image, at + 4) == *frame) stubs.push_back(at);
    if (stubs.size() != 1) throw std::runtime_error("the client's frame is reached through " + std::to_string(stubs.size()) + " stubs, not one");
    c.internal = *image.At(stubs[0] + 2);
    const std::uint32_t loop = OnlyCall(image, stubs[0], "the client's frame stub");
    std::optional<std::uint32_t> global;
    for (std::uint32_t at = loop - 0x20; at + 9 <= loop; ++at) {
        const std::uint8_t* p = image.At(at);
        if (p[0] != 0x8B || (p[1] & 0xC7) != 0x05 || p[6] != 0x8B) continue;
        const std::uint8_t reg = (p[1] >> 3) & 7;
        if (p[7] != (0x48 | reg)) continue;
        global = at;
    }
    if (!global) throw std::runtime_error("the main loop does not reach the client from a global before calling its frame (" + Hex(loop) + ")");
    const std::optional<std::uint32_t> manager = image.RvaOf(image.U32(*global + 2));
    if (!manager || !image.Data().Contains(*manager, 4)) throw std::runtime_error("the app manager's global is not in .data");
    c.manager = *manager;
    c.client = *image.At(*global + 8);
    return c;
}

Look FindLook(const Image& image, const Camera& c) {
    Look l;
    // The camera's mode setter: a thunk in the camera's vtable to its second
    // interface's `mov edx, [esp + 4]; mov eax, ecx; mov ecx, [eax + mode];
    // test ecx, ecx; mov [eax + mode], edx`.
    std::vector<std::uint32_t> slots;
    for (std::uint32_t at = image.Rdata().rva; at + 4 <= image.Rdata().rva + image.Rdata().size; at += 4)
        if (image.U32(at) == image.PointerOf(c.draw)) slots.push_back(at);
    const std::uint32_t vtable = slots.at(0) - 8;
    std::vector<std::uint32_t> modes;
    for (std::uint32_t i = 0; i < 48; ++i) {
        const std::optional<std::uint32_t> fn = image.RvaOf(image.U32(vtable + 4 * i));
        if (!fn || !image.Text().Contains(*fn, 8) || !Pattern("83 C1 04 E9").At(image.At(*fn))) continue;
        const std::uint32_t target = Rel32(image, *fn + 4);
        if (!image.Text().Contains(target, 0x14) || !Pattern("8B 54 24 04 8B C1 8B 88 ?? ?? ?? ?? 85 C9 89 90").At(image.At(target))) continue;
        if (image.U32(target + 8) != image.U32(target + 16)) continue;
        modes.push_back(4 + image.U32(target + 8));
    }
    if (modes.size() != 1) throw std::runtime_error("the camera's vtable has " + std::to_string(modes.size()) + " mode setters, not one");
    l.modeInCamera = modes[0];
    const std::optional<std::uint32_t> name = cameraunlock::memory::pe::UniqueString(image, "FreeLookHook");
    if (!name) throw std::runtime_error("the game has no single FreeLookHook name");
    const std::vector<std::uint32_t> pushes = cameraunlock::memory::pe::Pushes(image, *name);
    if (pushes.size() != 1) throw std::runtime_error("the FreeLookHook name is pushed " + std::to_string(pushes.size()) + " times, not once");
    // `mov ecx, [esi + model]; ...; mov edx, [ecx]; push name; call [edx + node]`.
    const std::uint32_t push = pushes[0];
    if (!Pattern("8B 11 68 ?? ?? ?? ?? FF 92").At(image.At(push - 2)))
        throw std::runtime_error("the free look does not ask its model for FreeLookHook through a virtual (" + Hex(push) + ")");
    l.node = image.U32(push + 7);
    const std::optional<std::uint32_t> model = FindLast(image, push - 0x60, 0x60, Pattern("8B 4E ??"));
    if (!model) throw std::runtime_error("the free look's model is not read from its mode");
    l.modelInMode = *image.At(*model + 2);
    // A model without the node is asked again for another: `test eax, eax;
    // jnz; mov ecx, [esi + model]; mov edx, [ecx]`, the same field.
    if (!Pattern("85 C0 75 ?? 8B 4E ?? 8B 11").At(image.At(push + 11)) || *image.At(push + 17) != l.modelInMode)
        throw std::runtime_error("the free look's model is not read from one field of its mode (" + Hex(push) + ")");
    // Then it moves its camera there: `mov ecx, [esi + camera]; mov edx, [ecx]; sub esp, 0Ch`.
    const std::optional<std::uint32_t> camera = Find(image, push, 0x80, Pattern("8B 4E ?? 8B 11 83 EC 0C"));
    if (!camera) throw std::runtime_error("the free look does not move a camera of its mode");
    l.cameraInMode = *image.At(*camera + 2);
    if (l.cameraInMode == l.modelInMode) throw std::runtime_error("the free look's model and camera read the same field");
    return l;
}

Head FindHeadIn(const Image& image) {
    Head h;
    // A creature asks its models to look at what it looks at, in play and in
    // conversations, with its own bone "hturn_g" when appearance.2da names none: `push "hturn_g"`, then
    // `mov ecx, ebx; call [esi + lookAt]`.
    const std::optional<std::uint32_t> name = cameraunlock::memory::pe::UniqueString(image, "hturn_g");
    if (!name) throw std::runtime_error("the game has no single hturn_g name");
    const std::vector<std::uint32_t> pushes = cameraunlock::memory::pe::Pushes(image, *name);
    if (pushes.size() != 1) throw std::runtime_error("the hturn_g name is pushed " + std::to_string(pushes.size()) + " times, not once");
    const std::optional<std::uint32_t> call = Find(image, pushes[0], 0x100, Pattern("8B CB FF 96"));
    if (!call) throw std::runtime_error("no head look-at is called after hturn_g (" + Hex(pushes[0]) + ")");
    h.lookAt = image.U32(*call + 4);
    // The stop: `mov ecx, [ecx + controller]; test ecx, ecx; jz; mov eax, [ecx]; jmp [eax + 8]`.
    const std::vector<std::uint32_t> stops = FindAll(image, image.Text().rva, image.Text().size, Pattern("8B 89 ?? ?? ?? ?? 85 C9 74 05 8B 01 FF 60 08"));
    if (stops.size() != 1) throw std::runtime_error("the head look-at's stop is in " + std::to_string(stops.size()) + " places, not one");
    h.controllerInModel = image.U32(stops[0] + 2);
    // A model's vtable holds the look-at, then the stop.
    std::vector<std::uint32_t> builders;
    const cameraunlock::memory::pe::Section& r = image.Rdata();
    for (std::uint32_t at = r.rva; at + 8 <= r.rva + r.size; at += 4) {
        if (image.U32(at + 4) != image.PointerOf(stops[0])) continue;
        const std::optional<std::uint32_t> fn = image.RvaOf(image.U32(at));
        if (fn && image.Text().Contains(*fn) && std::find(builders.begin(), builders.end(), *fn) == builders.end()) builders.push_back(*fn);
    }
    if (builders.size() != 1) throw std::runtime_error("the models' vtables hold " + std::to_string(builders.size()) + " head look-ats before the stop, not one");
    h.builder = builders[0];
    // It keeps its controller in the model (`mov eax, [esi + controller]`)
    // and builds a new one: `push 3Ch; call new`, then `mov ecx, eax; call` its constructor.
    const std::optional<std::uint32_t> keeps = Find(image, h.builder, 0x80, Pattern("8B 86 ?? ?? ?? ??"));
    if (!keeps || image.U32(*keeps + 2) != h.controllerInModel) throw std::runtime_error("the head look-at does not keep its controller where the stop finds it");
    const std::optional<std::uint32_t> make = Find(image, h.builder, 0x180, Pattern("52 8B C8 E8"));
    if (!make) throw std::runtime_error("the head look-at builds no controller (" + Hex(h.builder) + ")");
    const std::uint32_t ctor = Rel32(image, *make + 4);
    const std::optional<std::uint32_t> vtableAt = Find(image, ctor, 0x40, Pattern("C7 06"));
    const std::optional<std::uint32_t> vtable = vtableAt ? image.RvaOf(image.U32(*vtableAt + 2)) : std::nullopt;
    if (!vtable || !image.Rdata().Contains(*vtable, 16)) throw std::runtime_error("the head look-at's controller has no vtable in .rdata");
    h.controllerVtable = *vtable;
    // Its stop (slot 2) only marks it stopped: `mov byte [ecx + stopped], 1; ret`.
    const std::optional<std::uint32_t> halt = image.RvaOf(image.U32(*vtable + 8));
    if (!halt || !image.Text().Contains(*halt, 5) || Find(image, *halt, 5, Pattern("C6 41 ?? 01 C3")) != *halt)
        throw std::runtime_error("the head look-at's controller does not stop by a flag");
    h.stoppedInController = *image.At(*halt + 2);
    // Its update (slot 3) asks the target node where to look: `mov ecx,
    // [esi + target]; add esp, 0Ch; lea eax, [esp + ...]; ...; mov edx, [ecx];
    // push eax; call [edx + world]`.
    const std::optional<std::uint32_t> update = image.RvaOf(image.U32(*vtable + 12));
    if (!update || !image.Text().Contains(*update)) throw std::runtime_error("the head look-at's controller has no update");
    const std::optional<std::uint32_t> target = Find(image, *update, 0x200, Pattern("8B 4E ?? 83 C4 0C 8D 84 24"));
    if (!target) throw std::runtime_error("the head look-at's update does not read its target node (" + Hex(*update) + ")");
    h.targetInController = *image.At(*target + 2);
    const std::optional<std::uint32_t> world = Find(image, *target, 0x80, Pattern("8B 11 50 FF 52"));
    if (!world) throw std::runtime_error("the head look-at's update does not ask its target node for a point");
    h.nodeWorld = *image.At(*world + 5);
    if (h.nodeWorld % 4 != 0 || h.nodeWorld / 4 >= Head::kMostNodeSlots)
        throw std::runtime_error("the head look-at's target node is asked through vtable +" + Hex(h.nodeWorld) + ", not a slot the backend's node fills");
    // A model passes its animation speed on to the models attached to it, in
    // a loop over its children array that calls a virtual on each and stops at
    // its child count; the array, the slot and the count are read off it.
    const std::vector<std::uint32_t> walks = FindAll(image, image.Text().rva, image.Text().size,
                                                     Pattern("8B 8E ?? ?? ?? ?? 8B 0C B9 ?? ?? ?? ?? ?? ?? 8B 11 ?? ?? ?? FF 92 ?? ?? ?? ?? 8B 86 ?? ?? ?? ?? 47 3B F8"));
    if (walks.size() != 1) throw std::runtime_error("the walk over a model's attached models is in " + std::to_string(walks.size()) + " places, not one");
    h.children = image.U32(walks[0] + 2);
    h.childCount = image.U32(walks[0] + 28);
    return h;
}

Parts FindPartsIn(const Image& image) {
    Parts p;
    // A model looks up its "cutscenedummy" node from its root part:
    // `mov reg, [reg + root]` (with `sub esp, n` after it at one site),
    // `push "cutscenedummy"; push reg; call` the find by name, which is
    // called with the root part and the name everywhere.
    // The name follows a float in .rdata, so it starts on a four-byte boundary, not after a NUL.
    const std::optional<std::uint32_t> name =
        cameraunlock::memory::pe::UniqueString(image, "cutscenedummy", cameraunlock::memory::pe::StringStart::AfterNulOrAligned4);
    if (!name) throw std::runtime_error("the game has no single cutscenedummy name");
    std::optional<std::uint32_t> root, find;
    for (const std::uint32_t push : cameraunlock::memory::pe::Pushes(image, *name)) {
        std::uint32_t mov = push - 3;
        if (Pattern("83 EC ??").At(image.At(mov))) mov -= 3;
        const std::uint8_t modrm = *image.At(mov + 1);
        if (*image.At(mov) != 0x8B || (modrm & 0xC0) != 0x40 || (modrm & 7) == 4) continue;
        const std::uint8_t pushReg = *image.At(push + 5);
        if (*image.At(push + 6) != 0xE8 || (pushReg & 0xF8) != 0x50 || (pushReg & 7) != ((modrm >> 3) & 7)) continue;
        const std::uint32_t r = *image.At(mov + 2);
        const std::uint32_t f = Rel32(image, push + 7);
        if ((root && *root != r) || (find && *find != f))
            throw std::runtime_error("the cutscenedummy lookups disagree on the root part or the find (" + Hex(push) + ")");
        root = r;
        find = f;
    }
    if (!root) throw std::runtime_error("no model looks up cutscenedummy from its root part");
    p.root = *root;
    // The find compares the part's node's name: `mov ecx, [edi + node]; push ebp; call`,
    // then walks the children: `mov ecx, [edi + count]; xor eax, eax; test ecx, ecx;
    // mov [esp + n], eax; jle; mov ecx, [edi + children]; mov esi, [ecx + eax*4]`.
    const std::optional<std::uint32_t> node = Find(image, *find, 0x40, Pattern("8B 4F ?? 55 E8"));
    if (!node) throw std::runtime_error("the find by name (" + Hex(*find) + ") does not read a part's node");
    p.node = *image.At(*node + 2);
    const std::optional<std::uint32_t> walk = Find(image, *find, 0x80, Pattern("8B 4F ?? 33 C0 85 C9 89 44 24 ?? 0F 8E ?? ?? ?? ?? 8B 4F ?? 8B 34 81"));
    if (!walk) throw std::runtime_error("the find by name (" + Hex(*find) + ") does not walk a part's children");
    p.childCount = *image.At(*walk + 2);
    p.children = *image.At(*walk + 19);
    // The render queues set each part up and draw it: `mov edx, [esi]; mov ecx, esi;
    // call [edx + setup]; mov eax, [esi]; push 0; mov ecx, esi; call [eax + draw]`,
    // with the registers either way round.
    std::vector<std::uint32_t> sites = FindAll(image, image.Text().rva, image.Text().size, Pattern("8B 16 8B CE FF 52 ?? 8B 06 6A 00 8B CE FF 50 ??"));
    for (const std::uint32_t at : FindAll(image, image.Text().rva, image.Text().size, Pattern("8B 06 8B CE FF 50 ?? 8B 16 6A 00 8B CE FF 52 ??")))
        sites.push_back(at);
    if (sites.empty()) throw std::runtime_error("no render queue sets up and draws a part");
    p.draw = *image.At(sites[0] + 15);
    for (const std::uint32_t at : sites)
        if (*image.At(at + 15) != p.draw || *image.At(at + 6) + 4u != p.draw)
            throw std::runtime_error("the render queues draw parts through different slots (" + Hex(at) + ")");
    if (p.draw % 4 != 0) throw std::runtime_error("a part's draw is at vtable +" + Hex(p.draw) + ", not a slot");
    return p;
}

Solids FindSolidsIn(const Image& image, const ObjectTypes& types) {
    Solids s;
    s.types = types;
    const auto unique = [&](const char* pattern, const char* what) {
        const std::vector<std::uint32_t> at = FindAll(image, image.Text().rva, image.Text().size, Pattern(pattern));
        if (at.size() != 1) throw std::runtime_error(std::string(what) + " is in " + std::to_string(at.size()) + " places, not one");
        return at[0];
    };
    // The scene's lookup of a model by name: `mov eax, [edi + count]; ...;
    // mov eax, [edi + models]; mov ecx, [eax + esi*4]; add ecx, name`.
    const std::uint32_t byName = unique("8B 47 ?? 33 F6 85 C0 7E ?? 8B 5C 24 10 8B 47 ?? 8B 0C B0 83 C1 ??", "the scene's lookup of a model by name");
    s.count = *image.At(byName + 2);
    s.models = *image.At(byName + 15);
    // A creature checks that a model it holds is an item's:
    // `call [edx + ownerType]; cmp eax, item`.
    if (types.item < 0 || types.item > 0x7F) throw std::runtime_error("the item type " + std::to_string(types.item) + " is no cmp imm8");
    char held[32];
    std::snprintf(held, sizeof held, "FF 52 ?? 83 F8 %02X 75", types.item);
    s.ownerType = *image.At(unique(held, "the check of a held model's owner type") + 2);
    // A model's update copies its place and turn: `lea edx, [esi + position];
    // ...`, then `lea eax, [esi + orientation]; mov ecx, [eax]; mov edx, [eax + 4]`.
    const std::uint32_t update = unique("8D 56 ?? 8B 0A 8D 86 ?? ?? 00 00 89 08", "a model's copy of its place");
    s.position = *image.At(update + 2);
    const std::optional<std::uint32_t> turn = Find(image, update, 0x30, Pattern("8D 86 ?? ?? 00 00 8B 08 8B 50 04"));
    if (!turn) throw std::runtime_error("a model's update copies no turn after its place (" + Hex(update) + ")");
    s.orientation = image.U32(*turn + 2);
    // Its debug box is drawn from its own box: `lea edx, [esi + colour]; push
    // edx; lea eax, [esi + max]; push eax; lea ecx, [esi + min]; push ecx; call`.
    const std::uint32_t box = unique("8D 96 ?? ?? 00 00 52 8D 86 ?? ?? 00 00 50 8D 8E ?? ?? 00 00 51 E8", "a model's debug box");
    s.boxMax = image.U32(box + 9);
    s.boxMin = image.U32(box + 16);
    return s;
}

// The one function every `push 0; push action; call` of `action` calls.
std::uint32_t ActionGetter(const Image& image, std::uint32_t action, const char* what) {
    char text[40];
    std::snprintf(text, sizeof text, "6A 00 68 %02X %02X 00 00 E8", action & 0xFF, (action >> 8) & 0xFF);
    std::vector<std::uint32_t> targets;
    for (const std::uint32_t at : FindAll(image, image.Text().rva, image.Text().size, Pattern(text))) {
        const std::uint32_t target = Rel32(image, at + 8);
        if (std::find(targets.begin(), targets.end(), target) == targets.end()) targets.push_back(target);
    }
    if (targets.size() != 1)
        throw std::runtime_error(std::string("the reads of ") + what + " call " + std::to_string(targets.size()) + " functions, not one getter");
    return targets[0];
}

// The camera's update asks the input for the mouse's movement into two locals
// (thiscall(keymap, &sideways, &vertical) through a getter that jumps to one
// storing two consecutive floats of the input), then calls the camera mode's
// pitch turn with the vertical one times the sensitivity, signed by a global:
//   lea ecx, [esp+v]; push ecx; mov ecx, [keymap]; lea edx, [esp+s]; push edx;
//   ...; call getter; mov ebx, [sign]; ...; push ecx; ...;
//   fild sign; fld [esp+v+4]; fmul [esp+sensitivity]; fmulp; fstp [esp]; call turn
std::uint32_t FindMousePitchIn(const Image& image) {
    const std::vector<std::uint32_t> at = FindAll(image, image.Text().rva, image.Text().size,
                                                  Pattern("8D 4C 24 ?? 51 8B 0D ?? ?? ?? ?? 8D 54 24 ?? 52 C7 44 24 ?? 00 00 00 00 C7 44 24 ?? 00 00 00 00 "
                                                          "E8 ?? ?? ?? ?? 8B 1D ?? ?? ?? ?? 33 C0 85 DB 0F 95 C0 51 8B 4E ?? 8D 44 00 FF 89 44 24 ?? "
                                                          "DB 44 24 ?? D9 44 24 ?? D8 4C 24 ?? DE C9 D9 1C 24 E8"));
    if (at.size() != 1) throw std::runtime_error("the camera's mouse pitch is in " + std::to_string(at.size()) + " places, not one");
    const std::uint32_t site = at[0];
    // The pointer pushed first is the getter's second out, and one push later
    // it is the one the turn is computed from.
    if (*image.At(site + 69) != static_cast<std::uint8_t>(*image.At(site + 3) + 4))
        throw std::runtime_error("the camera's mouse pitch (" + Hex(site) + ") turns by another local than the mouse's second value");
    const std::uint32_t getter = Rel32(image, site + 33);
    if (!image.Text().Contains(getter, 8) || !Pattern("8B 49 04 E9").At(image.At(getter)))
        throw std::runtime_error("the mouse's movement getter (" + Hex(getter) + ") is not a jump through the keymap's input");
    const std::uint32_t reads = Rel32(image, getter + 4);
    if (!image.Text().Contains(reads, 27) || !Pattern("8B 81 ?? ?? ?? ?? 8B 54 24 04 89 02 8B 81 ?? ?? ?? ?? 8B 4C 24 08 89 01 C2 08 00").At(image.At(reads)) ||
        image.U32(reads + 14) != image.U32(reads + 2) + 4)
        throw std::runtime_error("the mouse's movement getter (" + Hex(reads) + ") does not store two consecutive floats of the input");
    const std::uint32_t turn = Rel32(image, site + 80);
    if (!image.Text().Contains(turn)) throw std::runtime_error("the camera mode's pitch turn is not in the code");
    return turn;
}

Controls FindControlsIn(const Image& image, const Client& client, const std::filesystem::path& gameDir) {
    Controls c;
    const std::vector<resources::Row> rows = resources::ParseRows(resources::Read(gameDir, "keymap", "2da", resources::kTwoDa, true));
    c.cameraRotate = resources::PairAction(rows, "CameraRotateLeft", "CameraRotateRight");
    c.moveSideways = resources::PairAction(rows, "ActionLeft", "ActionRight");
    c.keymapValue = ActionGetter(image, c.cameraRotate, "CameraRotateLeft/Right");
    if (ActionGetter(image, c.moveSideways, "ActionLeft/Right") != c.keymapValue)
        throw std::runtime_error("the move's sideways keys are read through another getter than the camera's turn");
    // The camera's turn reads the app manager and the right button's switch,
    // asks the client for its options, tests the Mouse Look bit in them and
    // flips the switch when it is set: the switch XOR the option. The
    // manager, the switch, the client's offset, the options' getter and the
    // bit are read off it.
    const std::vector<std::uint32_t> at = FindAll(image, image.Text().rva, image.Text().size,
                                                  Pattern("8B 15 ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? 8B 2D ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? "
                                                          "8B 4A ?? E8 ?? ?? ?? ?? F6 40 ?? ?? 74 ?? 33 C0 85 ED 0F 94 C0 8B E8"));
    if (at.size() != 1) throw std::runtime_error("the camera's mouse turn switch is in " + std::to_string(at.size()) + " places, not one");
    if (image.RvaOf(image.U32(at[0] + 2)) != client.manager || *image.At(at[0] + 34) != client.client)
        throw std::runtime_error("the camera's mouse turn reads the options from another global than the app manager (" + Hex(at[0]) + ")");
    const std::optional<std::uint32_t> held = image.RvaOf(image.U32(at[0] + 21));
    if (!held || !image.Data().Contains(*held, 4)) throw std::runtime_error("the right button's mouse turn switch is not in .data");
    c.mouseLookHeld = *held;
    const std::uint32_t options = Rel32(image, at[0] + 36);
    if (!image.Text().Contains(options, 7) || !Pattern("8B 41 ?? 8B 40 ?? C3").At(image.At(options)))
        throw std::runtime_error("the options' getter (" + Hex(options) + ") is not two field reads");
    c.optionsInClient = *image.At(options + 2);
    c.optionsInGame = *image.At(options + 5);
    c.mouseLookByte = *image.At(at[0] + 42);
    c.mouseLookBit = *image.At(at[0] + 43);
    if (!c.mouseLookBit || (c.mouseLookBit & (c.mouseLookBit - 1)))
        throw std::runtime_error("the Mouse Look option is tested against " + Hex(c.mouseLookBit) + ", not one bit");
    // The camera's update by the camera option: a jump table switch over the
    // option byte, whose cases for options 0 and 1 call an update on the
    // camera and whose case for option 2 calls one with an argument.
    const std::vector<std::uint32_t> pick = FindAll(image, image.Text().rva, image.Text().size, Pattern("0F B6 40 ?? 83 F8 04 77 ?? FF 24 85"));
    if (pick.size() != 1) throw std::runtime_error("the camera option's switch is in " + std::to_string(pick.size()) + " places, not one");
    if (*image.At(pick[0] - 5) != 0xE8 || Rel32(image, pick[0] - 4) != options)
        throw std::runtime_error("the camera option's switch (" + Hex(pick[0]) + ") does not read the byte from the options' getter");
    const std::optional<std::uint32_t> table = image.RvaOf(image.U32(pick[0] + 12));
    if (!table || !image.Text().Contains(*table, 12)) throw std::runtime_error("the camera option's jump table is not in the code (" + Hex(pick[0]) + ")");
    const auto entry = [&](std::uint32_t option) {
        const std::optional<std::uint32_t> at = image.RvaOf(image.U32(*table + 4 * option));
        if (!at || !image.Text().Contains(*at, 12)) throw std::runtime_error("camera option " + std::to_string(option) + "'s case is not in the code");
        return *at;
    };
    const std::uint32_t follow = entry(0), freeCase = entry(1), followWithArg = entry(2);
    if (!Pattern("8B CE E8").At(image.At(follow)) || !Pattern("8B CE E8").At(image.At(freeCase)) ||
        !Pattern("8B 44 24 ?? 50 8B CE E8").At(image.At(followWithArg)))
        throw std::runtime_error("the camera options' cases are not the three update calls (" + Hex(*table) + ")");
    c.followUpdate = Rel32(image, follow + 3);
    c.followUpdateWithArg = Rel32(image, followWithArg + 8);
    if (!image.Text().Contains(c.followUpdate) || !image.Text().Contains(c.followUpdateWithArg))
        throw std::runtime_error("the camera's follow updates are not in the code");
    c.mousePitch = FindMousePitchIn(image);
    return c;
}

}  // namespace

Controls FindControls(const Image& image, const Client& client, const std::filesystem::path& gameDir) {
    return FindControlsIn(image, client, gameDir);
}
std::uint32_t FindMousePitch(const Image& image) { return FindMousePitchIn(image); }
Head FindHead(const Image& image) { return FindHeadIn(image); }
Parts FindParts(const Image& image) { return FindPartsIn(image); }
Solids FindSolids(const Image& image, const ObjectTypes& types) { return FindSolidsIn(image, types); }

ObjectTypes FindObjectTypes(const Image& image, const ScriptObjectTypes& script) {
    std::vector<ObjectTypes> found;
    for (const std::uint32_t at : FindAll(image, image.Text().rva, image.Text().size, Pattern("83 C0 ?? 83 F8 ?? 77 ?? FF 24 85"))) {
        const int first = -static_cast<std::int8_t>(*image.At(at + 2));
        // cmp eax, imm8 sign-extends: a byte past 0x7F bounds nothing a table holds.
        if (*image.At(at + 5) > 0x7F) continue;
        const int cases = *image.At(at + 5) + 1;
        const std::optional<std::uint32_t> table = image.RvaOf(image.U32(at + 11));
        if (!table || (!image.Rdata().Contains(*table, 4u * cases) && !image.Text().Contains(*table, 4u * cases))) continue;
        // The kind each script value is the case of, and how many cases give it.
        int kind[4] = {}, hits[4] = {};
        const int wanted[4] = {script.creature, script.item, script.door, script.placeable};
        bool shaped = true;
        for (int c = 0; c < cases && shaped; ++c) {
            const std::optional<std::uint32_t> entry = image.RvaOf(image.U32(*table + 4u * c));
            if (!entry || !image.Text().Contains(*entry, 5) || (*image.At(*entry) & 0xF8) != 0xB8) {
                shaped = false;
                break;
            }
            const std::int32_t value = image.I32(*entry + 1);
            for (int k = 0; k < 4; ++k)
                if (value == wanted[k]) {
                    kind[k] = first + c;
                    ++hits[k];
                }
        }
        if (!shaped || std::any_of(std::begin(hits), std::end(hits), [](int n) { return n != 1; })) continue;
        if (kind[1] < 0 || kind[2] < 0 || kind[3] < 0) continue;
        found.push_back({kind[1], kind[3], kind[2]});
    }
    if (found.size() != 1)
        throw std::runtime_error(std::to_string(found.size()) +
                                 " switches turn the game's object types into OBJECT_TYPE_CREATURE, _ITEM, _DOOR and _PLACEABLE, each once; one was expected");
    return found[0];
}

ScriptObjectTypes ReadScriptObjectTypes(const std::filesystem::path& gameDir) {
    // The game's own copy: the engine never reads nwscript.nss, so a copy in
    // the override folder is a modder's, not what the scripts were compiled with.
    const std::vector<std::uint8_t> bytes = resources::Read(gameDir, "nwscript", "nss", resources::kScriptSource, false);
    const std::string text(bytes.begin(), bytes.end());
    return {resources::ScriptInteger(text, "OBJECT_TYPE_CREATURE"), resources::ScriptInteger(text, "OBJECT_TYPE_ITEM"),
            resources::ScriptInteger(text, "OBJECT_TYPE_DOOR"), resources::ScriptInteger(text, "OBJECT_TYPE_PLACEABLE")};
}

namespace {

template <class T, class F>
Part<T> Try(F find) {
    try {
        return {find(), {}};
    } catch (const std::exception& e) {
        return {std::nullopt, e.what()};
    }
}

}  // namespace

Found Discover(const Image& image, const std::filesystem::path& gameDir) {
    Found f;
    f.camera = FindCamera(image);
    f.client = FindClient(image);
    f.look = Try<Look>([&] { return FindLook(image, f.camera); });
    f.head = Try<Head>([&] { return FindHead(image); });
    f.solids = Try<Solids>([&] { return FindSolids(image, FindObjectTypes(image, ReadScriptObjectTypes(gameDir))); });
    f.controls = Try<Controls>([&] { return FindControls(image, f.client, gameDir); });
    f.parts = Try<Parts>([&] { return FindParts(image); });
    return f;
}

}  // namespace uht::odyssey::found
