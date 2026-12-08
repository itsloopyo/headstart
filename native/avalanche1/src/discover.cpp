// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "discover.h"

#include <cstdio>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace uht::avalanche1::found {
namespace {

using cameraunlock::memory::pe::Image;
using cameraunlock::memory::pe::Pattern;
using cameraunlock::memory::pe::Rel32;

// The game's one .text section holds its code and its data alike, so a
// pointer, a match and a search count only inside it.
std::optional<std::uint32_t> TextRvaOf(const Image& image, std::uint32_t pointer) {
    const std::optional<std::uint32_t> rva = image.RvaOf(pointer);
    if (!rva || !image.Text().Contains(*rva)) return std::nullopt;
    return rva;
}

bool Matches(const Image& image, std::uint32_t rva, const Pattern& pattern) {
    return image.Text().Contains(rva, pattern.Size()) && pattern.At(image.At(rva));
}

std::vector<std::uint32_t> FindAll(const Image& image, const Pattern& pattern) {
    return cameraunlock::memory::pe::FindAll(image, image.Text().rva, image.Text().size, pattern);
}

std::string Hex(std::uint32_t v) {
    char s[16];
    std::snprintf(s, sizeof s, "0x%X", v);
    return s;
}

std::uint32_t One(const Image& image, const char* pattern, const char* what) {
    const std::vector<std::uint32_t> at = FindAll(image, Pattern(pattern));
    if (at.size() != 1) throw std::runtime_error(std::string(what) + " was found " + std::to_string(at.size()) + " times, not once");
    return at[0];
}

// The camera's matrix update, from its middle to its end: view =
// inverse(transform), the projection rebuilt when the camera asks,
// view-projection = view x projection, then a call on the camera (the
// frustum's planes, read from the code) and a plain ret. The view's offset is
// read off the lea that addresses it, the rebuild flag off the byte tested
// before the projection call, and the view-projection off the lea pushed for
// the multiply.
constexpr const char* kUpdateBody =
    "8D AB ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? F3 A5 E8 ?? ?? ?? ?? 8A 43 ?? 84 C0 ?? ?? 8B CB E8 ?? ?? ?? ?? "
    "8D 83 ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? 5F 5E 5D 5B 83 C4 ?? C3";
// Its start: the stack frame, the camera kept in ebx, and the transform's
// position loaded from the camera and from the transform's own address.
constexpr const char* kUpdateStart = "83 EC ?? 53 8B D9 D9 43 ?? 8D 43 ?? D9 40 ??";
// The projection's start: the aspect from the width over the height (1 when
// the height is 0), times a scale, and a test of the orthographic flag. The
// height, width, flag and scale offsets are read off their loads.
constexpr const char* kProjectionStart =
    "83 EC 08 ?? 8B F1 8B 86 ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? 00 00 80 3F ?? ?? ?? ?? ?? ?? DB 86 ?? ?? ?? ?? DA 74 ?? ?? ?? ?? "
    "?? ?? ?? ?? ?? ?? 8A 46 ?? ?? ?? D8 8E ?? ?? ?? ??";
// D3DXMatrixPerspectiveFovRH's arguments, the near plane and the field of view
// loaded from the camera and stored to the stack before the call.
constexpr const char* kPerspective = "D9 86 ?? ?? ?? ?? D9 1C 24 D9 86 ?? ?? ?? ?? 51 51 D9 1C 24 52 E8";
// The manager's update: the camera asked for at +4 becomes the current one
// (its offset read off the store), +4 is cleared, and the camera's rebuild
// flag is set.
constexpr const char* kManagerUpdate = "83 EC 08 56 8B F1 8B 46 04 85 C0 57 74 ?? 89 46 ?? C7 46 04 00 00 00 00 C6 40 ?? 01";
// Startup giving the main camera, at an offset into the manager's global, a
// far plane of 30000.
constexpr const char* kMainCamera = "8B 35 ?? ?? ?? ?? 83 C6 ?? 68 00 60 EA 46";
// The game's test of whether a character is the player: the game object from
// its global, the player from the game object's getter, the character from
// the player's, compared with the character asked about (kept at [ebp-0x10]).
constexpr const char* kIsPlayer =
    "8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 89 45 FC 83 7D FC 00 74 ?? 8B 4D FC E8 ?? ?? ?? ?? 89 45 F8 8B 45 F8 8B 08 89 4D F4 8B 55 F4 3B 55 F0 75";
// The getters it calls: one returning a field's value, one a field's address.
constexpr const char* kFieldValue = "55 8B EC 51 89 4D FC 8B 45 FC 8B 40 ?? 8B E5 5D C3";
constexpr const char* kFieldAddress = "55 8B EC 51 89 4D FC 8B 45 FC 83 C0 ?? 8B E5 5D C3";
// The character's bone positions in the world: its model's pointer to one
// bone's matrix, and that matrix's position carried by the character's world
// matrix (the call after the pattern) into the vector the caller passed.
constexpr const char* kBonePosition =
    "55 8B EC 83 EC 08 89 4D F8 8B 4D F8 81 C1 ?? ?? ?? ?? E8 ?? ?? ?? ?? 89 45 FC 83 7D FC 00 74 ?? 8B 45 F8 05 ?? ?? ?? ?? 50 8B 4D FC 83 C1 30 51 "
    "8B 55 08 52 E8";
// A model's getter of one of its fields.
constexpr const char* kModelField = "55 8B EC 51 89 4D FC 8B 45 FC 8B 80 ?? ?? ?? ?? 8B E5 5D C3";
// The model's set up looking a bone up by name and keeping what the lookup
// gives in one of its fields: the name hashed, made a string, then the lookup
// called on the model and its result stored.
constexpr const char* kBoneLookup =
    "68 ?? ?? ?? ?? E8 ?? ?? ?? ?? 83 C4 04 50 68 ?? ?? ?? ?? 8D 8D ?? ?? ?? ?? E8 ?? ?? ?? ?? C6 45 FC ?? 8D ?? ?? ?? ?? ?? ?? 8B 8D ?? ?? ?? ?? E8 "
    "?? ?? ?? ?? 8B 8D ?? ?? ?? ?? 89 81";
// Inside the lookup that gives a bone's matrix: the model's matrices, and the
// bone's index times 64 added to them.
constexpr const char* kMatrixOfBone = "8B 82 ?? ?? ?? ?? 89 45 ?? 8B 4D ?? 89 4D ?? 8B 55 ?? C1 E2 06";
// The palette's build: the skeleton's definition, its bones' vector, and the
// count by the bone's size (the multiply by 0xD20D20D3 divides by 0x9C).
constexpr const char* kPaletteBuild = "83 EC 48 8B 41 ?? 8B 50 04 85 D2 56 89 4C 24 08 74 ?? 8B 70 08 2B F2 B8 D3 20 0D D2 F7 EE";
// Its loop stepping the bone (ebp) by its size and the palette (ebx) by a matrix.
constexpr const char* kPaletteStep = "81 C5 ?? ?? ?? ?? 83 C3 40 B9 10 00 00 00";
// The model's call of the build at the end of its update: the vector, the
// palette and the skeleton read off the model.
constexpr const char* kPaletteCall =
    "8B 95 ?? ?? ?? ?? 81 C2 ?? ?? ?? ?? 52 8B 85 ?? ?? ?? ?? 8B 88 ?? ?? ?? ?? 51 8B 95 ?? ?? ?? ?? 8B 8A ?? ?? ?? ?? E8";
// The skeleton's walk over a bone's children: a bone whose parent field holds
// the index asked for, the bones stepped by their size.
constexpr const char* kChildren = "8B 56 04 8B 44 24 54 39 44 1A ?? 75 ?? 8B 4C 24 5C 8B 54 24 58 51 52 57 8B CD E8 ?? ?? ?? ?? 47 81 C3";
// The character's update asking the camera system for its follow camera by
// number, and later testing the system's mode against that number.
constexpr const char* kAskCamera = "6A ?? 8B 0D ?? ?? ?? ?? E8";
constexpr const char* kTestMode = "8B 15 ?? ?? ?? ?? 8B 42 ?? 89 85 ?? ?? ?? ?? 83 BD ?? ?? ?? ?? ?? 75 ?? 8B 0D";
// The game's death test of a character: its health at or below 0, then its state.
constexpr const char* kDeath =
    "55 8B EC 83 EC 10 89 4D F8 8B 45 F8 D9 40 ?? D8 1D ?? ?? ?? ?? DF E0 F6 C4 41 7A ?? C7 45 F4 01 00 00 00 EB ?? C7 45 F4 00 00 00 00 0F B6 4D F4 85 C9 "
    "74 ?? 8B 4D F8 81 C1 ?? ?? ?? ?? E8";
// The update's slot in the camera's vtable.
constexpr std::uint32_t kUpdateSlot = 10;

// A disp8 or imm8 field offset; the CPU sign-extends it, so one of 0x80 or
// more is not a field.
std::uint32_t Disp8(const Image& image, std::uint32_t rva, const char* what) {
    const std::uint8_t v = image.U8(rva);
    if (v >= 0x80) throw std::runtime_error(std::string(what) + " is read at a negative offset");
    return v;
}

Camera FindCamera(const Image& image) {
    Camera c;
    const std::uint32_t body = One(image, kUpdateBody, "the camera's matrix update");
    c.view = image.U32(body + 2);
    c.rebuild = Disp8(image, body + 0x1E, "the rebuild flag");
    const std::uint32_t projection = Rel32(image, body + 0x26);
    c.viewProj = image.U32(body + 0x2C);
    const Pattern startPattern(kUpdateStart);
    for (std::uint32_t back = 0; back < 0x100 && !c.update; ++back)
        if (Matches(image, body - back, startPattern)) c.update = body - back;
    if (!c.update) throw std::runtime_error("the start of the camera's matrix update was not found within 256 bytes of its body at " + Hex(body));
    c.transform = Disp8(image, c.update + 0xB, "the transform");
    if (image.U8(body + 0x4B) != image.U8(c.update + 2))
        throw std::runtime_error("the camera's matrix update does not free the stack frame it takes, so it is not one function");
    if (image.U8(c.update + 8) != c.transform + 0x30 || image.U8(c.update + 0xE) != 0x34)
        throw std::runtime_error("the camera's matrix update does not read the transform's position where a row-major transform keeps it");
    if (c.view != c.transform + 0x80 || c.viewProj != c.view + 0x40)
        throw std::runtime_error("the camera's view (+" + Hex(c.view) + ") and view-projection (+" + Hex(c.viewProj) +
                                 ") do not follow its transform and projection");

    const std::vector<std::uint32_t> starts = FindAll(image, Pattern(kProjectionStart));
    if (starts.size() != 1 || starts[0] != projection)
        throw std::runtime_error("the camera's projection (called from its update at " + Hex(projection) + ") does not start as expected");
    c.height = image.U32(projection + 8);
    c.width = image.U32(projection + 0x1E);
    c.ortho = Disp8(image, projection + 0x30, "the orthographic flag");
    c.aspectScale = image.U32(projection + 0x35);
    const Pattern perspective(kPerspective);
    for (std::uint32_t at = projection; at < projection + 0x100 && !c.fov; ++at) {
        if (!Matches(image, at, perspective)) continue;
        c.nearPlane = image.U32(at + 2);
        c.fov = image.U32(at + 0xB);
    }
    if (!c.fov) throw std::runtime_error("the camera's perspective arguments were not found in its projection at " + Hex(projection));

    const cameraunlock::memory::pe::Section& text = image.Text();
    // The swap in the vtable reaches every call only when none is direct.
    for (std::uint32_t at = text.rva; at + 5 <= text.rva + text.size; ++at)
        if ((image.U8(at) == 0xE8 || image.U8(at) == 0xE9) && Rel32(image, at + 1) == c.update)
            throw std::runtime_error("the camera's matrix update is called directly at " + Hex(at) + ", which the vtable swap would miss");
    // The vtable slot: the one pointer to the update in .text.
    const auto pointer = static_cast<std::uint32_t>(image.PointerOf(c.update));
    for (std::uint32_t at = text.rva; at + 4 <= text.rva + text.size; at += 4) {
        if (image.U32(at) != pointer) continue;
        if (c.slot) throw std::runtime_error("two pointers to the camera's matrix update");
        c.slot = at;
    }
    if (!c.slot) throw std::runtime_error("no vtable holds the camera's matrix update at " + Hex(c.update));
    // Slot 0 of that vtable is the view's getter: lea eax,[ecx+view]; ret.
    c.vtable = c.slot - 4 * kUpdateSlot;
    const std::optional<std::uint32_t> getter = TextRvaOf(image, image.U32(c.vtable));
    if (!getter || image.U8(*getter) != 0x8D || image.U8(*getter + 1) != 0x81 || image.U32(*getter + 2) != c.view || image.U8(*getter + 6) != 0xC3)
        throw std::runtime_error("the vtable holding the camera's update in slot 10 does not start with the view's getter");
    return c;
}

Manager FindManager(const Image& image, const Camera& camera) {
    Manager m;
    const std::uint32_t update = One(image, kManagerUpdate, "the camera manager's update");
    m.current = Disp8(image, update + 0x10, "the current camera");
    if (image.U8(update + 0x1A) != camera.rebuild)
        throw std::runtime_error("the camera manager's update sets a camera's byte +" + Hex(image.U8(update + 0x1A)) + ", not the rebuild flag +" +
                                 Hex(camera.rebuild));
    const std::uint32_t at = One(image, kMainCamera, "the main camera's startup");
    const std::optional<std::uint32_t> global = TextRvaOf(image, image.U32(at + 2));
    if (!global) throw std::runtime_error("the camera manager's global is not in the image");
    m.instance = *global;
    m.main = Disp8(image, at + 8, "the main camera");
    // Every call of the manager's update goes through that same global: mov ecx,[manager]; call update.
    unsigned calls = 0;
    for (const std::uint32_t c : FindAll(image, Pattern("8B 0D ?? ?? ?? ?? E8"))) {
        if (Rel32(image, c + 7) != update) continue;
        if (image.U32(c + 2) != image.PointerOf(m.instance))
            throw std::runtime_error("the camera manager's update is called on " + Hex(image.U32(c + 2)) + ", not the main camera's manager");
        ++calls;
    }
    if (calls == 0) throw std::runtime_error("nothing calls the camera manager's update through its global");
    return m;
}

// The code a call at `at` (an E8) leads to, when it is in .text.
std::optional<std::uint32_t> CallTarget(const Image& image, std::uint32_t at) {
    if (!image.Text().Contains(at, 5) || image.U8(at) != 0xE8) return std::nullopt;
    const std::uint32_t to = Rel32(image, at + 1);
    if (!image.Text().Contains(to)) return std::nullopt;
    return to;
}

// The C string at an absolute pointer in .text, or nothing.
std::optional<std::string> TextString(const Image& image, std::uint32_t pointer) {
    const std::optional<std::uint32_t> rva = TextRvaOf(image, pointer);
    if (!rva) return std::nullopt;
    std::string s;
    for (std::uint32_t at = *rva; image.Text().Contains(at) && s.size() < 64; ++at) {
        const char c = static_cast<char>(image.U8(at));
        if (!c) return s;
        s += c;
    }
    return std::nullopt;
}

// The first match of `pattern` in the `span` bytes from `from`, or nothing.
std::optional<std::uint32_t> Within(const Image& image, std::uint32_t from, std::uint32_t span, const char* pattern) {
    const Pattern p(pattern);
    for (std::uint32_t at = from; at < from + span; ++at)
        if (Matches(image, at, p)) return at;
    return std::nullopt;
}

Player FindPlayer(const Image& image) {
    const std::uint32_t at = One(image, kIsPlayer, "the game's test of whether a character is the player");
    const std::optional<std::uint32_t> game = TextRvaOf(image, image.U32(at + 2));
    if (!game) throw std::runtime_error("the player test's game object global is not in the image");
    const std::optional<std::uint32_t> first = CallTarget(image, at + 6), second = CallTarget(image, at + 0x17);
    if (!first || !Matches(image, *first, Pattern(kFieldValue)))
        throw std::runtime_error("the player test does not ask the game object for the player through a field's getter");
    if (!second || !Matches(image, *second, Pattern(kFieldAddress)))
        throw std::runtime_error("the player test does not ask the player for its character through a field's address");
    Player p;
    p.game = *game;
    p.player = Disp8(image, *first + 0xC, "the player");
    p.character = Disp8(image, *second + 0xC, "the player's character");
    return p;
}

Head FindHead(const Image& image) {
    std::optional<std::uint32_t> head, matrices;
    for (const std::uint32_t at : FindAll(image, Pattern(kBoneLookup))) {
        const std::optional<std::string> name = TextString(image, image.U32(at + 1));
        if (!name || *name != "head" || image.U32(at + 0xF) != image.U32(at + 1)) continue;
        const std::optional<std::uint32_t> lookup = CallTarget(image, at + 0x2F);
        if (!lookup) continue;
        // The lookup that gives the bone's index rather than its matrix has no multiply by 64.
        const std::optional<std::uint32_t> fragment = Within(image, *lookup, 0x100, kMatrixOfBone);
        if (!fragment) continue;
        const std::uint32_t field = image.U32(at + 0x3C), from = image.U32(*fragment + 2);
        if ((head && *head != field) || (matrices && *matrices != from))
            throw std::runtime_error("two lookups of the head bone disagree: its matrix in the model's +" + Hex(*head) + " or +" + Hex(field) +
                                     ", the matrices at +" + Hex(*matrices) + " or +" + Hex(from));
        head = field;
        matrices = from;
    }
    if (!head) throw std::runtime_error("the model's lookup of the bone named \"head\" was not found");
    std::optional<Head> found;
    for (const std::uint32_t at : FindAll(image, Pattern(kBonePosition))) {
        const std::optional<std::uint32_t> getter = CallTarget(image, at + 0x12);
        if (!getter || !Matches(image, *getter, Pattern(kModelField)) || image.U32(*getter + 0xC) != *head) continue;
        if (found) throw std::runtime_error("two functions read the head bone's position in the world");
        found = Head{image.U32(at + 0xE), image.U32(at + 0x24), *head, *matrices};
    }
    if (!found) throw std::runtime_error("the character's head position in the world (through the model's field +" + Hex(*head) + ") was not found");
    return *found;
}

Skin FindSkin(const Image& image, const Head& head) {
    Skin s;
    s.build = One(image, kPaletteBuild, "the skinning palette's build");
    s.definition = Disp8(image, s.build + 5, "the skeleton's definition");
    const std::optional<std::uint32_t> step = Within(image, s.build, 0x80, kPaletteStep);
    if (!step) throw std::runtime_error("the palette's build does not step through the bones by their size");
    s.stride = image.U32(*step + 2);
    if (s.stride == 0 || s.stride > 0x1000) throw std::runtime_error("the bones' size " + Hex(s.stride) + " is not a size");
    const std::uint32_t call = One(image, kPaletteCall, "the model's call of the palette's build");
    if (CallTarget(image, call + 0x26) != s.build) throw std::runtime_error("the model's call at " + Hex(call) + " does not lead to the palette's build");
    s.vector = image.U32(call + 8);
    s.palette = image.U32(call + 0x15);
    s.skeleton = image.U32(call + 0x22);
    if (s.vector + 4 != head.matrices)
        throw std::runtime_error("the model hands the palette's build the vector at +" + Hex(s.vector) + ", not the one whose matrices the head lookup reads at +" +
                                 Hex(head.matrices));
    const std::uint32_t children = One(image, kChildren, "the skeleton's walk over a bone's children");
    if (image.U32(children + 0x22) != s.stride) throw std::runtime_error("the walk over a bone's children steps the bones by another size");
    s.parent = Disp8(image, children + 0xA, "a bone's parent");
    return s;
}

Follow FindFollow(const Image& image) {
    const std::uint32_t at = One(image, kTestMode, "the character's test of the camera system's mode");
    Follow f;
    const std::optional<std::uint32_t> system = TextRvaOf(image, image.U32(at + 2));
    if (!system) throw std::runtime_error("the camera system's global is not in the image");
    f.system = *system;
    f.mode = Disp8(image, at + 8, "the camera system's mode");
    f.onFoot = image.U8(at + 0x15);
    if (image.U32(at + 0x1A) != image.U32(at + 2)) throw std::runtime_error("the mode test calls on another global than the camera system's");
    // The same function asks the system for that camera by number before the test.
    const Pattern ask(kAskCamera);
    bool asked = false;
    for (std::uint32_t back = 1; back <= 0x40 && !asked; ++back)
        asked = Matches(image, at - back, ask) && image.U8(at - back + 1) == f.onFoot && image.U32(at - back + 4) == image.U32(at + 2);
    if (!asked) throw std::runtime_error("the mode test is not after a request for the camera numbered " + std::to_string(f.onFoot));
    return f;
}

Health FindHealth(const Image& image) {
    const std::uint32_t at = One(image, kDeath, "the game's death test of a character");
    Health h;
    h.health = Disp8(image, at + 0xE, "the character's health");
    const std::optional<std::uint32_t> zero = TextRvaOf(image, image.U32(at + 0x11));
    if (!zero || image.U32(*zero) != 0) throw std::runtime_error("the death test compares the health with something other than 0");
    return h;
}

template <class T, class F>
Part<T> Try(F find) {
    Part<T> part;
    try {
        part.value = find();
    } catch (const std::exception& e) {
        part.why = e.what();
    }
    return part;
}

}  // namespace

Found Discover(const Image& image) {
    Found f;
    f.camera = FindCamera(image);
    f.manager = FindManager(image, f.camera);
    f.player = Try<Player>([&] { return FindPlayer(image); });
    f.head = Try<Head>([&] { return FindHead(image); });
    if (f.head.value) f.skin = Try<Skin>([&] { return FindSkin(image, *f.head.value); });
    else f.skin.why = "the head was not found";
    f.follow = Try<Follow>([&] { return FindFollow(image); });
    f.health = Try<Health>([&] { return FindHealth(image); });
    return f;
}

}  // namespace uht::avalanche1::found
