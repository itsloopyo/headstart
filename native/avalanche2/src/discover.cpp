// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "discover.h"

#include <hde32.h>

#include <cstdio>
#include <cstring>
#include <map>
#include <stdexcept>
#include <vector>

namespace uht::avalanche2::found {
namespace {

using cameraunlock::memory::pe::Image;
using cameraunlock::memory::pe::Pattern;
using cameraunlock::memory::pe::Rel32;
using cameraunlock::memory::pe::Rtti;

std::string Hex(std::uint32_t v) {
    char text[16];
    std::snprintf(text, sizeof text, "0x%X", v);
    return text;
}

constexpr const char* kCamera = ".?AVCCamera@NGraphicsEngine@@";
constexpr const char* kManager = ".?AVCCameraManager@NGraphicsEngine@@";
// How far into the update its matrix copies are looked for.
constexpr std::uint32_t kUpdateReach = 0x180;

// The signed 8-bit displacement or immediate at `at`, which every field and
// bone read here needs to be non-negative.
std::uint32_t Disp8(const Image& image, std::uint32_t at) {
    const auto v = static_cast<std::int8_t>(*image.At(at));
    if (v < 0) throw std::runtime_error("the byte at " + Hex(at) + " is negative (" + std::to_string(v) + "), not a field or bone");
    return static_cast<std::uint32_t>(v);
}

// The first instruction in the `reach` bytes of code from `from`, walked one
// whole instruction at a time, that `is` picks: its RVA.
template <class F>
std::optional<std::uint32_t> FirstInsn(const Image& image, std::uint32_t from, std::uint32_t reach, F is) {
    const cameraunlock::memory::pe::Section& t = image.Text();
    for (std::uint32_t at = from; at < from + reach && t.Contains(at, 16);) {
        hde32s hs;
        const unsigned len = hde32_disasm(image.At(at), &hs);
        if (len == 0 || (hs.flags & F_ERROR)) return std::nullopt;
        if (is(hs)) return at;
        at += len;
    }
    return std::nullopt;
}

// The index of the one slot of the vtable at `vtable` whose code, through any
// jump, `is` picks. The vtable ends at its first slot that is not code.
template <class F>
unsigned SlotWhere(const Image& image, const Rtti& rtti, std::uint32_t vtable, const std::string& what, F is) {
    std::optional<unsigned> found;
    for (unsigned i = 0;; ++i) {
        const std::optional<std::uint32_t> fn = rtti.Slot(vtable, i);
        if (!fn) break;
        if (!is(cameraunlock::memory::pe::Through(image, *fn))) continue;
        if (found) throw std::runtime_error(what + " is in slots " + std::to_string(*found) + " and " + std::to_string(i) + " of its vtable");
        found = i;
    }
    if (!found) throw std::runtime_error(what + " is in no slot of its vtable");
    return *found;
}

// Where the update copies the 16-dword matrix at `from` with a rep movsd,
// its destination field given as a byte or a dword: that field, or nothing
// when the update makes no such copy of `from`.
std::optional<std::uint32_t> CopyOf(const Image& image, std::uint32_t update, std::uint32_t from) {
    const std::uint8_t* f = reinterpret_cast<const std::uint8_t*>(&from);
    char tail[64];
    std::snprintf(tail, sizeof tail, "8D B3 %02X %02X %02X %02X B9 10 00 00 00 F3 A5", f[0], f[1], f[2], f[3]);
    std::optional<std::uint32_t> found;
    const auto take = [&](std::uint32_t to) {
        if (found && *found != to) throw std::runtime_error("the camera's update copies its matrix at +" + Hex(from) + " to two places");
        found = to;
    };
    for (const std::uint32_t at : cameraunlock::memory::pe::FindAll(image, update, kUpdateReach, Pattern((std::string("8D 7B ?? ") + tail).c_str())))
        take(Disp8(image, at + 2));
    for (const std::uint32_t at : cameraunlock::memory::pe::FindAll(image, update, kUpdateReach, Pattern((std::string("8D BB ?? ?? ?? ?? ") + tail).c_str())))
        take(image.U32(at + 2));
    return found;
}

Camera FindCamera(const Image& image, const Rtti& rtti) {
    const std::uint32_t vtable = rtti.VtableAt(kCamera, 0);
    // The update opens by copying the camera's transform matrix over its view
    // matrix; the two fields are read off that copy.
    const Pattern start("55 8B EC 53 8B D9 56 8D 83 ?? ?? ?? ?? 57 8B F8 8D B3 ?? ?? ?? ?? B9 10 00 00 00 F3 A5");
    const unsigned index = SlotWhere(image, rtti, vtable, "CCamera's matrix update", [&](std::uint32_t fn) { return start.At(image.At(fn)); });
    Camera c;
    c.slot = vtable + 4 * index;
    c.update = cameraunlock::memory::pe::Through(image, *rtti.Slot(vtable, index));
    c.view = image.U32(c.update + 9);
    c.transform = image.U32(c.update + 18);
    const std::optional<std::uint32_t> transformCopy = CopyOf(image, c.update, c.transform);
    const std::optional<std::uint32_t> viewCopy = CopyOf(image, c.update, c.view);
    if (!transformCopy || !viewCopy) throw std::runtime_error("CCamera's update (" + Hex(c.update) + ") does not copy its transform and view matrix");
    c.transformCopy = *transformCopy;
    c.viewCopy = *viewCopy;
    // The flag the update tests before it calls the projection's rebuild.
    const std::optional<std::uint32_t> rebuild = cameraunlock::memory::pe::Find(image, c.update, kUpdateReach, Pattern("80 7B ?? 00 74 ?? 8B CB E8"));
    // The update loads far, near, aspect and FOV from the camera as the
    // arguments of its own projection: the fields the rebuild reads.
    const std::optional<std::uint32_t> fields = cameraunlock::memory::pe::Find(
        image, c.update, kUpdateReach, Pattern("D9 83 ?? ?? ?? ?? D9 5C 24 0C D9 83 ?? ?? ?? ?? D9 5C 24 08 D9 83 ?? ?? ?? ?? D9 5C 24 04 D8 8B"));
    if (!rebuild || !fields) throw std::runtime_error("CCamera's update (" + Hex(c.update) + ") does not read its projection's fields the expected way");
    c.rebuild = Disp8(image, *rebuild + 2);
    c.nearPlane = image.U32(*fields + 12);
    c.aspect = image.U32(*fields + 22);
    c.fov = image.U32(*fields + 32);
    return c;
}

// The start of the function holding `at`: the nearest `push ebp; mov ebp,
// esp` before it that follows int3 padding or a return.
std::optional<std::uint32_t> FunctionOf(const Image& image, std::uint32_t at) {
    for (std::uint32_t back = 0; back < 0x400 && at - back > image.Text().rva; ++back) {
        const std::uint32_t s = at - back;
        const std::uint8_t* p = image.At(s);
        if (p[0] == 0x55 && p[1] == 0x8B && p[2] == 0xEC && (p[-1] == 0xCC || p[-1] == 0xC3 || (p[-3] == 0xC2 && p[-1] == 0x00))) return s;
    }
    return std::nullopt;
}

Manager FindManager(const Image& image, const Rtti& rtti) {
    const std::uint32_t vtable = static_cast<std::uint32_t>(image.PointerOf(rtti.VtableAt(kManager, 0)));
    const std::uint8_t* v = reinterpret_cast<const std::uint8_t*>(&vtable);
    char text[48];
    // mov dword [esi], vtable: the constructor (and only it) with the object in esi.
    std::snprintf(text, sizeof text, "C7 06 %02X %02X %02X %02X", v[0], v[1], v[2], v[3]);
    const cameraunlock::memory::pe::Section& t = image.Text();
    std::optional<Manager> found;
    for (const std::uint32_t store : cameraunlock::memory::pe::FindAll(image, t.rva, t.size, Pattern(text))) {
        const std::optional<std::uint32_t> ctor = FunctionOf(image, store);
        if (!ctor) continue;
        // The constructor stores the address of the camera embedded in the
        // manager as its main camera, until the game sets another.
        const std::optional<std::uint32_t> lea = cameraunlock::memory::pe::Find(image, *ctor, store - *ctor, Pattern("8D 5E"));
        if (!lea) continue;
        const std::optional<std::uint32_t> keep = cameraunlock::memory::pe::Find(image, store, 0x80, Pattern("89 5E"));
        if (!keep) continue;
        // The global the constructor's result is stored in.
        for (std::uint32_t at = t.rva; at + 5 <= t.rva + t.size; ++at) {
            if (*image.At(at) != 0xE8 || Rel32(image, at + 1) != *ctor) continue;
            const std::optional<std::uint32_t> save = cameraunlock::memory::pe::Find(image, at + 5, 16, Pattern("85 C0 A3"));
            if (!save) continue;
            const std::optional<std::uint32_t> instance = image.RvaOf(image.U32(*save + 3));
            if (!instance || !image.Data().Contains(*instance, 4)) continue;
            if (found && found->instance != *instance) throw std::runtime_error("the camera manager is kept in two globals");
            found = Manager{*instance, Disp8(image, *keep + 2)};
        }
    }
    if (!found) throw std::runtime_error("the global the camera manager is kept in was not found");
    return *found;
}

// The function whose first slot store, `mov dword [esi], vtable`, is in
// .text: the class's constructor, for a class only it builds.
std::uint32_t ConstructorOf(const Image& image, const Rtti& rtti, const char* name) {
    const std::uint32_t vtable = static_cast<std::uint32_t>(image.PointerOf(rtti.VtableAt(name, 0)));
    const std::uint8_t* v = reinterpret_cast<const std::uint8_t*>(&vtable);
    char text[48];
    std::snprintf(text, sizeof text, "C7 06 %02X %02X %02X %02X", v[0], v[1], v[2], v[3]);
    const cameraunlock::memory::pe::Section& t = image.Text();
    const std::vector<std::uint32_t> stores = cameraunlock::memory::pe::FindAll(image, t.rva, t.size, Pattern(text));
    if (stores.size() != 1) throw std::runtime_error(std::string(name) + "'s vtable is stored in " + std::to_string(stores.size()) + " places, not one");
    return stores.front();
}

Player FindPlayer(const Image& image, const Rtti& rtti) {
    // CMatrixProxy_Player's constructor reads the player from a global plus
    // an offset, then calls the avatar's character getter on a field of it.
    // The getter only returns the address of its character field.
    const std::uint32_t store = ConstructorOf(image, rtti, ".?AVCMatrixProxy_Player@@");
    const std::optional<std::uint32_t> load = cameraunlock::memory::pe::Find(image, store, 0x40, Pattern("8B 3D ?? ?? ?? ?? 81 C7"));
    if (!load) throw std::runtime_error("CMatrixProxy_Player's constructor does not read the player from a global");
    const std::optional<std::uint32_t> globals = image.RvaOf(image.U32(*load + 2));
    if (!globals || !image.Data().Contains(*globals, 4)) throw std::runtime_error("the player's global is not in .data");
    const std::optional<std::uint32_t> avatar = cameraunlock::memory::pe::Find(image, *load, 0x60, Pattern("8B 3F 8D 4F ?? E8"));
    if (!avatar) throw std::runtime_error("CMatrixProxy_Player's constructor does not ask the player's avatar for its character");
    const std::uint32_t getter = Rel32(image, *avatar + 6);
    if (!Pattern("8D 41 ?? C3").At(image.At(getter))) throw std::runtime_error("the avatar's character getter (" + Hex(getter) + ") is not a field");
    return {*globals, image.U32(*load + 8), Disp8(image, *avatar + 4), Disp8(image, getter + 2)};
}

Head FindHead(const Image& image, const Rtti& rtti) {
    // CMatrixProxy_PlayerHead's matrix: push out; push bone; mov ecx, ebx
    // (the character); call the bone's world matrix.
    // The bone matrix function takes the bone and the matrix out as its
    // arguments, and the first field it reads is the character's skeleton.
    const Pattern ask("50 6A ?? 8B CB E8");
    const Pattern boneStart("55 8B EC 83 EC 40 8B 45 08 56 8B 75 0C 57 8B F9 8B 8F");
    const auto asks = [&](std::uint32_t fn) {
        const std::optional<std::uint32_t> call = cameraunlock::memory::pe::Find(image, fn, 0x100, ask);
        if (!call) return false;
        const std::uint32_t target = Rel32(image, *call + 6);
        return image.Text().Contains(target, 18) && boneStart.At(image.At(target));
    };
    const std::uint32_t vtable = rtti.VtableAt(".?AVCMatrixProxy_PlayerHead@@", 0);
    const unsigned index = SlotWhere(image, rtti, vtable, "CMatrixProxy_PlayerHead's matrix, which asks the character for a bone,", asks);
    const std::uint32_t call = *cameraunlock::memory::pe::Find(image, cameraunlock::memory::pe::Through(image, *rtti.Slot(vtable, index)), 0x100, ask);
    const std::uint32_t boneWorld = Rel32(image, call + 6);
    return {boneWorld, Disp8(image, call + 2), image.U32(boneWorld + 18)};
}

}  // namespace

// The cast takes the hit it was handed, its fifth argument, into edi. On a
// miss it stores a constant 1.0 as the fraction and a zero x there; on a hit it
// copies the body, then the normal's three floats and the fraction out of its
// own result through the x87 stack. The fraction's offset is read off the
// miss; the normal's off the copy, when the copy moves three floats in a row
// and agrees with the miss, else the normal is left out.
void ReadHit(const Image& image, Ray& r) {
    const auto takesHit = [](const hde32s& hs) {
        return hs.opcode == 0x8B && hs.modrm_mod == 1 && hs.modrm_reg == 7 && hs.modrm_rm == 3 && hs.disp.disp8 == 0x14;
    };
    if (!FirstInsn(image, r.cast, 0x300, takesHit))
        throw std::runtime_error("the ray cast (" + Hex(r.cast) + ") does not take its hit from its fifth argument");
    const std::optional<std::uint32_t> miss = cameraunlock::memory::pe::Find(image, r.cast, 0x300, Pattern("F3 0F 10 05 ?? ?? ?? ?? 0F 57 C9 89 07 F3 0F 11 47 ?? F3 0F 11 4F"));
    float one = 0;
    if (miss) {
        const std::optional<std::uint32_t> constant = image.RvaOf(image.U32(*miss + 4));
        if (constant && image.Rdata().Contains(*constant, 4)) std::memcpy(&one, image.At(*constant), 4);
    }
    if (!miss || one != 1.0f) throw std::runtime_error("the ray cast (" + Hex(r.cast) + ") does not write a fraction of 1 on a miss");
    r.fraction = static_cast<std::uint8_t>(Disp8(image, *miss + 17));
    const std::uint32_t missNormal = Disp8(image, *miss + 22);
    if (r.fraction + 4u > kHitRoom)
        throw std::runtime_error("the ray cast writes a hit's fraction past the " + std::to_string(kHitRoom) + " bytes the backend gives it");
    const std::vector<std::uint32_t> copies =
        cameraunlock::memory::pe::FindAll(image, r.cast, 0x300, Pattern("89 07 D9 46 ?? B0 01 D9 5F ?? D9 46 ?? D9 5F ?? D9 46 ?? D9 5F ?? D9 46 ?? D9 5F"));
    if (copies.size() != 1) {
        r.normalWhy = "the ray cast (" + Hex(r.cast) + ") copies a hit's normal and fraction out " + std::to_string(copies.size()) + " times, not once";
        return;
    }
    const std::uint32_t copy = copies[0];
    const std::uint32_t normal = Disp8(image, copy + 9), from = Disp8(image, copy + 4);
    if (Disp8(image, copy + 12) != from + 4 || Disp8(image, copy + 18) != from + 8 || Disp8(image, copy + 15) != normal + 4 ||
        Disp8(image, copy + 21) != normal + 8) {
        r.normalWhy = "the ray cast's copy at " + Hex(copy) + " does not copy three floats of a normal in a row";
        return;
    }
    if (Disp8(image, copy + 27) != r.fraction || normal != missNormal) {
        r.normalWhy = "the ray cast's copy at " + Hex(copy) + " puts the normal or the fraction elsewhere than its miss does";
        return;
    }
    if (normal + 12 > kHitRoom || (normal < r.fraction + 4u && r.fraction < normal + 12)) {
        r.normalWhy = "the ray cast writes a hit's normal past the backend's room or over its fraction";
        return;
    }
    r.normal = static_cast<std::uint8_t>(normal);
}

namespace {

Ray FindRay(const Image& image, const Rtti& rtti) {
    Ray r;
    // The game's camera collision builds an array of its filters with the
    // vector constructor iterator, which is handed the constructor, the count,
    // the element size and the array on the stack.
    const std::uint32_t vtable = static_cast<std::uint32_t>(image.PointerOf(rtti.VtableAt(".?AVCCCameraCollisionRaycastFilter@@", 0)));
    const std::uint8_t* v = reinterpret_cast<const std::uint8_t*>(&vtable);
    char text[64];
    // The constructor that takes nothing passes three zeros to its base
    // before it stores the vtable.
    std::snprintf(text, sizeof text, "C7 06 %02X %02X %02X %02X", v[0], v[1], v[2], v[3]);
    const cameraunlock::memory::pe::Section& t = image.Text();
    for (const std::uint32_t store : cameraunlock::memory::pe::FindAll(image, t.rva, t.size, Pattern(text))) {
        const std::optional<std::uint32_t> start = cameraunlock::memory::pe::Find(image, store - 0x30, 0x30, Pattern("56 57 33 FF 57 57 57 8B F1 E8"));
        if (!start) continue;
        if (r.filter) throw std::runtime_error("CCCameraCollisionRaycastFilter has two constructors that take nothing");
        r.filter = *start;
    }
    if (!r.filter) throw std::runtime_error("CCCameraCollisionRaycastFilter's constructor was not found");
    const std::uint32_t ctor = static_cast<std::uint32_t>(image.PointerOf(r.filter));
    const std::uint8_t* c = reinterpret_cast<const std::uint8_t*>(&ctor);
    std::snprintf(text, sizeof text, "68 %02X %02X %02X %02X 6A ?? 68", c[0], c[1], c[2], c[3]);
    const std::vector<std::uint32_t> arrays = cameraunlock::memory::pe::FindAll(image, t.rva, t.size, Pattern(text));
    if (arrays.empty()) throw std::runtime_error("nothing builds CCCameraCollisionRaycastFilters, so their size is not known");
    r.filterSize = image.U32(arrays.front() + 8);
    // The ray cast is called on a global physics system soon after it is
    // loaded. The cast aligns its stack, takes its filter as its fifth
    // argument and pops eight. The one the most such calls go to.
    const Pattern prologue("53 8B DC 83 EC 08 83 E4 F0 83 C4 04 55 8B 6B 04 89 6C 24 04 8B EC");
    const auto isCast = [&](std::uint32_t target) {
        return t.Contains(target, 0x300) && prologue.At(image.At(target)) && cameraunlock::memory::pe::Find(image, target, 0x80, Pattern("8B 4B 18")) &&
               cameraunlock::memory::pe::Find(image, target, 0x300, Pattern("C2 20 00"));
    };
    std::map<std::pair<std::uint32_t, std::uint32_t>, int> seen;
    for (const std::uint32_t at : cameraunlock::memory::pe::FindAll(image, t.rva, t.size, Pattern("8B 0D ?? ?? ?? ??"))) {
        std::uint32_t target = 0;
        for (std::uint32_t call = at + 6; call < at + 0x20 && !target; ++call)
            if (image.At(call)[0] == 0xE8 && isCast(Rel32(image, call + 1))) target = Rel32(image, call + 1);
        if (!target) continue;
        const std::optional<std::uint32_t> system = image.RvaOf(image.U32(at + 2));
        if (system && image.Data().Contains(*system, 4)) ++seen[{*system, target}];
    }
    int best = 0, ties = 0;
    for (const auto& [key, count] : seen) {
        if (count < best) continue;
        ties = count == best ? ties + 1 : 1;
        best = count;
        r.system = key.first;
        r.cast = key.second;
    }
    if (ties > 1) throw std::runtime_error("two ray casts are called as often as each other");
    if (best < 5) throw std::runtime_error("the physics system's ray cast was not found");
    ReadHit(image, r);
    return r;
}

// The start of the function holding `at`: just past the int3 padding before it.
std::uint32_t AfterPadding(const Image& image, std::uint32_t at) {
    std::uint32_t s = at;
    while (s > image.Text().rva && *image.At(s - 1) != 0xCC) {
        if (at - s > 0x200) throw std::runtime_error("no padding within 0x200 bytes before " + Hex(at));
        --s;
    }
    return s;
}

// The .data global a singleton's maker stores the constructor's result in.
std::uint32_t GlobalMadeBy(const Image& image, std::uint32_t ctor, const char* name) {
    const cameraunlock::memory::pe::Section& t = image.Text();
    std::optional<std::uint32_t> found;
    for (std::uint32_t at = t.rva; at + 5 <= t.rva + t.size; ++at) {
        if (*image.At(at) != 0xE8 || Rel32(image, at + 1) != ctor) continue;
        const std::optional<std::uint32_t> save = cameraunlock::memory::pe::Find(image, at + 5, 16, Pattern("85 C0 A3"));
        if (!save) continue;
        const std::optional<std::uint32_t> global = image.RvaOf(image.U32(*save + 3));
        if (!global || !image.Data().Contains(*global, 4)) continue;
        if (found && *found != *global) throw std::runtime_error(std::string(name) + " is kept in two globals");
        found = *global;
    }
    if (!found) throw std::runtime_error("the global " + std::string(name) + " is kept in was not found");
    return *found;
}

Gates FindGates(const Image& image, const Rtti& rtti) {
    Gates g;
    const std::uint32_t ctor = AfterPadding(image, ConstructorOf(image, rtti, ".?AVCCutsceneManager@NCutscene@@"));
    g.cutscenes = GlobalMadeBy(image, ctor, "the cutscene manager");
    // The one function that returns whether a field of the cutscene manager
    // is above zero: the test for a cutscene playing.
    const std::uint32_t global = static_cast<std::uint32_t>(image.PointerOf(g.cutscenes));
    const std::uint8_t* b = reinterpret_cast<const std::uint8_t*>(&global);
    char text[80];
    std::snprintf(text, sizeof text, "8B 15 %02X %02X %02X %02X 33 C0 39 42 ?? 0F 9F C0 C3", b[0], b[1], b[2], b[3]);
    const cameraunlock::memory::pe::Section& t = image.Text();
    const std::vector<std::uint32_t> tests = cameraunlock::memory::pe::FindAll(image, t.rva, t.size, Pattern(text));
    if (tests.size() != 1) throw std::runtime_error(std::to_string(tests.size()) + " tests of the cutscenes playing were found, not one");
    g.playing = Disp8(image, tests.front() + 10);
    // The player's health: the health bar's read takes the character from
    // the player, divides its health by the player's maximum and compares the
    // result with zero. The health field is read off that division. Another
    // read of the same shape divides a different field and multiplies the
    // result straight away, so the comparison tells the two apart.
    const Pattern read(
        "8B B0 ?? ?? ?? ?? 85 F6 ?? ?? 8D 4E ?? E8 ?? ?? ?? ?? 8B 00 ?? ?? ?? ?? F3 0F 10 80 ?? ?? ?? ?? F3 0F 5E 86 ?? ?? ?? ?? 0F 2F 05");
    std::optional<std::uint32_t> health;
    for (const std::uint32_t at : cameraunlock::memory::pe::FindAll(image, t.rva, t.size, read)) {
        const std::uint32_t h = image.U32(at + 28);
        if (health && *health != h) throw std::runtime_error("the player's health is read from two fields");
        health = h;
    }
    if (!health) throw std::runtime_error("the player's health bar's read was not found");
    g.health = *health;
    return g;
}

LookAt FindLookAt(const Image& image, const Rtti& rtti) {
    LookAt l;
    // The game's look-at driver copies the object's transform, inverts it,
    // turns a world point into the object's space with it, checks that its
    // look-at pointer is set and hands the point to the look-at's SetTarget.
    // The transform and look-at fields and SetTarget are read off it.
    const Pattern driver(
        "8D B3 ?? ?? ?? ?? B9 10 00 00 00 ?? ?? ?? ?? ?? ?? F3 A5 ?? ?? ?? ?? ?? ?? E8 ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? "
        "?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? 83 BB ?? ?? ?? ?? 00 ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? "
        "?? ?? ?? ?? ?? ?? ?? ?? ?? ?? 8B 8B ?? ?? ?? ?? 8D 55 F0 52 E8");
    const cameraunlock::memory::pe::Section& t = image.Text();
    std::optional<std::uint32_t> setTarget;
    for (const std::uint32_t at : cameraunlock::memory::pe::FindAll(image, t.rva, t.size, driver)) {
        const std::uint32_t transform = image.U32(at + 2), lookAt = image.U32(at + 0x3F);
        if (image.U32(at + 0x64) != lookAt) throw std::runtime_error("the look-at driver tests one field and calls through another");
        const std::uint32_t fn = Rel32(image, at + 0x6D);
        if (setTarget && (l.transform != transform || l.lookAt != lookAt || *setTarget != fn))
            throw std::runtime_error("two look-at drivers read different fields");
        l.transform = transform;
        l.lookAt = lookAt;
        setTarget = fn;
    }
    if (!setTarget) throw std::runtime_error("the game's look-at driver was not found");
    // SetTarget stores the point into a field of the look-at's implementation.
    const std::optional<std::uint32_t> store =
        cameraunlock::memory::pe::Find(image, *setTarget, 0x60, Pattern("8B 41 ?? F3 0F 11 45 F8 0F 57 C0 F3 0F 11 45 FC 0F 28 45 F0 0F 29 80"));
    if (!store) throw std::runtime_error("the look-at's SetTarget (" + Hex(*setTarget) + ") does not store a target");
    l.impl = Disp8(image, *store + 2);
    l.target = image.U32(*store + 23);
    l.vtable = rtti.VtableAt(".?AVIIKLookAt@NAnimationSystem@@", 0);
    // SetWeight, the vtable slot the driver calls with the blended weight,
    // stores its argument into a field of the same implementation.
    const Pattern setWeight("55 8B EC 8B 41 ?? F3 0F 10 45 08 F3 0F 11 80 ?? ?? ?? ?? 5D C2 04 00");
    for (unsigned slot = 0;; ++slot) {
        const std::optional<std::uint32_t> fn = rtti.Slot(l.vtable, slot);
        if (!fn) throw std::runtime_error("IIKLookAt's vtable has no SetWeight");
        if (!setWeight.At(image.At(cameraunlock::memory::pe::Through(image, *fn)))) continue;
        const std::uint32_t body = cameraunlock::memory::pe::Through(image, *fn);
        if (Disp8(image, body + 5) != l.impl) throw std::runtime_error("IIKLookAt's SetWeight reaches another implementation field");
        l.weight = image.U32(body + 15);
        break;
    }
    // The solve tests the weight against zero early on.
    const std::uint32_t implVtable = rtti.VtableAt(".?AVCIKLookAtImpl@NAnimationSystem@@", 0);
    const Pattern weightTest("F3 0F 10 86 ?? ?? ?? ?? 0F 2E 05");
    const auto testsWeight = [&](std::uint32_t fn) {
        const std::optional<std::uint32_t> test = cameraunlock::memory::pe::Find(image, fn, 0x40, weightTest);
        return test && image.U32(*test + 4) == l.weight;
    };
    l.solveSlot = implVtable + 4 * SlotWhere(image, rtti, implVtable, "CIKLookAtImpl's solve, which tests the weight first,", testsWeight);
    return l;
}

// The narrow string `text` once in .rdata, NUL before and after.
std::uint32_t UniqueString(const Image& image, const char* text) {
    const cameraunlock::memory::pe::Section& r = image.Rdata();
    const std::size_t n = std::strlen(text) + 1;
    std::optional<std::uint32_t> found;
    for (std::uint32_t at = r.rva + 1; at + n <= r.rva + r.size; ++at) {
        if (image.At(at)[-1] != 0 || std::memcmp(image.At(at), text, n) != 0) continue;
        if (found) throw std::runtime_error(std::string("the string ") + text + " is in .rdata twice");
        found = at;
    }
    if (!found) throw std::runtime_error(std::string("the string ") + text + " is not in .rdata");
    return *found;
}

// The bytes of the absolute address of `rva`, as a pattern.
std::string AddressOf(const Image& image, std::uint32_t rva) {
    const std::uint32_t pointer = static_cast<std::uint32_t>(image.PointerOf(rva));
    const auto* b = reinterpret_cast<const std::uint8_t*>(&pointer);
    char text[16];
    std::snprintf(text, sizeof text, "%02X %02X %02X %02X", b[0], b[1], b[2], b[3]);
    return text;
}

// The function the game's Lua registers under `name`: the one
// `push function; push name` naming it.
std::uint32_t LuaFunction(const Image& image, const char* name) {
    const cameraunlock::memory::pe::Section& t = image.Text();
    const std::vector<std::uint32_t> at =
        cameraunlock::memory::pe::FindAll(image, t.rva, t.size, Pattern(("68 ?? ?? ?? ?? 68 " + AddressOf(image, UniqueString(image, name))).c_str()));
    if (at.size() != 1) throw std::runtime_error(std::to_string(at.size()) + " registrations of the Lua function " + name + " were found, not one");
    const std::optional<std::uint32_t> function = image.RvaOf(image.U32(at.front() + 1));
    if (!function || !t.Contains(*function)) throw std::runtime_error(std::string("the Lua function ") + name + " is not code");
    return *function;
}

// The function a Lua function calls with `mov ecx, edi; call`, the player
// it was handed in edi, when it starts with `start`; nothing when none does.
std::optional<std::uint32_t> PlayerCall(const Image& image, std::uint32_t lua, const Pattern& start) {
    for (const std::uint32_t call : cameraunlock::memory::pe::FindAll(image, lua, 0x100, Pattern("8B CF E8"))) {
        const std::uint32_t to = Rel32(image, call + 3);
        if (image.Text().Contains(to, 0x20) && start.At(image.At(to))) return to;
    }
    return std::nullopt;
}

// That the function at `at` opens by reading the player through the same
// global and offset discovery found.
void ReadsThePlayer(const Image& image, std::uint32_t at, const Player& player, const char* what) {
    if (image.RvaOf(image.U32(at + 4)) != player.globals || image.U32(at + 10) != player.player)
        throw std::runtime_error(std::string(what) + " (" + Hex(at) + ") reads another player than CMatrixProxy_Player's");
}

Crosshair FindCrosshair(const Image& image, const Rtti& rtti, const Player& player, const Manager& manager) {
    Crosshair c;
    // The Lua function passes a local to the depth getter and loads it back.
    const std::uint32_t depthLua = LuaFunction(image, "GetCrosshairDepth");
    const std::optional<std::uint32_t> depthCall = cameraunlock::memory::pe::Find(image, depthLua, 0x100, Pattern("8D 45 FC 50 8B CF E8 ?? ?? ?? ?? D9 45 FC"));
    if (!depthCall) throw std::runtime_error("GetCrosshairDepth (" + Hex(depthLua) + ") does not ask for the depth and read it back");
    c.depthRead = *depthCall + 11;
    // The aim point's getter reads the player's aim control, tests a flag on
    // it and then reads the point; the three fields are read off it.
    const std::optional<std::uint32_t> aim = PlayerCall(
        image, LuaFunction(image, "GetAimCrossPos"), Pattern("55 8B EC A1 ?? ?? ?? ?? 8B 80 ?? ?? ?? ?? 8B 80 ?? ?? ?? ?? ?? ?? ?? 83 78 ?? 00 ?? ?? F3 0F 7E 40"));
    if (!aim) throw std::runtime_error("GetAimCrossPos does not read the aim point the expected way");
    ReadsThePlayer(image, *aim, player, "GetAimCrossPos");
    c.aimControl = image.U32(*aim + 16);
    c.aimFlag = Disp8(image, *aim + 25);
    c.aimPoint = Disp8(image, *aim + 33);
    // The Lua function passes two locals to the target's place getter.
    const std::uint32_t targetLua = LuaFunction(image, "GetTargetHealthbarPosition");
    const std::optional<std::uint32_t> targetCall = cameraunlock::memory::pe::Find(image, targetLua, 0x100, Pattern("8D 4D F8 51 8D 55 FC 52 8B CF E8"));
    if (!targetCall) throw std::runtime_error("GetTargetHealthbarPosition (" + Hex(targetLua) + ") does not ask for the place");
    c.target = Rel32(image, *targetCall + 11);
    // The place getter loads a global and calls the HUD's projection, which
    // reads the camera manager's main camera near its start and sets ecx
    // before it reads it.
    const std::optional<std::uint32_t> load = cameraunlock::memory::pe::Find(image, c.target, 0x80, Pattern("8B 0D"));
    if (!load) throw std::runtime_error("the target's place (" + Hex(c.target) + ") loads nothing for its projection");
    const Pattern prologue("55 8B EC 83 EC 3C 80 7D 10 00 A1 ?? ?? ?? ?? 56 8B 70 ??");
    for (const std::uint32_t call : cameraunlock::memory::pe::FindAll(image, *load, 0x40, Pattern("E8"))) {
        const std::uint32_t to = Rel32(image, call + 1);
        if (image.Text().Contains(to, 0x20) && prologue.At(image.At(to))) {
            c.project = to;
            break;
        }
    }
    if (!c.project) throw std::runtime_error("the target's place (" + Hex(c.target) + ") calls no projection");
    if (image.RvaOf(image.U32(c.project + 11)) != manager.instance || Disp8(image, c.project + 18) != manager.main)
        throw std::runtime_error("the HUD's projection (" + Hex(c.project) + ") reads another camera than the camera manager's main one");
    // The position getter names itself for its allocation, then makes the
    // CVector3 from an attribute id and the node's CVector3::INotify, which
    // sits where CLuaObjectNode's RTTI places that base.
    const char* node = ".?AVCLuaObjectNode@Anark@@";
    const std::uint32_t notifyBase = rtti.BaseAt(node, ".?AVINotify@CVector3@Anark@@");
    const cameraunlock::memory::pe::Section& t = image.Text();
    std::optional<std::uint32_t> attribute;
    const std::string name = "68 " + AddressOf(image, UniqueString(image, "Anark::CLuaObjectNode::Position"));
    for (const std::uint32_t push : cameraunlock::memory::pe::FindAll(image, t.rva, t.size, Pattern(name.c_str()))) {
        const std::optional<std::uint32_t> make = cameraunlock::memory::pe::Find(image, push, 0x40, Pattern("6A ?? 8D 4E ?? 51 8B C8 E8"));
        if (!make) continue;
        if (attribute) throw std::runtime_error("two of CLuaObjectNode's position getters make a CVector3");
        if (Disp8(image, *make + 4) != notifyBase)
            throw std::runtime_error("CLuaObjectNode's position getter (" + Hex(*make) + ") hands its CVector3 another notify than its INotify base");
        attribute = Disp8(image, *make + 1);
    }
    if (!attribute) throw std::runtime_error("CLuaObjectNode's position getter makes no CVector3");
    c.position = *attribute;
    // The notify in the base's vtable steps back from the base to the node
    // (add ecx, -base), asks it for the notified object and passes the call on.
    const std::uint32_t notifyVtable = rtti.VtableAt(node, notifyBase);
    const Pattern passOn("83 C1 ?? E8 ?? ?? ?? ?? 8B C8 E9");
    const auto passesOn = [&](std::uint32_t fn) {
        return passOn.At(image.At(fn)) && static_cast<std::int8_t>(*image.At(fn + 2)) == -static_cast<std::int64_t>(notifyBase);
    };
    const unsigned index = SlotWhere(image, rtti, notifyVtable, "CLuaObjectNode's CVector3::INotify notify", passesOn);
    c.notify = *rtti.Slot(notifyVtable, index);
    const cameraunlock::memory::pe::Section& r = image.Rdata();
    for (const std::uint32_t slot : cameraunlock::memory::pe::FindAll(image, r.rva, r.size, Pattern(AddressOf(image, c.notify).c_str())))
        if (slot % 4 == 0 && rtti.IsVtable(slot - 4 * index)) c.notifySlots.push_back(slot);
    if (c.notifySlots.empty()) throw std::runtime_error("no vtable holds CLuaObjectNode's INotify notify in its slot " + std::to_string(index));
    return c;
}

Sights FindSights(const Image& image, const Player& player) {
    // The sniper zoom's getter reads the player's aim state and tests it for
    // 2 and 3; the state field is read off it.
    const std::optional<std::uint32_t> zoom = PlayerCall(
        image, LuaFunction(image, "GetSniperZoom"), Pattern("55 8B EC A1 ?? ?? ?? ?? 8B 80 ?? ?? ?? ?? 8B 88 ?? ?? ?? ?? 83 EC 0C 83 F9 02 74 ?? 83 F9 03 74"));
    if (!zoom) throw std::runtime_error("GetSniperZoom does not test the player's aim state the expected way");
    ReadsThePlayer(image, *zoom, player, "GetSniperZoom");
    return {image.U32(*zoom + 16)};
}

Body FindBody(const Image& image, const Rtti& rtti) {
    Body b;
    const std::uint32_t onFoot = rtti.VtableAt(".?AVCOnFootController@@", 0);
    // The update takes the character holder from its first argument and hands
    // it and the input to the movement, ret 8.
    const Pattern updateStart("55 8B EC 8B 45 08 53 56 8B 30 85 F6 8B D9 74 ?? 81 C6");
    const unsigned update = SlotWhere(image, rtti, onFoot, "COnFootController's update", [&](std::uint32_t fn) { return updateStart.At(image.At(fn)); });
    b.onFootSlot = onFoot + 4 * update;
    b.onFootUpdate = cameraunlock::memory::pe::Through(image, *rtti.Slot(onFoot, update));
    b.characterBase = rtti.BaseAt(".?AVCCharacter@@", ".?AVCCharacterBase@NCharacterSystem@@");
    // The look-at's solve reads the model-space entry of its bone, calling the
    // compute first when the bone's flag has the stale bit set. The flags and
    // entries offsets, the stale bit, the shift that scales the index (an entry
    // is 3 << n bytes) and the compute are read off that read.
    const Pattern entryRead("8B 4F ?? F6 04 81 ?? 75 ?? 8D 04 40 C1 E0 ?? 03 47 ?? EB ?? 50 8B CF E8");
    const std::uint32_t implVtable = rtti.VtableAt(".?AVCIKLookAtImpl@NAnimationSystem@@", 0);
    const unsigned solveIndex = SlotWhere(image, rtti, implVtable, "CIKLookAtImpl's solve, which reads a bone's model-space entry,",
                                          [&](std::uint32_t fn) { return cameraunlock::memory::pe::Find(image, fn, 0x80, entryRead).has_value(); });
    const std::uint32_t solveBody = cameraunlock::memory::pe::Through(image, *rtti.Slot(implVtable, solveIndex));
    const std::optional<std::uint32_t> read = cameraunlock::memory::pe::Find(image, solveBody, 0x80, entryRead);
    b.flags = static_cast<std::uint8_t>(Disp8(image, *read + 2));
    b.stale = static_cast<std::uint8_t>(Disp8(image, *read + 6));
    const std::uint32_t shift = Disp8(image, *read + 14);
    if (b.stale == 0 || shift > 8) throw std::runtime_error("CIKLookAtImpl's solve (" + Hex(solveBody) + ") reads a bone's entry with no stale bit or a stride past 3 << 8");
    b.stride = 3u << shift;
    // Just before, the bone's index is loaded from the impl and tested for
    // being negative; the load gives its offset.
    if (!Pattern("8B 46 ?? 85 C0 0F 8C").At(image.At(*read - 11)))
        throw std::runtime_error("CIKLookAtImpl's solve (" + Hex(solveBody) + ") does not take its bone from the impl the expected way");
    b.lookBone = static_cast<std::uint8_t>(Disp8(image, *read - 9));
    b.models = static_cast<std::uint8_t>(Disp8(image, *read + 17));
    b.compute = Rel32(image, *read + 24);
    // With the entry in hand, the solve loads the entry's rotation first,
    // which gives the quaternion's offset.
    if (!Pattern("0F 28 48").At(image.At(*read + 28)))
        throw std::runtime_error("CIKLookAtImpl's solve (" + Hex(solveBody) + ") does not read the bone's rotation after its entry");
    b.quaternion = static_cast<std::uint8_t>(Disp8(image, *read + 31));
    // The compute tests its bone's stale bit, then walks up the parents while
    // they are stale; the walk's load of a u16 parent and its compare give the
    // parents' offset in the definition and the root's parent value.
    const std::optional<std::uint32_t> walk = cameraunlock::memory::pe::Find(image, b.compute, 0x40, Pattern("8B 37 8B 76 ?? 0F B7 34 56 66 83 FE ??"));
    if (!Pattern("55 8B EC 83 E4 F0 83 EC ?? 53 8B 5D 08 56 57 8B F9 8B 4F ?? 8D 04 9D 00 00 00 00 F6 04 08").At(image.At(b.compute)) || !walk ||
        Disp8(image, b.compute + 19) != b.flags || *image.At(b.compute + 30) != b.stale)
        throw std::runtime_error("the skeleton's bone compute (" + Hex(b.compute) + ") does not start the expected way");
    b.parents = static_cast<std::uint8_t>(Disp8(image, *walk + 4));
    b.root = static_cast<std::uint16_t>(static_cast<std::int16_t>(static_cast<std::int8_t>(*image.At(*walk + 12))));
    // It steps through the entries a stride at a time.
    const std::optional<std::uint32_t> step = cameraunlock::memory::pe::Find(image, b.compute, 0x200, Pattern("83 C1 ?? 3B D3"));
    if (!step || Disp8(image, *step + 2) != b.stride)
        throw std::runtime_error("the skeleton's bone compute (" + Hex(b.compute) + ") does not step through the entries " + Hex(b.stride) + " bytes at a time");
    // The compute works a child's model-space rotation out into its entry
    // through a call handed the entry's quaternion, and then its scale, the
    // local scale times the parent's, stored at one offset in each entry.
    const std::optional<std::uint32_t> rotation = cameraunlock::memory::pe::Find(image, b.compute, 0x200, Pattern("8D 4C 01 ?? 89 44 24 ?? E8"));
    if (!rotation || Disp8(image, *rotation + 3) != b.quaternion)
        throw std::runtime_error("the skeleton's bone compute (" + Hex(b.compute) + ") does not work a bone's rotation out where the solve reads it");
    // Just before, it stores the translation it worked out, with or without a
    // displacement, which gives the translation's offset.
    if (Pattern("0F 29 04 01 52").At(image.At(*rotation - 5)))
        b.translation = 0;
    else if (Pattern("0F 29 44 01 ?? 52").At(image.At(*rotation - 6)))
        b.translation = static_cast<std::uint8_t>(Disp8(image, *rotation - 2));
    else
        throw std::runtime_error("the skeleton's bone compute (" + Hex(b.compute) + ") does not store a bone's translation before its rotation");
    const std::optional<std::uint32_t> scale =
        cameraunlock::memory::pe::Find(image, *rotation, 0x40, Pattern("0F 28 4B ?? 0F 28 46 ?? 8B 44 24 ?? 8B 4C 24 ?? 8B 5D 08 0F 59 C1 0F 29 44 08"));
    if (!scale) throw std::runtime_error("the skeleton's bone compute (" + Hex(b.compute) + ") does not multiply a bone's scale by its parent's");
    b.scale = static_cast<std::uint8_t>(Disp8(image, *scale + 3));
    if (Disp8(image, *scale + 7) != b.scale || Disp8(image, *scale + 26) != b.scale)
        throw std::runtime_error("the skeleton's bone compute (" + Hex(b.compute) + ") does not keep the scale at one place in a bone's entry");
    if (b.translation + 12u > b.quaternion || b.quaternion + 16u > b.scale || b.scale + 12u > b.stride)
        throw std::runtime_error("a bone's entry does not hold its translation, rotation and scale in turn inside its " + Hex(b.stride) + " bytes");
    // After the read, the solve calls a function that marks the bone's
    // children computed, looping up to the definition's bone count; the
    // loop's load of the count gives its offset.
    const std::optional<std::uint32_t> mark = cameraunlock::memory::pe::Find(image, *read, 0x100, Pattern("6A 01 52 8B CF E8"));
    if (!mark) throw std::runtime_error("CIKLookAtImpl's solve (" + Hex(solveBody) + ") does not mark the bone's children");
    const std::uint32_t marks = Rel32(image, *mark + 6);
    const std::optional<std::uint32_t> loop = cameraunlock::memory::pe::Find(image, marks, 0x30, Pattern("8B 06 8B 5D 08 8B 40 ?? 8D 7B 01 3B F8"));
    if (!loop) throw std::runtime_error("the skeleton's child marking (" + Hex(marks) + ") does not loop to the bone count");
    b.count = static_cast<std::uint8_t>(Disp8(image, *loop + 7));
    return b;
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
    f.camera = FindCamera(image, rtti);
    f.manager = FindManager(image, rtti);
    f.player = Try<Player>([&] { return FindPlayer(image, rtti); });
    f.head = Try<Head>([&] { return FindHead(image, rtti); });
    f.ray = Try<Ray>([&] { return FindRay(image, rtti); });
    f.gates = Try<Gates>([&] { return FindGates(image, rtti); });
    f.lookAt = Try<LookAt>([&] { return FindLookAt(image, rtti); });
    f.body = Try<Body>([&] { return FindBody(image, rtti); });
    if (f.player.value) {
        f.crosshair = Try<Crosshair>([&] { return FindCrosshair(image, rtti, *f.player.value, f.manager); });
        f.sights = Try<Sights>([&] { return FindSights(image, *f.player.value); });
    } else {
        f.crosshair.why = f.sights.why = "the player was not found: " + f.player.why;
    }
    return f;
}

}  // namespace uht::avalanche2::found
