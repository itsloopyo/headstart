// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// The bone pass and [held], run whole against an engine made of this process's own memory: its objects, names and
// reflection, and a ProcessEvent that does what each function they call does.

#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <deque>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <string>
#include <vector>

#include <Windows.h>

#include <cameraunlock/memory/process_memory.h>

#include "../src/held.h"
#include "../src/process_event_hook.h"
#include "check.h"

using namespace uht;
using uht::test::Near;
namespace cu = ::cameraunlock::unreal;
using Xf = ::cameraunlock::camera::head_bones::Xf;

namespace {
process_event::After g_afterEvaluate = nullptr;
}

void process_event::CallAfter(std::uintptr_t, std::uintptr_t, After after) { g_afterEvaluate = after; }

namespace {

constexpr std::size_t kClass = 0x10, kName = 0x18, kOuter = 0x20;                            // UObject
constexpr std::size_t kSuper = 0x30, kChildren = 0x38, kSize = 0x40;                          // UStruct
constexpr std::size_t kNext = 0x20, kFieldName = 0x28, kDim = 0x38, kElement = 0x3C, kOffset = 0x4C, kExtra = 0x78;  // FProperty
constexpr std::size_t kLocation = 0x100, kRotation = 0x10C, kScale = 0x118, kParent = 0x128, kAttached = 0x130;  // SceneComponent
constexpr std::size_t kAbsolute = 0x140, kBody = 0x148, kSimulates = 0x14;                     // the last in BodyInstance
constexpr std::size_t kAsset = 0x180, kAnim = 0x188, kArrays = 0x400, kIndices = 0x440;        // the meshes
constexpr std::size_t kPlaced = 0x200;                                                          // where a component is drawn: location, rotation
constexpr int kBones = 5;
const char* const kBoneNames[kBones] = {"root", "spine", "arm_l", "hand_l", "leg"};
constexpr int kParents[kBones] = {-1, 0, 1, 2, 0};

struct Counting : cameraunlock::memory::Memory {
    bool Read(std::uintptr_t addr, void* out, std::size_t size) const override {
        if (size == kBones * 48) ++wholeArrays;
        return real.Read(addr, out, size);
    }
    cameraunlock::memory::ProcessMemory real;
    mutable int wholeArrays = 0;
};

using Transform = std::array<float, 12>;

class Engine;
Engine* g_engine = nullptr;

class Engine {
public:
    explicit Engine(bool swapsFirst) : swapsFirst_(swapsFirst) {
        g_engine = this;
        chunk_ = New(8 * 4096);
        Put(chunkTable_ = New(64), chunk_);
        items_ = New(0x18 * 1024);
        array_ = New(64);
        Put(array_, items_);
        NameOf("None");
        discovery.objects.mem = &memory;
        discovery.objects.names = {cu::NameTableKind::Array, chunkTable_, 0, 4096};
        discovery.objects.array = {false, array_, 0x18, 0, 0x0C};
        discovery.objects.header = {kClass, kName, 8, 0x10, 0x20};
        cu::ReflectionLayout& l = discovery.layout;
        l.superStruct = kSuper, l.childProperties = kChildren, l.propertiesSize = kSize;
        l.fieldNext = kNext, l.fieldName = kFieldName, l.arrayDim = kDim, l.elementSize = kElement, l.offset = kOffset, l.propertyExtra = kExtra;
        discovery.processEvent = reinterpret_cast<std::uintptr_t>(&ProcessEvent);

        classClass_ = Object("Class", 0, 0);
        Put(classClass_ + kClass, classClass_);
        package_ = Object("/Script/Engine", Class("Package", 0), 0);
        functionClass_ = Class("Function", 0);
        const std::uintptr_t space = Object("ERelativeTransformSpace", Class("Enum", 0), package_), names = New(64);
        for (int i = 0; i < 3; ++i) Put(names + 8 * i, NameOf(std::array{"RTS_World", "RTS_Component", "RTS_MAX"}[i]));
        Put(space + 0x40, names), Put(space + 0x48, 3), Put(space + 0x4C, 3);

        scene = Class("SceneComponent", 0);
        Field(scene, "RelativeLocation", "StructProperty", kLocation, 12), Field(scene, "RelativeRotation", "StructProperty", kRotation, 12);
        Field(scene, "RelativeScale3D", "StructProperty", kScale, 12), Field(scene, "AttachParent", "ObjectProperty", kParent, 8);
        Field(scene, "AttachChildren", "ArrayProperty", kAttached, 16);
        for (int i = 0; i < 3; ++i) Bit(Field(scene, std::array{"bAbsoluteLocation", "bAbsoluteRotation", "bAbsoluteScale"}[i], "BoolProperty", kAbsolute, 1), static_cast<std::uint8_t>(1 << i));
        primitive = Class("PrimitiveComponent", scene);
        const std::uintptr_t body = Class("BodyInstance", 0);
        Bit(Field(body, "bSimulatePhysics", "BoolProperty", kSimulates, 1), 1);
        Put(Field(primitive, "BodyInstance", "StructProperty", kBody, 0x20) + kExtra, body);
        const std::uintptr_t skinned = Class("SkinnedMeshComponent", primitive);
        Field(skinned, "SkeletalMesh", "ObjectProperty", kAsset, 8);
        skeletal = Class("SkeletalMeshComponent", skinned);
        Field(skeletal, "AnimScriptInstance", "ObjectProperty", kAnim, 8);
        Object("BlueprintPostEvaluateAnimation", functionClass_, Class("AnimInstance", 0));

        using P = std::uint8_t*;
        const auto copy = [](std::size_t from) { return [from](std::uintptr_t c, P p) { std::memcpy(p, reinterpret_cast<void*>(c + from), 12); }; };
        Function(scene, "K2_GetComponentLocation", {{"ReturnValue", 12}}, copy(kLocation));
        Function(scene, "K2_GetComponentRotation", {{"ReturnValue", 12}}, copy(kRotation));
        for (const char* name : {"K2_SetWorldLocationAndRotation", "K2_SetRelativeLocationAndRotation"})
            Function(scene, name, {{"NewLocation", 12}, {"NewRotation", 12}, {"bSweep", 1}, {"bTeleport", 1}}, [this](std::uintptr_t, P) { ++seen; });
        Function(scene, "SetAbsolute", {{"bNewAbsoluteLocation", 1}, {"bNewAbsoluteRotation", 1}, {"bNewAbsoluteScale", 1}}, [this](std::uintptr_t c, P p) {
            std::memcpy(reinterpret_cast<void*>(c + kPlaced), reinterpret_cast<void*>(c + kLocation), 24);
            CHECK(memory.Or0<std::uint8_t>(c + kAbsolute) == (p[0] | p[1] << 1 | p[2] << 2));
            ++moves;
        });
        Function(scene, "SetRelativeScale3D", {{"NewScale3D", 12}}, [](std::uintptr_t c, P p) { std::memcpy(reinterpret_cast<void*>(c + kScale), p, 12); });
        Function(scene, "GetSocketTransform", {{"InSocketName", 8}, {"TransformSpace", 1}, {"ReturnValue", 48}}, [this](std::uintptr_t, P p) {
            const Transform t = arrays[read][static_cast<std::size_t>(BoneAt(p))];
            std::memcpy(p + 16, t.data(), 48);
        });
        Function(scene, "K2_GetComponentToWorld", {{"ReturnValue", 48}}, [](std::uintptr_t, P p) {
            const Transform t = At(0);
            std::memcpy(p, t.data(), 48);
        });
        Function(skinned, "GetBoneName", {{"BoneIndex", 4}, {"ReturnValue", 8}}, [this](std::uintptr_t, P p) {
            const int i = *reinterpret_cast<int*>(p);
            const std::uint64_t name = i < kBones ? NameOf(kBoneNames[i]) : 0;
            std::memcpy(p + 8, &name, 8);
        });
        Function(skinned, "GetParentBone", {{"BoneName", 8}, {"ReturnValue", 8}}, [this](std::uintptr_t, P p) {
            const int parent = kParents[BoneAt(p)];
            const std::uint64_t name = parent < 0 ? 0 : NameOf(kBoneNames[parent]);
            std::memcpy(p + 8, &name, 8);
        });
        Function(skinned, "GetSocketBoneName", {{"InSocketName", 8}, {"ReturnValue", 8}}, [](std::uintptr_t, P p) { std::memcpy(p + 8, p, 8); });

        body_ = Component("Edith", skeletal);
        anim_ = Object("Anim", Class("EdithAnim", 0), body_);
        Put(body_ + kAnim, anim_);
        for (int k = 0; k < 2; ++k) {
            for (Transform& t : arrays[k]) t = At(0);
            Put(body_ + kArrays + 16 * k, reinterpret_cast<std::uintptr_t>(arrays[k].data()));
            Put(body_ + kArrays + 16 * k + 8, kBones), Put(body_ + kArrays + 16 * k + 12, kBones);
        }
        for (std::size_t at = kArrays + 32; at < kArrays + 0x90; at += 4) Put(body_ + at, 7);
        Swap();
    }
    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;

