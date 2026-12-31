// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// The Unreal Engine 3 path against synthetic code and a synthetic engine heap.

#include <exception>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <utility>
#include <initializer_list>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include <windows.h>

#include <cameraunlock/camera/viewmodel_fov.h>
#include <cameraunlock/memory/process_memory.h>

#include "profile.h"
#include "ue3_carry.h"
#include "ue3_profiles.h"
#include "ue3_discovery.h"
#include "ue3_first_person.h"
#include "ue3_draw_scope.h"
#include "ue3_lean.h"
#include "ue3_path.h"
#include "ue3_reflection.h"
#include "ue3_hud_matrix.h"
#include "ue3_holds.h"
#include "ue3_glass.h"
#include "ue3_inside.h"
#include "ue3_reticle.h"
#include "ue3_speed_blur.h"
#include "ue3_headset_effects.h"
#include "ue3_two_eyes.h"
#include "ue3_wide_view.h"
#include "weapon_fov.h"
#include "../../common/tests/profile_dirs.h"

namespace viewmodel = ::cameraunlock::camera::viewmodel;

namespace head_bones = ::cameraunlock::camera::head_bones;

using namespace uht;

namespace {

int g_checks = 0;
int g_failures = 0;

// A pointer in the engine, as wide as this build's own.
constexpr std::int32_t kPtr = sizeof(std::uintptr_t);

#define CHECK(cond)                                                     \
    do {                                                                \
        ++g_checks;                                                     \
        if (!(cond)) {                                                  \
            ++g_failures;                                               \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        }                                                               \
    } while (0)

#define CHECK_EQ(a, b)                                                                                    \
    do {                                                                                                  \
        ++g_checks;                                                                                       \
        const auto va = (a);                                                                              \
        const auto vb = (b);                                                                              \
        if (!(va == vb)) {                                                                                \
            ++g_failures;                                                                                 \
            std::printf("FAIL %s:%d: %s == %s (0x%llx vs 0x%llx)\n", __FILE__, __LINE__, #a, #b,          \
                        static_cast<unsigned long long>(va), static_cast<unsigned long long>(vb));        \
        }                                                                                                 \
    } while (0)

// A flat arena standing in for the process: one module (code, writable data,
// constant data) followed by heap.
class Arena final : public cameraunlock::memory::Memory, public cameraunlock::memory::CodeMap {
public:
#if defined(_WIN64)
    static constexpr std::uintptr_t kBase = 0x140000000ull;
#else
    static constexpr std::uintptr_t kBase = 0x400000;
#endif
    static constexpr std::size_t kCode = 0x4000, kData = 0x40000, kConst = 0x1000, kHeap = 0x200000;

    Arena() : bytes_(kCode + kData + kConst + kHeap, 0) {
        module.base = kBase;
        module.end = kBase + kCode + kData + kConst;
        module.code.push_back({kBase, kBase + kCode});
        module.writable.push_back({kBase + kCode, kBase + kCode + kData});
        module.readonly.push_back({kBase + kCode + kData, kBase + kCode + kData + kConst});
        codeCursor_ = kBase + 0x100;
        dataCursor_ = kBase + kCode;
        constCursor_ = kBase + kCode + kData;
        heapCursor_ = kBase + kCode + kData + kConst;
        // Code between functions is int3 padding, as a compiler leaves it.
        std::fill(bytes_.begin(), bytes_.begin() + kCode, std::uint8_t{0xCC});
    }

    bool Read(std::uintptr_t addr, void* out, std::size_t size) const override {
        if (addr < kBase || addr - kBase > bytes_.size() || size > bytes_.size() - (addr - kBase)) return false;
        std::memcpy(out, bytes_.data() + (addr - kBase), size);
        return true;
    }

    template <class T>
    void Put(std::uintptr_t addr, const T& v) {
        std::memcpy(bytes_.data() + (addr - kBase), &v, sizeof(T));
    }
    void PutBytes(std::uintptr_t addr, const std::vector<std::uint8_t>& b) {
        std::memcpy(bytes_.data() + (addr - kBase), b.data(), b.size());
    }

    // Static data starts 4-byte aligned only, as a 4-byte packed build's statics may.
    std::uintptr_t Data(std::size_t size) { return Bump(dataCursor_, size, 4); }
    std::uintptr_t Heap(std::size_t size) { return Bump(heapCursor_, size, 16); }

    // A NUL-terminated literal in constant data, ASCII or UTF-16.
    std::uintptr_t Literal(const std::string& text, bool wide) {
        std::vector<std::uint8_t> bytes;
        for (const char c : text) {
            bytes.push_back(static_cast<std::uint8_t>(c));
            if (wide) bytes.push_back(0);
        }
        bytes.insert(bytes.end(), wide ? 2 : 1, 0);
        const std::uintptr_t at = Bump(constCursor_, bytes.size() + 2, 2);
        PutBytes(at + 2, bytes);
        return at + 2;
    }

    // A function of its own unwind entry holding `body`, on a 16-byte boundary.
    std::uintptr_t Function(const std::vector<std::uint8_t>& body) {
        const std::uintptr_t at = Bump(codeCursor_, body.size() + 16, 16);
        PutBytes(at, body);
        functions_.push_back({at, at + body.size()});
        return at;
    }

    // A part of `root`'s code apart from its entry's, with an unwind entry of
    // its own chained to root's, as a compiler moves a cold path out.
    std::uintptr_t Chained(std::uintptr_t root, const std::vector<std::uint8_t>& body) {
        const std::uintptr_t at = Bump(codeCursor_, body.size() + 16, 16);
        PutBytes(at, body);
        chained_.push_back({{at, at + body.size()}, root});
        return at;
    }

    cameraunlock::memory::Range PartAt(std::uintptr_t at) const override {
        for (const cameraunlock::memory::Range& r : functions_)
            if (r.Contains(at)) return r;
        for (const auto& [r, root] : chained_)
            if (r.Contains(at)) return r;
        return {};
    }
    std::uintptr_t RootOf(std::uintptr_t at) const override {
        for (const auto& [r, root] : chained_)
            if (r.Contains(at)) return root;
        return PartAt(at).begin;
    }
    std::vector<cameraunlock::memory::Range> Parts(std::uintptr_t root) const override {
        std::vector<cameraunlock::memory::Range> out;
        for (const cameraunlock::memory::Range& r : functions_)
            if (r.begin == root) out.push_back(r);
        for (const auto& [r, of] : chained_)
            if (of == root) out.push_back(r);
        return out;
    }

    cameraunlock::memory::ModuleMap module;

private:
    static std::uintptr_t Bump(std::uintptr_t& cursor, std::size_t size, std::size_t align) {
        cursor = (cursor + align - 1) & ~(align - 1);
        const std::uintptr_t at = cursor;
        cursor += size;
        return at;
    }

    std::vector<std::uint8_t> bytes_;
    std::uintptr_t codeCursor_, dataCursor_, constCursor_, heapCursor_;
    std::vector<cameraunlock::memory::Range> functions_;
    std::vector<std::pair<cameraunlock::memory::Range, std::uintptr_t>> chained_;
};

// What one build lays out, planted by the builder and expected back.
struct Build {
    const char* label;
    ue3::Layout l;
    bool wide;  // every name UTF-16, flagged in bit 0 of its index word
    bool coreFirst = false;  // the package Core is object 0
};

ue3::Layout Offsets(std::int32_t nameIndex, std::int32_t nameText, std::int32_t objectIndex, std::int32_t outer,
                    std::int32_t name, std::int32_t cls, std::int32_t next, std::int32_t super, std::int32_t children,
                    std::int32_t propertiesSize, std::int32_t arrayDim, std::int32_t elementSize, std::int32_t offset,
                    std::int32_t extra) {
    ue3::Layout l;
    l.nameIndex = nameIndex, l.nameText = nameText, l.objectIndex = objectIndex, l.outer = outer, l.name = name;
    l.cls = cls, l.next = next, l.super = super, l.children = children, l.propertiesSize = propertiesSize;
    l.arrayDim = arrayDim, l.elementSize = elementSize, l.offset = offset, l.propertyExtra = extra;
    return l;
}

#if defined(_WIN64)
// A stock x64 build: every field on an 8-byte boundary.
const Build kStock{"x64, 8-byte fields",
                   Offsets(0x08, 0x18, 0x38, 0x40, 0x48, 0x50, 0x60, 0x80, 0x88, 0x90, 0x68, 0x6C, 0x8C, 0xB8), false};
// A build packed to 4 bytes (Thief keeps Controller.Pawn at +0x294).
const Build kPacked{"x64, 4-byte packed fields",
                    Offsets(0x08, 0x14, 0x34, 0x3C, 0x44, 0x4C, 0x54, 0x6C, 0x74, 0x7C, 0x5C, 0x60, 0x7C, 0x9C), false};
const Build kWide{"x64, UTF-16 names",
                  Offsets(0x08, 0x18, 0x38, 0x40, 0x48, 0x50, 0x60, 0x80, 0x88, 0x90, 0x68, 0x6C, 0x8C, 0xB8), true};
// Mass Effect Legendary Edition: 4-byte packed, its names in pools of packed
// entries (a 4-byte hash, an 8-byte link, the text) and an FName's index the
// entry's offset in its pool with the pool's number on top.
ue3::Layout NamePools(ue3::Layout l) {
    l.namePools = true;
    return l;
}
const Build kNamePoolBuild{"x64, name pools",
                           NamePools(Offsets(-1, ue3::kNamePoolText, 0x34, 0x3C, 0x44, 0x4C, 0x54, 0x6C, 0x74, 0x7C,
                                             0x5C, 0x60, 0x7C, 0x9C)),
                           false};
const Build* const kBuilds[] = {&kStock, &kPacked, &kWide, &kNamePoolBuild};
#else
// A 32-bit build: pointers four bytes wide, so Class is followed at once by
// UField::Next.
const Build kStock{"x86", Offsets(0x08, 0x10, 0x20, 0x28, 0x2C, 0x34, 0x38, 0x44, 0x48, 0x4C, 0x3C, 0x40, 0x5C, 0x7C),
                   false};
const Build kWide{"x86, UTF-16 names",
                  Offsets(0x08, 0x10, 0x20, 0x28, 0x2C, 0x34, 0x38, 0x44, 0x48, 0x4C, 0x3C, 0x40, 0x5C, 0x7C), true};
// Spec Ops: The Line, as measured in the running game: each object's index in
// the word after its vtable, and UField's SuperField ahead of Next.
const Build kSpecOps{"x86, Spec Ops: The Line",
                     Offsets(0x08, 0x10, 0x04, 0x28, 0x2C, 0x34, 0x40, 0x3C, 0x4C, 0x50, 0x44, 0x48, 0x64, 0x84), false};
// Arkham City, as measured in the running game: Core is object 0, and
// PropertiesSize, ElementSize and Offset are 16-bit halves of shared words.
ue3::Layout ShortSizes(ue3::Layout l) {
    l.shortSizes = true;
    return l;
}
const Build kArkhamCityBuild{"x86, Arkham City",
                        ShortSizes(Offsets(0x08, 0x10, 0x04, 0x18, 0x1C, 0x24, 0x2C, 0x38, 0x3C, 0x40, 0x30, 0x3C, 0x3E, 0x58)),
                        true, true};
// Aliens: Colonial Marines, as measured in the running game: PropertiesSize
// alone is a 16-bit half of a shared word (Core.Object reads 0x0400003C
// there), while ElementSize and Offset are 32 bits wide.
ue3::Layout ShortPropertiesSize(ue3::Layout l) {
    l.shortPropertiesSize = true;
    return l;
}
const Build kColonialMarines{
    "x86, Aliens: Colonial Marines",
    ShortPropertiesSize(Offsets(0x08, 0x10, 0x20, 0x28, 0x2C, 0x34, 0x3C, 0x48, 0x4C, 0x50, 0x40, 0x44, 0x60, 0x80)), false};
const Build* const kBuilds[] = {&kStock, &kWide, &kSpecOps, &kArkhamCityBuild, &kColonialMarines};
#endif

// Plants a UE3 engine: names, the static core classes, Core.Object's script
// properties, a few gameplay classes and live objects.
class Engine {
public:
    Arena a;
    const Build& b;
    std::uintptr_t namesArray = 0, objectsArray = 0;
    std::map<std::string, std::uintptr_t> classes;
    std::uintptr_t core = 0;
    std::uintptr_t controller = 0, pawn = 0, worldInfo = 0;
    std::uintptr_t isAlive = 0, cookedOut = 0;
    std::uintptr_t stanceEnum = 0;
    std::uintptr_t engine = 0;
    std::uintptr_t localPlayers[2] = {};

    explicit Engine(const Build& build, bool names = true, bool heapClasses = false) : b(build) {
        if (!names) return;
        if (b.l.namePools) {
            // Pool 0 holds None and the fillers, every name the engine makes
            // after them goes to pool 1, whose size is the room it has.
            namesArray = a.Data(kPtr * ue3::kNamePools + 4 * ue3::kNamePools);
            pools_[0] = a.Heap(kPoolRoom);
            pools_[1] = a.Heap(kPoolRoom);
            a.Put(namesArray, pools_[0]);
            a.Put(namesArray + kPtr, pools_[1]);
            a.Put<std::int32_t>(namesArray + kPtr * ue3::kNamePools + 4, static_cast<std::int32_t>(kPoolRoom));
            Name("None");
            while (nextName_ < kSlots) Name("Filler" + std::to_string(nextName_));
            pool_ = 1;
        } else {
            names_ = a.Heap(kPtr * kSlots);
            namesArray = a.Data(kPtr + 8);
            a.Put(namesArray, names_);
            a.Put<std::int32_t>(namesArray + kPtr, kSlots);
            a.Put<std::int32_t>(namesArray + kPtr + 4, kSlots);
        }
        for (const char* n : {"None", "ByteProperty", "IntProperty", "BoolProperty", "FloatProperty", "ObjectProperty",
                              "NameProperty", "DelegateProperty", "ClassProperty", "ArrayProperty", "StructProperty"})
            Name(n);
        objects_ = a.Heap(kPtr * kSlots);
        objectsArray = a.Data(kPtr + 8);
        a.Put(objectsArray, objects_);
        a.Put<std::int32_t>(objectsArray + kPtr, kSlots);
        a.Put<std::int32_t>(objectsArray + kPtr + 4, kSlots);
        nextObject_ = 1;
        if (b.coreFirst) {
            nextObject_ = 0;
            core = Obj(a.Heap(0x100), "Core", 0);
        }

        const ue3::Layout& l = b.l;
        const std::size_t classSize = static_cast<std::size_t>(l.propertiesSize) + 0x40;
        for (const char* c : {"Class", "State", "Struct", "Field", "Object", "Package", "Function", "ScriptStruct",
                              "ObjectProperty", "NameProperty", "ClassProperty", "BoolProperty", "ByteProperty", "IntProperty",
                              "FloatProperty", "StructProperty", "ArrayProperty", "Enum", "Actor", "Controller",
                              "PlayerController", "Pawn", "WorldInfo", "Engine", "GameEngine", "Player", "LocalPlayer"})
            classes[c] = Obj(heapClasses ? a.Heap(classSize) : a.Data(classSize), c, 0);
        const std::uintptr_t classClass = classes["Class"];
        if (!b.coreFirst) core = Obj(a.Heap(0x100), "Core", 0);
        a.Put(core + l.cls, classes["Package"]);
        for (const auto& [n, c] : classes) {
            a.Put(c + l.cls, classClass);
            a.Put(c + l.outer, core);
        }
        const auto extend = [&](const char* sub, const char* super) { a.Put(classes[sub] + l.super, classes[super]); };
        extend("Class", "State"), extend("State", "Struct"), extend("Struct", "Field"), extend("Field", "Object");
        extend("Enum", "Field");
        extend("Actor", "Object"), extend("Controller", "Actor"), extend("PlayerController", "Controller");
        extend("Pawn", "Actor"), extend("WorldInfo", "Actor");
        extend("Engine", "Object"), extend("GameEngine", "Engine"), extend("Player", "Object"), extend("LocalPlayer", "Player");
        PropertiesSize(classes["Field"], l.next + kPtr);
        // UEnum: UField, then its names, a TArray<FName>.
        PropertiesSize(classes["Enum"], l.next + kPtr + kPtr + 8);
        PropertiesSize(classes["Object"], l.cls + kPtr);
        // UStruct's and UFunction's C++ sizes: a UFunction's own fields, its
        // code pointer among them, lie between the two.
        const std::int32_t structSize = l.propertiesSize + 0x30;
        PropertiesSize(classes["Struct"], structSize);
        PropertiesSize(classes["Function"], structSize + 0x30);

        const std::uintptr_t object = classes["Object"];
        Prop(object, "Outer", "ObjectProperty", l.outer, kPtr, object);
        Prop(object, "Name", "NameProperty", l.name, 8, 0);
        Prop(object, "Class", "ClassProperty", l.cls, kPtr, classClass);
        const std::uintptr_t vector = Obj(a.Heap(0x100), "Vector", object);
        a.Put(vector + l.cls, classes["ScriptStruct"]);
        Child(object, vector);
        Prop(vector, "X", "FloatProperty", 0, 4, 0);
        Prop(vector, "Y", "FloatProperty", 4, 4, 0);
        Prop(vector, "Z", "FloatProperty", 8, 4, 0);

        // Gameplay classes, at offsets past UObject's own fields.
        const std::uintptr_t actor = classes["Actor"], world = classes["WorldInfo"];
        Prop(actor, "WorldInfo", "ObjectProperty", 0x100, kPtr, world);
        Prop(actor, "Location", "StructProperty", 0x10C, 12, vector);
        Prop(classes["Controller"], "Pawn", "ObjectProperty", 0x294, kPtr, classes["Pawn"]);
        Prop(classes["PlayerController"], "Player", "ObjectProperty", 0x2A0, kPtr, classes["Player"]);
        Prop(classes["Engine"], "GamePlayers", "ArrayProperty", 0x80, kPtr + 8, 0);
        Prop(world, "Pauser", "ObjectProperty", 0x200, kPtr, classes["Pawn"]);
        Prop(world, "bIsMenuLevel", "BoolProperty", 0x208, 4, 0x20);
        Prop(world, "TimeDilation", "FloatProperty", 0x20C, 4, 0);
        Prop(world, "StreamingLevels", "ArrayProperty", 0x210, kPtr + 8, 0);
        Prop(classes["Pawn"], "Health", "IntProperty", 0x300, 4, 0);
        stanceEnum = Obj(a.Heap(0x100), "EStance", classes["Pawn"]);
        a.Put(stanceEnum + l.cls, classes["Enum"]);
        const std::uintptr_t stanceNames = a.Heap(3 * 8);
        std::uintptr_t stanceName = stanceNames;
        for (const char* n : {"STANCE_Stand", "STANCE_Crouch", "STANCE_Prone"}) {
            a.Put<std::int32_t>(stanceName, Name(n));
            stanceName += 8;
        }
        a.Put(stanceEnum + l.next + kPtr, stanceNames);
        a.Put<std::int32_t>(stanceEnum + l.next + kPtr + kPtr, 3);
        a.Put<std::int32_t>(stanceEnum + l.next + kPtr + kPtr + 4, 4);
        Prop(classes["Pawn"], "Stance", "ByteProperty", 0x304, 1, stanceEnum);
        Prop(classes["Pawn"], "Mood", "ByteProperty", 0x305, 1, 0);
        // Pawn.Lamps, a TArray of objects, its elements told by its Inner
        // property (Colonial Marines' ShoulderLampList).
        const std::uintptr_t inner = Obj(a.Heap(static_cast<std::size_t>(l.propertyExtra) + 0x10), "Lamps", classes["Pawn"]);
        a.Put(inner + l.cls, classes["ObjectProperty"]);
        a.Put<std::int32_t>(inner + l.arrayDim, 1);
        Size(inner + l.elementSize, kPtr);
        Size(inner + l.offset, 0);
        a.Put(inner + l.propertyExtra, classes["WorldInfo"]);
        Prop(classes["Pawn"], "Lamps", "ArrayProperty", 0x310, kPtr + 8, inner);
        isAlive = Obj(a.Heap(0x100), "IsAliveAndWell", classes["Pawn"]);
        a.Put(isAlive + l.cls, classes["Function"]);
        PropertiesSize(isAlive, 4);
        Child(classes["Pawn"], isAlive);
        Prop(isAlive, "ReturnValue", "BoolProperty", 0, 4, 1);
        a.Put(isAlive + static_cast<std::uintptr_t>(structSize) + 0x20, Arena::kBase + 0x10);  // Func: its exec
        // A native the build cooked out: its UFunction is there with no code.
        cookedOut = Obj(a.Heap(0x100), "IsCookedOut", classes["Pawn"]);
        a.Put(cookedOut + l.cls, classes["Function"]);
        PropertiesSize(cookedOut, 4);
        Child(classes["Pawn"], cookedOut);
        Prop(cookedOut, "ReturnValue", "BoolProperty", 0, 4, 1);
        // Its flags, before Func, read like an address in code (Spec Ops' and
        // Arkham City's natives with out parameters do, at 0x00400000).
        a.Put<std::uint32_t>(cookedOut + static_cast<std::uintptr_t>(structSize), static_cast<std::uint32_t>(Arena::kBase + 0x20));
        // Core.Object's own functions, all with code at Func, which tells
        // where Func is; their flags vary, one of them reading like code too.
        for (const char* n : {"Sqrt", "Sin", "ClassIsChildOf"}) {
            const std::uintptr_t f = Obj(a.Heap(0x100), n, object);
            a.Put(f + l.cls, classes["Function"]);
            PropertiesSize(f, 0);
            a.Put(f + static_cast<std::uintptr_t>(structSize) + 0x20, Arena::kBase + 0x30);
            if (std::string(n) == "Sin")
                a.Put<std::uint32_t>(f + static_cast<std::uintptr_t>(structSize), static_cast<std::uint32_t>(Arena::kBase + 0x50));
        }
        a.Put<std::uint32_t>(isAlive + static_cast<std::uintptr_t>(structSize), static_cast<std::uint32_t>(Arena::kBase + 0x40));

        worldInfo = Live("WorldInfo", 0x400);
        a.Put<std::uint32_t>(worldInfo + 0x208, 0x20 | 0x4);
        a.Put<float>(worldInfo + 0x20C, 0.5f);
        a.Put<std::int32_t>(worldInfo + 0x210 + kPtr, 3);
        pawn = Live("Pawn", 0x400);
        a.Put<std::int32_t>(pawn + 0x300, 75);
        const std::uintptr_t lamps = a.Heap(2 * kPtr);
        a.Put(lamps + kPtr, worldInfo);
        a.Put(pawn + 0x310, lamps);
        a.Put<std::int32_t>(pawn + 0x310 + kPtr, 2);
        a.Put<std::int32_t>(pawn + 0x310 + kPtr + 4, 2);
        a.Put<float>(pawn + 0x10C + 4, -12.5f);
        a.Put(pawn + 0x100, worldInfo);
        controller = Live("PlayerController", 0x400);
        a.Put(controller + 0x100, worldInfo);
        a.Put(controller + 0x294, pawn);
        // Two local players in the engine's GamePlayers; the controller is the second's.
        const std::uintptr_t engineDefault = Obj(a.Heap(0x100), "Default__GameEngine", 0);
        a.Put(engineDefault + b.l.cls, classes["GameEngine"]);
        engine = Live("GameEngine", 0x100);
        const std::uintptr_t players = a.Heap(2 * kPtr);
        for (int i = 0; i < 2; ++i) {
            localPlayers[i] = Obj(a.Heap(0x100), "LocalPlayer_" + std::to_string(i), engine);
            a.Put(localPlayers[i] + b.l.cls, classes["LocalPlayer"]);
            a.Put(players + kPtr * static_cast<std::uintptr_t>(i), localPlayers[i]);
        }
        a.Put(engine + 0x80, players);
        a.Put<std::int32_t>(engine + 0x80 + kPtr, 2);
        a.Put<std::int32_t>(engine + 0x80 + kPtr + 4, 2);
        a.Put(controller + 0x2A0, localPlayers[1]);
        // For the first person eye's mesh, which a test makes.
        for (const char* n : {"TestMeshComponent", "TestMeshComponent_0", "TestMeshComponent_1", "GetBoneLocation", "MatchRefBone",
                              "HideBoneByName", "UnHideBoneByName", "BoneName", "b_Head"})
            Name(n);
        // For the player's post-processing, which another makes.
        for (const char* n : {"PostProcessChain", "PostProcessChain_0", "UberEffect", "UberEffect_0", "Effects", "PlayerPostProcess", "CurrentPPInfo",
                              "CurrentPostProcessVolumeInfo", "LastSettings", "PostProcessSettings", "MotionBlur_Amount", "Scene_ImageGrainScale", "MotionBlurAmount",
                              "GrainOpacity", "SceneImageGrainScale"})
            Name(n);
        // For the rates the engine smooths by, which a third makes.
        for (const char* n : {"MinSmoothedFrameRate", "MaxSmoothedFrameRate"}) Name(n);
        // A game's array holds a name in every slot up to its count.
        while (nextName_ < kSlots) Name("Filler" + std::to_string(nextName_));
    }

    // A name the engine adds after reflection has indexed what it had.
    std::int32_t AddName(const std::string& text) { return Name(text); }
    // One kept as UTF-16, as a pooled build keeps a name with a character past ASCII.
    std::int32_t AddWideName(const std::u16string& text) {
        const std::uintptr_t e = pools_[pool_] + poolUsed_[pool_];
        a.Put<std::uint32_t>(e, 0x80000000u | ue3::kNamePoolWide | static_cast<std::uint32_t>(text.size()));
        for (std::size_t i = 0; i < text.size(); ++i)
            a.Put<std::uint16_t>(e + ue3::kNamePoolText + 2 * i, static_cast<std::uint16_t>(text[i]));
        const auto id = static_cast<std::int32_t>((static_cast<std::uint32_t>(pool_) << ue3::kNamePoolShift) |
                                                  static_cast<std::uint32_t>(poolUsed_[pool_]));
        poolUsed_[pool_] += ue3::kNamePoolText + 2 * (text.size() + 1);
        if (pool_ == 0)
            a.Put<std::int32_t>(namesArray + kPtr * ue3::kNamePools, static_cast<std::int32_t>(poolUsed_[0]));
        ++nextName_;
        return id;
    }

private:
    static constexpr std::int32_t kSlots = 1100;
    static constexpr std::size_t kPoolRoom = 0x8000;

public:
    std::int32_t Name(const std::string& text) {
        if (const auto it = ids_.find(text); it != ids_.end()) return it->second;
        if (b.l.namePools) {
            // {hash, link, text and its NUL}, packed one after another.
            const std::uintptr_t e = pools_[pool_] + poolUsed_[pool_];
            a.Put<std::uint32_t>(e, 0x80000000u | static_cast<std::uint32_t>(text.size()));
            for (std::size_t i = 0; i < text.size(); ++i) a.Put<char>(e + ue3::kNamePoolText + i, text[i]);
            const auto id = static_cast<std::int32_t>((static_cast<std::uint32_t>(pool_) << ue3::kNamePoolShift) |
                                                      static_cast<std::uint32_t>(poolUsed_[pool_]));
            poolUsed_[pool_] += ue3::kNamePoolText + text.size() + 1;
            if (pool_ == 0)
                a.Put<std::int32_t>(namesArray + kPtr * ue3::kNamePools, static_cast<std::int32_t>(poolUsed_[0]));
            ++nextName_;
            ids_[text] = id;
            return id;
        }
        const std::int32_t id = nextName_++;
        // Off 4-byte boundaries, as a build that packs its entries into a pool keeps them.
        const std::uintptr_t e = a.Heap(static_cast<std::size_t>(b.l.nameText) + 2 * text.size() + 8) + id % 4;
        a.Put<std::uint32_t>(e + b.l.nameIndex, (static_cast<std::uint32_t>(id) << 1) | (b.wide ? 1u : 0u));
        for (std::size_t i = 0; i < text.size(); ++i) {
            if (b.wide) a.Put<std::uint16_t>(e + b.l.nameText + 2 * i, static_cast<std::uint16_t>(text[i]));
            else a.Put<char>(e + b.l.nameText + i, text[i]);
        }
        a.Put(names_ + kPtr * static_cast<std::uintptr_t>(id), e);
        ids_[text] = id;
        return id;
    }

    std::uintptr_t Obj(std::uintptr_t at, const std::string& name, std::uintptr_t outer) {
        a.Put<std::int32_t>(at + b.l.name, Name(name));
        a.Put(at + b.l.outer, outer);
        a.Put<std::int32_t>(at + b.l.objectIndex, nextObject_);
        a.Put(objects_ + kPtr * static_cast<std::uintptr_t>(nextObject_++), at);
        return at;
    }

    std::uintptr_t Live(const char* cls, std::size_t size) {
        const std::uintptr_t o = Obj(a.Heap(size), std::string(cls) + "_0", 0);
        a.Put(o + b.l.cls, classes[cls]);
        return o;
    }

    void Size(std::uintptr_t at, std::int32_t v) {
        if (b.l.shortSizes) a.Put<std::uint16_t>(at, static_cast<std::uint16_t>(v));
        else a.Put<std::int32_t>(at, v);
    }

    // A 16-bit PropertiesSize shares its word with another field, as Arkham
    // City's does with a 1.
    // Colonial Marines' with a 0x400.
    void PropertiesSize(std::uintptr_t type, std::int32_t v) {
        if (b.l.shortPropertiesSize) {
            a.Put<std::uint16_t>(type + b.l.propertiesSize, static_cast<std::uint16_t>(v));
            a.Put<std::uint16_t>(type + b.l.propertiesSize + 2, 0x400);
            return;
        }
        Size(type + b.l.propertiesSize, v);
        if (b.l.shortSizes) a.Put<std::uint16_t>(type + b.l.propertiesSize + 2, 1);
    }

    void Child(std::uintptr_t type, std::uintptr_t field) {
        std::uintptr_t& tail = tails_[type];
        if (tail) a.Put(tail + b.l.next, field);
        else a.Put(type + b.l.children, field);
        tail = field;
    }

    void Prop(std::uintptr_t type, const char* name, const char* kind, std::int32_t offset, std::int32_t size,
              std::uintptr_t extra) {
        const std::uintptr_t p = Obj(a.Heap(static_cast<std::size_t>(b.l.propertyExtra) + 0x10), name, type);
        a.Put(p + b.l.cls, classes[kind]);
        a.Put<std::int32_t>(p + b.l.arrayDim, 1);
        Size(p + b.l.elementSize, size);
        Size(p + b.l.offset, offset);
        a.Put(p + b.l.propertyExtra, extra);
        Child(type, p);
    }

private:
    std::uintptr_t names_ = 0, objects_ = 0;
    std::uintptr_t pools_[2] = {};
    std::size_t poolUsed_[2] = {};
    int pool_ = 0;
    std::int32_t nextName_ = 0, nextObject_ = 0;
    std::map<std::string, std::int32_t> ids_;
    std::map<std::uintptr_t, std::uintptr_t> tails_;
};

void TestCalibration(const Build& b) {
    std::printf("-- %s\n", b.label);
    Engine e(b);
    const ue3::Calibration c = ue3::Calibrate(e.a, e.a.module);
    CHECK(c.layout.has_value());
    if (!c.layout) {
        std::printf("   %s\n", c.why.c_str());
        return;
    }
    const ue3::Layout& l = *c.layout;
    CHECK_EQ(l.names, e.namesArray);
    CHECK_EQ(l.namePools, b.l.namePools);
    CHECK_EQ(l.nameText, b.l.nameText);
    CHECK_EQ(l.nameIndex, b.l.nameIndex);
    CHECK_EQ(l.objects, e.objectsArray);
    CHECK_EQ(l.objectIndex, b.l.objectIndex);
    CHECK_EQ(l.outer, b.l.outer);
    CHECK_EQ(l.name, b.l.name);
    CHECK_EQ(l.cls, b.l.cls);
    CHECK_EQ(l.next, b.l.next);
    CHECK_EQ(l.super, b.l.super);
    CHECK_EQ(l.children, b.l.children);
    CHECK_EQ(l.propertiesSize, b.l.propertiesSize);
    CHECK_EQ(l.arrayDim, b.l.arrayDim);
    CHECK_EQ(l.elementSize, b.l.elementSize);
    CHECK_EQ(l.offset, b.l.offset);
    CHECK_EQ(l.propertyExtra, b.l.propertyExtra);
    CHECK_EQ(l.shortSizes, b.l.shortSizes);
    CHECK_EQ(l.shortPropertiesSize, b.l.shortPropertiesSize);

    const ue3::Reflection r(e.a, l);
    CHECK(r.Name(e.controller) == "PlayerController_0");
    CHECK(r.IsA(e.controller, "Actor"));
    CHECK(r.IsA(e.controller, "aCTOR"));
    CHECK(!r.IsA(e.controller, "Pawn"));
    CHECK(!r.IsA(e.controller, "Acto"));
    {
        // A class's refusal is kept while that class is the one at its
        // address, and worked out again once another index is there.
        ue3carry::Reasons reasons(r);
        const std::uintptr_t cls = r.Class(e.controller);
        const std::int32_t index = e.a.Or0<std::int32_t>(cls + l.objectIndex);
        CHECK_EQ(r.Object(index), cls);
        const ue3carry::Reasons::For at{e.controller, 0};
        CHECK(reasons.OfClass(at, 1, cls, [] { return std::string("first"); }) == "first");
        CHECK(reasons.OfClass(at, 1, cls, [] { return std::string("second"); }) == "first");
        e.a.Put<std::int32_t>(cls + l.objectIndex, index + 1);
        CHECK(reasons.OfClass(at, 1, cls, [] { return std::string("third"); }) == "third");
        e.a.Put<std::int32_t>(cls + l.objectIndex, index);
    }
    CHECK_EQ(r.FindName("worldinfo"), r.FindName("WorldInfo"));
    CHECK_EQ(r.FindName("None"), 0);
    CHECK(r.NameOf(r.FindName("Filler500")) == "Filler500");
    CHECK_EQ(r.FindName("NoSuchName"), -1);
    if (b.l.namePools) {
        // Inside an entry is no name, and the walk of the pool still filling
        // goes on from where it stopped.
        CHECK(r.NameOf(r.FindName("Filler500") + 4).empty());
        const std::int32_t late = e.AddName("LateName");
        CHECK_EQ(r.FindName("LateName"), late);
        CHECK(r.NameOf(late) == "LateName");
        // A name kept as UTF-16 is stepped over whole, so the names after it
        // still read.
        const std::int32_t wide = e.AddWideName(u"Caf\u00e9Wide");
        const std::int32_t after = e.AddName("AfterWide");
        CHECK_EQ(r.FindName("AfterWide"), after);
        CHECK(r.NameOf(after) == "AfterWide");
        CHECK(r.NameOf(wide) == "Caf\xC3\xA9Wide");
        // One whose first character's low byte is 0, added after the walk
        // stopped at the end of what was there: the walk still goes on.
        const std::int32_t cjk = e.AddWideName(u"\u4E00Wide");
        const std::int32_t afterCjk = e.AddName("AfterCjk");
        CHECK_EQ(r.FindName("AfterCjk"), afterCjk);
        CHECK(r.NameOf(cjk) == "\xE4\xB8\x80Wide");
        const std::int32_t pair = e.AddWideName(u"\U0001F600Pair");
        CHECK_EQ(r.FindName("\xF0\x9F\x98\x80Pair"), pair);
    }
}

// Spec Ops: The Line allocates its classes, so no Class object is in the image.
void TestCalibrationHeapClasses(const Build& b) {
    Engine e(b, true, true);
    const ue3::Calibration c = ue3::Calibrate(e.a, e.a.module);
    CHECK(c.layout.has_value());
    if (!c.layout) {
        std::printf("   %s\n", c.why.c_str());
        return;
    }
    CHECK_EQ(c.layout->objects, e.objectsArray);
    CHECK_EQ(c.layout->cls, b.l.cls);
    CHECK_EQ(c.layout->name, b.l.name);
    CHECK_EQ(c.layout->outer, b.l.outer);
    const ue3::Reflection r(e.a, *c.layout);
    CHECK(r.IsA(e.controller, "Actor"));
}

// Arkham City's allocator keeps a second record of the names' block, whose
// words read as a longer array over the same entries.
void TestCalibrationNamesRecord(const Build& b) {
    Engine e(b);
    const std::uintptr_t record = e.a.Data(kPtr + 8);
    e.a.Put(record, e.a.Ptr(e.namesArray));
    e.a.Put<std::int32_t>(record + kPtr, 5000);
    e.a.Put<std::int32_t>(record + kPtr + 4, 40000);
    const ue3::Calibration c = ue3::Calibrate(e.a, e.a.module);
    CHECK(c.layout.has_value());
    if (!c.layout) {
        std::printf("   %s\n", c.why.c_str());
        return;
    }
    CHECK_EQ(c.layout->names, e.namesArray);
}

void TestEnumValue(const Build& b) {
    Engine e(b);
    const ue3::Calibration c = ue3::Calibrate(e.a, e.a.module);
    CHECK(c.layout.has_value());
    if (!c.layout) return;
    const ue3::Reflection r(e.a, *c.layout);
    const std::uintptr_t pawn = e.classes["Pawn"];
    const auto stance = r.FindProperty(pawn, "Stance");
    CHECK(stance.has_value());
    if (!stance) return;
    std::string why;
    CHECK(r.EnumValue(*stance, "STANCE_Crouch", why) == std::optional<std::uint8_t>(std::uint8_t{1}));
    CHECK(r.EnumValue(*stance, "stance_prone", why) == std::optional<std::uint8_t>(std::uint8_t{2}));
    CHECK(r.EnumValue(*stance, "STANCE_Stand", why) == std::optional<std::uint8_t>(std::uint8_t{0}));
    CHECK(!r.EnumValue(*stance, "STANCE_Fly", why) && why.find("has no STANCE_Fly") != std::string::npos);
    const auto mood = r.FindProperty(pawn, "Mood");
    const auto health = r.FindProperty(pawn, "Health");
    CHECK(mood && health);
    if (!mood || !health) return;
    CHECK(!r.EnumValue(*mood, "MOOD_Calm", why) && why.find("no enum") != std::string::npos);
    CHECK(!r.EnumValue(*health, "STANCE_Stand", why) && why.find("not a byte") != std::string::npos);
    {
        // A class's properties are kept while that class is the one at its
        // address, and read again once another index is there (a map's classes
        // go with the map).
        const std::int32_t index = e.a.Or0<std::int32_t>(pawn + c.layout->objectIndex);
        const std::uintptr_t children = e.a.Or0<std::uintptr_t>(pawn + c.layout->children);
        CHECK_EQ(r.Object(index), pawn);
        e.a.Put<std::int32_t>(pawn + c.layout->objectIndex, index + 1);
        e.a.Put<std::uintptr_t>(pawn + c.layout->children, 0);
        CHECK(!r.FindProperty(pawn, "Health"));
        e.a.Put<std::int32_t>(pawn + c.layout->objectIndex, index);
        e.a.Put<std::uintptr_t>(pawn + c.layout->children, children);
        CHECK(r.FindProperty(pawn, "Health"));
    }
    // A name past the engine's table is no list of names.
    std::uintptr_t names = 0;
    e.a.Read(e.stanceEnum + c.layout->next + kPtr, &names, sizeof names);
    e.a.Put<std::int32_t>(names + 8, 0x7FFFFFF0);
    const ue3::Reflection fresh(e.a, *c.layout);
    CHECK(!fresh.EnumValue(*stance, "STANCE_Stand", why) && why.find("0 lists") != std::string::npos);
}

void TestCalibrationWaitsForNames() {
    Engine e(kStock, false);
    const ue3::Calibration c = ue3::Calibrate(e.a, e.a.module);
    CHECK(!c.layout && c.retry);
}

// A level load frees the first person head mesh and makes the new pawn's at
// the same address: the eye hides the head on the new one.
void TestEyeHidesAMeshMadeAtAFreedOnesAddress(const Build& b) {
    Engine e(b);
    const ue3::Layout& l = b.l;
    const std::int32_t structSize = l.propertiesSize + 0x30;
    const std::uintptr_t object = e.classes["Object"];
    const std::uintptr_t vector = e.Obj(e.a.Heap(0x100), "Vector", object);
    e.a.Put(vector + l.cls, e.classes["ScriptStruct"]);
    const std::uintptr_t meshCls = e.Obj(e.a.Heap(static_cast<std::size_t>(l.propertiesSize) + 0x40), "TestMeshComponent", e.core);
    e.a.Put(meshCls + l.cls, e.classes["Class"]);
    e.a.Put(meshCls + l.super, object);
    e.classes["TestMeshComponent"] = meshCls;
    const auto Fn = [&](const char* name, std::int32_t size) {
        const std::uintptr_t f = e.Obj(e.a.Heap(0x100), name, meshCls);
        e.a.Put(f + l.cls, e.classes["Function"]);
        e.PropertiesSize(f, size);
        e.Child(meshCls, f);
        e.a.Put(f + static_cast<std::uintptr_t>(structSize) + 0x20, Arena::kBase + 0x10);
        return f;
    };
    const std::uintptr_t location = Fn("GetBoneLocation", 20);
    e.Prop(location, "BoneName", "NameProperty", 0, 8, 0);
    e.Prop(location, "ReturnValue", "StructProperty", 8, 12, vector);
    const std::uintptr_t match = Fn("MatchRefBone", 12);
    e.Prop(match, "BoneName", "NameProperty", 0, 8, 0);
    e.Prop(match, "ReturnValue", "IntProperty", 8, 4, 0);
    const std::uintptr_t hide = Fn("HideBoneByName", 8);
    e.Prop(hide, "BoneName", "NameProperty", 0, 8, 0);
    const std::uintptr_t unhide = Fn("UnHideBoneByName", 8);
    e.Prop(unhide, "BoneName", "NameProperty", 0, 8, 0);
    const std::uintptr_t mesh = e.Live("TestMeshComponent", 0x200);
    const ue3::Calibration c = ue3::Calibrate(e.a, e.a.module);
    CHECK(c.layout.has_value());
    if (!c.layout) return;
    ue3::Reflection r(e.a, *c.layout);
    r.UseCode(e.a.module);
    int hides = 0, unhides = 0;
    ue3fp::Eye eye(
        r,
        [&](std::uintptr_t o, std::uintptr_t f, std::uint8_t* p) {
            CHECK_EQ(o, mesh);
            if (f == match) {
                const std::int32_t index = 3;
                std::memcpy(p + 8, &index, sizeof(index));
            }
            if (f == location) {
                const float at[3] = {1, 2, 3};
                std::memcpy(p + 8, at, sizeof(at));
            }
            if (f == hide) ++hides;
            if (f == unhide) ++unhides;
        },
        "b_Head", {0, 0, 0});
    ::cameraunlock::unreal::FVector at{};
    const std::string placed = eye.Place(mesh, 0, at);
    if (!placed.empty()) std::printf("  the eye was not placed: %s\n", placed.c_str());
    CHECK(placed.empty());
    eye.Hide(mesh, true);
    eye.Hide(mesh, true);
    CHECK_EQ(hides, 1);
    e.Obj(mesh, "TestMeshComponent_1", 0);
    eye.Hide(mesh, true);
    CHECK_EQ(hides, 2);
    // The freed one is not shown again: it is gone.
    CHECK_EQ(unhides, 0);
    eye.Hide(mesh, false);
    CHECK_EQ(unhides, 1);
}

void TestHeadsetEffects(const Build& b) {
    Engine e(b);
    const ue3::Layout& l = b.l;
    const std::uintptr_t player = e.localPlayers[1], playerClass = e.classes["LocalPlayer"];
    const auto type = [&](const char* name, const char* kind) {
        const std::uintptr_t t = e.Obj(e.a.Heap(static_cast<std::size_t>(l.propertiesSize) + 0x40), name, e.core);
        e.a.Put(t + l.cls, e.classes[kind]);
        return t;
    };
    const std::uintptr_t info = type("CurrentPostProcessVolumeInfo", "ScriptStruct"), settings = type("PostProcessSettings", "ScriptStruct");
    e.Prop(playerClass, "CurrentPPInfo", "StructProperty", 0xA0, 0x30, info);
    e.Prop(info, "LastSettings", "StructProperty", 8, 0x20, settings);
    e.Prop(settings, "MotionBlur_Amount", "FloatProperty", 0x10, 4, 0);
    e.Prop(settings, "Scene_ImageGrainScale", "FloatProperty", 0x14, 4, 0);
    const auto cls = [&](const char* name) {
        const std::uintptr_t t = type(name, "Class");
        e.a.Put(t + l.super, e.classes["Object"]);
        e.classes[name] = t;
        return t;
    };
    const std::uintptr_t chainClass = cls("PostProcessChain"), effectClass = cls("UberEffect");
    e.Prop(playerClass, "PlayerPostProcess", "ObjectProperty", 0x98, kPtr, chainClass);
    e.Prop(chainClass, "Effects", "ArrayProperty", 0x80, kPtr + 8, 0);
    e.Prop(effectClass, "MotionBlurAmount", "FloatProperty", 0x80, 4, 0);
    e.Prop(effectClass, "GrainOpacity", "FloatProperty", 0x84, 4, 0);
    const std::uintptr_t chain = e.Live("PostProcessChain", 0x100), effect = e.Live("UberEffect", 0x100), effects = e.a.Heap(3 * kPtr);
    // One that the game took out leaves a gap, and one without either is passed over.
    e.a.Put(effects + kPtr, e.worldInfo);
    e.a.Put(effects + 2 * kPtr, effect);
    e.a.Put(chain + 0x80, effects);
    e.a.Put<std::int32_t>(chain + 0x80 + kPtr, 3);

    const ue3::Calibration c = ue3::Calibrate(e.a, e.a.module);
    CHECK(c.layout.has_value());
    if (!c.layout) return;
    const ue3::Reflection r(e.a, *c.layout);
    const std::uintptr_t world = player + 0xA0 + 8;
    const auto places = [&] {
        std::vector<std::uintptr_t> at;
        for (const ue3::Strength& s : ue3::HeadsetEffects(r, player)) at.push_back(s.at);
        return at;
    };
    CHECK((places() == std::vector<std::uintptr_t>{world + 0x10, world + 0x14}));
    e.a.Put(player + 0x98, chain);
    CHECK((places() == std::vector<std::uintptr_t>{world + 0x10, world + 0x14, effect + 0x80, effect + 0x84}));

    // The fake engine's memory cannot be written to by address, so floats of the test's own stand for those found.
    std::array<float, 4> f{2, 0, 0.5f, 1};
    const auto strengths = [&] {
        std::vector<ue3::Strength> all = ue3::HeadsetEffects(r, player);
        for (std::size_t n = 0; n < all.size(); ++n) all[n].at = reinterpret_cast<std::uintptr_t>(&f[n]);
        return all;
    };
    using Floats = std::array<float, 4>;
    ue3::QuietEffects quiet;
    CHECK(!quiet.Holds());
    quiet.Hold(strengths());
    CHECK((quiet.Holds() && f == Floats{0, 0, 0, 0}));
    // The game changed one itself, and has put another chain in place of the effect's, which is there still.
    f[3] = 0.25f;
    e.a.Put<std::uintptr_t>(player + 0x98, 0);
    quiet.Release(r);
    CHECK((!quiet.Holds() && f == Floats{2, 0, 0.5f, 0.25f}));
    f[0] = 0;
    quiet.Release(r);
    CHECK(f[0] == 0);

    // The engine let go of the effect, and has something else in its place among the objects, or at its address.
    e.a.Put(player + 0x98, chain);
    const std::uintptr_t slot = e.a.Ptr(c.layout->objects) + kPtr * static_cast<std::uintptr_t>(e.a.Or0<std::int32_t>(effect + l.objectIndex));
    f = {2, 0, 0.5f, 1};
    quiet.Hold(strengths());
    e.a.Put(slot, chain);
    quiet.Release(r);
    CHECK((!quiet.Holds() && f == Floats{2, 0, 0, 0}));
    e.a.Put(slot, effect);
    f = {2, 0, 0.5f, 1};
    quiet.Hold(strengths());
    e.a.Put(effect + l.cls, chainClass);
    quiet.Release(r);
    CHECK((f == Floats{2, 0, 0, 0}));
}

void TestQuickPace(const Build& b) {
    Engine e(b);
    e.Prop(e.classes["Engine"], "MinSmoothedFrameRate", "FloatProperty", 0x90, 4, 0);
    e.Prop(e.classes["Engine"], "MaxSmoothedFrameRate", "FloatProperty", 0x94, 4, 0);
    const ue3::Calibration c = ue3::Calibrate(e.a, e.a.module);
    if (!c.layout) return;
    const ue3::Reflection r(e.a, *c.layout);
    CHECK((ue3::SmoothedRates(r, e.engine) == std::vector<std::uintptr_t>{e.engine + 0x90, e.engine + 0x94}));

    std::array<float, 2> rates{22, 62};
    ue3::QuickPace pace;
    pace.Of({reinterpret_cast<std::uintptr_t>(&rates[0]), reinterpret_cast<std::uintptr_t>(&rates[1])});
    using Rates = std::array<float, 2>;
    pace.Release();
    CHECK((rates == Rates{22, 62}));
    for (int frame = 0; frame < 2; ++frame) {
        pace.Hold();
        CHECK((rates == Rates{1000, 1000}));
    }
    // The game's own menu sets one meanwhile, which is the player's from then on.
    rates[1] = 120;
    pace.Hold();
    CHECK((rates == Rates{1000, 1000}));
    pace.Release();
    CHECK((rates == Rates{22, 120}));
    pace.Hold();
    rates[0] = 30;
    pace.Release();
    CHECK((rates == Rates{30, 120}));
    // One that has no limit to begin with is left alone.
    rates = {22, 2000};
    pace.Hold();
    pace.Release();
    CHECK((rates == Rates{22, 2000}));
}

// Stereo needs the game's renderer around it, so what these read is its source: where it has the effects off, and on again.
void TestStereoHoldsTheEffects() {
    std::ifstream file(UHT_SOURCE_DIR "/ue3_stereo.cpp");
    const std::string source((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    const auto body = [&](const std::string& start) {
        const std::size_t from = source.find(start);
        CHECK(from != std::string::npos);
        return from == std::string::npos ? std::string() : source.substr(from, source.find("\n}\n", from) - from);
    };
    const std::string inside = body("void* Stereo::DrawInside(");
    // The engine works its settings out anew with each view, so after the last.
    const std::size_t last = inside.find("void* const hud = calc(location, rotation);"), held = inside.find("quiet_.Hold(HeadsetEffects(refl_, player));");
    CHECK(last != std::string::npos && held != std::string::npos && last < held && inside.find("return hud;") > held);
    CHECK(body("void Stereo::LoudAgain() {").find("quiet_.Release(refl_);") != std::string::npos);
    CHECK(body("void Stereo::HudDraws() {").find("{\n    LoudAgain();") != std::string::npos);
    const std::string draw = body("void* Stereo::Draw(std::uintptr_t player");
    CHECK(draw.find("\n    LoudAgain();") != std::string::npos && draw.find("\n    LoudAgain();") < draw.find("DrawInside("));
    // The pace is the headset's while that is up, flat frames and all.
    CHECK(source.find("pace_.Of(SmoothedRates(refl_, engine_));") != std::string::npos);
    // A film that has the engine draw no world leaves the presenting thread to keep the headset's time, and to see it go.
    const std::string shown = body("bool Stereo::PresentPictures(");
    CHECK(draw.find("begun_.fetch_add(1);") < draw.find("headset_.Begin(") && shown.find("headset_.KeepsTime(unbegun_ < kFewUnbegun)") != std::string::npos);
    CHECK(shown.find("if (was && !up) pace_.Release();") != std::string::npos);
    CHECK(draw.find("if (up) pace_.Hold();\n    else pace_.Release();\n    if (up) return DrawInside(") != std::string::npos);
}

void TestPaths(const Build& b) {
    Engine e(b);
    const ue3::Calibration c = ue3::Calibrate(e.a, e.a.module);
    if (!c.layout) return;
    ue3::Reflection r(e.a, *c.layout);
    // Which local player a controller is: its Player's place in GamePlayers.
    CHECK_EQ(ue3::FindEngine(r), e.engine);
    CHECK_EQ(ue3::LocalPlayerOf(r, e.engine, e.controller, 4), 1);
    CHECK_EQ(ue3::LocalPlayerOf(r, e.engine, e.controller, 1), -1);
    CHECK_EQ(ue3::LocalPlayerOf(r, 0, e.controller, 4), ue3::kPlayerUnread);
    CHECK_EQ(ue3::LocalPlayerOf(r, e.engine, e.pawn, 4), ue3::kPlayerUnread);
    e.a.Put(e.controller + 0x2A0, e.localPlayers[0]);
    CHECK_EQ(ue3::LocalPlayerOf(r, e.engine, e.controller, 4), 0);
    e.a.Put(e.controller + 0x2A0, e.pawn);
    CHECK_EQ(ue3::LocalPlayerOf(r, e.engine, e.controller, 4), -1);
    e.a.Put<std::uintptr_t>(e.controller + 0x2A0, 0);
    CHECK_EQ(ue3::LocalPlayerOf(r, e.engine, e.controller, 4), ue3::kPlayerUnread);
    // An empty GamePlayers with room kept says nothing either.
    e.a.Put(e.controller + 0x2A0, e.localPlayers[0]);
    e.a.Put<std::int32_t>(e.engine + 0x80 + kPtr, 0);
    CHECK_EQ(ue3::LocalPlayerOf(r, e.engine, e.controller, 4), ue3::kPlayerUnread);
    e.a.Put<std::int32_t>(e.engine + 0x80 + kPtr, 2);
    std::string why;
    // Without the module's code map nothing is called.
    CHECK(!r.FindCallable(e.classes["Pawn"], "IsAliveAndWell", why));
    r.UseCode(e.a.module);
    CHECK_EQ(r.FindCallable(e.classes["Pawn"], "IsAliveAndWell", why), e.isAlive);
    CHECK(!r.FindCallable(e.classes["Pawn"], "IsCookedOut", why));
    CHECK(why.find("no code") != std::string::npos);
    int calls = 0;
    ue3::PathReader reader(r, [&](std::uintptr_t object, std::uintptr_t fn, std::uint8_t* params) {
        ++calls;
        CHECK_EQ(object, e.pawn);
        CHECK_EQ(fn, e.isAlive);
        params[0] = 1;
    });
    const auto read = [&](const char* text, std::string* why = nullptr, bool* missing = nullptr) {
        std::string w;
        const auto v = reader.Read(ue::ParsePath(text), e.controller, w, missing);
        if (why) *why = w;
        return v;
    };
    auto v = read("controller.Pawn.Health");
    CHECK(v && v->kind == ue::Value::Kind::Int && v->i == 75);
    v = read("controller.WorldInfo.bIsMenuLevel");
    CHECK(v && v->kind == ue::Value::Kind::Bool && v->i == 1);
    v = read("controller.WorldInfo.TimeDilation");
    CHECK(v && v->kind == ue::Value::Kind::Real && v->real == 0.5);
    v = read("controller.Pawn.Location.Y");
    CHECK(v && v->kind == ue::Value::Kind::Real && v->real == -12.5);
    v = read("controller.WorldInfo.StreamingLevels");
    CHECK(v && v->i == 3);
    v = read("controller.WorldInfo.Pauser");
    CHECK(v && v->kind == ue::Value::Kind::Object && !v->Truthy());
    // An array's element, by its index.
    v = read("controller.Pawn.Lamps[1]");
    CHECK(v && v->kind == ue::Value::Kind::Object && v->object == e.worldInfo);
    v = read("controller.Pawn.Lamps[1].TimeDilation");
    CHECK(v && v->kind == ue::Value::Kind::Real && v->real == 0.5);
    v = read("controller.Pawn.Lamps[0]");
    CHECK(v && v->kind == ue::Value::Kind::Object && !v->Truthy());
    CHECK(!read("controller.Pawn.Lamps[2]", &why));
    CHECK(why.find("has 2 elements") != std::string::npos);
    CHECK(!read("controller.Pawn.Health[0]", &why));
    CHECK(why.find("not an array") != std::string::npos);
    for (const char* bad : {"pawn.Lamps[x]", "pawn.Lamps[]", "pawn.Lamps[-1]", "pawn.Run()[0]"}) {
        bool threw = false;
        try {
            ue::ParsePath(bad);
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        CHECK(threw);
    }
    v = read("controller.{bogus|Pawn}.WorldInfo");
    CHECK(v && v->object == e.worldInfo);
    v = read("controller.Pawn.IsAliveAndWell()");
    CHECK(v && v->kind == ue::Value::Kind::Bool && v->i == 1);
    CHECK_EQ(calls, 1);
    // A cooked-out native is never called: it would jump to nothing.
    CHECK(!read("controller.Pawn.IsCookedOut()", &why));
    CHECK(why.find("no code") != std::string::npos);
    CHECK_EQ(calls, 1);
    // A bare root, as a class gate names one, reads as the object itself.
    v = reader.Read(ue::Path{"controller", "controller", false, {}}, e.controller, why);
    CHECK(v && v->kind == ue::Value::Kind::Object && v->object == e.controller);

    bool missing = false;
    CHECK(!read("controller.Pawn.Mana", &why, &missing) && missing);
    CHECK(!read("controller.WorldInfo.Pauser.Health", &why, &missing) && !missing);
    CHECK(why == "controller.WorldInfo.Pauser is null");
    CHECK(!read("controller.Pawn.Location", &why));

    bool refused = false;
    try {
        ue3::CheckPath(ue::ParsePath("<WorldInfo>.bIsMenuLevel"));
    } catch (const std::invalid_argument&) {
        refused = true;
    }
    CHECK(refused);
    refused = false;
    try {
        ue3::CheckPath(ue::ParsePath("pawn.[CameraComponent].FieldOfView"));
    } catch (const std::invalid_argument&) {
        refused = true;
    }
    CHECK(refused);

    // Writes go through the store and read back what was written.
    ue3::PathReader writer(
        r, [&](std::uintptr_t, std::uintptr_t, std::uint8_t*) { ++calls; },
        [&](std::uintptr_t at, const void* bytes, std::size_t size) {
            const auto* b = static_cast<const std::uint8_t*>(bytes);
            e.a.PutBytes(at, std::vector<std::uint8_t>(b, b + size));
        });
    const auto write = [&](const char* text, double value, std::string* why = nullptr) {
        std::string w;
        const auto v = writer.Write(ue::ParsePath(text), e.controller, value, w);
        if (why) *why = w;
        return v;
    };
    v = write("controller.Pawn.Location.Y", 3.25);
    CHECK(v && v->kind == ue::Value::Kind::Real && v->real == 3.25);
    v = read("controller.Pawn.Location.Y");
    CHECK(v && v->real == 3.25);
    v = write("controller.Pawn.Health", 40);
    CHECK(v && v->kind == ue::Value::Kind::Int && v->i == 40);
    CHECK(!write("controller.Pawn.Health", 1.5, &why) && why.find("whole 32-bit") != std::string::npos);
    CHECK(!write("controller.Pawn.Health", 3e9, &why));
    v = write("controller.Pawn.Stance", 255);
    CHECK(v && v->i == 255);
    CHECK(!write("controller.Pawn.Stance", 256, &why) && why.find("0 to 255") != std::string::npos);
    CHECK(!write("controller.Pawn.Stance", -1, &why));
    // A bool writes its own bit and leaves the word's others.
    std::uint32_t word = 0;
    e.a.Read(e.worldInfo + 0x208, &word, sizeof word);
    v = write("controller.WorldInfo.bIsMenuLevel", 0);
    CHECK(v && v->kind == ue::Value::Kind::Bool && v->i == 0);
    std::uint32_t after = 0;
    e.a.Read(e.worldInfo + 0x208, &after, sizeof after);
    CHECK_EQ(after, word & ~0x20u);
    v = write("controller.WorldInfo.bIsMenuLevel", 1);
    CHECK(v && v->i == 1);
    e.a.Read(e.worldInfo + 0x208, &after, sizeof after);
    CHECK_EQ(after, word | 0x20u);
    CHECK(!write("controller.Pawn.Location", 1, &why) && why.find("is not written") != std::string::npos);
    CHECK(!write("controller.Pawn.IsAliveAndWell()", 1, &why) && why.find("does not call") != std::string::npos);
    CHECK(!write("controller.Pawn.Lamps[1]", 1, &why) && why.find("is not written") != std::string::npos);
    CHECK(!writer.Write(ue::Path{"controller", "controller", false, {}}, e.controller, 1, why));
    CHECK_EQ(calls, 1);
}

// The frame's draw nests a Project call (script inside its GetPlayerViewPoint);
// the draw is still the draw once that returns.
void TestDrawScopeNests() {
    CHECK(!ue3::DrawScope::Drawing());
    {
        const ue3::DrawScope draw(true);
        CHECK(ue3::DrawScope::Drawing());
        {
            const ue3::DrawScope project(false);
            CHECK(!ue3::DrawScope::Drawing());
        }
        CHECK(ue3::DrawScope::Drawing());
    }
    CHECK(!ue3::DrawScope::Drawing());
}

#if defined(_WIN64)
// AActor::execTrace in the shapes FindLineCheck matches: a prologue that lays
// out the frame, the FCheckResult seeded as its constructor seeds it (Time 1.0
// and Item -1 past Normal), TRACE_World or the actors' flags chosen on a
// branch, and the line check's call with the loads of the hit out of its
// FCheckResult. The frame sizes and stack offsets are this test's own; the
// argument slots from +0x20 on are the x64 calling convention's.
struct TraceSite {
    const char* label;
    std::vector<std::uint8_t> prologue;
    std::vector<std::uint8_t> seed;
    std::vector<std::uint8_t> site;  // opens with mov rcx,[rip+GWorld]
    std::size_t call;                // where in `site` the E8 is
    std::size_t tail;                // arguments after the flags
    std::vector<std::uint64_t> values;  // the tail's constants, the extent's slot as ~0, a buffer as kBufferSlot | size
    std::size_t again = 0;           // where in `site` a second mov rcx,[rip+GWorld] is, 0 for none
};
constexpr std::uint64_t kBufferSlot = 1ull << 63;

// The frame addressed from rsp and rbp.
const TraceSite kRspAndRbpFrame{
    "a frame off rsp and rbp",
    {
        0x53,                                      // push rbx
        0x55,                                      // push rbp
        0x56,                                      // push rsi
        0x57,                                      // push rdi
        0x41, 0x56,                                // push r14
        0x48, 0x8D, 0x6C, 0x24, 0xD0,              // lea rbp, [rsp-30h]
        0x48, 0x81, 0xEC, 0x00, 0x01, 0x00, 0x00,  // sub rsp, 100h
        0x33, 0xDB,                                // xor ebx, ebx
    },
    {
        0xC7, 0x84, 0x24, 0x98, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x3F,  // mov dword [rsp+98h], 1.0f
        0xC7, 0x45, 0x24, 0x00, 0x00, 0x80, 0x3F,                          // mov dword [rbp+24h], 1.0f: End's Y, past the hit
        0x83, 0xC8, 0xFF,                                                  // or eax, -1
        0x89, 0x84, 0x24, 0x9C, 0x00, 0x00, 0x00,                          // mov [rsp+9Ch], eax
    },
    {
        0x48, 0x8B, 0x0D, 0x00, 0x00, 0x00, 0x00,  // mov rcx, [rip+GWorld]
        0x48, 0x8D, 0x44, 0x24, 0x60,              // lea rax, [rsp+60h]: the extent
        0x48, 0x89, 0x5C, 0x24, 0x38,              // mov [rsp+38h], rbx: a null
        0x48, 0x89, 0x44, 0x24, 0x30,              // mov [rsp+30h], rax
        0x48, 0x8D, 0x44, 0x24, 0x50,              // lea rax, [rsp+50h]: Start
        0x48, 0x89, 0x44, 0x24, 0x20,              // mov [rsp+20h], rax
        0x89, 0x7C, 0x24, 0x28,                    // mov [rsp+28h], edi: the flags
        0x4C, 0x8D, 0x4D, 0x20,                    // lea r9, [rbp+20h]: End
        0x48, 0x8D, 0x54, 0x24, 0x70,              // lea rdx, [rsp+70h]: the FCheckResult
        0xE8, 0x00, 0x00, 0x00, 0x00,              // call the line check
        0x8B, 0x84, 0x24, 0x80, 0x00, 0x00, 0x00,  // mov eax, [rsp+80h]: Location
        0x8B, 0x84, 0x24, 0x84, 0x00, 0x00, 0x00,  // mov eax, [rsp+84h]
        0x8B, 0x84, 0x24, 0x88, 0x00, 0x00, 0x00,  // mov eax, [rsp+88h]
        0x8B, 0x84, 0x24, 0x8C, 0x00, 0x00, 0x00,  // mov eax, [rsp+8Ch]: Normal
        0x8B, 0x84, 0x24, 0x90, 0x00, 0x00, 0x00,  // mov eax, [rsp+90h]
        0x8B, 0x84, 0x24, 0x94, 0x00, 0x00, 0x00,  // mov eax, [rsp+94h]
    },
    45,
    2,
    {~0ull, 0},
};

// The frame addressed from a copy of rsp taken at entry, with a byte constant
// among the arguments: the variant FindLineCheck also accepts, which Thief's
// build uses.
const TraceSite kCopiedRspFrame{
    "a frame off a copy of rsp",
    {
        0x48, 0x8B, 0xC4,                          // mov rax, rsp
        0x53,                                      // push rbx
        0x56,                                      // push rsi
        0x57,                                      // push rdi
        0x41, 0x55,                                // push r13
        0x55,                                      // push rbp
        0x48, 0x8D, 0x68, 0x98,                    // lea rbp, [rax-68h]
        0x48, 0x81, 0xEC, 0x40, 0x01, 0x00, 0x00,  // sub rsp, 140h
        0x33, 0xDB,                                // xor ebx, ebx
    },
    {
        0xC7, 0x45, 0xE8, 0x00, 0x00, 0x80, 0x3F,  // mov dword [rbp-18h], 1.0f
        0xC7, 0x45, 0xEC, 0xFF, 0xFF, 0xFF, 0xFF,  // mov dword [rbp-14h], -1
    },
    {
        0x48, 0x8B, 0x0D, 0x00, 0x00, 0x00, 0x00,  // mov rcx, [rip+GWorld]
        0xC6, 0x44, 0x24, 0x30, 0x01,              // mov byte [rsp+30h], 1
        0x48, 0x89, 0x5C, 0x24, 0x40,              // mov [rsp+40h], rbx: a null
        0x48, 0x89, 0x5C, 0x24, 0x48,              // mov [rsp+48h], rbx: a null
        0x48, 0x8D, 0x45, 0x90,                    // lea rax, [rbp-70h]: the extent
        0x48, 0x89, 0x44, 0x24, 0x38,              // mov [rsp+38h], rax
        0x48, 0x8D, 0x45, 0xA0,                    // lea rax, [rbp-60h]: Start
        0x48, 0x89, 0x44, 0x24, 0x20,              // mov [rsp+20h], rax
        0x89, 0x7C, 0x24, 0x28,                    // mov [rsp+28h], edi: the flags
        0x4C, 0x8D, 0x4D, 0xB0,                    // lea r9, [rbp-50h]: End
        0x48, 0x8D, 0x55, 0xC0,                    // lea rdx, [rbp-40h]: the FCheckResult
        0xE8, 0x00, 0x00, 0x00, 0x00,              // call the line check
        0x8B, 0x4D, 0xD0,                          // mov ecx, [rbp-30h]: Location
        0x8B, 0x4D, 0xD4,                          // mov ecx, [rbp-2Ch]
        0x8B, 0x4D, 0xD8,                          // mov ecx, [rbp-28h]
        0x8B, 0x4D, 0xDC,                          // mov ecx, [rbp-24h]: Normal
        0x8B, 0x4D, 0xE0,                          // mov ecx, [rbp-20h]
        0x8B, 0x4D, 0xE4,                          // mov ecx, [rbp-1Ch]
    },
    52,
    4,
    {0x01, ~0ull, 0, 0},
};

// A frame probed through __chkstk and addressed from rbp, a hit-list buffer
// after the extent and a null, and the hit loaded as a qword and a dword each,
// after a second call with GWorld that is handed the list: the variant
// FindLineCheck also accepts, which Borderlands GOTY Enhanced's build uses.
const TraceSite kProbedFrame{
    "a probed frame with a hit list",
    {
        0x53,                                            // push rbx
        0x55,                                            // push rbp
        0x56,                                            // push rsi
        0x41, 0x54,                                      // push r12
        0x48, 0x8D, 0xAC, 0x24, 0x00, 0xE1, 0xFF, 0xFF,  // lea rbp, [rsp-1F00h]
        0xB8, 0x08, 0x20, 0x00, 0x00,                    // mov eax, 2008h
        0xE8, 0x00, 0x00, 0x00, 0x00,                    // call __chkstk
        0x48, 0x2B, 0xE0,                                // sub rsp, rax
        0x33, 0xDB,                                      // xor ebx, ebx
    },
    {
        0xC7, 0x45, 0x78, 0x00, 0x00, 0x80, 0x3F,  // mov dword [rbp+78h], 1.0f
        0xC7, 0x45, 0x7C, 0xFF, 0xFF, 0xFF, 0xFF,  // mov dword [rbp+7Ch], -1
    },
    {
        0x48, 0x8B, 0x0D, 0x00, 0x00, 0x00, 0x00,  // mov rcx, [rip+GWorld]
        0x48, 0x8D, 0x44, 0x24, 0x50,              // lea rax, [rsp+50h]: the extent
        0x48, 0x89, 0x44, 0x24, 0x30,              // mov [rsp+30h], rax
        0x48, 0x89, 0x5C, 0x24, 0x38,              // mov [rsp+38h], rbx: a null
        0x48, 0x8D, 0x85, 0x00, 0x01, 0x00, 0x00,  // lea rax, [rbp+100h]: the hit list
        0x48, 0x89, 0x44, 0x24, 0x40,              // mov [rsp+40h], rax
        0x48, 0x8D, 0x44, 0x24, 0x60,              // lea rax, [rsp+60h]: Start
        0x48, 0x89, 0x44, 0x24, 0x20,              // mov [rsp+20h], rax
        0x89, 0x7C, 0x24, 0x28,                    // mov [rsp+28h], edi: the flags
        0x4C, 0x8D, 0x4D, 0x38,                    // lea r9, [rbp+38h]: End
        0x48, 0x8D, 0x55, 0x50,                    // lea rdx, [rbp+50h]: the FCheckResult
        0xE8, 0x00, 0x00, 0x00, 0x00,              // call the line check
        0x48, 0x8B, 0x0D, 0x00, 0x00, 0x00, 0x00,  // mov rcx, [rip+GWorld]
        0x48, 0x8D, 0x95, 0x00, 0x01, 0x00, 0x00,  // lea rdx, [rbp+100h]
        0xE8, 0x00, 0x00, 0x00, 0x00,              // call, with the list
        0xF3, 0x0F, 0x10, 0x4D, 0x78,              // movss xmm1, [rbp+78h]: the hit's time
        0xF2, 0x0F, 0x10, 0x45, 0x60,              // movsd xmm0, [rbp+60h]: Location.X and Y
        0x8B, 0x45, 0x68,                          // mov eax, [rbp+68h]
        0xF2, 0x0F, 0x10, 0x45, 0x6C,              // movsd xmm0, [rbp+6Ch]: Normal.X and Y
        0x8B, 0x45, 0x74,                          // mov eax, [rbp+74h]
    },
    56,
    3,
    // The buffer's room: rbp+100h is 0x1E20 below the return address.
    {~0ull, 0, kBufferSlot | 0x1E20},
    61,
};

struct PlantedTrace {
    std::uintptr_t lineCheck = 0, gWorld = 0;
};

// Time 1.0 and Item -1, past a Normal at +0x1C.
const std::vector<std::pair<std::int32_t, std::uint32_t>> kSeed = {{0x28, 0x3F800000u}, {0x2C, 0xFFFFFFFFu}};

// execTrace planted as `site` has it and registered under AActorexecTrace;
// `flags` is the constant it builds where it does not build 0x20BF.
PlantedTrace PlantTrace(Arena& a, const TraceSite& site, std::uint32_t flags, bool registered = true) {
    PlantedTrace p;
    p.lineCheck = a.Function({0x31, 0xC0,   // xor eax, eax
                              0xC3});       // ret
    p.gWorld = a.Data(8);
    std::vector<std::uint8_t> body = site.prologue;
    body.insert(body.end(), site.seed.begin(), site.seed.end());
    body.insert(body.end(), {0x85, 0xF6,                     // test esi, esi
                             0x74, 0x07,                     // je to the flags
                             0xBF, 0xBF, 0x20, 0x00, 0x00,   // mov edi, 20BFh
                             0xEB, 0x05,                     // jmp past the flags
                             0xBF, static_cast<std::uint8_t>(flags), static_cast<std::uint8_t>(flags >> 8),
                             static_cast<std::uint8_t>(flags >> 16), static_cast<std::uint8_t>(flags >> 24)});
    const std::size_t at = body.size();
    body.insert(body.end(), site.site.begin(), site.site.end());
    body.push_back(0xC3);
    const std::uintptr_t fn = a.Function(body);
    const auto rel = [](std::uintptr_t from, std::uintptr_t to) { return static_cast<std::int32_t>(to - from); };
    a.Put(fn + at + 3, rel(fn + at + 7, p.gWorld));
    if (site.again) a.Put(fn + at + site.again + 3, rel(fn + at + site.again + 7, p.gWorld));
    a.Put(fn + at + site.call + 1, rel(fn + at + site.call + 5, p.lineCheck));
    const std::uintptr_t name = a.Literal("AActorexecTrace", false);
    const std::uintptr_t entry = a.Data(16);
    a.Put(entry, name);
    a.Put(entry + 8, registered ? fn : std::uintptr_t{0});
    return p;
}

void TestLineCheck(const TraceSite& site) {
    std::printf("-- line check, %s\n", site.label);
    Arena a;
    const PlantedTrace p = PlantTrace(a, site, ue3::kTraceWorld);
    const ue3::LineCheckResult r = ue3::FindLineCheck(a, a.module, a);
    CHECK(r.found.has_value());
    if (!r.found) {
        std::printf("  %s\n", r.why.c_str());
        return;
    }
    CHECK_EQ(r.found->fn, p.lineCheck);
    CHECK_EQ(r.found->gWorld, p.gWorld);
    CHECK_EQ(r.found->location, 0x10);
    CHECK_EQ(r.found->normal, 0x1C);
    CHECK(r.found->seed == kSeed);
    CHECK_EQ(r.found->traceActors, 0x20BFu);
    CHECK_EQ(r.found->tail.size(), site.tail);
    for (std::size_t i = 0; i < r.found->tail.size() && i < site.values.size(); ++i) {
        const auto& arg = r.found->tail[i];
        if (site.values[i] == ~0ull) {
            CHECK(arg.kind == ue3::LineCheck::Arg::Kind::Extent);
        } else if (site.values[i] & kBufferSlot) {
            CHECK(arg.kind == ue3::LineCheck::Arg::Kind::Buffer);
            CHECK_EQ(arg.value, site.values[i] & ~kBufferSlot);
        } else {
            CHECK(arg.kind == ue3::LineCheck::Arg::Kind::Value);
            CHECK_EQ(arg.value, site.values[i]);
        }
    }
}

// An execTrace that leaves the trace to a helper, AActor::Trace, which it
// calls from a part of its code apart from its entry's and which passes End,
// Start and the extent on from its own arguments: the variant FindLineCheck
// also accepts, which Mass Effect Legendary Edition's build uses. The helper
// here is in the shape FindLineCheck matches: it builds TRACE_World, takes End
// in r9 and Start and the extent off the stack, and loads the hit as a qword
// and a dword each. Its frame size and the FCheckResult's place are this
// test's own.
void TestForwardedLineCheck() {
    std::printf("-- line check, a trace helper called from execTrace's cold part\n");
    const std::vector<std::uint8_t> helperBody = {
        0x53,                                      // push rbx
        0x56,                                      // push rsi
        0x57,                                      // push rdi
        0x55,                                      // push rbp
        0x48, 0x8B, 0xEC,                          // mov rbp, rsp
        0x48, 0x81, 0xEC, 0xB8, 0x00, 0x00, 0x00,  // sub rsp, 0B8h
        0xF3, 0x0F, 0x10, 0x05, 0x00, 0x00, 0x00, 0x00,  // movss xmm0, [rip+1.0f]
        0xF3, 0x0F, 0x11, 0x45, 0xB8,              // movss [rbp-48h], xmm0: Time
        0xC7, 0x45, 0xBC, 0xFF, 0xFF, 0xFF, 0xFF,  // mov dword [rbp-44h], -1: Item
        0x49, 0x8B, 0xD9,                          // mov rbx, r9: End
        0xBA, 0x86, 0x20, 0x00, 0x00,              // mov edx, 2086h: TRACE_World
        0x89, 0x54, 0x24, 0x28,                    // mov [rsp+28h], edx
        0x48, 0x8B, 0x45, 0x48,                    // mov rax, [rbp+48h]: Start, the fifth argument
        0x48, 0x89, 0x44, 0x24, 0x20,              // mov [rsp+20h], rax
        0x48, 0x8B, 0x45, 0x50,                    // mov rax, [rbp+50h]: the extent, the sixth
        0x48, 0x89, 0x44, 0x24, 0x30,              // mov [rsp+30h], rax
        0x33, 0xC0,                                // xor eax, eax
        0x48, 0x89, 0x44, 0x24, 0x38,              // mov [rsp+38h], rax: a null
        0x4C, 0x8B, 0xCB,                          // mov r9, rbx
        0x48, 0x8D, 0x55, 0x90,                    // lea rdx, [rbp-70h]: the FCheckResult
        0x48, 0x8B, 0x0D, 0x00, 0x00, 0x00, 0x00,  // mov rcx, [rip+GWorld]
        0xE8, 0x00, 0x00, 0x00, 0x00,              // call the line check
        0xF2, 0x0F, 0x10, 0x45, 0xA0,              // movsd xmm0, [rbp-60h]: Location.X and Y
        0x8B, 0x45, 0xA8,                          // mov eax, [rbp-58h]
        0xF2, 0x0F, 0x10, 0x45, 0xAC,              // movsd xmm0, [rbp-54h]: Normal.X and Y
        0x8B, 0x45, 0xB4,                          // mov eax, [rbp-4Ch]
        0xC3,                                      // ret
    };
    constexpr std::size_t kOne = 14, kGWorldLoad = 78, kLineCheckCall = 85;
    const auto rel = [](std::uintptr_t from, std::uintptr_t to) { return static_cast<std::int32_t>(to - from); };
    // execTrace calling `helpers` copies of the helper from its cold part.
    // With `actors`, the cold part picks the flags the way execTrace does.
    const auto plant = [&](Arena& a, int helpers, bool actors = false) {
        PlantedTrace p;
        p.lineCheck = a.Function({0x31, 0xC0,   // xor eax, eax
                                  0xC3});       // ret
        p.gWorld = a.Data(8);
        const std::uintptr_t one = a.Data(8);
        a.Put(one, 1.0f);
        const std::uintptr_t execTrace = a.Function({0x48, 0x83, 0xEC, 0x28,   // sub rsp, 28h
                                                     0x48, 0x83, 0xC4, 0x28,   // add rsp, 28h
                                                     0xC3});                   // ret
        std::vector<std::uintptr_t> planted;
        std::vector<std::uint8_t> cold = {0x48, 0x83, 0xEC, 0x28};  // sub rsp, 28h
        for (int n = 0; n < helpers; ++n) {
            const std::uintptr_t helper = a.Function(helperBody);
            a.Put(helper + kOne + 4, rel(helper + kOne + 8, one));
            a.Put(helper + kGWorldLoad + 3, rel(helper + kGWorldLoad + 7, p.gWorld));
            a.Put(helper + kLineCheckCall + 1, rel(helper + kLineCheckCall + 5, p.lineCheck));
            planted.push_back(helper);
            cold.insert(cold.end(), {0xE8, 0, 0, 0, 0});  // call the helper
        }
        if (actors)
            cold.insert(cold.end(), {0x85, 0xF6,                          // test esi, esi
                                     0x74, 0x07,                          // je +7
                                     0xBF, 0xBF, 0x20, 0x00, 0x00,        // mov edi, 20BFh
                                     0xEB, 0x05,                          // jmp +5
                                     0xBF, 0x86, 0x20, 0x00, 0x00});      // mov edi, 2086h
        cold.insert(cold.end(), {0x48, 0x83, 0xC4, 0x28,   // add rsp, 28h
                                 0xC3});                   // ret
        const std::uintptr_t part = a.Chained(execTrace, cold);
        for (std::size_t n = 0; n < planted.size(); ++n) {
            const std::uintptr_t call = part + 4 + 5 * n;
            a.Put(call + 1, rel(call + 5, planted[n]));
        }
        const std::uintptr_t entry = a.Data(16);
        a.Put(entry, a.Literal("AActorexecTrace", false));
        a.Put(entry + 8, execTrace);
        return p;
    };
    {
        Arena a;
        const PlantedTrace p = plant(a, 1);
        const ue3::LineCheckResult r = ue3::FindLineCheck(a, a.module, a);
        CHECK(r.found.has_value());
        if (!r.found) {
            std::printf("  %s\n", r.why.c_str());
        } else {
            CHECK_EQ(r.found->fn, p.lineCheck);
            CHECK_EQ(r.found->gWorld, p.gWorld);
            CHECK_EQ(r.found->location, 0x10);
            CHECK_EQ(r.found->normal, 0x1C);
            CHECK(r.found->seed == kSeed);
            // The helper builds TRACE_World alone.
            CHECK(r.found->traceActors == 0 && !r.found->actorsWhy.empty());
            CHECK_EQ(r.found->tail.size(), std::size_t{2});
            if (r.found->tail.size() == 2) {
                CHECK(r.found->tail[0].kind == ue3::LineCheck::Arg::Kind::Extent);
                CHECK(r.found->tail[1].kind == ue3::LineCheck::Arg::Kind::Value);
                CHECK_EQ(r.found->tail[1].value, 0u);
            }
        }
    }
    {
        // execTrace picks the actors' flags itself and hands them on.
        Arena a;
        plant(a, 1, true);
        const ue3::LineCheckResult r = ue3::FindLineCheck(a, a.module, a);
        CHECK(r.found && r.found->traceActors == 0x20BFu && r.found->actorsWhy.empty());
    }
    {
        Arena a;
        plant(a, 2);
        const ue3::LineCheckResult r = ue3::FindLineCheck(a, a.module, a);
        CHECK(!r.found && !r.retry && r.why.find("calls 2 functions") != std::string::npos);
    }
    {
        Arena a;
        plant(a, 0);
        const ue3::LineCheckResult r = ue3::FindLineCheck(a, a.module, a);
        CHECK(!r.found && !r.retry && r.why.find("nor does any function it calls") != std::string::npos);
    }
}

void TestLineCheckRefusals() {
    std::printf("-- line check refusals\n");
    {
        Arena a;
        PlantTrace(a, kRspAndRbpFrame, 0x20BF);
        const auto r = ue3::FindLineCheck(a, a.module, a);
        CHECK(!r.found && !r.retry && r.why.find("TRACE_World") != std::string::npos);
    }
    {
        Arena a;
        PlantTrace(a, kCopiedRspFrame, ue3::kTraceWorld, false);
        const auto r = ue3::FindLineCheck(a, a.module, a);
        CHECK(!r.found && r.retry);
    }
    {
        Arena a;
        const auto r = ue3::FindLineCheck(a, a.module, a);
        CHECK(!r.found && !r.retry);
    }
    {
        // No Time seeded, the hit's 1.0 store left out: the line check is
        // still used, with the Item the or seeds and why the seed is short.
        TraceSite unseeded = kCopiedRspFrame;
        unseeded.seed = {0x83, 0x4D, 0xEC, 0xFF};  // or dword [rbp-14h], -1
        Arena a;
        PlantTrace(a, unseeded, ue3::kTraceWorld);
        const auto r = ue3::FindLineCheck(a, a.module, a);
        CHECK(r.found.has_value());
        if (r.found) {
            const std::vector<std::pair<std::int32_t, std::uint32_t>> item = {{0x2C, 0xFFFFFFFFu}};
            CHECK(r.found->seed == item);
            CHECK(r.found->seedWhy.find("not the one Time") != std::string::npos);
        }
    }
    {
        // A second extent where the frame passes its null light.
        TraceSite twoExtents = kRspAndRbpFrame;
        const std::vector<std::uint8_t> nullLight = {0x48, 0x89, 0x5C, 0x24, 0x38};   // mov [rsp+38h], rbx
        const std::vector<std::uint8_t> stackLight = {0x48, 0x89, 0x44, 0x24, 0x38};  // mov [rsp+38h], rax
        auto it = std::search(twoExtents.site.begin(), twoExtents.site.end(), nullLight.begin(), nullLight.end());
        std::copy(stackLight.begin(), stackLight.end(), it);
        Arena a;
        PlantTrace(a, twoExtents, ue3::kTraceWorld);
        const auto r = ue3::FindLineCheck(a, a.module, a);
        CHECK(!r.found && !r.retry);
    }
}
#endif

void TestLeanGeometry() {
    std::printf("-- lean geometry\n");
    CHECK(std::fabs(ue3lean::TraceLength(30.0f, 15.0f) - 105.0f) < 1e-4f);
    // Head on, the eye stops the stand-off short of the hit.
    CHECK(std::fabs(ue3lean::ContactDistance(40.0f, 1.0f, 15.0f) - 25.0f) < 1e-4f);
    // At 60 degrees it stops twice as far back along the lean, so it is still
    // 15 off the wall along the wall's normal.
    CHECK(std::fabs(ue3lean::ContactDistance(40.0f, 0.5f, 15.0f) - 10.0f) < 1e-4f);
    // Glancing hits are floored at a cosine of 0.2, and a normal longer than
    // unit length cannot bring the eye closer than head on.
    CHECK(std::fabs(ue3lean::ContactDistance(100.0f, 0.05f, 15.0f) - 25.0f) < 1e-4f);
    CHECK(std::fabs(ue3lean::ContactDistance(40.0f, 3.0f, 15.0f) - 25.0f) < 1e-4f);
    // Closer than the stand-off leaves no room at all.
    CHECK(ue3lean::ContactDistance(10.0f, 1.0f, 15.0f) == 0.0f);
}

bool Near(double a, double b, double eps = 1e-6) { return std::fabs(a - b) < eps; }

// A crosshair at (x, y) on Blue Estate's 1280x720 screen, put on a view `drawn`
// from `drawnEye` when the clean view faces `clean` from `cleanEye`, with the
// shot reaching `distance` along its aim (none for nothing in reach).
struct Mark {
    double x, y;
    bool placed;
};
// Blue Estate's 90 degree view, letterboxed to 16:9.
constexpr double kTanH = 1.0, kTanV = 0.5625;

Mark Moved(const Rot& clean, const Rot& drawn, double x, double y, const Vec3& cleanEye = {},
           const Vec3& drawnEye = {}, std::optional<double> distance = std::nullopt) {
    const Vec3 dir = ue3reticle::Direction(clean, ue3reticle::NdcOf(x, y, 1280, 720), kTanH, kTanV);
    const auto n =
        ue3reticle::ProjectPoint(ue3reticle::AimFromEye(cleanEye, dir, distance, drawnEye), drawn, kTanH, kTanV);
    Mark m{0, 0, n.has_value()};
    if (n) ue3reticle::PixelsOf(*n, 1280, 720, m.x, m.y);
    return m;
}

void TestReticlePlacement() {
    std::printf("-- UE3 reticle placement\n");
    // Blue Estate's own turn of a cursor into a shot: forward + x tanH right
    // - y tanH 0.5625 up with y down, so the bottom right corner aims right
    // and down.
    const Vec3 corner = ue3reticle::Direction({}, {1, -1}, kTanH, kTanV);
    CHECK(Near(corner.y / corner.x, 1.0) && Near(corner.z / corner.x, -0.5625));

    // No pose: every mark stays where the game put it.
    for (const auto& [x, y] : {std::pair{640.0, 360.0}, std::pair{100.0, 650.0}, std::pair{1200.0, 30.0}}) {
        const Rot view{-12, 47, 3};
        const Mark m = Moved(view, view, x, y);
        CHECK(m.placed && Near(m.x, x, 1e-6) && Near(m.y, y, 1e-6));
    }
    // The head turns right 10 degrees: what the cursor is on slides left by
    // tan(10) of the half width, and nothing moves up or down.
    {
        const Mark m = Moved({}, {0, 10, 0}, 640, 360);
        CHECK(m.placed && Near(m.x, 640 - std::tan(10 * 3.14159265358979323846 / 180) * 640, 1e-6) && Near(m.y, 360));
    }
    // Pure roll keeps the centre at the centre and turns an off-centre mark
    // about it.
    {
        const Mark c = Moved({}, {0, 0, 20}, 640, 360);
        CHECK(c.placed && Near(c.x, 640) && Near(c.y, 360));
        // Rolled right (positive roll), a mark right of centre turns up the screen.
        const Mark m = Moved({}, {0, 0, 20}, 960, 360);
        CHECK(m.placed && m.y < 359 && m.x < 960);
        CHECK(Near(std::hypot(m.x - 640, m.y - 360), 320, 1e-6));
    }
    // Pure pitch up moves the centre straight down.
    {
        const Mark m = Moved({}, {10, 0, 0}, 640, 360);
        CHECK(m.placed && Near(m.x, 640) && m.y > 360);
    }
    // Looking straight down, a world yaw of the head spins the view about the
    // aim and the centre stays put.
    {
        const Mark m = Moved({-90, 30, 0}, {-90, 50, 0}, 640, 360);
        CHECK(m.placed && Near(m.x, 640, 1e-3) && Near(m.y, 360, 1e-3));
    }
    // A lean of 30 cm left, the cursor on something 2 m ahead: the mark moves
    // right by the parallax, lean / distance of the half width.
    {
        const Vec3 eye{512, -2048, 96};
        const Mark m = Moved({}, {}, 640, 360, eye, {eye.x, eye.y - 30, eye.z}, 200);
        CHECK(m.placed && Near(m.x, 640 + 30.0 / 200 * 640, 1e-6) && Near(m.y, 360));
        // Nothing in reach is a point at infinity: no parallax.
        const Mark endless = Moved({}, {}, 640, 360, eye, {eye.x, eye.y - 30, eye.z});
        CHECK(endless.placed && Near(endless.x, 640) && Near(endless.y, 360));
        // Off centre at (1100, 600) the shot runs along (1, 0.71875, -0.375):
        // 200 along it is 200 / |that| ahead, and the 30 cm moves the mark by
        // 30 over that across the half width. Up and down it stays put.
        const double ahead = 200 / std::sqrt(1 + 0.71875 * 0.71875 + 0.375 * 0.375);
        const Mark off = Moved({}, {}, 1100, 600, eye, {eye.x, eye.y - 30, eye.z}, 200);
        CHECK(off.placed && Near(off.x, 640 * (1 + 0.71875 + 30 / ahead), 1e-6) && Near(off.y, 600, 1e-6));
    }
    // Pixels and device coordinates: the top left corner is (-1, 1).
    {
        const ue3reticle::Ndc n = ue3reticle::NdcOf(0, 0, 1280, 720);
        CHECK(Near(n.x, -1) && Near(n.y, 1));
        double x = 0, y = 0;
        ue3reticle::PixelsOf({0.5, -0.5}, 1280, 720, x, y);
        CHECK(Near(x, 960) && Near(y, 540));
    }
    // Behind or beside the drawn view there is no place for it.
    {
        Mark behind = Moved({}, {0, 180, 0}, 640, 360);
        CHECK(!behind.placed);
        behind = Moved({}, {0, 89, 0}, 640, 360);
        CHECK(!behind.placed);
    }
    // What a draw event or a crosshair position is taken on.
    {
        const ue::Path draw = ue3::Holder(ue::ParsePath("controller.myHUD.PostRender()"));
        CHECK(draw.text == "controller.myHUD" && draw.root == "controller" && draw.segments.size() == 1);
        const ue::Path pos = ue3::Holder(ue::ParsePath("controller.m_pGUICrossHair.m_vPos"));
        CHECK(pos.text == "controller.m_pGUICrossHair" && pos.segments.size() == 1);
        CHECK(ue3::Holder(ue::ParsePath("controller.myHUD")).text == "controller");
        CHECK(ue3::Holder(ue::ParsePath("controller.{myHUD|m_pHUD}.bShow")).text == "controller.{myHUD|m_pHUD}");
        CHECK(ue3::Holder(ue::ParsePath("controller.GetHUD(Out).Draw()")).text == "controller.GetHUD(Out)");
    }
}

// The screens the owner's crosshair and gun are checked at: a picture that
// fills 16:9, 21:9 and 32:9, and a 16:9 picture between bars on a 32:9 screen
// (Arkham City's). The world is drawn at a vertical half-tangent of 0.6, its
// horizontal one the picture's shape times that.
struct Shape {
    const char* name;
    ::cameraunlock::rendering::DrawnPicture picture;
    double tanH, tanV;
};
std::vector<Shape> ScreenShapes() {
    const auto full = [](const char* name, double w, double h) {
        return Shape{name, ::cameraunlock::rendering::FullPicture(w, h), 0.6 * w / h, 0.6};
    };
    std::vector<Shape> out = {full("1920x1080", 1920, 1080), full("3440x1440", 3440, 1440),
                              full("5120x1440", 5120, 1440)};
    out.push_back({"5120x1440 with a 16:9 picture", {5120, 1440, {1280, 0, 2560, 1440}}, 0.6 * 16 / 9, 0.6});
    return out;
}

// Head turns off the clean aim: yaw 20 either way, pitch 10 either way, and both.
const std::pair<double, double> kHeadTurns[] = {{20, 0}, {-20, 0}, {0, 10}, {0, -10}, {20, 10}, {-20, -10}};

// Where a world point lands in the back buffer for an eye with pose `view`
// (UE's rotator, degrees) through a pinhole of half-tangents tanH by tanV
// spanning `picture`, worked from the rotator's quaternion rather than the
// backend's basis. Empty when behind the eye.
std::optional<::cameraunlock::rendering::PixelPoint> Pinhole(const Vec3& point, const Vec3& eye, const Rot& view,
                                                             const ::cameraunlock::rendering::DrawnPicture& picture,
                                                             double tanH, double tanV) {
    namespace cu = ::cameraunlock::unreal;
    const cu::FQuat4d q = cu::QuatFromEulerDeg(view.pitch, view.yaw, view.roll);
    const cu::FVector f = cu::QuatRotateVec(q, {1, 0, 0}), r = cu::QuatRotateVec(q, {0, 1, 0}),
                      u = cu::QuatRotateVec(q, {0, 0, 1});
    const double d[3] = {point.x - eye.x, point.y - eye.y, point.z - eye.z};
    const double z = d[0] * f.X + d[1] * f.Y + d[2] * f.Z;
    if (!(z > 0)) return std::nullopt;
    const double x = (d[0] * r.X + d[1] * r.Y + d[2] * r.Z) / z, y = (d[0] * u.X + d[1] * u.Y + d[2] * u.Z) / z;
    const auto& p = picture.picture;
    return ::cameraunlock::rendering::PixelPoint{p.x + p.width * (0.5 + 0.5 * x / tanH),
                                                 p.y + p.height * (0.5 - 0.5 * y / tanV)};
}

// The clean aim's point: `distance` down the clean view's forward, or far
// enough that a lean makes no difference to a pixel.
Vec3 CleanAimPoint(const Vec3& eye, const Rot& clean, std::optional<double> distance) {
    namespace cu = ::cameraunlock::unreal;
    const cu::FVector f = cu::QuatRotateVec(cu::QuatFromEulerDeg(clean.pitch, clean.yaw, clean.roll), {1, 0, 0});
    const double k = distance.value_or(1e9);
    return {eye.x + f.X * k, eye.y + f.Y * k, eye.z + f.Z * k};
}

void TestCrosshairAtEveryShape() {
    std::printf("-- UE3 crosshair at 16:9, 21:9 and 32:9, with and without bars\n");
    namespace rendering = ::cameraunlock::rendering;
    const Rot clean{5, 30, 0};
    const Vec3 cleanEye{100, -200, 300};
    int worstOld = 0;
    for (const Shape& s : ScreenShapes()) {
        const bool barred = s.picture.picture.width != s.picture.backBufferWidth;
        for (const auto& [yaw, pitch] : kHeadTurns) {
            const Rot drawn{clean.pitch + pitch, clean.yaw + yaw, clean.roll};
            // Turned only, and turned with a 10 unit lean left onto a wall 500 out.
            const Vec3 leaned{cleanEye.x + 10 * std::sin(30 * 3.14159265358979323846 / 180),
                              cleanEye.y - 10 * std::cos(30 * 3.14159265358979323846 / 180), cleanEye.z};
            for (const auto& [eye, distance] :
                 {std::pair<Vec3, std::optional<double>>{cleanEye, std::nullopt}, {leaned, 500.0}}) {
                const auto want = Pinhole(CleanAimPoint(cleanEye, clean, distance), eye, drawn, s.picture, s.tanH, s.tanV);
                CHECK(want.has_value());
                if (!want) continue;
                const auto placed = [&](double x, double y, const rendering::DrawnPicture& picture,
                                        const rendering::HudSpace& hud) {
                    const Vec3 dir = ue3reticle::ShotThrough(x, y, clean, picture, hud, s.tanH, s.tanV);
                    const auto at = ue3reticle::ShotOnPicture(cleanEye, dir, distance, eye, drawn, s.tanH, s.tanV);
                    CHECK(at.has_value());
                    if (at) ue3reticle::HudOfNdc(*at, picture, hud, x, y);
                    return std::pair{x, y};
                };
                const auto off = [&](double x, double y) { return std::hypot(x - want->x, y - want->y); };
                // A HUD canvas, resting at its middle: it lies over the picture, so its
                // units are the picture's (1280x720 Blue Estate, the canvas's own size).
                for (const auto& [cw, ch] : {std::pair{1280.0, 720.0}, std::pair{s.picture.picture.width,
                                                                                s.picture.picture.height}}) {
                    const auto [x, y] = placed(cw / 2, ch / 2, ue3reticle::CanvasPicture(cw, ch),
                                               ue3reticle::CanvasSpace(cw, ch));
                    const auto& p = s.picture.picture;
                    CHECK(off(p.x + x / cw * p.width, p.y + y / ch * p.height) < 0.5);
                }
                // Fractions of the whole screen from its middle, resting at 0, 0 (Arkham City's).
                {
                    const auto [x, y] = placed(0, 0, s.picture, ue3reticle::ScreenFractions());
                    CHECK(off((0.5 + x) * s.picture.backBufferWidth, (0.5 + y) * s.picture.backBufferHeight) < 0.5);
                    // The old reading took them as fractions of the picture.
                    const auto aim = ue3reticle::ShotOnPicture(
                        cleanEye, ue3reticle::RotatorBasis(clean).forward, distance, eye, drawn, s.tanH, s.tanV);
                    if (aim) {
                        const double oldPx = (0.5 + aim->x / 2) * s.picture.backBufferWidth;
                        const double oldPy = (0.5 - aim->y / 2) * s.picture.backBufferHeight;
                        // With bars at the sides only a turn across them shows it.
                        if (barred && yaw != 0) {
                            CHECK(off(oldPx, oldPy) > 50);
                            worstOld = std::max(worstOld, static_cast<int>(off(oldPx, oldPy)));
                        } else if (!barred) {
                            CHECK(off(oldPx, oldPy) < 0.5);
                        }
                    }
                }
                // A Scaleform movie over the whole screen whose visible stage is
                // that screen at one stage unit a pixel, its clip at the middle
                // (Colonial Marines', Mass Effect 3's), with no lens.
                {
                    const double sw = s.picture.backBufferWidth, sh = s.picture.backBufferHeight;
                    const auto aim = ue3reticle::ShotOnPicture(
                        cleanEye, ue3reticle::RotatorBasis(clean).forward, distance, eye, drawn, s.tanH, s.tanV);
                    CHECK(aim.has_value());
                    if (!aim) continue;
                    const auto shift = ue3reticle::StageShift(*aim, s.picture, sw, sh, std::nullopt);
                    CHECK(shift && off(sw / 2 + shift->x, sh / 2 + shift->y) < 0.5);
                    // The old reading put picture fractions on the stage.
                    const double oldX = sw / 2 + aim->x * sw / 2, oldY = sh / 2 - aim->y * sh / 2;
                    if (!barred) CHECK(off(oldX, oldY) < 0.5);
                    else if (yaw != 0) CHECK(off(oldX, oldY) > 50);
                    // Markers on that stage are mapped through the picture's part of
                    // it, which puts the aim where the crosshair goes.
                    const ue3reticle::StageFrame whole{{sw / 2, sh / 2}, {sw / 2, sh / 2}};
                    double mx = 0, my = 0;
                    ue3reticle::StageOfNdc(ue3reticle::PictureOnStage(whole, s.picture), *aim, mx, my);
                    CHECK(off(mx, my) < 0.5);
                    // A flat lens is the same as none.
                    const ue3reticle::Lens flat{{{1, 0, 0}, {1, 0, 0}}};
                    const auto lensed = ue3reticle::StageShift(*aim, s.picture, sw, sh, flat);
                    CHECK(lensed && Near(lensed->x, shift->x, 1e-6) && Near(lensed->y, shift->y, 1e-6));
                    // Thief's: a 1280x720 stage drawn in a 16:9 box centred on the screen,
                    // its clip at the stage's middle.
                    const double box = std::min(sw / 1280, sh / 720);
                    const auto fitted =
                        ue3reticle::StageShift(*aim, s.picture, 1280, 720, std::nullopt, s.tanH / s.tanV);
                    CHECK(fitted && off(sw / 2 + fitted->x * box, sh / 2 + fitted->y * box) < 0.5);
                    // Taking that stage for the whole screen left the crosshair short of
                    // the shot on any screen wider than 16:9.
                    const auto whole720 = ue3reticle::StageShift(*aim, s.picture, 1280, 720, std::nullopt);
                    if (whole720 && yaw != 0 && sw / sh > 2)
                        CHECK(off(sw / 2 + whole720->x * box, sh / 2 + whole720->y * box) > 50);
                }
                // Mass Effect 1's native reticle: a 1280x720 stage the game fits whole
                // into the view's shape, resting at its middle. With bars the pose is
                // held instead (TestHolds).
                if (!barred) {
                    const auto fitted = ue3reticle::FittedStageSpace(1280, 720, s.tanH, s.tanV);
                    const auto [x, y] = placed(640, 360, fitted.picture, fitted.movie);
                    const double sw = s.picture.backBufferWidth, sh = s.picture.backBufferHeight;
                    const double k = std::min(sw / 1280, sh / 720);
                    CHECK(off((sw - 1280 * k) / 2 + x * k, (sh - 720 * k) / 2 + y * k) < 0.5);
                }
            }
        }
        // Centred, every HUD puts the crosshair back where it rests.
        const Vec3 dir = ue3reticle::ShotThrough(0, 0, clean, s.picture, ue3reticle::ScreenFractions(), s.tanH, s.tanV);
        const auto at = ue3reticle::ShotOnPicture(cleanEye, dir, std::nullopt, cleanEye, clean, s.tanH, s.tanV);
        double x = 1, y = 1;
        if (at) ue3reticle::HudOfNdc(*at, s.picture, ue3reticle::ScreenFractions(), x, y);
        CHECK(at && Near(x, 0, 1e-9) && Near(y, 0, 1e-9));
    }
    std::printf("   the old reading missed by up to %d px at 32:9 with bars\n", worstOld);
}

// Mirror's Edge's views are smaller than what is looked through, and VR ended whenever one lay last in its memory.
void TestReadStart() {
    constexpr std::size_t kPage = 0x1000;
    auto* const pages = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, 2 * kPage, MEM_RESERVE, PAGE_NOACCESS));
    CHECK(VirtualAlloc(pages, kPage, MEM_COMMIT, PAGE_READWRITE) != nullptr);
    std::memset(pages, 7, kPage);
    const cameraunlock::memory::ProcessMemory mem;
    std::array<std::uint8_t, 0x400> out;
    const auto read = [&](std::size_t offset) {
        out.fill(9);
        return ue3reticle::ReadStart(mem, reinterpret_cast<std::uintptr_t>(pages) + offset, out);
    };
    CHECK(read(0) == 0x400 && out[0x3ff] == 7);
    CHECK(read(kPage - 0x400) == 0x400 && out[0x3ff] == 7);
    CHECK(read(kPage - 0x380) == 0x380 && out[0x37f] == 7 && out[0x380] == 0 && out[0x3ff] == 0);
    CHECK(read(kPage) == 0 && out[0] == 0);
    VirtualFree(pages, 0, MEM_RELEASE);
}

// What Mirror's Edge's last step remembers of the view it drew before, found by that step's code and kept for each eye.
void TestSpeedBlur() {
    std::printf("-- UE3 speed blur of both eyes\n");
    // The code as the game has it: movss xmm1..3, [esi+1D0h..], subss xmm1..3, [kept].
    std::vector<std::uint8_t> code(0x20000, 0x90);
    alignas(8) std::array<float, 16> data{};
    const auto base = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(data.data()));
    const auto put = [&](std::size_t at, std::uint32_t place, std::uint32_t kept, std::uint8_t reads = 0x8E) {
        for (std::uint32_t i = 0; i < 6; ++i) {
            std::uint8_t* const p = code.data() + at + i * 8;
            p[0] = 0xF3, p[1] = 0x0F, p[2] = i < 3 ? 0x10 : 0x5C;
            p[3] = static_cast<std::uint8_t>((i < 3 ? reads : 0x0D) + 8 * (i % 3));
            const std::uint32_t of = (i < 3 ? place : kept) + 4 * (i % 3);
            std::memcpy(p + 4, &of, 4);
        }
    };
    const cameraunlock::memory::ProcessMemory mem;
    cameraunlock::memory::ModuleMap module;
    const auto begin = reinterpret_cast<std::uintptr_t>(code.data());
    module.code = {{begin, begin + code.size()}};
    module.writable = {{base, base + sizeof data}};
    const auto find = [&] { return ue3::FindSpeedBlur(mem, module); };
    CHECK(find().empty());
    put(0x10000 - 20, 0x1D0, base + 6 * 4);  // over the end of what is read in one go
    CHECK((find() == std::vector<std::uintptr_t>{base + 2 * 4}));
    put(0x18000, 0x1D0, base + 6 * 4);  // the same one twice is one
    CHECK(find().size() == 1);
    put(0x18000, 0x1D0, base + 8 * 4);
    CHECK(find().size() == 2);
    // Not all of it in the game's data, no three numbers in a row, and no view that a register points to.
    put(0x18000, 0x1D0, base + 13 * 4);
    CHECK(find().size() == 1);
    put(0x18000, 0x1D0, base + 8 * 4);
    code[0x18000 + 8 + 4] ^= 4;
    CHECK(find().size() == 1);
    put(0x18000, 0x1D0, base + 8 * 4, 0x0D);
    CHECK(find().size() == 1);

    ue3::SpeedBlur kept{1, 1, 1, 1, 100, 0, 0, 1};
    ue3::SpeedBlurOfEyes eyes(&kept);
    // The step for one view: how far that lies from the last one, which it remembers.
    const auto step = [&](float place) { return place - std::exchange(kept[4], place); };
    CHECK(step(110) == 10);
    eyes.FrameDone();
    // The right eye has no view before the first: it goes on from the left one's.
    CHECK(step(120) == 10);
    eyes.LeftDone();
    CHECK(step(126) == 6);
    eyes.FrameDone();
    for (float at = 130; at < 160; at += 10) {
        CHECK(step(at) == 10);
        eyes.LeftDone();
        CHECK(step(at + 6) == 10);
        eyes.FrameDone();
    }
    // Flat for a while: the right eye does not come back to where it was then.
    for (float at = 160; at < 200; at += 10) {
        CHECK(step(at) == 10);
        eyes.FrameDone();
    }
    CHECK(step(200) == 10);
    eyes.LeftDone();
    CHECK(step(206) == 6);
    eyes.FrameDone();
    CHECK(step(210) == 10);
}

void TestViewRect() {
    std::printf("-- UE3 FSceneView rectangle\n");
    const double tanV = 0.6, tanH = 0.6 * 16 / 9;
    std::vector<std::uint8_t> view(0x200, 0);
    const auto put = [&](std::size_t at, std::initializer_list<float> v) {
        std::size_t i = 0;
        for (float f : v) std::memcpy(view.data() + at + 4 * i++, &f, 4);
    };
    const auto putInts = [&](std::size_t at, std::initializer_list<std::int32_t> v) {
        std::size_t i = 0;
        for (std::int32_t n : v) std::memcpy(view.data() + at + 4 * i++, &n, 4);
    };
    // Integers where floats are looked for, a rectangle of another shape, and
    // one too small to draw into are passed over.
    putInts(0x10, {1280, 0, 2560, 1440});
    put(0x30, {0, 0, 1920, 1200});
    put(0x50, {0, 0, 48, 27});
    put(0x70, {1280, 0, 2560, 1440});
    const auto at = ue3reticle::FindViewRect(view.data(), view.size(), tanH, tanV);
    CHECK(at && *at == 0x70);
    if (at) {
        const auto picture = ue3reticle::PictureOf(reinterpret_cast<const float*>(view.data() + *at));
        CHECK(picture.backBufferWidth == 5120 && picture.backBufferHeight == 1440 && picture.picture.x == 1280 &&
              picture.picture.width == 2560);
    }
    // Filling the screen: the back buffer is the rectangle.
    const float fill[4] = {0, 0, 5120, 1440};
    CHECK(ue3reticle::LooksLikeViewRect(fill, 0.6 * 5120 / 1440, 0.6));
    CHECK(!ue3reticle::LooksLikeViewRect(fill, tanH, tanV));
    const auto picture = ue3reticle::PictureOf(fill);
    CHECK(picture.backBufferWidth == 5120 && picture.picture.width == 5120 && picture.picture.x == 0);
    // A 16:9 picture between bars on 1680x1050 sits half a pixel down.
    const float half[4] = {0, 52.5f, 1680, 945};
    CHECK(ue3reticle::LooksLikeViewRect(half, tanH, tanV));
    CHECK(ue3reticle::PictureOf(half).backBufferHeight == 1050);
    // Too small to be drawn into, or with no tangents yet.
    const float tiny[4] = {0, 0, 32, 18};
    CHECK(!ue3reticle::LooksLikeViewRect(tiny, 16.0 / 9, 1));
    CHECK(!ue3reticle::LooksLikeViewRect(fill, 0, 0));
    CHECK(!ue3reticle::FindViewRect(view.data(), 0x70, tanH, tanV));
    // The game's crosshair goes by the view alone, so one in a back buffer that stayed larger, 1783x1003 round a 1024x768
    // screen, is where the same aim is with a back buffer of that size.
    const Rot clean{0, 0, 0}, turned{-6, 10, 0};
    const auto pixel = [&](float across, float down) {
        const float r[4] = {0, 0, across, down};
        const double tanX = tanV * across / down;
        CHECK(ue3reticle::LooksLikeViewRect(r, tanX, tanV));
        const auto aim = ue3reticle::ProjectAim({0, 0, 0}, clean, {0, 0, 0}, turned, std::nullopt, tanX, tanV);
        std::array<double, 2> p{};
        CHECK(aim.has_value());
        if (aim) ue3reticle::HudOfNdc(*aim, ue3reticle::PictureOf(r), {across, down, 0, 0, false, ::cameraunlock::rendering::HudScaleMode::Stretch}, p[0], p[1]);
        return p;
    };
    // By the turn: tan 10 / cos 6 to the left and tan 6 up, in shares of half the height's tangent.
    constexpr double kDeg = 3.14159265358979323846 / 180;
    for (const auto& [across, down] : {std::pair{1024.0f, 768.0f}, std::pair{1783.0f, 1003.0f}}) {
        const auto p = pixel(across, down);
        CHECK(std::fabs(p[0] - (across / 2 - std::tan(10 * kDeg) / std::cos(6 * kDeg) / tanV * down / 2)) < 0.05);
        CHECK(std::fabs(p[1] - (down / 2 - std::tan(6 * kDeg) / tanV * down / 2)) < 0.05);
    }
}

void TestFoundWeaponAtEveryShape() {
    std::printf("-- UE3 weapon drawn at its own FOV, at 16:9, 21:9 and 32:9\n");
    namespace cu = ::cameraunlock::unreal;
    constexpr double kDeg = 3.14159265358979323846 / 180.0;
    const Rot clean{5, 30, 0};
    const Vec3 eye{0, 0, 0};
    for (const Shape& s : ScreenShapes()) {
        const double worldFov = 2 * std::atan(s.tanH) / kDeg;
        // Narrower than the world, wider than it, and Blue Estate's 60 (its
        // WeaponMesh and BEPawnSkeletalMeshComponent defaults) against its 90.
        for (const double fov : {2 * std::atan(s.tanH * 0.6) / kDeg, std::min(2 * std::atan(s.tanH * 1.4) / kDeg, 165.0),
                                 60.0}) {
            // The weapon's projection: UDK's FPerspectiveMatrix of its FOV,
            // horizontal, at the view's size.
            const double wTanH = std::tan(fov / 2 * kDeg);
            const double wTanV = wTanH * s.picture.picture.height / s.picture.picture.width;
            const double ratio = viewmodel::WeaponFovRatio(fov, s.tanH, 0, false);
            CHECK(Near(ratio, wTanH / s.tanH, 1e-12));
            for (const auto& [yaw, pitch] : kHeadTurns) {
                const Rot drawn{clean.pitch + pitch, clean.yaw + yaw, clean.roll};
                const cu::FQuat4d drawnQ = cu::QuatFromEulerDeg(drawn.pitch, drawn.yaw, drawn.roll);
                const cu::FQuat4d cleanQ = cu::QuatFromEulerDeg(clean.pitch, clean.yaw, clean.roll);
                const auto turn = viewmodel::WeaponTurn(drawnQ, cleanQ, ratio);
                CHECK(turn.has_value());
                if (!turn) continue;
                const cu::FVector aim = cu::QuatRotateVec(cleanQ, {1, 0, 0});
                const cu::FVector gun = cu::QuatRotateVec(*turn, aim);
                const auto world = Pinhole({aim.X, aim.Y, aim.Z}, eye, drawn, s.picture, s.tanH, s.tanV);
                const auto turned = Pinhole({gun.X, gun.Y, gun.Z}, eye, drawn, s.picture, wTanH, wTanV);
                const auto unturned = Pinhole({aim.X, aim.Y, aim.Z}, eye, drawn, s.picture, wTanH, wTanV);
                CHECK(world && turned && unturned);
                if (!world || !turned || !unturned) continue;
                CHECK(std::hypot(turned->x - world->x, turned->y - world->y) < 0.5);
                // Left alone it slides by the ratio of the tangents instead.
                if (std::fabs(fov - worldFov) > 5) CHECK(std::hypot(unturned->x - world->x, unturned->y - world->y) > 5);
            }
            // Centred, nothing turns.
            const auto none = viewmodel::WeaponTurn(cu::QuatFromEulerDeg(clean.pitch, clean.yaw, clean.roll),
                                                    cu::QuatFromEulerDeg(clean.pitch, clean.yaw, clean.roll), ratio);
            CHECK(none && Near(std::fabs(none->W), 1, 1e-12));
        }
    }
}

// Colonial Marines as it draws a frame (ACM.exe, read 2026-12-06): the view's
// SetForegroundFOV (RVA 0x476c80) makes the foreground projection
// tan(FOV / 2) * 9 / 16 * width / height wide and that over the picture's
// shape high, for FOV = controller.ForegroundFOV times
// controller.ForegroundFovAspectRatioScalar. The world is 72 degrees wide at
// every shape (AspectRatio_MaintainXFOV).
struct AcmFrame {
    double worldFov, foregroundFov, scalar;
};
const AcmFrame kAcmFrames[] = {
    {72, 50, 1},       // the pulse rifle at the hip
    {50, 35, 1},       // and down its sights
    {65, 40, 1},       // sights whose MeshZoomFOV does not narrow as the view does
    {72, 50, 0.8333},  // a screen the game does not count as wide
};

// How far off the world's clean aim, in pixels at worst, `w` leaves the gun
// in those frames at each shape and head turn.
// `viewAspect` is [view] fov_aspect, 0 for the game's own view.
double AcmGunOffPx(const profile::Weapon& w, const ::cameraunlock::rendering::DrawnPicture& picture, double viewAspect = 0) {
    namespace cu = ::cameraunlock::unreal;
    constexpr double kDeg = 3.14159265358979323846 / 180.0;
    const double shape = picture.picture.width / picture.picture.height;
    const Rot clean{5, 30, 0};
    const cu::FQuat4d cleanQ = cu::QuatFromEulerDeg(clean.pitch, clean.yaw, clean.roll);
    double worst = 0;
    for (const AcmFrame& f : kAcmFrames) {
        const auto read = [&](const ue::Path& path) {
            if (path.text == "controller.ForegroundFOV") return f.foregroundFov;
            if (path.text == "controller.ForegroundFovAspectRatioScalar") return f.scalar;
            if (path.text == "pawn.Weapon.WeaponDefinition.MeshFOV") return 50.0;
            throw std::runtime_error("Colonial Marines has no " + path.text);
        };
        const double gameTanH = std::tan(f.worldFov / 2 * kDeg);
        const double tanV = ue3wide::Crops(shape, viewAspect) && viewAspect > 0 ? gameTanH / viewAspect : gameTanH / shape;
        const double tanH = tanV * shape;
        const double wTanH = std::tan(f.foregroundFov * f.scalar / 2 * kDeg) * 9 / 16 * shape, wTanV = wTanH / shape;
        const double ratio = ue3carry::WeaponRatio(w, read(*w.fov) * (w.fovScale ? read(*w.fovScale) : 1.0), tanH, tanV,
                                                   std::tan(36 * kDeg));
        for (const auto& [yaw, pitch] : kHeadTurns) {
            const Rot drawn{clean.pitch + pitch, clean.yaw + yaw, clean.roll};
            const auto turn = viewmodel::WeaponTurn(cu::QuatFromEulerDeg(drawn.pitch, drawn.yaw, drawn.roll), cleanQ, ratio);
            const cu::FVector aim = cu::QuatRotateVec(cleanQ, {1, 0, 0});
            const cu::FVector gun = cu::QuatRotateVec(turn.value(), aim);
            const auto world = Pinhole({aim.X, aim.Y, aim.Z}, {0, 0, 0}, drawn, picture, tanH, tanV);
            const auto held = Pinhole({gun.X, gun.Y, gun.Z}, {0, 0, 0}, drawn, picture, wTanH, wTanV);
            worst = std::max(worst, std::hypot(held.value().x - world.value().x, held.value().y - world.value().y));
        }
    }
    return worst;
}

void TestForegroundWeaponAtEveryShape() {
    std::printf("-- UE3 weapon whose projection keeps its height, at 16:9, 21:9 and 32:9\n");
    const auto weaponOf = [](const std::string& keys) {
        return *profile::Parse("schema = 1\n[weapon]\nparts = [\"pawn.ArmsMesh\"]\n" + keys, "acm").weapon;
    };
    const profile::Weapon now = weaponOf("fov = \"controller.ForegroundFOV\"\nfov_scale = \"controller.ForegroundFovAspectRatioScalar\"\n"
                                         "fov_aspect = [16, 9]\nnarrows_with_zoom = false\n");
    // The FOV taken as horizontal at any shape, as it was until 2026-12-06: half
    // the ratio at 32:9.
    const profile::Weapon was = weaponOf("fov = \"pawn.Weapon.WeaponDefinition.MeshFOV\"\nnarrows_with_zoom = true\n");
    for (const Shape& s : ScreenShapes()) {
        CHECK(AcmGunOffPx(now, s.picture) < 0.5);
        if (s.picture.picture.width > 2 * s.picture.picture.height) CHECK(AcmGunOffPx(was, s.picture) > 100);
    }
}

// Colonial Marines at 5120x1440 drew 72 by 23 degrees, twice the size 16:9 shows
// (its log, 2026-12-15). [view] fov_aspect gives it the height 16:9 has.
void TestWideView() {
    std::printf("-- UE3 view that keeps its 16:9 height on a wider picture\n");
    constexpr double kAspect = 16.0 / 9.0, kUltra = 32.0 / 9.0;
    const auto tan = [](double deg) { return std::tan(deg * ue3wide::kHalfRad); };
    CHECK(Near(ue3wide::WidthDeg(72, kUltra, kAspect), 110.92, 0.02));
    CHECK(Near(ue3wide::WidthDeg(72, kAspect, kAspect), 72, 1e-9));
    for (const double picture : {3440.0 / 1440, kUltra})
        CHECK(Near(tan(ue3wide::WidthDeg(72, picture, kAspect)) / picture, tan(72) / kAspect, 1e-9));
    CHECK(!ue3wide::Crops(1280.0 / 720, kAspect) && !ue3wide::Crops(1366.0 / 768, kAspect) && !ue3wide::Crops(1920.0 / 1200, kAspect));
    CHECK(ue3wide::Crops(3440.0 / 1440, kAspect) && ue3wide::Crops(5120.0 / 1440, kAspect));

    // Held for the call and put back, with the levels of detail 16:9 has.
    float fov = 50, defaultFov = 90;
    {
        const ue3wide::Scope scope(&fov, &defaultFov, kUltra, kAspect, 0);
        CHECK(Near(tan(fov), 2 * tan(50), 1e-5) && Near(fov / defaultFov, 50.0 / 90, 1e-6));
        CHECK(scope.View() && scope.View()->gameDeg == 50 && Near(scope.View()->widthDeg, fov, 1e-4));
    }
    CHECK(fov == 50 && defaultFov == 90 && !ue3wide::Scope().View());
    {
        const ue3wide::Scope scope(&fov, &defaultFov, kUltra, kAspect, 0);
        fov = 60;
    }
    CHECK(fov == 60 && defaultFov == 90);
    // One flag of a word, whose others the game sets meanwhile.
    std::uint32_t flags = 0b0110;
    {
        const ue3wide::HeldOff off(&flags, 0b0010), clear(&flags, 0b1000);
        CHECK(flags == 0b0100);
        flags |= 0b0001;
    }
    CHECK(flags == 0b0111);

    // The game's FOVOffset goes on after the camera's FOV: from the second frame
    // the picture has the height 16:9 has with it, zoomed or not, and after it changes.
    const auto draw = [&](ue3wide::Added& added, float camera, double offset) {
        float base = 90;
        const ue3wide::Scope scope(&camera, &base, kUltra, kAspect, added.Deg());
        const double tanH = tan(camera + offset);
        return std::make_pair(added.Drew(*scope.View(), tanH), tanH);
    };
    ue3wide::Added added;
    for (const double offset : {0.0, 20.0, -10.0}) {
        CHECK(draw(added, 72, offset).first);
        for (const float camera : {72.0f, 50.0f}) {
            const auto [fits, tanH] = draw(added, camera, offset);
            CHECK(fits && added.Right() && Near(tanH, 2 * tan(camera + offset), 1e-4));
        }
    }
    // A game whose FOV is not the camera's is left to itself.
    ue3wide::Added elsewhere;
    int frames = 0;
    while (frames < 10 && elsewhere.Drew({72, 110.0 + 5 * frames}, tan(72))) ++frames;
    CHECK(frames == 2);
}

// The gun in that wider view, which the game still draws at its own height.
void TestForegroundWeaponInWideView() {
    const profile::Weapon w = *profile::Parse("schema = 1\n[weapon]\nparts = [\"pawn.ArmsMesh\"]\nfov = \"controller.ForegroundFOV\"\n"
                                              "fov_scale = \"controller.ForegroundFovAspectRatioScalar\"\nfov_aspect = [16, 9]\n"
                                              "narrows_with_zoom = false\n", "acm").weapon;
    for (const Shape& s : ScreenShapes()) CHECK(AcmGunOffPx(w, s.picture, 16.0 / 9.0) < 0.5);
}

// The arms and gun as ACM.toml has them turned stay on the clean aim at every screen shape.
void TestColonialMarinesGun() {
    std::ifstream in(std::filesystem::path(UHT_PROFILES_DIR) / "ACM.toml", std::ios::binary);
    CHECK(in.is_open());
    if (!in) return;
    std::stringstream text;
    text << in.rdbuf();
    const profile::Profile shipped = profile::Parse(text.str(), "ACM.toml");
    CHECK(shipped.weapon && shipped.weapon->fov);
    if (!shipped.weapon || !shipped.weapon->fov) return;
    // [view] fov_aspect is what keeps the picture's 16:9 height on a wider screen.
    CHECK(shipped.viewFovAspect == 16.0 / 9.0);
    for (const Shape& s : ScreenShapes()) CHECK(AcmGunOffPx(*shipped.weapon, s.picture, shipped.viewFovAspect) < 0.5);
}

void TestRelativeWeaponPart() {
    std::printf("-- UE3 weapon part placed relative to its parent, Blue Estate's arms\n");
    namespace cu = ::cameraunlock::unreal;
    // Read in play (be-gun run probe1, 2026-12-02 16:11): Tony_1st's
    // CachedParentToWorld (the pawn) and its LocalToWorld origin with
    // Translation and Rotation zero, drawn -90 in yaw from the pawn by the
    // mesh's RotOrigin, the drawn eye, and the turn its FOV of 60 needs
    // against the world's 90 at head yaw 25.
    for (const double scale : {1.0, 1.25}) {
        const ue3carry::ParentFrame parent{{0.994 * scale, -0.093 * scale, -0.057 * scale},
                                           {0.093 * scale, 0.996 * scale, 0.0},
                                           {0.057 * scale, -0.005 * scale, 0.998 * scale},
                                           {-10606.1, -6193.9, 57.1}};
        const auto parentQ = ue3carry::ParentRotation(parent);
        CHECK(parentQ.has_value());
        if (!parentQ) continue;
        const cu::FQuat4d pre = cu::QuatFromEulerDeg(0, -90, 0);
        const cu::FVector armsAt{-10611.188, -6193.442, -32.775};
        // What the mesh's Origin and RotOrigin put in front of its Rotation,
        // in the parent's frame and units.
        const cu::FVector pivot = *ue3carry::RelativeMove(parent, gun::Sub(armsAt, parent.origin));
        const auto place = [&](const cu::FVector& t, const cu::FQuat4d& rel) {
            const cu::FVector local = gun::Add(cu::QuatRotateVec(rel, pivot), t);
            return gun::Add(parent.origin, gun::Add(gun::Add(gun::Mul(parent.x, local.X), gun::Mul(parent.y, local.Y)),
                                                    gun::Mul(parent.z, local.Z)));
        };
        const auto world = [&](const cu::FQuat4d& rel) { return cu::QuatMul(cu::QuatMul(*parentQ, rel), pre); };
        const cu::FVector t0{0, 0, 0};
        const cu::FQuat4d rel0{0, 0, 0, 1};
        const cu::FVector own = place(t0, rel0);
        CHECK(gun::Length(gun::Sub(own, armsAt)) < 1e-3);
        const cu::FVector eye{-10584.698, -6197.582, 133.052};
        const cu::FQuat4d turn = cu::QuatFromEulerDeg(-0.033, 9.891, -0.668);
        const cu::FVector want = viewmodel::TurnedAbout(own, eye, turn);
        const cu::FQuat4d rel = ue3carry::RelativeTurned(rel0, *parentQ, turn);
        const cu::FQuat4d drawn = world(rel), asked = cu::QuatMul(turn, world(rel0));
        for (const cu::FVector& v : {cu::FVector{1, 0, 0}, cu::FVector{0, 1, 0}, cu::FVector{0, 0, 1}}) {
            const cu::FVector a = cu::QuatRotateVec(drawn, v), b = cu::QuatRotateVec(asked, v);
            CHECK(Near(a.X, b.X, 1e-9) && Near(a.Y, b.Y, 1e-9) && Near(a.Z, b.Z, 1e-9));
        }
        // Turned, the origin swings about the mesh's own pivot; one move in
        // the parent's frame puts it where the turn about the eye does.
        const cu::FVector landed = place(t0, rel);
        CHECK(ue3carry::LandedOffDeg(eye, want, landed) > ue3carry::kLandedDeg);
        const auto step = ue3carry::RelativeMove(parent, gun::Sub(want, landed));
        CHECK(step.has_value());
        if (!step) continue;
        const cu::FVector there = place(gun::Add(t0, *step), rel);
        CHECK(gun::Length(gun::Sub(there, want)) < 1e-6);
        CHECK(ue3carry::LandedOffDeg(eye, want, there) < 1e-6);
    }
    // Axes that are no scaled rotation are refused.
    CHECK(!ue3carry::ParentRotation({{1, 0, 0}, {0, 1, 0}, {0, 0, -1}, {0, 0, 0}}));
    CHECK(!ue3carry::ParentRotation({{1, 0, 0}, {1, 0, 0}, {0, 0, 1}, {0, 0, 0}}));
    CHECK(!ue3carry::RelativeMove({{1, 0, 0}, {1, 0, 0}, {0, 0, 1}, {0, 0, 0}}, {1, 0, 0}));
}

void TestLandedOff() {
    std::printf("-- UE3 weapon part's landing, seen from the eye\n");
    const ::cameraunlock::unreal::FVector eye{-10584.698, -6197.582, 133.052};
    const ::cameraunlock::unreal::FVector want{-10611.931, -6196.167, -32.700};
    // Where 762ef0b's arms landed in play: moved in the frame of their own
    // LocalToWorld, a quarter turn off the pawn's, they missed by 5 units.
    CHECK(ue3carry::LandedOffDeg(eye, want, {-10606.932, -6197.346, -32.991}) > 1.5);
    // A float LocalToWorld this far out misses by thousandths.
    CHECK(ue3carry::LandedOffDeg(eye, want, {-10611.933, -6196.165, -32.701}) < ue3carry::kLandedDeg / 10);
    CHECK(Near(ue3carry::LandedOffDeg(eye, want, want), 0, 1e-9));
}

void TestFovPartsTurnInOrder() {
    std::printf("-- UE3 weapon parts drawn at a FOV of their own, each by its own\n");
    namespace cu = ::cameraunlock::unreal;
    using P = ue3carry::FovPart;
    // Blue Estate in play: the Desert Eagle (2) on the arms' (1)
    // BneRightHandWeapon and the hidden hair (3) on BneCam, all at 60; the
    // body none. Listed child first, the arms still come first.
    auto order = ue3carry::CarriersFirst({P{2, 1, 60}, P{3, 1, 60}, P{4, 0, 0}, P{1, 0, 60}});
    CHECK(order.size() == 3 && order[0].component == 1 && order[1].component == 2 && order[2].component == 3);
    // Two FOV meshes down, through one at the view's: after its carrier.
    order = ue3carry::CarriersFirst({P{5, 4, 55}, P{4, 1, 0}, P{1, 0, 60}});
    CHECK(order.size() == 2 && order[0].component == 1 && order[1].component == 5);
    CHECK(ue3carry::CarriersFirst({P{3, 0, 0}}).empty());
    // Held at the world's FOV frame after frame, a mesh keeps the game's own, and gets a new one the game gives it.
    std::vector<ue3carry::OwnFov> held;
    CHECK(ue3carry::TakeOwnFov(held, {7, 1, 60}) && !ue3carry::TakeOwnFov(held, {7, 1, 0}) && held.size() == 1 && held[0].game == 60);
    CHECK(!ue3carry::TakeOwnFov(held, {8, 2, 0}) && ue3carry::TakeOwnFov(held, {9, 3, 55}) && !ue3carry::TakeOwnFov(held, {7, 1, 45}));
    CHECK(held.size() == 2 && held[0].game == 45 && held[1].game == 55);
    const std::vector<P> parts = {P{1, 0, 60}, P{4, 1, 0}, P{5, 4, 50}, P{6, 0, 0}};
    const P* by = ue3carry::FovCarrier(parts, parts[2]);
    CHECK(by && by->component == 1 && by->fov == 60);
    CHECK(!ue3carry::FovCarrier(parts, parts[0]));

    constexpr double kDeg = 3.14159265358979323846 / 180.0;
    const Rot clean{-4.2, -5.1, 0};
    const cu::FQuat4d cleanQ = cu::QuatFromEulerDeg(clean.pitch, clean.yaw, clean.roll);
    const cu::FVector cleanEye{0, 0, 0};
    // Leaned, the shift each turn carries is not zero, and carrying then
    // turning by what is left still composes exactly. The aim's pixel is
    // checked unleaned: a lean's shift gives near parts their parallax, not a
    // far aim its pixel.
    for (const cu::FVector& eye : {cleanEye, cu::FVector{2, 9, -3}})
    for (const Shape& s : ScreenShapes()) {
        for (const auto& [yaw, pitch] : kHeadTurns) {
            const Rot drawn{clean.pitch + pitch, clean.yaw + yaw, clean.roll};
            const cu::FQuat4d drawnQ = cu::QuatFromEulerDeg(drawn.pitch, drawn.yaw, drawn.roll);
            const auto whole = [&](double fov) {
                const double ratio = viewmodel::WeaponFovRatio(fov, s.tanH, 0, false);
                const cu::FQuat4d t = *viewmodel::WeaponTurn(drawnQ, cleanQ, ratio);
                return ue3carry::EyeTurn{t, viewmodel::WeaponLeanShift(drawnQ, t, cleanEye, eye, ratio)};
            };
            const auto carry = [&](const ue3carry::EyeTurn& t, const cu::FVector& p) {
                return gun::Add(viewmodel::TurnedAbout(p, eye, t.turn), t.shift);
            };
            // At its carrier's FOV a part is carried and needs nothing more.
            CHECK(ue3carry::Still(ue3carry::Remaining(whole(60), whole(60))));
            // The owner's log, 2026-12-02 15:47: a mesh at 60 hung from one at
            // 89.715. Carried, then turned by what is left, it lands where its
            // own turn puts it, and so does the clean aim through its 60.
            const ue3carry::EyeTurn arms = whole(89.715), gunTurn = whole(60);
            const ue3carry::EyeTurn left = ue3carry::Remaining(gunTurn, arms);
            CHECK(!ue3carry::Still(left));
            for (const cu::FVector& p : {cu::FVector{40, 10, -12}, cu::FVector{-26, 4, -165}}) {
                CHECK(gun::Length(gun::Sub(carry(left, carry(arms, p)), carry(gunTurn, p))) < 1e-6);
            }
            if (gun::Length(gun::Sub(eye, cleanEye)) > 0) continue;
            const double wTanH = std::tan(30 * kDeg);
            const double wTanV = wTanH * s.picture.picture.height / s.picture.picture.width;
            const cu::FVector aim = gun::Add(cleanEye, cu::QuatRotateVec(cleanQ, {1000, 0, 0}));
            const cu::FVector gunAim = carry(left, carry(arms, aim));
            const cu::FVector carriedOnly = carry(arms, aim);
            const Vec3 at{eye.X, eye.Y, eye.Z};
            const auto world = Pinhole({aim.X, aim.Y, aim.Z}, at, drawn, s.picture, s.tanH, s.tanV);
            const auto seen = Pinhole({gunAim.X, gunAim.Y, gunAim.Z}, at, drawn, s.picture, wTanH, wTanV);
            const auto off = Pinhole({carriedOnly.X, carriedOnly.Y, carriedOnly.Z}, at, drawn, s.picture, wTanH, wTanV);
            CHECK(world && seen && off);
            if (!world || !seen || !off) continue;
            CHECK(std::hypot(seen->x - world->x, seen->y - world->y) < 0.5);
            // Carried alone, at its carrier's turn, it is off the aim.
            CHECK(std::hypot(off->x - world->x, off->y - world->y) > 5);
        }
    }
}

void TestUe3Holds() {
    std::printf("-- UE3 aim parts out of place for the picture's rectangle and a declared gun\n");
    namespace hold = ::uht::hold;
    namespace holds = ::uht::ue3holds;
    const auto held = [](const char* part, bool wantBrief) {
        bool brief = false;
        const std::string by = hold::NotInPlace(&brief);
        return by.find(part) != std::string::npos && brief == wantBrief;
    };
    // The picture: held only for a whole-screen crosshair while it is unread.
    hold::ResetForTest();
    holds::PictureHold(false, false);
    holds::PictureHold(true, true);
    CHECK(hold::NotInPlace().empty());
    holds::PictureHold(true, false);
    CHECK(held("crosshair", true));
    // Mass Effect 1's stage on the view: held while the picture is unread or barred.
    for (const auto& s : ScreenShapes()) {
        hold::ResetForTest();
        holds::StageOnViewHold(false, nullptr);
        CHECK(hold::NotInPlace().empty());
        holds::StageOnViewHold(true, &s.picture);
        CHECK((s.picture.picture.width != s.picture.backBufferWidth) == held("crosshair", true));
        hold::ResetForTest();
        holds::StageOnViewHold(true, nullptr);
        CHECK(held("crosshair", true));
    }
    hold::ResetForTest();
    using M = holds::GunMiss;
    constexpr std::uintptr_t kTony = 0x10, kCar = 0x20;
    // A gun the profile does not declare never holds, found or not.
    hold::ResetForTest();
    {
        holds::GunHolds gun(false);
        for (const auto m : {M::NoParts, M::Refused, M::NoProjection}) {
            gun.Frame(m, kTony, true, "refused");
            CHECK(hold::NotInPlace().empty());
        }
    }
    holds::GunInstallHold(false, false);
    CHECK(hold::NotInPlace().empty());
    // A declared one: not with nothing held or all turned.
    {
        holds::GunHolds gun(true);
        gun.Frame(M::None, kTony, true, "");
        gun.Frame(M::NoPawn, 0, true, "");
        holds::GunInstallHold(true, true);
        CHECK(hold::NotInPlace().empty());
        // A pawn with no gun mesh, and no projection, hold on every frame, posed or not.
        for (const bool posed : {true, false}) {
            for (const auto m : {M::NoParts, M::NoProjection}) {
                hold::ResetForTest();
                gun.Frame(m, kTony, posed, "");
                CHECK(held("weapon-view", true));
            }
        }
        // A pawn of another class than the gun was found on (a vehicle) holds no gun.
        hold::ResetForTest();
        gun.Frame(M::NoParts, kCar, true, "");
        CHECK(hold::NotInPlace().empty());
        // A refusal holds only from a posed frame, where the turn was tried,
        // and stays held through the unposed frames that follow.
        hold::ResetForTest();
        gun.Frame(M::Refused, kTony, false, "landed 3 units off");
        CHECK(hold::NotInPlace().empty());
        gun.Frame(M::Refused, kTony, true, "landed 3 units off");
        CHECK(held("weapon-view", false));
        gun.Frame(M::None, kTony, false, "");
        CHECK(held("weapon-view", false));
    }
    // Before any gun is found, a pawn with no gun mesh holds whatever its class.
    {
        hold::ResetForTest();
        holds::GunHolds gun(true);
        gun.Frame(M::NoParts, kCar, true, "");
        CHECK(held("weapon-view", true));
    }
    // With no ProcessEvent it is held for good.
    hold::ResetForTest();
    holds::GunInstallHold(true, false);
    CHECK(held("weapon-view", false));
    hold::ResetForTest();
}

void TestWeaponGameSet() {
    std::printf("-- UE3 weapon part: what the game set since it was turned\n");
    namespace cu = ::cameraunlock::unreal;
    const cu::FVector ownT{10, 2, -3}, turnedT{11, 2.5, -3};
    const cu::FQuat4d ownR = cu::QuatFromEulerDeg(0, 5, 0), turnedR = cu::QuatFromEulerDeg(0, 25, 0);
    // Untouched since: the game's own is the one kept.
    auto g = ue3carry::GameSetOf(turnedT, turnedR, turnedT, turnedR, ownT, ownR);
    CHECK(g.translationOurs && g.rotationOurs && g.translation.X == ownT.X && g.rotation.W == ownR.W);
    // The game set its translation (a bob) and not its rotation: the rotation
    // is still the game's kept one, not the turned one the turn would compound on.
    const cu::FVector bobT{10, 2, -2.5};
    g = ue3carry::GameSetOf(bobT, turnedR, turnedT, turnedR, ownT, ownR);
    CHECK(!g.translationOurs && g.rotationOurs);
    CHECK(g.translation.Z == bobT.Z && g.rotation.X == ownR.X && g.rotation.Y == ownR.Y && g.rotation.Z == ownR.Z &&
          g.rotation.W == ownR.W);
    // Turning that again by the same head turn lands where one turn did.
    const cu::FQuat4d turn = cu::QuatFromEulerDeg(0, 20, 0);
    const cu::FQuat4d again = cu::QuatMul(turn, g.rotation);
    CHECK(Near(again.X, turnedR.X, 1e-9) && Near(again.Y, turnedR.Y, 1e-9) && Near(again.Z, turnedR.Z, 1e-9) &&
          Near(again.W, turnedR.W, 1e-9));
    // The other way round, and both set: all the game's.
    g = ue3carry::GameSetOf(turnedT, ownR, turnedT, turnedR, ownT, ownR);
    CHECK(g.translationOurs && !g.rotationOurs && g.translation.X == ownT.X && g.rotation.W == ownR.W);
    g = ue3carry::GameSetOf(bobT, ownR, turnedT, turnedR, ownT, ownR);
    CHECK(!g.translationOurs && !g.rotationOurs && g.translation.Z == bobT.Z);
}

void PatchCall(Arena& a, std::uintptr_t fn, std::size_t at, std::uintptr_t target) {
    a.Put<std::int32_t>(fn + at + 1, static_cast<std::int32_t>(target - (fn + at + 5)));
}

#if defined(_WIN64)
// How CalcSceneView puts the controller in rcx and its vtable in rax before
// call [rax+0x500].
enum class VirtualShape { ThroughRcx, ThroughRsi, OtherObject };

struct VirtualPlant {
    std::uintptr_t calcSceneView = 0, viewPointReturn = 0;
};

// native -> thunk -> implementation -> CalcSceneView, which hands its FVector&
// and FRotator& to a virtual call on the controller; execGetPlayerViewPoint
// calls through `execSlot`, or is registered unfilled. In the shape Discover
// matches; the slot, the frame and the controller's field are this test's own.
VirtualPlant PlantVirtual(Arena& a, VirtualShape shape, std::uint32_t execSlot, bool execFilled) {
    std::vector<std::uint8_t> calc = {
        0x4C, 0x89, 0x44, 0x24, 0x18,  // mov [rsp+18h], r8
        0x4C, 0x89, 0x4C, 0x24, 0x20,  // mov [rsp+20h], r9
        0x53,                          // push rbx
        0x57,                          // push rdi
        0x48, 0x83, 0xEC, 0x48,        // sub rsp, 48h
        0x4C, 0x89, 0xCF,              // mov rdi, r9
        0x48, 0x8B, 0xD9,              // mov rbx, rcx
        0x48, 0x8B, 0x54, 0x24, 0x70,  // mov rdx, [rsp+70h]
        0x4C, 0x8B, 0xC7,              // mov r8, rdi
    };
    const std::vector<std::uint8_t> load =
        shape == VirtualShape::ThroughRcx ? std::vector<std::uint8_t>{
                                                0x48, 0x8B, 0x4B, 0x58,  // mov rcx, [rbx+58h]: the controller
                                                0x48, 0x8B, 0x01,        // mov rax, [rcx]
                                            }
        : shape == VirtualShape::ThroughRsi ? std::vector<std::uint8_t>{
                                                0x48, 0x8B, 0x73, 0x58,  // mov rsi, [rbx+58h]: the controller
                                                0x48, 0x8B, 0x06,        // mov rax, [rsi]
                                                0x48, 0x8B, 0xCE,        // mov rcx, rsi
                                            }
                                            : std::vector<std::uint8_t>{
                                                0x48, 0x8B, 0x4B, 0x58,  // mov rcx, [rbx+58h]: the controller
                                                0x48, 0x8B, 0x03,        // mov rax, [rbx]: another object's vtable
                                            };
    calc.insert(calc.end(), load.begin(), load.end());
    calc.insert(calc.end(), {0xFF, 0x90, 0x00, 0x05, 0x00, 0x00});  // call [rax+500h]
    const std::size_t after = calc.size();
    calc.insert(calc.end(), {
        0x48, 0x83, 0xC4, 0x48,  // add rsp, 48h
        0x5F,                    // pop rdi
        0x5B,                    // pop rbx
        0xC3,                    // ret
    });
    VirtualPlant p;
    p.calcSceneView = a.Function(calc);
    p.viewPointReturn = p.calcSceneView + after;
    const std::vector<std::uint8_t> caller = {
        0x48, 0x83, 0xEC, 0x28,  // sub rsp, 28h
        0xE8, 0, 0, 0, 0,        // call
        0x48, 0x83, 0xC4, 0x28,  // add rsp, 28h
        0xC3,                    // ret
    };
    const std::uintptr_t impl = a.Function(caller);
    PatchCall(a, impl, 4, p.calcSceneView);
    const std::uintptr_t thunk = a.Function(caller);
    PatchCall(a, thunk, 4, impl);
    const std::uintptr_t deProject = a.Data(16);
    a.Put(deProject, a.Literal("ULocalPlayerexecDeProject", false));
    a.Put(deProject + 8, thunk);

    std::vector<std::uint8_t> exec = {
        0x48, 0x8B, 0x01,  // mov rax, [rcx]
        0xFF, 0x90,        // call [rax+execSlot]
    };
    for (int b = 0; b < 4; ++b) exec.push_back(static_cast<std::uint8_t>(execSlot >> (8 * b)));
    exec.push_back(0xC3);  // ret
    const std::uintptr_t execFn = a.Function(exec);
    const std::uintptr_t execEntry = a.Data(16);
    a.Put(execEntry, a.Literal("AControllerexecGetPlayerViewPoint", false));
    a.Put(execEntry + 8, execFilled ? execFn : std::uintptr_t{0});
    return p;
}

// UCanvas::execDeProject in the shape FindCanvasDeproject matches: the canvas
// kept in a register across a parameter read through the native table, then
// the canvas's SceneView, at +0x100, loaded into rcx for the call to
// FSceneView::DeprojectFVector2D.
const std::vector<std::uint8_t> kExecDeProject = {
    0x48, 0x8B, 0xF1,                          // mov rsi, rcx: the canvas
    0x41, 0xFF, 0x14, 0xC1,                    // call [r9+rax*8]: a parameter read
    0x48, 0x8B, 0x8E, 0x00, 0x01, 0x00, 0x00,  // mov rcx, [rsi+100h]: the canvas's SceneView
    0xE8, 0x00, 0x00, 0x00, 0x00,              // call FSceneView::DeprojectFVector2D
    0xC3,                                      // ret
};
constexpr std::size_t kDeprojectCall = 14;
constexpr std::int32_t kSceneView = 0x100;

void TestCanvasDeproject() {
    std::printf("-- Canvas.DeProject's FSceneView call\n");
    const auto plant = [](Arena& a, bool filled, std::uintptr_t& callee) {
        const std::uintptr_t exec = a.Function(kExecDeProject);
        callee = a.Function({0xC3});
        PatchCall(a, exec, kDeprojectCall, callee);
        const std::uintptr_t entry = a.Data(16);
        a.Put(entry, a.Literal("intUCanvasexecDeProject", true));
        a.Put(entry + 8, filled ? exec : std::uintptr_t{0});
        return exec;
    };
    {
        Arena a;
        std::uintptr_t callee = 0;
        const std::uintptr_t exec = plant(a, true, callee);
        const ue3::CanvasDeprojectResult r = ue3::FindCanvasDeproject(a, a.module, a, kSceneView);
        CHECK(r.found.has_value());
        if (!r.found) {
            std::printf("  %s\n", r.why.c_str());
        } else {
            CHECK_EQ(r.found->fn, callee);
            CHECK_EQ(r.found->returnTo, exec + kDeprojectCall + 5);
        }
        // A SceneView elsewhere in the canvas: the call is not the one.
        const ue3::CanvasDeprojectResult other = ue3::FindCanvasDeproject(a, a.module, a, 0x108);
        CHECK(!other.found && !other.retry);
    }
    {
        Arena a;
        std::uintptr_t callee = 0;
        plant(a, false, callee);
        const ue3::CanvasDeprojectResult r = ue3::FindCanvasDeproject(a, a.module, a, kSceneView);
        CHECK(!r.found && r.retry);
    }
    {
        Arena a;
        const ue3::CanvasDeprojectResult r = ue3::FindCanvasDeproject(a, a.module, a, kSceneView);
        CHECK(!r.found && !r.retry);
    }
    {
        // execDrawMaterialTile's opening in the shape FindScriptNative
        // matches: the first bytecode byte read through FFrame::Code, which is
        // loaded from +0x30 of the frame.
        Arena a;
        const std::uintptr_t exec = a.Function({
            0x4C, 0x8B, 0x52, 0x30,  // mov r10, [rdx+30h]: FFrame::Code
            0x41, 0x0F, 0xB6, 0x02,  // movzx eax, byte [r10]: the next bytecode
        });
        const std::uintptr_t entry = a.Data(16);
        a.Put(entry, a.Literal("intUCanvasexecDrawMaterialTile", true));
        a.Put(entry + 8, exec);
        const ue3::ScriptNativeResult r = ue3::FindScriptNative(a, a.module, a, "UCanvasexecDrawMaterialTile");
        CHECK(r.found.has_value());
        if (r.found) {
            CHECK_EQ(r.found->fn, exec);
            CHECK_EQ(r.found->frameCode, 0x30);
        }
        CHECK(!ue3::FindScriptNative(a, a.module, a, "UCanvasexecDrawTile").found);
    }
}

// A function that takes the address of `text` after a nop, in the shape
// FindTextUser takes.
std::uintptr_t TextUser(Arena& a, std::uintptr_t text) {
    const std::uintptr_t fn = a.Function({0x90,                          // nop
                                          0x48, 0x8D, 0x15, 0, 0, 0, 0,  // lea rdx, [rip + text]
                                          0xC3});                        // ret
    a.Put<std::int32_t>(fn + 4, static_cast<std::int32_t>(text - (fn + 8)));
    return fn;
}

void TestTextUser() {
    std::printf("-- the one function naming a string\n");
    const std::string method = "reticuleManager.updateCombatReticule";
    {
        Arena a;
        const std::uintptr_t text = a.Literal(method, true);
        a.Function({0x48, 0x8D, 0x15, 0, 0, 0, 0,  // lea rdx, [rip + something else]
                    0xC3});                        // ret
        const std::uintptr_t fn = TextUser(a, text);
        const ue3::TextUserResult r = ue3::FindTextUser(a, a.module, a, method);
        CHECK_EQ(r.fn, fn);
        if (!r.fn) std::printf("  %s\n", r.why.c_str());
        // A longer string that starts with it is not it.
        CHECK(!ue3::FindTextUser(a, a.module, a, "reticuleManager.updateCombat").fn);
    }
    {
        // Spelled in ASCII, its user found the same way.
        Arena a;
        const std::uintptr_t fn = TextUser(a, a.Literal(method, false));
        CHECK_EQ(ue3::FindTextUser(a, a.module, a, method).fn, fn);
    }
    {
        // Two functions naming it: neither is taken.
        Arena a;
        const std::uintptr_t text = a.Literal(method, true);
        TextUser(a, text);
        TextUser(a, text);
        const ue3::TextUserResult r = ue3::FindTextUser(a, a.module, a, method);
        CHECK(!r.fn && r.why.find("2 functions") != std::string::npos);
    }
    {
        // Taken into r8 (REX 4C), after "int" in the data, the same; a lea
        // in code no unwind entry covers counts for no function.
        Arena a;
        const std::uintptr_t text = a.Literal("int" + method, false) + 3;
        const std::uintptr_t fn = a.Function({0x4C, 0x8D, 0x05, 0, 0, 0, 0,  // lea r8, [rip + text]
                                              0xC3});                        // ret
        a.Put<std::int32_t>(fn + 3, static_cast<std::int32_t>(text - (fn + 7)));
        const std::uintptr_t loose = Arena::kBase + Arena::kCode - 0x20;
        a.PutBytes(loose, {0x48, 0x8D, 0x0D, 0, 0, 0, 0});  // lea rcx, [rip + text]
        a.Put<std::int32_t>(loose + 3, static_cast<std::int32_t>(text - (loose + 7)));
        const ue3::TextUserResult r = ue3::FindTextUser(a, a.module, a, method);
        CHECK_EQ(r.fn, fn);
        if (!r.fn) std::printf("  %s\n", r.why.c_str());
    }
    {
        // Spelled, but named by no code.
        Arena a;
        a.Literal(method, true);
        CHECK(!ue3::FindTextUser(a, a.module, a, method).fn);
        CHECK(!ue3::FindTextUser(a, a.module, a, "reticuleManager.displayHitMarker").fn);
    }
}

// A native's exec in the shape FindExecVirtual matches, handing on a pointer:
// the argument read off the frame through the native table into a stack slot,
// then the method called through the object's vtable at +0x100 with it in rdx.
const std::vector<std::uint8_t> kPointerArgExec = {
    0x48, 0x8B, 0xF1,                    // mov rsi, rcx: the object
    0x4C, 0x8D, 0x44, 0x24, 0x30,        // lea r8, [rsp+30h]
    0x41, 0xFF, 0x14, 0xC1,              // call [r9+rax*8]: the argument read off the frame
    0x48, 0x8B, 0x54, 0x24, 0x30,        // mov rdx, [rsp+30h]
    0x48, 0x8B, 0x06,                    // mov rax, [rsi]
    0xFF, 0x90, 0x00, 0x01, 0x00, 0x00,  // call [rax+100h]
    0xC3,                                // ret
};
// In it: the ModRM of mov rsi, rcx, the disp8 of mov rdx, [rsp+30h], where
// call [rax+100h] starts, and how many bytes the ret that ends it takes.
constexpr std::size_t kPointerExecObject = 2, kPointerExecArgument = 16, kPointerExecCall = 20, kPointerExecRet = 1;

// A native's exec in the shape FindExecVirtual matches, handing on a float:
// the argument read off the frame into a stack slot, cleared there first,
// then handed to the vtable +0x110 method in xmm1.
const std::vector<std::uint8_t> kFloatArgExec = {
    0x48, 0x8B, 0xD9,                    // mov rbx, rcx: the object
    0x0F, 0x57, 0xC0,                    // xorps xmm0, xmm0
    0xF3, 0x0F, 0x11, 0x44, 0x24, 0x40,  // movss [rsp+40h], xmm0: the argument's slot, cleared
    0x4C, 0x8D, 0x44, 0x24, 0x40,        // lea r8, [rsp+40h]
    0x41, 0xFF, 0x14, 0xC1,              // call [r9+rax*8]: the argument read off the frame
    0x48, 0x8B, 0x03,                    // mov rax, [rbx]
    0xF3, 0x0F, 0x10, 0x4C, 0x24, 0x40,  // movss xmm1, [rsp+40h]
    0xFF, 0x90, 0x10, 0x01, 0x00, 0x00,  // call [rax+110h]
    0xC3,                                // ret
};
// In it: the disp8 of movss xmm1, [rsp+40h], and the instruction after it.
constexpr std::size_t kFloatExecArgument = 29, kFloatExecAfterArgument = 30;

void TestExecVirtual() {
    std::printf("-- a native's exec calling its C++ method through the vtable\n");
    {
        Arena a;
        const ue3::ExecVirtualResult r = ue3::FindExecVirtual(a, a, a.Function(kPointerArgExec));
        CHECK(r.slot.has_value());
        if (r.slot) CHECK_EQ(*r.slot, 0x100u);
        CHECK(r.argument == ue3::ExecVirtualResult::Argument::Pointer);
    }
    {
        Arena a;
        const ue3::ExecVirtualResult r = ue3::FindExecVirtual(a, a, a.Function(kFloatArgExec));
        CHECK(r.slot.has_value());
        if (r.slot) CHECK_EQ(*r.slot, 0x110u);
        CHECK(r.argument == ue3::ExecVirtualResult::Argument::Float);
        if (!r.slot) std::printf("  why: %s\n", r.why.c_str());
    }
    {
        // xmm1 loaded from another slot than the argument read off the frame.
        std::vector<std::uint8_t> body = kFloatArgExec;
        body[kFloatExecArgument] = 0x38;
        Arena a;
        CHECK(!ue3::FindExecVirtual(a, a, a.Function(body)).slot);
    }
    {
        // The float worked on before the call (addss xmm1, xmm0 in front of it).
        const auto after = kFloatArgExec.begin() + kFloatExecAfterArgument;
        std::vector<std::uint8_t> body(kFloatArgExec.begin(), after);
        for (const std::uint8_t b : std::initializer_list<std::uint8_t>{0xF3, 0x0F, 0x58, 0xC8}) body.push_back(b);  // addss xmm1, xmm0
        body.insert(body.end(), after, kFloatArgExec.end());
        Arena a;
        const ue3::ExecVirtualResult r = ue3::FindExecVirtual(a, a, a.Function(body));
        CHECK(!r.slot && r.why.find("floating point") != std::string::npos);
    }
    {
        // A float zero in xmm2 handed on as well (xorps xmm2, xmm2 in front of the call).
        const auto after = kFloatArgExec.begin() + kFloatExecAfterArgument;
        std::vector<std::uint8_t> body(kFloatArgExec.begin(), after);
        for (const std::uint8_t b : std::initializer_list<std::uint8_t>{0x0F, 0x57, 0xD2}) body.push_back(b);  // xorps xmm2, xmm2
        body.insert(body.end(), after, kFloatArgExec.end());
        Arena a;
        const ue3::ExecVirtualResult r = ue3::FindExecVirtual(a, a, a.Function(body));
        CHECK(!r.slot && r.why.find("float zero") != std::string::npos);
    }
    {
        // The object overwritten before the call (mov rsi, rdx in place of
        // mov rsi, rcx): what rsi points at is not the object's vtable.
        std::vector<std::uint8_t> body = kPointerArgExec;
        body[kPointerExecObject] = 0xF2;
        Arena a;
        const ue3::ExecVirtualResult r = ue3::FindExecVirtual(a, a, a.Function(body));
        CHECK(!r.slot && !r.why.empty());
    }
    // rax written between the vtable's load and the call through it, by the
    // accumulator's short add (add rax, 8) and by pop rax: what the call goes
    // through is not the object's vtable.
    for (const std::vector<std::uint8_t>& write : {std::vector<std::uint8_t>{0x48, 0x05, 0x08, 0x00, 0x00, 0x00},  // add rax, 8
                                                    std::vector<std::uint8_t>{0x58}}) {                               // pop rax
        std::vector<std::uint8_t> body(kPointerArgExec.begin(), kPointerArgExec.begin() + kPointerExecCall);
        body.insert(body.end(), write.begin(), write.end());
        body.insert(body.end(), kPointerArgExec.begin() + kPointerExecCall, kPointerArgExec.end());
        Arena a;
        CHECK(!ue3::FindExecVirtual(a, a, a.Function(body)).slot);
    }
    {
        // Two calls through the vtable: which one is the method is not known.
        std::vector<std::uint8_t> body(kPointerArgExec.begin(), kPointerArgExec.end() - kPointerExecRet);
        for (const std::uint8_t b : std::initializer_list<std::uint8_t>{0x48, 0x8B, 0x06,                     // mov rax, [rsi]
                                                                        0xFF, 0x90, 0x08, 0x01, 0x00, 0x00})  // call [rax+108h]
            body.push_back(b);
        body.insert(body.end(), kPointerArgExec.end() - kPointerExecRet, kPointerArgExec.end());
        Arena a;
        const ue3::ExecVirtualResult r = ue3::FindExecVirtual(a, a, a.Function(body));
        CHECK(!r.slot);
    }
    {
        // rdx loaded from another stack slot than the argument read off the
        // frame: the method is not handed the argument.
        std::vector<std::uint8_t> body = kPointerArgExec;
        body[kPointerExecArgument] = 0x38;
        Arena a;
        CHECK(!ue3::FindExecVirtual(a, a, a.Function(body)).slot);
    }
    {
        // A float handled on the way (movss xmm1, [rsp+0x28] put in front).
        std::vector<std::uint8_t> body = {0xF3, 0x0F, 0x10, 0x4C, 0x24, 0x28};  // movss xmm1, [rsp+0x28]
        body.insert(body.end(), kPointerArgExec.begin(), kPointerArgExec.end());
        Arena a;
        const ue3::ExecVirtualResult r = ue3::FindExecVirtual(a, a, a.Function(body));
        CHECK(!r.slot && r.why.find("floating point") != std::string::npos);
    }
    {
        // A script function's exec, which calls nothing through the object.
        Arena a;
        const ue3::ExecVirtualResult r =
            ue3::FindExecVirtual(a, a,
                                 a.Function({0x48, 0x8B, 0x42, 0x24,  // mov rax, [rdx+0x24]
                                             0x48, 0xFF, 0xC0,        // inc rax
                                             0xC3}));                 // ret
        CHECK(!r.slot);
    }
}

void TestVirtualViewPoint() {
    std::printf("-- virtual GetPlayerViewPoint\n");
    for (const VirtualShape shape : {VirtualShape::ThroughRcx, VirtualShape::ThroughRsi}) {
        Arena a;
        const VirtualPlant p = PlantVirtual(a, shape, 0x500, true);
        const ue3::Result r = ue3::Discover(a, a.module, a);
        CHECK(r.found.has_value());
        if (!r.found) {
            std::printf("  %s\n", r.why.c_str());
            continue;
        }
        CHECK_EQ(r.found->calcSceneView, p.calcSceneView);
        CHECK_EQ(r.found->getPlayerViewPoint, std::uintptr_t{0});
        CHECK_EQ(r.found->viewPointSlot, 0x500u);
        CHECK_EQ(r.found->viewPointReturn, p.viewPointReturn);

        // A controller whose vtable holds a function at the slot, and one whose does not.
        const std::uintptr_t viewPoint = a.Function({0xC3});
        const std::uintptr_t vtable = a.Data(0x800);
        a.Put(vtable + 0x500, viewPoint);
        const std::uintptr_t controller = a.Heap(0x100);
        a.Put(controller, vtable);
        CHECK_EQ(ue3::ViewPointThrough(a, a.module, controller, 0x500), viewPoint);
        a.Put(vtable + 0x500, a.Heap(8));
        CHECK_EQ(ue3::ViewPointThrough(a, a.module, controller, 0x500), std::uintptr_t{0});
    }
    {
        Arena a;
        PlantVirtual(a, VirtualShape::OtherObject, 0x500, true);
        const ue3::Result r = ue3::Discover(a, a.module, a);
        CHECK(!r.found && !r.retry);
    }
    {
        Arena a;
        PlantVirtual(a, VirtualShape::ThroughRcx, 0x790, true);
        const ue3::Result r = ue3::Discover(a, a.module, a);
        CHECK(!r.found && !r.retry);
        // The slot is named as a slot, not as an address in the module.
        CHECK(r.why.find("vtable slot 0x500,") != std::string::npos);
    }
    {
        Arena a;
        PlantVirtual(a, VirtualShape::ThroughRcx, 0x500, false);
        const ue3::Result r = ue3::Discover(a, a.module, a);
        CHECK(!r.found && r.retry);
    }
}

// What CalcSceneView does about the view point in the event plant, and what
// is changed to check each part of the match.
enum class EventShape { Copied, NoFunctionFromCall, OtherObject, RotationMisread };

struct EventViewPointPlant {
    std::uintptr_t calcSceneView = 0, viewPointReturn = 0;
};

// native -> thunk -> implementation -> CalcSceneView, which raises the
// GetPlayerViewPoint event with a copy of its FVector& and FRotator&: the
// variant Discover also accepts, which Mass Effect Legendary Edition's build
// uses. In the shape Discover matches: ProcessEvent read from the vtable of
// the controller, here in rdi, at +0x300 into rbx, the function to raise found
// by a call, then call rbx with the block in r8, and the block's vector and
// rotator copied back out through r13 and r15. The slot and the block's place
// are this test's own.
EventViewPointPlant PlantEventViewPoint(Arena& a, EventShape shape) {
    const std::uintptr_t findFunction = a.Function({0x33, 0xC0,   // xor eax, eax
                                                    0xC3});       // ret
    std::vector<std::uint8_t> calc = {
        0x4D, 0x8B, 0xE8,                          // mov r13, r8
        0x4D, 0x8B, 0xF9,                          // mov r15, r9
        0x48, 0x8B, 0x07,                          // mov rax, [rdi]
        0x48, 0x8B, 0x98, 0x00, 0x03, 0x00, 0x00,  // mov rbx, [rax+300h]
        0xE8, 0, 0, 0, 0,                          // call FindFunction
        0x4C, 0x8D, 0x45, 0xE0,                    // lea r8, [rbp-20h]
    };
    const std::size_t findAt = 16;
    if (shape == EventShape::NoFunctionFromCall) calc.insert(calc.end(), {0x48, 0x8B, 0xD6});  // mov rdx, rsi
    else calc.insert(calc.end(), {0x48, 0x8B, 0xD0});                                          // mov rdx, rax
    if (shape == EventShape::OtherObject) calc.insert(calc.end(), {0x48, 0x8B, 0xCE});  // mov rcx, rsi
    else calc.insert(calc.end(), {0x48, 0x8B, 0xCF});                                   // mov rcx, rdi
    calc.insert(calc.end(), {0xFF, 0xD3});  // call rbx
    const std::size_t after = calc.size();
    calc.insert(calc.end(), {
        0xF2, 0x0F, 0x10, 0x45, 0xE0,              // movsd xmm0, [rbp-20h]
        0xF2, 0x41, 0x0F, 0x11, 0x45, 0x00,        // movsd [r13], xmm0
        0xF2, 0x0F, 0x10, 0x45,                    // movsd xmm0, [rbp-14h], or [rbp-18h] misread
        static_cast<std::uint8_t>(shape == EventShape::RotationMisread ? 0xE8 : 0xEC),
        0xF2, 0x41, 0x0F, 0x11, 0x07,              // movsd [r15], xmm0
        0xC3,                                      // ret
    });
    EventViewPointPlant p;
    p.calcSceneView = a.Function(calc);
    PatchCall(a, p.calcSceneView, findAt, findFunction);
    p.viewPointReturn = p.calcSceneView + after;
    const std::vector<std::uint8_t> caller = {
        0x48, 0x83, 0xEC, 0x28,  // sub rsp, 28h
        0xE8, 0, 0, 0, 0,        // call
        0x48, 0x83, 0xC4, 0x28,  // add rsp, 28h
        0xC3,                    // ret
    };
    const std::uintptr_t impl = a.Function(caller);
    PatchCall(a, impl, 4, p.calcSceneView);
    const std::uintptr_t thunk = a.Function(caller);
    PatchCall(a, thunk, 4, impl);
    const std::uintptr_t deProject = a.Data(16);
    // UTF-16 with an "int" prefix, a spelling Discover also accepts.
    a.Put(deProject, a.Literal("intULocalPlayerexecDeProject", true));
    a.Put(deProject + 8, thunk);
    return p;
}

void TestEventViewPoint() {
    std::printf("-- x64 CalcSceneView raising the GetPlayerViewPoint event itself\n");
    {
        Arena a;
        const EventViewPointPlant p = PlantEventViewPoint(a, EventShape::Copied);
        const ue3::Result r = ue3::Discover(a, a.module, a);
        CHECK(r.found.has_value());
        if (r.found) {
            CHECK(r.found->viewPointEvent);
            CHECK_EQ(r.found->calcSceneView, p.calcSceneView);
            CHECK_EQ(r.found->viewPointReturn, p.viewPointReturn);
            CHECK_EQ(r.found->viewPointSlot, 0x300u);
            CHECK_EQ(r.found->getPlayerViewPoint, std::uintptr_t{0});
        } else {
            std::printf("  %s\n", r.why.c_str());
        }
    }
    // The call is not ProcessEvent's when what it runs is not what the call
    // before found, or it is not made on the object whose vtable it reads.
    for (const EventShape shape : {EventShape::NoFunctionFromCall, EventShape::OtherObject}) {
        Arena a;
        PlantEventViewPoint(a, shape);
        const ue3::Result r = ue3::Discover(a, a.module, a);
        CHECK(!r.found && !r.retry);
        CHECK(r.why.find("is not ProcessEvent") != std::string::npos);
    }
    // The rotation copied back from anywhere but 12 bytes into the block is not
    // the event's FRotator.
    {
        Arena a;
        PlantEventViewPoint(a, EventShape::RotationMisread);
        const ue3::Result r = ue3::Discover(a, a.module, a);
        CHECK(!r.found && !r.retry);
        CHECK(r.why.find("raises an event") != std::string::npos);
    }
}
#else

using Bytes = std::vector<std::uint8_t>;

Bytes Le32(std::uint32_t v) {
    return {static_cast<std::uint8_t>(v), static_cast<std::uint8_t>(v >> 8), static_cast<std::uint8_t>(v >> 16),
            static_cast<std::uint8_t>(v >> 24)};
}

Bytes Cat(std::initializer_list<Bytes> parts) {
    Bytes out;
    for (const Bytes& p : parts) out.insert(out.end(), p.begin(), p.end());
    return out;
}

// A script native, {name, function} in the engine's table.
void Register(Arena& a, const char* name, std::uintptr_t fn) {
    const std::uintptr_t entry = a.Data(8);
    a.Put(entry, a.Literal(name, false));
    a.Put(entry + 4, fn);
}

// Aliens: Colonial Marines keeps a code address right before each native's
// name; relocated to a base above 16 MB, its high byte is not 0.
void RegisterAfterAddress(Arena& a, const char* name, std::uintptr_t fn) {
    const std::uintptr_t literal = a.Literal(name, false);
    a.PutBytes(literal - 2, {0x3F, 0x01});
    const std::uintptr_t entry = a.Data(8);
    a.Put(entry, literal);
    a.Put(entry + 4, fn);
}

// AActor::execTrace in a 32-bit build, in the shapes FindLineCheck matches:
// the frame, TRACE_World or the actors' flags chosen on a branch, the
// FCheckResult seeded as its constructor seeds it (Time 1.0 and Item -1 past
// Normal), and the line check's thiscall with the world in ecx and seven
// stack arguments, then the copies out of its FCheckResult. The frame sizes
// and stack offsets are this test's own.
struct TraceSite {
    const char* label;
    Bytes prologue;
    std::uint8_t flagsInto;  // mov r32, imm32 opcode for the register execTrace builds the flags in
    Bytes frame;             // after the flags, before the site
    Bytes site;
    std::size_t world;  // where in `site` the disp32 of mov ecx,[GWorld] is
    std::size_t call;   // where in `site` the E8 is
    Bytes epilogue;
};

// The frame addressed through ebp, the hit copied out through execTrace's
// pointer parameters: the variant FindLineCheck also accepts, which
// Dishonored's build uses.
const TraceSite kEbpFrame{
    "a frame through ebp, the hit out through pointers",
    {
        0x55,                                // push ebp
        0x8B, 0xEC,                          // mov ebp, esp
        0x81, 0xEC, 0xE0, 0x00, 0x00, 0x00,  // sub esp, 0E0h
        0x53,                                // push ebx
        0x57,                                // push edi
        0x8B, 0xF9,                          // mov edi, ecx: the actor
        0x33, 0xDB,                          // xor ebx, ebx
    },
    0xB8,
    {
        0xC7, 0x45, 0xAC, 0x00, 0x00, 0x80, 0x3F,                    // mov dword [ebp-54h], 1.0f: End's Y, past the hit
        0xC7, 0x85, 0x60, 0xFF, 0xFF, 0xFF, 0x00, 0x00, 0x80, 0x3F,  // mov dword [ebp-0A0h], 1.0f
        0x83, 0xC9, 0xFF,                                            // or ecx, -1
        0x89, 0x8D, 0x64, 0xFF, 0xFF, 0xFF,                          // mov [ebp-9Ch], ecx
    },
    {
        0x53,                                // push ebx: a null
        0x8D, 0x4D, 0xC8,                    // lea ecx, [ebp-38h]: the extent
        0x51,                                // push ecx
        0x50,                                // push eax: the flags
        0x8D, 0x55, 0xB8,                    // lea edx, [ebp-48h]: Start
        0x52,                                // push edx
        0x8D, 0x55, 0xA8,                    // lea edx, [ebp-58h]: End
        0x52,                                // push edx
        0x57,                                // push edi
        0x8B, 0x0D, 0x00, 0x00, 0x00, 0x00,  // mov ecx, [GWorld]
        0x8D, 0x85, 0x40, 0xFF, 0xFF, 0xFF,  // lea eax, [ebp-0C0h]: the FCheckResult
        0x50,                                // push eax
        0xE8, 0x00, 0x00, 0x00, 0x00,        // call the line check
        0x8B, 0x45, 0xEC,                    // mov eax, [ebp-14h]: HitActor&
        0x8B, 0x8D, 0x44, 0xFF, 0xFF, 0xFF,  // mov ecx, [ebp-0BCh]: the hit's actor
        0x89, 0x08,                          // mov [eax], ecx
        0x8B, 0x45, 0xE4,                    // mov eax, [ebp-1Ch]: HitLocation&
        0x8B, 0x8D, 0x48, 0xFF, 0xFF, 0xFF,  // mov ecx, [ebp-0B8h]: Location
        0x89, 0x08,                          // mov [eax], ecx
        0x8B, 0x8D, 0x4C, 0xFF, 0xFF, 0xFF,  // mov ecx, [ebp-0B4h]
        0x89, 0x48, 0x04,                    // mov [eax+4], ecx
        0x8B, 0x8D, 0x50, 0xFF, 0xFF, 0xFF,  // mov ecx, [ebp-0B0h]
        0x89, 0x48, 0x08,                    // mov [eax+8], ecx
        0x8B, 0x45, 0xE8,                    // mov eax, [ebp-18h]: HitNormal&
        0x8B, 0x8D, 0x54, 0xFF, 0xFF, 0xFF,  // mov ecx, [ebp-0ACh]: Normal
        0x89, 0x08,                          // mov [eax], ecx
        0x8B, 0x8D, 0x58, 0xFF, 0xFF, 0xFF,  // mov ecx, [ebp-0A8h]
        0x89, 0x48, 0x04,                    // mov [eax+4], ecx
        0x8B, 0x8D, 0x5C, 0xFF, 0xFF, 0xFF,  // mov ecx, [ebp-0A4h]
        0x89, 0x48, 0x08,                    // mov [eax+8], ecx
    },
    17,
    28,
    {
        0x5F,              // pop edi
        0x5B,              // pop ebx
        0xC9,              // leave
        0xC2, 0x08, 0x00,  // ret 8
    },
};

// The frame addressed through esp, the hit copied into vectors of execTrace's
// own frame: the variant FindLineCheck also accepts, which Arkham City's build
// uses.
const TraceSite kEspFrame{
    "a frame through esp, the hit into its own frame",
    {
        0x81, 0xEC, 0x00, 0x01, 0x00, 0x00,  // sub esp, 100h
        0x53,                                // push ebx
        0x56,                                // push esi
        0x8B, 0xF1,                          // mov esi, ecx: the actor
        0x33, 0xDB,                          // xor ebx, ebx
    },
    0xBA,
    {
        0x8D, 0x84, 0x24, 0xE0, 0x00, 0x00, 0x00,  // lea eax, [esp+0E0h]: its own HitLocation
        0x89, 0x44, 0x24, 0x18,                    // mov [esp+18h], eax
        0x8D, 0x84, 0x24, 0xEC, 0x00, 0x00, 0x00,  // lea eax, [esp+0ECh]: its own HitNormal
        0x89, 0x44, 0x24, 0x1C,                    // mov [esp+1Ch], eax
        0xC7, 0x44, 0x24, 0x60, 0x00, 0x00, 0x80, 0x3F,  // mov dword [esp+60h], 1.0f: the hit is at esp+40h
        0xC7, 0x44, 0x24, 0x64, 0xFF, 0xFF, 0xFF, 0xFF,  // mov dword [esp+64h], -1
    },
    {
        0x53,                                      // push ebx: a null
        0x8D, 0x84, 0x24, 0xC4, 0x00, 0x00, 0x00,  // lea eax, [esp+0C4h]: the extent
        0x50,                                      // push eax
        0x52,                                      // push edx: the flags
        0x8D, 0x84, 0x24, 0xBC, 0x00, 0x00, 0x00,  // lea eax, [esp+0BCh]: Start
        0x50,                                      // push eax
        0x8D, 0x84, 0x24, 0xB0, 0x00, 0x00, 0x00,  // lea eax, [esp+0B0h]: End
        0x50,                                      // push eax
        0x56,                                      // push esi
        0x8D, 0x44, 0x24, 0x58,                    // lea eax, [esp+58h]: the FCheckResult
        0x50,                                      // push eax
        0x8B, 0x0D, 0x00, 0x00, 0x00, 0x00,        // mov ecx, [GWorld]
        0xE8, 0x00, 0x00, 0x00, 0x00,              // call the line check
        0x8B, 0x44, 0x24, 0x18,                    // mov eax, [esp+18h]
        0x8B, 0x4C, 0x24, 0x48,                    // mov ecx, [esp+48h]: Location
        0x89, 0x08,                                // mov [eax], ecx
        0x8B, 0x4C, 0x24, 0x4C,                    // mov ecx, [esp+4Ch]
        0x89, 0x48, 0x04,                          // mov [eax+4], ecx
        0x8B, 0x4C, 0x24, 0x50,                    // mov ecx, [esp+50h]
        0x89, 0x48, 0x08,                          // mov [eax+8], ecx
        0x8B, 0x44, 0x24, 0x1C,                    // mov eax, [esp+1Ch]
        0x8B, 0x4C, 0x24, 0x54,                    // mov ecx, [esp+54h]: Normal
        0x89, 0x08,                                // mov [eax], ecx
        0x8B, 0x4C, 0x24, 0x58,                    // mov ecx, [esp+58h]
        0x89, 0x48, 0x04,                          // mov [eax+4], ecx
        0x8B, 0x4C, 0x24, 0x5C,                    // mov ecx, [esp+5Ch]
        0x89, 0x48, 0x08,                          // mov [eax+8], ecx
    },
    34,
    38,
    {
        0x5E,                                // pop esi
        0x5B,                                // pop ebx
        0x81, 0xC4, 0x00, 0x01, 0x00, 0x00,  // add esp, 100h
        0xC2, 0x08, 0x00,                    // ret 8
    },
};

struct PlantedTrace {
    std::uintptr_t lineCheck = 0, gWorld = 0;
};

// Time 1.0 and Item -1, past a Normal at +0x14.
const std::vector<std::pair<std::int32_t, std::uint32_t>> kSeed32 = {{0x20, 0x3F800000u}, {0x24, 0xFFFFFFFFu}};

// execTrace planted as `site` has it, the line check popping `pops` bytes.
// With `throughLocal` it moves `flags` into a local and loads them from there,
// in a test-picked slot.
PlantedTrace PlantTrace(Arena& a, const TraceSite& site, std::uint32_t flags, bool registered = true,
                        std::uint16_t pops = 0x1C, bool throughLocal = false) {
    PlantedTrace p;
    p.lineCheck = a.Function({0x31, 0xC0,                                                                    // xor eax, eax
                              0xC2, static_cast<std::uint8_t>(pops), static_cast<std::uint8_t>(pops >> 8)});  // ret pops
    p.gWorld = a.Data(4);
    const auto into = static_cast<std::uint8_t>(0x44 | (site.flagsInto - 0xB8) << 3);
    const Bytes build = throughLocal ? Cat({{0xC7, 0x44, 0x24, 0x10}, Le32(flags),  // mov dword [esp+10h], flags
                                            {0x8B, into, 0x24, 0x10}})              // mov r32, [esp+10h]
                                     : Cat({{site.flagsInto}, Le32(flags)});        // mov r32, flags
    // test ebx, ebx; je to the flags; mov r32, 20BFh; jmp past the flags; the flags
    Bytes body = Cat({site.prologue, {0x85, 0xDB, 0x74, 0x07, site.flagsInto}, Le32(0x20BF),
                      {0xEB, static_cast<std::uint8_t>(build.size())}, build, site.frame});
    const std::size_t at = body.size();
    body = Cat({body, site.site, site.epilogue});
    const std::uintptr_t fn = a.Function(body);
    a.Put<std::uint32_t>(fn + at + site.world, static_cast<std::uint32_t>(p.gWorld));
    PatchCall(a, fn, at + site.call, p.lineCheck);
    Register(a, "AActorexecTrace", registered ? fn : 0);
    return p;
}

void TestLineCheck(const TraceSite& site) {
    std::printf("-- line check, %s\n", site.label);
    Arena a;
    const PlantedTrace p = PlantTrace(a, site, ue3::kTraceWorld);
    const ue3::LineCheckResult r = ue3::FindLineCheck(a, a.module, a);
    CHECK(r.found.has_value());
    if (!r.found) {
        std::printf("  %s\n", r.why.c_str());
        return;
    }
    CHECK_EQ(r.found->fn, p.lineCheck);
    CHECK_EQ(r.found->gWorld, p.gWorld);
    CHECK_EQ(r.found->location, 0x8);
    CHECK_EQ(r.found->normal, 0x14);
    CHECK(r.found->seed == kSeed32);
    CHECK_EQ(r.found->traceActors, 0x20BFu);
    CHECK_EQ(r.found->tail.size(), std::size_t{2});
    if (r.found->tail.size() == 2) {
        CHECK(r.found->tail[0].kind == ue3::LineCheck::Arg::Kind::Extent);
        CHECK(r.found->tail[1].kind == ue3::LineCheck::Arg::Kind::Value);
        CHECK_EQ(r.found->tail[1].value, 0u);
    }
}

// AActor::execTrace whose line check takes an eighth argument, a TArray in
// execTrace's frame that it fills only under trace flag 0x40000000, and which
// copies the hit out through xmm0 after a conditional call made with GWorld in
// ecx too: the variant FindLineCheck also accepts, which Aliens: Colonial
// Marines' build uses. In the shape FindLineCheck matches, with a frame and
// offsets of this test's own.
void TestLineCheckWithList() {
    std::printf("-- line check, with a list as an eighth argument\n");
    Arena a;
    const std::uintptr_t lineCheck = a.Function({0x31, 0xC0,          // xor eax, eax
                                                 0xC2, 0x20, 0x00});  // ret 20h
    const std::uintptr_t after = a.Function({0x31, 0xC0,          // xor eax, eax
                                             0xC2, 0x04, 0x00});  // ret 4
    const std::uintptr_t gWorld = a.Data(4);
    const Bytes prologue = {
        0x55,                                // push ebp
        0x8B, 0xEC,                          // mov ebp, esp
        0x81, 0xEC, 0xD0, 0x00, 0x00, 0x00,  // sub esp, 0D0h
        0x56,                                // push esi
        0x8B, 0xF1,                          // mov esi, ecx: the actor
        0xBA,                                // mov edx, the flags
    };
    const Bytes site = {
        0x8D, 0x4D, 0xD8,                                // lea ecx, [ebp-28h]
        0x51,                                            // push ecx: the TArray
        0x6A, 0x00,                                      // push 0
        0x8D, 0x45, 0xC8,                                // lea eax, [ebp-38h]: the extent
        0x50,                                            // push eax
        0x52,                                            // push edx: the flags
        0x8D, 0x45, 0xB8,                                // lea eax, [ebp-48h]: Start
        0x50,                                            // push eax
        0x8D, 0x45, 0xA8,                                // lea eax, [ebp-58h]: End
        0x50,                                            // push eax
        0x56,                                            // push esi
        0x8D, 0x85, 0x50, 0xFF, 0xFF, 0xFF,              // lea eax, [ebp-0B0h]: the FCheckResult
        0x50,                                            // push eax
        0x8B, 0x0D, 0x00, 0x00, 0x00, 0x00,              // mov ecx, [GWorld]
        0xE8, 0x00, 0x00, 0x00, 0x00,                    // call the line check
        0x83, 0x7D, 0xDC, 0x00,                          // cmp dword [ebp-24h], 0: did it fill the TArray
        0x74, 0x0F,                                      // je over the call
        0x8D, 0x45, 0xD8,                                // lea eax, [ebp-28h]
        0x50,                                            // push eax
        0x8B, 0x0D, 0x00, 0x00, 0x00, 0x00,              // mov ecx, [GWorld]
        0xE8, 0x00, 0x00, 0x00, 0x00,                    // call with the TArray
        0x8B, 0x45, 0xF0,                                // mov eax, [ebp-10h]: HitLocation&
        0xF3, 0x0F, 0x10, 0x85, 0x58, 0xFF, 0xFF, 0xFF,  // movss xmm0, [ebp-0A8h]: Location
        0xF3, 0x0F, 0x11, 0x00,                          // movss [eax], xmm0
        0xF3, 0x0F, 0x10, 0x85, 0x5C, 0xFF, 0xFF, 0xFF,  // movss xmm0, [ebp-0A4h]
        0xF3, 0x0F, 0x11, 0x40, 0x04,                    // movss [eax+4], xmm0
        0xF3, 0x0F, 0x10, 0x85, 0x60, 0xFF, 0xFF, 0xFF,  // movss xmm0, [ebp-0A0h]
        0xF3, 0x0F, 0x11, 0x40, 0x08,                    // movss [eax+8], xmm0
        0x8B, 0x45, 0xEC,                                // mov eax, [ebp-14h]: HitNormal&
        0xF3, 0x0F, 0x10, 0x85, 0x64, 0xFF, 0xFF, 0xFF,  // movss xmm0, [ebp-9Ch]: Normal
        0xF3, 0x0F, 0x11, 0x00,                          // movss [eax], xmm0
        0xF3, 0x0F, 0x10, 0x85, 0x68, 0xFF, 0xFF, 0xFF,  // movss xmm0, [ebp-98h]
        0xF3, 0x0F, 0x11, 0x40, 0x04,                    // movss [eax+4], xmm0
        0xF3, 0x0F, 0x10, 0x85, 0x6C, 0xFF, 0xFF, 0xFF,  // movss xmm0, [ebp-94h]
        0xF3, 0x0F, 0x11, 0x40, 0x08,                    // movss [eax+8], xmm0
    };
    const Bytes epilogue = {
        0x5E,              // pop esi
        0xC9,              // leave
        0xC2, 0x08, 0x00,  // ret 8
    };
    const std::uintptr_t one = a.Data(4);
    a.Put(one, 1.0f);
    const Bytes seed = Cat({{0xF3, 0x0F, 0x10, 0x0D}, Le32(static_cast<std::uint32_t>(one)),  // movss xmm1, [1.0f]
                            {0xF3, 0x0F, 0x11, 0x8D, 0x70, 0xFF, 0xFF, 0xFF,                  // movss [ebp-90h], xmm1
                             0xC7, 0x85, 0x74, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}});   // mov dword [ebp-8Ch], -1
    const Bytes head = Cat({prologue, Le32(ue3::kTraceWorld), seed});
    const std::uintptr_t fn = a.Function(Cat({head, site, epilogue}));
    const std::uintptr_t at = fn + head.size();
    a.Put<std::uint32_t>(at + 29, static_cast<std::uint32_t>(gWorld));
    a.Put<std::uint32_t>(at + 50, static_cast<std::uint32_t>(gWorld));
    PatchCall(a, fn, head.size() + 33, lineCheck);
    PatchCall(a, fn, head.size() + 54, after);
    Register(a, "AActorexecTrace", fn);
    const ue3::LineCheckResult r = ue3::FindLineCheck(a, a.module, a);
    CHECK(r.found.has_value());
    if (!r.found) {
        std::printf("  %s\n", r.why.c_str());
        return;
    }
    CHECK_EQ(r.found->fn, lineCheck);
    CHECK_EQ(r.found->gWorld, gWorld);
    CHECK_EQ(r.found->location, 0x8);
    CHECK_EQ(r.found->normal, 0x14);
    CHECK(r.found->seed == kSeed32);
    // It builds TRACE_World alone.
    CHECK(r.found->traceActors == 0 && !r.found->actorsWhy.empty());
    CHECK_EQ(r.found->tail.size(), std::size_t{3});
    if (r.found->tail.size() == 3) {
        CHECK(r.found->tail[0].kind == ue3::LineCheck::Arg::Kind::Extent);
        CHECK(r.found->tail[1].kind == ue3::LineCheck::Arg::Kind::Value);
        CHECK_EQ(r.found->tail[1].value, 0u);
        // The TArray at ebp-28h: 2Ch below execTrace's entry, all of it scratch.
        CHECK(r.found->tail[2].kind == ue3::LineCheck::Arg::Kind::Buffer);
        CHECK_EQ(r.found->tail[2].value, 0x2Cu);
    }
}

// USeqAct_Trace::Activated in the shape FindTraceActionLineCheck matches:
// UWorld::SingleLineCheck with a Params block, the other line check it makes
// with no source actor, then Start taken from the hit's Location, component
// by component. Planted second of three functions in a vtable. The frame, its
// offsets and the action's fields are this test's own.
void TestTraceActionLineCheck() {
    std::printf("-- line check, USeqAct_Trace::Activated\n");
    const Bytes prologue = {
        0x55,                                // push ebp
        0x8B, 0xEC,                          // mov ebp, esp
        0x83, 0xE4, 0xF0,                    // and esp, -16
        0x81, 0xEC, 0xC0, 0x00, 0x00, 0x00,  // sub esp, 0C0h
        0x56,                                // push esi
        0x57,                                // push edi
        0x8B, 0xF1,                          // mov esi, ecx: the action
        0x33, 0xFF,                          // xor edi, edi
        0xC7, 0x44, 0x24, 0x70, 0x00, 0x00, 0x80, 0x3F,  // mov dword [esp+70h], 1.0f: the hit is at esp+50h
        0xC7, 0x44, 0x24, 0x74, 0xFF, 0xFF, 0xFF, 0xFF,  // mov dword [esp+74h], -1
        // Params at esp+0A0h, 0x50 past the hit: its filter, and a 1.0 above
        // it, are no part of the FCheckResult's seed.
        0xC7, 0x84, 0x24, 0xA8, 0x00, 0x00, 0x00, 0x9A, 0x23, 0x00, 0x00,  // mov dword [esp+0A8h], 239Ah
        0xC7, 0x84, 0x24, 0xAC, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x3F,  // mov dword [esp+0ACh], 1.0f
    };
    const Bytes site = {
        0x57,                                      // push edi: a null
        0xFF, 0x76, 0x60,                          // push dword [esi+60h]: the flags
        0x8D, 0x84, 0x24, 0xA8, 0x00, 0x00, 0x00,  // lea eax, [esp+0A8h]: Params
        0x50,                                      // push eax
        0x8D, 0x46, 0x70,                          // lea eax, [esi+70h]: the extent, in the action
        0x50,                                      // push eax
        0x8D, 0x44, 0x24, 0x40,                    // lea eax, [esp+40h]: Start
        0x50,                                      // push eax
        0x8D, 0x44, 0x24, 0x54,                    // lea eax, [esp+54h]: End
        0x50,                                      // push eax
        0x8B, 0x0D, 0x00, 0x00, 0x00, 0x00,        // mov ecx, [GWorld]
        0x8D, 0x44, 0x24, 0x68,                    // lea eax, [esp+68h]: the FCheckResult
        0x50,                                      // push eax
        0xE8, 0x00, 0x00, 0x00, 0x00,              // call UWorld::SingleLineCheck
    };
    const Bytes other = {
        0x57,                                // push edi: a null
        0x6A, 0x02,                          // push 2
        0x8D, 0x46, 0x70,                    // lea eax, [esi+70h]: the extent
        0x50,                                // push eax
        0x8D, 0x44, 0x24, 0x3C,              // lea eax, [esp+3Ch]: Start
        0x50,                                // push eax
        0x8D, 0x44, 0x24, 0x50,              // lea eax, [esp+50h]: End
        0x50,                                // push eax
        0x57,                                // push edi: no source actor
        0x8D, 0x44, 0x24, 0x68,              // lea eax, [esp+68h]: the FCheckResult
        0x50,                                // push eax
        0x8B, 0x0D, 0x00, 0x00, 0x00, 0x00,  // mov ecx, [GWorld]
        0xE8, 0x00, 0x00, 0x00, 0x00,        // call the other line check
    };
    const Bytes measure = {
        0xF3, 0x0F, 0x10, 0x44, 0x24, 0x58,  // movss xmm0, [esp+58h]: Location.X
        0xF3, 0x0F, 0x5C, 0x44, 0x24, 0x30,  // subss xmm0, [esp+30h]: less Start.X
        0xF3, 0x0F, 0x10, 0x4C, 0x24, 0x5C,  // movss xmm1, [esp+5Ch]
        0xF3, 0x0F, 0x5C, 0x4C, 0x24, 0x34,  // subss xmm1, [esp+34h]
        0xF3, 0x0F, 0x10, 0x54, 0x24, 0x60,  // movss xmm2, [esp+60h]
        0xF3, 0x0F, 0x5C, 0x54, 0x24, 0x38,  // subss xmm2, [esp+38h]
    };
    // Another compiler's, which keeps Location.X and measures a copy of it.
    const Bytes measureCopy = {
        0xF3, 0x0F, 0x10, 0x44, 0x24, 0x58,  // movss xmm0, [esp+58h]: Location.X
        0xF3, 0x0F, 0x10, 0x4C, 0x24, 0x60,  // movss xmm1, [esp+60h]
        0x0F, 0x28, 0xD0,                    // movaps xmm2, xmm0
        0xF3, 0x0F, 0x5C, 0x54, 0x24, 0x30,  // subss xmm2, [esp+30h]: less Start.X
        0xF3, 0x0F, 0x5C, 0x4C, 0x24, 0x38,  // subss xmm1, [esp+38h]
        0xF3, 0x0F, 0x10, 0x44, 0x24, 0x5C,  // movss xmm0, [esp+5Ch]
        0xF3, 0x0F, 0x5C, 0x44, 0x24, 0x34,  // subss xmm0, [esp+34h]
    };
    const Bytes epilogue = {
        0xC3,  // ret
    };
    struct Planted {
        std::uintptr_t vtable = 0, lineCheck = 0, gWorld = 0;
    };
    const auto plant = [&](Arena& a, const Bytes& measured) {
        Planted p;
        const Bytes callee = {
            0x31, 0xC0,        // xor eax, eax
            0xC2, 0x1C, 0x00,  // ret 1Ch
        };
        p.lineCheck = a.Function(callee);
        const std::uintptr_t stock = a.Function(callee);
        p.gWorld = a.Data(4);
        const Bytes body = Cat({prologue, site, other, measured, epilogue});
        const std::uintptr_t activated = a.Function(body);
        const std::size_t atSite = prologue.size(), atOther = atSite + site.size();
        a.Put<std::uint32_t>(activated + atSite + 28, static_cast<std::uint32_t>(p.gWorld));
        a.Put<std::uint32_t>(activated + atOther + 25, static_cast<std::uint32_t>(p.gWorld));
        PatchCall(a, activated, atSite + 37, p.lineCheck);
        PatchCall(a, activated, atOther + 29, stock);
        p.vtable = a.Data(16);
        a.Put<std::uint32_t>(p.vtable, static_cast<std::uint32_t>(a.Function({0xC3})));  // ret
        a.Put<std::uint32_t>(p.vtable + 4, static_cast<std::uint32_t>(activated));
        a.Put<std::uint32_t>(p.vtable + 8, static_cast<std::uint32_t>(a.Function({0x33, 0xC0,     // xor eax, eax
                                                                                  0xC3})));       // ret
        return p;
    };
    for (const Bytes& measured : {measure, measureCopy}) {
        Arena a;
        const Planted p = plant(a, measured);
        const ue3::LineCheckResult r = ue3::FindTraceActionLineCheck(a, a.module, p.vtable);
        CHECK(r.found.has_value());
        if (r.found) {
            CHECK_EQ(r.found->fn, p.lineCheck);
            CHECK_EQ(r.found->gWorld, p.gWorld);
            CHECK(r.found->params);
            CHECK_EQ(r.found->location, 0x8);
            CHECK_EQ(r.found->normal, 0x14);
            CHECK(r.found->seed == kSeed32);
            CHECK(r.found->seedWhy.empty());
            CHECK_EQ(r.found->tail.size(), std::size_t{1});
            if (r.found->tail.size() == 1) CHECK_EQ(r.found->tail[0].value, 0u);
        } else {
            std::printf("  %s\n", r.why.c_str());
        }
    }
    {
        // Nothing read from the hit tells where its Location is.
        Arena a;
        const Planted p = plant(a, {});
        const ue3::LineCheckResult r = ue3::FindTraceActionLineCheck(a, a.module, p.vtable);
        CHECK(!r.found && r.why.find("measures 0 vectors") != std::string::npos);
    }
    {
        Arena a;
        const std::uintptr_t vtable = a.Data(8);
        a.Put<std::uint32_t>(vtable, static_cast<std::uint32_t>(a.Function({0xC3})));
        const ue3::LineCheckResult r = ue3::FindTraceActionLineCheck(a, a.module, vtable);
        CHECK(!r.found && !r.retry);
    }
}

// UGFxObject::GetPosition and SetPosition, the DisplayInfo getter behind
// them, and the Scaleform matrix getters it leads to, in the shapes
// FindGfxPosition matches, with fields of this test's own; a second recursive
// walk of the parent that copies no matrix stands beside the world getter.
void TestGfxPosition() {
    std::printf("-- Scaleform position, UGFxObject\n");
    const auto call = [](Arena& a, std::uintptr_t fn, std::size_t at, std::uintptr_t target) { PatchCall(a, fn, at, target); };
    const auto plant = [&](Arena& a, bool twoSets, bool stackChecked = false) {
        struct P {
            std::uintptr_t get = 0, set = 0, resolve = 0, proj = 0, view = 0, world = 0;
        } p;
        const std::uintptr_t ctor = a.Function({0xC3});                // ret
        p.resolve = a.Function({0xC2, 0x04, 0x00});                    // ret 4
        const auto getter = [&](std::uint8_t field) {
            return a.Function(Cat({{0x56},                    // push esi
                                   {0x8B, 0xF1},              // mov esi, ecx
                                   {0x83, 0x7E, field, 0x00}, // cmp dword [esi+field], 0
                                   {0x75, 0x03},              // jne +3
                                   {0x8B, 0x76, 0x30},        // mov esi, [esi+30h]: the parent
                                   {0x8B, 0x46, field},       // mov eax, [esi+field]
                                   {0x5E},                    // pop esi
                                   {0xC2, 0x04, 0x00}}));     // ret 4
        };
        p.proj = getter(0x70);
        p.view = getter(0x74);
        const Bytes info = Cat({{0xE8, 0, 0, 0, 0},              // call resolve
                                {0x6A, 0x00},                    // push 0
                                {0xE8, 0, 0, 0, 0},              // call proj
                                {0xBA, 0x00, 0x10, 0x00, 0x00},  // mov edx, 1000h
                                {0x6A, 0x00},                    // push 0
                                {0xE8, 0, 0, 0, 0},              // call view
                                {0xB9, 0x00, 0x20, 0x00, 0x00},  // mov ecx, 2000h
                                {0xC2, 0x08, 0x00}});            // ret 8
        const std::uintptr_t getInfo = a.Function(info);
        call(a, getInfo, 0, p.resolve);
        call(a, getInfo, 7, p.proj);
        call(a, getInfo, 19, p.view);
        const std::uintptr_t setInfo = a.Function({0xC2, 0x08, 0x00});  // ret 8
        // `mov` is mov eax, 1 for GetPosition or mov edx, 3 for SetPosition.
        const std::uintptr_t stackCheck = a.Function({0xC3});  // ret
        const auto position = [&](std::uintptr_t infoFn, const Bytes& mov) {
            if (stackChecked) {
                const Bytes checked = Cat({{0xE8, 0, 0, 0, 0},  // call ctor
                                           {0xE8, 0, 0, 0, 0},  // call ctor
                                           {0x8B, 0x46, 0x3C},  // mov eax, [esi+3Ch]
                                           {0x24, 0x8F},        // and al, 8Fh
                                           {0x3C, 0x08},        // cmp al, 8
                                           mov,
                                           {0xE8, 0, 0, 0, 0},  // call info
                                           {0x33, 0xCC},        // xor ecx, esp
                                           {0xE8, 0, 0, 0, 0},  // call stackCheck
                                           {0xC2, 0x08, 0x00}});  // ret 8
                const std::uintptr_t fn = a.Function(checked);
                call(a, fn, 0, ctor);
                call(a, fn, 5, ctor);
                call(a, fn, 17 + mov.size(), infoFn);
                call(a, fn, 24 + mov.size(), stackCheck);
                return fn;
            }
            const Bytes body = Cat({{0xE8, 0, 0, 0, 0},  // call ctor
                                    {0xE8, 0, 0, 0, 0},  // call ctor
                                    {0x8B, 0x4E, 0x3C},  // mov ecx, [esi+3Ch]: the value's type
                                    {0x80, 0xE1, 0x8F},  // and cl, 8Fh
                                    {0x80, 0xF9, 0x08},  // cmp cl, 8
                                    mov,
                                    {0xE8, 0, 0, 0, 0},  // call info
                                    {0xC2, 0x08, 0x00}});  // ret 8
            const std::uintptr_t fn = a.Function(body);
            call(a, fn, 0, ctor);
            call(a, fn, 5, ctor);
            call(a, fn, 19 + mov.size(), infoFn);
            return fn;
        };
        p.get = position(getInfo, {0xB8, 0x01, 0x00, 0x00, 0x00});  // mov eax, 1
        p.set = position(setInfo, {0xBA, 0x03, 0x00, 0x00, 0x00});  // mov edx, 3
        const std::uintptr_t second = twoSets ? position(setInfo, {0xBA, 0x03, 0x00, 0x00, 0x00}) : 0;  // mov edx, 3
        const auto walk = [&](bool copies) {
            Bytes body = Cat({{0x56},                // push esi
                              {0x8B, 0xF1},          // mov esi, ecx
                              {0x8B, 0x4E, 0x30},    // mov ecx, [esi+30h]: the parent
                              {0xE8, 0, 0, 0, 0}});  // call self
            if (copies) body = Cat({body, {0xB9, 0x10, 0x00, 0x00, 0x00},  // mov ecx, 10h
                                          {0xF3, 0xA5}});                  // rep movsd
            body = Cat({body, {0x5E},                // pop esi
                              {0xC2, 0x04, 0x00}});  // ret 4
            const std::uintptr_t fn = a.Function(body);
            call(a, fn, 6, fn);
            return fn;
        };
        p.world = walk(true);
        const std::uintptr_t other = walk(false);
        Bytes callers;
        std::vector<std::uintptr_t> callees = {p.get, p.set, p.world, other};
        if (second) callees.push_back(second);
        for (std::size_t i = 0; i < callees.size(); ++i) callers = Cat({callers, {0xE8, 0, 0, 0, 0}});  // call
        callers.push_back(0xC3);  // ret
        const std::uintptr_t caller = a.Function(callers);
        for (std::size_t i = 0; i < callees.size(); ++i) call(a, caller, 5 * i, callees[i]);
        return p;
    };
    // The second is by a compiler that has each function check its stack as it ends.
    for (const bool stackChecked : {false, true}) {
        Arena a;
        const auto p = plant(a, false, stackChecked);
        const ue3::GfxResult r = ue3::FindGfxPosition(a, a.module);
        CHECK(r.found.has_value());
        if (r.found) {
            CHECK_EQ(r.found->getPosition, p.get);
            CHECK_EQ(r.found->setPosition, p.set);
            CHECK_EQ(r.found->valueOffset, 0x38);
            CHECK_EQ(r.found->resolveCharacter, p.resolve);
            CHECK_EQ(r.found->projectionMatrix, p.proj);
            CHECK_EQ(r.found->viewMatrix, p.view);
            CHECK_EQ(r.found->parentOffset, 0x30);
            CHECK_EQ(r.found->worldMatrix, p.world);
        } else {
            std::printf("  %s\n", r.why.c_str());
        }
    }
    {
        // Two functions of SetPosition's shape is one too many to choose from.
        Arena a;
        plant(a, true);
        const ue3::GfxResult r = ue3::FindGfxPosition(a, a.module);
        CHECK(!r.found && r.why.find("2 functions look like UGFxObject::SetPosition") != std::string::npos);
    }
    {
        Arena a;
        a.Function({0xC3});
        CHECK(!ue3::FindGfxPosition(a, a.module).found);
    }
}

// `site` with its mov ecx, [GWorld] replaced by `load`, whose disp32 or
// moffs32 for GWorld is at `world`.
TraceSite WithWorldLoad(const TraceSite& site, const Bytes& load, std::size_t world) {
    constexpr std::size_t kMovEcxBytes = 6;
    TraceSite out = site;
    const std::size_t at = site.world - 2;
    out.site.assign(site.site.begin(), site.site.begin() + at);
    out.site.insert(out.site.end(), load.begin(), load.end());
    out.site.insert(out.site.end(), site.site.begin() + at + kMovEcxBytes, site.site.end());
    out.world = at + world;
    out.call = site.call + load.size() - kMovEcxBytes;
    return out;
}

// The world reaching ecx through eax, which the compiler loads with the
// accumulator's own mov (A1 moffs32), and eax written by the accumulator's
// short forms on the way.
void TestLineCheckThroughEax() {
    std::printf("-- line check, the world loaded through eax\n");
    {
        Arena a;
        const PlantedTrace p = PlantTrace(a,
                                          WithWorldLoad(kEspFrame,
                                                        {0xA1, 0, 0, 0, 0,  // mov eax, [GWorld]
                                                         0x8B, 0xC8},       // mov ecx, eax
                                                        1),
                                          ue3::kTraceWorld);
        const ue3::LineCheckResult r = ue3::FindLineCheck(a, a.module, a);
        CHECK(r.found.has_value());
        if (r.found) CHECK_EQ(r.found->gWorld, p.gWorld);
        else std::printf("  %s\n", r.why.c_str());
    }
    {
        // The world is what the second load left in eax.
        Arena a;
        const std::uintptr_t other = a.Data(4);
        const Bytes load = Cat({{0x8B, 0x05}, Le32(static_cast<std::uint32_t>(other)),  // mov eax, [another global]
                                {0xA1, 0, 0, 0, 0},                                      // mov eax, [GWorld]
                                {0x8B, 0xC8}});                                          // mov ecx, eax
        const PlantedTrace p = PlantTrace(a, WithWorldLoad(kEspFrame, load, 7), ue3::kTraceWorld);
        const ue3::LineCheckResult r = ue3::FindLineCheck(a, a.module, a);
        CHECK(r.found.has_value());
        if (r.found) CHECK_EQ(r.found->gWorld, p.gWorld);
        else std::printf("  %s\n", r.why.c_str());
    }
    {
        // The world loaded the long way, then eax added to in the short
        // form: ecx is not the world.
        Arena a;
        PlantTrace(a,
                   WithWorldLoad(kEspFrame,
                                 {0x8B, 0x05, 0, 0, 0, 0,  // mov eax, [GWorld]
                                  0x05, 4, 0, 0, 0,        // add eax, 4
                                  0x8B, 0xC8},             // mov ecx, eax
                                 2),
                   ue3::kTraceWorld);
        const ue3::LineCheckResult r = ue3::FindLineCheck(a, a.module, a);
        CHECK(!r.found);
    }
}

// TRACE_World moved into a local and loaded back.
void TestLineCheckWorldInLocal() {
    for (const TraceSite* site : {&kEbpFrame, &kEspFrame}) {
        std::printf("-- line check, TRACE_World through a local, %s\n", site->label);
        Arena a;
        const PlantedTrace p = PlantTrace(a, *site, ue3::kTraceWorld, true, 0x1C, true);
        const ue3::LineCheckResult r = ue3::FindLineCheck(a, a.module, a);
        CHECK(r.found.has_value());
        if (!r.found) {
            std::printf("  %s\n", r.why.c_str());
            continue;
        }
        CHECK_EQ(r.found->fn, p.lineCheck);
        CHECK_EQ(r.found->gWorld, p.gWorld);
        CHECK_EQ(r.found->location, 0x8);
        CHECK_EQ(r.found->normal, 0x14);
        CHECK(r.found->seed == kSeed32);
        CHECK_EQ(r.found->traceActors, 0x20BFu);
        CHECK(r.found->actorsWhy.empty());
    }
}

// A branch walked before the line check's own that jumps into its copies, as a
// MultiLineCheck branch may.
void TestLineCheckCopiesAfterJoin() {
    std::printf("-- line check, another branch joining at the copies\n");
    TraceSite site = kEspFrame;
    site.frame = Cat({site.frame, {0x85, 0xF6,    // test esi, esi
                                   0x75, 0x05,    // jne to the line check
                                   0xE9},         // jmp to the copies
                      Le32(static_cast<std::uint32_t>(site.call + 5))});
    Arena a;
    const PlantedTrace p = PlantTrace(a, site, ue3::kTraceWorld);
    const ue3::LineCheckResult r = ue3::FindLineCheck(a, a.module, a);
    CHECK(r.found.has_value());
    if (!r.found) {
        std::printf("  %s\n", r.why.c_str());
        return;
    }
    CHECK_EQ(r.found->fn, p.lineCheck);
    CHECK_EQ(r.found->location, 0x8);
    CHECK_EQ(r.found->normal, 0x14);
}

void TestLineCheckRefusals() {
    std::printf("-- line check refusals\n");
    {
        Arena a;
        PlantTrace(a, kEbpFrame, 0x20BF);
        const auto r = ue3::FindLineCheck(a, a.module, a);
        CHECK(!r.found && !r.retry && r.why.find("TRACE_World") != std::string::npos);
    }
    {
        Arena a;
        PlantTrace(a, kEspFrame, 0x20BF, true, 0x1C, true);
        const auto r = ue3::FindLineCheck(a, a.module, a);
        CHECK(!r.found && !r.retry && r.why.find("TRACE_World") != std::string::npos);
    }
    {
        Arena a;
        PlantTrace(a, kEspFrame, ue3::kTraceWorld, false);
        const auto r = ue3::FindLineCheck(a, a.module, a);
        CHECK(!r.found && r.retry);
    }
    {
        Arena a;
        const auto r = ue3::FindLineCheck(a, a.module, a);
        CHECK(!r.found && !r.retry);
    }
    {
        // A callee that pops fewer arguments than execTrace passes it is not
        // the line check that call reaches.
        Arena a;
        PlantTrace(a, kEbpFrame, ue3::kTraceWorld, true, 0x10);
        const auto r = ue3::FindLineCheck(a, a.module, a);
        CHECK(!r.found && !r.retry);
    }
}

// The shape the finder takes for ULocalPlayer::CalcSceneView(family,
// &location, &rotation, viewport, drawer), thiscall: it hands its own FVector&
// and FRotator& to `call` on its controller, then pops `pops`. `call` is
// patched by the caller when it is an E8.
std::uintptr_t PlantCalcSceneView(Arena& a, const Bytes& call, std::uint16_t pops, std::uintptr_t& viewPointReturn) {
    const Bytes head = {0x56,                    // push esi
                        0x8B, 0xF1,              // mov esi, ecx
                        0x8B, 0x44, 0x24, 0x10,  // mov eax, [esp+10h]
                        0x8B, 0x54, 0x24, 0x0C,  // mov edx, [esp+0Ch]
                        0x8B, 0x4E, 0x30,        // mov ecx, [esi+30h]
                        0x50,                    // push eax
                        0x52};                   // push edx
    const Bytes body = Cat({head, call,
                            {0x5E},                                                                          // pop esi
                            {0xC2, static_cast<std::uint8_t>(pops), static_cast<std::uint8_t>(pops >> 8)}});  // ret pops
    const std::uintptr_t fn = a.Function(body);
    viewPointReturn = fn + head.size() + call.size();
    return fn;
}

// A function that calls `target` and returns.
std::uintptr_t PlantCaller(Arena& a, std::uintptr_t target) {
    const std::uintptr_t fn = a.Function({0xE8, 0, 0, 0, 0,  // call target
                                          0xC3});            // ret
    PatchCall(a, fn, 0, target);
    return fn;
}

void TestDeProject() {
    std::printf("-- x86 CalcSceneView through DeProject\n");
    Arena a;
    const std::uintptr_t viewPoint = a.Function({0x33, 0xC0,  // xor eax, eax
                                                 0xC2, 0x08, 0x00});  // ret 8
    std::uintptr_t ret = 0;
    const std::uintptr_t csv = PlantCalcSceneView(a, {0xE8, 0, 0, 0, 0}, 0x14, ret);
    PatchCall(a, csv, 16, viewPoint);
    Register(a, "ULocalPlayerexecDeProject", PlantCaller(a, PlantCaller(a, csv)));
    CHECK(ue3::LooksLikeUe3(a, a.module));
    const ue3::Result r = ue3::Discover(a, a.module, a);
    CHECK(r.found.has_value());
    if (!r.found) {
        std::printf("  %s\n", r.why.c_str());
        return;
    }
    CHECK_EQ(r.found->calcSceneView, csv);
    CHECK_EQ(r.found->getPlayerViewPoint, viewPoint);
    CHECK_EQ(r.found->viewPointReturn, ret);
    CHECK_EQ(r.found->drawReturn, std::uintptr_t{0});
}

void TestDeProjectRefusals() {
    std::printf("-- x86 DeProject refusals\n");
    {
        // CalcSceneView popping 16 bytes under DeProject: no drawer to tell the frame's draw by.
        Arena a;
        const std::uintptr_t viewPoint = a.Function({0x33, 0xC0,  // xor eax, eax
                                                     0xC2, 0x08, 0x00});  // ret 8
        std::uintptr_t ret = 0;
        const std::uintptr_t csv = PlantCalcSceneView(a, {0xE8, 0, 0, 0, 0}, 0x10, ret);
        PatchCall(a, csv, 16, viewPoint);
        Register(a, "ULocalPlayerexecDeProject", PlantCaller(a, PlantCaller(a, csv)));
        const ue3::Result r = ue3::Discover(a, a.module, a);
        CHECK(!r.found && !r.retry);
    }
    {
        // GetPlayerViewPoint popping 12 bytes takes something else.
        Arena a;
        const std::uintptr_t viewPoint = a.Function({0x33, 0xC0,  // xor eax, eax
                                                     0xC2, 0x0C, 0x00});  // ret 0Ch
        std::uintptr_t ret = 0;
        const std::uintptr_t csv = PlantCalcSceneView(a, {0xE8, 0, 0, 0, 0}, 0x14, ret);
        PatchCall(a, csv, 16, viewPoint);
        Register(a, "ULocalPlayerexecDeProject", PlantCaller(a, PlantCaller(a, csv)));
        const ue3::Result r = ue3::Discover(a, a.module, a);
        CHECK(!r.found && !r.retry);
    }
    {
        // Registered but not filled in yet.
        Arena a;
        Register(a, "ULocalPlayerexecDeProject", 0);
        const ue3::Result r = ue3::Discover(a, a.module, a);
        CHECK(!r.found && r.retry);
    }
}

// UCanvas::execDeProject in the shape FindCanvasDeproject matches in a 32-bit
// build: the canvas kept in a register across a parameter read through the
// native table, then the canvas's SceneView, at +0xC0, loaded into ecx for the
// call to FSceneView::DeprojectFVector2D.
const Bytes kExecDeProject = {
    0x8B, 0xF9,                                // mov edi, ecx: the canvas
    0xFF, 0x14, 0x85, 0x00, 0x00, 0x00, 0x00,  // call [eax*4+0]: a parameter read
    0x8B, 0x8F, 0xC0, 0x00, 0x00, 0x00,        // mov ecx, [edi+0C0h]: the canvas's SceneView
    0xE8, 0x00, 0x00, 0x00, 0x00,              // call FSceneView::DeprojectFVector2D
    0xC2, 0x08, 0x00,                          // ret 8
};
constexpr std::size_t kDeprojectCall = 15;
constexpr std::int32_t kSceneView = 0xC0;

void TestCanvasDeproject() {
    std::printf("-- x86 Canvas.DeProject's FSceneView call\n");
    {
        Arena a;
        const std::uintptr_t exec = a.Function(kExecDeProject);
        const std::uintptr_t callee = a.Function({0xC2, 0x0C, 0x00});
        PatchCall(a, exec, kDeprojectCall, callee);
        Register(a, "UCanvasexecDeProject", exec);
        const ue3::CanvasDeprojectResult r = ue3::FindCanvasDeproject(a, a.module, a, kSceneView);
        CHECK(r.found.has_value());
        if (!r.found) {
            std::printf("  %s\n", r.why.c_str());
        } else {
            CHECK_EQ(r.found->fn, callee);
            CHECK_EQ(r.found->returnTo, exec + kDeprojectCall + 5);
        }
        const ue3::CanvasDeprojectResult other = ue3::FindCanvasDeproject(a, a.module, a, 0xC4);
        CHECK(!other.found && !other.retry);
    }
    {
        Arena a;
        Register(a, "UCanvasexecDeProject", 0);
        const ue3::CanvasDeprojectResult r = ue3::FindCanvasDeproject(a, a.module, a, kSceneView);
        CHECK(!r.found && r.retry);
    }
    {
        // execDrawMaterialTile's opening in the shape FindScriptNative
        // matches in a 32-bit build: the first bytecode byte read through
        // FFrame::Code, which is loaded from +0x20 of the frame.
        Arena a;
        const std::uintptr_t exec = a.Function({
            0x8B, 0x54, 0x24, 0x14,  // mov edx, [esp+14h]: the script frame
            0x8B, 0x4A, 0x20,        // mov ecx, [edx+20h]: FFrame::Code
            0x0F, 0xB6, 0x01,        // movzx eax, byte [ecx]: the next bytecode
        });
        Register(a, "UCanvasexecDrawMaterialTile", exec);
        const ue3::ScriptNativeResult r = ue3::FindScriptNative(a, a.module, a, "UCanvasexecDrawMaterialTile");
        CHECK(r.found.has_value());
        if (r.found) {
            CHECK_EQ(r.found->fn, exec);
            CHECK_EQ(r.found->frameCode, 0x20);
        }
    }
}

// Dishonored asks the controller's vtable: mov eax,[ecx]; call [eax+3C4h].
void TestVirtualViewPoint() {
    std::printf("-- x86 virtual GetPlayerViewPoint\n");
    for (const std::uint32_t execSlot : {0x3C4u, 0x3C8u}) {
        Arena a;
        std::uintptr_t ret = 0;
        const std::uintptr_t csv = PlantCalcSceneView(a,
                                                      Cat({{0x8B, 0x01},                     // mov eax, [ecx]
                                                           {0xFF, 0x90}, Le32(0x3C4)}),     // call [eax+3C4h]
                                                      0x14, ret);
        Register(a, "ULocalPlayerexecDeProject", PlantCaller(a, PlantCaller(a, csv)));
        // execGetPlayerViewPoint in the shape the finder takes.
        const std::uintptr_t exec = a.Function(Cat({{0x8B, 0x01},                    // mov eax, [ecx]
                                                    {0x6A, 0x00},                    // push 0
                                                    {0x6A, 0x00},                    // push 0
                                                    {0xFF, 0x90}, Le32(execSlot),    // call [eax+slot]
                                                    {0xC2, 0x08, 0x00}}));           // ret 8
        Register(a, "AControllerexecGetPlayerViewPoint", exec);
        const ue3::Result r = ue3::Discover(a, a.module, a);
        if (execSlot != 0x3C4) {
            CHECK(!r.found && !r.retry);
            CHECK(r.why.find("vtable slot 0x3c4,") != std::string::npos);
            continue;
        }
        CHECK(r.found.has_value());
        if (!r.found) {
            std::printf("  %s\n", r.why.c_str());
            continue;
        }
        CHECK_EQ(r.found->calcSceneView, csv);
        CHECK_EQ(r.found->getPlayerViewPoint, std::uintptr_t{0});
        CHECK_EQ(r.found->viewPointSlot, 0x3C4u);
        CHECK_EQ(r.found->viewPointReturn, ret);

        const std::uintptr_t viewPoint = a.Function({0x33, 0xC0,  // xor eax, eax
                                                     0xC2, 0x08, 0x00});  // ret 8
        const std::uintptr_t vtable = a.Data(0x400);
        a.Put(vtable + 0x3C4, viewPoint);
        const std::uintptr_t controller = a.Heap(0x100);
        a.Put(controller, vtable);
        CHECK_EQ(ue3::ViewPointThrough(a, a.module, controller, 0x3C4), viewPoint);
        a.Put(vtable + 0x3C4, a.Function({0x33, 0xC0,   // xor eax, eax
                                          0xC3}));      // ret
        CHECK_EQ(ue3::ViewPointThrough(a, a.module, controller, 0x3C4), std::uintptr_t{0});
    }
}

// Aliens: Colonial Marines: CalcSceneView aligns its stack and reads its
// arguments off ebx, takes a stereo pass after the drawer (ret 18h), and hands
// its FVector& and FRotator& to two virtual calls on the controller,
// GetPlayerViewPoint's slot 494h and then 660h. The one execGetPlayerViewPoint
// goes through is the view point.
void TestStereoViewPoint() {
    std::printf("-- x86 CalcSceneView with a stereo pass and two calls handed the view\n");
    for (const std::uint32_t execSlot : {0x494u, 0x660u, 0x4A0u}) {
        Arena a;
        const Bytes head = {
            0x53,                          // push ebx
            0x8B, 0xDC,                    // mov ebx,esp
            0x83, 0xE4, 0xF0,              // and esp,-16
            0x8B, 0xF9,                    // mov edi,ecx
            0x8B, 0x73, 0x10,              // mov esi,[ebx+10h]: the rotation
            0x8B, 0x53, 0x0C,              // mov edx,[ebx+0Ch]: the location
            0x8B, 0x4F, 0x40,              // mov ecx,[edi+40h]
            0x8B, 0x01,                    // mov eax,[ecx]
            0x56,                          // push esi
            0x52,                          // push edx
            0xFF, 0x90, 0x94, 0x04, 0x00, 0x00,  // call [eax+494h]
        };
        const Bytes tail = {
            0x8B, 0x4F, 0x40,              // mov ecx,[edi+40h]
            0x8B, 0x01,                    // mov eax,[ecx]
            0x8B, 0x53, 0x0C,              // mov edx,[ebx+0Ch]
            0x56,                          // push esi
            0x52,                          // push edx
            0xFF, 0x90, 0x60, 0x06, 0x00, 0x00,  // call [eax+660h]
            0xC2, 0x18, 0x00,              // ret 18h
        };
        const std::uintptr_t csv = a.Function(Cat({head, tail}));
        // The game's own names follow a code address (RegisterAfterAddress).
        RegisterAfterAddress(a, "ULocalPlayerexecDeProject", PlantCaller(a, PlantCaller(a, csv)));
        // execGetPlayerViewPoint in the shape the finder takes.
        const std::uintptr_t exec = a.Function(Cat({{0x8B, 0x01},                    // mov eax, [ecx]
                                                    {0x6A, 0x00},                    // push 0
                                                    {0x6A, 0x00},                    // push 0
                                                    {0xFF, 0x90}, Le32(execSlot),    // call [eax+slot]
                                                    {0xC2, 0x08, 0x00}}));           // ret 8
        Register(a, "AControllerexecGetPlayerViewPoint", exec);
        const ue3::Result r = ue3::Discover(a, a.module, a);
        if (execSlot == 0x4A0) {
            // Neither call is the one the native makes: nothing to choose by.
            CHECK(!r.found && !r.retry);
            continue;
        }
        CHECK(r.found.has_value());
        if (!r.found) {
            std::printf("  %s\n", r.why.c_str());
            continue;
        }
        CHECK_EQ(r.found->calcSceneView, csv);
        CHECK_EQ(r.found->getPlayerViewPoint, std::uintptr_t{0});
        CHECK_EQ(r.found->viewPointSlot, execSlot);
        CHECK_EQ(r.found->viewPointReturn, execSlot == 0x494 ? csv + head.size() : csv + head.size() + tail.size() - 3);
        CHECK(r.found->stereoPass);
    }
    {
        // The stock shape pops 20 and is no stereo pass.
        Arena a;
        const std::uintptr_t viewPoint = a.Function({0x33, 0xC0,  // xor eax, eax
                                                     0xC2, 0x08, 0x00});  // ret 8
        std::uintptr_t ret = 0;
        const std::uintptr_t csv = PlantCalcSceneView(a, {0xE8, 0, 0, 0, 0}, 0x14, ret);
        PatchCall(a, csv, 16, viewPoint);
        Register(a, "ULocalPlayerexecDeProject", PlantCaller(a, PlantCaller(a, csv)));
        const ue3::Result r = ue3::Discover(a, a.module, a);
        CHECK(r.found && !r.found->stereoPass);
    }
}

// Arkham City and Mirror's Edge register no DeProject: CalcSceneView is the
// caller of the GetPlayerViewPoint event thunk, which reads the FName the
// engine builds from L"GetPlayerViewPoint" at startup.
struct EventPlant {
    std::uintptr_t thunk = 0, csv = 0, viewPointReturn = 0, draw = 0;
};

EventPlant PlantEvent(Arena& a, std::uint16_t csvPops) {
    EventPlant p;
    const std::uintptr_t name = a.Data(8);
    const std::uintptr_t ctor = a.Function({0x8B, 0xC1,           // mov eax,ecx
                                            0xC2, 0x08, 0x00});  // ret 8
    const std::uintptr_t init = a.Function(Cat({{0x6A, 0x01},                                                                // push 1
                                                {0x68}, Le32(static_cast<std::uint32_t>(a.Literal("GetPlayerViewPoint", true))),  // push L"GetPlayerViewPoint"
                                                {0x8D, 0x4C, 0x24, 0x08},                                                    // lea ecx,[esp+8]
                                                {0xE8, 0, 0, 0, 0},                                                          // call ctor
                                                {0x8B, 0x08},                                                                // mov ecx,[eax]
                                                {0x89, 0x0D}, Le32(static_cast<std::uint32_t>(name)),                       // mov [name],ecx
                                                {0xC3}}));                                                                   // ret
    PatchCall(a, init, 11, ctor);
    p.thunk = a.Function(Cat({{0xA1}, Le32(static_cast<std::uint32_t>(name)),              // mov eax,[name]
                              {0x8B, 0x15}, Le32(static_cast<std::uint32_t>(name + 4)),  // mov edx,[name+4]
                              {0xC2, 0x08, 0x00}}));                                      // ret 8
    p.csv = PlantCalcSceneView(a, {0xE8, 0, 0, 0, 0}, csvPops, p.viewPointReturn);
    PatchCall(a, p.csv, 16, p.thunk);
    return p;
}

// The shape the finder takes for UGameViewportClient::Draw(viewport, canvas)
// with a CalcSceneView that has no drawer: it calls a three-argument function
// with two of the next call's arguments already pushed, builds the view, then
// hands the family to BeginRenderingViewFamily(canvas, &family).
// Returns where CalcSceneView returns to in it.
std::uintptr_t PlantDraw(Arena& a, std::uintptr_t csv, bool render) {
    const std::uintptr_t three = a.Function({0x33, 0xC0,           // xor eax, eax
                                             0xC2, 0x0C, 0x00});  // ret 0Ch
    const std::uintptr_t renderer = a.Function({0xC3});
    const std::uintptr_t destroy = a.Function({0xC3});
    Bytes body = {
        0x83, 0xEC, 0x40,                    // sub esp,40h
        0x6A, 0x00,                          // push 0, the indirect call's
        0x6A, 0x00,                          // push 0, the indirect call's
        0x6A, 0x00,                          // push 0
        0x6A, 0x00,                          // push 0
        0x6A, 0x00,                          // push 0
        0xE8, 0, 0, 0, 0,                    // call three
        0x50,                                // push eax
        0xFF, 0xD2,                          // call edx
        0x8D, 0x44, 0x24, 0x10,              // lea eax,[esp+10h]: the family
        0x6A, 0x00,                          // push 0, the viewport
        0x6A, 0x00,                          // push 0, the rotation
        0x6A, 0x00,                          // push 0, the location
        0x50,                                // push eax
        0xE8, 0, 0, 0, 0,                    // call CalcSceneView
    };
    const std::size_t threeAt = 13, csvAt = body.size() - 5, returned = body.size();
    if (render) {
        body = Cat({body,
                    {0x8D, 0x44, 0x24, 0x10,        // lea eax,[esp+10h]
                     0x50,                          // push eax
                     0xFF, 0x74, 0x24, 0x4C,        // push [esp+4Ch]: the canvas
                     0xE8, 0, 0, 0, 0,              // call BeginRenderingViewFamily
                     0x83, 0xC4, 0x08}});           // add esp,8
    } else {
        body = Cat({body,
                    {0x8D, 0x4C, 0x24, 0x10,  // lea ecx,[esp+10h]
                     0xE8, 0, 0, 0, 0}});     // call ~FSceneViewFamily
    }
    const std::size_t lastCall = body.size() - (render ? 8 : 5);
    body = Cat({body,
                {0x83, 0xC4, 0x40,     // add esp,40h
                 0xC2, 0x08, 0x00}});  // ret 8
    const std::uintptr_t fn = a.Function(body);
    PatchCall(a, fn, threeAt, three);
    PatchCall(a, fn, csvAt, csv);
    PatchCall(a, fn, lastCall, render ? renderer : destroy);
    return fn + returned;
}

void TestEvent() {
    std::printf("-- x86 CalcSceneView through the GetPlayerViewPoint event\n");
    {
        Arena a;
        const EventPlant p = PlantEvent(a, 0x14);
        const ue3::Result r = ue3::Discover(a, a.module, a);
        CHECK(r.found.has_value());
        if (r.found) {
            CHECK_EQ(r.found->calcSceneView, p.csv);
            CHECK_EQ(r.found->getPlayerViewPoint, p.thunk);
            CHECK_EQ(r.found->viewPointReturn, p.viewPointReturn);
            CHECK_EQ(r.found->drawReturn, std::uintptr_t{0});
        } else {
            std::printf("  %s\n", r.why.c_str());
        }
    }
    {
        // No drawer: the frame's draw is the caller that hands the family on to the renderer.
        Arena a;
        const EventPlant p = PlantEvent(a, 0x10);
        PlantDraw(a, p.csv, false);
        const std::uintptr_t draw = PlantDraw(a, p.csv, true);
        const ue3::Result r = ue3::Discover(a, a.module, a);
        CHECK(r.found.has_value());
        if (r.found) {
            CHECK_EQ(r.found->calcSceneView, p.csv);
            CHECK_EQ(r.found->drawReturn, draw);
        } else {
            std::printf("  %s\n", r.why.c_str());
        }
    }
    {
        // No drawer and no caller that renders: nothing tells the frame's draw.
        Arena a;
        const EventPlant p = PlantEvent(a, 0x10);
        PlantDraw(a, p.csv, false);
        const ue3::Result r = ue3::Discover(a, a.module, a);
        CHECK(!r.found && !r.retry);
    }
    {
        Arena a;
        const ue3::Result r = ue3::Discover(a, a.module, a);
        CHECK(!r.found && !r.retry);
        CHECK(!ue3::LooksLikeUe3(a, a.module));
    }
}

// Script event wrappers: call FindFunctionChecked; push eax; then ProcessEvent
// through the object's vtable (Mirror's Edge: mov eax,[ebp+0F4h]; mov ecx,ebx; call eax).
void TestProcessEventSlot() {
    std::printf("-- x86 ProcessEvent slot\n");
    const auto plant = [](Arena& a, int wrappers, int decoys) {
        const std::uintptr_t find = a.Function({0x33, 0xC0,  // xor eax, eax
                                                0xC2, 0x08, 0x00});  // ret 8
        for (int i = 0; i < wrappers + decoys; ++i) {
            const std::uint32_t slot = i < wrappers ? 0xF4 : 0x100;
            const std::uintptr_t fn = a.Function(Cat({{0xE8, 0, 0, 0, 0},           // call find
                                                      {0x50},                      // push eax
                                                      {0x8B, 0x85}, Le32(slot),    // mov eax, [ebp+slot]
                                                      {0x8B, 0xCB},                // mov ecx, ebx
                                                      {0xFF, 0xD0},                // call eax
                                                      {0xC3}}));                   // ret
            PatchCall(a, fn, 0, find);
        }
    };
    {
        Arena a;
        plant(a, 24, 3);
        const ue3::ProcessEventSlot s = ue3::FindProcessEventSlot(a, a.module);
        CHECK_EQ(s.slot, 0xF4u);
        CHECK_EQ(s.votes, 24);
        CHECK_EQ(s.runnerUp, 3);
    }
    {
        Arena a;
        plant(a, 5, 0);
        CHECK_EQ(ue3::FindProcessEventSlot(a, a.module).slot, 0u);
    }
    {
        // Arkham City's wrappers all call one helper with the event's FName,
        // which finds the function through a call on a register and runs it
        // through ProcessEvent's 0x10C. Ten decoy wrappers make a call of their
        // own through slot 0x100.
        Arena a;
        const std::uintptr_t helper = a.Function({
            0xFF, 0xD0,                          // call eax: finds the function
            0x8B, 0x4C, 0x24, 0x10,              // mov ecx, [esp+10h]
            0x8B, 0x16,                          // mov edx, [esi]
            0x8B, 0x92, 0x0C, 0x01, 0x00, 0x00,  // mov edx, [edx+10Ch]
            0x6A, 0x00,                          // push 0
            0x51,                                // push ecx
            0x50,                                // push eax
            0x8B, 0xCE,                          // mov ecx, esi
            0xFF, 0xD2,                          // call edx
            0xC2, 0x0C, 0x00,                    // ret 0Ch
        });
        for (int i = 0; i < 40; ++i) {
            const std::uintptr_t fn = a.Function({0x6A, 0x00,         // push 0
                                                  0x6A, 0x00,         // push 0
                                                  0x6A, 0x00,         // push 0
                                                  0xE8, 0, 0, 0, 0,   // call helper
                                                  0xC3});             // ret
            PatchCall(a, fn, 6, helper);
        }
        plant(a, 0, 10);
        const ue3::ProcessEventSlot s = ue3::FindProcessEventSlot(a, a.module);
        CHECK_EQ(s.slot, 0x10Cu);
        CHECK_EQ(s.votes, 40);
        CHECK_EQ(s.runnerUp, 10);
    }
    {
        // What ProcessEvent pops tells a 3-argument one from Aliens: Colonial
        // Marines' 5, whose returns all pop 20; one whose returns disagree
        // gives nothing.
        Arena a;
        const auto twoReturns = [&](std::uint8_t first, std::uint8_t second) {
            return a.Function({
                0x55,                // push ebp
                0x8B, 0xEC,          // mov ebp, esp
                0x8B, 0x45, 0x14,    // mov eax, [ebp+14h]
                0x85, 0xC0,          // test eax, eax
                0x74, 0x04,          // je +4
                0x5D,                // pop ebp
                0xC2, first, 0x00,   // ret first
                0x5D,                // pop ebp
                0xC2, second, 0x00,  // ret second
            });
        };
        CHECK(ue3::ReturnPops(a, a.module, twoReturns(0x14, 0x14)) == std::optional<std::uint32_t>(20));
        CHECK(ue3::ReturnPops(a, a.module, twoReturns(0x0C, 0x0C)) == std::optional<std::uint32_t>(12));
        CHECK(!ue3::ReturnPops(a, a.module, twoReturns(0x0C, 0x14)));
    }
}

// A switch on a Scaleform value's kind, with test-picked values: the value is
// the one argument, its kind the dword at `type` masked by 0x9F, and kind 5
// loads the number at `number`.
// With `onEax` the kind goes through eax, the value is in ecx, and the
// compiler's short forms of and and cmp on eax are used.
std::uintptr_t PlantKindSwitch(Arena& a, std::uint8_t type, std::uint8_t number, bool onEax = false) {
    const std::uintptr_t table = a.Data(9 * 4);
    const Bytes head = onEax ? Bytes{
        0x8B, 0x4C, 0x24, 0x04,        // mov ecx, [esp+4]
        0x83, 0xEC, 0x08,              // sub esp, 8
        0x56,                          // push esi
        0x8B, 0x71, type,              // mov esi, [ecx+type]
        0x8B, 0xC6,                    // mov eax, esi
        0x25, 0x9F, 0x00, 0x00, 0x00,  // and eax, 9Fh
        0x3D, 0x08, 0x00, 0x00, 0x00,  // cmp eax, 8
        0x77, 0x07,                    // ja out
    } : Bytes{
        0x8B, 0x44, 0x24, 0x04,              // mov eax, [esp+4]
        0x83, 0xEC, 0x08,                    // sub esp, 8
        0x56,                                // push esi
        0x8B, 0x70, type,                    // mov esi, [eax+type]
        0x8B, 0xD6,                          // mov edx, esi
        0x81, 0xE2, 0x9F, 0x00, 0x00, 0x00,  // and edx, 9Fh
        0x83, 0xFA, 0x08,                    // cmp edx, 8
        0x77, 0x07,                          // ja out
    };
    const std::uint8_t sib = onEax ? 0x85 : 0x95;
    const Bytes out = {0x5E, 0x83, 0xC4, 0x08, 0xC2, 0x04, 0x00};                    // pop esi; add esp, 8; ret 4
    const Bytes numberCase = {0xDD, static_cast<std::uint8_t>(onEax ? 0x41 : 0x40), number, 0xEB, 0xF4};  // fld qword [value+number]; jmp out
    const std::uintptr_t fn = a.Function(Cat({head, {0xFF, 0x24, sib}, Le32(static_cast<std::uint32_t>(table)), out, numberCase}));
    const std::uintptr_t outAt = fn + head.size() + 7;
    for (std::uint32_t k = 0; k <= 8; ++k)
        a.Put<std::uint32_t>(table + 4 * k, static_cast<std::uint32_t>(k == 5 ? outAt + out.size() : outAt));
    return fn;
}

// A caller that hands `fn` each value of an array, last first, as Scaleform's
// Invoke does.
void PlantValueLoop(Arena& a, std::uintptr_t fn, std::int8_t step) {
    const Bytes body = {
        0x53, 0x56, 0x57,              // push ebx; push esi; push edi
        0x8B, 0x7C, 0x24, 0x10,        // mov edi, [esp+10h]
        0xBB, 0x03, 0x00, 0x00, 0x00,  // mov ebx, 3
        0x57,                          // push edi
        0xE8, 0x00, 0x00, 0x00, 0x00,  // call fn
        0x83, 0xEF, static_cast<std::uint8_t>(step),  // sub edi, step
        0x4B,                          // dec ebx
        0x75, 0xF4,                    // jne back to the push
        0x5F, 0x5E, 0x5B, 0xC3,        // pop edi; pop esi; pop ebx; ret
    };
    const std::uintptr_t loop = a.Function(body);
    PatchCall(a, loop, 13, fn);
}

void TestGfxValue() {
    std::printf("-- Scaleform value layout\n");
    {
        Arena a;
        PlantValueLoop(a, PlantKindSwitch(a, 0x0C, 0x10), 24);
        const ue3::GfxValueResult r = ue3::FindGfxValue(a, a.module);
        CHECK(r.found.has_value());
        if (r.found) {
            CHECK_EQ(r.found->type, 0x0C);
            CHECK_EQ(r.found->number, 0x10);
            CHECK_EQ(r.found->size, 24);
            CHECK_EQ(r.found->mask, 0x9Fu);
            CHECK_EQ(r.found->numberKind, 5u);
        }
    }
    {
        Arena a;
        PlantKindSwitch(a, 0x0C, 0x10);
        const ue3::GfxValueResult r = ue3::FindGfxValue(a, a.module);
        CHECK(!r.found && r.why.find("0 steps") != std::string::npos);
    }
    {
        Arena a;
        PlantValueLoop(a, PlantKindSwitch(a, 0x0C, 0x10, true), 24);
        const ue3::GfxValueResult r = ue3::FindGfxValue(a, a.module);
        CHECK(r.found && r.found->size == 24 && r.found->mask == 0x9Fu && r.found->number == 0x10);
    }
    {
        // The same switch in two functions, the loop calling the second.
        Arena a;
        PlantKindSwitch(a, 0x0C, 0x10);
        PlantValueLoop(a, PlantKindSwitch(a, 0x0C, 0x10), 24);
        const ue3::GfxValueResult r = ue3::FindGfxValue(a, a.module);
        CHECK(r.found && r.found->size == 24);
    }
    {
        // Loops stepping by different sizes leave the size unknown.
        Arena a;
        const std::uintptr_t fn = PlantKindSwitch(a, 0x0C, 0x10);
        PlantValueLoop(a, fn, 24);
        PlantValueLoop(a, fn, 32);
        const ue3::GfxValueResult r = ue3::FindGfxValue(a, a.module);
        CHECK(!r.found && r.why.find("2 steps") != std::string::npos);
    }
    {
        Arena a;
        PlantValueLoop(a, PlantKindSwitch(a, 0x0C, 0x10), 24);
        PlantValueLoop(a, PlantKindSwitch(a, 0x0C, 0x18), 32);
        const ue3::GfxValueResult r = ue3::FindGfxValue(a, a.module);
        CHECK(!r.found && r.why.find("2 kinds") != std::string::npos);
    }
    {
        Arena a;
        PlantValueLoop(a, PlantKindSwitch(a, 0x0C, 0x10), 16);
        const ue3::GfxValueResult r = ue3::FindGfxValue(a, a.module);
        CHECK(!r.found && r.why.find("cannot hold") != std::string::npos);
    }
}

// A 32-bit game exe on disk, mapped here by its sections.
class GameImage final : public cameraunlock::memory::Memory {
public:
    explicit GameImage(const std::string& path) {
        std::ifstream in(path, std::ios::binary);
        const std::vector<std::uint8_t> file((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (file.size() < 0x400) throw std::runtime_error(path + " does not read");
        const std::uint32_t nt = U32(file, 0x3C);
        if (nt + 0x100 > file.size()) throw std::runtime_error(path + " has no PE header where it says");
        if (U32(file, nt) != 0x4550 || U16(file, nt + 0x18) != 0x10B) throw std::runtime_error(path + " is not a 32-bit image");
        stamp = U32(file, nt + 8);
        const std::uint16_t sections = U16(file, nt + 6), optional = U16(file, nt + 0x14);
        module.base = U32(file, nt + 0x34);
        size = U32(file, nt + 0x50);
        module.end = module.base + size;
        bytes_.assign(size, 0);
        std::memcpy(bytes_.data(), file.data(), std::min<std::size_t>(U32(file, nt + 0x54), file.size()));
        for (std::uint16_t s = 0; s < sections; ++s) {
            const std::size_t h = nt + 0x18 + optional + 40u * s;
            const std::uint32_t va = U32(file, h + 12), vsize = U32(file, h + 8), raw = U32(file, h + 20),
                                rawSize = U32(file, h + 16), flags = U32(file, h + 36);
            const std::uint32_t n = std::min(rawSize, vsize);
            if (va + n > size || raw + n > file.size()) throw std::runtime_error(path + "'s sections run past it");
            std::memcpy(bytes_.data() + va, file.data() + raw, n);
            const cameraunlock::memory::Range r{module.base + va, module.base + va + vsize};
            if (flags & 0x20000000) module.code.push_back(r);
            else if (flags & 0x80000000) module.writable.push_back(r);
            else module.readonly.push_back(r);
        }
    }
    bool Read(std::uintptr_t addr, void* out, std::size_t n) const override {
        if (addr < module.base || addr + n > module.base + bytes_.size()) return false;
        std::memcpy(out, bytes_.data() + (addr - module.base), n);
        return true;
    }
    cameraunlock::memory::ModuleMap module;
    std::uint32_t stamp = 0, size = 0;

private:
    static std::uint32_t U32(const std::vector<std::uint8_t>& b, std::size_t at) {
        std::uint32_t v;
        std::memcpy(&v, b.data() + at, 4);
        return v;
    }
    static std::uint16_t U16(const std::vector<std::uint8_t>& b, std::size_t at) {
        std::uint16_t v;
        std::memcpy(&v, b.data() + at, 2);
        return v;
    }
    std::vector<std::uint8_t> bytes_;
};

// UE3_GAME_IMAGES, a ';'-separated list of 32-bit game exes on disk of games
// whose profile places its crosshair through Scaleform's
// Invoke: each gives the Scaleform value layout the backend read as constants
// until it was read off the code (Arkham City: 16 bytes, kind +4 masked by
// 0x8F, number kind 3 a double at +8).
void TestGfxValueImages() {
    const char* list = std::getenv("UE3_GAME_IMAGES");
    if (!list) {
        std::printf("-- UE3_GAME_IMAGES not set: no game image checked\n");
        return;
    }
    std::stringstream paths(list);
    for (std::string path; std::getline(paths, path, ';');) {
        if (path.empty()) continue;
        const GameImage image(path);
        std::printf("-- %s: TimeDateStamp %08X, SizeOfImage %08X\n", path.c_str(), image.stamp, image.size);
        const ue3::GfxValueResult r = ue3::FindGfxValue(image, image.module);
        if (!r.found) std::printf("   not found: %s\n", r.why.c_str());
        CHECK(r.found.has_value());
        if (!r.found) continue;
        std::printf("   %d bytes, kind +0x%x mask 0x%x, number kind %u at +0x%x, switch at RVA 0x%llx\n", r.found->size,
                    r.found->type, r.found->mask, r.found->numberKind, r.found->number,
                    static_cast<unsigned long long>(r.found->kindSwitch - image.module.base));
        CHECK_EQ(r.found->size, 16);
        CHECK_EQ(r.found->type, 4);
        CHECK_EQ(r.found->mask, 0x8Fu);
        CHECK_EQ(r.found->numberKind, 3u);
        CHECK_EQ(r.found->number, 8);
    }
}

// UE3_LINE_CHECK_IMAGES, a ';'-separated list of 32-bit game exes on disk
// whose AActor::execTrace FindLineCheck reads. Each gives the line check, its
// FCheckResult's Location and Normal, the seed and the actors' trace flags,
// compared with the known values for its TimeDateStamp. Bulletstorm's Steam
// ShippingPC-StormGame.exe (4DDE3F6B): the line check at RVA 0x3f5420, the hit
// seeded with Time 1.0 at +0x20 and Item -1 at +0x24 and +0x44, Location +8,
// Normal +0x14, actors' trace flags 0x20BF.
void TestLineCheckImages() {
    const char* list = std::getenv("UE3_LINE_CHECK_IMAGES");
    if (!list) {
        std::printf("-- UE3_LINE_CHECK_IMAGES not set: no game image checked\n");
        return;
    }
    struct Want {
        std::uint32_t fn;
        std::vector<std::pair<std::int32_t, std::uint32_t>> seed;
    };
    const std::vector<std::pair<std::int32_t, std::uint32_t>> seed = {
        {0x20, 0x3F800000u}, {0x24, 0xFFFFFFFFu}, {0x44, 0xFFFFFFFFu}};
    const std::map<std::uint32_t, Want> known = {{0x4DDE3F6Bu, {0x3F5420u, seed}}};
    std::stringstream paths(list);
    for (std::string path; std::getline(paths, path, ';');) {
        if (path.empty()) continue;
        try {
            const GameImage image(path);
            std::printf("-- %s: TimeDateStamp %08X, SizeOfImage %08X\n", path.c_str(), image.stamp, image.size);
            const auto want = known.find(image.stamp);
            if (want == known.end())
                throw std::runtime_error("no line check is known for TimeDateStamp " + std::to_string(image.stamp));
            // A 32-bit image has no unwind table, and the x86 finder reads none.
            struct NoUnwind final : cameraunlock::memory::CodeMap {
                cameraunlock::memory::Range PartAt(std::uintptr_t) const override { return {}; }
                std::uintptr_t RootOf(std::uintptr_t) const override { return 0; }
                std::vector<cameraunlock::memory::Range> Parts(std::uintptr_t) const override { return {}; }
            };
            const ue3::LineCheckResult r = ue3::FindLineCheck(image, image.module, NoUnwind{});
            if (!r.found) std::printf("   not found: %s\n", r.why.c_str());
            CHECK(r.found.has_value());
            if (!r.found) continue;
            std::string seedText;
            for (const auto& [offset, value] : r.found->seed) {
                char one[32];
                std::snprintf(one, sizeof one, " +0x%x=0x%x", offset, value);
                seedText += one;
            }
            std::printf("   line check RVA 0x%llx, Location +0x%x, Normal +0x%x, seeded%s, actors 0x%x%s%s\n",
                        static_cast<unsigned long long>(r.found->fn - image.module.base), r.found->location,
                        r.found->normal, seedText.c_str(), r.found->traceActors, r.found->actorsWhy.empty() ? "" : ": ",
                        r.found->actorsWhy.c_str());
            CHECK_EQ(r.found->fn - image.module.base, std::uintptr_t{want->second.fn});
            CHECK_EQ(r.found->location, 0x8);
            CHECK_EQ(r.found->normal, 0x14);
            CHECK(r.found->seed == want->second.seed);
            CHECK(r.found->seedWhy.empty());
            CHECK_EQ(r.found->traceActors, 0x20BFu);
        } catch (const std::exception& e) {
            ++g_failures;
            std::printf("FAIL %s: %s\n", path.c_str(), e.what());
        }
    }
}

// UE3_TRACE_ACTION_IMAGES, a ';'-separated list of <32-bit exe on disk>@<VA
// of a USeqAct_Trace vtable>, for builds that register no AActor::execTrace:
// the line check USeqAct_Trace::Activated makes, read from that vtable as the
// backend reads it from a live SeqAct_Trace. The vtable is the test's input
// only. BioShock Infinite (TimeDateStamp 627BE455): vtable 0x11525D0
// (bioshock-infinite-headtracking's notes), UWorld::SingleLineCheck at RVA
// 0x222150 and its FCheckResult Location +8, Normal +0x14 (that mod's
// CheckResult). Activated seeds Item -1 at +0x24 and leaves Time at +0x20
// zero, so the seed has no Time and says so; the mod's 1.0 there is its own
// choice. Its build of November 2026 (6AF67D46): vtable 0x133AF44, the check at
// RVA 0x3D6D10, and Item seeded with a store of 16 bytes, which is not read.
void TestTraceActionImages() {
    const char* list = std::getenv("UE3_TRACE_ACTION_IMAGES");
    if (!list) {
        std::printf("-- UE3_TRACE_ACTION_IMAGES not set: no game image checked\n");
        return;
    }
    std::stringstream entries(list);
    for (std::string entry; std::getline(entries, entry, ';');) {
        if (entry.empty()) continue;
        try {
            const std::size_t at = entry.rfind('@');
            if (at == std::string::npos) throw std::runtime_error("no @<vtable VA> after the path");
            const std::string path = entry.substr(0, at);
            const std::string vtableText = entry.substr(at + 1);
            std::size_t used = 0;
            const std::uintptr_t vtable = std::stoul(vtableText, &used, 0);
            if (used != vtableText.size()) throw std::runtime_error("the vtable VA " + vtableText + " is not a number");
            const GameImage image(path);
            std::printf("-- %s: TimeDateStamp %08X, SizeOfImage %08X\n", path.c_str(), image.stamp, image.size);
            const bool legacy = image.stamp == 0x6AF67D46u;
            if (image.stamp != 0x627BE455u && !legacy)
                throw std::runtime_error("no line check is known for TimeDateStamp " + std::to_string(image.stamp));
            const ue3::LineCheckResult r = ue3::FindTraceActionLineCheck(image, image.module, vtable);
            if (!r.found) std::printf("   not found: %s\n", r.why.c_str());
            CHECK(r.found.has_value());
            if (!r.found) continue;
            std::string seed;
            for (const auto& [offset, value] : r.found->seed) {
                char one[32];
                std::snprintf(one, sizeof one, " +0x%x=0x%x", offset, value);
                seed += one;
            }
            std::printf("   line check RVA 0x%x, Location +0x%x, Normal +0x%x, seeded%s%s%s\n",
                        static_cast<unsigned>(r.found->fn - image.module.base), r.found->location, r.found->normal,
                        seed.c_str(), r.found->seedWhy.empty() ? "" : ": ", r.found->seedWhy.c_str());
            CHECK_EQ(r.found->fn - image.module.base, legacy ? 0x3D6D10u : 0x222150u);
            CHECK(r.found->params);
            CHECK_EQ(r.found->location, 8);
            CHECK_EQ(r.found->normal, 0x14);
            const std::vector<std::pair<std::int32_t, std::uint32_t>> itemOnly = {{0x24, 0xFFFFFFFFu}};
            CHECK(legacy ? r.found->seed.empty() : r.found->seed == itemOnly);
            CHECK(r.found->seedWhy.find("not the one Time") != std::string::npos);
            const ue3::GfxResult gfx = ue3::FindGfxPosition(image, image.module);
            if (!gfx.found) std::printf("   %s\n", gfx.why.c_str());
            CHECK(gfx.found && (!legacy || (gfx.found->setPosition - image.module.base == 0x623D60u && gfx.found->getPosition - image.module.base == 0x617310u && gfx.found->valueOffset == 0x28)));
        } catch (const std::exception& e) {
            ++g_failures;
            std::printf("FAIL %s: %s\n", entry.c_str(), e.what());
        }
    }
}
#endif

void TestCarryMath() {
    std::printf("-- UE3 head attachment and carried light\n");
    namespace cu = ::cameraunlock::unreal;
    using namespace ue3carry;
    const double pi = 3.14159265358979323846;
    const auto close = [](double a, double b, double e) { return std::fabs(a - b) < e; };
    const auto nearUnits = [](std::int32_t a, std::int32_t b) { return std::abs(a - b) <= 2; };
    const std::int32_t yaw30 = static_cast<std::int32_t>(std::lround(30 * kUnitsPerDegree));
    // A world yaw of 30 on a bone that faces the world's way: the attachment
    // turns 30 in yaw, and its offset from the joint turns with it.
    {
        const Hung own{{10, 0, 0}, {0, 0, 0}};
        const Hung h = Turned(own, {0, 0, 0, 1}, cu::QuatFromEulerDeg(0, 30, 0));
        CHECK(nearUnits(h.rotation[1], yaw30));
        CHECK(nearUnits(h.rotation[0], 0) && nearUnits(h.rotation[2], 0));
        CHECK(close(h.location.X, 10 * std::cos(30 * pi / 180), 1e-4) && close(h.location.Y, 10 * std::sin(30 * pi / 180), 1e-4));
    }
    // On a bone turned 90 in yaw a world yaw is still a yaw in the bone's frame.
    {
        const Hung h = Turned({{0, 0, 0}, {0, 0, 0}}, cu::QuatFromEulerDeg(0, 90, 0), cu::QuatFromEulerDeg(0, 30, 0));
        CHECK(nearUnits(h.rotation[1], yaw30));
    }
    // On a bone pitched up 90 the attachment ends up turned by the world yaw
    // about the world's up, whatever that is in the bone's own axes.
    {
        const cu::FQuat4d bone = cu::QuatFromEulerDeg(90, 0, 0);
        const Hung h = Turned({{0, 0, 0}, {0, 0, 0}}, bone, cu::QuatFromEulerDeg(0, 30, 0));
        const cu::FQuat4d world = cu::QuatMul(bone, QuatOf(h.rotation));
        const cu::FQuat4d want = cu::QuatMul(cu::QuatFromEulerDeg(0, 30, 0), bone);
        const cu::FVector a = cu::QuatRotateVec(world, {1, 0, 0}), b = cu::QuatRotateVec(want, {1, 0, 0});
        const cu::FVector c = cu::QuatRotateVec(world, {0, 1, 0}), d = cu::QuatRotateVec(want, {0, 1, 0});
        CHECK(close(a.X, b.X, 1e-3) && close(a.Y, b.Y, 1e-3) && close(a.Z, b.Z, 1e-3));
        CHECK(close(c.X, d.X, 1e-3) && close(c.Y, d.Y, 1e-3) && close(c.Z, d.Z, 1e-3));
    }
    // A spot light at the eye of an owner facing yaw 90: a 30 turn of the
    // view swings its aim 30 and keeps it at the eye.
    {
        const Owner owner{{100, 200, 0}, {0, static_cast<std::int32_t>(std::lround(90 * kUnitsPerDegree)), 0}, {1, 1, 1}};
        Placed own;
        own.translation = {0, 0, 60};
        own.rotation = Units{0, 0, 0};
        const cu::FVector eye = WorldOf(owner, own.translation);
        CHECK(close(eye.X, 100, 1e-6) && close(eye.Y, 200, 1e-6) && close(eye.Z, 60, 1e-6));
        const Placed p = Carried(own, owner, eye, eye, cu::QuatFromEulerDeg(0, 30, 0));
        CHECK(close(p.translation.X, 0, 1e-4) && close(p.translation.Y, 0, 1e-4) && close(p.translation.Z, 60, 1e-4));
        CHECK(p.rotation && nearUnits((*p.rotation)[1], yaw30));
        // A light ahead of the eye swings round it, and a lean carries it along.
        own.translation = {50, 0, 60};  // 50 ahead in the owner's frame: +Y in the world
        const cu::FVector at = WorldOf(owner, own.translation);
        CHECK(close(at.X, 100, 1e-4) && close(at.Y, 250, 1e-4));
        const Placed q = Carried(own, owner, eye, {eye.X + 10, eye.Y, eye.Z}, cu::QuatFromEulerDeg(0, 90, 0));
        const cu::FVector moved = WorldOf(owner, q.translation);
        CHECK(close(moved.X, 100 - 50 + 10, 1e-3) && close(moved.Y, 200, 1e-3) && close(moved.Z, 60, 1e-3));
        // A point light has no rotation to turn.
        Placed point;
        point.translation = {0, 0, 60};
        CHECK(!Carried(point, owner, eye, eye, cu::QuatFromEulerDeg(0, 30, 0)).rotation);
    }
    // An owner with a PrePivot and a scale: the light's place in the world
    // goes through both, and a light carried with no turn stays where it was.
    {
        const Owner owner{{10, 20, 30}, {0, static_cast<std::int32_t>(std::lround(90 * kUnitsPerDegree)), 0}, {2, 2, 2}, {0, 0, 5}};
        const cu::FVector at = WorldOf(owner, {4, 0, 5});
        // (4,0,5) - (0,0,5) = (4,0,0), scaled to (8,0,0), turned 90 to (0,8,0).
        CHECK(close(at.X, 10, 1e-4) && close(at.Y, 28, 1e-4) && close(at.Z, 30, 1e-4));
        Placed own;
        own.translation = {4, 0, 5};
        const Placed same = Carried(own, owner, {10, 20, 30}, {10, 20, 30}, cu::FQuat4d{0, 0, 0, 1});
        CHECK(close(same.translation.X, 4, 1e-4) && close(same.translation.Y, 0, 1e-4) && close(same.translation.Z, 5, 1e-4));
    }
    // A skel control in its bone's own space: what is written turns the bone by
    // the world turn on top of the game's rotation, whether the bone was last
    // posed with the game's rotation or with what was written the frame before.
    {
        const auto sameTurn = [&](const cu::FQuat4d& a, const cu::FQuat4d& b) {
            const cu::FVector ax = cu::QuatRotateVec(a, {1, 0, 0}), bx = cu::QuatRotateVec(b, {1, 0, 0});
            const cu::FVector ay = cu::QuatRotateVec(a, {0, 1, 0}), by = cu::QuatRotateVec(b, {0, 1, 0});
            return close(ax.X, bx.X, 1e-3) && close(ax.Y, bx.Y, 1e-3) && close(ax.Z, bx.Z, 1e-3) &&
                   close(ay.X, by.X, 1e-3) && close(ay.Y, by.Y, 1e-3) && close(ay.Z, by.Z, 1e-3);
        };
        const cu::FQuat4d pre = cu::QuatFromEulerDeg(10, 70, -5);  // the bone before the control
        const Units game{300, -200, 1000};
        const cu::FQuat4d bone = cu::QuatMul(pre, QuatOf(game));
        const cu::FQuat4d worldTurn = cu::QuatFromEulerDeg(5, 30, 0);
        const Units to = ControlTurned(game, game, bone, worldTurn);
        CHECK(sameTurn(cu::QuatMul(pre, QuatOf(to)), cu::QuatMul(worldTurn, bone)));
        CHECK(sameTurn(ControlPosed(to, game, bone), cu::QuatMul(worldTurn, bone)));
        const cu::FQuat4d posed = cu::QuatMul(pre, QuatOf(to));
        const Units again = ControlTurned(game, to, posed, worldTurn);
        CHECK(nearUnits(again[0], to[0]) && nearUnits(again[1], to[1]) && nearUnits(again[2], to[2]));
        CHECK(sameTurn(ControlPosed(game, to, posed), bone));
    }
    // A look-at target 2 m ahead of the head goes round it with the turn and
    // stays 2 m off: a 30 degree turn to the right puts it 30 degrees right.
    {
        const cu::FVector pivot{100, -50, 160};
        const cu::FVector ahead{300, -50, 160};
        const cu::FVector to = LookTargetTurned(ahead, pivot, cu::QuatFromEulerDeg(0, 30, 0));
        const double yaw = std::atan2(to.Y - pivot.Y, to.X - pivot.X) * 180 / 3.14159265358979323846;
        CHECK(close(yaw, 30, 1e-6));
        CHECK(close(std::hypot(to.X - pivot.X, to.Y - pivot.Y, to.Z - pivot.Z), 200, 1e-6));
        const cu::FVector same = LookTargetTurned(ahead, pivot, cu::FQuat4d{0, 0, 0, 1});
        CHECK(close(same.X, ahead.X, 1e-9) && close(same.Y, ahead.Y, 1e-9) && close(same.Z, ahead.Z, 1e-9));
    }
    // Rotator units survive the quaternion round trip.
    {
        const Units u{1000, -20000, 3000};
        const Units back = UnitsOf(QuatOf(u));
        CHECK(nearUnits(back[0], u[0]) && nearUnits(back[1], u[1]) && nearUnits(back[2], u[2]));
    }
}

bool Refused(const std::string& text, bool canCall) {
    try {
        ue3::CheckProfile(profile::Parse("schema = 1\n" + text, "test"), canCall);
    } catch (const std::runtime_error&) {
        return true;
    }
    return false;
}

bool RefusedFor(const std::string& text, const std::string& why) {
    try {
        ue3::CheckProfile(profile::Parse("schema = 1\n" + text, "test"), true);
    } catch (const std::runtime_error& e) {
        return std::string(e.what()).find(why) != std::string::npos;
    }
    return false;
}

void TestHudLens() {
    std::printf("-- UE3 HUD lens\n");
    // Colonial Marines' HUD lens, as measured (n2-ue run s19).
    const ue3reticle::Lens acm{{{0.9175, 0.1382, 0.0653}, {0.9201, 0.1868, 0.0946}}};
    // Stage points measured on screen at 1280x720: 400 units (0.95 px each) right showed 365.5 px right;
    // (300, 150) units showed at (272, 138.5).
    const ue3reticle::Ndc a = ue3reticle::LensForward(acm, 400 * 0.95 / 640, 0);
    CHECK(std::fabs(a.x * 640 - 365.5) < 2.5 && a.y == 0);
    const ue3reticle::Ndc b = ue3reticle::LensForward(acm, 300 * 0.95 / 640, 150 * 0.95 / 360);
    CHECK(std::fabs(b.x * 640 - 272) < 1.5 && std::fabs(b.y * 360 - 138.5) < 1.5);
    // The inverse lands back on the stage point, all over the screen and far past its edge.
    for (double x = -4.0; x <= 4.0; x += 0.2)
        for (double y = -4.0; y <= 4.0; y += 0.2) {
            const auto p = ue3reticle::LensInverse(acm, x, y);
            CHECK(p.has_value());
            if (!p) continue;
            const ue3reticle::Ndc back = ue3reticle::LensForward(acm, p->x, p->y);
            CHECK(std::fabs(back.x - x) < 1e-6 && std::fabs(back.y - y) < 1e-6);
        }
    // No lens bend: the inverse only unscales.
    const ue3reticle::Lens flat{{{2, 0, 0}, {0.5, 0, 0}}};
    const auto f = ue3reticle::LensInverse(flat, 0.5, 0.25);
    CHECK(f && std::fabs(f->x - 0.25) < 1e-12 && std::fabs(f->y - 0.5) < 1e-12);
    // The profile's key.
    const std::string script = "schema = 1\n[reticle]\nwidget = \"W\"\nscript = true\n";
    const profile::Profile p = profile::Parse(script + "lens = [[0.9175, 0.1382, 0.0653], [0.9201, 0.1868, 0.0946]]\n", "lens");
    CHECK(p.reticle && p.reticle->lens && (*p.reticle->lens)[1][1] == 0.1868);
    CHECK(!profile::Parse(script, "none").reticle->lens);
    const auto refused = [&](const std::string& text) {
        try {
            profile::Parse(text, "bad lens");
        } catch (const std::runtime_error&) {
            return true;
        }
        return false;
    };
    CHECK(refused(script + "lens = [[0.9, 0.1, 0.1]]\n"));
    CHECK(refused(script + "lens = [[0.9, 0.1], [0.9, 0.1, 0.1]]\n"));
    CHECK(refused(script + "lens = [[0, 0, 0], [0.9, 0.1, 0.1]]\n"));
    CHECK(refused(script + "lens = [[0.9, 0.6, 0], [0.9, 0.1, 0.1]]\n"));
    CHECK(refused("schema = 1\n[reticle]\nwidget = \"W\"\nlens = [[0.9, 0.1, 0.1], [0.9, 0.1, 0.1]]\n"));
}

void TestFittedStage() {
    std::printf("-- [reticle] fitted: a HUD stage in a box of its own shape\n");
    namespace rendering = ::cameraunlock::rendering;
    // Thief at 5120x1440 with the head 7.4 degrees left, as the game logged it on
    // 2026-12-09. Its HUD box is 2560x1440 (Shipping-ThiefGame.exe RVA 0x805030), two
    // pixels a stage unit, so the aim's 168 px off centre are 84 units, not 42.
    const ue3reticle::Ndc aim{0.0657, -0.0275};
    const auto wide = ue3reticle::StageShift(aim, rendering::FullPicture(5120, 1440), 1280, 720, std::nullopt, 2.0 / 0.5625);
    CHECK(wide && Near(wide->x, 84.096, 1e-3) && Near(wide->y, 9.9, 1e-3));
    // 16:9: the box is the screen, and nothing changes.
    const auto full = ue3reticle::StageShift(aim, rendering::FullPicture(2560, 1440), 1280, 720, std::nullopt, 16.0 / 9);
    CHECK(full && Near(full->x, 42.048, 1e-3) && Near(full->y, 9.9, 1e-3));
    // 16:10: bars above and below the box.
    const auto tall = ue3reticle::StageShift(aim, rendering::FullPicture(1920, 1200), 1280, 720, std::nullopt, 1.6);
    CHECK(tall && Near(tall->x, 42.048, 1e-3) && Near(tall->y, 11.0, 1e-3));
    // The aspect setting at 16:9 on a 32:9 screen: view and box are both stretched over it.
    const auto set = ue3reticle::StageShift(aim, rendering::FullPicture(5120, 1440), 1280, 720, std::nullopt, 16.0 / 9);
    CHECK(set && Near(set->x, 42.048, 1e-3) && Near(set->y, 9.9, 1e-3));

    const std::string script = "schema = 1\n[reticle]\nwidget = \"W\"\nscript = true\n";
    CHECK(profile::Parse(script + "fitted = true\n", "fitted").reticle->fitted);
    CHECK(!profile::Parse(script, "none").reticle->fitted);
    const auto refused = [&](const std::string& text) {
        try {
            profile::Parse(text, "bad fitted");
        } catch (const std::runtime_error&) {
            return true;
        }
        return false;
    };
    CHECK(refused("schema = 1\n[reticle]\nwidget = \"W\"\nfitted = true\n"));
    CHECK(refused(script + "fitted = true\nlens = [[0.9, 0.1, 0.1], [0.9, 0.1, 0.1]]\n"));
}

void TestWeaponTurn() {
    std::printf("-- UE3 weapon drawn through its own FOV\n");
    namespace cu = ::cameraunlock::unreal;
    constexpr double kDeg = 3.14159265358979323846 / 180.0;
    const auto within = [](double a, double b, double e) { return std::fabs(a - b) < e; };
    // A weapon at 50 against the world's 72, and narrowed with it when the world is drawn at 50.
    const double hipTan = std::tan(36 * kDeg), sightsTan = std::tan(25 * kDeg);
    CHECK(within(viewmodel::WeaponFovRatio(50, hipTan, hipTan, true), std::tan(25 * kDeg) / hipTan, 1e-12));
    const double sights = viewmodel::WeaponFovRatio(50, sightsTan, hipTan, true);
    CHECK(within(sights * sightsTan, 0.316, 0.005));
    // A weapon FOV that does not narrow keeps its own: 50 against the world's 50 is the same width.
    CHECK(within(viewmodel::WeaponFovRatio(50, sightsTan, hipTan, false), 1.0, 1e-12));
    CHECK(within(viewmodel::WeaponFovRatio(40, sightsTan, hipTan, false), std::tan(20 * kDeg) / sightsTan, 1e-12));
    CHECK(within(viewmodel::WeaponFovRatio(50, hipTan, 0, true), std::tan(25 * kDeg) / hipTan, 1e-12));
    // Turned with the head, the clean aim seen from the drawn view lands, through the weapon's
    // projection, where the world's puts it: its tangents scale by the ratio, and roll stays off.
    const double k = 0.64;
    for (const auto& [yaw, pitch] : std::vector<std::pair<double, double>>{{20, 0}, {-25, 0}, {0, 15}, {18, -12}, {-30, 20}}) {
        const cu::FQuat4d drawn = cu::QuatFromEulerDeg(pitch, 90 + yaw, 0);
        const cu::FQuat4d clean = cu::QuatFromEulerDeg(0, 90, 0);
        const auto turn = viewmodel::WeaponTurn(drawn, clean, k);
        CHECK(turn.has_value());
        if (!turn) continue;
        const cu::FQuat4d toView = cu::QuatInv(drawn);
        const cu::FVector aim = cu::QuatRotateVec(toView, cu::QuatRotateVec(clean, {1, 0, 0}));
        const cu::FVector got = cu::QuatRotateVec(toView, cu::QuatRotateVec(*turn, cu::QuatRotateVec(clean, {1, 0, 0})));
        CHECK(within(got.Y / got.X, k * aim.Y / aim.X, 1e-9));
        CHECK(within(got.Z / got.X, k * aim.Z / aim.X, 1e-9));
        // The shortest arc turns about an axis square to the aim, so the aim's own axis does not roll.
        const cu::FVector axis{turn->X, turn->Y, turn->Z};
        const cu::FVector cleanAim = cu::QuatRotateVec(clean, {1, 0, 0});
        CHECK(within(axis.X * cleanAim.X + axis.Y * cleanAim.Y + axis.Z * cleanAim.Z, 0.0, 1e-9));
    }
    // The Outer Worlds' first-person material: a vertex v in the drawn view's frame is drawn at
    // lateral tangents kf * v.Y / v.X, kf = tan(drawn half FOV) / tan(37.5), the material's FOV 75.
    // At the owner's GameFov 105 vertical on 32:9 the gun's sight, a point on the clean aim, landed
    // about six times as far off the middle as the aim; turned it lands on the aim.
    {
        const double tanH = std::tan(52.5 * kDeg) * 32.0 / 9.0;
        const double kf = tanH / std::tan(37.5 * kDeg);
        CHECK(within(kf, 6.0, 0.25));
        const double ratio = viewmodel::WeaponFovRatio(75, tanH, 0, false);
        CHECK(within(ratio * kf, 1.0, 1e-12));
        const cu::FVector eye{100, -40, 160};
        for (const auto& [yaw, pitch] : std::vector<std::pair<double, double>>{{25, 0}, {-25, 0}, {0, 15}, {0, -15}, {20, 10}}) {
            const cu::FQuat4d clean = cu::QuatFromEulerDeg(4, -122, 0);
            const cu::FQuat4d drawn = cu::QuatMul(clean, cu::QuatFromEulerDeg(pitch, yaw, 0));
            const cu::FQuat4d toView = cu::QuatInv(drawn);
            const cu::FVector along = cu::QuatRotateVec(clean, {30, 0, 0});
            const cu::FVector sight{eye.X + along.X, eye.Y + along.Y, eye.Z + along.Z};
            const cu::FVector aim = cu::QuatRotateVec(toView, cu::QuatRotateVec(clean, {1, 0, 0}));
            const auto drawnAt = [&](const cu::FVector& p) {
                const cu::FVector v = cu::QuatRotateVec(toView, {p.X - eye.X, p.Y - eye.Y, p.Z - eye.Z});
                return std::pair<double, double>{kf * v.Y / v.X, kf * v.Z / v.X};
            };
            const auto before = drawnAt(sight);
            CHECK(within(before.first, kf * aim.Y / aim.X, 1e-9) && within(before.second, kf * aim.Z / aim.X, 1e-9));
            const auto turn = viewmodel::WeaponTurn(drawn, clean, ratio);
            CHECK(turn.has_value());
            if (!turn) continue;
            const auto after = drawnAt(viewmodel::TurnedAbout(sight, eye, *turn));
            CHECK(within(after.first, aim.Y / aim.X, 1e-9));
            CHECK(within(after.second, aim.Z / aim.X, 1e-9));
        }
    }
    // A lean: the weapon stays at the clean eye and the view is drawn from the leaned one, and
    // the material widens the lean's parallax with the rest by kf. Moved by LeanShift, every
    // point of the weapon is drawn where the world's projection puts the unmoved one, at the
    // owner's six times and at 1.78 (GameFov 75 on 16:9), with the head straight and turned.
    for (const double gameFovV : {105.0, 75.0}) {
        const double tanH = std::tan(gameFovV * 0.5 * kDeg) * (gameFovV == 105.0 ? 32.0 / 9.0 : 16.0 / 9.0);
        const double kf = tanH / std::tan(37.5 * kDeg);
        const double ratio = viewmodel::WeaponFovRatio(75, tanH, 0, false);
        const cu::FVector cleanEye{100, -40, 160};
        const cu::FQuat4d clean = cu::QuatFromEulerDeg(4, -122, 0);
        for (const auto& [lean, yaw] : std::vector<std::pair<cu::FVector, double>>{
                 {{0, 15, 0}, 0}, {{0, -15, 0}, 0}, {{0, 0, 10}, 0}, {{12, 10, -5}, 0}, {{0, 15, 0}, 20}, {{0, -12, 6}, -25}}) {
            const cu::FQuat4d drawn = cu::QuatMul(clean, cu::QuatFromEulerDeg(0, yaw, 0));
            const cu::FVector out = cu::QuatRotateVec(clean, lean);
            const cu::FVector drawnEye{cleanEye.X + out.X, cleanEye.Y + out.Y, cleanEye.Z + out.Z};
            const cu::FQuat4d toView = cu::QuatInv(drawn);
            const auto view = [&](const cu::FVector& p) {
                return cu::QuatRotateVec(toView, {p.X - drawnEye.X, p.Y - drawnEye.Y, p.Z - drawnEye.Z});
            };
            const auto turn = viewmodel::WeaponTurn(drawn, clean, ratio);
            CHECK(turn.has_value());
            if (!turn) continue;
            const cu::FVector shift = viewmodel::WeaponLeanShift(drawn, *turn, cleanEye, drawnEye, ratio);
            // The clean eye itself: its offset from the drawn eye keeps its depth, and through
            // kf its lateral parts land as the world's projection draws them.
            const cu::FVector e = view(gun::Add(viewmodel::TurnedAbout(cleanEye, drawnEye, *turn), shift));
            const cu::FVector e0 = view(cleanEye);
            CHECK(within(e.X, e0.X, 1e-9) && within(kf * e.Y, e0.Y, 1e-9) && within(kf * e.Z, e0.Z, 1e-9));
            // Any point of the weapon, the head turned or not: as the material draws it (lateral
            // parts by kf), it lands where it lands unleaned, the view drawn from the clean eye at
            // the same rotation, moved by the clean eye's own offset, the world's parallax.
            for (const cu::FVector& r : {cu::FVector{30, 0, 0}, cu::FVector{25, 8, -6}, cu::FVector{35, -10, 4}}) {
                const cu::FVector at = cu::QuatRotateVec(clean, r);
                const cu::FVector p{cleanEye.X + at.X, cleanEye.Y + at.Y, cleanEye.Z + at.Z};
                const cu::FVector leaned = view(gun::Add(viewmodel::TurnedAbout(p, drawnEye, *turn), shift));
                const cu::FVector u = viewmodel::TurnedAbout(p, cleanEye, *turn);
                const cu::FVector unleaned = cu::QuatRotateVec(toView, {u.X - cleanEye.X, u.Y - cleanEye.Y, u.Z - cleanEye.Z});
                CHECK(within(leaned.X, e0.X + unleaned.X, 1e-9));
                CHECK(within(kf * leaned.Y, e0.Y + kf * unleaned.Y, 1e-9));
                CHECK(within(kf * leaned.Z, e0.Z + kf * unleaned.Z, 1e-9));
            }
            if (yaw != 0) continue;
            // Head straight, no turn: a sight 30 ahead on the clean aim and a hand off to its side,
            // r from the clean eye. The game draws them at rest at kf * r's tangents, as a weapon
            // drawn like the world at (r.X, kf r.Y, kf r.Z) would be; leaned, that weapon is seen
            // from the drawn eye at (r.X + c.X, kf r.Y + c.Y, kf r.Z + c.Z), c the clean eye's
            // offset, and moved by LeanShift the game's lands there.
            CHECK(within(std::fabs(turn->W), 1.0, 1e-12));
            for (const cu::FVector& r : {cu::FVector{30, 0, 0}, cu::FVector{25, 8, -6}}) {
                const cu::FVector at = cu::QuatRotateVec(clean, r);
                const cu::FVector p{cleanEye.X + at.X, cleanEye.Y + at.Y, cleanEye.Z + at.Z};
                const cu::FVector moved = view(gun::Add(p, shift));
                const cu::FVector& c = e0;
                CHECK(within(kf * moved.Y / moved.X, (kf * r.Y + c.Y) / (r.X + c.X), 1e-9));
                CHECK(within(kf * moved.Z / moved.X, (kf * r.Z + c.Z) / (r.X + c.X), 1e-9));
            }
        }
    }
    {
        const cu::FVector eye{1, 2, 3};
        const cu::FVector s = viewmodel::WeaponLeanShift(cu::QuatFromEulerDeg(5, 30, 0), cu::QuatFromEulerDeg(0, 0, 0), eye, eye, 0.3);
        CHECK(within(s.X, 0, 1e-12) && within(s.Y, 0, 1e-12) && within(s.Z, 0, 1e-12));
    }
    const auto same = viewmodel::WeaponTurn(cu::QuatFromEulerDeg(5, 30, 0), cu::QuatFromEulerDeg(0, 10, 0), 1.0);
    CHECK(same && within(std::fabs(same->W), 1.0, 1e-9));
    CHECK(!viewmodel::WeaponTurn(cu::QuatFromEulerDeg(0, 120, 0), cu::QuatFromEulerDeg(0, 0, 0), k));
    // About the eye: the eye stays, a point a metre ahead swings with the turn.
    const cu::FQuat4d quarter = cu::QuatFromEulerDeg(0, 90, 0);
    const cu::FVector eye{10, 20, 30};
    const cu::FVector e = viewmodel::TurnedAbout(eye, eye, quarter);
    CHECK(within(e.X, 10, 1e-9) && within(e.Y, 20, 1e-9) && within(e.Z, 30, 1e-9));
    const cu::FVector a = viewmodel::TurnedAbout({110, 20, 30}, eye, quarter);
    CHECK(within(a.X, 10, 1e-9) && within(a.Y, 120, 1e-9) && within(a.Z, 30, 1e-9));
    // The profile's section.
    const std::string base = "schema = 1\n[weapon]\nparts = [\"pawn.ArmsMesh\"]\nfov = \"pawn.Weapon.WeaponDefinition.MeshFOV\"\n";
    const profile::Profile p = profile::Parse(base + "narrows_with_zoom = true\n", "weapon");
    CHECK(p.weapon && p.weapon->parts.size() == 1 && p.weapon->narrowsWithZoom &&
          p.weapon->fov && p.weapon->fov->text == "pawn.Weapon.WeaponDefinition.MeshFOV" && p.weapon->fovParameter.empty());
    const profile::Profile m = profile::Parse(
        "schema = 1\n[weapon]\nparts = [\"pawn.FPVMesh\"]\nfov_parameter = \"FOV\"\nnarrows_with_zoom = false\n", "weapon");
    CHECK(m.weapon && !m.weapon->fov && m.weapon->fovParameter == "FOV" && m.weapon->viewBone.empty());
    const profile::Profile v = profile::Parse("schema = 1\n[weapon]\nparts = [\"pawn.FPVMesh\"]\nfov_parameter = \"FOV\"\n"
                                              "narrows_with_zoom = false\nview_bone = \"camera\"\n",
                                              "weapon");
    CHECK(v.weapon && v.weapon->viewBone == "camera" && v.weapon->turnBone.empty());
    const profile::Profile tb = profile::Parse("schema = 1\n[weapon]\nparts = [\"pawn.FPVMesh\"]\nfov_parameter = \"FOV\"\n"
                                               "narrows_with_zoom = false\nview_bone = \"camera\"\nturn_bone = \"spine\"\n",
                                               "weapon");
    CHECK(tb.weapon && tb.weapon->turnBone == "spine");
    const auto refused = [&](const std::string& text) {
        try {
            profile::Parse(text, "bad weapon");
        } catch (const std::runtime_error&) {
            return true;
        }
        return false;
    };
    CHECK(refused(base));
    CHECK(refused("schema = 1\n[weapon]\nparts = []\nfov = \"pawn.F\"\nnarrows_with_zoom = false\n"));
    CHECK(refused("schema = 1\n[weapon]\nparts = [\"pawn.ArmsMesh\"]\nnarrows_with_zoom = false\n"));
    CHECK(refused("schema = 1\n[weapon]\nparts = [\"pawn.Get()\"]\nfov = \"pawn.F\"\nnarrows_with_zoom = false\n"));
    CHECK(refused(base + "fov_parameter = \"FOV\"\nnarrows_with_zoom = false\n"));
    CHECK(refused("schema = 1\n[weapon]\nparts = [\"pawn.FPVMesh\"]\nfov_parameter = \"\"\nnarrows_with_zoom = false\n"));
    CHECK(refused("schema = 1\n[weapon]\nparts = [\"pawn.FPVMesh\"]\nfov_parameter = \"FOV\"\nnarrows_with_zoom = false\n"
                  "view_bone = \"\"\n"));
    CHECK(refused("schema = 1\n[weapon]\nparts = [\"pawn.FPVMesh\"]\nfov_parameter = \"FOV\"\nnarrows_with_zoom = false\n"
                  "view_bone = \"camera\"\nturn_bone = \"\"\n"));
    // UE3 turns whole components through a FOV path; the material parameter and
    // the view bone are UE4's and UE5's.
    const std::string ue3 = "[weapon]\nparts = [\"pawn.ArmsMesh\"]\nfov = \"pawn.Weapon.MeshFOV\"\nnarrows_with_zoom = true\n";
    CHECK(!Refused(ue3, true));
    CHECK(Refused("[weapon]\nparts = [\"pawn.ArmsMesh\"]\nfov_parameter = \"FOV\"\nnarrows_with_zoom = true\n", true));
    CHECK(Refused(ue3 + "view_bone = \"camera\"\n", true));
    CHECK(Refused(ue3 + "turn_bone = \"spine\"\n", true));
    // The picture shape the FOV is horizontal at, and what it is multiplied by: UE3's, with a FOV path.
    const std::string shaped = "[weapon]\nparts = [\"pawn.ArmsMesh\"]\nfov = \"controller.ForegroundFOV\"\nnarrows_with_zoom = false\n";
    const std::string aspect = "fov_aspect = [16, 9]\n", scaled = "fov_scale = \"controller.Scalar\"\n";
    const profile::Profile sh = profile::Parse("schema = 1\n" + shaped + aspect + scaled, "shaped");
    CHECK(sh.weapon && within(sh.weapon->fovAspect, 16.0 / 9.0, 1e-12) && sh.weapon->fovScale && sh.weapon->fovScale->text == "controller.Scalar");
    CHECK(!Refused(shaped + aspect + scaled, true));
    for (const char* bad : {"fov_aspect = 1.78\n", "fov_aspect = [16]\n", "fov_aspect = [16, 0]\n", "fov_aspect = [9, 16]\n"})
        CHECK(refused("schema = 1\n" + shaped + bad));
    CHECK(refused("schema = 1\n" + ue3 + aspect));
    const profile::Profile wide = profile::Parse("schema = 1\n[view]\n" + aspect, "wide");
    CHECK(within(wide.viewFovAspect, 16.0 / 9.0, 1e-12) && profile::Parse("schema = 1\n", "none").viewFovAspect == 0);
    CHECK(!Refused("[view]\n" + aspect, true) && refused("schema = 1\n[view]\nfov_aspect = [9, 16]\n"));
    const auto ue4Takes = [](const profile::Profile& p) {
        try {
            profile::RefuseUe3Only(p);
        } catch (const std::runtime_error&) {
            return false;
        }
        return true;
    };
    CHECK(!ue4Takes(wide));
    const std::string material = "schema = 1\n[weapon]\nparts = [\"pawn.FPVMesh\"]\nfov_parameter = \"FOV\"\nnarrows_with_zoom = false\n";
    CHECK(refused(material + aspect) && refused(material + scaled));
    // The parameter on a material parameter collection, named by its asset path.
    const std::string onCollection = "fov_collection = \"/Game/M/MPC.MPC\"\n";
    const profile::Profile held = profile::Parse(material + onCollection, "fov collection");
    CHECK(held.weapon && held.weapon->fovParameter == "FOV" && held.weapon->fovCollection == "/Game/M/MPC.MPC");
    CHECK(refused(material + "fov_collection = \"pawn.Params\"\n"));
    CHECK(refused("schema = 1\n[weapon]\nparts = [\"pawn.FPVMesh\"]\nfov = \"pawn.Fov\"\nnarrows_with_zoom = false\n" + onCollection));
    // The weapon's materials given the view's FOV: two keys, nothing else, and not on UE3.
    const std::string viewFov = "[weapon]\nview_fov_collection = \"pawn.Params\"\nview_fov_parameter = \"WeaponFov\"\n";
    const profile::Profile vf = profile::Parse("schema = 1\n" + viewFov, "view fov");
    CHECK(!vf.weapon && vf.weaponViewFov && vf.weaponViewFov->collection.text == "pawn.Params" && vf.weaponViewFov->parameter == "WeaponFov");
    CHECK(refused("schema = 1\n" + viewFov + "narrows_with_zoom = false\n"));
    CHECK(refused("schema = 1\n[weapon]\nview_fov_collection = \"pawn.Params\"\n"));
    CHECK(Refused(viewFov, true));
    // LocalTurn: a bone drawn at placed(scale * p) lands, after the turn in
    // component space, where the world turn about the eye puts that point.
    {
        const cu::FQuat4d worldTurn = cu::QuatFromEulerDeg(7, 20, -3);
        const cu::FVector pivot{120, -40, 175};
        const head_bones::Xf placed{cu::QuatFromEulerDeg(-4, 35, 2), {100, -20, 110}};
        const cu::FVector point{30, 12, -8};
        for (const double scale : {1.0, 1.3, -1.0}) {
            const cu::FVector shift{3, -2, 1.5};
            const head_bones::Xf local = viewmodel::LocalTurn(placed, scale, worldTurn, pivot, shift);
            const head_bones::Xf bone{cu::QuatFromEulerDeg(0, 0, 0), point};
            const cu::FVector moved = head_bones::Compose(local, bone).t;
            const auto world = [&](const cu::FVector& v) {
                return gun::Add(cu::QuatRotateVec(placed.q, {v.X * scale, v.Y * scale, v.Z * scale}), placed.t);
            };
            const cu::FVector want = gun::Add(viewmodel::TurnedAbout(world(point), pivot, worldTurn), shift);
            const cu::FVector got = world(moved);
            CHECK(within(got.X, want.X, 1e-6) && within(got.Y, want.Y, 1e-6) && within(got.Z, want.Z, 1e-6));
        }
    }
    // UE4 and UE5 turn one skeletal mesh's bones, kept off the camera's.
    const auto ue4Refused = [](const std::string& text) {
        try {
            weapon::CheckUe4(*profile::Parse("schema = 1\n" + text, "ue4 weapon").weapon, "ue4 weapon");
        } catch (const std::runtime_error&) {
            return true;
        }
        return false;
    };
    CHECK(!ue4Refused(shaped + "view_bone = \"Camera_Anim_JNT\"\n"));
    CHECK(ue4Refused(shaped + aspect + "view_bone = \"Camera_Anim_JNT\"\n"));
    CHECK(ue4Refused(shaped + scaled + "view_bone = \"Camera_Anim_JNT\"\n"));
    const std::string ue4 = "[weapon]\nparts = [\"pawn.FPVMesh\"]\nfov_parameter = \"FOV\"\nnarrows_with_zoom = false\n";
    CHECK(!ue4Refused(ue4 + "view_bone = \"Camera_Anim_JNT\"\n"));
    CHECK(ue4Refused(ue4));
    CHECK(ue4Refused("[weapon]\nparts = [\"pawn.FPVMesh\"]\nfov_parameter = \"FOV\"\nnarrows_with_zoom = true\n"
                     "view_bone = \"Camera_Anim_JNT\"\n"));
    CHECK(ue4Refused("[weapon]\nparts = [\"pawn.FPVMesh\", \"pawn.Gun\"]\nfov_parameter = \"FOV\"\nnarrows_with_zoom = false\n"
                     "view_bone = \"Camera_Anim_JNT\"\n"));
    // The shipped UE4 and UE5 [weapon] profiles meet those rules.
    {
        const char* name = "Indiana-Win64-Shipping.toml";
        std::ifstream in(std::filesystem::path(UHT_PROFILES_DIR) / name, std::ios::binary);
        CHECK(in.is_open());
        std::stringstream text;
        text << in.rdbuf();
        bool ok = true;
        try {
            const profile::Profile shipped = profile::Parse(text.str(), name);
            CHECK(shipped.weapon.has_value());
            if (shipped.weapon) weapon::CheckUe4(*shipped.weapon, name);
        } catch (const std::exception& e) {
            std::printf("  %s: %s\n", name, e.what());
            ok = false;
        }
        CHECK(ok);
    }
}

void TestReticleMath() {
    std::printf("-- UE3 crosshair projection\n");
    using ue3reticle::ProjectAim;
    const auto same = [](double a, double b) { return std::fabs(a - b) < 1e-6; };
    const Vec3 eye{100, 200, 50};
    const Rot clean{10, 40, 0};
    // A 90 degree horizontal field at 16:9.
    const double tanH = 1.0, tanV = 9.0 / 16.0;
    // No head pose: the aim is the middle of the screen.
    auto n = ProjectAim(eye, clean, eye, clean, std::nullopt, tanH, tanV);
    CHECK(n && same(n->x, 0) && same(n->y, 0));
    // Roll about the aim leaves the aim at the middle.
    n = ProjectAim(eye, clean, eye, {clean.pitch, clean.yaw, 20}, std::nullopt, tanH, tanV);
    CHECK(n && same(n->x, 0) && same(n->y, 0));
    // Head turned right 30 at pitch 0: the aim is left of the middle by tan 30.
    n = ProjectAim(eye, {0, 40, 0}, eye, {0, 70, 0}, std::nullopt, tanH, tanV);
    CHECK(n && same(n->x, -std::tan(30 * 3.14159265358979323846 / 180)) && same(n->y, 0));
    // Head tipped up 15: the aim is below the middle, and only below it.
    n = ProjectAim(eye, {0, 40, 0}, eye, {15, 40, 0}, std::nullopt, tanH, tanV);
    CHECK(n && same(n->x, 0) && same(n->y, -std::tan(15 * 3.14159265358979323846 / 180) / tanV));
    // Pitch and roll together: no sideways wander.
    n = ProjectAim(eye, {0, 40, 0}, eye, {15, 40, 25}, std::nullopt, tanH, tanV);
    CHECK(n && n->y < 0);
    // A 30 unit lean right with a wall 100 out: the hit is 30 left of the eye, 100 ahead.
    const Rot level{0, 0, 0};
    n = ProjectAim({0, 0, 0}, level, {0, 30, 0}, level, 100.0, tanH, tanV);
    CHECK(n && same(n->x, -0.3) && same(n->y, 0));
    // With nothing in reach the lean leaves the aim at the middle.
    n = ProjectAim({0, 0, 0}, level, {0, 30, 0}, level, std::nullopt, tanH, tanV);
    CHECK(n && same(n->x, 0));
    // Turned 120 away, the aim is behind the view.
    CHECK(!ProjectAim(eye, {0, 0, 0}, eye, {0, 120, 0}, std::nullopt, tanH, tanV));

    // A mark the game projected onto the clean view, carried onto the drawn one.
    {
        using ue3reticle::Reproject;
        const ue3reticle::Ndc off{0.3, -0.2};
        const Vec3 ahead{eye.x + 500 * ue3reticle::RotatorBasis(clean).forward.x,
                         eye.y + 500 * ue3reticle::RotatorBasis(clean).forward.y,
                         eye.z + 500 * ue3reticle::RotatorBasis(clean).forward.z};
        // No head pose: the mark stays where the game put it.
        auto m = Reproject(eye, clean, eye, clean, off, ahead, tanH, tanV);
        CHECK(m && same(m->x, 0.3) && same(m->y, -0.2));
        m = Reproject(eye, clean, eye, clean, off, std::nullopt, tanH, tanV);
        CHECK(m && same(m->x, 0.3) && same(m->y, -0.2));
        // A turn alone moves it the same at any depth: a mark at the middle
        // goes where the aim does.
        m = Reproject(eye, {0, 40, 0}, eye, {0, 70, 0}, {0, 0}, ahead, tanH, tanV);
        CHECK(m && same(m->x, -std::tan(30 * 3.14159265358979323846 / 180)) && same(m->y, 0));
        const auto deep = Reproject(eye, clean, eye, {clean.pitch + 5, clean.yaw - 20, 10}, off, ahead, tanH, tanV);
        const auto endless = Reproject(eye, clean, eye, {clean.pitch + 5, clean.yaw - 20, 10}, off, std::nullopt, tanH, tanV);
        CHECK(deep && endless && same(deep->x, endless->x) && same(deep->y, endless->y));
        // A 30 unit lean right with the marked actor 100 ahead: the mark at the
        // middle goes 0.3 left, at the actor's depth wherever it stands across.
        m = Reproject({0, 0, 0}, level, {0, 30, 0}, level, {0, 0}, Vec3{100, 0, 0}, tanH, tanV);
        CHECK(m && same(m->x, -0.3) && same(m->y, 0));
        m = Reproject({0, 0, 0}, level, {0, 30, 0}, level, {0, 0}, Vec3{100, 60, 0}, tanH, tanV);
        CHECK(m && same(m->x, -0.3));
        // An actor behind the clean eye gives no depth: the mark is taken at
        // infinity, where a lean does not move it.
        m = Reproject({0, 0, 0}, level, {0, 30, 0}, level, {0, 0}, Vec3{-100, 0, 0}, tanH, tanV);
        CHECK(m && same(m->x, 0) && same(m->y, 0));
        // Turned 120 away, the mark is behind the drawn view.
        CHECK(!Reproject(eye, {0, 0, 0}, eye, {0, 120, 0}, {0, 0}, std::nullopt, tanH, tanV));
    }
    // A stage laid over the screen, centre 640,480 and 640 by 360 to its edges.
    {
        const ue3reticle::StageFrame f{{640, 480}, {640, 360}};
        const ue3reticle::Ndc at = ue3reticle::NdcOfStage(f, 960, 300);
        CHECK(same(at.x, 0.5) && same(at.y, 0.5));
        double x = 0, y = 0;
        ue3reticle::StageOfNdc(f, at, x, y);
        CHECK(same(x, 960) && same(y, 300));
        ue3reticle::StageOfNdc(f, {-1, -1}, x, y);
        CHECK(same(x, 0) && same(y, 840));
    }
    // A 1280 by 720 stage shown whole on the view: on 32:9 its height fills
    // the view and the view runs 1280 past its middle each way across; on
    // 16:10 its width fills it and the view runs 400 up and down.
    {
        auto f = ue3reticle::FittedStage(1280, 720, 1.4004, 1.4004 * 1440 / 5120);
        CHECK(same(f.centre[0], 640) && same(f.centre[1], 360) && same(f.half[0], 1280) && same(f.half[1], 360));
        f = ue3reticle::FittedStage(1280, 720, 1.2, 1.2 * 10 / 16);
        CHECK(same(f.half[0], 640) && same(f.half[1], 400));
        f = ue3reticle::FittedStage(1280, 720, 1.6, 0.9);
        CHECK(same(f.half[0], 640) && same(f.half[1], 360));
        // The stage's right edge on 32:9 is half way from the view's middle to its edge.
        const ue3reticle::Ndc at = ue3reticle::NdcOfStage(ue3reticle::FittedStage(1280, 720, 3.2, 0.9), 1280, 360);
        CHECK(same(at.x, 0.5) && same(at.y, 0));
    }

    // Canvas.DeProject's ray carried from the drawn view onto the clean one.
    {
        using ue3reticle::CleanRay;
        const auto sameVec = [](const Vec3& a, const Vec3& b) {
            return std::fabs(a.x - b.x) < 1e-6 && std::fabs(a.y - b.y) < 1e-6 && std::fabs(a.z - b.z) < 1e-6;
        };
        // The drawn view's centre ray, head turned 25 and leaned 30 right:
        // the clean view's centre ray, from the clean eye.
        const Rot aim{-5, 40, 0}, turned{-5, 65, 0};
        const Vec3 cleanEye{100, 200, 50};
        const Vec3 leaned{cleanEye.x + 30 * ue3reticle::RotatorBasis(aim).right.x,
                          cleanEye.y + 30 * ue3reticle::RotatorBasis(aim).right.y, cleanEye.z};
        const ue3reticle::Ray centre{leaned, ue3reticle::RotatorBasis(turned).forward};
        const ue3reticle::Ray c = CleanRay(leaned, turned, cleanEye, aim, centre);
        CHECK(sameVec(c.origin, cleanEye));
        CHECK(sameVec(c.direction, ue3reticle::RotatorBasis(aim).forward));
        // A ray through another point of the screen keeps its place on the
        // screen: its parts along the view's own axes are kept.
        const ue3reticle::Basis d = ue3reticle::RotatorBasis(turned), k = ue3reticle::RotatorBasis(aim);
        const Vec3 off{d.forward.x + 0.3 * d.right.x - 0.2 * d.up.x, d.forward.y + 0.3 * d.right.y - 0.2 * d.up.y,
                       d.forward.z + 0.3 * d.right.z - 0.2 * d.up.z};
        const ue3reticle::Ray o = CleanRay(leaned, turned, cleanEye, aim, {{leaned.x + 2, leaned.y, leaned.z}, off});
        CHECK(same(ue3reticle::Dot(o.direction, k.forward), 1) && same(ue3reticle::Dot(o.direction, k.right), 0.3) &&
              same(ue3reticle::Dot(o.direction, k.up), -0.2));
        const Vec3 rel{o.origin.x - cleanEye.x, o.origin.y - cleanEye.y, o.origin.z - cleanEye.z};
        CHECK(same(ue3reticle::Dot(rel, k.forward), 2 * d.forward.x) && same(ue3reticle::Dot(rel, k.right), 2 * d.right.x));
        // With no pose it is the ray it was.
        const ue3reticle::Ray same0 = CleanRay(cleanEye, aim, cleanEye, aim, {{1, 2, 3}, off});
        CHECK(sameVec(same0.origin, {1, 2, 3}) && sameVec(same0.direction, off));
    }

    float proj[16] = {1.0f, 0, 0, 0, 0, 1.7777778f, 0, 0, 0.001f, 0, 0.9999f, 1.0f, 0, 0, -10.0f, 0};
    CHECK(ue3reticle::LooksLikeProjection(proj));
    proj[15] = 1.0f;
    CHECK(!ue3reticle::LooksLikeProjection(proj));
    proj[15] = 0;
    // A frame refused here leaves the gun and the crosshair on an older
    // frame's field of view. Colonial Marines' sights are 50 degrees wide at
    // every shape, and a 10x scope on its 72 degree view is 8.3.
    for (const Shape& s : ScreenShapes())
        for (const double fovH : {72.0, 50.0, 8.3}) {
            const double halfWidth = std::tan(fovH / 2 * 3.14159265358979323846 / 180.0);
            proj[0] = static_cast<float>(1.0 / halfWidth);
            proj[5] = static_cast<float>(s.picture.picture.width / s.picture.picture.height / halfWidth);
            CHECK(ue3reticle::LooksLikeProjection(proj));
        }
    proj[5] = 1000.0f;
    CHECK(!ue3reticle::LooksLikeProjection(proj));

    // A Scaleform display object 1000 twips deep in a perspective HUD: the
    // move found puts its origin where it was asked to go.
    const float identity[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    const float world[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 300, -200, 1000, 1};
    // Column-major: clip = (x, y, z, (z + 20000) / 20000) scaled to the stage.
    const float hud[16] = {1.0f / 19200, 0, 0, 0, 0, -1.0f / 10800, 0, 0, 0, 0, 0, 1.0f / 20000, 0, 0, 0, 1};
    const auto clip = [&](const double v[4], double out[4]) {
        for (int row = 0; row < 4; ++row) {
            out[row] = 0;
            for (int col = 0; col < 4; ++col) out[row] += hud[col * 4 + row] * v[col];
        }
    };
    const auto move = ue3reticle::HudMove(world, identity, identity, hud, 0.25, -0.1);
    CHECK(move.has_value());
    if (move) {
        const double before[4] = {300, -200, 1000, 1}, after[4] = {300 + move->x * 20, -200 + move->y * 20, 1000, 1};
        double b[4], c[4];
        clip(before, b);
        clip(after, c);
        CHECK(std::fabs(c[0] / c[3] - b[0] / b[3] - 0.25) < 1e-6);
        CHECK(std::fabs(c[1] / c[3] - b[1] / b[3] + 0.1) < 1e-6);
    }
}

[[maybe_unused]] void TestHudProjection() {
    std::printf("-- UE3 HUD projection rebuilt with the head\n");
    // Thief's ThiefCamera mPerspetiveMatrix at a 90 degree view, 16:9 (w-thief run r1).
    const float projection[16] = {1, 0, 0, 0, 0, 1.7778f, 0, 0, 0, 0, 0.9990f, 1, 0, 0, -5, 0};
    ue3hud::Matrix p{};
    for (int i = 0; i < 16; ++i) p[i] = projection[i];
    const auto built = [&](const Vec3& eye, const Rot& r) {
        const ue3reticle::Basis b = ue3reticle::RotatorBasis(r);
        const Vec3 axes[3] = {b.right, b.up, b.forward};
        return ue3hud::Multiply(ue3hud::View(eye, axes), p);
    };
    const auto floats = [](const ue3hud::Matrix& m) {
        std::array<float, 16> f{};
        for (int i = 0; i < 16; ++i) f[i] = static_cast<float>(m[i]);
        return f;
    };
    const auto ndc = [](const ue3hud::Matrix& m, const Vec3& pt, double& x, double& y) {
        double c[4];
        for (int col = 0; col < 4; ++col) c[col] = pt.x * m[col] + pt.y * m[4 + col] + pt.z * m[8 + col] + m[12 + col];
        x = c[0] / c[3];
        y = c[1] / c[3];
        return c[3];
    };
    const auto alike = [](const ue3hud::Matrix& a, const ue3hud::Matrix& b, double tolerance) {
        for (int i = 0; i < 16; ++i)
            if (!(std::fabs(a[i] - b[i]) <= tolerance * std::fmax(1.0, std::fabs(b[i])))) return false;
        return true;
    };
    // The view point's eye, and the camera's 18 units above it: the camera
    // keeps its own eye, which is what the rebuild keeps (w-thief run r2 read
    // row 3 about 18 off a matrix built from the view point's eye).
    const Vec3 eye{-30636.8, 10813.6, 344.9}, camera{-30636.8, 10813.6, 362.9};
    const Rot clean{-16.3, 90.0, 0.0};
    const std::array<float, 16> game = floats(built(camera, clean));
    std::string why;
    // No head pose: the game's own matrix back.
    {
        const auto same = ue3hud::DrawnViewProjection(game.data(), projection, ue3hud::DeltaOf(eye, clean, eye, clean), why);
        CHECK(same && alike(*same, built(camera, clean), 1e-5));
    }
    // The head turned 25 degrees right: the camera's eye with the turned view, and
    // a point down the clean aim lands left of the middle where the reticle's
    // projection puts it.
    const Rot turned{clean.pitch, clean.yaw + 25, clean.roll};
    const auto drawn = ue3hud::DrawnViewProjection(game.data(), projection, ue3hud::DeltaOf(eye, clean, eye, turned), why);
    CHECK(drawn && alike(*drawn, built(camera, turned), 1e-5));
    if (drawn) {
        const ue3reticle::Basis b = ue3reticle::RotatorBasis(clean);
        const Vec3 ahead{camera.x + b.forward.x * 500, camera.y + b.forward.y * 500, camera.z + b.forward.z * 500};
        double x = 1, y = 1;
        CHECK(ndc(*drawn, ahead, x, y) > 0);
        const auto aim = ue3reticle::ProjectAim(camera, clean, camera, turned, 500.0, 1.0, 1 / 1.7778);
        CHECK(aim && std::fabs(x - aim->x) < 1e-5 && std::fabs(y - aim->y) < 1e-5 && x < -0.4);
    }
    // A lean: the eye 20 cm right of the clean one sees a point 500 ahead 0.04 left.
    {
        const ue3reticle::Basis b = ue3reticle::RotatorBasis(clean);
        const Vec3 leaned{eye.x + b.right.x * 20, eye.y + b.right.y * 20, eye.z + b.right.z * 20};
        const auto lean = ue3hud::DrawnViewProjection(game.data(), projection, ue3hud::DeltaOf(eye, clean, leaned, clean), why);
        CHECK(lean.has_value());
        if (lean) {
            const Vec3 ahead{camera.x + b.forward.x * 500, camera.y + b.forward.y * 500, camera.z + b.forward.z * 500};
            double x = 1, y = 1;
            ndc(*lean, ahead, x, y);
            CHECK(std::fabs(x + 20.0 / 500.0) < 1e-5 && std::fabs(y) < 1e-5);
        }
    }
    // Every axis at once from a pitched clean view: the head turned, pitched
    // and rolled, the eye moved up and forward as well as right.
    {
        const ue3reticle::Basis b = ue3reticle::RotatorBasis(clean);
        const Rot head{clean.pitch - 15, clean.yaw + 10, clean.roll + 5};
        const Vec3 move{b.right.x * 6 + b.up.x * 4 + b.forward.x * 9, b.right.y * 6 + b.up.y * 4 + b.forward.y * 9,
                        b.right.z * 6 + b.up.z * 4 + b.forward.z * 9};
        const Vec3 moved{eye.x + move.x, eye.y + move.y, eye.z + move.z};
        const auto all = ue3hud::DrawnViewProjection(game.data(), projection, ue3hud::DeltaOf(eye, clean, moved, head), why);
        CHECK(all && alike(*all, built(Vec3{camera.x + move.x, camera.y + move.y, camera.z + move.z}, head), 1e-5));
    }
    // A camera facing 60 degrees from the clean view (a cutscene's) is left
    // alone; one 20 degrees on (a quick turn since the view drawn last) is not.
    {
        const std::array<float, 16> other = floats(built(camera, Rot{clean.pitch, clean.yaw + 60, clean.roll}));
        CHECK(!ue3hud::DrawnViewProjection(other.data(), projection, ue3hud::DeltaOf(eye, clean, eye, turned), why));
        CHECK(why.find("45 degrees") != std::string::npos);
        const Rot on{clean.pitch, clean.yaw + 20, clean.roll};
        const std::array<float, 16> turning = floats(built(camera, on));
        const auto later = ue3hud::DrawnViewProjection(turning.data(), projection, ue3hud::DeltaOf(eye, clean, eye, turned), why);
        CHECK(later && alike(*later, built(camera, Rot{on.pitch, on.yaw + 25, on.roll}), 1e-5));
    }
    // A matrix that is not a view times this projection is left alone.
    {
        std::array<float, 16> bent = game;
        bent[0] *= 1.05f;
        CHECK(!ue3hud::DrawnViewProjection(bent.data(), projection, ue3hud::DeltaOf(eye, clean, eye, turned), why));
        CHECK(why.find("rigid") != std::string::npos);
        const float flat[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
        CHECK(!ue3hud::DrawnViewProjection(game.data(), flat, ue3hud::DeltaOf(eye, clean, eye, turned), why));
        CHECK(why.find("no inverse") != std::string::npos);
    }
    // The profile section.
    const std::string section = "[hud_projection]\ncamera = \"controller.PlayerCamera\"\nview_projection = \"mVP\"\n"
                                "projection = \"mP\"\nupdate = \"Update\"\n";
    CHECK(!Refused(section, true));
    CHECK(Refused("[hud_projection]\ncamera = \"controller.PlayerCamera\"\nview_projection = \"mVP\"\nprojection = \"mP\"\n", true));
    CHECK(Refused("[hud_projection]\ncamera = \"world.Camera\"\nview_projection = \"mVP\"\nprojection = \"mP\"\n"
                  "update = \"Update\"\n", true));
    CHECK(Refused(section + "extra = 1\n", true));
    CHECK(Refused(section + "[first_person]\nbone = \"b_Head\"\n[hotkeys]\nfirst_person = \"Delete\"", true));
    const profile::Profile parsed = profile::Parse("schema = 1\n" + section, "hud");
    CHECK(parsed.hudProjection && parsed.hudProjection->camera.text == "controller.PlayerCamera" &&
          parsed.hudProjection->viewProjection == "mVP" && parsed.hudProjection->projection == "mP" &&
          parsed.hudProjection->update == "Update");
}

// A jump to `to` after `before`, a call where `op` is E8, and `after` behind it.
std::uintptr_t GoesTo(Arena& a, std::vector<std::uint8_t> before, std::uintptr_t to, std::uint8_t op = 0xE9, const std::vector<std::uint8_t>& after = {}) {
    const std::size_t at = before.size();
    before.insert(before.end(), {op, 0, 0, 0, 0});
    before.insert(before.end(), after.begin(), after.end());
    const std::uintptr_t f = a.Function(before);
    a.Put(f + at + 1, static_cast<std::int32_t>(static_cast<std::intptr_t>(to) - static_cast<std::intptr_t>(f + at + 5)));
    return f;
}

// What a second base class of the object `back` bytes on has in its vtable for the object's own function `to`.
std::uintptr_t MovedBack(Arena& a, std::int32_t back, std::uintptr_t to) {
    std::vector<std::uint8_t> sub;
#if defined(_WIN64)
    sub.push_back(0x48);
#endif
    if (back < 0x80) {
        sub.insert(sub.end(), {0x83, 0xE9, static_cast<std::uint8_t>(back)});
    } else {
        sub.insert(sub.end(), {0x81, 0xE9, 0, 0, 0, 0});
        std::memcpy(&sub[sub.size() - 4], &back, 4);
    }
    return GoesTo(a, sub, to);
}

void TestSeenOnPicture() {
    std::printf("-- where the drawn view has what the shot meets\n");
    using namespace ue3reticle;
    const auto same = [](double a, double b) { return std::abs(a - b) < 1e-6; };
    // Drawn as it was aimed: in the middle, as far ahead as it is.
    const Vec3 ahead = RotatorBasis({0, 90, 0}).forward;
    const auto still = SeenOnPicture({100, 0, 0}, ahead, 500, {100, 0, 0}, {0, 90, 0}, 1, 0.5);
    CHECK(still && same(still->x, 0.5) && same(still->y, 0.5) && same(still->ahead, 500));
    // The head leans 50 to the right and 25 up: it is to the left of the middle and below it, and no closer.
    const auto leaned = SeenOnPicture({0, 0, 0}, {1, 0, 0}, 500, {0, 50, 25}, {0, 0, 0}, 1, 0.5);
    CHECK(leaned && same(leaned->x, 0.45) && same(leaned->y, 0.55) && same(leaned->ahead, 500));
    // Turned 45 degrees to the right, the edge of a view with a tangent of 1 is on it.
    const auto turned = SeenOnPicture({0, 0, 0}, {1, 0, 0}, 500, {0, 0, 0}, {0, 45, 0}, 1, 0.5);
    CHECK(turned && same(turned->x, 0) && same(turned->y, 0.5) && same(turned->ahead, 500 * std::sqrt(0.5)));
    CHECK(!SeenOnPicture({0, 0, 0}, {1, 0, 0}, 500, {0, 0, 0}, {0, 180, 0}, 1, 0.5));
}

// A Quest 3's lenses: each shows more to the outside than to the nose.
vr::View Headset() {
    vr::View v;
    v.width = 2064, v.height = 2208;
    v.eyes[0].fov = {-0.94f, 0.70f, 0.77f, -0.96f};
    v.eyes[1].fov = {-0.70f, 0.94f, 0.77f, -0.96f};
    v.eyes[0].fromHead = {{-0.032f, 0, 0}, {0, 0, 0, 1}};
    v.eyes[1].fromHead = {{0.032f, 0, 0}, {0, 0, 0, 1}};
    return v;
}

void TestInsideShape() {
    std::printf("-- what the engine draws for a lens\n");
    const vr::View v = Headset();
    const ue3inside::Shape shape = ue3inside::ShapeFor(v);
    CHECK(std::fabs(shape.tanH - std::tan(0.94)) < 1e-5 && shape.tanV >= std::tan(0.96) - 1e-6 && shape.tanV < std::tan(0.96) * 1.005);
    CHECK(shape.size.width % 8 == 0 && shape.size.height % 8 == 0);
    CHECK(std::fabs(shape.tanH / shape.tanV - static_cast<double>(shape.size.width) / shape.size.height) < 1e-9);
    const ue3inside::Cuts cuts = ue3inside::CutsFor(v, shape);
    // As many pixels as the lens has where it has them closest, and as close the other way.
    CHECK(cuts.size.width >= 2064 && cuts.size.width <= 2072 && cuts.size.height >= 2208 && cuts.size.height <= 2248);
    CHECK(cuts.from[0].x == 0 && cuts.from[1].x + cuts.size.width == shape.size.width);
    for (std::size_t eye = 0; eye < 2; ++eye) {
        const vr::Edges wants = headset::EdgesOf(v.eyes[eye].fov), has = headset::EdgesOf(cuts.fov[eye]);
        const double pixel = 2 * shape.tanH / shape.size.width;
        for (const auto& [a, b] : {std::pair{-wants.left, -has.left}, std::pair{wants.right, has.right}, std::pair{wants.up, has.up}, std::pair{-wants.down, -has.down}})
            CHECK(b > a - pixel / 100 && b < a + 3 * pixel);
        CHECK(cuts.from[eye].x >= 0 && cuts.from[eye].y >= 0 && cuts.from[eye].y + cuts.size.height <= shape.size.height);
        // Where a point ahead comes out in the engine's picture, and in the part of it by the angles that are said.
        const double t = 0.3, inAll = (t / shape.tanH + 1) / 2 * shape.size.width - cuts.from[eye].x;
        CHECK(std::fabs((t - has.left) / (has.right - has.left) * cuts.size.width - inAll) < 0.01);
    }
    // A game that draws 16:9 whatever it is asked for: all of both lenses, which it takes a wider picture for.
    const ue3inside::Shape wide = ue3inside::ShapeFor(v, 16.0 / 9);
    CHECK(std::fabs(static_cast<double>(wide.size.width) / wide.size.height * 9 / 16 - 1) < 0.005 && wide.tanH > shape.tanH * 1.5);
    const ue3inside::Cuts from = ue3inside::CutsFor(v, wide);
    CHECK(from.size.width >= 2064 && from.size.width <= 2072 && from.size.height >= 2208 && from.size.height <= 2248);
    for (std::size_t eye = 0; eye < 2; ++eye) {
        const vr::Edges wants = headset::EdgesOf(v.eyes[eye].fov), has = headset::EdgesOf(from.fov[eye]);
        CHECK(has.left <= wants.left + 1e-4 && has.right >= wants.right - 1e-4 && has.up >= wants.up - 1e-4 && has.down <= wants.down + 1e-4);
    }
    // One that draws narrower than the lens needs is asked for more up and down.
    const ue3inside::Shape tall = ue3inside::ShapeFor(v, 0.5);
    CHECK(tall.tanH == shape.tanH && std::fabs(tall.tanV / tall.tanH - 2) < 0.01);
    // The game drew less than it was asked to: all there is of it, at the angles it was drawn at.
    ue3inside::Shape less = shape;
    less.tanH /= 2, less.tanV /= 2;
    const ue3inside::Cuts part = ue3inside::CutsFor(v, less);
    CHECK(part.from[0].x == 0 && part.size.width <= shape.size.width && part.size.height <= shape.size.height);
    CHECK(std::fabs(std::tan(-part.fov[0].left) - less.tanH) < 1e-4);
}

void TestInsideLens() {
    std::printf("-- the FOV an eye is asked for by\n");
    const auto tanOf = [](double deg) { return std::tan(deg * 3.14159265358979323846 / 360); };
    ue3inside::Lens lens;
    CHECK(std::fabs(lens.DegFor(1) - 90) < 1e-9);
    // A game that takes the FOV for the height of its 16:9 screen, whatever the shape drawn.
    const double wide = 16.0 / 9;
    CHECK(lens.Drew(1.4, wide * tanOf(lens.DegFor(1.4))));
    const double now = wide * tanOf(lens.DegFor(1.4));
    CHECK(std::fabs(now - 1.4) < 1e-9 && lens.Drew(1.4, now));
    // One that draws by a number of its own.
    ue3inside::Lens other;
    int tries = 1;
    while (other.Drew(1.4, 0.7) && tries < 1000) ++tries;
    CHECK(tries == 30);
}

void TestInsidePanel() {
    std::printf("-- the matrix a game puts its marks on the HUD by\n");
    using namespace ue3reticle;
    const Vec3 at{-81234.5, 40321.25, 512};
    const Rot turned{-12, 131, 3};
    float deep[16]{};
    deep[0] = 0.8f, deep[5] = 0.8f * 16 / 9, deep[10] = 1.0002f, deep[11] = 1, deep[14] = -10.002f;
    const ue3inside::Matrix own = ue3inside::WorldToPicture(at, RotatorBasis(turned), {deep[0], deep[5], 0, 0}, deep);
    const auto put = [](const ue3inside::Matrix& m, const Vec3& p) {
        const double v[4]{p.x, p.y, p.z, 1};
        std::array<double, 4> out{};
        for (std::size_t c = 0; c < 4; ++c)
            for (std::size_t r = 0; r < 4; ++r) out[c] += v[r] * m[r * 4 + c];
        return std::array{out[0] / out[3], out[1] / out[3], out[3]};
    };
    // Down its own axis is the middle, and 45 degrees to the right is where a tangent of 1 comes out.
    const Basis b = RotatorBasis(turned);
    const auto off = [&](double ahead, double right, double up) {
        return Vec3{at.x + b.forward.x * ahead + b.right.x * right + b.up.x * up, at.y + b.forward.y * ahead + b.right.y * right + b.up.y * up,
                    at.z + b.forward.z * ahead + b.right.z * right + b.up.z * up};
    };
    auto n = put(own, off(500, 0, 0));
    CHECK(std::fabs(n[0]) < 1e-6 && std::fabs(n[1]) < 1e-6 && std::fabs(n[2] - 500) < 1e-6);
    n = put(own, off(500, 500, -250));
    CHECK(std::fabs(n[0] - 0.8) < 1e-6 && std::fabs(n[1] + 0.4 * 0.8 * 16 / 9 / 0.8) < 1e-6);

    // In the view that is handed back it lies among other things, in single precision.
    std::vector<std::uint8_t> view(0x300, 0x3F);
    std::array<float, 16> kept;
    std::ranges::transform(own, kept.begin(), [](double v) { return static_cast<float>(v); });
    std::memcpy(view.data() + 0x40, deep, sizeof deep);
    std::memcpy(view.data() + 0x84, kept.data(), sizeof kept);
    headset::HudSight sight;
    sight.across = 0.4;
    sight.aside = {0.25, -0.5};
    const ue3inside::Matrix with = ue3inside::WorldToPicture(at, RotatorBasis({0, 131, 0}), ue3inside::LensOf(sight, 16.0 / 9), deep);
    CHECK(ue3inside::Replace(view, own, with, at) == 1);
    std::array<float, 16> has;
    std::memcpy(has.data(), view.data() + 0x84, sizeof has);
    CHECK(std::fabs(has[12] - with[12]) < 0.01 && std::fabs(has[0] - with[0]) < 1e-6 && std::memcmp(view.data() + 0x40, deep, sizeof deep) == 0);
    CHECK(ue3inside::Replace(view, own, with, at) == 0);

    // As the engine makes it, with its turns cut down to every fourth unit: 80 metres out that is 20 of them.
    const auto table = [](double degrees) { return std::floor(degrees * (65536.0 / 360) / 4) * 4 / (65536.0 / 360); };
    for (const Rot& r : {Rot{-3.7, -5.8, 0}, Rot{17.013, 91.009, 0}, Rot{-44.99, 224.996, 2.017}}) {
        const ue3inside::Matrix exact = ue3inside::WorldToPicture(at, RotatorBasis(r), {deep[0], deep[5], 0, 0}, deep);
        const ue3inside::Matrix engines = ue3inside::WorldToPicture(at, RotatorBasis({table(r.pitch), table(r.yaw), table(r.roll)}), {deep[0], deep[5], 0, 0}, deep);
        std::ranges::transform(engines, kept.begin(), [](double v) { return static_cast<float>(v); });
        std::memcpy(view.data() + 0x84, kept.data(), sizeof kept);
        CHECK(ue3inside::Replace(view, exact, with, at) == 1);
        // A view that looks a tenth of a degree elsewhere is another one.
        const ue3inside::Matrix other = ue3inside::WorldToPicture(at, RotatorBasis({r.pitch, r.yaw + 0.1, r.roll}), {deep[0], deep[5], 0, 0}, deep);
        std::memcpy(view.data() + 0x84, kept.data(), sizeof kept);
        CHECK(ue3inside::Replace(view, other, with, at) == 0);
    }
    // The panel's middle is a quarter of its half to the right of where the eye looks, and half of one below it.
    const Basis level = RotatorBasis({0, 131, 0});
    const double across = 0.25 * 0.4 * 300, up = -0.5 * 0.4 * 9 / 16 * 300;
    n = put(with, {at.x + level.forward.x * 300 + level.right.x * across, at.y + level.forward.y * 300 + level.right.y * across, at.z + up});
    CHECK(std::fabs(n[0]) < 1e-6 && std::fabs(n[1]) < 1e-6);
}

void TestFieldAnswered() {
    std::printf("-- the field a function answers\n");
    Arena a;
    const std::uintptr_t byte = a.Function({0x8B, 0x41, 0x2C, 0xC3});
    const std::uintptr_t dword = a.Function({0x8B, 0x81, 0x9C, 0x01, 0x00, 0x00, 0xC3});
    CHECK(ue3::FieldAnswered(a, byte) == 0x2C);
    CHECK(ue3::FieldAnswered(a, dword) == 0x19C);
    CHECK(ue3::FieldAnswered(a, MovedBack(a, 8, dword)) == 0x194);
    CHECK(ue3::FieldAnswered(a, MovedBack(a, 0x100, dword)) == 0x9C);
    CHECK(ue3::FieldAnswered(a, MovedBack(a, 8, MovedBack(a, 0x10, dword))) == 0x184);
    CHECK(ue3::FieldAnswered(a, GoesTo(a, {}, byte)) == 0x2C);
    // One that answers 0, one that adds two fields, and nothing at all.
    CHECK(!ue3::FieldAnswered(a, a.Function({0x33, 0xC0, 0xC3})));
    CHECK(!ue3::FieldAnswered(a, a.Function({0x8B, 0x41, 0x2C, 0x03, 0x41, 0x30, 0xC3})));
    CHECK(!ue3::FieldAnswered(a, 0));

#if defined(_WIN64)
    const std::uintptr_t close = a.Function({0x48, 0x8D, 0x41, 0x08, 0xC3}), distant = a.Function({0x48, 0x8D, 0x81, 0x64, 0x01, 0x00, 0x00, 0xC3});
#else
    const std::uintptr_t close = a.Function({0x8D, 0x41, 0x08, 0xC3}), distant = a.Function({0x8D, 0x81, 0x64, 0x01, 0x00, 0x00, 0xC3});
#endif
    CHECK(ue3::FieldPointedTo(a, close) == 8 && ue3::FieldPointedTo(a, distant) == 0x164);
    CHECK(ue3::FieldPointedTo(a, MovedBack(a, 0x5C, distant)) == 0x108);
    CHECK(!ue3::FieldPointedTo(a, byte) && !ue3::FieldAnswered(a, close));
}

void TestRenderTargetPart() {
    std::printf("-- the render target in a texture's resource\n");
    Arena a;
    constexpr std::size_t kPart = 0x5C, kWidth = 0xB0;
    const auto field = [&](std::uint8_t at) { return a.Function({0x8B, 0x81, at, 0x00, 0x00, 0x00, 0xC3}); };
    const std::uintptr_t none = a.Function({0x33, 0xC0, 0xC3});
    const std::uintptr_t width = field(kWidth), height = field(kWidth + 4);
    const auto vtable = [&](const std::vector<std::uintptr_t>& functions) {
        const std::uintptr_t at = a.Data(functions.size() * kPtr);
        for (std::size_t i = 0; i < functions.size(); ++i) a.Put(at + i * kPtr, functions[i]);
        return at;
    };
    // The resource's own functions answer its size as well, after those a render target has.
    const std::uintptr_t own = vtable({none, none, none, none, none, none, none, none, none, width, height});
    const std::uintptr_t part = vtable({none, none, MovedBack(a, kPart, width), MovedBack(a, kPart, height), none, none, none, none});
    const std::uintptr_t resource = a.Heap(0x100);
    a.Put(resource, own);
    a.Put(resource + kPart, part);
    a.Put(resource + kWidth, std::int32_t{2560});
    a.Put(resource + kWidth + 4, std::int32_t{720});

    const auto found = ue3::FindRenderTargetPart(a, a.module, resource, 0xC0, 2560, 720);
    CHECK(found && found->at == kPart && found->widthSlot == 2);
    CHECK(!ue3::FindRenderTargetPart(a, a.module, resource, 0xC0, 1280, 720));
    CHECK(!ue3::FindRenderTargetPart(a, a.module, resource, kPart, 2560, 720));

    // An older engine's asks the texture, which is the engine's object: `mov eax, [ecx + 0x4C]; mov eax, [eax + 0xB8]; ret`.
    {
        constexpr std::size_t kOlder = 0x30;
        const auto asks = [&](std::uint8_t of) {
#if defined(_WIN64)
            return a.Function({0x48, 0x8B, 0x41, 0x50, 0x8B, 0x80, of, 0x00, 0x00, 0x00, 0xC3});
#else
            return a.Function({0x8B, 0x41, 0x50, 0x8B, 0x80, of, 0x00, 0x00, 0x00, 0xC3});
#endif
        };
        const std::uintptr_t texture = a.Heap(0x100), older = a.Heap(0x100);
        a.Put(texture + 0xB8, std::int32_t{3200});
        a.Put(texture + 0xBC, std::int32_t{1200});
        a.Put(older, own);
        a.Put(older + kOlder, vtable({none, none, MovedBack(a, kOlder, asks(0xB8)), MovedBack(a, kOlder, asks(0xBC)), none, none, none, none}));
        CHECK(!ue3::FindRenderTargetPart(a, a.module, older, 0x60, 3200, 1200));
        a.Put(older + 0x50, texture);
        const auto asked = ue3::FindRenderTargetPart(a, a.module, older, 0x60, 3200, 1200);
        CHECK(asked && asked->at == kOlder && asked->widthSlot == 2);
        CHECK((ue3::ExtentOf(a, older + kOlder, 2) == ue3::Extent{3200, 1200}));
    }

    // One that was made larger than it was asked to, with a gamma of 1, answers what it was asked to be.
    {
        const std::uintptr_t one = a.Function({0xD9, 0xE8, 0xC3}), other = a.Function({0xD9, 0x05, 0, 0, 0, 0, 0xC3});
        const std::uintptr_t before = a.Data(17 * kPtr);
        a.Put(before, std::uintptr_t{0x1234});
        for (std::size_t i = 0; i < 16; ++i) a.Put(before + (1 + i) * kPtr, i == 2 ? width : i == 3 ? height : i == 4 ? one : none);
        const std::uintptr_t target = a.Heap(0x100);
        a.Put(target, before + kPtr);
        CHECK(ue3::HasPlainGamma(a, target, 2));
        a.Put(before + 5 * kPtr, other);
        CHECK(!ue3::HasPlainGamma(a, target, 2));

        float gamma = 2.2f;
        static int asked = 0;
        const ue3::Answers with(a, target, 2, {3200, 1200}, &gamma, [] { ++asked; }), without(a, target, 2, {640, 480}, nullptr, nullptr);
        struct {
            std::uintptr_t table;
        } made{with.Table()}, plain{without.Table()};
        const auto function = [](const auto& t, std::size_t slot) { return reinterpret_cast<const std::uintptr_t*>(t.table)[slot]; };
        const auto number = [&](const auto& t, std::size_t slot) { return reinterpret_cast<int(__fastcall*)(const void*)>(function(t, slot))(&t); };
        CHECK(number(made, 2) == 3200 && number(made, 3) == 1200 && number(plain, 2) == 640 && number(plain, 3) == 480);
        CHECK(asked == 1);
        const auto brightness = reinterpret_cast<float(__fastcall*)(const void*)>(function(made, 4));
        CHECK(brightness(&made) == 2.2f);
        gamma = 1.8f;
        CHECK(brightness(&made) == 1.8f);
        // The rest are the engine's, and so is what says which class it is of.
        CHECK(function(made, 0) == none && function(made, 15) == none && function(plain, 4) == other && reinterpret_cast<const std::uintptr_t*>(made.table)[-1] == 0x1234);
    }

    // The game's viewport is asked the same way, and answers from fields of its own.
    const std::uintptr_t viewport = a.Heap(0x100);
    a.Put(viewport, vtable({none, none, field(0x9C), field(0xA0), none, none, none, none}));
    a.Put(viewport + 0x9C, std::int32_t{1920});
    a.Put(viewport + 0xA0, std::int32_t{1080});
    CHECK((ue3::ExtentOf(a, viewport, 2) == ue3::Extent{1920, 1080}));
    CHECK(!ue3::ExtentOf(a, viewport, 0));
    CHECK(!ue3::ExtentOf(a, 0, 2));

    // Which plan a picture that came is of.
    const ue3::Extent screen{1920, 1080}, lens{2856, 2328};
    const auto slotOf = [](const std::optional<ue3::Coming::Frame>& f) { return f ? f->slot : -1; };
    ue3::Coming coming(2);
    CHECK(slotOf(coming.Came(screen)) == -1 && slotOf(coming.Missed()) == -1);
    coming.Add({0, screen});
    coming.Add({1, screen});
    CHECK(slotOf(coming.Came(screen)) == 0);
    coming.Add({2, screen});
    CHECK(slotOf(coming.Came(screen)) == 1 && slotOf(coming.Came(screen)) == 2 && slotOf(coming.Came(screen)) == 2);
    // One never comes: the renderer is a frame behind, so the next picture is of the one after it.
    for (int slot = 3; slot < 6; ++slot) coming.Add({slot, screen});
    CHECK(slotOf(coming.Came(screen)) == 4 && slotOf(coming.Came(screen)) == 5);
    // The headset takes over: a picture for the screen that is late has none of the headset's plans, and leaves them.
    coming.Add({6, screen});
    coming.Add({14, lens});
    CHECK(slotOf(coming.Came(lens)) == 14 && slotOf(coming.Came(screen)) == -1);
    coming.Add({15, lens});
    CHECK(slotOf(coming.Came(screen)) == -1 && slotOf(coming.Came(lens)) == 15);
    // Without pictures the plans are given up one by one.
    for (int slot = 20; slot < 25; ++slot) {
        coming.Add({slot, screen});
        CHECK(slotOf(coming.Missed()) == (slot < 22 ? -1 : slot - 2));
    }

    // Two pictures of each new size are not for the player's eyes.
    ue3::Resizing resizing;
    for (const ue3::Extent& size : {screen, lens, screen}) {
        CHECK(resizing.Is(size) && resizing.Is(size));
        for (int i = 0; i < 3; ++i) CHECK(!resizing.Is(size));
    }
    CHECK(resizing.Is(lens) && resizing.Is(screen) && resizing.Is(screen) && !resizing.Is(screen));
}

void TestFindPointer() {
    std::printf("-- where a frame points to what it is drawn into\n");
    Arena a;
    const std::uintptr_t family = a.Heap(0x80), viewport = a.Heap(0x10);
    a.Put(family + 0x1C, viewport);
    CHECK(ue3::FindPointer(a, family, 0x40, viewport) == std::size_t{0x1C});
    CHECK(ue3::FindPointer(a, family, 0x1C + sizeof(std::uintptr_t), viewport) == std::size_t{0x1C});
    CHECK(!ue3::FindPointer(a, family, 0x1C + sizeof(std::uintptr_t) - 1, viewport));
    CHECK(!ue3::FindPointer(a, family, 0x40, family));
}

void TestClassConstructor() {
    std::printf("-- the constructor a class makes its objects with\n");
    Arena a;
    const std::uintptr_t vtable = a.Data(0x40), other = a.Data(0x40);
    // Puts a vtable in the object, and goes on past a return in its middle where asked to.
    const auto sets = [&](std::uintptr_t what, bool late = false) {
        std::vector<std::uint8_t> code;
        if (late) code = {0x85, 0xC9, 0x75, 0x01, 0xC3};
#if defined(_WIN64)
        code.insert(code.end(), {0x48, 0x8D, 0x05, 0, 0, 0, 0});
        const std::size_t end = code.size();
        code.insert(code.end(), {0x48, 0x89, 0x01, 0xC3});
        const std::uintptr_t f = a.Function(code);
        a.Put(f + end - 4, static_cast<std::int32_t>(static_cast<std::intptr_t>(what) - static_cast<std::intptr_t>(f + end)));
#else
        code.insert(code.end(), {0xC7, 0x01, 0, 0, 0, 0});
        const std::size_t end = code.size();
        code.push_back(0xC3);
        const std::uintptr_t f = a.Function(code);
        a.Put(f + end - 4, static_cast<std::uint32_t>(what));
#endif
        return f;
    };
    const auto calls = [&](std::uintptr_t to) { return GoesTo(a, {0x85, 0xC9, 0x74, 0x05}, to, 0xE8, {0xC3}); };
    constexpr std::size_t kFrom = 0x40, kTo = 0x80;
    std::string why;
    const auto of = [&](const std::vector<std::uintptr_t>& functions) {
        const std::uintptr_t cls = a.Heap(0x100);
        a.Put(cls, sets(vtable));  // before what is looked through
        for (std::size_t i = 0; i < functions.size(); ++i) a.Put(cls + kFrom + 4 + i * kPtr, functions[i]);
        why.clear();
        return ue3::FindClassConstructor(a, a.module, cls, kFrom, kTo, vtable, why);
    };
    const std::uintptr_t another = sets(other), direct = sets(vtable), late = sets(vtable, true);
    const std::uintptr_t called = calls(direct), jumped = GoesTo(a, {}, direct);
    CHECK(of({another, direct}) == direct && why.empty());
    CHECK(of({another, late}) == late);
    CHECK(of({called, another}) == called);
    CHECK(of({jumped}) == jumped);
    CHECK(of({calls(called), calls(another)}) != 0);
    CHECK(of({calls(calls(called))}) == 0 && why == "0 functions in the class make its objects");
    CHECK(of({direct, direct}) == direct);
    CHECK(of({direct, late}) == 0 && why == "2 functions in the class make its objects");
    CHECK(of({another, vtable, 0}) == 0 && !why.empty());
}

// Counts the views as the engine does before it paints its screen black: Dishonored at RVA 0x2c6249.
void TestCountAlone() {
    using View = std::array<float, 4>;
    const auto painted = [](const std::vector<View>& views) {
        float left = 1600, top = 1200, right = 0, bottom = 0, area = 0;
        for (const View& v : views) {
            left = std::min(left, v[0]), top = std::min(top, v[1]);
            right = std::max(right, v[0] + v[2]), bottom = std::max(bottom, v[1] + v[3]);
            area += v[2] * v[3];
        }
        return area != (right - left) * (bottom - top);
    };
    std::vector<View> views{{0, 0, 1280, 720}, {0, 0, 1280, 720}};
    CHECK(painted(views));
    ue3::CountAlone(views[0].data(), {views[1].data()});
    CHECK(!painted(views));
    CHECK((views[0] == View{0, 0, 1280, 720}));
    // Two lenses, and the HUD's view held to 16:9 on a narrower screen.
    views = {{0, 0, 2856, 2328}, {0, 0, 2856, 2328}, {0, 150, 1600, 900}};
    CHECK(painted(views));
    ue3::CountAlone(views[2].data(), {views[0].data(), views[1].data()});
    CHECK(!painted(views));
    CHECK((views[2] == View{0, 150, 1600, 900}));
    // Two lenses that lie apart in one picture, with the HUD's view taken out of the list meanwhile.
    std::vector<View> lenses{{20, 10, 2700, 2300}, {2900, 10, 2700, 2300}};
    CHECK(painted(lenses));
    ue3::CountAlone(views[2].data(), {lenses[0].data(), lenses[1].data()});
    CHECK(!painted(lenses));
    // The view for a glass beside two eyes fills the box round all three, in a game whose call to its renderer is not found.
    const float across = 2856, high = 2328, glass = 1024;
    CHECK(!painted({{0, 0, across, high}, {across, 0, across, high}, {across * 2, 0, glass, high}}));
    CHECK(painted({{0, 0, across, high}, {across, 0, across, high}, {across * 2, 0, glass, glass}}));
}

// A game whose profile knows no glass is drawn just as it was before there was one: no pixel beside the eyes, and no view more.
void TestGlassBeside() {
    std::printf("-- what is seen through glass\n");
    const vr::View v = Headset();
    const ue3::Extent eye = ue3inside::ShapeFor(v).size;
    CHECK(ue3glass::WidthFor(v, false) == 0 && (ue3glass::PictureFor(eye, 0) == ue3::Extent{eye.width * 2, eye.height}));
    const int glass = ue3glass::WidthFor(v, true);
    const ue3::Extent all = ue3glass::PictureFor(eye, glass);
    CHECK(glass == vr::GlassPixels(v) && glass >= 256 && glass <= 1024 && all.width == eye.width * 2 + glass && all.height == eye.height);

    // One that comes out wrong for good is given up, and one that does for a moment is not.
    ue3glass::Misses misses;
    for (int i = 0; i < 100; ++i) CHECK(!misses.GivesUp(i % 20 == 0));
    CHECK(!misses.GivesUp(true));
    int frames = 1;
    while (!misses.GivesUp(false) && frames < 1000) ++frames;
    CHECK(frames == 30);
    // The first pictures without the room for it are as unfit to be seen as those of eyes of another size.
    ue3::Resizing resizing;
    for (const int beside : {glass, 0}) {
        const ue3::Extent whole = ue3glass::PictureFor(eye, beside);
        CHECK(resizing.Is(whole) && resizing.Is(whole) && !resizing.Is(whole));
    }

    int views[4]{};
    std::array<std::uintptr_t, 5> list{7, reinterpret_cast<std::uintptr_t>(&views[0]), reinterpret_cast<std::uintptr_t>(&views[1]),
                                       reinterpret_cast<std::uintptr_t>(&views[2]), reinterpret_cast<std::uintptr_t>(&views[3])};
    const auto lists = [&](std::int32_t count, const std::vector<const void*>& wanted) { return ue3glass::Lists({list.data(), count, 5}, 1, wanted); };
    CHECK(lists(4, {&views[0], &views[1], &views[2]}) && lists(5, {&views[0], &views[1], &views[2], &views[3]}));
    CHECK(!lists(5, {&views[0], &views[1], &views[2]}) && !lists(4, {&views[0], &views[2], &views[1]}));
    CHECK(!ue3glass::Lists({list.data(), 4, 3}, 1, {&views[0], &views[1], &views[2]}) && !ue3glass::Lists({nullptr, 4, 5}, 1, {&views[0], &views[1], &views[2]}));

    // The view is as high as the eyes', and the glass has the square in its middle.
    const double lens = vr::GlassLens(6), x = eye.width * 2, w = glass, h = eye.height;
    const auto part = ue3glass::PartOf(x, 0, w, h, lens, lens * h / w, lens);
    CHECK((part == ue3glass::Square{eye.width * 2, (eye.height - glass) / 2, glass}));
    // One that came out wider has less of it in the glass, and one that came out narrower is not shown.
    const auto wide = ue3glass::PartOf(x, 0, w, h, lens * 2, lens * 2 * h / w, lens);
    CHECK(wide && wide->side == glass / 2 && wide->x == eye.width * 2 + glass / 4);
    CHECK(!ue3glass::PartOf(x, 0, w, h, lens * 0.9, lens * 0.9 * h / w, lens) && !ue3glass::PartOf(x, 0, w, w / 2, lens, lens / 2, lens));
}

// The frame's own call to its renderer, with both eyes' views in its list.
void TestDrawInTurns() {
    std::printf("-- one eye after the other\n");
    std::vector<std::uintptr_t> list{0x100, 0x200, 0x300, 0x400};
    ue3::Views views{list.data(), 4, 4};
    std::array<float, 4> left{0, 0, 90, 80}, right{0, 0, 90, 80}, hud{5, 6, 70, 60};
    std::vector<std::vector<std::uintptr_t>> drawn;
    const auto draw = [&] { drawn.emplace_back(views.of, views.of + views.count); };
    const auto given = [&](const ue3::Turns& t) {
        drawn.clear();
        const bool did = ue3::DrawInTurns(t, views, draw);
        CHECK((list == std::vector<std::uintptr_t>{0x100, 0x200, 0x300, 0x400}));
        return did;
    };
    using Drawn = std::vector<std::vector<std::uintptr_t>>;
    CHECK(given({0, 1, {0x200, 0x300}, true, hud.data(), {left.data(), right.data()}}) && views.count == 4);
    CHECK((drawn == Drawn{{0x200}, {0x300}}));
    CHECK((left == std::array<float, 4>{5, 6, 0, 0}) && left == right && (hud == std::array<float, 4>{5, 6, 70, 60}));
    CHECK(given({0, 0, {0x100, 0x200}, true}) && (drawn == Drawn{{0x100}, {0x200}}));
    // As they are, and only counted otherwise.
    left = {0, 0, 90, 80};
    CHECK(given({0, 1, {0x200, 0x300}, false, hud.data(), {left.data()}}) && (drawn == Drawn{{0x100, 0x200, 0x300, 0x400}}) && left[2] == 0);
    // A list that is another frame's, or none.
    CHECK(!given({0, 1, {0x300, 0x200}, true}) && drawn.empty());
    CHECK(!given({0, 3, {0x400, 0x500}, true}) && drawn.empty());
    views.room = 3;
    CHECK(!given({0, 1, {0x200, 0x300}, true}) && drawn.empty());
    views = {list.data(), 0, 4};
    CHECK(!given({0, 0, {0x100, 0x200}, true}) && drawn.empty() && views.count == 0);
    views = {nullptr, 0, 0};
    CHECK(!ue3::DrawInTurns({0, 0, {0x100, 0x200}, true}, views, draw) && drawn.empty());
}

void TestSurfacePlaces() {
    std::printf("-- where an Unreal 3 picture's surface is\n");
    constexpr std::size_t kSpan = 0x200;
    constexpr std::ptrdiff_t kBefore = -static_cast<std::ptrdiff_t>(kPtr);
    using Place = ue3::SurfacePlaces::Place;
    Arena a;
    const std::uintptr_t first = a.Heap(0x40), second = a.Heap(0x40), other = a.Heap(0x40);
    std::vector<std::uintptr_t> surfaces{first, second};
    const auto is = [&](std::uintptr_t object) { return std::ranges::find(surfaces, object) != surfaces.end(); };
    // A resource whose own object has `surface` right before what is pointed to, and which points to `beside` too.
    const auto resource = [&](std::uintptr_t surface, std::uintptr_t beside) {
        const std::uintptr_t r = a.Heap(kSpan), object = a.Heap(0x100);
        a.Put(object + 0x40 + kBefore, surface);
        a.Put(r + 0x4C, object + 0x40);
        a.Put(r + 0x14, beside);
        return r;
    };
    const std::uintptr_t stranger = a.Heap(0x100), nobody = a.Heap(0x100);
    a.Put(stranger + 0x2C, first);

    // As in Aliens: Colonial Marines: a stranger's object leads to the first picture, and not to the next one.
    ue3::SurfacePlaces places;
    const std::uintptr_t one = resource(first, stranger), two = resource(second, stranger);
    CHECK(!places.Used() && places.Held(a, one) == 0);
    CHECK(places.Find(a, one, kSpan, is) == first && (places.Used() == Place{0x4C, kBefore}) && places.Held(a, one) == first);
    a.Put(stranger + 0x2C, other);
    CHECK(places.Find(a, two, kSpan, is) == second && places.Held(a, two) == second);

    // An object that has it somewhere else: each place it was seen at is gone on with.
    ue3::SurfacePlaces elsewhere;
    const std::uintptr_t three = a.Heap(kSpan), four = a.Heap(kSpan), object = a.Heap(0x100), next = a.Heap(0x100);
    a.Put(stranger + 0x2C, first);
    a.Put(three + 0x14, stranger);
    a.Put(three + 0x64, object);
    a.Put(object + 0x18, first);
    a.Put(four + 0x14, nobody);
    a.Put(four + 0x64, next);
    a.Put(next + 0x18, second);
    CHECK(elsewhere.Find(a, three, kSpan, is) == first && (elsewhere.Used() == Place{0x14, 0x2C}));
    CHECK(elsewhere.Find(a, four, kSpan, is) == second && (elsewhere.Used() == Place{0x64, 0x18}));

    // The resource itself has it. One the renderer has not made yet is looked for again, where the last one was.
    ue3::SurfacePlaces direct;
    const std::uintptr_t five = a.Heap(kSpan), six = a.Heap(kSpan);
    CHECK(direct.Find(a, five, kSpan, is) == 0 && !direct.Used());
    a.Put(five + 0x30, first);
    CHECK(direct.Find(a, five, kSpan, is) == first && (direct.Used() == Place{0x30, std::nullopt}));
    a.Put(six + 0x38, second);
    CHECK(direct.Find(a, six, kSpan, is) == 0);
    a.Put(six + 0x30, second);
    CHECK(direct.Find(a, six, kSpan, is) == second);
}

// The call that hands a frame to the renderer, told by what the views were worked out for.
void TestFindFrameDraw() {
    std::printf("-- the call that draws an Unreal 3 frame\n");
    Arena a;
    const std::uintptr_t draw = a.Function({0xC3}), another = a.Function({0xC3}), one = a.Function({0xC3});
    struct Piece {
        std::uint8_t how;  // lea r, [ebp + offset], and with 8 added [esp + offset]
        std::int32_t offset;
        std::vector<std::uint8_t> then;
        std::uintptr_t to = 0;
        std::vector<std::uint8_t> after;
    };
    std::string why;
    const auto of = [&](const std::vector<Piece>& pieces, int further = 4) {
        std::vector<std::uint8_t> code(40, 0x90);
        std::vector<std::pair<std::size_t, std::uintptr_t>> calls;
        std::size_t back = 0;
        for (const Piece& p : pieces) {
            const std::uint8_t r = p.how & 7;
            if (p.how & 8) code.insert(code.end(), {0x8D, static_cast<std::uint8_t>(0x84 | r << 3), 0x24});
            else code.insert(code.end(), {0x8D, static_cast<std::uint8_t>(0x85 | r << 3)});
            for (int i = 0; i < 4; ++i) code.push_back(static_cast<std::uint8_t>(static_cast<std::uint32_t>(p.offset) >> (8 * i)));
            code.push_back(static_cast<std::uint8_t>(0x50 | r));
            code.insert(code.end(), p.then.begin(), p.then.end());
            if (p.to) {
                code.insert(code.end(), {0xE8, 0, 0, 0, 0});
                calls.emplace_back(code.size(), p.to);
                if (!back) back = code.size();
            }
            code.insert(code.end(), p.after.begin(), p.after.end());
        }
        code.resize(code.size() + 0x1000, 0x90);
        const std::uintptr_t f = a.Function(code);
        for (const auto& [end, to] : calls) a.Put(f + end - 4, static_cast<std::int32_t>(static_cast<std::intptr_t>(to) - static_cast<std::intptr_t>(f + end)));
        why.clear();
        return ue3::FindFrameDraw(a, a.module, f + back, further, why);
    };
    // As in Dishonored: the views' place and the frame are pushed, and the frame goes to something else before it is drawn.
    const std::vector<std::uint8_t> canvas{0x51}, two{0x83, 0xC4, 0x08}, one4{0x83, 0xC4, 0x04};
    const Piece place{0, -0xDC, {}}, views{1, -0x230, {0x8B, 0x4D, 0xE0}, one}, other{0, -0x230, {}, another}, drawn{0, -0x230, canvas, draw, two};
#if defined(_WIN64)
    CHECK(of({place, views, other, drawn}) == 0 && !why.empty());
#else
    CHECK(of({place, views, other, drawn}) == draw && why.empty());
    CHECK(of({place, views, other, drawn, drawn}) == draw);
    CHECK(of({place, views, other}) == 0 && why == "0 functions are handed the frame after its views are worked out");
    CHECK(of({place, views, {0, -0xDC, canvas, draw, two}}) == 0);
    CHECK(of({place, views, {0, -0x230, canvas, draw, one4}}) == 0);
    CHECK(of({place, views, drawn, {2, -0x230, canvas, another, two}}) == 0 && why == "2 functions are handed the frame after its views are worked out");
    // As in Spec Ops: The Line, told by the stack pointer, with four parameters pushed before the frame.
    const Piece nearby{8 | 2, 0x60, {}}, seen{8, 0x24C, {0x8B, 0xCF}, one}, spec{8, 0x23C, canvas, draw, two};
    CHECK(of({nearby, seen, {8, 0x23C, {}, another}, spec}) == draw && why.empty());
    CHECK(of({nearby, seen, {8, 0x1DC, canvas, draw, two}}) == 0);
    CHECK(of({nearby, seen, {8, 0x250, canvas, draw, two}}) == 0);
    CHECK(of({nearby, seen, {8, 0x23E, canvas, draw, two}}) == 0);
    // Another local close by, and a view worked out with another number of parameters.
    CHECK(of({nearby, seen, {8, 0x240, canvas, draw, two}}) == 0 && of({nearby, seen, {8, 0x238, canvas, draw, two}}) == 0);
    CHECK(of({nearby, seen, spec}, 3) == 0 && of({nearby, seen, {8, 0x240, canvas, draw, two}}, 3) == draw && of({nearby, seen, {8, 0x238, canvas, draw, two}}, 5) == draw);
    CHECK(of({nearby, seen, {0, 0x24C, canvas, draw, two}}) == 0);
#endif
    CHECK(ue3::FindFrameDraw(a, a.module, 0, 4, why) == 0);
}

// One part that is not found stops no head tracking.
void TestWithoutLineCheck() {
    std::printf("-- an UE3 game whose line check is not found\n");
    const auto lost = [](const std::string& text) { return ue3::WithoutLineCheck(profile::Parse("schema = 1\n" + text, "test"), "no trace"); };
    const std::string drawn = "[reticle]\ndraw = \"controller.myHUD.PostRender()\"\npositions = [\"controller.myHUD.CenterX\"]\nscreen = [1280, 720]\n";
    const std::string off = "[collision]\nenabled = false\n";
    ue3::Untraced u = lost(drawn);
    CHECK(u.collision.ends_with("no trace") && u.crosshair.ends_with("no trace"));
    u = lost(drawn + off);
    CHECK(u.collision.empty() && !u.crosshair.empty());
    u = lost("");
    CHECK(!u.collision.empty() && u.crosshair.empty());
    // A widget has only its distance from the line check, and a canvas's tile has nothing from it.
    for (const char* own : {"[reticle]\nwidget = \"XClikHUDCrosshair\"\n", "[reticle]\nwidget = \"PecanHUDReticleManager\"\nscript = true\n",
                            "[reticle]\ncanvas = true\ndrawn_in = \"A.DrawHUD\"\npoint = \"P\"\n"}) {
        u = lost(own);
        CHECK(!u.collision.empty() && u.crosshair.empty());
    }
}

void TestProfileChecks() {
    std::printf("-- UE3 profile checks\n");
    const std::string gate = "[[gate]]\nkind = \"while_true\"\npath = ";
    CHECK(!Refused(gate + "\"world_info.bIsMenuLevel\"", false));
    CHECK(!Refused(gate + "\"game_mode.Foo.Bar\"\nunless = [\"controller.Pawn\"]", false));
    CHECK(Refused(gate + "\"world.Foo\"", true));
    CHECK(Refused(gate + "\"view_target.Foo\"", true));
    CHECK(Refused(gate + "\"game_instance.Foo\"", true));
    CHECK(Refused(gate + "\"<Menu>\"", true));
    CHECK(Refused(gate + "\"pawn.[*Camera*].Mode\"", true));
    CHECK(Refused(gate + "\"pawn.Foo\"\nunless_any = [\"world.Bar\"]", true));
    CHECK(Refused(gate + "\"pawn.IsInPain()\"", false));
    CHECK(!Refused(gate + "\"pawn.IsInPain()\"", true));
    CHECK(Refused("[[gate]]\nkind = \"view_near\"\npath = \"pawn.Mesh\"", true));
    // A Scaleform crosshair moved by its own script, on either build, needs ProcessEvent.
    const std::string script = "[reticle]\nwidget = \"PecanHUDReticleManager\"\nscript = true\n";
    CHECK(!Refused(script, true));
    CHECK(Refused(script, false));
    CHECK(Refused(script + "within = \"HUD\"", true));
    CHECK(Refused(script + "name = \"Reticle\"", true));
    CHECK(Refused("[reticle]\nname = \"R\"\nscript = true\n", true));
    CHECK(Refused("[reticle]\nwidget = \"W\"\nscript = 1\n", true));
    {
        const profile::Profile p = profile::Parse("schema = 1\n" + script, "script");
        CHECK(p.reticle && p.reticle->script &&
              p.reticle->widgets == std::vector<std::string>{"PecanHUDReticleManager"});
        const profile::Profile plain = profile::Parse("schema = 1\n[reticle]\nwidget = \"W\"\n", "plain");
        CHECK(plain.reticle && !plain.reticle->script);
    }
    // A script crosshair's markers are read from its movie player (Mass Effect 3).
    {
        const std::string fields = "marker_fields = [\"m_sSFPath\", \"m_vHUDLocation\", \"m_pTarget\"]\n";
        const std::string withMarkers =
            script + "with = [\"TargetHitIndicator\"]\nmarkers = \"player.m_aReticles\"\n" + fields;
        CHECK(!Refused(withMarkers, true));
        const profile::Profile p = profile::Parse("schema = 1\n" + withMarkers, "script markers");
        CHECK(p.reticle && p.reticle->markers && p.reticle->markers->root == "player" &&
              p.reticle->with == std::vector<std::string>{"TargetHitIndicator"});
        CHECK(Refused(script + "markers = \"controller.H.m_aReticles\"\n" + fields, true));
        CHECK(Refused(script + "markers = \"player\"\n" + fields, true));
        CHECK(Refused(script + "markers = \"player.H.Reticles()\"\n" + fields, true));
        CHECK(Refused(script + "markers = \"player.Foo().m_aReticles\"\n" + fields, true));
        CHECK(Refused(withMarkers + "lens = [[1, 0, 0], [1, 0, 0]]\n", true));
        CHECK(Refused(withMarkers + "fitted = true\n", true));
    }
    // Or the one GFxObject that is the crosshair, by its path (Thief).
    const std::string object = "[reticle]\nobject = \"game_mode.Ui.mThiefUIComponents[2].mCrosshairMC\"\n";
    CHECK(!Refused(object + "script = true\n", true));
    CHECK(Refused(object + "script = true\n", false));
    CHECK(Refused(object, true));
    CHECK(Refused(object + "script = true\nwidget = \"W\"\n", true));
    CHECK(Refused(object + "script = true\nname = \"N\"\n", true));
    CHECK(Refused(object + "script = true\nwithin = \"HUD\"\n", true));
    CHECK(Refused("[reticle]\nobject = \"<Hud>.mCrosshairMC\"\nscript = true\n", true));
    CHECK(Refused("[reticle]\nobject = \"world.Hud.mCrosshairMC\"\nscript = true\n", true));
    CHECK(Refused("[reticle]\nobject = \"controller.Hud.GetCrosshair()\"\nscript = true\n", true));
    {
        const profile::Profile p = profile::Parse("schema = 1\n" + object + "script = true\n", "object");
        CHECK(p.reticle && p.reticle->script && p.reticle->widgets.empty() && p.reticle->object &&
              p.reticle->object->text == "game_mode.Ui.mThiefUIComponents[2].mCrosshairMC");
    }
#if defined(_WIN64)
    CHECK(Refused("[reticle]\nwidget = \"Crosshair_C\"", true));
#else
    // A Scaleform crosshair is moved without ProcessEvent.
    CHECK(!Refused("[reticle]\nwidget = \"XClikHUDCrosshair\"", false));
    CHECK(!Refused("[reticle]\nwidget = \"XClikHUDCrosshair\"", true));
    CHECK(Refused("[reticle]\nname = \"Crosshair\"", true));
    CHECK(Refused("[reticle]\nholder = \"HUD\"\nproperty = \"Crosshair\"", true));
    CHECK(Refused("[reticle]\nwidget = \"XClikHUDCrosshair\"\nwithin = \"HUD\"", true));
    CHECK(Refused("[reticle]\nwidget = \"XClikHUDCrosshair\"\nproperty = \"Crosshair\"", true));
    // A crosshair placed by an ActionScript call: its movie's Invoke is found
    // from GFxMoviePlayer's natives, with no ProcessEvent (Arkham City).
    const std::string invoke = "[reticle]\ninvoke = \"TargetCursor.Show\"\ninvoke_xy = [4, 5]\n";
    CHECK(!Refused(invoke, true));
    CHECK(!Refused(invoke, false));
    CHECK(!Refused(invoke + "trace_flags = 0x20BF", true));
    CHECK(Refused(invoke + "widget = \"XClikHUDCrosshair\"", true));
    CHECK(Refused(invoke + "screen = [1280, 720]", true));
    CHECK(Refused(invoke + "draw = \"controller.myHUD.PostRender()\"", true));
    CHECK(Refused("[reticle]\ninvoke = \"TargetCursor.Show\"", true));
    CHECK(Refused("[reticle]\ninvoke_xy = [4, 5]", true));
    CHECK(Refused("[reticle]\ninvoke = \"Show\"\ninvoke_xy = [4, 4]", true));
    CHECK(Refused("[reticle]\ninvoke = \"Show\"\ninvoke_xy = [4, 16]", true));
    CHECK(Refused("[reticle]\ninvoke = \"Show\"\ninvoke_xy = [4]", true));
    {
        const profile::Profile p = profile::Parse("schema = 1\n" + invoke, "test");
        CHECK(p.reticle && p.reticle->invoke == "TargetCursor.Show" && p.reticle->invokeXy[0] == 4 &&
              p.reticle->invokeXy[1] == 5 && !p.reticle->draw);
    }
#endif
#if defined(_WIN64)
    CHECK(Refused("[reticle]\ninvoke = \"TargetCursor.Show\"\ninvoke_xy = [4, 5]\n", true));
#endif
    // A crosshair whose place a native hands on, the native found by a string
    // it names (Mass Effect 1): no ProcessEvent needed.
    const std::string native = "[reticle]\nnative = \"reticuleManager.updateCombatReticule\"\n"
                               "native_position = \"m_Reticule.m_vPosition\"\nscreen = [1280, 720]\n";
#if defined(_WIN64)
    CHECK(!Refused(native, true));
    CHECK(!Refused(native, false));
    CHECK(!Refused(native + "trace_flags = 0x20BF", true));
    {
        const profile::Profile p = profile::Parse("schema = 1\n" + native, "test");
        CHECK(p.reticle && p.reticle->native == "reticuleManager.updateCombatReticule" &&
              p.reticle->nativePosition == std::vector<std::string>({"m_Reticule", "m_vPosition"}) &&
              p.reticle->screen[0] == 1280 && p.reticle->screen[1] == 720 && !p.reticle->draw);
    }
#else
    CHECK(Refused(native, true));
#endif
    // The markers it hands on with it (Mass Effect 1's selection and line of
    // sight markers): a struct chain, or one through an array of structs.
    const std::string handedOn =
        native + "native_markers = [\"m_SelectionIndicator.m_vPosition\", \"m_aLOSIndicators.m_vPosition\"]\n";
#if defined(_WIN64)
    CHECK(!Refused(handedOn, true));
    {
        const profile::Profile p = profile::Parse("schema = 1\n" + handedOn, "test");
        CHECK(p.reticle && p.reticle->nativeMarkers.size() == 2 &&
              p.reticle->nativeMarkers[0] == std::vector<std::string>({"m_SelectionIndicator", "m_vPosition"}) &&
              p.reticle->nativeMarkers[1] == std::vector<std::string>({"m_aLOSIndicators", "m_vPosition"}));
    }
#endif
    CHECK(Refused(native + "native_markers = [\"A..B\"]\n", true));
    CHECK(Refused(native + "native_markers = \"A.B\"\n", true));
    CHECK(Refused("[reticle]\nwidget = \"W\"\nnative_markers = [\"A.B\"]\n", true));
    CHECK(Refused(native + "draw = \"controller.myHUD.PostRender()\"", true));
    CHECK(Refused(native + "widget = \"W\"", true));
    CHECK(Refused("[reticle]\nnative = \"M\"\nscreen = [1280, 720]\n", true));
    CHECK(Refused("[reticle]\nnative_position = \"P\"\nscreen = [1280, 720]\n", true));
    CHECK(Refused("[reticle]\nnative = \"M\"\nnative_position = \"P\"\n", true));
    CHECK(Refused("[reticle]\nnative = \"M\"\nnative_position = \"P\"\nscreen = [\"a.X\", \"a.Y\"]\n", true));
    CHECK(Refused("[reticle]\nnative = \"\"\nnative_position = \"P\"\nscreen = [1280, 720]\n", true));
    CHECK(Refused("[reticle]\nnative = \"M\"\nnative_position = \"A..B\"\nscreen = [1280, 720]\n", true));
    CHECK(Refused("[reticle]\nnative = \"M\"\nnative_position = \"A.B()\"\nscreen = [1280, 720]\n", true));
    // A crosshair tile the script draws in one of its functions, moved onto a
    // point on Canvas.DeProject's ray (Dungeon Defenders): nothing to call,
    // nothing to trace.
    const std::string tile =
        "[reticle]\ncanvas = true\ndrawn_in = \"DunDefPlayerController.DrawHUD\"\npoint = \"TargetingCursorPosition\"\n";
    CHECK(!Refused(tile, true));
    CHECK(!Refused(tile, false));
    CHECK(Refused("[reticle]\ncanvas = true", true));
    CHECK(Refused("[reticle]\ncanvas = true\ndrawn_in = \"A.B\"", true));
    CHECK(Refused("[reticle]\ncanvas = true\npoint = \"P\"", true));
    CHECK(Refused("[reticle]\ncanvas = false\ndrawn_in = \"A.B\"\npoint = \"P\"", true));
    CHECK(Refused("[reticle]\ndrawn_in = \"A.B\"", true));
    CHECK(Refused("[reticle]\ncanvas = true\ndrawn_in = \"DrawHUD\"\npoint = \"P\"", true));
    CHECK(Refused("[reticle]\ncanvas = true\ndrawn_in = \"A.B.C\"\npoint = \"P\"", true));
    CHECK(Refused("[reticle]\ncanvas = true\ndrawn_in = \"A.B\"\npoint = \"controller.P\"", true));
    CHECK(Refused("[reticle]\ncanvas = \"yes\"", true));
    CHECK(Refused(tile + "trace_flags = 0x20BF", true));
    CHECK(Refused(tile + "widget = \"XClikHUDCrosshair\"", true));
    CHECK(Refused(tile + "invoke = \"Show\"\ninvoke_xy = [4, 5]", true));
    CHECK(Refused(tile + "draw = \"controller.myHUD.PostRender()\"\npositions = [\"controller.Pos\"]\nscreen = [1280, 720]",
                  true));
    {
        const profile::Profile p = profile::Parse("schema = 1\n" + tile, "test");
        CHECK(p.reticle && p.reticle->canvas && !p.reticle->draw && p.reticle->invoke.empty() &&
              p.reticle->drawnInClass == "DunDefPlayerController" && p.reticle->drawnInFunction == "DrawHUD" &&
              p.reticle->point == "TargetingCursorPosition");
    }
    const std::string screen =
        "[reticle]\ndraw = \"controller.myHUD.PostRender()\"\npositions = [\"controller.m_pGUICrossHair.m_vPos\"]\n"
        "screen = [1280, 720]\n";
    CHECK(!Refused(screen, true));
    CHECK(Refused(screen, false));
    CHECK(!Refused(screen + "trace_flags = 0x20BF", true));
    CHECK(Refused(screen + "trace_flags = 0", true));
    CHECK(Refused(screen + "widget = \"Crosshair_C\"", true));
    CHECK(Refused(screen + "within = \"HUD\"", true));
    CHECK(Refused("[reticle]\ndraw = \"controller.myHUD.PostRender()\"\nscreen = [1280, 720]", true));
    CHECK(Refused("[reticle]\ndraw = \"controller.myHUD.PostRender()\"\npositions = [\"controller.Pos\"]", true));
    CHECK(Refused("[reticle]\ndraw = \"controller.myHUD\"\npositions = [\"controller.Pos\"]\nscreen = [1280, 720]", true));
    CHECK(Refused("[reticle]\ndraw = \"controller.myHUD.PostRender()\"\npositions = [\"controller.Pos()\"]\n"
                  "screen = [1280, 720]", true));
    CHECK(Refused("[reticle]\ndraw = \"controller.myHUD.PostRender()\"\npositions = [\"controller.Pos\"]\n"
                  "screen = [1280, 0]", true));
    CHECK(Refused("[reticle]\ndraw = \"world.HUD.PostRender()\"\npositions = [\"controller.Pos\"]\n"
                  "screen = [1280, 720]", true));
    {
        const profile::Profile p = profile::Parse("schema = 1\n" + screen + "distance_m = 1000", "test");
        CHECK(p.reticle && p.reticle->draw && p.reticle->positions.size() == 1 && p.reticle->screen[1] == 720 &&
              p.reticle->distanceCm == 100000);
    }
    // The canvas read at each draw: the HUD's own size, with its CenterX for
    // a crosshair kept as a float pair (Spec Ops: The Line).
    const std::string canvas =
        "[reticle]\ndraw = \"controller.myHUD.PostRender()\"\npositions = [\"controller.myHUD.CenterX\"]\n"
        "screen = [\"controller.myHUD.SizeX\", \"controller.myHUD.SizeY\"]\n";
    CHECK(!Refused(canvas, true));
    {
        const profile::Profile p = profile::Parse("schema = 1\n" + canvas, "test");
        CHECK(p.reticle && p.reticle->screenPaths.size() == 2 && p.reticle->screenPaths[1].text == "controller.myHUD.SizeY");
    }
    // A crosshair native code centres on the canvas: the canvas's clip size,
    // its own screen, so no screen is given.
    const std::string halves =
        "[reticle]\ndraw = \"controller.myHUD.PostRender()\"\nhalves = [\"controller.myHUD.Canvas.ClipX\"]\n";
    CHECK(!Refused(halves, true));
    CHECK(Refused(halves, false));
    CHECK(!Refused(halves + "positions = [\"controller.myHUD.CenterX\"]\nscreen = [1280, 720]", true));
    CHECK(Refused(halves + "screen = [1280, 720]", true));
    CHECK(Refused(halves + "positions = [\"controller.myHUD.CenterX\"]", true));
    CHECK(Refused("[reticle]\nhalves = [\"controller.myHUD.Canvas.ClipX\"]", true));
    CHECK(Refused("[reticle]\ndraw = \"controller.myHUD.PostRender()\"\nhalves = [\"controller.myHUD.Canvas.Clip()\"]", true));
    CHECK(Refused("[reticle]\ndraw = \"controller.myHUD.PostRender()\"\nhalves = [\"world.HUD.Canvas.ClipX\"]", true));
    CHECK(Refused(halves + "widget = \"Crosshair_C\"", true));
    {
        const profile::Profile p = profile::Parse("schema = 1\n" + halves, "test");
        CHECK(p.reticle && p.reticle->draw && p.reticle->positions.empty() && p.reticle->halves.size() == 1 &&
              p.reticle->halves[0].text == "controller.myHUD.Canvas.ClipX" && p.reticle->screen[0] == 0);
    }
    // A crosshair native code draws where it eases it, once the view is drawn
    // (Dishonored): the position, its target and the screen, in the HUD
    // movie's units with the screen's edges before their 0.
    const std::string eased =
        "[reticle]\neased = \"game_mode.UI.HUD.CurPos\"\neased_toward = \"game_mode.UI.HUD.TargetPos\"\n"
        "screen = [\"game_mode.UI.HUD.Space.Size.X\", \"game_mode.UI.HUD.Space.Size.Y\"]\n";
    const std::string inset = "screen_inset = [\"game_mode.UI.HUD.Space.Empty.X\", \"game_mode.UI.HUD.Space.Empty.Y\"]\n";
    CHECK(!Refused(eased, true));
    CHECK(!Refused(eased, false));
    CHECK(!Refused(eased + inset, true));
    CHECK(!Refused(eased + "trace_flags = 0x2086\n", true));
    CHECK(!Refused("[reticle]\neased = \"game_mode.UI.HUD.CurPos\"\neased_toward = \"game_mode.UI.HUD.TargetPos\"\n"
                   "screen = [1280, 720]\n",
                   true));
    CHECK(Refused("[reticle]\neased = \"game_mode.UI.HUD.CurPos\"\neased_toward = \"game_mode.UI.HUD.TargetPos\"\n", true));
    CHECK(Refused("[reticle]\neased = \"game_mode.UI.HUD.CurPos\"\nscreen = [1280, 720]\n", true));
    CHECK(Refused("[reticle]\neased_toward = \"game_mode.UI.HUD.TargetPos\"\nscreen = [1280, 720]\n", true));
    CHECK(Refused("[reticle]\nscreen = [1280, 720]\n" + inset, true));
    CHECK(Refused(eased + "draw = \"controller.myHUD.PostRender()\"\n", true));
    CHECK(Refused(eased + "positions = [\"controller.Pos\"]\n", true));
    CHECK(Refused(eased + "widget = \"Crosshair_C\"\n", true));
    CHECK(Refused(eased + "screen_inset = [\"game_mode.UI.HUD.Space.Empty.X\"]\n", true));
    CHECK(Refused(eased + "screen_inset = [0, 0]\n", true));
    CHECK(Refused("[reticle]\neased = \"game_mode.UI.HUD.CurPos()\"\neased_toward = \"game_mode.UI.HUD.TargetPos\"\n"
                  "screen = [1280, 720]\n",
                  true));
    CHECK(Refused("[reticle]\neased = \"world.HUD.CurPos\"\neased_toward = \"game_mode.UI.HUD.TargetPos\"\n"
                  "screen = [1280, 720]\n",
                  true));
    CHECK(Refused("[reticle]\neased = \"game_mode.UI.HUD.CurPos\"\neased_toward = \"game_mode.UI.HUD.TargetPos\"\n"
                  "screen = [\"game_mode.UI.HUD.Size()\", \"game_mode.UI.HUD.SizeY\"]\n",
                  false));
    {
        const profile::Profile p = profile::Parse("schema = 1\n" + eased + inset, "test");
        CHECK(p.reticle && p.reticle->eased && p.reticle->eased->text == "game_mode.UI.HUD.CurPos" &&
              p.reticle->easedToward && p.reticle->easedToward->text == "game_mode.UI.HUD.TargetPos" &&
              p.reticle->screenPaths.size() == 2 && p.reticle->screenInset.size() == 2 &&
              p.reticle->screenInset[1].text == "game_mode.UI.HUD.Space.Empty.Y" && !p.reticle->draw);
    }
    CHECK(Refused("[reticle]\ndraw = \"controller.myHUD.PostRender()\"\npositions = [\"controller.Pos\"]\n"
                  "screen = [\"controller.myHUD.SizeX\", 720]", true));
    CHECK(Refused("[reticle]\ndraw = \"controller.myHUD.PostRender()\"\npositions = [\"controller.Pos\"]\n"
                  "screen = [\"controller.myHUD.SizeX\", \"world.HUD.SizeY\"]", true));
    // A Scaleform clip moved by its path through the movie's script (Mass
    // Effect 2): the movie, the string holding the clip's path and which of
    // them is live, and the stage's units per window pixel.
    const std::string gfx =
        "[reticle]\ngfx_movie = \"controller.Manager.Handler.oPanel.MovieRef\"\n"
        "gfx_clip = \"controller.Manager.Handler.m_aCrosshairPaths\"\n"
        "gfx_clip_index = \"controller.Manager.Handler.m_eCurrentCrosshair\"\n"
        "gfx_scale = [\"controller.Manager.Handler.m_fScrn2SF_XScale\", \"controller.Manager.Handler.m_fScrn2SF_YScale\"]\n";
    const std::string gfxScale = "gfx_scale = [\"controller.H.SX\", \"controller.H.SY\"]\n";
    CHECK(!Refused(gfx, true));
    CHECK(!Refused(gfx + "trace_flags = 0x2086\n", true));
    CHECK(Refused(gfx, false));
    CHECK(!Refused("[reticle]\ngfx_movie = \"controller.H.MovieRef\"\ngfx_clip = \"controller.H.Path\"\n" + gfxScale, true));
    CHECK(Refused("[reticle]\ngfx_clip = \"controller.H.Path\"\n" + gfxScale, true));
    CHECK(Refused("[reticle]\ngfx_movie = \"controller.H.MovieRef\"\n" + gfxScale, true));
    CHECK(Refused("[reticle]\ngfx_movie = \"controller.H.MovieRef\"\ngfx_clip = \"controller.H.Path\"\n", true));
    CHECK(Refused("[reticle]\ngfx_clip_index = \"controller.H.Which\"\n", true));
    CHECK(Refused(gfx + "screen = [1280, 720]\n", true));
    CHECK(Refused(gfx + "draw = \"controller.myHUD.PostRender()\"\n", true));
    CHECK(Refused(gfx + "eased = \"game_mode.UI.HUD.CurPos\"\neased_toward = \"game_mode.UI.HUD.TargetPos\"\n", true));
    CHECK(Refused(gfx + "widget = \"Crosshair_C\"\n", true));
    CHECK(Refused("[reticle]\ngfx_movie = \"controller.H.MovieRef()\"\ngfx_clip = \"controller.H.Path\"\n" + gfxScale, true));
    CHECK(Refused("[reticle]\ngfx_movie = \"world.H.MovieRef\"\ngfx_clip = \"controller.H.Path\"\n" + gfxScale, true));
    CHECK(Refused("[reticle]\ngfx_movie = \"controller.H.MovieRef\"\ngfx_clip = \"controller.H.Path\"\n"
                  "gfx_scale = [\"controller.H.SX\"]\n",
                  true));
    CHECK(Refused("[reticle]\ngfx_movie = \"controller.H.MovieRef\"\ngfx_clip = \"controller.H.Path\"\n"
                  "gfx_scale = [0.5, 0.5]\n",
                  true));
    CHECK(Refused("[reticle]\ngfx_movie = \"controller.H.MovieRef\"\ngfx_clip = \"controller.H.Path\"\n"
                  "gfx_scale = [\"controller.H.SX\", \"controller.H.SY\", \"controller.H.SZ\"]\n",
                  true));
    CHECK(Refused("[reticle]\ngfx_movie = \"controller.H.MovieRef\"\ngfx_clip = \"controller.H.Path()\"\n" + gfxScale, true));
    CHECK(Refused(gfx + "gfx_clip_index = \"controller.H.Which()\"\n", true));
    {
        // Mass Effect 2's stage at 1280x720: 0.75 stage units a pixel both ways
        // (the mod's 1280x960 stage shown at 16:9), the crosshair resting at
        // 640/480. A point 100 pixels right of and 40 above the middle is 75
        // units right and 30 up, y down on the stage as on the screen.
        const double base[2] = {640, 480}, scale[2] = {0.75, 0.75};
        double at[2];
        ue3reticle::StageOf(base, 740, 320, 1280, 720, scale, at);
        CHECK(at[0] == 715 && at[1] == 450);
        ue3reticle::StageOf(base, 640, 360, 1280, 720, scale, at);
        CHECK(at[0] == 640 && at[1] == 480);
    }
    {
        const profile::Profile p = profile::Parse("schema = 1\n" + gfx, "test");
        CHECK(p.reticle && p.reticle->gfxMovie && p.reticle->gfxMovie->text == "controller.Manager.Handler.oPanel.MovieRef" &&
              p.reticle->gfxClip && p.reticle->gfxClipIndex && p.reticle->gfxScale.size() == 2 &&
              p.reticle->gfxScale[1].text == "controller.Manager.Handler.m_fScrn2SF_YScale" && !p.reticle->draw &&
              !p.reticle->eased && p.reticle->with.empty() && !p.reticle->markers);
    }
    // Clips moved with the crosshair, and markers the game projected onto the
    // clean view, carried onto the drawn one.
    {
        const std::string with = "with = [\"hitMarker\", \"headMarker\"]\n";
        const std::string markers = "markers = \"controller.Manager.Handler.m_aReticles\"\n"
                                    "marker_fields = [\"m_sSFPath\", \"m_vHUDLocation\", \"m_pTarget\"]\n";
        CHECK(!Refused(gfx + with, true));
        CHECK(!Refused(gfx + markers, true));
        CHECK(!Refused(gfx + with + markers, true));
        const profile::Profile p = profile::Parse("schema = 1\n" + gfx + with + markers, "test");
        CHECK(p.reticle && (p.reticle->with == std::vector<std::string>{"hitMarker", "headMarker"}) &&
              p.reticle->markers && p.reticle->markers->text == "controller.Manager.Handler.m_aReticles" &&
              p.reticle->markerFields[0] == "m_sSFPath" && p.reticle->markerFields[1] == "m_vHUDLocation" &&
              p.reticle->markerFields[2] == "m_pTarget");
        // Only root clips: the offset is in the root's units.
        CHECK(Refused(gfx + "with = [\"holder.headMarker\"]\n", true));
        CHECK(Refused(gfx + "with = [\".hitMarker\"]\n", true));
        CHECK(Refused(gfx + "with = [\"hitMarker.\"]\n", true));
        CHECK(Refused(gfx + "with = [\"_root.hit Marker\"]\n", true));
        CHECK(Refused(gfx + "with = [\"\"]\n", true));
        CHECK(Refused(gfx + "with = \"hitMarker\"\n", true));
        CHECK(Refused(gfx + "markers = \"controller.Manager.Handler.m_aReticles\"\n", true));
        CHECK(Refused(gfx + "marker_fields = [\"A\", \"B\", \"C\"]\n", true));
        CHECK(Refused(gfx + "markers = \"controller.H.m_aReticles\"\nmarker_fields = [\"A\", \"B\"]\n", true));
        CHECK(Refused(gfx + "markers = \"controller.H.m_aReticles\"\nmarker_fields = [\"A\", \"B.C\", \"D\"]\n", true));
        CHECK(Refused(gfx + "markers = \"controller.H.m_aReticles[0]\"\nmarker_fields = [\"A\", \"B\", \"C\"]\n", true));
        CHECK(Refused(gfx + "markers = \"controller.H.Reticles()\"\nmarker_fields = [\"A\", \"B\", \"C\"]\n", true));
        CHECK(Refused(gfx + "markers = \"world.H.m_aReticles\"\nmarker_fields = [\"A\", \"B\", \"C\"]\n", true));
        // "player" is the movie player script = true finds, so only it may use it.
        CHECK(Refused(gfx + "markers = \"player.m_aReticles\"\nmarker_fields = [\"A\", \"B\", \"C\"]\n", true));
        // Neither moves anything without a Scaleform crosshair to move them with.
        CHECK(Refused("[reticle]\nwidget = \"W\"\n" + with, true));
        CHECK(Refused("[reticle]\nwidget = \"W\"\n" + markers, true));
        CHECK(Refused("[reticle]\nwith = [\"hitMarker\"]\n", true));
    }
    CHECK(Refused("[gates]\ncursor_unless = [\"pawn.bAiming\"]", true));
    CHECK(Refused("[stereo]\nflat_while = [\"pawn.bAiming\"]", true));
    CHECK(Refused("[stereo]\nflat_until_play = [\"MenuController\"]", true));
    CHECK(!Refused("[stereo]\neye_by_eye = true", true));
    CHECK(Refused("[stereo]\nwithout = [\"pawn.Mesh\"]", true));
    CHECK(Refused("[stereo]\nengine_limits = [\"Pool.Threshold 4000\"]", true));
    CHECK(Refused("[stereo]\nengine_lens = true", true));
    CHECK(Refused("[stereo]\nclient_viewport = true", true));
    CHECK(RefusedFor("[game]\ncrosshair = \"backend: a.cpp: it projects it\"\n[aim_point]\nfunction = \"/Script/A.B:C\"\ntraced = \"bTrace\"", "[aim_point] is taken in UE4 and UE5"));
    CHECK(profile::Parse("schema = 1\n[player]\nactor = \"<Hero>\"", "test").playerActor);
    CHECK(RefusedFor("[player]\nactor = \"<Hero>\"", "[player] actor is UE4's and UE5's"));
    const std::string gameLine = "[collision]\nline_function = \"/Script/G.I:F\"\nline_on = \"pawn.Iface\"\nline_params = [\"a\", \"b\", \"c\", \"d\"]";
    CHECK(profile::Parse("schema = 1\n" + gameLine, "test").collision.line);
    CHECK(RefusedFor(gameLine, "[collision] line_function is UE4's and UE5's"));
    // First person places the eye and hides the head through script natives,
    // and keeps the game's FOV.
    CHECK(!Refused("[first_person]\nbone = \"b_Head\"\n[hotkeys]\nfirst_person = \"Delete\"", true));
    CHECK(Refused("[first_person]\nbone = \"b_Head\"", false));
    CHECK(Refused("[first_person]\nbone = \"b_Head\"\nfov = 70", true));
    CHECK(Refused("[first_person]\nbone = \"b_Head\"\nnear_clip_m = 0.03", true));
    CHECK(Refused("[first_person]\nbone = \"b_Head\"\nfacing = \"camera\"", true));
    CHECK(RefusedFor("[first_person]\nbone = \"b_Head\"\naim_by_camera_view = true", "aim_by_camera_view is UE4's and UE5's"));
    CHECK(RefusedFor("[first_person]\nbone = \"b_Head\"\nspare_bone = \"b_Spare\"", "spare_bone is UE4's"));
    CHECK(RefusedFor("[first_person]\nbone = \"b_Head\"\nkeep_off_walls = true", "keep_off_walls is taken in UE4 and UE5 only"));
    CHECK(RefusedFor("[reticle]\nwidget = \"W\"\nheight = \"controller.H\"", "[reticle] height is UE4's and UE5's"));
    CHECK(Refused("[first_person]\nbody = \"view_target.Mesh\"", true));
    CHECK(Refused("[first_person]\nbone = \"b_Head\"\nhide = [\"b_Cape\"]", true));
    CHECK(!Refused("[first_person]\nface_view_before = \"E\"\nface_view = [\"pawn.A.B = aim_x\"]\nface_view_unless = [\"pawn.C\"]", true));
    // A light and a head are moved through script natives, so they need ProcessEvent.
    CHECK(!Refused("[[follow]]\ncomponent = \"pawn.Torch\"", true));
    CHECK(Refused("[[follow]]\ncomponent = \"pawn.Torch\"", false));
    CHECK(Refused("[[follow]]\ncomponent = \"view_target.Torch\"", true));
    CHECK(!Refused("[head]\nmesh = \"pawn.HeadMesh.ShadowParent\"\nbone = \"Hero-Head\"", true));
    CHECK(Refused("[head]\nmesh = \"pawn.HeadMesh.ShadowParent\"\nbone = \"Hero-Head\"", false));
    CHECK(Refused("[head]\nbone = \"Head\"\nneck = \"Neck\"", true));
    CHECK(Refused("[head]\nbone = \"Head\"\nonline = \"pawn.ServerLook(NewLook)\"", true));
    CHECK(Refused("[head]\nmesh = \"pawn.Mesh\"\nbone = \"Head\"\ncamera = false", true));
    CHECK(Refused("[head]\nmesh = \"pawn.Mesh\"\nbone = \"Head\"\nneck_share = 0.5", true));
    CHECK(Refused("[head]\nmesh = \"pawn.Mesh\"\nbone = \"Head\"\nview_carries = \"pawn.FreeLookCache\"", true));
    CHECK(Refused("[head]\nmesh = \"pawn.Mesh\"\nbone = \"Head\"\npieces = [\"pawn.Hair\"]", true));
    CHECK(!Refused("[head]\nmesh = \"pawn.Mesh3p\"\nbone = \"Neck\"\nskel_control = true", true));
    CHECK(profile::Parse("schema = 1\n[head]\nmesh = \"pawn.Mesh3p\"\nbone = \"Neck\"\nskel_control = true", "test").head->skelControl);
    CHECK(Refused("[zoom]\nbase = \"controller.DefaultFOV\"", true));
    CHECK(!Refused("[ads]\naiming = [\"pawn.bAiming\"]", false));
    CHECK(Refused("[ads]\naiming = [\"view_target.bAiming\"]", true));
    CHECK(Refused("[collision]\nchannel = 2", true));
    CHECK(Refused("[collision]\ncomplex = true", true));
    CHECK(!Refused("[collision]\ntrace_flags = 0x20BF", true));
    CHECK(profile::Parse("schema = 1\n[collision]\ntrace_flags = 0x20BF", "test").collision.traceFlags == 0x20BFu);
    CHECK(Refused("[collision]\ntrace_flags = \"world\"", true));
    CHECK(Refused("[collision]\ntrace_flags = 0", true));
    CHECK(profile::Parse("schema = 1\n[collision]\ntrace_filter = 0x200", "test").collision.traceFilter == 0x200u);
    CHECK(Refused("[collision]\ntrace_filter = 0", true));
    // UE4's and UE5's keys that the UE3 path does not read.
    CHECK(Refused("[gates]\ncursor = false", true));
    CHECK(Refused("[gates]\nview_target = false", true));
    CHECK(!Refused("[gates]\npaused = false", true));
    CHECK(Refused("[view]\nyaw_mode = \"camera\"", true));
    CHECK(RefusedFor("[first_person]\nbone = \"b_Head\"\n[hotkeys]\nfirst_person = \"Delete\"\n[[module]]\nname = \"unreal.the_ascent.steering\"",
                     "[[module]] unreal.the_ascent.steering is code for a UE4 or UE5 game"));
    CHECK(!Refused("[[module]]\nname = \"unreal.mirrors_edge.speed_blur\"", true));
    CHECK(Refused("[vr]\ncrosshair = []", true));
    CHECK(Refused("[vr]\nmarks_before_draw = true", true));
    CHECK(Refused("[vr]\nmarks_by = [\"/Script/A.B\"]", true));
    CHECK(Refused("[vr]\nmarks_late = [\"/Script/A.B:C\"]", true));
    CHECK(Refused("[vr]\nculls_before_draw = true", true));
    CHECK(Refused("[vr]\naim_mark = true", true));
    CHECK(RefusedFor("[vr]\nflat_while = [\"pawn.bAiming\"]", "[vr] flat_while is taken in UE4 and UE5 only"));
    CHECK(Refused("[vr]\nhands = [\"pawn.Mesh\"]\nhands_scale = 2", true));
    CHECK(Refused("[held]\nobject = \"pawn.Item\"\nmeshes = [\"Letter\"]\nbody = \"pawn.Mesh\"\narms = [\"arm\"]\nshare = 0.7", true));
    CHECK(!Refused("[vr]\nscale = 0.5", true));
    CHECK(!Refused("[vr]\nglass = [\"pawn.CamcorderState\"]\nglass_cross = false\n[[follow]]\ncomponent = \"pawn.L\"\naims_in_glass = true", true));
    CHECK(RefusedFor("[vr]\nown_scope = \"J_Scope\"", "[vr] own_scope is taken in UE4 and UE5 only"));
    CHECK(Refused("[vr]\nglass = [\"view_target.bScoped\"]", true));
    CHECK(Refused("[vr]\nglass = [\"pawn.CamcorderState\"]\n[stereo]\neye_by_eye = true", true));
    CHECK(Refused("[[follow]]\ncomponent = \"pawn.Mask\"\nlight = false\nframed = true", true));
    CHECK(!Refused("[[follow]]\ncomponent = \"pawn.Mask\"\nlight = false", true));

    // Every shipped profile goes through its engine's checks. A UE3 game's is
    // checked by the build its game runs: the 32-bit games' by the 32-bit
    // tests, where a Scaleform [reticle] is found.
#if defined(_WIN64)
    const bool wide = true;
#else
    const bool wide = false;
#endif
    std::size_t ue3Checked = 0, shipped = 0;
    for (const auto& entry : ShippedProfiles(UHT_PROFILES_DIR)) {
        if (entry.path().extension() != ".toml") continue;
        ++shipped;
        const std::string name = entry.path().filename().string();
        std::ifstream in(entry.path(), std::ios::binary);
        std::ostringstream text;
        text << in.rdbuf();
        const test::Ue3Profile* ue3Game = test::Ue3ProfileNamed(name);
        if (ue3Game && !(wide ? ue3Game->x64 : ue3Game->x86)) continue;
        bool ok = true;
        try {
            const profile::Profile shippedProfile = profile::Parse(text.str(), name);
            if (ue3Game) ue3::CheckProfile(shippedProfile, ue3Game->canCall);
            else profile::RefuseUe3Only(shippedProfile);
        } catch (const std::exception& e) {
            std::printf("  %s: %s\n", name.c_str(), e.what());
            ok = false;
        }
        CHECK(ok);
        if (ue3Game) ++ue3Checked;
    }
    std::size_t ue3Here = 0;
    for (const test::Ue3Profile& p : test::Ue3Profiles()) {
        CHECK(!FindShippedProfile(UHT_PROFILES_DIR, p.file).empty());
        if (wide ? p.x64 : p.x86) ++ue3Here;
    }
    CHECK_EQ(ue3Checked, ue3Here);
    CHECK(shipped > ue3Checked);
}

}  // namespace

#ifdef UHT_PRERELEASE_PROFILES_DIR
#include "ue3_tests.prerelease.inc"
#endif

// A test that throws counts as one failure, and the run goes on to the next.
void Run(const char* name, const std::function<void()>& test) {
    try {
        test();
    } catch (const std::exception& e) {
        ++g_failures;
        std::printf("FAIL %s threw: %s\n", name, e.what());
    }
}

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    Run("TestDrawScopeNests", [] { TestDrawScopeNests(); });
    for (const Build* b : kBuilds) {
        Run("TestCalibration", [&] { TestCalibration(*b); });
        Run("TestCalibrationHeapClasses", [&] { TestCalibrationHeapClasses(*b); });
        Run("TestCalibrationNamesRecord", [&] { TestCalibrationNamesRecord(*b); });
        Run("TestPaths", [&] { TestPaths(*b); });
        Run("TestHeadsetEffects", [&] { TestHeadsetEffects(*b); });
        Run("TestQuickPace", [&] { TestQuickPace(*b); });
        Run("TestEyeHidesAMeshMadeAtAFreedOnesAddress", [&] { TestEyeHidesAMeshMadeAtAFreedOnesAddress(*b); });
        Run("TestEnumValue", [&] { TestEnumValue(*b); });
    }
    Run("TestCalibrationWaitsForNames", [] { TestCalibrationWaitsForNames(); });
    Run("TestDrawInTurns", [] { TestDrawInTurns(); });
    Run("TestSurfacePlaces", [] { TestSurfacePlaces(); });
    Run("TestFindFrameDraw", [] { TestFindFrameDraw(); });
    Run("TestCountAlone", [] { TestCountAlone(); });
    Run("TestGlassBeside", [] { TestGlassBeside(); });
    Run("TestWithoutLineCheck", [] { TestWithoutLineCheck(); });
    Run("TestProfileChecks", [] { TestProfileChecks(); });
    Run("TestReticleMath", [] { TestReticleMath(); });
    Run("TestHudLens", [] { TestHudLens(); });
    Run("TestFittedStage", [] { TestFittedStage(); });
    Run("TestWeaponTurn", [] { TestWeaponTurn(); });
    Run("TestCarryMath", [] { TestCarryMath(); });
    Run("TestSeenOnPicture", [] { TestSeenOnPicture(); });
    Run("TestInsideShape", [] { TestInsideShape(); });
    Run("TestInsideLens", [] { TestInsideLens(); });
    Run("TestInsidePanel", [] { TestInsidePanel(); });
    Run("TestFieldAnswered", [] { TestFieldAnswered(); });
    Run("TestRenderTargetPart", [] { TestRenderTargetPart(); });
    Run("TestFindPointer", [] { TestFindPointer(); });
    Run("TestClassConstructor", [] { TestClassConstructor(); });
#if defined(_WIN64)
    Run("TestExecVirtual", [] { TestExecVirtual(); });
    Run("TestTextUser", [] { TestTextUser(); });
    Run("TestHudProjection", [] { TestHudProjection(); });
    Run("TestEventViewPoint", [] { TestEventViewPoint(); });
    Run("TestLineCheck", [&] { TestLineCheck(kRspAndRbpFrame); });
    Run("TestLineCheck", [&] { TestLineCheck(kCopiedRspFrame); });
    Run("TestLineCheck", [&] { TestLineCheck(kProbedFrame); });
    Run("TestForwardedLineCheck", [] { TestForwardedLineCheck(); });
#else
    Run("TestLineCheck", [&] { TestLineCheck(kEbpFrame); });
    Run("TestLineCheck", [&] { TestLineCheck(kEspFrame); });
    Run("TestLineCheckThroughEax", [] { TestLineCheckThroughEax(); });
    Run("TestLineCheckWorldInLocal", [] { TestLineCheckWorldInLocal(); });
    Run("TestLineCheckCopiesAfterJoin", [] { TestLineCheckCopiesAfterJoin(); });
    Run("TestTraceActionLineCheck", [] { TestTraceActionLineCheck(); });
    Run("TestLineCheckWithList", [] { TestLineCheckWithList(); });
    Run("TestGfxPosition", [] { TestGfxPosition(); });
    Run("TestGfxValue", [] { TestGfxValue(); });
    Run("TestGfxValueImages", [] { TestGfxValueImages(); });
    Run("TestLineCheckImages", [] { TestLineCheckImages(); });
    Run("TestTraceActionImages", [] { TestTraceActionImages(); });
    Run("TestDeProject", [] { TestDeProject(); });
    Run("TestDeProjectRefusals", [] { TestDeProjectRefusals(); });
    Run("TestStereoViewPoint", [] { TestStereoViewPoint(); });
    Run("TestEvent", [] { TestEvent(); });
    Run("TestProcessEventSlot", [] { TestProcessEventSlot(); });
#endif
    Run("TestLineCheckRefusals", [] { TestLineCheckRefusals(); });
    Run("TestLeanGeometry", [] { TestLeanGeometry(); });
    Run("TestReticlePlacement", [] { TestReticlePlacement(); });
    Run("TestCrosshairAtEveryShape", [] { TestCrosshairAtEveryShape(); });
    Run("TestReadStart", [] { TestReadStart(); });
    Run("TestSpeedBlur", [] { TestSpeedBlur(); });
    Run("TestStereoHoldsTheEffects", [] { TestStereoHoldsTheEffects(); });
    Run("TestViewRect", [] { TestViewRect(); });
    Run("TestFoundWeaponAtEveryShape", [] { TestFoundWeaponAtEveryShape(); });
    Run("TestForegroundWeaponAtEveryShape", [] { TestForegroundWeaponAtEveryShape(); });
    Run("TestWideView", [] { TestWideView(); });
    Run("TestForegroundWeaponInWideView", [] { TestForegroundWeaponInWideView(); });
    Run("TestColonialMarinesGun", [] { TestColonialMarinesGun(); });
    Run("TestRelativeWeaponPart", [] { TestRelativeWeaponPart(); });
    Run("TestLandedOff", [] { TestLandedOff(); });
    Run("TestFovPartsTurnInOrder", [] { TestFovPartsTurnInOrder(); });
    Run("TestWeaponGameSet", [] { TestWeaponGameSet(); });
    Run("TestUe3Holds", [] { TestUe3Holds(); });
    Run("TestVirtualViewPoint", [] { TestVirtualViewPoint(); });
    Run("TestCanvasDeproject", [] { TestCanvasDeproject(); });
#ifdef UHT_PRERELEASE_PROFILES_DIR
    Run("PrereleaseTests", [] { PrereleaseTests(); });
#endif
    std::printf("%d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
