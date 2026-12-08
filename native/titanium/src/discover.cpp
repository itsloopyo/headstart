// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "discover.h"

#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <vector>

namespace uht::titanium::found {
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

// The vtable of the class's complete object, refusing a class whose type
// descriptor or locator the exe holds twice. Core's VtableOf resolves those to
// the first, and a duplicate here means the class is not the one this backend
// was written against.
std::uint32_t OnlyVtable(const Image& image, const std::string& decorated) {
    const cameraunlock::memory::pe::Section& d = image.Data();
    const cameraunlock::memory::pe::Section& r = image.Rdata();
    const std::size_t n = decorated.size() + 1;
    std::vector<std::uint32_t> vtables;
    for (std::uint32_t at = d.rva + 8; at + n <= d.rva + d.size; ++at) {
        if (std::memcmp(image.At(at), decorated.c_str(), n) != 0) continue;
        const auto td = static_cast<std::uint32_t>(image.PointerOf(at - 8));
        for (std::uint32_t col = r.rva; col + 20 <= r.rva + r.size; col += 4) {
            if (image.U32(col + 12) != td || image.U32(col) != 0 || image.U32(col + 4) != 0) continue;
            const auto colPointer = static_cast<std::uint32_t>(image.PointerOf(col));
            for (std::uint32_t slot = r.rva; slot + 8 <= r.rva + r.size; slot += 4) {
                if (image.U32(slot) != colPointer) continue;
                const std::optional<std::uint32_t> first = image.RvaOf(image.U32(slot + 4));
                if (first && image.Text().Contains(*first)) vtables.push_back(slot + 4);
            }
        }
    }
    if (vtables.size() != 1)
        throw std::runtime_error("expected one vtable for " + decorated + ", found " + std::to_string(vtables.size()));
    return vtables[0];
}

// A one-byte displacement or immediate at `at`, which x86 sign-extends: one
// of 0x80 or more is negative, and no offset this backend reads is.
std::uint32_t Disp8(const Image& image, std::uint32_t at, const std::string& what) {
    const std::uint8_t v = *image.At(at);
    if (v >= 0x80) throw std::runtime_error(what + " is at a negative offset (" + Hex(v) + ")");
    return v;
}

std::uint32_t OnlyCall(const Image& image, std::uint32_t target, const std::string& what) {
    const std::vector<std::uint32_t> calls = cameraunlock::memory::pe::CallsTo(image, target);
    if (calls.size() != 1) throw std::runtime_error(what + " (" + Hex(target) + ") is called from " + std::to_string(calls.size()) + " places, not one");
    return calls[0];
}

// The function that starts at `fn` returns with `ret n` (`n` as "C2 08 00").
void Returns(const Image& image, std::uint32_t fn, std::uint32_t reach, const char* ret, const std::string& what) {
    const std::optional<std::uint32_t> at = Find(image, fn, reach, Pattern(ret));
    if (!at || cameraunlock::memory::pe::FunctionStart(image, *at, reach) != fn) throw std::runtime_error(what + " (" + Hex(fn) + ") does not return with " + ret);
}

// The field a meta getter of engine::camera::Camera reads off the render
// camera the controller keeps: the slot of the getter's vtable that loads the
// controller's camera at +camera and the float at +field off it (HFOVDegrees
// then scales it to degrees). engine::camera::Camera is the class's name in the
// module's RTTI.
struct Getter {
    std::uint32_t cameraInController = 0, field = 0;
};
Getter MetaGetter(const Image& image, const std::string& property) {
    const std::string name = ".?AV?$PrimitiveMetaTypeGetSet@MVCamera@camera@engine@@$1?Get" + property + "@123@QBEMXZ$1?Set" + property +
                             "@123@QAEXM@Z@meta@@";
    const std::uint32_t vtable = OnlyVtable(image, name);
    const Pattern getter("8B 44 24 04 8B 48 ?? D9 41");
    std::vector<Getter> found;
    for (std::uint32_t slot = 0; slot < 32; ++slot) {
        const std::optional<std::uint32_t> fn = image.RvaOf(image.U32(vtable + 4 * slot));
        if (!fn || !image.Text().Contains(*fn, 16)) break;
        if (getter.At(image.At(*fn)))
            found.push_back({Disp8(image, *fn + 6, "Camera's " + property + " camera"), Disp8(image, *fn + 9, "Camera's " + property + " field")});
    }
    if (found.size() != 1) throw std::runtime_error("the meta getter of Camera's " + property + " has " + std::to_string(found.size()) + " reads of a camera field, not one");
    return found[0];
}

Camera FindCamera(const Image& image, std::uint32_t& copy) {
    Camera c;
    c.vtable = OnlyVtable(image, ".?AVCamera@pure3d@@");
    const Getter hfov = MetaGetter(image, "HFOVDegrees");
    const Getter nearPlane = MetaGetter(image, "NearPlane");
    if (hfov.cameraInController != nearPlane.cameraInController)
        throw std::runtime_error("Camera's HFOVDegrees and NearPlane getters read different render cameras");
    c.hfov = hfov.field;
    c.nearPlane = nearPlane.field;
    // pure3d::Camera's copy, thiscall(destination, source): after a null
    // check of the source it copies the byte at +8 and the float at +0Ch,
    // then takes the address of the source's view, and further on passes the
    // source's and the destination's world matrices to a matrix copy.
    const std::vector<std::uint32_t> copies = FindAll(image, image.Text().rva, image.Text().size,
                                                      Pattern("56 57 8B 7C 24 0C 8B F1 85 FF 0F 84 ?? ?? ?? ?? 8A 47 08 88 46 08 D9 47 0C D9 5E 0C 8D 4F"));
    if (copies.size() != 1) throw std::runtime_error("pure3d::Camera's copy has " + std::to_string(copies.size()) + " matches, not one");
    copy = copies[0];
    c.view = Disp8(image, copy + 30, "pure3d::Camera's view");
    const std::optional<std::uint32_t> world = Find(image, copy, 0x100, Pattern("8D 97 ?? ?? ?? ?? 52 8D 8E"));
    if (!world || image.U32(*world + 9) != image.U32(*world + 2)) throw std::runtime_error("pure3d::Camera's copy does not copy a world matrix after the view");
    c.world = image.U32(*world + 2);
    if (c.world != c.view + 0x40) throw std::runtime_error("pure3d::Camera's world matrix does not follow its view (" + Hex(c.view) + ", " + Hex(c.world) + ")");
    // SetFOV opens by comparing the FOV it is given with the one at +hfov,
    // testing the orthographic flag at +ortho and storing the new FOV at
    // +hfov. After it takes the tangent of half the FOV it stores it across,
    // divides it by the aspect and stores that down.
    std::vector<std::uint32_t> own;
    for (const std::uint32_t at : FindAll(image, image.Text().rva, image.Text().size,
                                          Pattern("F3 0F 10 44 24 04 0F 2E 41 ?? 9F F6 C4 44 7B ?? 80 79 ?? 00 F3 0F 11 41")))
        if (*image.At(at + 9) == c.hfov && *image.At(at + 24) == c.hfov) own.push_back(at);
    if (own.size() != 1) throw std::runtime_error("pure3d::Camera's SetFOV has " + std::to_string(own.size()) + " matches, not one");
    c.setFov = own[0];
    c.ortho = Disp8(image, c.setFov + 18, "pure3d::Camera's orthographic flag");
    const std::optional<std::uint32_t> tangent = Find(image, c.setFov + 25, 0x20, Pattern("D9 F2"));
    const std::optional<std::uint32_t> across = tangent ? Find(image, *tangent + 2, 0x10, Pattern("D9 59")) : std::nullopt;
    const std::optional<std::uint32_t> aspect = across ? Find(image, *across + 3, 0x20, Pattern("F3 0F 5E 41")) : std::nullopt;
    const std::optional<std::uint32_t> down = aspect ? Find(image, *aspect + 5, 0x20, Pattern("F3 0F 11 41")) : std::nullopt;
    if (!down) throw std::runtime_error("pure3d::Camera's SetFOV (" + Hex(c.setFov) + ") does not set the tangents of half its view");
    c.tanAcross = Disp8(image, *across + 2, "pure3d::Camera's tangent across");
    c.aspect = Disp8(image, *aspect + 4, "pure3d::Camera's aspect");
    c.tanDown = Disp8(image, *down + 4, "pure3d::Camera's tangent down");
    Returns(image, c.setFov, 0x80, "C2 04 00", "pure3d::Camera's SetFOV");
    if (c.view <= c.hfov || c.view - c.hfov > kMostLens)
        throw std::runtime_error("pure3d::Camera's lens from +" + Hex(c.hfov) + " to +" + Hex(c.view) + " is not one of at most " + Hex(kMostLens) + " bytes");
    for (const std::uint32_t field : {c.aspect, c.tanAcross, c.tanDown})
        if (field <= c.hfov || field >= c.view)
            throw std::runtime_error("pure3d::Camera's SetFOV sets +" + Hex(field) + ", outside its lens between +" + Hex(c.hfov) + " and +" + Hex(c.view));
    return c;
}

Handover FindHandover(const Image& image, std::uint32_t copy) {
    // Two calls of the copy in a row, on fields four bytes apart.
    std::vector<std::uint32_t> sites;
    for (const std::uint32_t at : FindAll(image, image.Text().rva, image.Text().size, Pattern("8B 4E ?? 53 E8 ?? ?? ?? ?? 8B 4E ?? 57 E8")))
        if (Rel32(image, at + 5) == copy && Rel32(image, at + 14) == copy && *image.At(at + 11) == *image.At(at + 2) + 4) sites.push_back(at);
    if (sites.size() != 1) throw std::runtime_error("the viewport's copies of the camera are made in " + std::to_string(sites.size()) + " places, not one");
    Handover h;
    h.copy = copy;
    h.function = cameraunlock::memory::pe::FunctionStart(image, sites[0], 0x80);
    // It opens by taking its first two arguments, the camera and the cull
    // camera, and uses the camera again when the cull camera is null.
    if (!Pattern("53 8B 5C 24 08 56 8B 31 57 8B 7C 24 14 85 FF 0F 44 FB").At(image.At(h.function)))
        throw std::runtime_error("the viewport's hand-over (" + Hex(h.function) + ") does not take the camera and the cull camera as its first two arguments");
    // Its own return, the first that ends a function after the copies, takes
    // the four arguments off the stack: `ret 10h`, then the padding after it.
    const std::optional<std::uint32_t> ret = Find(image, sites[0], 0x80, Pattern("C2 10 00 CC"));
    if (!ret || cameraunlock::memory::pe::FunctionStart(image, *ret, 0x200) != h.function)
        throw std::runtime_error("the viewport's hand-over (" + Hex(h.function) + ") does not return four arguments");
    return h;
}

// The function a Lua native registered as `name` runs: the registration builds
// the native's closure, storing the function at +10h in it, then pushes its name.
std::uint32_t Native(const Image& image, const std::string& name, std::uint32_t* pushedAt = nullptr) {
    const std::optional<std::uint32_t> text = cameraunlock::memory::pe::UniqueString(image, name, cameraunlock::memory::pe::StringStart::AfterNulOrAligned4);
    if (!text) throw std::runtime_error("the native " + name + " is not named once in the module");
    const std::vector<std::uint32_t> pushes = cameraunlock::memory::pe::Pushes(image, *text);
    if (pushes.size() != 1) throw std::runtime_error("the native " + name + " is registered in " + std::to_string(pushes.size()) + " places, not one");
    const std::optional<std::uint32_t> store = FindLast(image, pushes[0] - 0x30, 0x30, Pattern("C7 40 10"));
    if (!store) throw std::runtime_error("the native " + name + " is registered with no closure before it");
    const std::optional<std::uint32_t> fn = image.RvaOf(image.U32(*store + 3));
    if (!fn || !image.Text().Contains(*fn)) throw std::runtime_error("the native " + name + "'s closure does not hold a function in the module");
    if (pushedAt) *pushedAt = pushes[0];
    return *fn;
}

// A camera native's test reads the flags field, shifts it right by the bit
// (none for bit 0, and a shift by one has its own encoding) and returns the
// lowest bit. The first native read sets where the flags are; the others
// must read the same field.
int FlagBit(const Image& image, const std::string& name, std::optional<std::uint32_t>& flags, std::uint32_t* pushedAt = nullptr) {
    const std::uint32_t fn = Native(image, name, pushedAt);
    const std::uint8_t* p = image.At(fn);
    std::uint32_t field = 0;
    if (Pattern("8B 01").At(p)) p += 2;
    else if (Pattern("8B 41").At(p)) {
        field = Disp8(image, fn + 2, "the field " + name + " reads");
        p += 3;
    } else
        throw std::runtime_error("the native " + name + " does not read a field of the camera manager");
    if (!flags) flags = field;
    if (field != *flags) throw std::runtime_error("the native " + name + " reads +" + Hex(field) + ", not the flags at +" + Hex(*flags));
    int bit = 0;
    if (Pattern("D1 E8").At(p)) {
        bit = 1;
        p += 2;
    } else if (Pattern("C1 E8").At(p)) {
        bit = p[2];
        p += 3;
    }
    if (bit > 31) throw std::runtime_error("the native " + name + " shifts by " + std::to_string(bit) + ", past a 32-bit field");
    if (!Pattern("83 E0 01 C3").At(p)) throw std::runtime_error("the native " + name + " does not test one bit");
    return bit;
}

CameraManager FindCameraManager(const Image& image) {
    CameraManager m;
    std::uint32_t pushed = 0;
    std::optional<std::uint32_t> flags;
    m.game = FlagBit(image, "cm_IsGameCameraActive", flags, &pushed);
    m.dramatic = FlagBit(image, "cm_IsDramaticCameraActive", flags);
    m.scripted = FlagBit(image, "cm_IsScriptedCameraActive", flags);
    m.framer = FlagBit(image, "cm_IsFramerCamActive", flags);
    m.flags = *flags;
    // The natives are registered by a member of the manager (its `this` goes
    // into each closure), called once, from the manager's set-up, which is
    // itself called once, with the global loaded as its `this`.
    const std::uint32_t registers = cameraunlock::memory::pe::FunctionStart(image, pushed, 0x1000);
    const std::uint32_t setUp = cameraunlock::memory::pe::FunctionStart(image, OnlyCall(image, registers, "the camera natives' registration"), 0x1000);
    const std::uint32_t site = OnlyCall(image, setUp, "the camera manager's set-up");
    if (!Pattern("8B 0D").At(image.At(site - 6))) throw std::runtime_error("the camera manager's set-up is not called on a global");
    const std::optional<std::uint32_t> global = image.RvaOf(image.U32(site - 4));
    if (!global || !image.Data().Contains(*global, 4)) throw std::runtime_error("the camera manager's global is not in .data");
    m.global = *global;
    return m;
}

GameStates FindGameStates(const Image& image) {
    GameStates s;
    // It pushes the state's id, calls the status function and counts the NIS
    // state as active while the status is 2 to 5.
    const std::uint32_t asks = Native(image, "nis_IsNISGameStateActive");
    if (!Pattern("6A ?? E8 ?? ?? ?? ?? 83 C0 FE 83 C4 04 B9 03 00 00 00 3B C8").At(image.At(asks)))
        throw std::runtime_error("nis_IsNISGameStateActive does not ask for one state's status");
    s.nis = Disp8(image, asks + 1, "the NIS state's id");
    const std::uint32_t status = Rel32(image, asks + 3);
    const std::optional<std::uint32_t> index = Find(image, status, 0x40, Pattern("6B C0 ?? 03 05"));
    if (!index) throw std::runtime_error("the game state status function (" + Hex(status) + ") does not index a table");
    s.stride = Disp8(image, *index + 2, "the game state table's stride");
    const std::optional<std::uint32_t> table = image.RvaOf(image.U32(*index + 5));
    const std::optional<std::uint32_t> list = Find(image, status, 0x80, Pattern("8B 35 ?? ?? ?? ?? 8D 44 24 ?? 50 8B CE E8"));
    if (!list) throw std::runtime_error("the game state status function does not look among the running states");
    const std::optional<std::uint32_t> running = image.RvaOf(image.U32(*list + 2));
    if (!table || !running || !image.Data().Contains(*table, 4) || !image.Data().Contains(*running, 4))
        throw std::runtime_error("the game state table or the running states are not globals in .data");
    s.table = *table;
    s.running = *running;
    s.inGame = OnlyVtable(image, ".?AVInGameState@proto@@");
    return s;
}

std::uint32_t Global(const Image& image, std::uint32_t at, const std::string& what) {
    const std::optional<std::uint32_t> rva = image.RvaOf(image.U32(at));
    if (!rva || !image.Data().Contains(*rva, 4)) throw std::runtime_error(what + " is not a global in .data");
    return *rva;
}

// A reticle's element: its constructor sets up "<path>._y", and
// FEHudTargeting's constructor builds the element at its offset in it.
struct Element {
    Reticle reticle;
    std::uint32_t variable = 0, owner = 0;
};
Element FindElement(const Image& image, const std::string& path) {
    Element e;
    e.reticle.path = path;
    const std::string y = path + "._y";
    const std::optional<std::uint32_t> text = cameraunlock::memory::pe::UniqueString(image, y, cameraunlock::memory::pe::StringStart::AfterNulOrAligned4);
    if (!text) throw std::runtime_error(y + " is not named once in the module");
    const std::vector<std::uint32_t> pushes = cameraunlock::memory::pe::Pushes(image, *text);
    if (pushes.size() != 1) throw std::runtime_error(y + " is pushed in " + std::to_string(pushes.size()) + " places, not one");
    const std::optional<std::uint32_t> made = Find(image, pushes[0], 0x30, Pattern("8D 4E ?? 89 7C 24 ?? E8"));
    if (!made) throw std::runtime_error(y + " is not made into a variable of the element");
    e.reticle.y = Disp8(image, *made + 2, y + "'s variable");
    e.variable = Rel32(image, *made + 8);
    const std::uint32_t built = OnlyCall(image, cameraunlock::memory::pe::FunctionStart(image, pushes[0], 0x400), path + "'s element's constructor");
    if (!Pattern("8D 8E").At(image.At(built - 6))) throw std::runtime_error(path + "'s element is not built at an offset in its owner");
    e.reticle.element = image.U32(built - 4);
    e.owner = cameraunlock::memory::pe::FunctionStart(image, built, 0x400);
    return e;
}

Hud FindHud(const Image& image, const Camera& camera) {
    Hud h;
    const Element weapon = FindElement(image, "_level0.mcAnchor.manualTargetHUD");
    const Element vehicle = FindElement(image, "_level0.mcAnchor.vehicleReticulesHUD");
    if (weapon.owner != vehicle.owner) throw std::runtime_error("the weapon's and the vehicle's reticles are built by different owners");
    if (weapon.variable != vehicle.variable) throw std::runtime_error("the weapon's and the vehicle's reticles make their _y with different constructors");
    h.weapon = weapon.reticle;
    h.vehicle = vehicle.reticle;
    h.powers.path = "_level0.mcAnchor.mcSwitchReticule";
    for (const char* axis : {"._x", "._y"}) {
        const std::string name = h.powers.path + axis;
        const std::optional<std::uint32_t> text = cameraunlock::memory::pe::UniqueString(image, name, cameraunlock::memory::pe::StringStart::AfterNulOrAligned4);
        if (!text) throw std::runtime_error(name + " is not named once in the module");
        const std::vector<std::uint32_t> pushes = cameraunlock::memory::pe::Pushes(image, *text);
        if (pushes.size() != 1 || cameraunlock::memory::pe::FunctionStart(image, pushes[0], 0x400) != weapon.owner)
            throw std::runtime_error(name + " is not set up once, by FEHudTargeting's constructor");
        const std::optional<std::uint32_t> at = Find(image, pushes[0], 0x20, Pattern("8D BE"));
        if (!at) throw std::runtime_error(name + " is not made into a variable of FEHudTargeting");
        (axis[2] == 'x' ? h.powers.x : h.powers.y) = image.U32(*at + 2);
    }
    h.variable = weapon.variable;
    Returns(image, h.variable, 0x80, "C2 08 00", "the HUD variable's constructor");
    // The constructor ends by calling set for the first value, then returns.
    const std::optional<std::uint32_t> first = Find(image, h.variable, 0x80, Pattern("E8 ?? ?? ?? ?? 5F 8B C6 5E C2 08 00"));
    if (!first) throw std::runtime_error("the HUD variable's constructor does not set its first value");
    h.set = Rel32(image, *first + 1);
    Returns(image, h.set, 0x80, "C2 18 00", "the HUD variable's set");
    // Set opens by passing on the address of the value it compares and keeps.
    if (!Pattern("56 8B F1 57 8D 7E ?? 57").At(image.At(h.set))) throw std::runtime_error("the HUD variable's set does not keep a value in the variable");
    h.value = Disp8(image, h.set + 6, "the HUD variable's value");
    // Flush goes on when the variable's changed byte is set or its argument
    // asks, sets the changed byte and calls into the movie.
    const std::vector<std::uint32_t> flushes =
        FindAll(image, image.Text().rva, image.Text().size, Pattern("56 8B F1 80 7E ?? 00 57 75 ?? 80 7C 24 0C 00 74 ?? C6 46 ?? 01 E8"));
    if (flushes.size() != 1) throw std::runtime_error("the HUD variable's flush has " + std::to_string(flushes.size()) + " matches, not one");
    h.flush = flushes[0];
    Returns(image, h.flush, 0x80, "C2 04 00", "the HUD variable's flush");

    const std::vector<std::uint32_t> scales = FindAll(image, image.Text().rva, image.Text().size,
                                                      Pattern("80 7C 24 08 00 ?? ?? ?? ?? ?? ?? ?? ?? F3 0F 59 05 ?? ?? ?? ?? 74 ?? F3 0F 5C 05 ?? ?? ?? ?? F3 0F 11 00 C3"));
    if (scales.size() != 2) throw std::runtime_error("the stage's scalings to the screen have " + std::to_string(scales.size()) + " matches, not two");
    std::vector<std::uint32_t> callers[2];
    for (int i = 0; i < 2; ++i)
        for (const std::uint32_t site : cameraunlock::memory::pe::CallsTo(image, scales[i])) callers[i].push_back(cameraunlock::memory::pe::FunctionStart(image, site, 0x400));
    // The function that scales a point calls both; the reticles' _y only the one down.
    std::vector<std::uint32_t> both;
    for (const std::uint32_t a : callers[0])
        for (const std::uint32_t b : callers[1])
            if (a == b) both.push_back(a);
    if (both.size() != 1) throw std::runtime_error("the stage's scalings are called together from " + std::to_string(both.size()) + " functions, not one");
    std::vector<std::uint32_t> alone[2];
    for (int i = 0; i < 2; ++i)
        for (const std::uint32_t c : callers[i])
            if (c != both[0]) alone[i].push_back(c);
    if (!alone[0].empty() == !alone[1].empty())
        throw std::runtime_error("the stage's scalings are not told apart: neither or both is called on its own");
    const int downIs = alone[0].empty() ? 1 : 0;
    const std::uint32_t across = scales[1 - downIs], down = scales[downIs];
    h.across = Global(image, across + 0x11, "the stage's units across");
    h.left = Global(image, across + 0x1B, "the stage's offset from the left");
    h.down = Global(image, down + 0x11, "the stage's units down");
    h.top = Global(image, down + 0x1B, "the stage's offset from the top");
    if (alone[downIs].size() != 2)
        throw std::runtime_error("the stage's scaling down is called on its own from " + std::to_string(alone[downIs].size()) + " functions, not the two reticles'");

    // Both are called from one function, each with its element as `this`.
    std::uint32_t shows = 0;
    bool weaponShown = false, vehicleShown = false;
    for (const std::uint32_t placesY : alone[downIs]) {
        const std::uint32_t site = OnlyCall(image, placesY, "a reticle's placing");
        const std::uint32_t fn = cameraunlock::memory::pe::FunctionStart(image, site, 0x400);
        if (shows && fn != shows) throw std::runtime_error("the reticles are placed from different functions");
        shows = fn;
        const std::optional<std::uint32_t> on = FindLast(image, site - 0x10, 0x10, Pattern("8D 8E"));
        if (!on) throw std::runtime_error("a reticle's placing is not called on an element");
        const std::uint32_t element = image.U32(*on + 2);
        if (element == h.weapon.element) weaponShown = true;
        else if (element == h.vehicle.element) vehicleShown = true;
        else throw std::runtime_error("a reticle is placed on the element at +" + Hex(element) + ", neither reticle's");
    }
    if (!weaponShown || !vehicleShown) throw std::runtime_error("the reticles' placings are not one for each reticle");
    h.update = cameraunlock::memory::pe::FunctionStart(image, OnlyCall(image, shows, "the reticles' showing"), 0x400);
    Returns(image, h.update, 0x400, "C2 08 00", "FEHudTargeting's update");

    // The lock-on markers, both among the callers of the point scaling.
    std::vector<std::uint32_t> scalesPoints;
    for (const std::uint32_t site : cameraunlock::memory::pe::CallsTo(image, both[0])) scalesPoints.push_back(cameraunlock::memory::pe::FunctionStart(image, site, 0x400));
    std::vector<std::uint32_t> floating;
    for (const std::uint32_t fn : scalesPoints) {
        const std::optional<std::uint32_t> add = Find(image, fn, 0x40, Pattern("81 C6"));
        if (add && image.U32(*add + 2) == h.weapon.element && (floating.empty() || floating.back() != fn)) floating.push_back(fn);
    }
    if (floating.size() != 1) throw std::runtime_error("the floating lock's placing has " + std::to_string(floating.size()) + " matches, not one");
    h.floatingLock = floating[0];
    Returns(image, h.floatingLock, 0x80, "C2 0C 00", "the floating lock's placing");
    std::vector<std::uint32_t> brackets;
    for (const std::uint32_t fn : scalesPoints)
        for (const std::uint32_t site : cameraunlock::memory::pe::CallsTo(image, fn))
            if (site > h.update && site - h.update < 0x400 && cameraunlock::memory::pe::FunctionStart(image, site, 0x400) == h.update &&
                (brackets.empty() || brackets.back() != fn))
                brackets.push_back(fn);
    if (brackets.size() != 1) throw std::runtime_error("FEHudTargeting's update places " + std::to_string(brackets.size()) + " points, not the one lock target");
    h.lockTarget = brackets[0];
    Returns(image, h.lockTarget, 0x1000, "C2 0C 00", "the lock target's placing");
    // It loads its state argument and reads the point's x off it, later its y.
    const std::optional<std::uint32_t> state = Find(image, h.lockTarget, 0x20, Pattern("8B 7D 08 F3 0F 10 47"));
    if (!state) throw std::runtime_error("the lock target's placing does not read a point from its state");
    h.markerX = Disp8(image, *state + 7, "the lock target's x");
    const std::optional<std::uint32_t> second = Find(image, *state + 8, 0x30, Pattern("F3 0F 10 47"));
    if (!second) throw std::runtime_error("the lock target's placing does not read the point's y");
    h.markerY = Disp8(image, *second + 4, "the lock target's y");

    // pure3d::Camera's projection passes the camera's view on with the point,
    // then divides the point's x and y by the camera's two tangents.
    std::vector<std::uint32_t> projections;
    for (const std::uint32_t at : FindAll(image, image.Text().rva, image.Text().size, Pattern("56 8B F1 8B 4C 24 14 8D 46 ?? 50 51")))
        if (*image.At(at + 9) == camera.view) projections.push_back(at);
    if (projections.size() != 1) throw std::runtime_error("pure3d::Camera's projection has " + std::to_string(projections.size()) + " matches, not one");
    const std::optional<std::uint32_t> x = Find(image, projections[0], 0x80, Pattern("F3 0F 10 5C 24 04 F3 0F 5E 5E"));
    const std::optional<std::uint32_t> y = Find(image, projections[0], 0x80, Pattern("F3 0F 10 5C 24 08 F3 0F 5E 5E"));
    if (!x || !y || *image.At(*x + 10) != camera.tanAcross || *image.At(*y + 10) != camera.tanDown)
        throw std::runtime_error("pure3d::Camera's projection does not divide by the tangents its SetFOV sets");
    return h;
}

// The function a script function's name is registered with, checked by the
// first bytes it starts with.
std::uint32_t ScriptFunction(const Image& image, const std::string& name, const char* shape) {
    const std::optional<std::uint32_t> text = cameraunlock::memory::pe::UniqueString(image, name, cameraunlock::memory::pe::StringStart::AfterNulOrAligned4);
    if (!text) throw std::runtime_error("the script function name " + name + " is not in .rdata once");
    const std::vector<std::uint32_t> pushes = cameraunlock::memory::pe::Pushes(image, *text);
    if (pushes.size() != 1) throw std::runtime_error(name + "'s name is pushed in " + std::to_string(pushes.size()) + " places, not one");
    const std::uint32_t at = pushes[0];
    std::optional<std::uint32_t> fn;
    if (*image.At(at - 5) == 0x68) {
        fn = image.RvaOf(image.U32(at - 4));
    } else if (const std::optional<std::uint32_t> closure = FindLast(image, at - 0x20, 0x20, Pattern("C7 40 10"))) {
        fn = image.RvaOf(image.U32(*closure + 3));
    }
    const Pattern starts(shape);
    if (!fn || !image.Text().Contains(*fn, static_cast<std::uint32_t>(starts.Size())) || !starts.At(image.At(*fn)))
        throw std::runtime_error(name + " is not registered with a function of the shape it takes");
    return *fn;
}

Player FindPlayer(const Image& image) {
    // Each opens by comparing the handle's slot with 0FFFFh, the null handle,
    // and then loads the handles' global.
    const char* test = "8B 44 24 04 B9 FF FF 00 00 66 3B C1 74 ?? 8B 0D";
    Player p;
    // It loads the players' global and calls into it, then hands the result
    // and its out argument to a second call.
    p.local = ScriptFunction(image, "go_GetLocalPlayer", "8B 0D ?? ?? ?? ?? 56 E8 ?? ?? ?? ?? 8B 74 24 08 50 56 E8");
    // It compares its handle argument's slot with the null handle.
    p.joint = ScriptFunction(image, "go_GetJointPosition", "8B 44 24 08 83 EC 08 B9 FF FF 00 00 56 66 3B C1 74");
    p.inVehicle = ScriptFunction(image, "go_IsInVehicle", test);
    p.dead = ScriptFunction(image, "go_IsDead", test);
    return p;
}

Strafe FindStrafe(const Image& image) {
    const auto unique = [&](const char* what, const char* pattern) {
        const std::vector<std::uint32_t> at = FindAll(image, image.Text().rva, image.Text().size, Pattern(pattern));
        if (at.size() != 1) throw std::runtime_error(std::string(what) + " has " + std::to_string(at.size()) + " matches, not one");
        return at[0];
    };
    // The facing opens by testing its object handle's slot against 0FFFFh.
    const std::uint32_t facing = unique("the strafe's facing", "83 EC 54 0F B7 41 ?? BA FF FF 00 00 89 0C 24 66 3B C2 0F 84");
    // The step reads the body's heading and the turn rate, and leaves the
    // target as it is when the rate is not above zero.
    const std::uint32_t step = unique("the strafe's heading step", "83 EC 0C 8B 41 ?? F3 0F 10 80 ?? ?? ?? ?? 8B 49 ?? 0F 57 C9 F3 0F 11 04 24 F3 0F 10 81");
    const std::vector<std::uint32_t> facings = cameraunlock::memory::pe::CallsTo(image, facing), steps = cameraunlock::memory::pe::CallsTo(image, step);
    if (facings.size() != 1 || steps.size() != 1 || steps[0] < facings[0] || steps[0] - facings[0] > 0x80)
        throw std::runtime_error("the strafe's facing and heading step are not called once each, one after the other");
    // Both are handed the same object (mov ecx, esi shortly before each call),
    // so the facing's handle offset reads the step's object too.
    const auto fromEsi = [&](std::uint32_t call) {
        for (std::uint32_t at = call - 0x20; at < call; ++at)
            if (image.At(at)[0] == 0x8B && image.At(at)[1] == 0xCE) return true;
        return false;
    };
    if (!fromEsi(facings[0]) || !fromEsi(steps[0])) throw std::runtime_error("the strafe's facing and heading step are not handed the same object");
    Strafe s;
    s.step = step;
    s.handle = *image.At(facing + 6);
    return s;
}

Chase FindChase(const Image& image) {
    const auto unique = [&](const char* what, const char* pattern) {
        const std::vector<std::uint32_t> at = FindAll(image, image.Text().rva, image.Text().size, Pattern(pattern));
        if (at.size() != 1) throw std::runtime_error(std::string(what) + " has " + std::to_string(at.size()) + " matches, not one");
        return at[0];
    };
    Chase c;
    // The update opens on the message's low word: 1 is its init, and the
    // jump past that lands on the compare with the per-frame message.
    c.update = unique("the chase camera's update", "66 8B 44 24 08 81 EC C0 00 00 00 56 8B F1 66 83 F8 01 75");
    const std::uint32_t frame = c.update + 0x14 + static_cast<std::int8_t>(*image.At(c.update + 0x13));
    if (image.At(frame)[0] != 0xB9 || image.At(frame)[5] != 0x66 || image.At(frame)[6] != 0x3B || image.At(frame)[7] != 0xC1)
        throw std::runtime_error("the chase camera's update does not compare the message with a second value after its init");
    c.frameMessage = static_cast<std::uint16_t>(image.U32(frame + 1));
    const auto inUpdate = [&](std::uint32_t at) { return at > c.update && at - c.update < 0x2000; };
    // With look input it zeroes the seconds since the last one, else adds dt.
    const std::uint32_t since = unique("the chase camera's look input clock", "0F 57 C0 F3 0F 11 86 ?? ?? 00 00 39 86 ?? ?? 00 00 74 ?? F3 0F 11 86 ?? ?? 00 00 C6 86");
    if (!inUpdate(since)) throw std::runtime_error("the chase camera's look input clock is not in its update");
    c.sinceLook = image.U32(since + 7);
    c.lookAhead = unique("the chase camera's look-ahead", "83 EC 6C 56 57 8B F1 E8 ?? ?? ?? ?? 8B F8 D9 47 10 83 EC 14");
    const std::vector<std::uint32_t> aheadCalls = cameraunlock::memory::pe::CallsTo(image, c.lookAhead);
    if (aheadCalls.size() != 1 || !inUpdate(aheadCalls[0])) throw std::runtime_error("the chase camera's look-ahead is not called from its update alone");
    // Its init swaps a new tunables resource into the camera.
    const std::uint32_t bind = unique("the chase camera's tunables binding", "8B 4E ?? 8B E8 83 C4 1C 3B E9 74 ?? 3B CB 74 ?? 8B 11 8B 42 0C FF D0 89 6E");
    c.tunables = *image.At(bind + 2);
    if (*image.At(bind + 25) != c.tunables) throw std::runtime_error("the chase camera's tunables binding reads and writes different fields");
    // The wall turn compares the player's speed squared with the tunable's
    // square, the tunables read through a getter of the field the init binds.
    const std::uint32_t wall = unique("the chase camera's wall turn speed", "8B CE E8 ?? ?? ?? ?? 83 BE ?? ?? 00 00 01 F3 0F 10 98 ?? ?? 00 00");
    const std::uint32_t getter = wall + 7 + image.U32(wall + 3);
    if (image.At(getter)[0] != 0x8B || image.At(getter)[1] != 0x41 || image.At(getter)[2] != c.tunables || image.At(getter)[3] != 0xC3)
        throw std::runtime_error("the chase camera's wall turn does not read the tunables the init binds");
    const std::vector<std::uint32_t> wallCalls = cameraunlock::memory::pe::CallsTo(image, cameraunlock::memory::pe::FunctionStart(image, wall, 0x400));
    if (wallCalls.size() != 1 || !inUpdate(wallCalls[0])) throw std::runtime_error("the chase camera's wall turn is not called from its update alone");
    c.wallSpeed = image.U32(wall + 18);
    // The view heading adds the look-ahead yaw and pitch.
    const std::uint32_t ahead = unique("the chase camera's look-ahead angles", "D8 86 ?? ?? 00 00 F3 0F 10 86 ?? ?? 00 00 F3 0F 58 07");
    c.aheadYaw = image.U32(ahead + 2);
    c.aheadPitch = image.U32(ahead + 10);
    return c;
}

HeadHide FindHeadHide(const Image& image, const Player& player) {
    const auto unique = [&](const char* what, const char* pattern) {
        const std::vector<std::uint32_t> at = FindAll(image, image.Text().rva, image.Text().size, Pattern(pattern));
        if (at.size() != 1) throw std::runtime_error(std::string(what) + " has " + std::to_string(at.size()) + " matches, not one");
        return at[0];
    };
    const auto callee = [&](std::uint32_t call, const char* what) {
        if (image.At(call)[0] != 0xE8) throw std::runtime_error(std::string(what) + " is not called where expected");
        return call + 5 + image.U32(call + 1);
    };
    HeadHide h;
    // The build tests its dirty byte's local bit, then its world bits.
    h.rebuild = unique("the pose's matrix build", "F6 41 ?? 01 74 05 E8 ?? ?? ?? ?? 8A 41 ?? A8 02 74 0E A8 04");
    const std::uint8_t coreDirty = *image.At(h.rebuild + 2);
    if (*image.At(h.rebuild + 13) != coreDirty) throw std::runtime_error("the pose's matrix build tests two different dirty bytes");
    // The joint index hashes the empty name, compares, then looks the pose
    // component up by the name hash it pushes.
    h.jointIndex = unique("the joint index", "56 57 6A 00 6A 00 68 ?? ?? ?? ?? BE FF FF 00 00 E8 ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? 68 ?? ?? ?? ?? E8 ?? ?? ?? ?? 85 C0 74 ?? 83 C0 ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? E8");
    h.poseInComponent = *image.At(h.jointIndex + 61);
    if (h.poseInComponent == 0 || h.poseInComponent >= 0x80 || h.poseInComponent % 4)
        throw std::runtime_error("the joint index finds the pose at +" + std::to_string(h.poseInComponent) + " in its component, not a pointer past its start");
    h.hash = callee(h.jointIndex + 16, "the name hash");
    const auto rvaOf = [&](std::uint32_t at, const char* what) {
        const std::optional<std::uint32_t> rva = image.RvaOf(image.U32(at));
        if (!rva) throw std::runtime_error(std::string(what) + " points outside the game's image");
        return *rva;
    };
    h.poseName = rvaOf(h.jointIndex + 0x2E, "the pose component's name hash");
    h.component = callee(h.jointIndex + 0x32, "the component lookup");
    // go_GetJointPosition loads the handle table the same way every handle is
    // turned into its object: the slot is the handle's low half times 8, its
    // generation is compared with the high half, and the object is its +0.
    if (!Pattern("8B 0D ?? ?? ?? ?? 8B 09 0F B7 D0 8D 0C D1 C1 E8 10 66 39 41 ?? 75 ?? 8B 31").At(image.At(player.joint + 0x12)))
        throw std::runtime_error("go_GetJointPosition does not load the handle table where it is expected");
    h.handles = rvaOf(player.joint + 0x14, "the handle table");
    h.generation = *image.At(player.joint + 0x26);
    if (h.generation < 4 || h.generation > 6) throw std::runtime_error("a handle slot's generation overlaps its object or runs past the slot");
    // The consume's scale write: the skeleton, its rest scales, the pose's scales.
    const std::uint32_t write = unique("the consume's joint scale write", "C1 E0 04 8B C8 8B 42 ?? 8B 40 ?? F3 0F 10 04 08 ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? 03 C1 8B 42 ?? 03 C1");
    h.skeleton = *image.At(write + 7);
    h.restScales = *image.At(write + 10);
    h.scales = *image.At(write + 0x20);
    // After it the consume marks the pose dirty and reads the layout byte.
    const std::uint32_t mark = unique("the consume's dirty mark", "80 49 ?? 08 8B 41 ?? 8B D0 83 E2 06 80 FA 06");
    h.dirty = *image.At(mark + 2);
    h.layout = *image.At(mark + 6);
    // The pose's joint index moves to the core pose and passes its +0, the
    // skeleton's core, to the skeleton's joint index, which counts to its +0.
    // Each of the first two adds to or loads its argument and jumps on to the
    // next; the core pose's offset is read off the first.
    const auto jumpTarget = [&](std::uint32_t jmp, const char* what) {
        if (!image.Text().Contains(jmp, 5) || image.At(jmp)[0] != 0xE9) throw std::runtime_error(std::string(what) + " does not jump on");
        const std::uint32_t to = jmp + 5 + image.U32(jmp + 1);
        if (!image.Text().Contains(to, 16)) throw std::runtime_error(std::string(what) + " jumps outside the game's code");
        return to;
    };
    const std::uint32_t poseJoint = callee(h.jointIndex + 0x47, "the pose's joint index");
    if (!image.Text().Contains(poseJoint, 8) || !Pattern("83 C1 ?? E9").At(image.At(poseJoint)))
        throw std::runtime_error("the pose's joint index does not move to its core pose");
    h.core = *image.At(poseJoint + 2);
    const std::uint32_t coreJoint = jumpTarget(poseJoint + 3, "the pose's joint index");
    if (!Pattern("8B 09 E9").At(image.At(coreJoint))) throw std::runtime_error("the core pose's joint index does not pass its +0 on");
    const std::uint32_t skeletonJoint = jumpTarget(coreJoint + 2, "the core pose's joint index");
    if (!Pattern("8B 11 53 56 33 C0 57 85 D2 76").At(image.At(skeletonJoint)))
        throw std::runtime_error("the skeleton's joint index does not count to its +0");
    if (h.dirty != coreDirty + h.core) throw std::runtime_error("the consume's dirty byte is not the pose build's");
    // The build's local pass loops over the core pose's joints:
    //   xor esi, esi; cmp [ecx+count], esi; jbe
    const std::uint32_t local = callee(h.rebuild + 6, "the pose's local build");
    if (!image.Text().Contains(local, 0x60)) throw std::runtime_error("the pose's local build is outside the game's code");
    const std::vector<std::uint32_t> loop = FindAll(image, local, 0x60, Pattern("33 F6 39 71 ?? 0F 86"));
    if (loop.size() != 1) throw std::runtime_error("the pose's local build has " + std::to_string(loop.size()) + " joint loops, not one");
    h.coreCount = *image.At(loop[0] + 4);
    if (h.coreCount == 0 || h.coreCount >= 0x80 || h.coreCount % 4)
        throw std::runtime_error("the pose's local build counts its joints at +" + std::to_string(h.coreCount) + " in the core pose, over its skeleton");
    // The consume loads the same skeleton and joint count from the pose.
    const std::uint32_t loads = unique("the consume's skeleton and joint count", "8B 4B ?? 89 44 24 ?? 8B 43 ?? 89 4C 24 ?? 89 54 24 ?? 89 44 24");
    if (*image.At(loads + 2) != h.skeleton || *image.At(loads + 9) != h.core + h.coreCount)
        throw std::runtime_error("the consume's skeleton and joint count are not the ones the pose's build and consume write use");
    // It walks each joint's parents up to the one scaled.
    const std::uint32_t walk = unique("the consume's parent walk", "8B 4A ?? 8B 17 0F B7 04 41 3B C2 74 06 85 C0 77 F4");
    h.parents = *image.At(walk + 2);
    // The Pose's scalar deleting destructor, in its vtable's slot 5, calls
    // ~Pose, which starts by putting the Pose's vtable back. ~Pose is the
    // deleting destructor's first call, and its store of the vtable is checked
    // against the one found by RTTI.
    h.poseVtable = OnlyVtable(image, ".?AVPose@pure3d@@");
    const std::uint32_t deleting = rvaOf(h.poseVtable + 5 * 4, "the Pose's deleting destructor");
    if (!image.Text().Contains(deleting, 17) || !Pattern("56 8B F1 E8 ?? ?? ?? ?? F6 44 24 08 01 74 ?? 56 E8").At(image.At(deleting)))
        throw std::runtime_error("the Pose's vtable slot 5 does not read as its deleting destructor");
    h.destroy = deleting + 8 + image.U32(deleting + 4);
    if (!image.Text().Contains(h.destroy, 14)) throw std::runtime_error("the Pose's deleting destructor calls outside the game's code");
    if (!Pattern("56 8B F1 C7 06 ?? ?? ?? ?? 8B 4E 08 85 C9").At(image.At(h.destroy)) || rvaOf(h.destroy + 5, "~Pose's vtable") != h.poseVtable)
        throw std::runtime_error("~Pose does not start by putting the Pose's vtable back");
    return h;
}

}  // namespace

Found Discover(const Image& image) {
    Found f;
    std::uint32_t copy = 0;
    f.camera = FindCamera(image, copy);
    f.handover = FindHandover(image, copy);
    try {
        f.cameras.value = FindCameraManager(image);
    } catch (const std::exception& e) {
        f.cameras.why = e.what();
    }
    try {
        f.states.value = FindGameStates(image);
    } catch (const std::exception& e) {
        f.states.why = e.what();
    }
    try {
        f.hud.value = FindHud(image, f.camera);
    } catch (const std::exception& e) {
        f.hud.why = e.what();
    }
    try {
        f.player.value = FindPlayer(image);
    } catch (const std::exception& e) {
        f.player.why = e.what();
    }
    try {
        f.strafe.value = FindStrafe(image);
    } catch (const std::exception& e) {
        f.strafe.why = e.what();
    }
    try {
        f.chase.value = FindChase(image);
    } catch (const std::exception& e) {
        f.chase.why = e.what();
    }
    try {
        if (!f.player.value) throw std::runtime_error("the player's script functions were not found");
        f.headHide.value = FindHeadHide(image, *f.player.value);
    } catch (const std::exception& e) {
        f.headHide.why = e.what();
    }
    return f;
}

}  // namespace uht::titanium::found