    static Transform At(float x) { return {0, 0, 0, 1, x, 0, 0, 0, 1, 1, 1, 0}; }

    // The game's animation for a frame, every bone at `x`, and what is drawn after it.
    void Animate(float x) {
        for (Transform& t : arrays[1 - read]) t = At(x);
        if (swapsFirst_) Swap();
        g_afterEvaluate(anim_, nullptr);
        if (!swapsFirst_) Swap();
    }
    const Transform& Shown(int bone) const { return arrays[read][static_cast<std::size_t>(bone)]; }

    std::uintptr_t Component(const std::string& name, std::uintptr_t cls, std::uintptr_t under = 0) {
        const std::uintptr_t c = Object(name, cls, package_);
        for (int i = 0; i < 3; ++i) Put(c + kScale + 4 * i, 1.f);
        if (!under) return c;
        Put(c + kParent, under);
        const std::uintptr_t held = memory.Ptr(under + kAttached) ? memory.Ptr(under + kAttached) : New(8 * 16);
        const int n = memory.Or0<int>(under + kAttached + 8);
        Put(under + kAttached, held), Put(held + 8 * n, c), Put(under + kAttached + 8, n + 1);
        return c;
    }
    std::uintptr_t Asset(const std::string& name) { return Object(name, Class("SkeletalMesh", 0), package_); }
    void Free(std::uintptr_t object) { Put(items_ + 0x18 * memory.Or0<int>(object + 0x0C), std::uintptr_t{0}); }
    template <class T>
    void Put(std::uintptr_t at, T value) { std::memcpy(reinterpret_cast<void*>(at), &value, sizeof value); }

    Counting memory;
    ue::Discovery discovery;
    std::uintptr_t scene = 0, primitive = 0, skeletal = 0, body_ = 0;
    std::array<Transform, kBones> arrays[2];
    int read = 1, moves = 0;
    int seen = 0;  // moves by a function that looks for what is touched

private:
    static void __fastcall ProcessEvent(std::uintptr_t self, std::uintptr_t fn, void* params) {
        g_engine->functions_.at(fn)(self, static_cast<std::uint8_t*>(params));
    }
    void Swap() {
        read = 1 - read;
        Put(body_ + kIndices, 1 - read), Put(body_ + kIndices + 4, read);
    }
    int BoneAt(const std::uint8_t* name) {
        for (int i = 0; i < kBones; ++i)
            if (const std::uint64_t n = NameOf(kBoneNames[i]); std::memcmp(&n, name, 8) == 0) return i;
        throw std::logic_error("no such bone");
    }
    std::uintptr_t New(std::size_t bytes) { return reinterpret_cast<std::uintptr_t>(blocks_.emplace_back(bytes / 8 + 1).data()); }
    std::uint64_t NameOf(const std::string& name) {
        const auto [at, added] = names_.try_emplace(name, static_cast<std::uint32_t>(names_.size()));
        if (added) {
            const std::uintptr_t entry = New(0x18 + name.size());
            Put(entry + 8, at->second * 2);
            std::memcpy(reinterpret_cast<void*>(entry + 0x10), name.c_str(), name.size() + 1);
            Put(chunk_ + 8 * at->second, entry);
        }
        return at->second;
    }
    std::uintptr_t Object(const std::string& name, std::uintptr_t cls, std::uintptr_t outer) {
        const std::uintptr_t o = New(0x1000);
        Put(o + 0x0C, count_), Put(o + kClass, cls), Put(o + kName, NameOf(name)), Put(o + kOuter, outer);
        Put(items_ + 0x18 * count_, o);
        Put(array_ + 0x0C, ++count_);
        return o;
    }
    std::uintptr_t Class(const std::string& name, std::uintptr_t super) {
        const std::uintptr_t c = Object(name, classClass_, package_);
        Put(c + kSuper, super), Put(c + kSize, 0x1000);
        return c;
    }
    std::uintptr_t Field(std::uintptr_t of, const std::string& name, const std::string& type, std::size_t offset, int size) {
        const std::uintptr_t f = New(0x90), cls = New(16);
        Put(cls, NameOf(type)), Put(f + 8, cls), Put(f + kFieldName, NameOf(name)), Put(f + kDim, 1), Put(f + kElement, size);
        Put(f + kOffset, static_cast<int>(offset)), Put(f + kNext, memory.Ptr(of + kChildren)), Put(of + kChildren, f);
        return f;
    }
    void Bit(std::uintptr_t field, std::uint8_t mask) { Put(field + kExtra, std::array<std::uint8_t, 4>{1, 0, mask, mask}); }
    void Function(std::uintptr_t cls, const std::string& name, const std::vector<std::pair<const char*, int>>& params,
                  std::function<void(std::uintptr_t, std::uint8_t*)> does) {
        const std::uintptr_t f = Object(name, functionClass_, cls);
        std::size_t at = 0;
        for (const auto& [param, size] : params) {
            const std::size_t aligned = size >= 48 ? 16 : size == 8 ? 8 : size == 12 ? 4 : static_cast<std::size_t>(size);
            at = (at + aligned - 1) & ~(aligned - 1);
            Field(f, param, "Property", at, size);
            at += static_cast<std::size_t>(size);
        }
        Put(f + kSize, static_cast<int>(at));
        functions_[f] = std::move(does);
    }

    const bool swapsFirst_;
    std::deque<std::vector<std::uint64_t>> blocks_;
    std::map<std::string, std::uint32_t> names_;
    std::map<std::uintptr_t, std::function<void(std::uintptr_t, std::uint8_t*)>> functions_;
    std::uintptr_t chunk_ = 0, chunkTable_ = 0, items_ = 0, array_ = 0, classClass_ = 0, package_ = 0, functionClass_ = 0, anim_ = 0;
    int count_ = 0;
};

struct Ten : skeleton::Job {
    bool Wants(std::uintptr_t) override { return true; }
    void Pose(const skeleton::Skeleton& s, std::uintptr_t, const Xf&, std::vector<Xf>& pose, std::vector<bool>& moved) override {
        const auto arm = static_cast<std::size_t>(s.Find("arm_l"));
        pose[arm].t.X += 10;
        moved[arm] = true;
    }
};

// Each frame's pose is changed once, in the array that is drawn, whichever way round the engine does it.
void TestPass() {
    for (const bool swapsFirst : {false, true}) {
        Engine e(swapsFirst);
        const cu::Reflection refl(e.discovery.objects, e.discovery.layout);
        skeleton::Animator animator(e.discovery, refl, "arm_l");
        Ten job;
        animator.Add(job);
        for (int frame = 0; frame < 24; ++frame) {
            const float x = 65.f + static_cast<float>(frame);
            e.memory.wholeArrays = 0;
            e.Animate(x);
            if (frame < 12) continue;
            CHECK(Near(e.Shown(2)[4], x + 10) && Near(e.Shown(1)[4], x) && Near(e.Shown(3)[4], x));
            // Once the order is known, what was written is not read again.
            CHECK(e.memory.wholeArrays == 2);
        }
    }
}

struct Hold {
    explicit Hold(bool swapsFirst = true) : e(swapsFirst) {
        held.meshes = {"Letter", "Book"};
        held.arms = {"arm_l"};
        held.share = 0.7;
        animator.emplace(e.discovery, refl, "arm_l");
        turner.emplace(*animator, e.discovery, refl, held);
        letter = Thing("Letter"), book = Thing("Book"), door = Thing("Door");
        reading = e.Component("Reading", e.scene, e.Component("Actor", e.scene, letter));
    }
    std::uintptr_t Thing(const std::string& name) {
        const std::uintptr_t c = e.Component(name + "_1", e.skeletal);
        e.Put(c + kAsset, e.Asset(name));
        for (const std::size_t at : {kLocation, kPlaced}) e.Put(c + at, std::array<float, 6>{30.1f, 0, -40, 0, 20, 0});
        e.Put(c + kAbsolute, std::uint8_t{5});
        return c;
    }
    // One frame: how far up from the game's place each was turned as it was drawn, in degrees, and the arms' turn.
    void Frame(std::uintptr_t object, std::uintptr_t action = 0, double seconds = 1 / 90.0) {
        now += seconds;
        e.Animate(static_cast<float>(++frames));
        const Transform& arm = e.Shown(2);
        armsUp = cu::QuatToRotator({arm[0], arm[1], arm[2], arm[3]}).Pitch;
        if (std::fabs(armsUp) < 1e-4) armsUp = 0;
        turner->Turn(object, action, e.body_, {0, 0, 0}, {-50, 0, 0}, 0, {0, 0, 0}, now);
        letterUp = Up(letter), bookUp = Up(book), doorUp = Up(door);
        turner->PutBack(true);
        for (const std::uintptr_t c : {letter, book, door})
            for (const std::size_t at : {kLocation, kPlaced})
                CHECK(e.memory.Or0<float>(c + at) == 30.1f && e.memory.Or0<float>(c + at + 8) == -40 && e.memory.Or0<float>(c + at + 16) == 20);
        CHECK(e.seen == 0);
    }
    void Frames(int n, std::uintptr_t object, std::uintptr_t action = 0) {
        for (int i = 0; i < n; ++i) Frame(object, action);
    }
    double Up(std::uintptr_t c) const {
        const auto deg = [](double up, double ahead) { return std::atan2(up, ahead) * 180 / 3.14159265358979; };
        const double up = deg(e.memory.Or0<float>(c + kPlaced + 8), e.memory.Or0<float>(c + kPlaced)) - deg(-40, 30.1f);
        return std::fabs(up) < 1e-4 ? 0 : up;
    }

    Engine e;
    cu::Reflection refl{e.discovery.objects, e.discovery.layout};
    profile::Held held;
    std::optional<skeleton::Animator> animator;
    std::optional<held::Turner> turner;
    std::uintptr_t letter = 0, book = 0, door = 0, reading = 0;
    double now = 100, letterUp = 0, bookUp = 0, doorUp = 0, armsUp = 0;
    int frames = 0;
};

constexpr double kFull = 34;  // most of the way to 35, seven tenths of the 50 the camera is tilted

void TestHeldComesAndGoes() {
    Hold h;
    h.Frames(20, 0);
    CHECK(h.e.moves == 0 && !h.turner->Wants(h.e.body_));
    double last = 0;
    for (int i = 0; i < 120; ++i, last = h.letterUp) {
        h.Frame(h.letter);
        CHECK(h.letterUp >= last && h.letterUp - last < 2);
        // The hands are as far up as what they hold was a frame ago, once it is known how the engine keeps its bones.
        if (i > 9) CHECK(Near(h.armsUp, last, 0.01));
    }
    CHECK(h.letterUp > kFull && h.letterUp < 36);
    // A frame that takes long takes neither down.
    Sleep(150);
    CHECK(h.turner->Wants(h.e.body_));
    h.Frame(h.letter, 0, 0.6);
    CHECK(h.letterUp > kFull && h.armsUp > kFull);
    for (int i = 0; i < 240; ++i, last = h.letterUp) {
        last = h.letterUp;
        h.Frame(0);
        CHECK(h.letterUp <= last && last - h.letterUp < 2);
    }
    CHECK(h.letterUp == 0 && !h.turner->Wants(h.e.body_));
    const int moves = h.e.moves;
    h.Frames(5, 0);
    CHECK(h.e.moves == moves && h.armsUp == 0);
}

void TestHeldAfterAGap() {
    Hold h;
    h.Frames(10, h.letter);
    const double before = h.letterUp;
    h.Frame(h.letter, 0, 0.4);
    CHECK(h.letterUp > before && h.letterUp - before < 12);
    h.Frames(120, h.letter);
    // The eyes are not drawn for: all of it is the game's at once, and comes up anew after.
    h.turner->PutBack(false);
    CHECK(!h.turner->Wants(h.e.body_));
    h.Frame(h.letter, 0, 3);
    CHECK(h.letterUp == 0 && h.armsUp == 0);
    h.Frame(h.letter);
    CHECK(h.letterUp > 0 && h.letterUp < 2);
}

void TestHeldChanges() {
    Hold h;
    h.Frames(150, h.letter);
    double letter = h.letterUp, book = 0;
    for (int i = 0; i < 240; ++i, letter = h.letterUp, book = h.bookUp) {
        h.Frame(h.book);
        CHECK(h.letterUp <= letter && letter - h.letterUp < 2 && h.bookUp >= book && h.bookUp - book < 2);
        CHECK(h.armsUp > kFull);
    }
    CHECK(h.letterUp == 0 && h.bookUp > kFull);
    h.Frames(240, h.door);
    CHECK(h.bookUp == 0 && h.doorUp == 0 && h.armsUp == 0);
}

// The game goes from holding the letter to an action that names no mesh, which is the letter's own or another's.
void TestHeldByItsAction() {
    Hold h;
    const std::uintptr_t other = h.e.Component("Other", h.e.scene, h.door);
    h.Frames(150, h.letter);
    h.Frames(150, 0, h.reading);
    CHECK(h.letterUp > kFull && h.armsUp > kFull);
    h.Frames(240, 0, other);
    CHECK(h.letterUp == 0 && !h.turner->Wants(h.e.body_));
    h.Frames(50, 0, h.reading);
    CHECK(h.letterUp == 0);
    h.Frames(150, h.letter);
    h.Frames(240, 0);
    CHECK(h.letterUp == 0);

    // It is gone while the action goes on.
    h.Frames(150, h.letter);
    h.e.Free(h.letter);
    const int moves = h.e.moves;
    h.Frames(240, 0, h.reading);
    CHECK(h.e.moves == moves && h.armsUp == 0 && !h.turner->Wants(h.e.body_));
}

void TestHeldByName() {
    Hold h;
    const auto shows = [&](std::uintptr_t asset) { h.e.Put(h.letter + kAsset, asset); };
    const std::uintptr_t letter = h.e.memory.Ptr(h.letter + kAsset);
    shows(0);
    h.Frames(50, h.letter);
    CHECK(h.letterUp == 0);
    shows(letter);
    h.Frames(150, h.letter);
    CHECK(h.letterUp > kFull);
    shows(h.e.memory.Ptr(h.door + kAsset));
    h.Frames(240, h.letter);
    CHECK(h.letterUp == 0);
}

// What physics moves, or something else does, is left where it is, with the hands.
void TestHeldLeft() {
    const auto up = [](const std::function<void(Hold&, std::uintptr_t)>& make) {
        Hold h;
        make(h, h.e.Component("Page", h.e.primitive, h.e.Component("Fold", h.e.scene, h.letter)));
        h.Frames(150, h.letter);
        CHECK((h.letterUp > kFull) == (h.armsUp > kFull) && (h.letterUp == 0) == (h.e.moves == 0));
        return h.letterUp > kFull;
    };
    const std::uint8_t on = 1;
    CHECK(up([](Hold&, std::uintptr_t) {}));
    CHECK(!up([&](Hold& h, std::uintptr_t) { h.e.Put(h.letter + kParent, h.door); }));
    CHECK(!up([&](Hold& h, std::uintptr_t page) { h.e.Put(page + kBody + kSimulates, on); }));
    CHECK(!up([&](Hold& h, std::uintptr_t) { h.e.Put(h.letter + kBody + kSimulates, on); }));
}

// The game takes a thing for its own, held or on its way back, before a frame's turn or while the frame is drawn.
void TestHeldTakenByTheGame() {
    const std::array<float, 6> there{5, 6, 7, 0, 8, 0};
    for (const bool attached : {false, true})
        for (const bool held : {false, true})
            for (const bool drawing : {false, true}) {
                Hold h;
                h.Frames(held ? 12 : 150, h.letter);
                if (!held) h.Frames(12, 0);
                CHECK(h.letterUp > 5 && h.letterUp < 30);
                const auto turn = [&] {
                    h.now += 1 / 90.0;
                    h.turner->Turn(held ? h.letter : 0, 0, h.e.body_, {0, 0, 0}, {-50, 0, 0}, 0, {0, 0, 0}, h.now);
                };
                const auto game = [&](bool takes) {
                    if (attached) h.e.Put(h.letter + kParent, takes ? h.door : 0);
                    else h.e.Put(h.letter + kBody + kSimulates, std::uint8_t{takes});
                    for (const std::size_t at : {kLocation, kPlaced}) h.e.Put(h.letter + at, there);
                };
                const auto isThere = [&] {
                    return h.e.memory.Or0<std::array<float, 6>>(h.letter + kLocation) == there && h.e.memory.Or0<std::array<float, 6>>(h.letter + kPlaced) == there;
                };
                if (drawing) turn();
                game(true);
                const int moves = h.e.moves;
                if (drawing) h.turner->PutBack(true);
                CHECK(isThere());
                for (int i = 0; i < 240; ++i) {
                    turn();
                    CHECK(isThere());
                    h.turner->PutBack(true);
                    CHECK(isThere());
                }
                CHECK(h.e.moves == moves && !h.turner->Wants(h.e.body_));
                // Given back while it is held, it comes up again from where the game now has it.
                game(false);
                turn();
                CHECK((h.e.moves > moves) == held);
                h.turner->PutBack(true);
                CHECK(isThere());
            }
}

// Without the detour of Draw nobody else gives the arms back, so what takes it away does.
void TestHeldEndsWithTheDetour() {
    std::ifstream file(UHT_SOURCE_DIR "/view_hook.cpp");
    const std::string code{std::istreambuf_iterator<char>(file), {}};
    const std::size_t from = code.find("\nvoid PutDrawBack() {"), to = code.find("\n}", from);
    CHECK(from != std::string::npos && code.substr(from, to - from).find("g_held->PutBack(false)") != std::string::npos);
    for (const char* entry : {"\nvoid LetGoOfDraw() {", "\nvoid MissedDraw("}) {
        const std::size_t at = code.find(entry);
        CHECK(at != std::string::npos && code.substr(at, code.find("\n}", at) - at).find("PutDrawBack();") != std::string::npos);
    }

    for (const bool held : {false, true}) {
        Hold h;
        h.Frames(150, h.letter);
        if (!held) h.Frames(12, 0);
        CHECK(h.turner->Wants(h.e.body_));
        h.turner->PutBack(false);
        CHECK(!h.turner->Wants(h.e.body_));
        for (int i = 0; i < 3; ++i) {
            h.e.Animate(500.f + static_cast<float>(i));
            CHECK(h.e.Shown(2)[1] == 0 && Near(h.e.Shown(2)[4], 500 + i));
        }
    }
}

}  // namespace

int main() {
    using uht::test::Run;
    Run("TestPass", TestPass);
    Run("TestHeldComesAndGoes", TestHeldComesAndGoes);
    Run("TestHeldAfterAGap", TestHeldAfterAGap);
    Run("TestHeldChanges", TestHeldChanges);
    Run("TestHeldByItsAction", TestHeldByItsAction);
    Run("TestHeldByName", TestHeldByName);
    Run("TestHeldLeft", TestHeldLeft);
    Run("TestHeldTakenByTheGame", TestHeldTakenByTheGame);
    Run("TestHeldEndsWithTheDetour", TestHeldEndsWithTheDetour);
    return uht::test::Tally();
}
