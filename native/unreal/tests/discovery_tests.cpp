// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// Discovery against a synthetic engine heap. Each test plants a name table, an
// object array, the engine types calibration measures, and the code the
// function finders read, with the layout of one engine generation, then checks
// discovery recovers exactly what was planted.

#include <exception>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include <cameraunlock/camera/head_bones.h>

#include "ascent_ammo.h"
#include "ascent_radar.h"
#include "ascent_facing.h"
#include "ascent_markers.h"
#include "ascent_inside.h"
#include "ascent_pointer.h"
#include "ascent_scan.h"
#include "ascent_steering.h"
#include "ascent_stick.h"
#include "camera_view.h"
#include "discovery.h"
#include "first_person.h"
#include "gun_hold.h"
#include "follow.h"
#include "hands.h"
#include "held.h"
#include "foreground.h"
#include "body_turn.h"
#include "head_bones.h"
#include "head_online.h"
#include "headset_effects.h"
#include "hud_canvas.h"
#include "lean_body.h"
#include "lean_trace.h"
#include "left_out.h"
#include "gfx_movie.h"
#include "hud_texture.h"
#include "gta_trilogy_camera.h"
#include "gta_trilogy_walk.h"
#include "im2d_quads.h"
#include "panel_view.h"
#include "pose.h"
#include "profile.h"
#include "weapon_fov.h"
#include "steering_view.h"
#include "shared_exposure.h"
#include "stereo_engine.h"
#include "third_person_while.h"
#include "ue_path.h"
#include "user_settings.h"
#include "ue3_discovery.h"
#include "ue_engine.h"
#include <cameraunlock/memory/word_scan.h>
#include <cameraunlock/memory/process_memory.h>
#include "ue3_profiles.h"
#include "scope_capture.h"
#include "own_scope.h"
#include "screen_cover.h"
#include "screen_position.h"
#include "ue_frame.h"
#include "view_point_watch.h"

#include <Windows.h>
#include "../../common/tests/profile_dirs.h"

namespace head_bones = ::cameraunlock::camera::head_bones;

using namespace uht;
using namespace uht::ue;
using namespace cameraunlock::unreal;

namespace {

int g_checks = 0;
int g_failures = 0;

#define CHECK(cond)                                                                 \
    do {                                                                            \
        ++g_checks;                                                                 \
        if (!(cond)) {                                                              \
            ++g_failures;                                                           \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);             \
        }                                                                           \
    } while (0)

#define CHECK_EQ(a, b)                                                              \
    do {                                                                            \
        ++g_checks;                                                                 \
        const auto va = (a);                                                        \
        const auto vb = (b);                                                        \
        if (!(va == vb)) {                                                          \
            ++g_failures;                                                           \
            std::printf("FAIL %s:%d: %s == %s (0x%llx vs 0x%llx)\n", __FILE__, __LINE__, #a, #b, \
                        static_cast<unsigned long long>(va), static_cast<unsigned long long>(vb)); \
        }                                                                           \
    } while (0)

// A flat arena standing in for the process: one module (code then writable
// data) followed by heap.
class Arena final : public cameraunlock::memory::Memory, public cameraunlock::memory::CodeMap {
public:
    static constexpr std::uintptr_t kBase = 0x140000000ull;
    static constexpr std::size_t kCode = 0x10000, kData = 0x10000, kConst = 0x1000, kHeap = 0x800000;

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
    }

    bool Read(std::uintptr_t addr, void* out, std::size_t size) const override {
        if (addr < kBase || addr + size > kBase + bytes_.size()) return false;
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

    std::uintptr_t Heap(std::size_t size) { return Bump(heapCursor_, size); }
    std::uintptr_t Data(std::size_t size) { return Bump(dataCursor_, size); }

    // A TEXT() literal in constant data.
    std::uintptr_t Wide(const char* text) {
        std::vector<std::uint8_t> bytes;
        for (const char* c = text; *c; ++c) bytes.insert(bytes.end(), {static_cast<std::uint8_t>(*c), 0});
        bytes.insert(bytes.end(), {0, 0});
        const std::uintptr_t at = Bump(constCursor_, bytes.size());
        PutBytes(at, bytes);
        return at;
    }

    // A NUL-terminated ASCII literal in constant data.
    std::uintptr_t Narrow(const char* text) {
        const std::vector<std::uint8_t> bytes(text, text + std::strlen(text) + 1);
        const std::uintptr_t at = Bump(constCursor_, bytes.size());
        PutBytes(at, bytes);
        return at;
    }

    // A function of its own unwind entry holding `body`.
    std::uintptr_t Function(const std::vector<std::uint8_t>& body) { return Function(body, {}); }

    // A function holding `body` whose unwind entries start at its first byte
    // and at each offset in `cuts`, the later ones chained to the first.
    std::uintptr_t Function(const std::vector<std::uint8_t>& body, std::vector<std::size_t> cuts) {
        const std::uintptr_t at = Bump(codeCursor_, body.size() + 16);
        PutBytes(at, body);
        cuts.insert(cuts.begin(), 0);
        cuts.push_back(body.size());
        for (std::size_t i = 0; i + 1 < cuts.size(); ++i) parts_.push_back({{at + cuts[i], at + cuts[i + 1]}, at});
        return at;
    }

    cameraunlock::memory::Range PartAt(std::uintptr_t at) const override {
        for (const Part& p : parts_)
            if (p.range.Contains(at)) return p.range;
        return {};
    }
    std::uintptr_t RootOf(std::uintptr_t at) const override {
        for (const Part& p : parts_)
            if (p.range.Contains(at)) return p.root;
        return 0;
    }
    // In the reverse of address order, so nothing reading them leans on the order.
    std::vector<cameraunlock::memory::Range> Parts(std::uintptr_t root) const override {
        std::vector<cameraunlock::memory::Range> out;
        for (auto p = parts_.rbegin(); p != parts_.rend(); ++p)
            if (p->root == root) out.push_back(p->range);
        return out;
    }

    cameraunlock::memory::ModuleMap module;

private:
    static std::uintptr_t Bump(std::uintptr_t& cursor, std::size_t size) {
        const std::uintptr_t at = cursor;
        cursor += (size + 15) & ~std::size_t{15};
        return at;
    }

    std::vector<std::uint8_t> bytes_;
    std::uintptr_t codeCursor_, dataCursor_, constCursor_, heapCursor_;
    struct Part {
        cameraunlock::memory::Range range;
        std::uintptr_t root;
    };
    std::vector<Part> parts_;
};

// UObjectBase as every UE4 and UE5 build lays it out, planted by the builder
// and expected back from FindObjectHeader: ObjectFlags, ClassPrivate and
// NamePrivate, RF_Public, RF_Standalone, RF_ClassDefaultObject and RF_ArchetypeObject.
constexpr std::size_t kHeaderFlags = 0x08, kHeaderClass = 0x10, kHeaderName = 0x18;
constexpr std::uint32_t kPublic = 0x1, kStandalone = 0x2, kClassDefault = 0x10, kArchetype = 0x20;
// EFunctionFlags: FUNC_Net, NetServer, NetClient, NetValidate.
constexpr std::uint32_t kFuncNet = 0x40, kFuncNetServer = 0x200000, kFuncNetClient = 0x1000000, kFuncNetValidate = 0x80000000;

// The layout one engine generation uses, planted by the builder and expected back.
struct Generation {
    const char* label;
    bool pool;              // FNamePool, else TNameEntryArray
    bool chunked;
    bool reflectedViewPoint;  // Controller:GetPlayerViewPoint is a UFunction
    bool diagnostics;         // APlayerController::GetPlayerViewPoint formats its NaN diagnostics
    std::size_t itemSize;
    std::size_t itemObject;
    PropertyModel model;
    std::size_t realSize;
    std::size_t super, child, propsSize, functionFlags, functionFunc;
    std::size_t next, name, arrayDim, offset, extra;
    bool compactHeader = false;  // the chunked array's counts follow Objects, with no PreAllocatedObjects
    bool inlineChunks = false;   // UE 4.9: ObjObjects is the chunk table, 16384 object pointers a chunk
    std::size_t fieldClassName = 0;  // UE 5.7: FFieldClass opens with a pointer, its name follows
    bool noDestroyActor = false;     // Actor:K2_DestroyActor is not reflected (Tiny Tina's Wonderlands)
    std::uint8_t nativeMaskHigh = 0;  // ProcessEvent tests FUNC_Native with this bit of the low byte too (Split Fiction: 0x10)
    bool casePreserving = false;      // 4-byte ComparisonId before each pool entry, 12-byte FName (Pinball FX)
};

// UE 4.27 as Deep Rock Galactic's build table records it.
const Generation kUE427{"UE 4.27 FField", true, true, true, false, 0x18, 0, PropertyModel::FField, 4,
                        0x40, 0x50, 0x58, 0xB0, 0xD8, 0x20, 0x28, 0x38, 0x4C, 0x78};
// UE 5.x: 8-byte FFieldVariant, double reals.
const Generation kUE5{"UE 5 FField doubles, view point found by its diagnostics", true, true, false, true, 0x18, 0, PropertyModel::FField, 8,
                      0x40, 0x50, 0x58, 0xB0, 0xD8, 0x18, 0x20, 0x30, 0x44, 0x70};
// UE 5.7 packs the item's flags ahead of its object pointer, and FFieldClass's name behind a pointer.
const Generation kUE57{"UE 5.7 object items with flags first", true, true, false, true, 0x18, 8, PropertyModel::FField, 8,
                       0x40, 0x50, 0x58, 0xB0, 0xD8, 0x18, 0x20, 0x30, 0x44, 0x70, false, false, 8};
const Generation kCompactArray{"object array header without PreAllocatedObjects", true, true, false, true, 0x18, 8,
                                PropertyModel::FField, 8, 0x40, 0x50, 0x58, 0xB0, 0xD8, 0x18, 0x20, 0x30, 0x44, 0x70, true};
// UE 4.2x before FField: properties are UObjects on Children, a fixed array, GNames.
const Generation kUE418{"UE 4.18 UProperty", false, false, true, false, 0x18, 0, PropertyModel::UProperty, 4,
                        0x30, 0x38, 0x40, 0x88, 0xB0, 0x28, kHeaderName, 0x30, 0x44, 0x70};
// Before the diagnostics, with GetPlayerViewPoint not reflected: only the render call names its slot.
const Generation kUE412{"UE 4.12, view point read off the render call", false, false, false, false, 0x18, 0,
                        PropertyModel::UProperty, 4, 0x30, 0x38, 0x40, 0x88, 0xB0, 0x28, kHeaderName, 0x30, 0x50, 0x78};
// UE 4.9 (Ethan Carter Redux): the 4.12 reflection over a table of chunk pointers.
const Generation kUE49{"UE 4.9 inline chunk table", false, false, false, false, 8, 0, PropertyModel::UProperty, 4,
                       0x30, 0x38, 0x40, 0x88, 0xB0, 0x28, kHeaderName, 0x30, 0x50, 0x78, false, true};
// Tiny Tina's Wonderlands: FNamePool names over UProperty reflection, and of the stock
// calibration natives only K2_GetActorLocation and GetActorForwardVector are reflected.
const Generation kWonderlands{"FNamePool over UProperty, K2_DestroyActor not reflected", true, true, false, true, 0x18, 0,
                              PropertyModel::UProperty, 4, 0x30, 0x38, 0x40, 0x88, 0xB0, 0x28, kHeaderName, 0x30, 0x44,
                              0x70, false, false, 0, true};
// Split Fiction (Hazelight's Angelscript UE5): ProcessEvent tests FunctionFlags against 0x410.
const Generation kSplitFiction{"UE 5 with ProcessEvent testing 0x410", true, true, false, true, 0x18, 0, PropertyModel::FField, 8,
                               0x40, 0x50, 0x58, 0xB0, 0xD8, 0x18, 0x20, 0x30, 0x44, 0x70, false, false, 0, false, 0x10};
// Pinball FX (UE 4.27 built with case-preserving names): pool entries open with a
// 4-byte ComparisonId and sit on 4 bytes, an FName is 12 bytes, so UObject grows to
// 0x30 and every UStruct field moves 8 bytes on; FField's fields before its name do not.
const Generation kCasePreserving{"UE 4.27 with case-preserving names", true, true, true, false, 0x18, 0, PropertyModel::FField, 4,
                                 0x48, 0x58, 0x60, 0xB8, 0xE0, 0x20, 0x28, 0x38, 0x4C, 0x78,
                                 false, false, 0, false, 0, true};

class World {
public:
    // `actorDefault` false leaves Default__Actor out, as in a game the backend
    // is loaded into before the engine has created its class defaults.
    // `lateController` gives the game a PlayerController class of its own whose
    // class default the engine makes only at MakeLateController, together with a
    // controller part way through destruction, whose vtable is a base class's
    // with something in code at the GetPlayerViewPoint slot.
    // `natives` is how many of Actor's native functions exist, with Controller's
    // not made yet; -1 makes them all.
    explicit World(const Generation& g, bool actorDefault = true, bool lateController = false, int natives = -1)
        : g_(g), actorDefault_(actorDefault), lateController_(lateController), natives_(natives) {
        BuildNames();
        BuildObjects();
        SealNames();
    }

    // The game's controller class default, the last object, joins the array.
    void MakeLateController() {
        if (!countAt_) throw std::logic_error("this generation's object array has no count to raise");
        arena.Put<std::int32_t>(countAt_, static_cast<std::int32_t>(slots_.size()));
    }

    // The array holds only its first `n` objects.
    void Truncate(std::int32_t n) {
        if (!countAt_) throw std::logic_error("this generation's object array has no count to lower");
        arena.Put<std::int32_t>(countAt_, n);
    }

    Arena arena;
    std::map<std::string, std::uintptr_t> obj;
    std::int32_t padDefaults = 0;  // the slot of the first of the padding's classes, each followed by its class default
    std::size_t viewPointSlot = 0x7A8;
    std::uintptr_t processEvent = 0, playerViewPoint = 0, namesAt = 0, objectsAt = 0;
    std::uintptr_t localPlayerFn = 0, getViewPoint = 0, calcCamera = 0, pastTheEnd = 0;
    std::uintptr_t gameViewPoint = 0, dyingViewPoint = 0;
    std::uintptr_t draw = 0, engineDraw = 0, drawEntry = 0, viewportClientObject = 0, engineClientObject = 0;
    // A name past the first block or chunk, and its index.
    std::uint32_t secondBlockName = 0;
    static constexpr const char* kSecondBlockName = "SecondBlockName";
    static constexpr std::uint8_t kPlayerController = 0x30;
    static constexpr std::int32_t kViewportClient = 0x50;
    static constexpr std::int32_t kBlendWeight = 0x40, kPostProcess = 0x50;  // in MinimalViewInfo

    std::uint32_t NameId(const std::string& s) { return Name(s); }

private:
    // ---- names ----
    std::uint32_t Name(const std::string& s) {
        if (auto it = nameIds_.find(s); it != nameIds_.end()) return it->second;
        std::uint32_t id;
        if (g_.pool) {
            id = static_cast<std::uint32_t>(poolCursor_ / Stride());
            poolCursor_ += PoolEntry(block0_ + poolCursor_, s, id);
        } else {
            id = static_cast<std::uint32_t>(nameIds_.size());
            const std::uintptr_t entry = arena.Heap(0x20 + s.size());
            arena.Put<std::uint32_t>(entry + 8, id << 1);
            arena.PutBytes(entry + 0x10, std::vector<std::uint8_t>(s.begin(), s.end()));
            arena.Put<std::uint64_t>(chunk0_ + id * 8ull, entry);
        }
        nameIds_[s] = id;
        return id;
    }

    // The pool's entries on 2 bytes, or 4 with case-preserving names.
    std::size_t Stride() const { return g_.casePreserving ? 4 : 2; }

    // A pool entry of `s` at `at`, and the bytes it takes.
    std::size_t PoolEntry(std::uintptr_t at, const std::string& s, std::uint32_t id) {
        const std::size_t prefix = g_.casePreserving ? 4 : 0;
        if (prefix) arena.Put<std::uint32_t>(at, id);
        arena.Put<std::uint16_t>(at + prefix, static_cast<std::uint16_t>(s.size() << (g_.casePreserving ? 1 : 6)));
        arena.PutBytes(at + prefix + 2, std::vector<std::uint8_t>(s.begin(), s.end()));
        return (prefix + 2 + s.size() + Stride() - 1) / Stride() * Stride();
    }

    // Block 0 filled to within one longest name of its 65536 strides, as the
    // engine leaves it when it begins block 1, whose first name is planted.
    // The table's first chunk filled to its 16384 entries and the second begun.
    void SealNames() {
        if (g_.pool) {
            const std::size_t end = Stride() << 16;
            while (end - poolCursor_ > 1200) poolCursor_ += PoolEntry(block0_ + poolCursor_, std::string(1000, 'p'), 0);
            secondBlockName = 1u << 16;
            PoolEntry(block1_, kSecondBlockName, secondBlockName);
            return;
        }
        const auto entry = [&](const std::string& s, std::uint32_t id) {
            const std::uintptr_t e = arena.Heap(0x20 + s.size());
            arena.Put<std::uint32_t>(e + 8, id << 1);
            arena.PutBytes(e + 0x10, std::vector<std::uint8_t>(s.begin(), s.end()));
            return e;
        };
        arena.Put<std::uint64_t>(chunk0_ + 16383 * 8ull, entry("LastOfChunk0", 16383));
        const std::uintptr_t chunk1 = arena.Heap(16384 * 8);
        arena.Put<std::uint64_t>(namesAt + 8, chunk1);
        secondBlockName = 16384;
        arena.Put<std::uint64_t>(chunk1, entry(kSecondBlockName, secondBlockName));
    }

    void BuildNames() {
        if (g_.pool) {
            // A stray copy of the block-0 pointer comes first in data, followed by
            // a non-pointer; the pool proper has two blocks.
            block0_ = arena.Heap(Stride() << 16);
            const std::uintptr_t block1 = block1_ = arena.Heap(0x100);
            const std::uintptr_t stray = arena.Data(0x10);
            arena.Put<std::uint64_t>(stray, block0_);
            arena.Put<std::uint64_t>(stray + 8, 7);
            const std::uintptr_t pool = arena.Data(0x10 + 8 * 8);
            namesAt = pool + 0x10;
            arena.Put<std::uint64_t>(namesAt, block0_);
            arena.Put<std::uint64_t>(namesAt + 8, block1);
        } else {
            chunk0_ = arena.Heap(16384 * 8);
            const std::uintptr_t table = arena.Heap(128 * 8 + 8);
            arena.Put<std::uint64_t>(table, chunk0_);
            const std::uintptr_t global = arena.Data(8);
            arena.Put<std::uint64_t>(global, table);
            namesAt = table;
        }
        Name("None");
        Name("ByteProperty");
    }

    // ---- objects ----
    std::uintptr_t NewObject(const std::string& name, std::uintptr_t cls, std::uintptr_t outer, std::size_t size = 0x200) {
        const std::uintptr_t o = arena.Heap(size);
        const auto index = static_cast<std::int32_t>(slots_.size());
        arena.Put<std::int32_t>(o + kUObjectIndex, index);
        arena.Put<std::uint64_t>(o + kHeaderClass, cls);
        arena.Put<std::uint32_t>(o + kHeaderName, Name(name));
        // Every class default, named Default__ and its class's name, is an archetype too; its
        // default subobjects are archetypes only.
        if (name.rfind("Default__", 0) == 0 && cls && arena.Or0<std::uint32_t>(cls + kHeaderName) == Name(name.substr(9)))
            arena.Put<std::uint32_t>(o + kHeaderFlags, kPublic | kClassDefault | kArchetype);
        else if (outer && arena.Or0<std::uint32_t>(outer + kHeaderFlags) & kClassDefault)
            arena.Put<std::uint32_t>(o + kHeaderFlags, kPublic | kArchetype);
        arena.Put<std::uint64_t>(o + (g_.casePreserving ? 0x28 : 0x20), outer);
        slots_.push_back(o);
        return o;
    }

    std::uintptr_t FieldClass(const std::string& type) {
        if (auto it = fieldClasses_.find(type); it != fieldClasses_.end()) return it->second;
        const std::uintptr_t fc = arena.Heap(0x40);
        if (g_.fieldClassName) arena.Put<std::uint64_t>(fc, Arena::kBase + 0x100);
        arena.Put<std::uint32_t>(fc + g_.fieldClassName, Name(type));
        return fieldClasses_[type] = fc;
    }

    // One property, linked after `prev` (or as the struct's first).
    std::uintptr_t Property(std::uintptr_t owner, std::uintptr_t prev, const std::string& name,
                            const std::string& type, std::int32_t offset, std::int32_t size,
                            std::uintptr_t extra = 0) {
        std::uintptr_t p;
        if (g_.model == PropertyModel::FField) {
            p = arena.Heap(0x100);
            arena.Put<std::uint64_t>(p + 8, FieldClass(type));
            arena.Put<std::uint32_t>(p + g_.name, Name(name));
            arena.Put<std::uint32_t>(p + g_.name + (g_.casePreserving ? 12 : 8), 1);  // FlagsPrivate = RF_Public
        } else {
            p = NewObject(name, obj.at(type), owner, 0x100);
        }
        arena.Put<std::int32_t>(p + g_.arrayDim, 1);
        arena.Put<std::int32_t>(p + g_.arrayDim + 4, size);
        arena.Put<std::int32_t>(p + g_.offset, offset);
        if (extra) arena.Put<std::uint64_t>(p + g_.extra, extra);
        if (prev) arena.Put<std::uint64_t>(prev + g_.next, p);
        else arena.Put<std::uint64_t>(owner + g_.child, p);
        return p;
    }

    void Reals(std::uintptr_t s, std::initializer_list<const char*> names) {
        const auto e = static_cast<std::int32_t>(g_.realSize);
        const char* type = g_.realSize == 8 ? "DoubleProperty" : "FloatProperty";
        std::uintptr_t prev = 0;
        std::int32_t at = 0;
        for (const char* n : names) {
            prev = Property(s, prev, n, type, at, e);
            at += e;
        }
        arena.Put<std::int32_t>(s + g_.propsSize, at);
    }

    std::uintptr_t Vtable(std::initializer_list<std::uintptr_t> fns) {
        const std::uintptr_t vt = arena.Data(fns.size() * 8 + 8);
        std::size_t i = 0;
        for (std::uintptr_t f : fns) arena.Put<std::uint64_t>(vt + 8 * i++, f);
        return vt;
    }

    std::vector<std::uint8_t> Ret() { return {0xC3}; }

    // FBoolProperty's FieldSize, ByteOffset, ByteMask and FieldMask for a one-byte field.
    static std::uintptr_t BoolBits(std::uint8_t mask) {
        return 1u | (static_cast<std::uintptr_t>(mask) << 16) | (static_cast<std::uintptr_t>(mask) << 24);
    }

    void BuildObjects() {
        const std::uintptr_t core = NewObject("/Script/CoreUObject", 0, 0);
        const std::uintptr_t engine = NewObject("/Script/Engine", 0, 0);
        const std::uintptr_t cls = NewObject("Class", 0, core);
        arena.Put<std::uint64_t>(cls + kHeaderClass, cls);
        const std::uintptr_t package = NewObject("Package", cls, core);
        arena.Put<std::uint64_t>(core + kHeaderClass, package);
        arena.Put<std::uint64_t>(engine + kHeaderClass, package);
        const std::uintptr_t scriptStruct = NewObject("ScriptStruct", cls, core);
        const std::uintptr_t function = NewObject("Function", cls, core);
        obj["Class"] = cls;

        const auto Cls = [&](const char* name, std::uintptr_t pkg, std::uintptr_t super) {
            const std::uintptr_t c = NewObject(name, cls, pkg);
            arena.Put<std::uint32_t>(c + kHeaderFlags, kPublic | kStandalone);
            arena.Put<std::uint64_t>(c + g_.super, super);
            return obj[name] = c;
        };
        const std::uintptr_t object = Cls("Object", core, 0);
        const std::uintptr_t actor = Cls("Actor", engine, object);
        const std::uintptr_t controller = Cls("Controller", engine, actor);
        const std::uintptr_t playerController = Cls("PlayerController", engine, controller);
        const std::uintptr_t player = Cls("Player", engine, object);
        const std::uintptr_t localPlayer = Cls("LocalPlayer", engine, player);
        if (g_.model == PropertyModel::UProperty)
            for (const char* t : {"FloatProperty", "DoubleProperty", "StructProperty", "BoolProperty", "IntProperty",
                                  "ObjectProperty", "ArrayProperty", "Int8Property", "UInt16Property", "UInt32Property", "ByteProperty"})
                Cls(t, core, 0);

        const auto Struct = [&](const char* name, std::uintptr_t pkg) { return obj[name] = NewObject(name, scriptStruct, pkg); };
        Reals(Struct("Vector", core), {"X", "Y", "Z"});
        Reals(Struct("Rotator", core), {"Pitch", "Yaw", "Roll"});
        Reals(Struct("Quat", core), {"X", "Y", "Z", "W"});
        const auto e = static_cast<std::int32_t>(g_.realSize);
        const std::uintptr_t transform = Struct("Transform", core);
        std::uintptr_t p = Property(transform, 0, "Rotation", "StructProperty", 0, 4 * e, obj["Quat"]);
        p = Property(transform, p, "Translation", "StructProperty", 4 * e, 3 * e, obj["Vector"]);
        Property(transform, p, "Scale3D", "StructProperty", 7 * e, 3 * e, obj["Vector"]);
        const std::uintptr_t view = Struct("MinimalViewInfo", engine);
        p = Property(view, 0, "Location", "StructProperty", 0, 3 * e, obj["Vector"]);
        p = Property(view, p, "Rotation", "StructProperty", 3 * e, 3 * e, obj["Rotator"]);
        p = Property(view, p, "FOV", "FloatProperty", 6 * e, 4);
        p = Property(view, p, "PostProcessBlendWeight", "FloatProperty", kBlendWeight, 4);
        const std::uintptr_t settings = Struct("PostProcessSettings", engine);
        Property(view, p, "PostProcessSettings", "StructProperty", kPostProcess, 0x20, settings);
        p = 0;
        std::int32_t n = 0;
        for (const char* name : {"VignetteIntensity", "SceneFringeIntensity", "LensFlareIntensity", "MotionBlurAmount"}) {
            p = Property(settings, p, std::string("bOverride_") + name, "BoolProperty", 0, 1, BoolBits(static_cast<std::uint8_t>(1 << n)));
            p = Property(settings, p, name, "FloatProperty", 4 + 4 * n++, 4);
        }
        // Of each sort a view's settings come in.
        const std::uintptr_t looks = Struct("ViewsLook", engine);
        p = 0;
        n = 0;
        for (const char* name : {"AutoExposureBias", "AutoExposureMethod", "ColorSaturation", "bLit", "ColorGradingLUT", "ColorGradingIntensity", "BloomDirtMask", "ScreenPercentage"})
            p = Property(looks, p, std::string("bOverride_") + name, "BoolProperty", 0, 1, BoolBits(static_cast<std::uint8_t>(1 << n++)));
        p = Property(looks, p, "AutoExposureBias", "FloatProperty", 0x04, 4);
        p = Property(looks, p, "AutoExposureMethod", "ByteProperty", 0x08, 1);
        p = Property(looks, p, "bLit", "BoolProperty", 0x09, 1, BoolBits(4));
        p = Property(looks, p, "ColorSaturation", "StructProperty", 0x10, 4 * e, obj["Quat"]);
        p = Property(looks, p, "ColorGradingIntensity", "FloatProperty", 0x0C, 4);
        p = Property(looks, p, "ColorGradingLUT", "ObjectProperty", 0x30, 8);
        p = Property(looks, p, "BloomDirtMask", "ObjectProperty", 0x38, 8);
        p = Property(looks, p, "ScreenPercentage", "FloatProperty", 0x40, 4);
        p = Property(looks, p, "Unswitched", "FloatProperty", 0x44, 4);
        Property(looks, p, "WeightedBlendables", "StructProperty", 0x48, 16);
        Property(player, 0, "PlayerController", "ObjectProperty", kPlayerController, 8);

        // Two enums, one plain and one scoped, each with its Names at 0x40
        // after a CppType string that is an array too.
        const std::uintptr_t enumCls = NewObject("Enum", cls, core);
        const auto Enum = [&](const char* name, std::initializer_list<std::pair<const char*, std::int64_t>> entries) {
            const std::uintptr_t en = obj[name] = NewObject(name, enumCls, engine);
            const std::uintptr_t cppType = arena.Heap(0x200);  // 8 wide chars, in a buffer no Names stride reads past
            arena.Put<std::uint64_t>(en + 0x30, cppType);
            arena.Put<std::int32_t>(en + 0x38, 8);
            arena.Put<std::int32_t>(en + 0x3C, 8);
            const std::size_t fname = g_.casePreserving ? 12 : 8;
            const std::size_t stride = ((fname + 7) & ~std::size_t{7}) + 8;
            const std::uintptr_t names = arena.Heap(entries.size() * stride);
            std::size_t i = 0;
            for (const auto& [entry, value] : entries) {
                arena.Put<std::uint32_t>(names + i * stride, Name(entry));
                if (g_.casePreserving) arena.Put<std::uint32_t>(names + i * stride + 4, Name(entry));
                arena.Put<std::int64_t>(names + i * stride + stride - 8, value);
                ++i;
            }
            arena.Put<std::uint64_t>(en + 0x40, names);
            arena.Put<std::int32_t>(en + 0x48, static_cast<std::int32_t>(entries.size()));
            arena.Put<std::int32_t>(en + 0x4C, static_cast<std::int32_t>(entries.size()));
        };
        Enum("EPhysBodyOp", {{"PBO_None", 0}, {"PBO_Term", 1}, {"PBO_MAX", 2}});
        Enum("ESlateVisibility", {{"ESlateVisibility::Visible", 0},
                                  {"ESlateVisibility::Collapsed", 1},
                                  {"ESlateVisibility::ESlateVisibility_MAX", 5}});

        p = Property(localPlayer, 0, "ViewportClient", "ObjectProperty", kViewportClient, 8);
        Property(localPlayer, p, "AspectRatioAxisConstraint", "ByteProperty", kViewportClient + 8 + 7 * e, 1);

        // A game's own classes and instances, for the profile path reader.
        const std::uintptr_t game = NewObject("/Script/TestGame", package, 0);
        const std::uintptr_t aim = Struct("TestAim", game);
        Property(aim, 0, "Zoom", "FloatProperty", 4, 4);
        // A game's engine object and the user settings it keeps. The older one's have no frame limit.
        const std::uintptr_t userSettings = Cls("GameUserSettings", engine, object);
        p = Property(userSettings, 0, "bUseVSync", "BoolProperty", 0x28, 1, BoolBits(0x02));
        if (g_.pool) Property(userSettings, p, "FrameRateLimit", "FloatProperty", 0x2C, 4);
        Property(Cls("Engine", engine, object), 0, "GameUserSettings", "ObjectProperty", 0x48, 8);
        obj["userSettings"] = NewObject("TestSettings_0", Cls("TestSettings", game, userSettings), game, 0x100);
        obj["gameEngine"] = NewObject("TestEngine_0", Cls("TestEngine", game, obj["Engine"]), game, 0x100);
        const std::uintptr_t weaponCls = Cls("TestWeapon", game, actor);
        Property(weaponCls, 0, "bAiming", "BoolProperty", 0x300, 1, BoolBits(0x01));
        const std::uintptr_t pawnCls = Cls("TestPawn", game, actor);
        p = Property(pawnCls, 0, "bIsDead", "BoolProperty", 0x300, 1, BoolBits(0x04));
        p = Property(pawnCls, p, "Health", "IntProperty", 0x304, 4);
        p = Property(pawnCls, p, "Weapon", "ObjectProperty", 0x308, 8);
        p = Property(pawnCls, p, "Aim", "StructProperty", 0x310, 8, aim);
        p = Property(pawnCls, p, "Players", "ArrayProperty", 0x320, 16);
        p = Property(pawnCls, p, "Tilt", "Int8Property", 0x330, 1);
        p = Property(pawnCls, p, "Ammo16", "UInt16Property", 0x332, 2);
        Property(pawnCls, p, "Ammo32", "UInt32Property", 0x334, 4);
        // bool GetState(bool& Playing): ReturnValue at 0, the out parameter at 1.
        const std::uintptr_t getState = NewObject("GetState", function, pawnCls);
        p = Property(getState, 0, "Playing", "BoolProperty", 1, 1, BoolBits(0x01));
        Property(getState, p, "ReturnValue", "BoolProperty", 0, 1, BoolBits(0x01));
        arena.Put<std::int32_t>(getState + g_.propsSize, 2);
        obj["weapon"] = NewObject("TestWeapon_0", weaponCls, game, 0x400);
        obj["pawn"] = NewObject("TestPawn_0", pawnCls, game, 0x400);
        arena.Put<std::uint8_t>(obj["pawn"] + 0x300, 0x04);
        arena.Put<std::int32_t>(obj["pawn"] + 0x304, 75);
        arena.Put<std::uint64_t>(obj["pawn"] + 0x308, obj["weapon"]);
        arena.Put<float>(obj["pawn"] + 0x314, 2.5f);
        arena.Put<std::int32_t>(obj["pawn"] + 0x328, 3);
        arena.Put<std::int8_t>(obj["pawn"] + 0x330, -1);
        arena.Put<std::uint16_t>(obj["pawn"] + 0x332, 40000);
        arena.Put<std::uint32_t>(obj["pawn"] + 0x334, 0x80000000u);
        // An input component the pawn owns, with its class default object ahead
        // of it in the array (outered to the pawn too, to prove it is skipped).
        const std::uintptr_t inputCls = Cls("TestInput", game, object);
        Property(inputCls, 0, "Mode", "IntProperty", 0x40, 4);
        const std::uintptr_t inputDefault = NewObject("Default__TestInput", inputCls, obj["pawn"], 0x100);
        arena.Put<std::int32_t>(inputDefault + 0x40, 9);
        obj["input"] = NewObject("TestInput_0", inputCls, obj["pawn"], 0x100);
        arena.Put<std::int32_t>(obj["input"] + 0x40, 1);

        // Native callables: FUNC_Native | FUNC_BlueprintCallable, Func into code.
        const std::uint8_t slot[4] = {static_cast<std::uint8_t>(viewPointSlot), static_cast<std::uint8_t>(viewPointSlot >> 8), 0, 0};
        // The virtual call through `slot`, with an earlier unrelated virtual call first.
        const std::uintptr_t thunk = arena.Function({0x48, 0x8B, 0x01,                                // mov rax, [rcx]
                                                     0xFF, 0x90, 0x40, 0x01, 0, 0,                    // call [rax+0x140]
                                                     0x48, 0x8B, 0x01,                                // mov rax, [rcx]
                                                     0xFF, 0x90, slot[0], slot[1], slot[2], slot[3],  // call [rax+slot]
                                                     0xC3});                                          // ret
        const auto Native = [&](const char* name, std::uintptr_t owner, std::uintptr_t func) {
            const std::uintptr_t f = NewObject(name, function, owner);
            arena.Put<std::uint32_t>(f + g_.functionFlags, 0x04020401u);
            arena.Put<std::uint64_t>(f + g_.functionFunc, func);
            return f;
        };
        int actorNatives = 0;
        const auto ActorNative = [&](const char* name) {
            if (natives_ < 0 || actorNatives++ < natives_) Native(name, actor, arena.Function(Ret()));
        };
        if (natives_ < 0 && g_.reflectedViewPoint) Native("GetPlayerViewPoint", controller, thunk);
        ActorNative("K2_GetActorLocation");
        if (!g_.noDestroyActor) ActorNative("K2_DestroyActor");
        ActorNative("GetActorForwardVector");
        ActorNative("K2_GetActorRotation");
        // The natives between the screen and the world. The thunk of each calls what reads its parameters, then its own.
        if (natives_ < 0) {
            obj["readsParameters"] = arena.Function(Ret());
            const auto Crossing = [&](const char* name, std::uintptr_t owner) {
                const std::uintptr_t own = arena.Function(Ret());
                std::vector<std::uint8_t> body{0xE8, 0, 0, 0, 0, 0xE8, 0, 0, 0, 0, 0xC3};
                const std::uintptr_t at = arena.Function(body);
                arena.Put<std::int32_t>(at + 1, static_cast<std::int32_t>(obj["readsParameters"] - (at + 5)));
                arena.Put<std::int32_t>(at + 6, static_cast<std::int32_t>(own - (at + 10)));
                Native(name, owner, at);
                obj[name] = own;
            };
            Crossing("DeprojectScreenPositionToWorld", playerController);
            Crossing("ProjectWorldLocationToScreen", playerController);
            Crossing("ProjectWorldLocationToWidgetPosition", Cls("WidgetLayoutLibrary", NewObject("/Script/UMG", package, 0), object));
        }
        // PlayerController's functions and Actor's Blueprint event with
        // function flags of each kind: two remote server functions, a remote
        // client one, a remote client one not named Client..., local ones
        // named Server... and Client..., and a local getter.
        for (const auto& [name, flags] : std::initializer_list<std::pair<const char*, std::uint32_t>>{
                 {"ServerUpdateCamera", 0x80220c40u},
                 {"ServerExecRPC", 0x80220cc0u},
                 {"ServerExec", 0x00020601u},
                 {"ClientSetHUD", 0x05020cc0u},
                 {"OnServerStartedVisualLogger", 0x01020cc0u},
                 {"ClientTravel", 0x00820401u},
                 {"GetHUD", 0x54020401u}})
            arena.Put<std::uint32_t>(NewObject(name, function, playerController) + g_.functionFlags, flags);
        arena.Put<std::uint32_t>(NewObject("ReceiveBeginPlay", function, actor) + g_.functionFlags, 0x08080800u);

        // UObject vtable: filler, ProcessEvent (tests FunctionFlags & FUNC_Native), filler.
        const auto f = static_cast<std::uint32_t>(g_.functionFlags);
        // The cmp's displacement is patched once the array exists.
        processEvent = arena.Function({0x41, 0xF7, 0x86, static_cast<std::uint8_t>(f), static_cast<std::uint8_t>(f >> 8), 0, 0,
                                       g_.nativeMaskHigh, 0x04, 0x00, 0x00,  // test dword [r14+FunctionFlags], 0x400
                                       0x3B, 0x05, 0, 0, 0, 0,               // cmp eax, [rip+NumElements]
                                       0xC3});                               // ret
        // A decoy: another overridden virtual testing FUNC_Native, with no object array lookup.
        const std::uintptr_t decoy = arena.Function({0xF7, 0x81, static_cast<std::uint8_t>(f), static_cast<std::uint8_t>(f >> 8), 0, 0,
                                                     0x00, 0x04, 0x00, 0x00,  // test dword [rcx+FunctionFlags], 0x400
                                                     0xC3});                  // ret
        const std::uintptr_t actorProcessEvent = arena.Function(Ret());
        const std::uintptr_t filler = arena.Function(Ret());
        const std::uintptr_t actorDecoy = arena.Function(Ret());
        // Past the end of UObject's vtable sits the next class's (no RTTI marks
        // the boundary): a function there that looks just like ProcessEvent.
        pastTheEnd = arena.Function({0x41, 0xF7, 0x86, static_cast<std::uint8_t>(f), static_cast<std::uint8_t>(f >> 8), 0, 0,
                                     0x00, 0x04, 0x00, 0x00,  // test dword [r14+FunctionFlags], 0x400
                                     0x3B, 0x05, 0, 0, 0, 0,  // cmp eax, [rip+NumElements]
                                     0xC3});                  // ret
        localPlayerFn = arena.Function(Ret());
        // The shape the finder takes for ULocalPlayer::GetViewPoint, not virtual:
        // a virtual call on PlayerController with an unrelated R8 first, then
        // the one handing it the rotation.
        const auto rotationAt = static_cast<std::uint8_t>(3 * g_.realSize);
        getViewPoint = arena.Function({0x48, 0x8B, 0x4E, kPlayerController,  // mov rcx, [rsi+PlayerController]
                                       0x48, 0x8B, 0x01,                     // mov rax, [rcx]
                                       0x4C, 0x8D, 0x43, 0x10,               // lea r8, [rbx+0x10]
                                       0xFF, 0x90, 0x00, 0x01, 0x00, 0x00,   // call [rax+0x100]
                                       0x48, 0x8B, 0x4E, kPlayerController,  // mov rcx, [rsi+PlayerController]
                                       0x48, 0x8B, 0x01,                     // mov rax, [rcx]
                                       0x4C, 0x8D, 0x43, rotationAt,         // lea r8, [rbx+Rotation]
                                       0x48, 0x8B, 0xD3,                     // mov rdx, rbx
                                       0xFF, 0x90, static_cast<std::uint8_t>(viewPointSlot),
                                       static_cast<std::uint8_t>(viewPointSlot >> 8), 0x00, 0x00,  // call [rax+slot]
                                       0xC3});                                                     // ret
        const std::uintptr_t objectVt = Vtable({filler, decoy, processEvent, filler, pastTheEnd});
        const std::uintptr_t actorVt = Vtable({filler, actorDecoy, actorProcessEvent, filler, filler});
        const std::uintptr_t classVt = Vtable({filler, decoy, processEvent, filler, filler});
        // The shape the finder takes for AActor::CalcCamera, in the vtable laid
        // out straight after LocalPlayer's.
        const std::size_t eyesSlot = viewPointSlot - 0x10;
        calcCamera = arena.Function({0x4C, 0x8D, 0x47, rotationAt,  // lea r8, [rdi+Rotation]
                                     0x48, 0x8B, 0xD7,              // mov rdx, rdi
                                     0x48, 0x8B, 0xCB,              // mov rcx, rbx
                                     0xFF, 0x90, static_cast<std::uint8_t>(eyesSlot),
                                     static_cast<std::uint8_t>(eyesSlot >> 8), 0x00, 0x00,  // call [rax+GetActorEyesViewPoint]
                                     0xC3});                                                // ret
        const std::uintptr_t localPlayerVt =
            Vtable({filler, decoy, processEvent, filler, localPlayerFn, calcCamera, filler, calcCamera});
        arena.Put<std::uint64_t>(object, classVt);
        const auto Cdo = [&](const char* name, std::uintptr_t c, std::uintptr_t pkg, std::uintptr_t vt) {
            const std::uintptr_t o = NewObject(name, c, pkg);
            arena.Put<std::uint64_t>(o, vt);
            return o;
        };
        Cdo("Default__Object", object, core, objectVt);
        if (actorDefault_) Cdo("Default__Actor", actor, engine, actorVt);

        // Controller and PlayerController vtables, wide enough to reach the slot.
        const std::size_t entries = viewPointSlot / 8 + 1;
        const std::uintptr_t controllerVt = arena.Data(entries * 8 + 8);
        const std::uintptr_t playerVt = arena.Data(entries * 8 + 8);
        const std::uintptr_t controllerViewPoint = arena.Function(Ret());
        if (!g_.diagnostics) {
            playerViewPoint = arena.Function(Ret());
        } else {
            const std::uintptr_t loc = arena.Wide("APlayerController::GetPlayerViewPoint: out_Location, ViewTarget=%s");
            const std::uintptr_t rot = arena.Wide("APlayerController::GetPlayerViewPoint: out_Rotation, ViewTarget=%s");
            playerViewPoint = arena.Function({0x48, 0x8D, 0x15, 0, 0, 0, 0,  // lea rdx, [rip+out_Location diag]
                                              0x4C, 0x8D, 0x05, 0, 0, 0, 0,  // lea r8, [rip+out_Rotation diag]
                                              0xC3});                        // ret
            arena.Put<std::int32_t>(playerViewPoint + 3, static_cast<std::int32_t>(loc - (playerViewPoint + 7)));
            arena.Put<std::int32_t>(playerViewPoint + 10, static_cast<std::int32_t>(rot - (playerViewPoint + 14)));
            // Another function loads only one of them.
            const std::uintptr_t other = arena.Function({0x48, 0x8D, 0x15, 0, 0, 0, 0,  // lea rdx, [rip+out_Location diag]
                                                         0xC3});                        // ret
            arena.Put<std::int32_t>(other + 3, static_cast<std::int32_t>(loc - (other + 7)));
        }
        for (std::size_t i = 0; i < entries; ++i) {
            arena.Put<std::uint64_t>(controllerVt + i * 8, filler);
            arena.Put<std::uint64_t>(playerVt + i * 8, filler);
        }
        arena.Put<std::uint64_t>(controllerVt + viewPointSlot, controllerViewPoint);
        arena.Put<std::uint64_t>(playerVt + viewPointSlot, playerViewPoint);
        Cdo("Default__Controller", controller, engine, controllerVt);
        Cdo("Default__PlayerController", playerController, engine, playerVt);

        Cdo("Default__LocalPlayer", localPlayer, engine, localPlayerVt);
        Cdo("Default__Pawn", Cls("Pawn", engine, actor), engine, localPlayerVt + 5 * 8);
        // A class whose vtable is LocalPlayer's, with Pawn's after it, and whose parent's is longer than its own.
        const std::uintptr_t systemBase = Cls("TestSystemBase", engine, object);
        Cdo("Default__TestSystemBase", systemBase, engine, Vtable({filler, decoy, processEvent, filler, filler, filler, filler}));
        Cdo("Default__TestSystem", Cls("TestSystem", engine, systemBase), engine, localPlayerVt);

        // The game's viewport client, a subclass that overrides Draw: UObject's
        // vtable first, then past UObject's fields (+0x28) a data pointer into
        // the image, which is no vtable, and at +0x30 its FViewportClient
        // base's vtable, which holds Draw. The engine class's default holds the
        // engine's Draw there, which no live object runs.
        const std::uintptr_t viewportClient = Cls("GameViewportClient", engine, object);
        const std::uintptr_t gameClient = Cls("TestViewportClient", game, viewportClient);
        engineDraw = arena.Function(Ret());
        draw = arena.Function(Ret());
        const std::uintptr_t clientVt = Vtable({filler, decoy, processEvent, filler});
        const std::uintptr_t engineBaseVt = Vtable({filler, filler, filler, engineDraw, filler});
        const std::uintptr_t baseVt = Vtable({filler, filler, filler, draw, filler});
        engineClientObject = Cdo("Default__GameViewportClient", viewportClient, engine, clientVt);
        arena.Put<std::uint64_t>(engineClientObject + 0x30, engineBaseVt);
        viewportClientObject = Cdo("TestViewportClient_0", gameClient, game, clientVt);
        arena.Put<std::uint64_t>(viewportClientObject + 0x28, arena.Data(8));
        arena.Put<std::uint64_t>(viewportClientObject + 0x30, baseVt);
        drawEntry = baseVt + 3 * 8;
        const std::uintptr_t gameController = lateController_ ? Cls("TestPlayerController", game, playerController) : 0;

        // Pad the array past the minimum discovery accepts, then with class
        // defaults enough to read the flags off.
        while (slots_.size() < 0x500) NewObject("Pad" + std::to_string(slots_.size()), object, core, 0x40);
        padDefaults = static_cast<std::int32_t>(slots_.size());
        for (int i = 0; i < 40; ++i) {
            const std::string pad = "PadClass" + std::to_string(i);
            NewObject("Default__" + pad, Cls(pad.c_str(), core, object), core, 0x40);
        }
        NewObject("PadComponent", object, slots_.back(), 0x40);
        if (lateController_) {
            const std::uintptr_t gameVt = arena.Data(entries * 8 + 8);
            for (std::size_t i = 0; i < entries; ++i) arena.Put<std::uint64_t>(gameVt + i * 8, filler);
            gameViewPoint = arena.Function(Ret());
            arena.Put<std::uint64_t>(gameVt + viewPointSlot, gameViewPoint);
            const std::uintptr_t dyingVt = arena.Data(entries * 8 + 8);
            for (std::size_t i = 0; i < entries; ++i) arena.Put<std::uint64_t>(dyingVt + i * 8, filler);
            dyingViewPoint = arena.Function(Ret());
            arena.Put<std::uint64_t>(dyingVt + viewPointSlot, dyingViewPoint);
            Cdo("TestPlayerController_0", gameController, game, dyingVt);
            Cdo("Default__TestPlayerController", gameController, game, gameVt);
        }
        BuildArray();
        if (lateController_) {
            if (!countAt_) throw std::logic_error("this generation's object array has no count to lower");
            arena.Put<std::int32_t>(countAt_, static_cast<std::int32_t>(slots_.size() - 2));
        }
        for (std::uintptr_t fn : {processEvent, pastTheEnd}) {
            const std::uintptr_t disp = fn + 13;
            arena.Put<std::int32_t>(disp, static_cast<std::int32_t>(objectsAt + (g_.inlineChunks ? kInlineCounts : g_.chunked ? (g_.compactHeader ? 0x08 : 0x14) : 0x0C) - (disp + 4)));
        }
    }

    void BuildArray() {
        // An inline table's first chunk is a whole one: the slots past the
        // objects are read as free.
        const std::uintptr_t items = arena.Heap((g_.inlineChunks ? 16384 : slots_.size()) * g_.itemSize);
        for (std::size_t i = 0; i < slots_.size(); ++i) {
            if (g_.itemObject) arena.Put<std::uint64_t>(items + i * g_.itemSize, 0x8000000000000001ull);
            arena.Put<std::uint64_t>(items + i * g_.itemSize + g_.itemObject, slots_[i]);
        }
        const auto num = static_cast<std::int32_t>(slots_.size());
        if (g_.inlineChunks) {
            // Two chunks of 16384 in a 512-entry table, the second a quarter full.
            const std::uintptr_t chunk1 = arena.Heap(16384 * 8);
            objectsAt = arena.Data(kInlineCounts + 8);
            arena.Put<std::uint64_t>(objectsAt, items);
            arena.Put<std::uint64_t>(objectsAt + 8, chunk1);
            arena.Put<std::int32_t>(objectsAt + kInlineCounts, 16384 + 4096);
            arena.Put<std::int32_t>(objectsAt + kInlineCounts + 4, 2);
        } else if (g_.chunked) {
            const std::uintptr_t chunks = arena.Heap(8);
            arena.Put<std::uint64_t>(chunks, items);
            const std::uintptr_t a = arena.Data(0x40);
            objectsAt = a + 0x10;
            arena.Put<std::uint64_t>(objectsAt, chunks);
            const std::size_t numAt = g_.compactHeader ? 0x08 : 0x14;
            arena.Put<std::int32_t>(objectsAt + (g_.compactHeader ? 0x0C : 0x10), num + 100);
            arena.Put<std::int32_t>(objectsAt + numAt, num);
            countAt_ = objectsAt + numAt;
            arena.Put<std::int32_t>(objectsAt + (g_.compactHeader ? 0x14 : 0x18), 4);
            arena.Put<std::int32_t>(objectsAt + (g_.compactHeader ? 0x10 : 0x1C), 1);
        } else {
            const std::uintptr_t a = arena.Data(0x40);
            objectsAt = a + 0x10;
            arena.Put<std::uint64_t>(objectsAt, items);
            arena.Put<std::int32_t>(objectsAt + 8, num + 100);
            arena.Put<std::int32_t>(objectsAt + 12, num);
            countAt_ = objectsAt + 12;
        }
    }

    static constexpr std::size_t kInlineCounts = 512 * 8;
    const Generation& g_;
    const bool actorDefault_;
    const bool lateController_;
    const int natives_;
    std::uintptr_t countAt_ = 0;
    std::map<std::string, std::uint32_t> nameIds_;
    std::map<std::string, std::uintptr_t> fieldClasses_;
    std::vector<std::uintptr_t> slots_;
    std::uintptr_t block0_ = 0, block1_ = 0, chunk0_ = 0;
    std::size_t poolCursor_ = 0;
};

void TestGeneration(const Generation& g) {
    std::printf("-- %s\n", g.label);
    World w(g);
    const DiscoveryResult r = Discover(w.arena, w.arena.module, w.arena);
    if (!r.found) std::printf("   stopped at %s: %s\n", StageName(r.reached), r.why.c_str());
    CHECK(r.found.has_value());
    if (!r.found) return;
    const Discovery& d = *r.found;
    CHECK(d.objects.names.kind == (g.pool ? NameTableKind::Pool : NameTableKind::Array));
    CHECK_EQ(d.objects.names.blocks, w.namesAt);
    if (g.pool) CHECK_EQ(d.objects.names.blockShift, 16);
    else CHECK_EQ(d.objects.names.chunkEntries, std::uint32_t{16384});
    CHECK(NameString(w.arena, d.objects.names, w.secondBlockName) == World::kSecondBlockName);
    CHECK_EQ(d.objects.array.objects, w.objectsAt);
    CHECK_EQ(d.objects.array.chunked, g.chunked);
    CHECK_EQ(d.objects.array.itemSize, g.itemSize);
    CHECK_EQ(d.objects.array.itemObject, g.itemObject);
    CHECK_EQ(d.objects.header.cls, kHeaderClass);
    CHECK_EQ(d.objects.header.name, kHeaderName);
    CHECK_EQ(d.objects.header.flags, kHeaderFlags);
    CHECK_EQ(d.objects.header.classDefault, kClassDefault);
    CHECK_EQ(d.objects.header.archetype, kArchetype);
    const ReflectionLayout& L = d.layout;
    CHECK(L.model == g.model);
    CHECK_EQ(L.realSize, g.realSize);
    CHECK_EQ(L.superStruct, g.super);
    CHECK_EQ(L.childProperties, g.child);
    CHECK_EQ(L.propertiesSize, g.propsSize);
    CHECK_EQ(L.fieldNext, g.next);
    CHECK_EQ(L.fieldName, g.name);
    if (g.model == PropertyModel::FField) CHECK_EQ(L.fieldClassName, g.fieldClassName);
    CHECK_EQ(L.arrayDim, g.arrayDim);
    CHECK_EQ(L.elementSize, g.arrayDim + 4);
    CHECK_EQ(L.offset, g.offset);
    CHECK_EQ(L.propertyExtra, g.extra);
    CHECK_EQ(L.functionFlags, g.functionFlags);
    CHECK_EQ(L.functionFunc, g.functionFunc);
    CHECK_EQ(d.processEvent, w.processEvent);
    CHECK_EQ(d.viewPointSlot, w.viewPointSlot);
    CHECK(d.viewPointTargets.count(w.playerViewPoint) == 1);
    CHECK(d.renderFunctions.count(w.localPlayerFn) == 1);
    CHECK(d.renderFunctions.count(w.getViewPoint) == 1);
    CHECK(d.renderFunctions.count(w.calcCamera) == 0);
    const auto e = static_cast<std::int32_t>(g.realSize);
    CHECK_EQ(d.viewInfo.location, 0);
    CHECK_EQ(d.viewInfo.rotation, 3 * e);
    CHECK_EQ(d.viewInfo.fov, 6 * e);

    const Reflection refl(d.objects, d.layout);
    CHECK(d.objects.PathName(w.obj["Actor"]) == "/Script/Engine.Actor");
    CHECK(refl.IsA(w.obj["PlayerController"], w.obj["Actor"]));
    CHECK(!refl.IsA(w.obj["LocalPlayer"], w.obj["Actor"]));
    const auto scale = refl.Find(w.obj["Transform"], "Scale3D");
    CHECK(scale.has_value() && scale->offset == 7 * e && scale->type == "StructProperty");
    CHECK(scale.has_value() && refl.PropertyStruct(*scale) == w.obj["Vector"]);

    // An object whose name carries a number is found by the name as it prints.
    const std::uintptr_t numbered = w.obj["LocalPlayer"];
    const std::string unnumbered = d.objects.PathName(numbered);
    CHECK_EQ(d.objects.FindPath(unnumbered), numbered);
    w.arena.Put<std::uint32_t>(numbered + kHeaderName + (g.casePreserving ? 8 : 4), 4);
    CHECK(d.objects.PathName(numbered) == unnumbered + "_3");
    CHECK_EQ(d.objects.FindPath(unnumbered + "_3"), numbered);
    CHECK_EQ(d.objects.FindPath(unnumbered), std::uintptr_t{0});
}

// A mark may be laid out by the widgets' own function for it, as the green flame's in Hogwarts Legacy is.
void TestMarksArePutByTheWidgetsFunctionToo() {
    World w(kUE427);
    const DiscoveryResult r = Discover(w.arena, w.arena.module, w.arena);
    CHECK(r.found.has_value());
    if (!r.found) return;
    const Reflection refl(r.found->objects, r.found->layout);
    const panel::Crossings all = panel::CrossingsOf(r.found->objects, refl, w.arena, w.arena.module);
    CHECK(all.puts.contains(w.obj["ProjectWorldLocationToScreen"]));
    CHECK(all.puts.contains(w.obj["ProjectWorldLocationToWidgetPosition"]));
    CHECK(!all.puts.contains(w.obj["DeprojectScreenPositionToWorld"]));
    CHECK(all.picks.contains(w.obj["DeprojectScreenPositionToWorld"]));
    CHECK(!all.picks.contains(w.obj["readsParameters"]) && !all.puts.contains(w.obj["readsParameters"]));
    CHECK(all.shared.contains(w.obj["readsParameters"]));
}

// The marks of a game with code of its own for them are known by the class that lays them out: by the functions it has in
// place of its parent's, and by none that it shares with every other class.
void TestMarksArePutByAClassOfTheGames() {
    std::printf("-- the functions a class has in place of its parent's\n");
    World w(kUE427);
    const DiscoveryResult r = Discover(w.arena, w.arena.module, w.arena);
    CHECK(r.found.has_value());
    if (!r.found) return;
    const Reflection refl(r.found->objects, r.found->layout);
    const auto own = [&](const char* path) { return panel::OwnFunctionsOf(r.found->objects, refl, w.arena, w.arena.module, path); };
    const auto player = own("/Script/Engine.PlayerController");
    CHECK(player.contains(w.playerViewPoint));
    CHECK(!player.contains(w.processEvent));
    CHECK(own("/Script/Engine.NoSuchClass").empty());
    // Pawn's vtable is straight after LocalPlayer's, and what a class takes from there is not its own.
    const auto systems = own("/Script/Engine.TestSystem");
    CHECK(systems.contains(w.localPlayerFn));
    CHECK(!systems.contains(w.calcCamera));
}

// A game's own PlayerController class with no class default yet when the
// backend attaches: discovery sees the engine's GetPlayerViewPoint alone, and
// the game's is found, with a detour of its own, when the class defaults are
// looked over again after it is made. A controller being destroyed at that
// moment brings nothing.
void TestViewPointMadeAfterAttach() {
    std::printf("-- GetPlayerViewPoint implementation made after attach\n");
    World w(kUE427, true, true);
    const DiscoveryResult r = Discover(w.arena, w.arena.module, w.arena);
    CHECK(r.found.has_value());
    if (!r.found) return;
    const Discovery& d = *r.found;
    CHECK_EQ(d.viewPointTargets.size(), std::size_t{1});
    CHECK(d.viewPointTargets.count(w.playerViewPoint) == 1);
    const Reflection refl(d.objects, d.layout);
    const auto look = [&] {
        return GetPlayerViewPointDefaults(refl, w.arena.module, w.obj["PlayerController"], d.viewPointSlot);
    };

    view::ViewPointWatch watch(2);
    const auto atAttach = watch.Take(d.viewPointTargets);
    CHECK_EQ(atAttach.size(), std::size_t{1});
    CHECK(atAttach.size() == 1 && atAttach[0].address == w.playerViewPoint && atAttach[0].detour == std::size_t{0});
    CHECK(watch.Take(look()).empty());

    w.MakeLateController();
    CHECK(GetPlayerViewPointTargets(refl, w.arena.module, d.viewPointSlot).count(w.dyingViewPoint) == 1);
    CHECK(look().count(w.dyingViewPoint) == 0);
    const auto later = watch.Take(look());
    CHECK_EQ(later.size(), std::size_t{1});
    CHECK(later.size() == 1 && later[0].address == w.gameViewPoint && later[0].detour == std::size_t{1});
    CHECK(watch.Take(look()).empty());

    // Past the last detour an implementation is still told of, once, with none.
    const auto past = watch.Take({w.gameViewPoint + 0x40});
    CHECK(past.size() == 1 && !past[0].detour.has_value());
    CHECK(watch.Take({w.gameViewPoint + 0x40}).empty());
}

// UGameViewportClient::Draw is found in the vtable its FViewportClient base
// brings, past the object's first; a function of UObject's vtable alone is not.
void TestBaseVirtual() {
    std::printf("-- a virtual of a second base's vtable\n");
    World w(kUE427);
    const DiscoveryResult r = Discover(w.arena, w.arena.module, w.arena);
    CHECK(r.found.has_value());
    if (!r.found) return;
    const Reflection refl(r.found->objects, r.found->layout);
    const std::vector<std::uintptr_t> live = LiveInstancesOf(refl, w.obj["GameViewportClient"]);
    CHECK(live == std::vector<std::uintptr_t>{w.viewportClientObject});
    const std::optional<BaseVirtual> draw = FindBaseVirtual(w.arena, w.arena, w.arena.module, live, w.draw, 0x100);
    CHECK(draw.has_value());
    if (draw) {
        CHECK_EQ(draw->target, w.draw);
        CHECK_EQ(draw->offset, std::size_t{0x30});
        CHECK_EQ(draw->slot, std::size_t{0x18});
        CHECK_EQ(draw->entries.size(), std::size_t{1});
        CHECK(draw->entries.count(w.drawEntry) == 1);
    }
    // What lies past the vtable's own functions is not one of them.
    CHECK(FindBaseVirtual(w.arena, w.arena, w.arena.module, live, w.draw, 0x20).has_value());
    CHECK(!FindBaseVirtual(w.arena, w.arena, w.arena.module, live, w.draw, 0x18).has_value());
    // The engine's Draw the game's override calls: no live object's vtable holds it.
    CHECK(!FindBaseVirtual(w.arena, w.arena, w.arena.module, live, w.engineDraw, 0x100).has_value());
    // It is found by the engine's place in the vtable of the engine's own object.
    const auto engines = FindBaseVirtual(w.arena, w.arena, w.arena.module, {w.engineClientObject}, w.engineDraw, 0x100);
    CHECK(engines.has_value());
    if (engines) {
        const auto games = OverrideOf(w.arena, w.arena.module, live, *engines);
        CHECK(games && games->target == w.draw && games->entries == std::unordered_set<std::uintptr_t>{w.drawEntry});
        CHECK(!OverrideOf(w.arena, w.arena.module, {}, *engines) && !OverrideOf(w.arena, w.arena.module, live, {0, 0x38, 0x18, {}}));
    }
    CHECK(!FindBaseVirtual(w.arena, w.arena, w.arena.module, live, w.processEvent, 0x100).has_value());
}

constexpr std::uint64_t kMark = 0x1234;

// The header is refused rather than guessed: while the engine has made few
// class defaults it is asked for again, and a flag bit that a live object
// shares with the class defaults is no RF_ClassDefaultObject. That is asked for
// again too, as an object the engine is just making shares it for a moment.
void TestObjectHeaderRefusals() {
    std::printf("-- UObject header refusals\n");
    World few(kUE427);
    few.Truncate(few.padDefaults);
    const DiscoveryResult early = Discover(few.arena, few.arena.module, few.arena);
    CHECK(!early.found.has_value());
    CHECK(early.reached == DiscoveryStage::Header);
    CHECK(early.notLoaded);

    World shared(kUE427);
    shared.arena.Put<std::uint32_t>(shared.obj["pawn"] + kHeaderFlags, kClassDefault);
    const DiscoveryResult r = Discover(shared.arena, shared.arena.module, shared.arena);
    CHECK(!r.found.has_value());
    CHECK(r.reached == DiscoveryStage::Header);
    CHECK(r.notLoaded);
    if (!r.found) std::printf("   %s\n", r.why.c_str());
}

// Loaded before the engine created Default__Actor: discovery stops at
// ProcessEvent and says the object is not there yet, so the backend asks again.
void TestClassDefaultNotYetCreated() {
    std::printf("-- class default not created yet\n");
    World w(kUE427, false);
    const DiscoveryResult r = Discover(w.arena, w.arena.module, w.arena);
    CHECK(!r.found.has_value());
    CHECK(r.reached == DiscoveryStage::ProcessEvent);
    CHECK(r.notLoaded);
    World full(kUE427);
    const DiscoveryResult done = Discover(full.arena, full.arena.module, full.arena);
    CHECK(done.found.has_value());
    CHECK(!done.notLoaded);
}

// Loaded after the engine made its classes and before it made their native
// functions (Poppy Playtime Chapter 4, 45 s in), or while it makes them one by
// one: calibration stops and says they are not there yet, so the backend asks
// again.
void TestNativeFunctionsNotYetMade() {
    std::printf("-- native functions not made yet\n");
    for (const Generation* g : {&kUE427, &kUE5}) {
        for (int made : {0, 2}) {
            World w(*g, true, false, made);
            const DiscoveryResult r = Discover(w.arena, w.arena.module, w.arena);
            CHECK(!r.found.has_value());
            CHECK(r.reached == DiscoveryStage::Reflection);
            CHECK(r.notLoaded);
        }
    }
}

void TestQwordScanSkipsUnreadablePage() {
    // A reader that refuses one page in the middle of the range.
    class Holed final : public cameraunlock::memory::Memory {
    public:
        bool Read(std::uintptr_t addr, void* out, std::size_t size) const override {
            for (std::uintptr_t a = addr; a < addr + size; ++a)
                if (a >= 0x21000 && a < 0x22000) return false;
            std::memset(out, 0, size);
            if (addr <= 0x20008 && addr + size >= 0x20010) std::memcpy(static_cast<char*>(out) + (0x20008 - addr), &kMark, 8);
            if (addr <= 0x22008 && addr + size >= 0x22010) std::memcpy(static_cast<char*>(out) + (0x22008 - addr), &kMark, 8);
            return true;
        }
    } mem;
    int marks = 0;
    std::uintptr_t lastAt = 0;
    cameraunlock::memory::ForEachQword(mem, {cameraunlock::memory::Range{0x20000, 0x23000}}, [&](std::uintptr_t at, std::uint64_t v) {
        if (v == kMark) ++marks;
        lastAt = at;
    });
    CHECK_EQ(marks, 2);
    CHECK_EQ(lastAt, 0x22FF8ull);
}

void TestProcessMemory() {
    std::printf("-- process memory\n");
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    const std::size_t page = si.dwPageSize;
    auto* base = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, page * 3, MEM_RESERVE, PAGE_NOACCESS));
    CHECK(base != nullptr);
    if (!base) return;
    const auto at = [&](std::size_t offset) { return reinterpret_cast<std::uintptr_t>(base) + offset; };
    const cameraunlock::memory::ProcessMemory mem;
    std::uint64_t v = 0;
    CHECK(!mem.Read(at(0), &v, 8));
    // Committed straight after it read as unreserved: a refusal is not remembered.
    CHECK(VirtualAlloc(base, page, MEM_COMMIT, PAGE_READWRITE));
    std::memcpy(base + page - 4, "abcd", 4);
    char four[5] = {};
    CHECK(mem.Read(at(page - 4), four, 4) && std::string(four) == "abcd");
    CHECK(!mem.Read(at(page - 4), &v, 8));
    CHECK(VirtualAlloc(base + page, page, MEM_COMMIT, PAGE_READONLY));
    CHECK(mem.Read(at(page - 4), &v, 8));
    CHECK(std::memcmp(&v, "abcd", 4) == 0 && reinterpret_cast<const std::uint32_t*>(&v)[1] == 0);
    DWORD was = 0;
    CHECK(VirtualAlloc(base + page * 2, page, MEM_COMMIT, PAGE_READWRITE));
    CHECK(VirtualProtect(base + page * 2, page, PAGE_READWRITE | PAGE_GUARD, &was));
    CHECK(!mem.Read(at(page * 2), &v, 8));
    MEMORY_BASIC_INFORMATION mbi;
    VirtualQuery(base + page * 2, &mbi, sizeof mbi);
    CHECK((mbi.Protect & PAGE_GUARD) != 0);
    // Taken away after the cache saw it readable: the copy fails, it does not
    // throw, and a guard touched is put back. If the thread was held past the
    // cache's 100 ms these are refused before the copy instead, and still pass.
    CHECK(VirtualProtect(base, page, PAGE_NOACCESS, &was));
    CHECK(!mem.Read(at(0), &v, 8));
    CHECK(VirtualProtect(base + page, page, PAGE_READONLY | PAGE_GUARD, &was));
    CHECK(!mem.Read(at(page), &v, 8));
    VirtualQuery(base + page, &mbi, sizeof mbi);
    CHECK((mbi.Protect & PAGE_GUARD) != 0);
    CHECK(!mem.Read(0x100, &v, 8));
    VirtualFree(base, 0, MEM_RELEASE);
}

void TestPaths(const Generation& g) {
    std::printf("-- profile paths, %s\n", g.label);
    World w(g);
    const DiscoveryResult r = Discover(w.arena, w.arena.module, w.arena);
    CHECK(r.found.has_value());
    if (!r.found) return;
    const Reflection refl(r.found->objects, r.found->layout);
    // GetState answers false, with its out parameter Playing set.
    double now = 0;
    PathReader reader(refl, [](std::uintptr_t, std::uintptr_t, std::uint8_t* params) { params[1] = 1; },
                      [&now] { return now; });
    const std::uintptr_t pawn = w.obj.at("pawn");
    std::string why;

    auto v = reader.Read(ParsePath("pawn.bIsDead"), pawn, why);
    CHECK(v && v->kind == Value::Kind::Bool && v->Truthy());
    v = reader.Read(ParsePath("pawn.Health"), pawn, why);
    CHECK(v && v->kind == Value::Kind::Int && v->i == 75);
    // Each integer reads with its own type's sign.
    v = reader.Read(ParsePath("pawn.Tilt"), pawn, why);
    CHECK(v && v->kind == Value::Kind::Int && v->i == -1);
    v = reader.Read(ParsePath("pawn.Ammo16"), pawn, why);
    CHECK(v && v->kind == Value::Kind::Int && v->i == 40000);
    v = reader.Read(ParsePath("pawn.Ammo32"), pawn, why);
    CHECK(v && v->kind == Value::Kind::Int && v->i == 0x80000000ll);
    // A property by prefix, as a Blueprint member with a GUID suffix is named.
    v = reader.Read(ParsePath("pawn.Heal*"), pawn, why);
    CHECK(v && v->kind == Value::Kind::Int && v->i == 75);
    v = reader.Read(ParsePath("pawn.Weapon.bAiming"), pawn, why);
    CHECK(v && v->kind == Value::Kind::Bool && !v->Truthy());
    w.arena.Put<std::uint8_t>(w.obj.at("weapon") + 0x300, 0x01);
    v = reader.Read(ParsePath("pawn.Weapon.bAiming"), pawn, why);
    CHECK(v && v->Truthy());
    v = reader.Read(ParsePath("pawn.Aim.Zoom"), pawn, why);
    CHECK(v && v->kind == Value::Kind::Real && v->real == 2.5);

    v = reader.Read(ParsePath("pawn.Players"), pawn, why);
    CHECK(v && v->kind == Value::Kind::Int && v->i == 3);

    v = reader.Read(ParsePath("pawn.GetState()"), pawn, why);
    CHECK(v && v->kind == Value::Kind::Bool && !v->Truthy());
    v = reader.Read(ParsePath("pawn.GetState(Playing)"), pawn, why);
    CHECK(v && v->kind == Value::Kind::Bool && v->Truthy());
    bool missing = false;
    v = reader.Read(ParsePath("pawn.GetState(Nope)"), pawn, why, &missing);
    CHECK(!v && missing && why == "GetState has no parameter Nope");
    v = reader.Read(ParsePath("pawn.{bDead|bIsDead}"), pawn, why);
    CHECK(v && v->Truthy());
    // A typed name takes only a property of that type.
    v = reader.Read(ParsePath("pawn.bIsDead:BoolProperty"), pawn, why);
    CHECK(v && v->kind == Value::Kind::Bool && v->Truthy());
    v = reader.Read(ParsePath("pawn.Weapon:ObjectProperty.bAiming"), pawn, why);
    CHECK(v && v->kind == Value::Kind::Bool);
    v = reader.Read(ParsePath("pawn.bIsDead:ObjectProperty"), pawn, why, &missing);
    CHECK(!v && missing && why == "TestPawn has no property bIsDead of type ObjectProperty (has bIsDead BoolProperty)");
    CHECK(ParsePath("pawn.NewVar:ObjectProperty").segments[0].type == "ObjectProperty");
    CHECK(ParsePath("pawn.NewVar").segments[0].type.empty());
    v = reader.Read(ParsePath("pawn.{bDead|IsDead}"), pawn, why, &missing);
    CHECK(!v && missing && why == "TestPawn has no property bDead or IsDead");

    v = reader.Read(ParsePath("pawn.[TestWeapon].bAiming"), pawn, why);
    CHECK(v && v->Truthy());
    v = reader.Read(ParsePath("pawn.[*Weap*]"), pawn, why);
    CHECK(v && v->kind == Value::Kind::Object && v->object == w.obj.at("weapon"));
    v = reader.Read(ParsePath("pawn.[Actor]"), pawn, why);
    CHECK(v && v->object == w.obj.at("weapon"));
    v = reader.Read(ParsePath("pawn.[TestInput]"), pawn, why, &missing);
    CHECK(!v && missing && why == "TestPawn holds no TestInput");
    v = reader.Read(ParsePath("pawn.<TestInput>.Mode"), pawn, why);
    CHECK(v && v->i == 1);
    v = reader.Read(ParsePath("pawn.Weapon.<TestInput>"), pawn, why, &missing);
    CHECK(!v && missing && why == "TestWeapon owns no live TestInput");
    v = reader.Read(ParsePath("<TestInput>.Mode"), 0, why);
    CHECK(v && v->i == 1);
    v = reader.Read(ParsePath("pawn.<TestInput@TestInput_0>.Mode"), pawn, why);
    CHECK(v && v->i == 1);
    v = reader.Read(ParsePath("pawn.<TestInput@TestIn*>.Mode"), pawn, why);
    CHECK(v && v->i == 1);
    v = reader.Read(ParsePath("pawn.<TestInput@Hair>"), pawn, why, &missing);
    CHECK(!v && missing && why == "TestPawn owns no live TestInput named Hair");
    CHECK(ParsePath("pawn.<TestInput@Hair>").segments[0].objectName == "Hair");
    v = reader.Read(ParsePath("<TestPawn>"), 0, why);
    CHECK(v && v->object == pawn);
    v = reader.Read(ParsePath("<NoSuchClass>"), 0, why, &missing);
    CHECK(!v && missing && why == "no live NoSuchClass");
    // The input component is destroyed: its slot is taken by another object.
    const std::uintptr_t input = w.obj.at("input");
    const auto inputIndex = w.arena.Or0<std::int32_t>(input + kUObjectIndex);
    w.arena.Put<std::int32_t>(input + kUObjectIndex, inputIndex + 1);
    v = reader.Read(ParsePath("pawn.<TestInput>.Mode"), pawn, why, &missing);
    CHECK(!v && missing);
    w.arena.Put<std::int32_t>(input + kUObjectIndex, inputIndex);
    now += PathReader::kSearchAgainMs / 2;
    v = reader.Read(ParsePath("pawn.<TestInput>.Mode"), pawn, why);
    CHECK(!v);  // not searched again yet
    now += PathReader::kSearchAgainMs;
    v = reader.Read(ParsePath("pawn.<TestInput>.Mode"), pawn, why);
    CHECK(v && v->i == 1);

    v = reader.Read(ParsePath("pawn.Missing"), pawn, why);
    CHECK(!v && why == "TestPawn has no property Missing");
    v = reader.Read(ParsePath("pawn.Health.Zoom"), pawn, why);
    CHECK(!v && why.find("not an object") != std::string::npos);
    v = reader.Read(ParsePath("pawn.Weapon.Missing()"), pawn, why);
    CHECK(!v && why == "TestWeapon has no function Missing");
    w.arena.Put<std::uint64_t>(pawn + 0x308, 0);
    v = reader.Read(ParsePath("pawn.Weapon.bAiming"), pawn, why, &missing);
    CHECK(!v && !missing && why == "pawn.Weapon is null");
    v = reader.Read(ParsePath("pawn.Health"), 0, why);
    CHECK(!v && why == "pawn is null");
}

bool Throws(const std::function<void()>& fn) {
    try {
        fn();
    } catch (const std::exception&) {
        return true;
    }
    return false;
}

void TestProfiles() {
    std::printf("-- profiles\n");
    CHECK(Throws([] { ParsePath("pawn"); }));
    CHECK(Throws([] { ParsePath("pawn.Get*()"); }));
    CHECK(Throws([] { ParsePath("pawn..x"); }));
    CHECK(Throws([] { ParsePath("pawn.9x"); }));
    CHECK(Throws([] { ParsePath("pawn().x"); }));
    CHECK(Throws([] { ParsePath("pawn.[TestInput@Hair]"); }));
    CHECK(Throws([] { ParsePath("pawn.<TestInput@9x>"); }));
    const Path call = ParsePath("game_mode.IsLoading()");
    CHECK(call.root == "game_mode" && call.segments.size() == 1 && call.segments[0].step == Path::Segment::Step::Call && call.segments[0].out.empty());
    const Path out = ParsePath("game_mode.GetIsPlayingCutscene(PlayingCutscene)");
    CHECK(out.segments.size() == 1 && out.segments[0].step == Path::Segment::Step::Call && out.segments[0].out == "PlayingCutscene");
    const Path either = ParsePath("pawn.{bIsDead|bDead|IsDead}");
    CHECK(either.segments.size() == 1 && either.segments[0].names.size() == 3);
    CHECK(Throws([] { ParsePath("pawn.{a|b}()"); }));
    CHECK(Throws([] { ParsePath("pawn.F(x"); }));
    CHECK(Throws([] { ParsePath("pawn.{a|}"); }));
    const Path held = ParsePath("pawn.[*Camera*].<Input>.Mode");
    CHECK(held.segments.size() == 3 && held.segments[0].step == Path::Segment::Step::Holder &&
          held.segments[0].names[0] == "*Camera*" && held.segments[1].step == Path::Segment::Step::Owned);
    const Path any = ParsePath("<ConversationWidget_C>");
    CHECK(any.anyRoot && any.root == "ConversationWidget_C" && any.segments.empty());
    CHECK(Throws([] { ParsePath("pawn.[]"); }));
    CHECK(Throws([] { ParsePath("pawn.[a.b]"); }));
    CHECK(Throws([] { ParsePath("pawn.<*>"); }));
    CHECK(Throws([] { ParsePath("<a b>"); }));

    const profile::Profile p = profile::Parse(R"(schema = 1
[game]
name = "Test"
exe = "Test-Win64-Shipping.exe"
[gates]
cursor = false
[[gate]]
kind = "while_true"
path = "pawn.bIsDead"
reason = "dead"
[[gate]]
kind = "unless_equals"
path = "pawn.CameraMode"
value = 0
unreadable = "pass"
[[gate]]
kind = "class"
path = "view_target"
forbid = ["CineCamera*"]
)", "test");
    CHECK(p.name == "Test" && !p.cursorGate && p.pausedGate && p.viewTargetGate);
    CHECK(p.gates.size() == 3);
    if (p.gates.size() == 3) {
        CHECK(p.gates[0].kind == profile::Gate::Kind::WhileTrue && p.gates[0].reason == "dead");
        CHECK(p.gates[1].kind == profile::Gate::Kind::UnlessEquals && p.gates[1].unreadable == profile::Gate::Unreadable::Pass &&
              p.gates[1].reason == "pawn.CameraMode");
        CHECK(p.gates[2].kind == profile::Gate::Kind::Class && p.gates[2].path.segments.empty());
    }
    const profile::Profile more = profile::Parse(R"(schema = 1
[[gate]]
kind = "while_above"
path = "game_state.PlayerArray"
value = 1
[[gate]]
kind = "view_near"
path = "pawn.FirstPersonCamera"
max_deg = 25
)", "test");
    CHECK(more.gates.size() == 2);
    if (more.gates.size() == 2) {
        CHECK(more.gates[0].kind == profile::Gate::Kind::WhileAbove && more.gates[0].value == 1);
        CHECK(more.gates[1].kind == profile::Gate::Kind::ViewNear && more.gates[1].maxCm == 60 &&
              more.gates[1].maxDeg == 25);
    }
    const profile::Profile unless = profile::Parse(R"(schema = 1
[gates]
cursor_unless = ["pawn.isActiveINterface3D", "pawn.activeInterface"]
[[gate]]
kind = "while_true"
path = "controller.bShowMouseCursor"
unless = ["<ConversationWidget_BP_C>.InputComponent"]
unless_any = ["<A_C>", "<B_C>"]
[[gate]]
kind = "class"
path = "<CineCameraActor>"
forbid = ["*"]
)", "test");
    CHECK(unless.cursorUnless.size() == 2 && unless.cursorUnless[1].text == "pawn.activeInterface");
    CHECK(unless.gates.size() == 2);
    if (unless.gates.size() == 2) {
        CHECK(unless.gates[0].unless.size() == 1 && unless.gates[0].unless[0].anyRoot);
        CHECK(unless.gates[0].unlessAny.size() == 2 && unless.gates[0].unlessAny[1].root == "B_C");
        CHECK(unless.gates[1].path.anyRoot && unless.gates[1].path.root == "CineCameraActor");
    }
    CHECK(Throws([] { profile::Parse("schema = 1\n[gates]\ncursor_unless = [\"actor.x\"]\n", "t"); }));
    // [player] actor: what stands in for the pawn, so the pawn root cannot read it.
    const profile::Profile player = profile::Parse("schema = 1\n[player]\nactor = \"<GTAPlayerActor>\"\n", "t");
    CHECK(player.playerActor && player.playerActor->anyRoot && player.playerActor->root == "GTAPlayerActor");
    CHECK(!profile::Parse("schema = 1\n", "t").playerActor);
    CHECK(profile::Parse("schema = 1\n[player]\nactor = \"game_mode.Player\"\n", "t").playerActor->root == "game_mode");
    CHECK(Throws([] { profile::Parse("schema = 1\n[player]\nactor = \"pawn.Body\"\n", "t"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[player]\nactor = \"\"\n", "t"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[player]\n", "t"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[player]\nactor = \"actor.x\"\n", "t"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[player]\nactor = \"<GTAPlayerActor>\"\nbody = 1\n", "t"); }));
    // [collision] line_function: the game's own line check, its four vectors named in order.
    const std::string gameLine = "schema = 1\n[collision]\nline_function = \"/Script/G.Iface:CheckLine\"\n"
                                 "line_on = \"game_mode.<Iface_C>\"\nline_params = [\"Start\", \"finished\", \"outCol\", \"outNormal\"]\n";
    {
        const profile::Profile gl = profile::Parse(gameLine + "line_true = [\"bBuildings\", \"bVehicles\"]\n", "t");
        CHECK(gl.collision.line && gl.collision.line->function == "/Script/G.Iface:CheckLine");
        CHECK(gl.collision.line->on.root == "game_mode" && gl.collision.line->on.segments.size() == 1);
        CHECK(gl.collision.line->start == "Start" && gl.collision.line->end == "finished");
        CHECK(gl.collision.line->hit == "outCol" && gl.collision.line->normal == "outNormal");
        CHECK(gl.collision.line->setTrue.size() == 2 && gl.collision.line->setTrue[1] == "bVehicles");
        CHECK(profile::Parse(gameLine, "t").collision.line->setTrue.empty());
        CHECK(!profile::Parse("schema = 1\n[collision]\nradius_cm = 10\n", "t").collision.line);
    }
    CHECK(Throws([] { profile::Parse("schema = 1\n[collision]\nline_function = \"CheckLine\"\nline_on = \"game_mode.I\"\n"
                                     "line_params = [\"a\", \"b\", \"c\", \"d\"]\n", "t"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[collision]\nline_function = \"/Script/G.I:F\"\n"
                                     "line_params = [\"a\", \"b\", \"c\", \"d\"]\n", "t"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[collision]\nline_function = \"/Script/G.I:F\"\nline_on = \"game_mode.I\"\n"
                                     "line_params = [\"a\", \"b\", \"c\"]\n", "t"); }));
    CHECK(Throws([gameLine] { profile::Parse(gameLine + "channel = 2\n", "t"); }));
    CHECK(Throws([gameLine] { profile::Parse(gameLine + "complex = true\n", "t"); }));
    CHECK(Throws([gameLine] { profile::Parse(gameLine + "channel = 0\n", "t"); }));
    CHECK(Throws([gameLine] { profile::Parse(gameLine + "line_true = [\"outCol\"]\n", "t"); }));
    CHECK(Throws([gameLine] { profile::Parse(gameLine + "line_true = [\"b\", \"b\"]\n", "t"); }));
    for (const char* bad : {"\"/Script/G.I:\"", "\":F\""})
        CHECK(Throws([bad] { profile::Parse(std::string("schema = 1\n[collision]\nline_function = ") + bad +
                                            "\nline_on = \"game_mode.I\"\nline_params = [\"a\", \"b\", \"c\", \"d\"]\n", "t"); }));
    for (const char* bad : {"[\"a\", \"\", \"c\", \"d\"]", "[\"a\", \"b\", \"a\", \"d\"]"})
        CHECK(Throws([bad] { profile::Parse(std::string("schema = 1\n[collision]\nline_function = \"/Script/G.I:F\"\n"
                                                        "line_on = \"game_mode.I\"\nline_params = ") + bad + "\n", "t"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[collision]\nline_function = \"/Script/G.I:F\"\nline_on = \"actor.x\"\n"
                                     "line_params = [\"a\", \"b\", \"c\", \"d\"]\n", "t"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[collision]\nline_on = \"game_mode\"\n", "t"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[collision]\nline_true = [\"b\"]\n", "t"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[collision]\nline_params = [\"a\", \"b\", \"c\", \"d\"]\n", "t"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[collision]\nline_function = \"/Script/G.I:F\"\nline_on = \"\"\n"
                                     "line_params = [\"a\", \"b\", \"c\", \"d\"]\n", "t"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[[gate]]\nkind = \"while_true\"\npath = \"pawn.x\"\nunless = \"pawn.y\"\n", "t"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[[gate]]\nkind = \"view_near\"\npath = \"pawn.C\"\nmax_cm = 0\n", "t"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[[gate]]\nkind = \"while_above\"\npath = \"pawn.x\"\n", "t"); }));
    CHECK(Throws([] { profile::Parse("schema = 2\n", "t"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\nmystery = 1\n", "t"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[[gate]]\nkind = \"while_true\"\npath = \"actor.x\"\n", "t"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[[gate]]\nkind = \"sometimes\"\npath = \"pawn.x\"\n", "t"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[[gate]]\nkind = \"class\"\npath = \"pawn\"\n", "t"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[[gate]]\nkind = \"while_equals\"\npath = \"pawn.x\"\n", "t"); }));

    int shipped = 0;
    for (const auto& entry : ShippedProfiles(UHT_PROFILES_DIR)) {
        if (entry.path().extension() != ".toml") continue;
        ++shipped;
        std::ifstream in(entry.path(), std::ios::binary);
        std::ostringstream text;
        text << in.rdbuf();
        const std::string name = entry.path().filename().string();
        try {
            const profile::Profile shippedProfile = profile::Parse(text.str(), name);
            if (!test::Ue3ProfileNamed(name)) profile::RefuseUe3Only(shippedProfile);
            // Without this High on Life crashes as a level comes up in 3D.
            // With both eyes in one frame it crashed as its meshes' draws were recorded anew between the two.
            if (name == "Oregon-Win64-Shipping.toml")
                CHECK(shippedProfile.aimPoint && shippedProfile.stereo.eyeByEye && shippedProfile.stereo.flatUntilPlay == std::vector<std::string>{"ORMainMenu_PlayerController"});
            // Without these Voices of the Void's tutorial has a checkerboard over the picture.
            if (name == "DeadIsland-Win64-Shipping.toml")
                CHECK(shippedProfile.stereo.engineLens && shippedProfile.vr.marksBy == std::vector<std::string>{"/Script/DeadIsland.DIHUD"});
            if (name == "VotV-Win64-Shipping.toml") {
                for (const auto& flat : {shippedProfile.stereo.flatWhile, shippedProfile.vr.flatWhile})
                    CHECK(flat.size() == 1 && flat[0].text == shippedProfile.eyeParameters.at(0).material.text);
            }
            // Without this ABZU's fish and RoboCop's people are gone from the sides of a headset.
            if (name == "AbzuGame-Win64-Shipping.toml" || name == "RoboCop-Win64-Shipping.toml") CHECK(shippedProfile.vr.cullsBeforeDraw);
            // It has no crosshair, and in VR nobody could tell what it was about to pick.
            if (name == "FinchGame.toml") CHECK(shippedProfile.vr.aimMark);
            if (name == "AbzuGame-Win64-Shipping.toml") {
                const auto gated = [&](double session) {
                    return std::any_of(shippedProfile.gates.begin(), shippedProfile.gates.end(), [&](const profile::Gate& g) {
                        return g.path.text == "game_instance.SessionMode" && g.kind == profile::Gate::Kind::WhileEquals && g.value == session;
                    });
                };
                // Loading, the intro and the menu, and not play (4).
                CHECK(gated(1) && gated(2) && gated(3) && !gated(4));
                CHECK(shippedProfile.firstPerson && shippedProfile.firstPerson->spareBone == "R_UpperLegNoTwist_ik" && shippedProfile.firstPerson->keepOffWalls);
                CHECK(shippedProfile.collision.complex);
                CHECK(shippedProfile.firstPerson->nearClipM == 0.02);
                // Not a moment that merely runs somewhere in the level.
                CHECK(std::none_of(shippedProfile.firstPerson->thirdPersonWhile.begin(), shippedProfile.firstPerson->thirdPersonWhile.end(),
                                   [](const ue::Path& w) { return w.anyRoot && w.root == "CameraTransitionBase"; }));
                CHECK(std::any_of(shippedProfile.firstPerson->thirdPersonWhile.begin(), shippedProfile.firstPerson->thirdPersonWhile.end(),
                                                                [](const ue::Path& w) { return w.text == "camera_manager.InTransition()" && !w.anyRoot; }));
                CHECK(std::any_of(shippedProfile.modules.begin(), shippedProfile.modules.end(), [](const std::string& m) { return m == "unreal.abzu.steering"; }));
            }
        } catch (const std::exception& e) {
            CHECK(!"a shipped profile parses and passes its engine's check");
            std::printf("   %s\n", e.what());
        }
    }
    CHECK(shipped > 0);
    CHECK(Throws([] { profile::RefuseUe3Only(profile::Parse("schema = 1\n[collision]\ntrace_flags = 0x20BF\n", "t")); }));
    CHECK(Throws([] { profile::RefuseUe3Only(profile::Parse("schema = 1\n[[gate]]\nkind = \"while_true\"\npath = \"world_info.bPaused\"\nreason = \"paused\"\n", "t")); }));
    CHECK(!Throws([] { profile::Parse("schema = 1\n[first_person]\nbone = \"head\"\nfov = 90\n", "t"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[first_person]\nbone = \"head\"\nfov = nan\n", "t"); }));

    // Another store's exe finds its game's profile through also_exe.
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / ("uht_profile_alias_test_" + std::to_string(GetCurrentProcessId()));
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    std::ofstream(dir / "Game-Win64-Shipping.toml")
        << "schema = 1\n[game]\nname = \"Game\"\nexe = \"Game-Win64-Shipping.exe\"\nalso_exe = [\"Game-WinGDK-Shipping.exe\"]\n";
    CHECK(profile::Load(dir.wstring(), L"Game-Win64-Shipping.exe").name == "Game");
    CHECK(profile::Load(dir.wstring(), L"game-wingdk-shipping.exe").name == "Game");
    CHECK(profile::Load(dir.wstring(), L"Other.exe").name.empty());
    std::filesystem::remove_all(dir);

    CHECK(cu::NameMatches("CineCamera*", "CineCameraActor"));
    CHECK(cu::NameMatches("*Camera", "CineCamera"));
    CHECK(cu::NameMatches("*Cine*", "BP_CineThing_C"));
    CHECK(!cu::NameMatches("CineCamera", "CineCameraActor"));
    CHECK(cu::NameMatches("player", "Player"));
    CHECK(cu::NameMatches("FOV_*", "FOV_12_8A3BC1D24E5F67A8B9C0D1E2F3A4B5C6"));
    CHECK(!cu::NameMatches("FOV_*", "FO"));
}

bool Near(double a, double b) { return std::fabs(a - b) < 1e-6; }

void TestReticle() {
    std::printf("-- reticle\n");
    const profile::Profile held = profile::Parse(R"(schema = 1
[reticle]
holder = "CrosshairAggregator"
property = "CrosshairWidget"
)", "held");
    CHECK(held.reticle && held.reticle->holder == "CrosshairAggregator" && held.reticle->property == "CrosshairWidget" &&
          Near(held.reticle->distanceCm, 10000));
    const profile::Profile direct = profile::Parse(R"(schema = 1
[reticle]
widget = "HUD_Crosshair_C"
distance_m = 20
)", "direct");
    CHECK(direct.reticle && direct.reticle->widgets == std::vector<std::string>{"HUD_Crosshair_C"} && Near(direct.reticle->distanceCm, 2000));
    CHECK(!profile::Parse("schema = 1\n", "none").reticle);
    CHECK(Throws([] { profile::Parse("schema = 1\n[reticle]\nholder = \"A\"\n", "half"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[reticle]\nwidget = \"W\"\nholder = \"A\"\nproperty = \"B\"\n", "both"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[reticle]\n", "neither"); }));
    const profile::Profile two = profile::Parse("schema = 1\n[reticle]\nwidget = [\"A_C\", \"B_C\"]\n", "two");
    CHECK(two.reticle && two.reticle->widgets == (std::vector<std::string>{"A_C", "B_C"}));
    CHECK(Throws([] { profile::Parse("schema = 1\n[reticle]\nwidget = []\n", "empty"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[reticle]\nwidget = \"W\"\nsize = 3\n", "unknown"); }));
    const profile::Profile asked = profile::Parse(R"(schema = 1
[reticle]
screen_position = "OakPlayerController.CrosshairScreenPosition"
override = "OverrideCrosshairScreenPosition"
asked_by = "OakHUDProvider"
)", "asked");
    CHECK(asked.reticle && asked.reticle->screenClass == "OakPlayerController" &&
          asked.reticle->screenProperty == "CrosshairScreenPosition" &&
          asked.reticle->screenOverride == "OverrideCrosshairScreenPosition" && asked.reticle->askedBy == "OakHUDProvider");
    // The HUD that asks must be named, or the game's aim would be moved too.
    CHECK(Throws([] { profile::Parse("schema = 1\n[reticle]\nscreen_position = \"A.B\"\n", "no asker"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[reticle]\nasked_by = \"H\"\n", "no position"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[reticle]\nscreen_position = \"B\"\nasked_by = \"H\"\n", "no class"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[reticle]\nscreen_position = \"A.B.C\"\nasked_by = \"H\"\n", "deep"); }));
    CHECK(Throws([] {
        profile::Parse("schema = 1\n[reticle]\nscreen_position = \"A.B\"\nasked_by = \"H\"\nwidget = \"W\"\n", "and widget");
    }));
    const profile::Profile covers = profile::Parse("schema = 1\n[reticle]\nname = [\"Dot\", \"Scope\"]\ncovers = [\"Scope\"]\n", "covers");
    CHECK(covers.reticle && covers.reticle->covers == std::vector<std::string>{"Scope"} && two.reticle->covers.empty());
    CHECK(Throws([] { profile::Parse("schema = 1\n[reticle]\nname = \"Dot\"\ncovers = [\"Scope\"]\n", "not a name"); }));
}

// A scope's black round the scope is on a panel as large as the screen. Moved with the aim it left a strip of the scene in
// sight beside it.
void TestScreenCover() {
    std::printf("-- what lies beside a panel moved with the aim\n");
    // Where a canvas panel puts a child, on a panel this large with its corner at 0, 0.
    const auto in = [](const reticle::Side& s, double wide, double high, double x, double y) {
        const auto along = [](double least, double most, double from, double to, double size, double at) {
            const double start = least * size + from;
            return at >= start && at < (least == most ? start + to : most * size - to);
        };
        return along(s.anchors[0], s.anchors[2], s.offsets[0], s.offsets[2], wide, x) &&
               along(s.anchors[1], s.anchors[3], s.offsets[1], s.offsets[3], high, y);
    };
    for (const auto& [wide, high] : {std::pair{1920.0, 1080.0}, std::pair{2560.0, 1080.0}, std::pair{3840.0, 1080.0}}) {
        const auto black = [&](double x, double y) { return std::ranges::any_of(reticle::kCoverSides, [&](const reticle::Side& s) { return in(s, wide, high, x, y); }); };
        for (const double right : {-30000.0, -wide, -407.3, -1.0, 0.0, 0.4, 407.3, 30000.0})
            for (const double down : {-30000.0, -high, -211.7, 0.0, 0.6, 211.7, 30000.0}) {
                bool all = true, own = true;
                for (int i = 0; i <= 24; ++i)
                    for (int j = 0; j <= 24; ++j) {
                        const double x = wide * i / 24 - right, y = high * j / 24 - down;
                        const bool on = x >= 0 && x < wide && y >= 0 && y < high;
                        const bool inner = x >= 2 && x < wide - 2 && y >= 2 && y < high - 2;
                        all = all && (on || black(x, y));
                        own = own && !(inner && black(x, y));
                    }
                CHECK(all);
                CHECK(own);
            }
    }

    const reticle::Covered full{{1, 10}, {{2, 11}, {3, 12}, {4, 13}, {5, 14}}}, cutShort{{1, 10}, {{2, 11}}};
    const auto without = [](std::uintptr_t gone) { return [gone](const reticle::Covered::One& one) { return one.object != gone; }; };
    CHECK(reticle::StaysCovered(full, without(0)));
    CHECK(!reticle::StaysCovered(full, without(1)));
    for (const std::uintptr_t side : {2u, 3u, 4u, 5u}) CHECK(!reticle::StaysCovered(full, without(side)));
    // The engine gave no more than one: it is not asked again every frame.
    CHECK(reticle::StaysCovered(cutShort, without(0)));
}

// A game that aims by the camera manager's kept view (Hogwarts Legacy): the getter is the
// one virtual that returns the field's address, and the view it is given in first person is
// the game's own with the eye's place, way and FOV. The offsets are made up for the test.
void TestCameraView() {
    std::printf("-- camera view\n");
    Arena a;
    const std::uintptr_t kept = a.Function({0x48, 0x8D, 0x81, 0x60, 0x1D, 0x00, 0x00, 0xC3});        // lea rax, [rcx+1D60h]; ret
    const std::uintptr_t last = a.Function({0x48, 0x8D, 0x81, 0xF0, 0x23, 0x00, 0x00, 0xC3});        // last frame's
    const std::uintptr_t adds = a.Function({0x48, 0x8D, 0x81, 0x60, 0x1D, 0x00, 0x00, 0x90, 0xC3});  // goes on past it
    const std::uintptr_t vt = a.Data(40);
    a.Put(vt, adds), a.Put(vt + 8, last), a.Put(vt + 16, kept);
    CHECK_EQ(camera_view::FieldAddressSlot(a, a.module, vt, 0x1D60), std::size_t{16});
    CHECK(Throws([&] { camera_view::FieldAddressSlot(a, a.module, vt, 0x1D70); }));
    a.Put(vt + 24, kept);
    CHECK(Throws([&] { camera_view::FieldAddressSlot(a, a.module, vt, 0x1D60); }));

    // Who gets the eye: code that takes the manager off the controller (+2E0h), never the
    // manager's own methods, which the render view is made through.
    const std::uintptr_t aims = a.Function({0x48, 0x8B, 0x8B, 0xE0, 0x02, 0x00, 0x00,   // mov rcx, [rbx+2E0h]
                                            0x48, 0x8B, 0x01,                           // mov rax, [rcx]
                                            0xFF, 0x90, 0x90, 0x06, 0x00, 0x00, 0xC3});  // call [rax+690h]; ret
    CHECK(camera_view::TakesManagerOffController(a, aims, aims + 16, 0x2E0));
    CHECK(!camera_view::TakesManagerOffController(a, aims, aims + 16, 0x2E8));
    const std::uintptr_t r12 = a.Function({0x49, 0x8B, 0x8C, 0x24, 0xE0, 0x02, 0x00, 0x00,  // mov rcx, [r12+2E0h]
                                           0xFF, 0x90, 0x90, 0x06, 0x00, 0x00, 0xC3});
    CHECK(camera_view::TakesManagerOffController(a, r12, r12 + 14, 0x2E0));
    const std::uintptr_t own = a.Function({0x48, 0x8B, 0x01, 0xFF, 0x90, 0x90, 0x06, 0x00, 0x00,  // the call on itself,
                                           0x48, 0x8B, 0x8B, 0xE0, 0x02, 0x00, 0x00, 0xC3});      // and a load after it
    CHECK(!camera_view::TakesManagerOffController(a, own, own + 9, 0x2E0));
    CHECK(!camera_view::TakesManagerOffController(a, own, own - 9, 0x2E0));

    const float game[9]{16213, -6377, 9404, -5.5f, 62, 0.5f, 111, 7, 8};
    ViewInfoLayout layout;
    layout.location = 0, layout.rotation = 12, layout.fov = 24;
    std::vector<std::uint8_t> out;
    const auto at = [&](std::size_t i) {
        float f;
        std::memcpy(&f, out.data() + i * 4, 4);
        return f;
    };
    camera_view::FromEye(game, sizeof game, layout, false, {16424, -6173, 9424}, {-5.5, 62, 0}, 0, out);
    CHECK(out.size() == sizeof game && at(0) == 16424 && at(1) == -6173 && at(2) == 9424);
    CHECK(at(3) == -5.5f && at(4) == 62 && at(5) == 0 && at(6) == 111 && at(7) == 7 && at(8) == 8);
    camera_view::FromEye(game, sizeof game, layout, false, {1, 2, 3}, {4, 5, 6}, 90, out);
    CHECK(at(6) == 90 && at(7) == 7);
    const double wide[8]{1, 2, 3, 4, 5, 6, 7, 8};
    layout.rotation = 24, layout.fov = 48;
    camera_view::FromEye(wide, sizeof wide, layout, true, {10, 20, 30}, {40, 50, 60}, 0, out);
    double d[8];
    std::memcpy(d, out.data(), sizeof d);
    CHECK(d[0] == 10 && d[2] == 30 && d[3] == 40 && d[5] == 60 && d[6] == 7 && d[7] == 8);

    const profile::Profile p = profile::Parse(
        "schema = 1\n[reticle]\nwidget = \"W_C\"\nheight = \"controller.Height\"\n[first_person]\naim_by_camera_view = true\n", "camera view");
    CHECK(p.firstPerson->aimByCameraView && p.reticle->height && p.reticle->height->text == "controller.Height");
    const profile::Profile plain = profile::Parse("schema = 1\n[reticle]\nwidget = \"W_C\"\n[first_person]\n", "neither");
    CHECK(!plain.firstPerson->aimByCameraView && !plain.reticle->height);
    CHECK(Throws([] { profile::Parse("schema = 1\n[reticle]\nhud = \"H_C\"\nheight = \"controller.Height\"\n", "no widget"); }));
    CHECK(Throws([] {
        profile::RefuseUe3Only(profile::Parse("schema = 1\n[reticle]\nwidget = \"W_C\"\nheight = \"world_info.Height\"\n", "UE3's root"));
    }));
}

// [reticle] height: the shot of a crosshair drawn above the middle. Hogwarts Legacy draws its own
// 0.41667 of the way down, and its GetTargetDestination gave this point from this eye, facing and
// FOV at 5120x1440; a narrower window has a taller view at the same horizontal FOV.
void TestReticleHeight() {
    std::printf("-- reticle height\n");
    const cu::FRotator facing{-6.5, 155.24, 0};
    const cu::FVector eye{16384.87, -6176.14, 9424.21}, shot{15556.93, -5794.40, 9382.81};
    const cu::FVector to{shot.X - eye.X, shot.Y - eye.Y, shot.Z - eye.Z};
    const double length = std::sqrt(to.X * to.X + to.Y * to.Y + to.Z * to.Z);
    const reticle::CleanRay ray = reticle::RayThrough({{}, facing, 1.454}, {2560, 1440 * 0.41667}, 5120, 1440);
    CHECK(ray.valid && !ray.straight);
    CHECK(std::fabs(ray.dir.X - to.X / length) < 1e-3 && std::fabs(ray.dir.Y - to.Y / length) < 1e-3 &&
          std::fabs(ray.dir.Z - to.Z / length) < 1e-3);
    for (const auto& [w, h] : {std::pair{2560.0, 1440.0}, {3440.0, 1440.0}, {5120.0, 1440.0}}) {
        const reticle::CleanRay level = reticle::RayThrough({{}, {0, 0, 0}, 1.0}, {w / 2, h * 0.41667}, w, h);
        CHECK(level.valid && std::fabs(level.dir.Y) < 1e-9);
        CHECK(std::fabs(level.dir.Z / level.dir.X - (0.5 - 0.41667) * 2 * h / w) < 1e-9);
    }
}

// The hit marker is an Image of the HUD, outside the crosshair's widget: moving
// Reticle widgets alone left it at the middle of the screen.
void TestRoboCopProfile() {
    std::printf("-- RoboCop: Rogue City profile\n");
    std::ifstream f(std::filesystem::path(UHT_PROFILES_DIR) / "RoboCop-Win64-Shipping.toml", std::ios::binary);
    CHECK(f.good());
    std::stringstream text;
    text << f.rdbuf();
    const profile::Profile shipped = profile::Parse(text.str(), "RoboCop-Win64-Shipping.toml");
    CHECK(shipped.reticle.has_value());
    if (!shipped.reticle) return;
    CHECK(shipped.reticle->widgets == (std::vector<std::string>{"Reticle", "Image"}));
    CHECK(shipped.reticle->names == (std::vector<std::string>{"WB_*", "Image_DamageDealedIndicator", "ImageDot"}));
    // The gun and arms are drawn at a FOV of their own, kept in a parameter collection: without it
    // the gun slid 2.1 times as far as the world at 32:9.
    CHECK(shipped.weapon.has_value());
    if (!shipped.weapon) return;
    CHECK(shipped.weapon->parts.size() == 1 && shipped.weapon->parts.front().text == "pawn.Mesh");
    CHECK(shipped.weapon->fovCollection == "/Game/Materials/_finalMaterials/Collection/MPC_PaniniFOV.MPC_PaniniFOV");
    CHECK(shipped.weapon->fovParameter == "Scale");
    CHECK(shipped.weapon->viewBone == "Camera" && shipped.weapon->turnBone == "spine_03");
    weapon::CheckUe4(*shipped.weapon, shipped.source);
}

// Glasses, hats and masks, which hiding the head bone leaves drawn at the eye, join the
// hair and robe on the list kept out of the player's own view in first person.
void TestHogwartsLegacyProfile() {
    std::ifstream in(std::filesystem::path(UHT_PROFILES_DIR) / "HogwartsLegacy.toml", std::ios::binary);
    CHECK(in.is_open());
    if (!in) return;
    std::stringstream text;
    text << in.rdbuf();
    const profile::Profile shipped = profile::Parse(text.str(), "HogwartsLegacy.toml");
    CHECK(shipped.firstPerson.has_value());
    if (!shipped.firstPerson) return;
    CHECK(shipped.firstPerson->body.text == "pawn.Mesh" && shipped.firstPerson->bone == "head");
    // ControlRotation has no pitch in this game, so facing it the view could not look up or down.
    CHECK(shipped.firstPerson->facing == profile::FirstPerson::Facing::Camera);
    // Without either of these a spell in first person lands beside the reticle.
    CHECK(shipped.firstPerson->aimByCameraView);
    CHECK(shipped.reticle && shipped.reticle->height && shipped.reticle->height->text == "controller.ReticuleVerticalScreenPosition");
    std::vector<std::string> hidden;
    for (const ue::Path& path : shipped.firstPerson->hideComponents) hidden.push_back(path.text);
    CHECK((hidden == std::vector<std::string>{"pawn.Customization.<SkeletalMeshComponent@Hair>",
                                              "pawn.Customization.<SkeletalMeshComponent@Robe>",
                                              "pawn.Customization.<SkeletalMeshComponent@Glasses>",
                                              "pawn.Customization.<SkeletalMeshComponent@Hat>",
                                              "pawn.Customization.<SkeletalMeshComponent@Mask>"}));
}

// The getter of a Vector2D field with an override, which Wonderlands' AOakPlayerController
// has one of, is told from the setter of the same field and from a getter of one field only.
// The three functions and their field offsets are made up for the test.
void TestStructGetter() {
    std::printf("-- struct getter\n");
    Arena a;
    const std::vector<std::uint8_t> getter{
        0x48, 0x8D, 0x81, 0xA0, 0x05, 0x00, 0x00,  // lea rax, [rcx+5A0h]: the field
        0x48, 0x8D, 0x81, 0xB8, 0x05, 0x00, 0x00,  // lea rax, [rcx+5B8h]: the override
        0x48, 0x8B, 0xC2,                          // mov rax, rdx
        0xC3,                                      // ret
    };
    const std::vector<std::uint8_t> setter{
        0x48, 0x89, 0x91, 0xA0, 0x05, 0x00, 0x00,  // mov [rcx+5A0h], rdx
        0xC3,                                      // ret
    };
    const std::vector<std::uint8_t> plain{
        0xF2, 0x0F, 0x10, 0x81, 0xA0, 0x05, 0x00, 0x00,  // movsd xmm0, [rcx+5A0h]
        0x48, 0x8B, 0xC2,                                // mov rax, rdx
        0xF2, 0x0F, 0x11, 0x02,                          // movsd [rdx], xmm0
        0xC3,                                            // ret
    };
    const std::uintptr_t g = a.Function(getter), s = a.Function(setter), p = a.Function(plain);
    const std::uintptr_t vt = a.Data(32);
    a.Put(vt, s), a.Put(vt + 8, g), a.Put(vt + 16, p);
    std::string why;
    CHECK_EQ(FindStructGetter(a, a, a.module, vt, {0x5A0, 0x5B8}, why), g);
    why.clear();
    // With the one field, the plain getter and the override's both read it.
    CHECK_EQ(FindStructGetter(a, a, a.module, vt, {0x5A0}, why), std::uintptr_t{0});
    CHECK(why.find("2 functions") != std::string::npos);
    why.clear();
    CHECK_EQ(FindStructGetter(a, a, a.module, vt, {0x5A8}, why), std::uintptr_t{0});
    CHECK(why.find("no function") != std::string::npos);
}

void TestCollisionProfile() {
    std::printf("-- collision profile\n");
    const profile::Profile none = profile::Parse("schema = 1\n", "none");
    CHECK(none.collision.enabled && Near(none.collision.radiusCm, 15) && none.collision.channel == 0);
    const profile::Profile set = profile::Parse("schema = 1\n[collision]\nradius_cm = 10\nchannel = 2\n", "set");
    CHECK(set.collision.enabled && Near(set.collision.radiusCm, 10) && set.collision.channel == 2);
    CHECK(!profile::Parse("schema = 1\n[collision]\nenabled = false\n", "off").collision.enabled);
    CHECK(Throws([] { profile::Parse("schema = 1\n[collision]\nradius_cm = 0\n", "zero"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[collision]\nchannel = 40\n", "channel"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[collision]\nskin = 3\n", "unknown"); }));
    CHECK(none.zoom.enabled);
    CHECK(!profile::Parse("schema = 1\n[zoom]\nenabled = false\n", "zoom off").zoom.enabled);
    CHECK(Throws([] { profile::Parse("schema = 1\n[zoom]\nbase = 90\n", "zoom unknown"); }));
}

void TestGameLineHit() {
    std::printf("-- game line hit\n");
    // A 100 cm line along x at GTA III's map coordinates (rig run r6).
    const cameraunlock::unreal::FVector start{80236.0, 93552.0, 3802.0}, end{80336.0, 93552.0, 3802.0};
    const auto at = [](double x, double y) { return cameraunlock::unreal::FVector{x, y, 3802.0}; };
    CHECK(Near(*lean::AlongLine(start, end, at(80266.0, 93552.0)), 30));
    // Off to the side counts only its projection.
    CHECK(Near(*lean::AlongLine(start, end, at(80266.0, 93560.0)), 30));
    // Rounding past either end is held to the line; more than 1 cm past is not a hit on it.
    CHECK(Near(*lean::AlongLine(start, end, at(80235.995, 93552.0)), 0));
    CHECK(Near(*lean::AlongLine(start, end, at(80336.5, 93552.0)), 100));
    CHECK(!lean::AlongLine(start, end, at(80234.0, 93552.0)));
    CHECK(!lean::AlongLine(start, end, at(80338.0, 93552.0)));
    CHECK(!lean::AlongLine(start, end, at(std::numeric_limits<double>::quiet_NaN(), 93552.0)));
    CHECK(Near(*lean::AlongLine(start, start, start), 0));
}

void TestAdsProfile() {
    std::printf("-- ads profile\n");
    CHECK(!profile::Parse("schema = 1\n", "none").ads);
    const profile::Profile lean = profile::Parse("schema = 1\n[ads]\naiming = \"pawn.bIsAiming\"\n", "lean");
    CHECK(lean.ads && lean.ads->aiming.size() == 1 && lean.ads->aiming[0].text == "pawn.bIsAiming");
    // The aim mode is the player's: a profile that names one is refused.
    CHECK(Throws([] { profile::Parse("schema = 1\n[ads]\naiming = \"pawn.ADSOn\"\nmode = \"stock_sights\"\n", "stock"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[ads]\nmode = \"lean_out\"\n", "no path"); }));
    CHECK(lean.adsForwardStopM == 0);
    CHECK(profile::Parse("schema = 1\n[ads]\naiming = \"pawn.A\"\nforward_stop_m = 0.2\n", "stop").adsForwardStopM == 0.2);
    CHECK(Throws([] { profile::Parse("schema = 1\n[ads]\naiming = \"pawn.A\"\nforward_stop_m = 0\n", "stop 0"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[ads]\naiming = \"pawn.A\"\nforward_stop_m = 1.5\n", "stop far"); }));
}

void TestStereoProfile() {
    std::printf("-- [vr]\n");
    CHECK(profile::Parse("schema = 1\n", "none").vr.scale == 1 && profile::Parse("schema = 1\n", "none").vr.off.empty());
    CHECK(profile::Parse("schema = 1\n[vr]\nscale = 2.5\n", "small").vr.scale == 2.5);
    CHECK(profile::Parse("schema = 1\n[vr]\noff = \"it is a pinball table\"\n", "off").vr.off == "it is a pinball table");
    for (const char* bad : {"scale = 0", "scale = -1", "scale = nan", "scale = \"big\"", "off = \"\"", "off = \" \"", "size = 1"})
        CHECK(Throws([&] { profile::Parse(std::string("schema = 1\n[vr]\n") + bad + "\n", bad); }));
    CHECK(profile::Parse("schema = 1\n[vr]\nscale = 1\n", "no glass").vr.glass.empty());
    const auto glass = profile::Parse("schema = 1\n[vr]\nglass = [\"pawn.bScoped\", \"game_state.bA\"]\n", "glass").vr.glass;
    CHECK(glass.size() == 2 && glass[0].text == "pawn.bScoped");
    const std::string scoped = "schema = 1\n[vr]\nglass = [\"pawn.bScoped\"]\n";
    // The zoom of San Andreas's sniper scope belongs in the glass, not in the whole view.
    CHECK(profile::Load(std::filesystem::path(UHT_PROFILES_DIR).wstring(), L"SanAndreas.exe").vr.glass.at(0).text == "pawn.head.bOwnerNoSee");
    CHECK(profile::Load(std::filesystem::path(UHT_PROFILES_DIR).wstring(), L"LibertyCity.exe").vr.glass.at(0).text == "pawn.bHidden");
    CHECK(profile::Load(std::filesystem::path(UHT_PROFILES_DIR).wstring(), L"ViceCity.exe").vr.glass.at(0).text == "pawn.bHidden");
    CHECK(profile::Parse(scoped, "cross").vr.glassCross && !profile::Parse(scoped + "glass_cross = false\n", "no cross").vr.glassCross);
    CHECK(Throws([] { profile::Parse("schema = 1\n[vr]\nglass_cross = false\n", "cross of no glass"); }));
    CHECK(profile::Parse(scoped, "least").vr.glassLeast == vr::Zoom::kGoes && profile::Parse(scoped + "glass_least = 1.14\n", "own least").vr.glassLeast == 1.14);
    for (const char* bad : {"1.0", "1.16", "nan", "\"1.14\""}) CHECK(Throws([&] { profile::Parse(scoped + "glass_least = " + bad + "\n", bad); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[vr]\nglass_least = 1.14\n", "least of no glass"); }));
    const profile::Profile own = profile::Parse(scoped + "own_scope = \"ScopeEffect\"\n", "own scope");
    CHECK(own.vr.ownScope == "ScopeEffect" && profile::Parse(scoped, "no own scope").vr.ownScope.empty());
    profile::RefuseUe3Only(own);
    CHECK(profile::Parse("schema = 1\n[vr]\nown_scope = \"J_Scope\"\n", "own scope without glass").vr.ownScope == "J_Scope");
    for (const char* bad : {"\"\"", "\"pawn.Scope\"", "\"*Scope*\"", "true"}) CHECK(Throws([&] { profile::Parse(scoped + "own_scope = " + bad + "\n", bad); }));
    const std::string lit = "[[follow]]\ncomponent = \"pawn.L\"\naims_in_glass = true\n";
    CHECK(profile::Parse(scoped + lit, "lit").follows[0].aimsInGlass && Throws([&] { profile::Parse("schema = 1\n" + lit, "lit without glass"); }));
    for (const char* bad : {"glass = true", "glass = [1]", "glass = [\"nowhere.bA\"]"})
        CHECK(Throws([&] { profile::Parse(std::string("schema = 1\n[vr]\n") + bad + "\n", bad); }));
    CHECK(profile::Parse("schema = 1\n[vr]\nscale = 1\n", "never flat").vr.flatWhile.empty());
    CHECK(profile::Parse("schema = 1\n[stereo]\nflat_while = [\"pawn.bInMenu\"]\n", "3D's own").vr.flatWhile.empty());
    const profile::Profile lesson = profile::Parse("schema = 1\n[vr]\nflat_while = [\"pawn.Lesson\", \"pawn.bTaught\"]\n", "flat in VR");
    CHECK(lesson.vr.flatWhile.size() == 2 && lesson.vr.flatWhile[0].text == "pawn.Lesson" && lesson.stereo.flatWhile.empty());
    for (const char* bad : {"flat_while = true", "flat_while = []", "flat_while = [1]", "flat_while = [\"nowhere.bA\"]",
                            "flat_while = [\"pawn.bA\"]\n[stereo]\noff = \"why\"", "off = \"why\"\nflat_while = [\"pawn.bA\"]"})
        CHECK(Throws([&] { profile::Parse(std::string("schema = 1\n[vr]\n") + bad + "\n", bad); }));
    CHECK(Throws([] { profile::RefuseUe3Only(profile::Parse("schema = 1\n[vr]\nflat_while = [\"world_info.bA\"]\n", "UE3's root")); }));
    const std::string moved = "schema = 1\n[reticle]\nwidget = [\"Dot_C\", \"Tip_C\"]\nname = \"Middle\"\n[vr]\ncrosshair = ";
    CHECK(!profile::Parse("schema = 1\n[reticle]\nwidget = \"Dot_C\"\n[vr]\nscale = 2\n", "all").vr.crosshair);
    CHECK((*profile::Parse(moved + "[\"Dot_C\", \"Middle\"]\n", "some").vr.crosshair == std::vector<std::string>{"Dot_C", "Middle"}));
    CHECK(profile::Parse(moved + "[]\n", "none").vr.crosshair->empty());
    CHECK(Throws([&] { profile::Parse(moved + "[\"Dot\"]\n", "a name it does not have"); }));
    CHECK((*profile::Parse("schema = 1\n[game]\ncrosshair = \"backend: native/unreal/src/view_hook.cpp: the shot goes to it\"\n[vr]\ncrosshair = [\"Dot_C\"]\n", "no [reticle]").vr.crosshair == std::vector<std::string>{"Dot_C"}));
    CHECK(Throws([] { profile::Parse("schema = 1\n[vr]\ncrosshair = [\"Dot_C\"]\n", "nothing to show the aim"); }));
    {
        const std::string projects = "schema = 1\n[game]\ncrosshair = \"backend: native/unreal/src/view_hook.cpp: the game projects it\"\n";
        const std::string point = "[aim_point]\nfunction = \"/Script/A.B:C\"\ntraced = \"bTrace\"\n";
        CHECK(!profile::Parse(projects, "no aim point").aimPoint);
        const auto p = profile::Parse(projects + point, "aim point").aimPoint;
        CHECK(p && p->function == "/Script/A.B:C" && p->traced == "bTrace");
        CHECK(Throws([&] { profile::Parse("schema = 1\n" + point, "whose crosshair is not on the world"); }));
        CHECK(Throws([&] { profile::Parse(projects + "[reticle]\nwidget = \"Dot_C\"\n" + point, "moved as well"); }));
        CHECK(Throws([&] { profile::Parse(projects + "[aim_point]\nfunction = \"C\"\ntraced = \"bTrace\"\n", "no path"); }));
        CHECK(Throws([&] { profile::Parse(projects + "[aim_point]\nfunction = \"/Script/A.B:C\"\n", "nothing that traces"); }));
    }
    CHECK(!profile::Parse("schema = 1\n[vr]\nscale = 1\n", "no marks").vr.marksBeforeDraw);
    CHECK(profile::Parse("schema = 1\n[vr]\nmarks_before_draw = true\n", "marks").vr.marksBeforeDraw);
    CHECK(profile::Parse("schema = 1\n[vr]\nscale = 1\n", "none late").vr.marksLate.empty());
    CHECK((profile::Parse("schema = 1\n[vr]\nmarks_late = [\"/Script/A.B:C\"]\n", "late").vr.marksLate == std::vector<std::string>{"/Script/A.B:C"}));
    CHECK(profile::Parse("schema = 1\n[vr]\nscale = 1\n", "none by").vr.marksBy.empty());
    CHECK(Throws([&] { profile::Parse("schema = 1\n[vr]\nmarks_by = [\"HUDIconSystem\"]\n", "no path"); }));
    CHECK((profile::Parse("schema = 1\n[vr]\nmarks_by = [\"/Script/A.B\"]\n", "by").vr.marksBy == std::vector<std::string>{"/Script/A.B"}));
    CHECK(!profile::Parse("schema = 1\n[vr]\nscale = 1\n", "no culls").vr.cullsBeforeDraw);
    CHECK(profile::Parse("schema = 1\n[vr]\nculls_before_draw = true\n", "culls").vr.cullsBeforeDraw);
    CHECK(!profile::Parse("schema = 1\n[vr]\nscale = 1\n", "no aim mark").vr.aimMark);
    CHECK(profile::Parse("schema = 1\n[vr]\naim_mark = true\n[absent]\ncrosshair = \"none\"\n", "aim mark").vr.aimMark);
    CHECK(Throws([] { profile::Parse("schema = 1\n[reticle]\nwidget = \"Dot_C\"\n[vr]\naim_mark = true\n", "a crosshair as well"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[game]\ncrosshair = \"backend: native/unreal/src/view_hook.cpp: the shot goes to it\"\n[vr]\naim_mark = true\n", "the backend's as well"); }));
    CHECK(profile::Parse("schema = 1\n", "no ring").vr.AimRing() == 0);
    {
        const auto hands = [](const char* keys) { return profile::Parse(std::string("schema = 1\n[vr]\n") + keys, "hands"); };
        const profile::Vr vr = hands("hands = [\"pawn.Mesh1P\"]\nhands_scale = 2.5\n").vr;
        CHECK(vr.hands.size() == 1 && vr.hands[0].text == "pawn.Mesh1P" && vr.handsScale == 2.5);
        CHECK(hands("scale = 1\n").vr.hands.empty());
        for (const char* bad : {"hands = [\"pawn.Mesh1P\"]\n", "hands_scale = 2\n", "hands = [\"pawn.Mesh1P\"]\nhands_scale = 0\n"})
            CHECK(Throws([&] { hands(bad); }));
        const std::string mask = "schema = 1\n[[follow]]\ncomponent = \"pawn.Mask\"\nlight = false\n[vr]\nhands_scale = 2\nhands = [";
        CHECK(Throws([&] { profile::Parse(mask + "\"pawn.Mask\"]\n", "both"); }));
        CHECK(!Throws([&] { profile::Parse(mask + "\"pawn.Mesh1P\"]\n", "one each"); }));
        CHECK(!Throws([&] { profile::RefuseUe3Only(hands("hands = [\"pawn.Arms\"]\nhands_scale = 2\n")); }));
        CHECK(Throws([&] { profile::RefuseUe3Only(hands("hands = [\"world_info.Arms\"]\nhands_scale = 2\n")); }));
        const std::string anchor = "schema = 1\n[[eye_anchor]]\ncomponent = \"pawn.Mask\"\n[vr]\nhands_scale = 2\nhands = [";
        CHECK(Throws([&] { profile::Parse(anchor + "\"pawn.Mask\"]\n", "both"); }));
        CHECK(!Throws([&] { profile::Parse(anchor + "\"pawn.Mesh1P\"]\n", "one each"); }));
    }
    CHECK(std::fabs(profile::Parse("schema = 1\n[vr]\naim_ring_deg = 4\n", "ring").vr.AimRing() - 0.03492) < 1e-5);
    for (const char* bad : {"0", "0.5", "21", "nan", "\"wide\""})
        CHECK(Throws([&] { profile::Parse(std::string("schema = 1\n[vr]\naim_ring_deg = ") + bad + "\n", bad); }));
    std::printf("-- [stereo]\n");
    const profile::Profile none = profile::Parse("schema = 1\n", "none");
    CHECK(none.stereo.screenM == 1 && none.stereo.off.empty());
    CHECK(profile::Parse("schema = 1\n[stereo]\nscreen_m = 3.5\n", "far").stereo.screenM == 3.5);
    CHECK(profile::Parse("schema = 1\n[stereo]\noff = \"the HUD is in the scene\"\n", "off").stereo.off == "the HUD is in the scene");
    CHECK(none.stereo.flatWhile.empty());
    const profile::Profile menu = profile::Parse("schema = 1\n[stereo]\nflat_while = [\"view_target.CameraComponent\", \"pawn.bInMenu\"]\n", "flat");
    CHECK(menu.stereo.flatWhile.size() == 2 && menu.stereo.flatWhile[0].text == "view_target.CameraComponent");
    CHECK(Throws([] { profile::Parse("schema = 1\n[stereo]\nflat_while = [\"actor.x\"]\n", "t"); }));
    CHECK(!none.stereo.eyeByEye && profile::Parse("schema = 1\n[stereo]\neye_by_eye = true\n", "t").stereo.eyeByEye);
    CHECK(Throws([] { profile::Parse("schema = 1\n[stereo]\neye_by_eye = 1\n", "t"); }));
    CHECK(Throws([] { profile::RefuseUe3Only(profile::Parse("schema = 1\n[stereo]\nflat_while = [\"world_info.bMenu\"]\n", "t")); }));
    CHECK(none.stereo.flatUntilPlay.empty());
    CHECK(profile::Parse("schema = 1\n[stereo]\nflat_until_play = [\"MenuController\"]\n", "t").stereo.flatUntilPlay == std::vector<std::string>{"MenuController"});
    CHECK(Throws([] { profile::Parse("schema = 1\n[stereo]\nflat_until_play = []\n", "t"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[stereo]\nflat_until_play = true\n", "t"); }));
    const profile::Profile mask = profile::Parse("schema = 1\n[stereo]\nwithout = [\"pawn.Mask\"]\n", "without");
    CHECK(none.stereo.without.empty() && mask.stereo.without.size() == 1 && mask.stereo.without[0].text == "pawn.Mask");
    CHECK(Throws([] { profile::Parse("schema = 1\n[stereo]\nwithout = [\"actor.x\"]\n", "t"); }));
    const auto limits = [](const std::string& list) { return profile::Parse("schema = 1\n[stereo]\nengine_limits = [" + list + "]\n", "limits").stereo.engineLimits; };
    CHECK(none.stereo.engineLimits.empty() && limits("\"Pool.Threshold 4000\", \"r.Pool 0.5\"") == std::vector<std::string>({"Pool.Threshold 4000", "r.Pool 0.5"}));
    for (const char* bad : {"\"\"", "\"Pool.Threshold\"", "\"Pool.Threshold 4000 | quit\"", "\"Pool.Threshold=4000\"", "\"Pool.Threshold  4000\"", "4000"})
        CHECK(Throws([&] { limits(bad); }));
    // Without it What Remains of Edith Finch made its pictures anew in every frame in VR, and fell to 11 a second.
    CHECK(profile::Load(std::filesystem::path(UHT_PROFILES_DIR).wstring(), L"FinchGame.exe").stereo.engineLimits == std::vector<std::string>{"RenderTargetPool.Threshold 8000"});
    // Dead Island 2's own LocalPlayer gives the second eye the first one's projection, and 3D went off for it.
    CHECK(profile::Load(std::filesystem::path(UHT_PROFILES_DIR).wstring(), L"DeadIsland-Win64-Shipping.exe").stereo.engineLens && !none.stereo.engineLens);
    // Its HUD was not drawn in 3D: the engine tells it of a frame only where Draw has the viewport its client holds.
    CHECK(profile::Load(std::filesystem::path(UHT_PROFILES_DIR).wstring(), L"DeadIsland-Win64-Shipping.exe").stereo.clientViewport && !none.stereo.clientViewport);
    CHECK(Throws([] { profile::RefuseUe3Only(profile::Parse("schema = 1\n[stereo]\nwithout = [\"world_info.Mask\"]\n", "t")); }));
    for (const char* bad : {"screen_m = 0", "screen_m = -1", "screen_m = inf", "screen_m = nan", "screen_m = \"1\"", "off = \"\"", "off = \" \"", "off = true", "depth = 1"})
        CHECK(Throws([&] { profile::Parse(std::string("schema = 1\n[stereo]\n") + bad + "\n", bad); }));
}

// What is drawn over a view is found by values that are put into the camera's settings, which come out in the view.
void TestEffects() {
    for (const Generation& g : {kUE427, kUE5}) {
        World w(g);
        const DiscoveryResult r = Discover(w.arena, w.arena.module, w.arena);
        CHECK(r.found.has_value());
        if (!r.found) continue;
        const Reflection refl(r.found->objects, r.found->layout);
        const cameraunlock::memory::ProcessMemory mem;
        headset::Effects effects(refl, mem);
        constexpr std::size_t kInView = 0x120, kSettings = 0x20;
        std::vector<std::uint8_t> camera(World::kPostProcess + kSettings), view(0x8000);
        const auto at = [](std::vector<std::uint8_t>& of, std::size_t from) -> float& { return *reinterpret_cast<float*>(of.data() + from); };
        // The engine's part, for a camera whose settings have this weight: it makes a view out of them. Whether that
        // is one that is not to be seen.
        const auto draw = [&](float weight) {
            std::ranges::fill(camera, std::uint8_t{0});
            at(camera, World::kBlendWeight) = weight;
            for (std::size_t i = 0; i < 4; ++i) at(camera, World::kPostProcess + 4 + 4 * i) = 0.5f;
            effects.Plant(reinterpret_cast<std::uintptr_t>(camera.data()));
            std::copy_n(camera.begin() + World::kPostProcess, kSettings, view.begin() + kInView);
            return effects.Quiet(reinterpret_cast<std::uintptr_t>(view.data()));
        };
        const auto drawn = [&](std::size_t i) { return at(view, kInView + 4 + 4 * i); };
        // While one camera blends into another nothing is planted, and the view can be seen, with the game's effects.
        CHECK(!draw(0.5f) && drawn(0) == 0.5f && drawn(3) == 0.5f && at(camera, World::kBlendWeight) == 0.5f);
        CHECK(draw(0.0f) && at(camera, World::kBlendWeight) == 1 && drawn(0) == 0 && drawn(3) == 0);
        // What it was drawn with is not to be had from one with values of ours in it.
        const auto location = reinterpret_cast<std::uintptr_t>(camera.data());
        CHECK(effects.Look(location).drawn.empty());
        // Found, so nothing is planted any more, whatever the weight.
        for (const float weight : {0.0f, 0.5f, 1.0f}) {
            CHECK(!draw(weight) && at(camera, World::kBlendWeight) == weight && drawn(0) == 0 && drawn(3) == 0);
            const eyes::PlayersLook look = effects.Look(location);
            CHECK(std::ranges::equal(look.drawn, std::span(view).subspan(kInView, kSettings)) && look.weight == weight && look.camera == location + World::kPostProcess);
        }
    }
}

// A scope's picture has what the player's own view was drawn with, all of it overridden, and nothing that the game may have
// done away with since. Trepang2's was about a stop and a half darker than the world round it while it had none of the camera's.
void TestViewSettings() {
    std::printf("-- what a scope is exposed and coloured by\n");
    for (const Generation& g : {kUE427, kUE5}) {
        World w(g);
        const DiscoveryResult r = Discover(w.arena, w.arena.module, w.arena);
        CHECK(r.found.has_value());
        if (!r.found) continue;
        const Reflection refl(r.found->objects, r.found->layout);
        const eyes::ViewSettings settings(refl, w.obj["ViewsLook"]);
        using Block = std::array<std::uint8_t, 0x60>;
        alignas(8) Block drawn{}, camera{}, capture{};
        const auto put = [](Block& in, std::size_t at, auto value) { std::memcpy(in.data() + at, &value, sizeof(value)); };
        const auto get = [&]<class T>(const Block& in, std::size_t at, T value) { std::memcpy(&value, in.data() + at, sizeof(value)); return value; };
        put(drawn, 0x04, 11.5f);
        put(drawn, 0x08, std::uint8_t{2});
        put(drawn, 0x09, std::uint8_t{0xFF});
        for (std::size_t i = 0; i < 4 * g.realSize; ++i) drawn[0x10 + i] = static_cast<std::uint8_t>(i + 1);
        put(drawn, 0x30, std::uint64_t{0xDEAD});
        put(drawn, 0x38, std::uint64_t{0xDEAD});
        put(drawn, 0x40, 50.0f);
        put(drawn, 0x44, 3.0f);
        put(drawn, 0x48, std::uint64_t{0xDEAD});
        put(camera, 0x0C, 0.5f);
        put(camera, 0x30, std::uint64_t{0x1234});
        put(camera, 0x48, std::uint64_t{0x5678});
        put(camera, 0x50, std::uint64_t{0x0000000400000003});
        const auto into = reinterpret_cast<std::uintptr_t>(capture.data());
        eyes::PlayersLook look{drawn, reinterpret_cast<std::uintptr_t>(camera.data()), 1};
        settings.Give(look, into);
        CHECK(get(capture, 0x04, 0.0f) == 11.5f && capture[0x08] == 2 && capture[0x09] == 4);
        CHECK(std::equal(drawn.begin() + 0x10, drawn.begin() + 0x10 + 4 * g.realSize, capture.begin() + 0x10));
        // The bias, the method, the saturation and the bool. The camera's colour table is not overridden.
        CHECK(capture[0] == 0x0F && get(capture, 0x30, std::uint64_t{}) == 0 && get(capture, 0x38, std::uint64_t{}) == 0);
        CHECK(get(capture, 0x40, 0.0f) == 0 && get(capture, 0x44, 0.0f) == 0 && get(capture, 0x48, std::uint64_t{}) == 0);
        camera[0] = 0x10;
        look.weight = 0.5f;
        settings.Give(look, into);
        CHECK(capture[0] == 0x3F && get(capture, 0x30, std::uint64_t{}) == 0x1234 && get(capture, 0x0C, 0.0f) == 0.25f);
        look.weight = 0;
        settings.Give(look, into);
        CHECK(capture[0] == 0x0F && get(capture, 0x30, std::uint64_t{}) == 0 && get(capture, 0x0C, 0.0f) == 0);
        look.weight = 1;
        {
            const eyes::ViewSettings::LentMaterials lent(settings, look, into);
            CHECK(get(capture, 0x48, std::uint64_t{}) == 0x5678 && get(capture, 0x50, std::uint64_t{}) == 0x0000000400000003);
        }
        // Whatever becomes of the capture, the camera's list is freed by the camera alone.
        CHECK(get(capture, 0x48, std::uint64_t{}) == 0 && get(capture, 0x50, std::uint64_t{}) == 0 && get(camera, 0x48, std::uint64_t{}) == 0x5678);
        CHECK(settings.Differences(drawn, into).empty());
        CHECK(settings.Differences(drawn, look.camera).find("AutoExposureBias 11.500000 for 0.000000") != std::string::npos);
        CHECK(Throws([&] { eyes::ViewSettings(refl, w.obj["Vector"]); }));
    }
}

// What stands between the player's eye and a scope's view: the pawn, and what hangs on it.
void TestHeldBy() {
    std::printf("-- what a scope does not show\n");
    enum : std::uintptr_t { kPawn = 1, kGun, kSight, kWorld, kPawnRoot = 10, kArm, kGunMesh, kSightMesh, kLoose, kOnComponent };
    const std::map<std::uintptr_t, std::vector<std::uintptr_t>> under = {{kPawnRoot, {kArm, kLoose}}, {kArm, {kGunMesh, kPawnRoot}}, {kGunMesh, {kSightMesh, kOnComponent}}};
    // The sight's is a component of a component, and the loose one has no actor at all.
    const std::map<std::uintptr_t, std::uintptr_t> outers = {{kPawnRoot, kPawn}, {kArm, kPawn}, {kGunMesh, kGun}, {kSightMesh, kSight}, {kOnComponent, kGunMesh}, {kLoose, kWorld}};
    const auto attachedTo = [&](std::uintptr_t c) { return under.contains(c) ? under.at(c) : std::vector<std::uintptr_t>{}; };
    const auto outerOf = [&](std::uintptr_t o) { return outers.contains(o) ? outers.at(o) : std::uintptr_t{0}; };
    const auto isActor = [](std::uintptr_t o) { return o == kPawn || o == kGun || o == kSight; };
    CHECK((eyes::HeldBy(kPawn, kPawnRoot, attachedTo, outerOf, isActor) == std::vector<std::uintptr_t>{kPawn, kGun, kSight}));
    CHECK((eyes::HeldBy(kPawn, 0, attachedTo, outerOf, isActor) == std::vector<std::uintptr_t>{kPawn}));
}

// A scope the game lays over the whole picture weighs nothing while the eyes are drawn, and the game finds it as it left it.
void TestHeldMaterials() {
    std::printf("-- the game's own scope over the headset's view\n");
    struct Entry {
        float weight = 0;
        std::uintptr_t material = 0;
    };
    struct Component {
        std::uint64_t before = 0;
        Entry* data = nullptr;
        std::int32_t count = 0, room = 0;
    };
    enum : std::uintptr_t { kScope = 1, kStealth, kOther };
    std::array<Entry, 3> one{{{0.75f, kScope}, {1, kStealth}, {0, kScope}}};
    std::array<Entry, 2> two{{{1, kOther}, {1, kScope}}};
    Component a{0, one.data(), 3, 3}, b{0, two.data(), 2, 2}, none{}, broken{0, one.data(), 100000, 3};
    const eyes::MaterialList list{offsetof(Component, data), sizeof(Entry), offsetof(Entry, weight), offsetof(Entry, material)};
    const auto at = [](Component& c) { return reinterpret_cast<std::uintptr_t>(&c); };
    const auto scope = [](std::uintptr_t m) { return m == kScope; };
    {
        const eyes::HeldMaterials held(list, {at(a), at(b), at(none), at(broken)}, scope);
        CHECK(held.Any() && one[0].weight == 0 && one[1].weight == 1 && two[0].weight == 1 && two[1].weight == 0);
    }
    CHECK(one[0].weight == 0.75f && one[1].weight == 1 && one[2].weight == 0 && two[1].weight == 1);
    std::array<Entry, 2> twice{{{0, kScope}, {0.7f, kScope}}};
    Component c{0, twice.data(), 2, 2};
    { const eyes::HeldMaterials held(list, {at(c)}, scope); }
    CHECK(twice[0].weight == 0 && twice[1].weight == 0.7f);
    std::array<Entry, 2> moved{{{1, kOther}, {0, kScope}}};
    {
        const eyes::HeldMaterials held(list, {at(a), at(b)}, scope);
        one[0].weight = 0.5f;
        b.data = moved.data();
    }
    {
        eyes::HeldMaterials first(list, {at(a)}, scope);
        const eyes::HeldMaterials second(std::move(first));
        CHECK(!first.Any() && second.Any() && one[0].weight == 0);
    }
    CHECK(one[0].weight == 0.5f && moved[1].weight == 1 && two[1].weight == 0);
    {
        const eyes::HeldMaterials held(list, {at(b)}, scope);
        moved[1].material = kOther;
    }
    CHECK(moved[1].weight == 0);
    CHECK(!eyes::HeldMaterials(list, {at(a)}, [](std::uintptr_t) { return false; }).Any());
}

// A game's gamma slider at 2.78 left a scope at 2.2, and so darker than what was round it.
void TestScopeGamma() {
    std::printf("-- the gamma of what is seen in a scope\n");
    std::array<float, 4> engine{0, 2.78f, 0, 0}, target{7, 7, 0, 7};
    const auto at = [](const std::array<float, 4>& o) { return reinterpret_cast<std::uintptr_t>(o.data()); };
    eyes::FollowGamma(at(engine), 4, at(target), 8);
    CHECK((target == std::array<float, 4>{7, 7, 2.78f, 7}));
    engine[1] = 1.9f;  // moved while the scope is up
    eyes::FollowGamma(at(engine), 4, at(target), 8);
    CHECK((target == std::array<float, 4>{7, 7, 1.9f, 7}));
}

// [stereo] without: what is named, with what is attached to it, is in the player's list and comes out of it again.
void TestLeftOut() {
    std::printf("-- what is left out of 3D\n");
    const std::map<std::uintptr_t, std::vector<std::uintptr_t>> under = {{1, {2, 0, 3}}, {3, {4, 1}}, {5, {5}}};
    const auto attachedTo = [&](std::uintptr_t c) { return under.contains(c) ? under.at(c) : std::vector<std::uintptr_t>{}; };
    CHECK((eyes::WithAttached({1, 5}, attachedTo) == std::vector<std::uintptr_t>{1, 5, 2, 3, 4}));
    CHECK(eyes::WithAttached({}, attachedTo).empty());

    std::set<std::pair<std::uintptr_t, std::uintptr_t>> list;
    std::set<std::uintptr_t> gone;
    bool full = false;
    eyes::PutInList put({
        [&](eyes::Part p) { return !gone.contains(p.object); },
        [&](std::uintptr_t controller, std::uintptr_t component) { return list.contains({controller, component}); },
        [&](std::uintptr_t controller, std::uintptr_t component, std::string& why) {
            if (full) return why = "full", false;
            list.insert({controller, component});
            return true;
        },
        [&](std::uintptr_t controller, std::uintptr_t component) {
            CHECK(!gone.contains(controller) && !gone.contains(component));
            list.erase({controller, component});
        },
    });
    using List = std::set<std::pair<std::uintptr_t, std::uintptr_t>>;
    const eyes::Part me{100, 1}, other{200, 2}, rim{10, 10}, glass{11, 11};
    CHECK(put.Frame(me, {}).empty() && list.empty());
    CHECK(put.Frame(me, {rim, glass}).empty() && (list == List{{100, 10}, {100, 11}}));
    // The game clears the list, and one of them is no longer named.
    list.clear();
    CHECK(put.Frame(me, {rim}).empty() && (list == List{{100, 10}}));
    // Another controller, whose list is another one, and back, with the first one gone meanwhile.
    CHECK(put.Frame(other, {rim}).empty() && (list == List{{200, 10}}));
    gone = {200};
    CHECK(put.Frame(me, {rim}).empty() && (list == List{{100, 10}, {200, 10}}));
    // A part that is gone is not touched, and a new one at its address is a part of its own.
    gone = {10};
    CHECK(put.Frame(me, {}).empty() && list.contains({100, 10}));
    gone.clear(), list.clear();
    CHECK(put.Frame(me, {rim}).empty() && put.Frame(me, {{10, 77}}).empty() && (list == List{{100, 10}}));
    CHECK(put.Frame(me, {}).empty() && list.empty());
    full = true;
    CHECK(put.Frame(me, {rim}) == "full" && put.Ours() == 0 && put.Frame(me, {}).empty() && list.empty());
    // One the game keeps out of the view itself stays out once 3D is off; once the game lets it go, it is ours.
    full = false;
    list = {{100, 10}};
    CHECK(put.Frame(me, {rim, glass}).empty() && put.Ours() == 1 && put.Frame(me, {}).empty() && (list == List{{100, 10}}));
    CHECK(put.Frame(me, {rim}).empty());
    list.clear();
    CHECK(put.Frame(me, {rim}).empty() && put.Ours() == 1 && put.Frame(me, {}).empty() && list.empty());
}

// Edith Finch has no function that says what its menu has vsync at, so VR left it on and waited for the monitor.
void TestUserSettingsRead() {
    std::printf("-- vsync and the frame limit out of the game's user settings\n");
    for (const Generation& g : {kUE427, kUE5, kUE412, kUE49}) {
        World w(g);
        const DiscoveryResult r = Discover(w.arena, w.arena.module, w.arena);
        CHECK(r.found.has_value());
        if (!r.found) continue;
        const Reflection refl(r.found->objects, r.found->layout);
        ue::UserSettings settings(refl);
        const std::uintptr_t engine = w.obj["gameEngine"], kept = w.obj["userSettings"];
        w.arena.Put<std::uint64_t>(engine + 0x48, kept);
        CHECK(!settings.Known() && !settings.At(L"r.VSync"));
        settings.Of(engine);
        CHECK(settings.Known());
        w.arena.Put<std::uint64_t>(engine + 0x48, 0);
        CHECK(!settings.At(L"r.VSync") && !settings.At(L"t.MaxFPS"));  // the engine has not made them yet
        w.arena.Put<std::uint64_t>(engine + 0x48, kept);
        w.arena.Put<std::uint8_t>(kept + 0x28, 0xFD);  // every bit but its own
        CHECK(settings.At(L"r.VSync") == 0.f);
        w.arena.Put<std::uint8_t>(kept + 0x28, 0x02);
        CHECK(settings.At(L"r.VSync") == 1.f && settings.Has(L"r.VSync") && !settings.At(L"r.HZBOcclusion"));
        w.arena.Put<float>(kept + 0x2C, 59.94f);
        CHECK(settings.Has(L"t.MaxFPS") == g.pool);
        CHECK(settings.At(L"t.MaxFPS") == (g.pool ? std::optional(59.94f) : std::nullopt));
    }
}

// What 3D finds in the engine's own objects, each laid out by hand.
void TestStereoEngine() {
    std::printf("-- the engine's parts of 3D\n");
    for (const Generation& g : {kUE427, kUE5, kUE412}) {
        World w(g);
        const DiscoveryResult r = Discover(w.arena, w.arena.module, w.arena);
        CHECK(r.found.has_value());
        if (!r.found) continue;
        const Reflection refl(r.found->objects, r.found->layout);
        std::string why;
        CHECK_EQ(FindViewportShare(refl, why), World::kViewportClient + 8);
        CHECK(why.empty());

        // What an array holds, with the array's flags before it as in UE 5.7, and where nothing says.
        const std::uintptr_t pawn = w.obj.at("TestPawn");
        const auto players = refl.Find(pawn, "Players"), health = refl.Find(pawn, "Health");
        CHECK(players && health);
        if (!players || !health) continue;
        CHECK_EQ(ue::ArrayInner(refl, *players), 0u);
        w.arena.Put<std::uint64_t>(players->addr + g.extra, health->addr);
        CHECK_EQ(ue::ArrayInner(refl, *players), health->addr);
        w.arena.Put<std::uint64_t>(players->addr + g.extra, 1);
        w.arena.Put<std::uint64_t>(players->addr + g.extra + 8, health->addr);
        CHECK_EQ(ue::ArrayInner(refl, *players), health->addr);
    }

    Arena a;
    const std::uintptr_t fn = a.Function({0xC3});
    const std::uintptr_t vt = a.Data(0x20);
    a.Put(vt, fn);
    const auto object = [&](std::size_t size) {
        const std::uintptr_t o = a.Heap(size);
        a.Put(o, vt);
        return o;
    };
    // A LocalPlayer with its reference in it, the node plain or with a vtable of its own, and with it in an array.
    const std::uintptr_t player = object(0x200), state = object(0x40);
    CHECK(!FindViewState(a, a.module, player, 0x28, 0x200));
    const auto reference = [&](std::uintptr_t at, std::size_t element) {
        a.Put(at, vt);
        a.Put(at + 8, state);
        a.Put(at + element, at);
    };
    reference(player + 0x98, 0x10);
    auto slot = FindViewState(a, a.module, player, 0x28, 0x200);
    CHECK(slot && !slot->array && slot->at == 0x98 && slot->SwapAt() == 0xA0 && slot->SwapSize() == 8);
    CHECK(!FindViewState(a, a.module, player, 0x28, 0xBF));
    a.Put(player + 0xA8, std::uintptr_t{0});
    reference(player + 0x98, 0x18);
    slot = FindViewState(a, a.module, player, 0x2C, 0x200);
    CHECK(slot && slot->at == 0x98);
    const std::uintptr_t second = object(0x200), held = a.Heap(0x40);
    reference(held, 0x10);
    a.Put(second + 0x50, held);
    CHECK(!FindViewState(a, a.module, second, 0x28, 0x200));
    a.Put(second + 0x58, std::array<std::int32_t, 2>{1, 4});
    slot = FindViewState(a, a.module, second, 0x28, 0x200);
    CHECK(slot && slot->array && slot->at == 0x50 && slot->SwapAt() == 0x50 && slot->SwapSize() == 16);
    // As Trepang2 has it: the node's links first, the one back to the head of the engine's list.
    a.Put(held + 0x10, std::uintptr_t{0});
    CHECK(!FindViewState(a, a.module, second, 0x28, 0x200));
    a.Put(held + 0x18, vt);
    a.Put(held + 0x20, held);
    slot = FindViewState(a, a.module, second, 0x28, 0x200);
    CHECK(slot && slot->array && slot->at == 0x50);

    // An FViewport's size, and two views' projections and rectangles.
    const std::uintptr_t viewport = object(0x100);
    a.Put(viewport + 0x44, std::array<std::int32_t, 2>{1280, 720});
    CHECK(FindSize(a, viewport, 0x100, 1280, 720) == std::optional<std::size_t>{0x44});
    CHECK(!FindSize(a, viewport, 0x100, 1280, 721) && !FindSize(a, viewport, 0x4B, 1280, 720));
    const std::uintptr_t left = object(0x400), right = object(0x400);
    CHECK(!FindProjection(a, left, 0x400, 4) && !FindProjection(a, left, 0x400, 8));
    a.Put(left + 0x100, std::array<float, 16>{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 5, 6, 7, 1});  // a place, no projection
    a.Put(left + 0x180, std::array<float, 16>{0.75f, 0, 0, 0, 0, 1.5f, 0, 0, 0.01f, 0, 0, 1, 0, 0, 10, 0});
    const auto p = FindProjection(a, left, 0x400, 4);
    CHECK(p && (*p)[0] == 0.75 && (*p)[1] == 1.5 && !FindProjection(a, left, 0x400, 8));
    a.Put(right + 0x208, std::array<double, 16>{0.5, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0, 0, 10, 0});
    const auto wide = FindProjection(a, right, 0x400, 8);
    CHECK(wide && (*wide)[0] == 0.5 && (*wide)[1] == 1);
    CHECK(!FindEyeRects(a, left, right, 0x400, 1280, 720, 1280));
    a.Put(left + 0x24, std::array<std::int32_t, 4>{0, 40, 1280, 680});
    a.Put(right + 0x24, std::array<std::int32_t, 4>{0, 40, 1280, 680});
    CHECK(!FindEyeRects(a, left, right, 0x400, 1280, 720, 1280));
    CHECK((FindEyeRects(a, left, right, 0x400, 1280, 720, 0) == std::array<std::int32_t, 4>{0, 40, 1280, 680}));
    // Four numbers that are the same in both by chance, and as large as a rectangle that would do.
    a.Put(left + 0x60, std::array<std::int32_t, 4>{0, 0, 640, 500});
    a.Put(right + 0x60, std::array<std::int32_t, 4>{0, 0, 640, 500});
    CHECK((FindEyeRects(a, left, right, 0x400, 1280, 720, 0) == std::array<std::int32_t, 4>{0, 40, 1280, 680}));
    a.Put(right + 0x24, std::array<std::int32_t, 4>{1280, 40, 2560, 680});
    CHECK(!FindEyeRects(a, left, right, 0x400, 1280, 720, 0));
    CHECK((FindEyeRects(a, left, right, 0x400, 1280, 720, 1280) == std::array<std::int32_t, 4>{0, 40, 1280, 680}));
    // A camera kept to 4:3 on a 32:9 screen, after the whole screen it was given.
    a.Put(left + 0x24, std::array<std::int32_t, 4>{0, 0, 2560, 720});
    a.Put(right + 0x24, std::array<std::int32_t, 4>{2560, 0, 5120, 720});
    CHECK((FindEyeRects(a, left, right, 0x400, 2560, 720, 2560) == std::array<std::int32_t, 4>{0, 0, 2560, 720}));
    a.Put(left + 0x44, std::array<std::int32_t, 4>{800, 0, 1760, 720});
    a.Put(right + 0x44, std::array<std::int32_t, 4>{3360, 0, 4320, 720});
    CHECK((FindEyeRects(a, left, right, 0x400, 2560, 720, 2560) == std::array<std::int32_t, 4>{800, 0, 1760, 720}));

    // Whose exposure a view has: the third place its state is in, and never one of the view behind it.
    const std::uintptr_t views = object(0x800), others = object(0x800), ours = object(0x40), theirs = object(0x40);
    const auto states = [&](std::initializer_list<std::size_t> at) {
        for (std::size_t i = 0; i < 0x800; i += 8) a.Put(views + i, std::uintptr_t{0}), a.Put(others + i, std::uintptr_t{0});
        for (const std::size_t i : at) a.Put(views + i, ours), a.Put(others + i, theirs);
        return FindExposure(a, views, ours, others, theirs, 0x800);
    };
    CHECK(!states({0x8, 0x120}));
    CHECK(states({0x8, 0x120, 0x3F8}) == std::optional<std::size_t>{0x3F8});
    CHECK(!states({0x8, 0x120, 0x408, 0x520}));
    CHECK(states({0x8, 0x120, 0x3F8, 0x408, 0x520, 0x7F8}) == std::optional<std::size_t>{0x3F8});
    // One that only one of the two has there.
    states({0x8, 0x120});
    a.Put(views + 0x3F8, ours);
    CHECK(!FindExposure(a, views, ours, others, theirs, 0x800));
    a.Put(others + 0x3F8, ours);
    CHECK(!FindExposure(a, views, ours, others, theirs, 0x800));
    // The view state itself, by the reference a player has and by an array of them.
    a.Put(second + 0x100, held);
    CHECK((ViewStateSlot{0x100, true}.Of(a, second) == a.Ptr(held + 8)) && (ViewStateSlot{0x18, false}.Of(a, held) == held));

    // A render target's resource, with the overload that takes a graph first or none.
    const std::uintptr_t resource = object(0x100), rhi = object(0x80);
    a.Put(resource + 0x20, rhi);
    a.Put(resource + 0x28, player);
    a.Put(resource + 0x30, rhi);
    CHECK((ObjectsIn(a, a.module, resource, 0x100) == std::vector<std::uintptr_t>{rhi, player}));
    const auto isRhi = [&](std::uintptr_t p) { return p == rhi; };
    const auto textureOf = [&](std::uintptr_t in) { return FindHeldTexture(a, a.module, in, 0x100, isRhi); };
    CHECK(!textureOf(resource));
    const std::uintptr_t getter = a.Function({0x48, 0x8D, 0x41, 0x08, 0xC3}), targetVt = a.Data(0x40);
    a.Put(targetVt, std::array<std::uintptr_t, 4>{fn, fn, getter, fn});
    a.Put(resource + 0x60, targetVt);
    CHECK(!textureOf(resource));
    a.Put(resource + 0x68, player);
    CHECK(!textureOf(resource));
    a.Put(resource + 0x68, rhi);
    auto t = textureOf(resource);
    CHECK(t && t->held == rhi && t->texture == rhi && t->getters.size() == 1 && t->getters[0].slot == 2 && !t->getters[0].into);
    a.Put(targetVt, std::array<std::uintptr_t, 4>{fn, getter, getter, fn});
    t = textureOf(resource);
    CHECK(t && t->getters.size() == 1 && t->getters[0].slot == 1);
    // In slot 5 the field of Epic's engine is something else.
    a.Put(targetVt, std::array<std::uintptr_t, 6>{fn, fn, fn, fn, fn, getter});
    CHECK(!textureOf(resource));

    // Edith Finch's engine (4.12) holds a pooled target there, with the texture at +8 and again at +10h.
    const auto fieldInside = [&](std::uint8_t at) {
        return a.Function({0x48, 0x8B, 0x41, 0x08, 0x48, 0x85, 0xC0, 0x74, 0x05, 0x48, 0x83, 0xC0, at, 0xC3});
    };
    const std::uintptr_t pooled = object(0x40), toDraw = fieldInside(8);
    a.Put(resource + 0x68, pooled);
    a.Put(targetVt, std::array<std::uintptr_t, 6>{fn, toDraw, toDraw, fieldInside(0x10), fn, getter});
    CHECK(!textureOf(resource));
    a.Put(pooled + 8, rhi);
    a.Put(pooled + 0x10, rhi);
    t = textureOf(resource);
    CHECK(t && t->held == pooled && t->texture == rhi && t->getters.size() == 4);
    if (t && t->getters.size() == 4) {
        const std::array<std::pair<std::size_t, int>, 4> expected{{{1, 8}, {2, 8}, {3, 0x10}, {5, -1}}};
        for (std::size_t i = 0; i < 4; ++i)
            CHECK(t->getters[i].slot == expected[i].first && (t->getters[i].into ? *t->getters[i].into : -1) == expected[i].second);
    }
}

// A block of the test's own memory with a module at its start: code, then vtables and names, then objects.
class Live final : public cameraunlock::memory::Memory {
public:
    Live() {
        const auto base = reinterpret_cast<std::uintptr_t>(bytes_.data());
        module.base = base, module.end = base + 0x2000;
        module.code.push_back({base, base + 0x1000});
        module.readonly.push_back({base + 0x1000, base + 0x2000});
        code_ = base, data_ = base + 0x1000, heap_ = base + 0x2000;
    }
    bool Read(std::uintptr_t addr, void* out, std::size_t size) const override {
        const auto base = reinterpret_cast<std::uintptr_t>(bytes_.data());
        if (addr < base || addr + size > base + bytes_.size()) return false;
        std::memcpy(out, reinterpret_cast<const void*>(addr), size);
        return true;
    }
    template <class T>
    void Put(std::uintptr_t at, const T& v) { std::memcpy(reinterpret_cast<void*>(at), &v, sizeof v); }
    std::uintptr_t Code(std::initializer_list<std::uint8_t> b) {
        std::copy(b.begin(), b.end(), reinterpret_cast<std::uint8_t*>(code_));
        return std::exchange(code_, code_ + 0x20);
    }
    std::uintptr_t Table(const std::vector<std::uintptr_t>& functions) {
        for (std::size_t i = 0; i < functions.size(); ++i) Put(data_ + i * 8, functions[i]);
        return std::exchange(data_, data_ + (functions.size() + 1) * 8);
    }
    std::uintptr_t Text(std::wstring_view s) {
        for (std::size_t i = 0; i < s.size(); ++i) Put(data_ + i * 2, s[i]);
        return std::exchange(data_, data_ + (s.size() + 4) / 4 * 8);
    }
    std::uintptr_t Heap(std::size_t size) { return std::exchange(heap_, heap_ + size); }
    cameraunlock::memory::ModuleMap module;

private:
    alignas(16) std::array<std::uint8_t, 0x40000> bytes_{};
    std::uintptr_t code_, data_, heap_;
};

void TestSharedExposure() {
    std::printf("-- both eyes' exposure from one view's state\n");
    using namespace uht::ue;
    const auto live = std::make_unique<Live>();
    Live& m = *live;
    const std::uintptr_t other = m.Code({0x33, 0xC0, 0xC3});
    const std::uintptr_t adds = m.Code({0xFF, 0x41, 0x18, 0x8B, 0x41, 0x18, 0xC3});                     // inc [rcx+18h]; mov eax,[rcx+18h]; ret
    const std::uintptr_t addsAnew = m.Code({0x8B, 0x41, 0x18, 0xFF, 0xC0, 0x89, 0x41, 0x18, 0xC3});     // mov eax,[rcx+18h]; inc eax; mov [rcx+18h],eax; ret
    const std::uintptr_t addsLocked = m.Code({0xB8, 1, 0, 0, 0, 0xF0, 0x0F, 0xC1, 0x41, 0x18, 0xFF, 0xC0, 0xC3});  // mov eax,1; lock xadd [rcx+18h],eax; inc eax; ret
    // cmp byte ptr [rcx+0B8h],0; jne +9; mov eax,[rcx+18h]; inc eax; mov [rcx+18h],eax; ret; mov eax,1; ret, and one that counts only what has the mark
    const std::uintptr_t addsUnmarked = m.Code({0x80, 0xB9, 0xB8, 0, 0, 0, 0, 0x75, 9, 0x8B, 0x41, 0x18, 0xFF, 0xC0, 0x89, 0x41, 0x18, 0xC3, 0xB8, 1, 0, 0, 0, 0xC3});
    const std::uintptr_t addsMarked = m.Code({0x80, 0xB9, 0xB8, 0, 0, 0, 0, 0x74, 9, 0x8B, 0x41, 0x18, 0xFF, 0xC0, 0x89, 0x41, 0x18, 0xC3, 0xB8, 1, 0, 0, 0, 0xC3});
    const std::uintptr_t answers = m.Code({0x8B, 0x41, 0x18, 0xC3});
    const std::uintptr_t answersElse = m.Code({0x8B, 0x41, 0x1C, 0xC3});
    const std::uintptr_t takes = m.Code({0xFF, 0x49, 0x18, 0x8B, 0x41, 0x18, 0xC3});                    // dec [rcx+18h]; ...
    const auto counts = [&](const std::vector<std::uintptr_t>& functions) {
        const std::uintptr_t o = m.Heap(0x20);
        m.Put(o, m.Table(functions));
        return FindCount(m, m.module, o);
    };
    CHECK(counts({other, adds, takes, answers, other}) == 0x18);
    CHECK(counts({addsAnew, takes, answers}) == 0x18 && counts({addsLocked, takes, answers}) == 0x18);
    CHECK(counts({addsUnmarked, takes, answers}) == 0x18 && !counts({addsMarked, takes, answers}));
    CHECK(!counts({other, takes, adds, answers}) && !counts({adds, takes, answersElse}) && !counts({answers, takes, answers}) && !counts({adds, takes}));

    const std::uintptr_t pooled = m.Table({other, adds, takes, answers, other}), name = m.Text(L"EyeAdaptation"), longer = m.Text(L"EyeAdaptationBuffer");
    const auto target = [&](std::uintptr_t named) {
        const std::uintptr_t o = m.Heap(0x180);
        m.Put(o, pooled), m.Put(o + 0x18, 1), m.Put(o + 0x90, named);
        return o;
    };
    const auto state = [&](std::size_t at, std::uintptr_t a, std::uintptr_t b) {
        const std::uintptr_t o = m.Heap(0x8000);
        m.Put(o + 0x40, target(longer)), m.Put(o + 0x48, target(longer)), m.Put(o + 0x80, target(name));
        m.Put(o + at, a), m.Put(o + at + 8, b);
        return o;
    };
    const auto countOf = [&](std::uintptr_t o) { return m.Or0<std::int32_t>(o + 0x18); };
    const std::array<std::uintptr_t, 4> t{target(name), target(name), target(name), target(name)};
    const std::uintptr_t left = state(0x1230, t[0], t[1]), right = state(0x1230, t[2], t[3]);
    CHECK(FindPooledPair(m, m.module, left, 0x8000, L"EyeAdaptation") == std::optional<std::size_t>{0x1230});
    CHECK(!FindPooledPair(m, m.module, left, 0x1238, L"EyeAdaptation"));

    const auto draw = [&](uht::eyes::SharedExposure& e, int frames) {
        for (int i = 0; i < frames; ++i) e.Share(m, m.module);
    };
    uht::eyes::SharedExposure shared;
    draw(shared, 100);
    CHECK(m.Ptr(right + 0x1230) == t[2]);
    shared.States(left, right);
    draw(shared, 100);
    CHECK(m.Ptr(right + 0x1230) == t[0] && m.Ptr(right + 0x1238) == t[1] && m.Ptr(left + 0x1230) == t[0]);
    CHECK(countOf(t[0]) == 2 && countOf(t[1]) == 2 && countOf(t[2]) == 1 && countOf(t[3]) == 1);
    // One of the left state's made anew, and one of the right's that is not there yet.
    const std::uintptr_t anew = target(name);
    m.Put(left + 0x1238, anew), m.Put(right + 0x1230, std::uintptr_t{0});
    draw(shared, 3);
    CHECK(m.Ptr(right + 0x1238) == anew && countOf(anew) == 2 && !m.Ptr(right + 0x1230) && countOf(t[0]) == 2);
    m.Put(left + 0x1238, t[1]);
    shared.Off();
    draw(shared, 3);
    CHECK(m.Ptr(right + 0x1238) == anew);

    // States that have it in different places.
    const std::uintptr_t elsewhere = state(0x2230, t[2], t[3]);
    uht::eyes::SharedExposure apart;
    apart.States(left, elsewhere);
    draw(apart, 3000);
    CHECK(m.Ptr(elsewhere + 0x2230) == t[2] && m.Ptr(elsewhere + 0x2238) == t[3]);
}

void TestAbsentProfile() {
    std::printf("-- absent\n");
    const profile::Profile none = profile::Parse("schema = 1\n", "none");
    CHECK(none.absent.empty() && profile::OffReason(none, "ads", "stock") == "stock");
    CHECK(none.crosshair.empty());
    // [game] crosshair is kept as written, so the backend can say a "backend:" one is on.
    const profile::Profile placed = profile::Parse(
        "schema = 1\n[game]\nname = \"G\"\nexe = \"G.exe\"\ncrosshair = \"backend: native/unreal/src/view_hook.cpp: projected\"\n", "game crosshair");
    CHECK(placed.crosshair == "backend: native/unreal/src/view_hook.cpp: projected");
    const profile::Profile gr = profile::Parse(
        "schema = 1\n[absent]\nads = \"no sights\"\n\"light-follow\" = \"no torch\"\n", "absent");
    CHECK(profile::OffReason(gr, "ads", "stock") == "no sights");
    CHECK(profile::OffReason(gr, "light-follow", "stock") == "no torch");
    CHECK(profile::OffReason(gr, "head", "stock") == "stock");
    CHECK(Throws([] { profile::Parse("schema = 1\n[absent]\nzoom = \"x\"\n", "unknown feature"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[absent]\nads = \"\"\n", "empty"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[absent]\nads = true\n", "not a string"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[ads]\naiming = \"pawn.A\"\n[absent]\nads = \"x\"\n", "both"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[head]\nenabled = false\n[absent]\nhead = \"x\"\n", "head off"); }));
    CHECK(Throws([] {
        profile::Parse("schema = 1\n[[follow]]\ncomponent = \"pawn.Torch\"\n[absent]\n\"light-follow\" = \"x\"\n", "both light");
    }));
}

void TestNewProfileKeys() {
    std::printf("-- position, zoom base, hotkeys, complex, while_below\n");
    const profile::Profile none = profile::Parse("schema = 1\n", "none");
    CHECK(none.position.horizon && !none.zoom.base && none.hotkeys.toggle.empty() && !none.collision.complex);
    const profile::Profile p = profile::Parse("schema = 1\n[position]\nbasis = \"view\"\n[zoom]\nbase = \"pawn.DefaultFOV\"\n[hotkeys]\ntoggle = \"Home\"\nyaw_mode = \"Ctrl+Alt+H\"\n[collision]\ncomplex = true\n[[gate]]\nkind = \"while_below\"\npath = \"camera_manager.CameraCache.POV.Rotation.Pitch\"\nvalue = -89\n", "keys");
    CHECK(!p.position.horizon && p.zoom.base && p.zoom.base->text == "pawn.DefaultFOV");
    CHECK(p.hotkeys.toggle == "Home" && p.hotkeys.cycleTrackingMode.empty() && p.hotkeys.yawMode == "Ctrl+Alt+H");
    CHECK(p.collision.complex && p.gates.size() == 1 && p.gates[0].kind == profile::Gate::Kind::WhileBelow && Near(p.gates[0].value, -89));
    CHECK(Throws([] { profile::Parse("schema = 1\n[position]\nbasis = \"body\"\n", "basis"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[hotkeys]\ngrab = \"G\"\n", "hotkey"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[[gate]]\nkind = \"while_below\"\npath = \"pawn.X\"\n", "no value"); }));
    CHECK(!profile::Parse("schema = 1\n[[follow]]\ncomponent = \"pawn.L\"\n", "follow").lightMultiplier);
}

void TestReticleNames() {
    std::printf("-- reticle by name\n");
    const profile::Profile p = profile::Parse("schema = 1\n[reticle]\nname = [\"Crosshair\", \"LookAtObjectName\"]\nwithin = \"WG_PlayerHUD_C\"\n", "names");
    CHECK(p.reticle && p.reticle->widgets.empty() && p.reticle->names.size() == 2 && p.reticle->within == "WG_PlayerHUD_C");
    const profile::Profile both = profile::Parse("schema = 1\n[reticle]\nwidget = \"Image\"\nname = \"Crosshair\"\n", "both");
    CHECK(both.reticle && both.reticle->widgets.size() == 1 && both.reticle->names.size() == 1);
    CHECK(Throws([] { profile::Parse("schema = 1\n[reticle]\nholder = \"H\"\nproperty = \"P\"\nname = \"X\"\n", "held and named"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[reticle]\nholder = \"H\"\nproperty = \"P\"\nwithin = \"X\"\n", "held within"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[reticle]\nwithin = \"X\"\n", "within alone"); }));
}

void TestHideWhileTurned() {
    std::printf("-- hide while turned\n");
    const std::string head = "schema = 1\n[[hide_while_turned]]\n";
    const profile::Profile p = profile::Parse(
        head + "mesh = \"pawn.<BPC_FP_SkeletalMesh_C>\"\nbones = [\"ShoulderPart1_R\", \"ShoulderPart1_L\"]\n"
               "attached = [\"SM_*_ShoulderArmor_*\"]\nbeyond_deg = 10\n",
        "hide");
    CHECK(p.hideWhileTurned.size() == 1 && p.hideWhileTurned[0].mesh.text == "pawn.<BPC_FP_SkeletalMesh_C>");
    CHECK(p.hideWhileTurned[0].bones == std::vector<std::string>({"ShoulderPart1_R", "ShoulderPart1_L"}));
    CHECK(p.hideWhileTurned[0].attached == std::vector<std::string>({"SM_*_ShoulderArmor_*"}));
    CHECK(p.hideWhileTurned[0].beyondDeg == 10);
    const profile::Profile bonesOnly =
        profile::Parse(head + "mesh = \"pawn.Mesh\"\nbones = [\"A\"]\nbeyond_deg = 2\n", "bones only");
    CHECK(bonesOnly.hideWhileTurned[0].attached.empty() && bonesOnly.hideWhileTurned[0].beyondDeg == 2);
    CHECK(profile::Parse("schema = 1\n", "none").hideWhileTurned.empty());
    // Each of these is right but for the one thing its name says.
    const auto bad = [&](const std::string& body, const char* what) {
        return Throws([&] { profile::Parse(head + body, what); });
    };
    CHECK(bad("bones = [\"A\"]\nbeyond_deg = 10\n", "no mesh"));
    CHECK(bad("mesh = \"pawn.Mesh\"\nbeyond_deg = 10\n", "nothing to hide"));
    CHECK(bad("mesh = \"pawn.GetMesh()\"\nbones = [\"A\"]\nbeyond_deg = 10\n", "a call"));
    CHECK(bad("mesh = \"pawn.Mesh\"\nbones = [\"\"]\nbeyond_deg = 10\n", "empty bone"));
    CHECK(bad("mesh = \"pawn.Mesh\"\nattached = [\"\"]\nbeyond_deg = 10\n", "empty pattern"));
    CHECK(bad("mesh = \"pawn.Mesh\"\nbones = [\"A\"]\n", "no beyond_deg"));
    CHECK(bad("mesh = \"pawn.Mesh\"\nbones = [\"A\"]\nbeyond_deg = 1.5\n", "under the show margin"));
    CHECK(bad("mesh = \"pawn.Mesh\"\nbones = [\"A\"]\nbeyond_deg = 90\n", "90"));
    CHECK(bad("mesh = \"pawn.Mesh\"\nbones = [\"A\"]\nbeyond_deg = 10\nbeyond = 5\n", "unknown key"));
}

void TestEyeFollowers() {
    std::printf("-- eye parameter and eye anchor\n");
    const profile::Profile p = profile::Parse(
        "schema = 1\n[[eye_parameter]]\nmaterial = \"pawn.NewVar\"\nparameter = \"Param\"\n"
        "[[eye_anchor]]\ncomponent = \"<tutorial3_C>.renderThing\"\npresent_while = \"pawn.NewVar\"\n", "eye");
    CHECK(p.eyeParameters.size() == 1 && p.eyeParameters[0].material.text == "pawn.NewVar" && p.eyeParameters[0].parameter == "Param");
    CHECK(p.eyeAnchors.size() == 1 && p.eyeAnchors[0].component.anyRoot && p.eyeAnchors[0].component.root == "tutorial3_C");
    CHECK(p.eyeAnchors[0].presentWhile && p.eyeAnchors[0].presentWhile->text == "pawn.NewVar");
    CHECK(!profile::Parse("schema = 1\n[[eye_anchor]]\ncomponent = \"pawn.X\"\n", "no while").eyeAnchors[0].presentWhile);
    CHECK(profile::Parse("schema = 1\n", "none").eyeParameters.empty());
    CHECK(Throws([] { profile::Parse("schema = 1\n[[eye_parameter]]\nmaterial = \"pawn.NewVar\"\n", "no parameter"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[[eye_parameter]]\nparameter = \"Param\"\n", "no material"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[[eye_parameter]]\nmaterial = \"pawn.NewVar\"\nparameter = \"A.B\"\n", "dotted"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[[eye_parameter]]\nmaterial = \"pawn.NewVar\"\nparameter = \"Par\xc3\xa4m\"\n", "not ascii"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[[eye_anchor]]\ncomponent = \"<tutorial3_C>\"\n", "root alone"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[[eye_anchor]]\ncomponent = \"pawn.GetThing()\"\n", "a call"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[[eye_anchor]]\ncomponent = \"pawn.X\"\nradius = 3\n", "unknown key"); }));
    CHECK(Throws([] { ParsePath("pawn.NewVar:Object"); }));
    CHECK(Throws([] { ParsePath("pawn.NewVar:"); }));
    CHECK(Throws([] { ParsePath("pawn.{A|B}:BoolProperty"); }));
    CHECK(Throws([] { ParsePath("pawn.Get():BoolProperty"); }));
}

void TestForeground() {
    std::printf("-- foreground\n");
    namespace fg = foreground;
    // Measured in Tiny Tina's Wonderlands down an SMG's sights, 16:9: the world
    // projection's m00 1.3333 and the weapon's 1.9669
    // (tiny-tinas-wonderlands-headtracking's notes:835-856).
    auto perspective = [](double m00, double aspect) {
        std::array<float, 16> m{};
        m[0] = static_cast<float>(m00), m[5] = static_cast<float>(m00 * aspect), m[11] = 1, m[14] = 10;
        return m;
    };
    const auto world = perspective(1.3333, 16.0 / 9), weapon = perspective(1.9669, 16.0 / 9);
    CHECK(fg::IsPerspective(world.data()) && fg::IsPerspective(weapon.data()));
    std::array<float, 16> rotation{};
    rotation[2] = 1, rotation[4] = 1, rotation[9] = 1, rotation[15] = 1;
    CHECK(!fg::IsPerspective(rotation.data()));
    // At the hip the world is drawn at 90 and the weapon at 77 degrees.
    CHECK(fg::IsForegroundOf({1, 16.0 / 9, 0, 0}, {1.2572, 1.2572 * 16 / 9, 0, 0}, 90, 77));
    CHECK(!fg::IsForegroundOf({1, 16.0 / 9, 0, 0}, {1.2572, 1.2572 * 16 / 9, 0, 0}, 90, 80));
    CHECK(!fg::IsForegroundOf({1, 16.0 / 9, 0, 0}, {1.2572, 1.2572 * 4 / 3, 0, 0}, 90, 77));
    // MaintainYFOV on UE4 at 32:9: FOV and ForegroundFOV are vertical, m11 = 1 / tan(v / 2)
    // and m00 is m11 over the aspect. The weapon is still as much narrower on both axes.
    {
        const double kHalf = 3.14159265358979323846 / 360.0, aspect = 32.0 / 9;
        const double worldM11 = 1 / std::tan(70 * kHalf), weaponM11 = 1 / std::tan(55 * kHalf);
        CHECK(fg::IsForegroundOf({worldM11 / aspect, worldM11, 0, 0}, {weaponM11 / aspect, weaponM11, 0, 0}, 70, 55));
        CHECK(!fg::IsForegroundOf({worldM11 / aspect, worldM11, 0, 0}, {weaponM11 / aspect, weaponM11, 0, 0}, 70, 58));
    }

    // Head turned right and up: the clean aim is left of and below the middle.
    const fg::Dir aim = fg::CleanAimInView({0, 40, 0}, {5, 52, 0});
    CHECK(aim.x < 0 && aim.y < 0 && aim.z > 0.9);
    const fg::Lens w = fg::LensOf(world.data()), g = fg::LensOf(weapon.data());
    const auto turn = fg::Correction(aim, w, g);
    CHECK(turn.has_value());
    const fg::Dir to = fg::Apply(*turn, aim);
    CHECK(Near(std::sqrt(to.x * to.x + to.y * to.y + to.z * to.z), 1));
    // Uncorrected the weapon puts the aim further out than the world does.
    CHECK(std::abs(g.m00 * aim.x / aim.z) > std::abs(w.m00 * aim.x / aim.z) + 0.01);
    CHECK(Near(g.m00 * to.x / to.z, w.m00 * aim.x / aim.z) && Near(g.m11 * to.y / to.z, w.m11 * aim.y / aim.z));
    // Put in front of the weapon's matrix, the aim projects where the world's does.
    auto moved = weapon;
    fg::Prepend(*turn, moved.data());
    auto project = [](const std::array<float, 16>& m, const fg::Dir& d, int axis) {
        const double v[4] = {d.x, d.y, d.z, 1};
        double c = 0, ww = 0;
        for (int n = 0; n < 4; ++n) c += v[n] * m[n * 4 + axis], ww += v[n] * m[n * 4 + 3];
        return c / ww;
    };
    CHECK(std::abs(project(moved, aim, 0) - project(world, aim, 0)) < 1e-4);
    CHECK(std::abs(project(moved, aim, 1) - project(world, aim, 1)) < 1e-4);
    // No turn of the head, no turn of the weapon.
    const auto none = fg::Correction(fg::CleanAimInView({3, 70, 0}, {3, 70, 0}), w, g);
    CHECK(none && Near(none->q[0][0], 1) && Near(none->q[1][1], 1) && Near(none->q[2][2], 1) && Near(none->q[0][2], 0));
    // Behind the eye there is nothing to line up.
    CHECK(!fg::Correction({0, 0, -1}, w, g));
}

void TestHead() {
    std::printf("-- head\n");
    namespace cu = ::cameraunlock::unreal;
    CHECK(!profile::Parse("schema = 1\n", "none").head);
    const profile::Profile d = profile::Parse("schema = 1\n[head]\n", "defaults");
    CHECK(d.head && d.head->mesh.text == "pawn.Mesh" && d.head->bone == "head" && d.head->neck.empty());
    CHECK(Near(d.head->neckShare, 0.4) && Near(d.head->multiplier, 1));
    const profile::Profile p = profile::Parse(
        "schema = 1\n[head]\nmesh = \"pawn.CharacterMesh0\"\nbone = \"Head\"\nneck = \"neck_01\"\nneck_share = 0.5\nmultiplier = 1.2\n", "set");
    CHECK(p.head && p.head->mesh.text == "pawn.CharacterMesh0" && p.head->bone == "Head" && p.head->neck == "neck_01");
    CHECK(Near(p.head->neckShare, 0.5) && Near(p.head->multiplier, 1.2));
    CHECK(!profile::Parse("schema = 1\n[head]\nenabled = false\n", "off").head);
    // Hair and glasses attached to the head are placed again once it has turned.
    CHECK(d.head->pieces.empty());
    const profile::Profile worn = profile::Parse("schema = 1\n[head]\npieces = [\"pawn.Hair\", \"pawn.<SkeletalMeshComponent@Glasses>\"]\n", "pieces");
    CHECK(worn.head->pieces.size() == 2 && worn.head->pieces[1].text == "pawn.<SkeletalMeshComponent@Glasses>");
    CHECK(Throws([] { profile::Parse("schema = 1\n[head]\npieces = [\"<SkeletalMeshComponent@Hair>\"]\n", "no root"); }));
    // The engine rounds the place each time it is written. The game's own is written every time, so it never wanders,
    // until the game moves the piece itself or another takes its place.
    follow::Seat seat;
    const follow::Relative worn0{{1, 2, 3}, {0, 90, 0}};
    follow::Relative held = worn0;
    for (int i = 0; i < 1000; ++i) {
        held = seat.Own(0x1000, held);
        CHECK(held.location.X == 1 && held.rotation.Yaw == 90);
        held.location.X += 0.03;
        held.rotation.Yaw += 0.01;
        seat.Wrote(held);
    }
    CHECK(seat.Own(0x1000, {{5, 2, 3}, {0, 90, 0}}).location.X == 5);
    seat.Wrote({{5, 2, 3}, {0, 90, 0}});
    CHECK(seat.Own(0x2000, {{5, 2, 3}, {0, 45, 0}}).rotation.Yaw == 45);
    CHECK(d.head->camera && !profile::Parse("schema = 1\n[head]\ncamera = false\n", "camera").head->camera);
    CHECK(Throws([] { profile::Parse("schema = 1\n[head]\nneck_share = 1.5\n", "share"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[head]\nmultiplier = 0\n", "multiplier"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[head]\nbones = \"x\"\n", "unknown key"); }));

    // Laid on the facing: a yaw is about world up, whichever way the body faces.
    const cu::FRotator yawed = cu::QuatToRotator(head_bones::WorldTurn(90, 30, 0, 0, 1));
    CHECK(Near(yawed.Yaw, 30) && Near(yawed.Pitch, 0) && Near(yawed.Roll, 0));
    // A pitch is about the body's own right, so facing +Y it tips the head over the Y axis.
    const cu::FVector nose = cu::QuatRotateVec(head_bones::WorldTurn(90, 0, 20, 0, 1), {0, 1, 0});
    CHECK(Near(nose.X, 0) && Near(nose.Z, std::sin(20 * 3.14159265358979 / 180)));
    // A roll tilts the head the way it tilts the view.
    const uht::Rot view = uht::pose::ApplyRotation({0, 0, 0}, {0, 0, 20, 0, 0, 0}, true);
    CHECK(Near(cu::QuatToRotator(head_bones::WorldTurn(0, 0, 0, 20, 1)).Roll, view.roll));
    // Held to a neck's limits, after the multiplier.
    CHECK(Near(cu::QuatToRotator(head_bones::WorldTurn(0, 60, 0, 0, 2)).Yaw, head_bones::kYawLimit));
    CHECK(Near(cu::QuatToRotator(head_bones::WorldTurn(0, 0, -70, 0, 1)).Pitch, -head_bones::kDownLimit));
    CHECK(Near(cu::QuatToRotator(head_bones::WorldTurn(0, 0, 70, 0, 1)).Pitch, head_bones::kUpLimit));

    // Each split screen player's mesh keeps its own turn, until it is not asked for in a while.
    head::Requests wants;
    const cu::FQuat4d left = cu::QuatFromEulerDeg(0, 25, 0), right = cu::QuatFromEulerDeg(0, -25, 0);
    const cu::FVector still{0, 0, 0};
    wants.Set(0x1000, left, {-20, 5, 0}, 1000);
    wants.Set(0x2000, right, still, 1000);
    CHECK(wants.Find(0x1000, 1010) && Near(cu::QuatToRotator(wants.Find(0x1000, 1010)->turn).Yaw, 25));
    CHECK(wants.Find(0x2000, 1010) && Near(cu::QuatToRotator(wants.Find(0x2000, 1010)->turn).Yaw, -25));
    CHECK(Near(wants.Find(0x1000, 1010)->lean.X, -20) && Near(wants.Find(0x1000, 1010)->lean.Y, 5));
    CHECK(Near(wants.Find(0x2000, 1010)->lean.X, 0));
    CHECK(!wants.Find(0x3000, 1010));
    wants.Set(0x2000, right, still, 1200);
    CHECK(!wants.Find(0x1000, 1000 + head::Requests::kStaleMs + 1) && wants.Find(0x2000, 1000 + head::Requests::kStaleMs + 1));
    // The bones found for a mesh stay with it; a mesh past the most kept takes the place of the one asked for longest ago.
    wants.Find(0x2000, 1200)->head = 3;
    wants.Set(0x2000, left, still, 1300);
    CHECK(wants.Find(0x2000, 1300)->head == 3);
    for (std::uintptr_t m = 0; m < head::Requests::kMost - 1; ++m) wants.Set(0x9000 + m, left, still, 1300);
    CHECK(!wants.Find(0x1000, 1000) && wants.Find(0x2000, 1300) && wants.Find(0x9000, 1300)->head == -1);

    // A mesh turned -90 about Z sees a world yaw as the same yaw about its own up.
    const cu::FQuat4d mesh = cu::QuatFromEulerDeg(0, -90, 0);
    CHECK(Near(cu::QuatToRotator(head_bones::InComponent(cu::QuatFromEulerDeg(0, 30, 0), mesh)).Yaw, 30));

    // root(0) -> spine(1) -> neck(2) -> head(3) -> eye(4); hand(5) under the spine.
    std::vector<head_bones::Xf> pose = {
        {{0, 0, 0, 1}, {0, 0, 0}}, {{0, 0, 0, 1}, {0, 0, 100}}, {{0, 0, 0, 1}, {0, 0, 150}},
        {{0, 0, 0, 1}, {0, 0, 160}}, {{0, 0, 0, 1}, {10, 0, 165}}, {{0, 0, 0, 1}, {20, 30, 120}},
    };
    const std::vector<int> parent = {-1, 0, 1, 2, 3, 1};
    const std::vector<head_bones::Xf> before = pose;
    const std::vector<bool> moved = head_bones::TurnNeckAndHead(pose, parent, 2, 3, cu::QuatFromEulerDeg(0, 90, 0), 0.4);
    CHECK(!moved[0] && !moved[1] && moved[2] && moved[3] && moved[4] && !moved[5]);
    // The neck turns in place by 40%; the head ends up turned by the whole 90.
    CHECK(Near(pose[2].t.Z, 150) && Near(cu::QuatToRotator(pose[2].q).Yaw, 36));
    CHECK(Near(cu::QuatToRotator(pose[3].q).Yaw, 90));
    // The head sits straight above the neck, so a yaw keeps its place; the eye
    // in front of it swings round to the side.
    CHECK(Near(pose[3].t.X, 0) && Near(pose[3].t.Y, 0) && Near(pose[3].t.Z, 160));
    CHECK(Near(pose[4].t.X, 0) && Near(pose[4].t.Y, 10) && Near(pose[4].t.Z, 165));
    CHECK(Near(pose[5].t.X, before[5].t.X) && Near(pose[5].t.Y, before[5].t.Y));
}

// [first_person] third_person_while: of two live passages, only the one that has
// the character gives the view back, and one that merely exists never does.
void TestThirdPersonWhile(const Generation& g) {
    std::printf("-- third_person_while, %s\n", g.label);
    namespace cu = ::cameraunlock::unreal;
    World w(g);
    const DiscoveryResult r = Discover(w.arena, w.arena.module, w.arena);
    CHECK(r.found.has_value());
    if (!r.found) return;
    const Reflection refl(r.found->objects, r.found->layout);
    PathReader reader(refl, [](std::uintptr_t, std::uintptr_t, std::uint8_t*) {}, [] { return 0.0; });
    // Two passages of one class, TestPawn, each with the character it has in Weapon.
    const std::uintptr_t inUse = w.obj.at("pawn"), idle = w.obj.at("weapon"), hero = w.obj.at("input");
    const std::uintptr_t passageClass = w.arena.Or0<std::uint64_t>(inUse + kHeaderClass);
    w.arena.Put<std::uint64_t>(idle + kHeaderClass, passageClass);
    const auto has = [&](std::uintptr_t passage, std::uintptr_t character) {
        w.arena.Put<std::uint64_t>(passage + 0x308, character);
    };
    has(idle, 0);
    has(inUse, 0);
    const profile::Profile p = profile::Parse(
        "schema = 1\n[first_person]\nthird_person_while = [\"<TestPawn>.Weapon\", \"pawn.Mode\"]\n", "passages");
    const std::vector<ue::Path>& paths = p.firstPerson->thirdPersonWhile;
    CHECK_EQ(paths.size(), std::size_t{2});
    first_person::ThirdPersonWhile passages(refl, reader, paths);
    std::int64_t now = 0;
    const auto pass = [&] {
        now += cu::kSweepAgainUs + cu::kSweepFrameUs;
        passages.Sweep([&] { return now; });
    };
    std::string ended;
    const auto holdingFor = [&](std::uintptr_t pawn) {
        return passages.Holding(pawn, [&](const ue::Path&) { return hero; }, [&] { return ended; });
    };
    const auto holding = [&] { return holdingFor(hero); };
    w.arena.Put<std::int32_t>(hero + 0x40, 0);

    has(inUse, hero);
    CHECK(holding() == nullptr);  // not looked for yet
    has(inUse, 0);
    pass();
    CHECK(holding() == nullptr);
    has(inUse, hero);
    CHECK(holding() == &paths[0]);
    has(inUse, 0);
    has(idle, hero);
    CHECK(holding() == &paths[0]);
    // Another character's passage is not this one's.
    has(idle, passageClass);
    CHECK(holding() == nullptr);
    has(idle, hero);
    pass();
    CHECK(holding() == &paths[0]);
    // Destroyed with the character still in it: its slot is another object's.
    const auto index = w.arena.Or0<std::int32_t>(idle + kUObjectIndex);
    w.arena.Put<std::int32_t>(idle + kUObjectIndex, index + 1);
    CHECK(holding() == nullptr);
    w.arena.Put<std::int32_t>(idle + kUObjectIndex, index);
    // One of a subclass counts, and one of another class in the same slot does not.
    const std::uintptr_t other = w.arena.Or0<std::uint64_t>(hero + kHeaderClass);
    const std::uintptr_t otherSuper = w.arena.Or0<std::uint64_t>(other + g.super);
    w.arena.Put<std::uint64_t>(idle + kHeaderClass, other);
    pass();
    pass();
    CHECK(holding() == nullptr);
    w.arena.Put<std::uint64_t>(other + g.super, passageClass);
    pass();
    CHECK(holding() == &paths[0]);
    w.arena.Put<std::uint64_t>(other + g.super, otherSuper);
    w.arena.Put<std::uint64_t>(idle + kHeaderClass, passageClass);
    has(idle, 0);
    pass();

    // Dead in a passage that goes on naming the character: over for good, through
    // the respawn, later passes and another player's look, until it is cleared.
    has(idle, hero);
    CHECK(holding() == &paths[0]);
    ended = "dead";
    CHECK(holding() == nullptr);
    ended.clear();
    CHECK(holding() == nullptr);
    pass();
    CHECK(holdingFor(passageClass) == nullptr);
    CHECK(holding() == nullptr);
    // Another passage still counts meanwhile.
    has(inUse, hero);
    CHECK(holding() == &paths[0]);
    has(inUse, 0);
    CHECK(holding() == nullptr);
    has(idle, 0);
    CHECK(holding() == nullptr);
    has(idle, hero);
    CHECK(holding() == &paths[0]);
    has(idle, 0);
    // A death outside a passage ends none.
    ended = "dead";
    CHECK(holding() == nullptr);
    ended.clear();
    has(idle, hero);
    CHECK(holding() == &paths[0]);
    has(idle, 0);

    // A path from the character itself holds while it reads truthy.
    w.arena.Put<std::int32_t>(hero + 0x40, 1);
    CHECK(holding() == &paths[1]);
    w.arena.Put<std::int32_t>(hero + 0x40, 0);
    CHECK(holding() == nullptr);

    CHECK(profile::Parse("schema = 1\n[first_person]\n", "none").firstPerson->thirdPersonWhile.empty());
    CHECK(Throws([] { profile::Parse("schema = 1\n[first_person]\nthird_person_while = [\"<TestPawn>\"]\n", "exists"); }));
    const std::string dead = "schema = 1\n[[gate]]\nkind = \"while_true\"\npath = \"pawn.Mode\"\nreason = \"dead\"\n[first_person]\n";
    const std::string whilePawn = "third_person_while = [\"pawn.Mode\"]\n";
    CHECK_EQ(profile::Parse(dead + whilePawn + "third_person_until = [\"dead\"]\n", "until").firstPerson->thirdPersonUntil.size(),
             std::size_t{1});
    CHECK(Throws([&] { profile::Parse(dead + whilePawn + "third_person_until = [\"gone\"]\n", "no such gate"); }));
    CHECK(Throws([&] { profile::Parse(dead + "third_person_until = [\"dead\"]\n", "nothing to end"); }));
}

// [first_person] turn_body_except: the bone the game's camera hangs from keeps
// its place while the body turns, so the view does not feed itself.
void TestTurnBodyExcept() {
    std::printf("-- turn_body_except\n");
    namespace cu = ::cameraunlock::unreal;
    const char* yaw = "schema = 1\n[first_person]\nturn_body_yaw = 0\n";
    const profile::Profile p = profile::Parse((std::string(yaw) + "turn_body_except = [\"camera_game\"]\n").c_str(), "except");
    CHECK(p.firstPerson->turnBodyExcept == std::vector<std::string>{"camera_game"});
    CHECK(profile::Parse(yaw, "none").firstPerson->turnBodyExcept.empty());
    CHECK(Throws([] { profile::Parse("schema = 1\n[first_person]\nturn_body_except = [\"camera_game\"]\n", "no turn"); }));
    CHECK(Throws([&] { profile::Parse((std::string(yaw) + "turn_body_except = [\"\"]\n").c_str(), "no name"); }));

    // origin(0) hip(1) head(2) camera_game(3) and a bone below it(4).
    skeleton::Skeleton s;
    s.names = {"origin", "hip", "head", "camera_game", "camera_tip"};
    s.parent = {-1, 0, 1, 0, 3};
    s.bones = 5;
    const std::vector<head_bones::Xf> rest = {
        {{0, 0, 0, 1}, {0, 0, 0}},   {{0, 0, 0, 1}, {0, 0, 104}}, {{0, 0, 0, 1}, {5, 0, 170}},
        {{0, 0, 0, 1}, {3, 0, 176}}, {{0, 0, 0, 1}, {9, 0, 176}},
    };
    const cu::FQuat4d turn = cu::QuatFromEulerDeg(0, 90, 0);
    std::vector<head_bones::Xf> pose = rest;
    std::vector<bool> moved(5, false);
    CHECK(first_person::TurnBones(s, turn, p.firstPerson->turnBodyExcept, pose, moved));
    CHECK((moved == std::vector<bool>{true, true, true, false, false}));
    CHECK(Near(pose[2].t.X, 0) && Near(pose[2].t.Y, 5) && Near(cu::QuatToRotator(pose[2].q).Yaw, 90));
    for (const std::size_t kept : {std::size_t{3}, std::size_t{4}})
        CHECK(Near(pose[kept].t.X, rest[kept].t.X) && Near(pose[kept].t.Y, 0) && Near(cu::QuatToRotator(pose[kept].q).Yaw, 0));

    // With none named the whole body turns.
    pose = rest;
    moved.assign(5, false);
    CHECK(first_person::TurnBones(s, turn, {}, pose, moved));
    CHECK(moved == std::vector<bool>(5, true) && Near(pose[3].t.Y, 3));

    // A skeleton without the bone is not turned at all.
    pose = rest;
    moved.assign(5, false);
    CHECK(!first_person::TurnBones(s, turn, {"hip", "gone"}, pose, moved));
    CHECK(moved == std::vector<bool>(5, false) && Near(pose[2].t.X, 5));
}

// Which of a mesh's two bone arrays has the new pose when the engine says the animation is done. `swapsFirst` is Edith
// Finch's order, as its arrays read frame by frame: 65 the game's own, and each pass turns by 10 what it takes as new.
void TestSwapOrder() {
    for (const bool swapsFirst : {false, true})
        for (const bool moves : {false, true}) {
            skeleton::SwapOrder order;
            std::vector<std::uint8_t> arrays[2] = {{65, 1}, {65, 1}};
            int editable = 0;
            for (int frame = 0; frame < 12; ++frame) {
                const auto pose = static_cast<std::uint8_t>(65 + (moves ? frame : 0));
                arrays[editable] = {pose, 1};
                if (swapsFirst) editable = 1 - editable;
                order.See(editable, arrays);
                const int from = order.SwapsFirst() ? 1 - editable : editable;
                if (frame > 4) CHECK(arrays[from][0] == pose);
                arrays[from][0] = static_cast<std::uint8_t>(arrays[from][0] + 10);
                if (!order.SwapsFirst() && !moves) arrays[1 - from] = arrays[from];
                order.Leave(arrays);
                if (!swapsFirst) editable = 1 - editable;
            }
            CHECK(order.SwapsFirst() == swapsFirst);
        }
    // A game that has not posed the mesh again, or has written both, says nothing either way.
    skeleton::SwapOrder still;
    std::vector<std::uint8_t> same[2] = {{1}, {2}};
    for (int i = 0; i < 9; ++i) {
        if (i > 4) ++same[0][0], ++same[1][0];
        still.See(i % 2, same);
        still.Leave(same);
    }
    CHECK(!still.SwapsFirst());
}

// [held]: Edith holds what she reads 52 degrees below straight ahead, for a camera that is tilted down with it.
void TestHeld() {
    const std::string held = "schema = 1\n[held]\nobject = \"pawn.Action.Mesh\"\nbody = \"pawn.Mesh\"\nshare = 0.7\n";
    const std::string lists = "meshes = [\"Letter\"]\narms = [\"arm_l\", \"arm_r\"]\n";
    const profile::Profile p = profile::Parse((held + lists).c_str(), "held");
    CHECK(p.held && p.held->object.text == "pawn.Action.Mesh" && p.held->share == 0.7 && p.held->arms.size() == 2 && p.held->meshes[0] == "Letter");
    CHECK(!p.held->action && profile::Parse((held + lists + "while = \"pawn.Action\"\n").c_str(), "while").held->action->text == "pawn.Action");
    CHECK(Throws([&] { profile::Parse((held + lists + "while = \"\"\n").c_str(), "while"); }));
    CHECK(!profile::Parse("schema = 1\n", "none").held);
    for (const std::string& bad : {held, held + "meshes = []\narms = [\"a\"]\n", held + "meshes = [\"a\"]\narms = [\"\"]\n", "schema = 1\n[held]\nshare = 0.7\n" + lists})
        CHECK(Throws([&] { profile::Parse(bad.c_str(), "bad"); }));
    for (const char* share : {"0", "1.1", "-1"})
        CHECK(Throws([&] { profile::Parse(("schema = 1\n[held]\nobject = \"pawn.A\"\nbody = \"pawn.B\"\n" + lists + "share = " + share + "\n").c_str(), share); }));
    CHECK(!Throws([&] { profile::RefuseUe3Only(p); }));
    CHECK(profile::Load(std::filesystem::path(UHT_PROFILES_DIR).wstring(), L"FinchGame.exe").held);

    // It comes and goes over about a second, never at once, and a hitch takes it no further than a tenth of a second does.
    held::Ease ease;
    double at = ease.Next(true, 0), last = 0;
    CHECK(at == 0);
    for (int i = 1; i <= 90; ++i, last = at) {
        at = ease.Next(true, 1 / 90.0);
        CHECK(at > last && at - last < 0.05);
    }
    CHECK(at > 0.98 && at < 1);
    for (int i = 1; i <= 180; ++i, last = at) {
        at = ease.Next(false, 1 / 90.0);
        CHECK(at <= last && last - at < 0.05);
    }
    CHECK(at == 0);
    held::Ease hitch;
    CHECK(hitch.Next(true, 60) == ease.Next(true, 0.1) && hitch.Next(true, -1) == ease.Next(true, 0));

    // What is 52 degrees down comes to 17, as far off as before, before a player whom free aim has left
    // 25 degrees round from the game's camera, and whose eye is 20 cm over it.
    const cu::FVector eye{1500, 300, 1900};
    for (const double yaw : {0.0, 90.0, -130.0}) {
        const auto place = [&](double facing, double forward, double right, double up) {
            const cu::FVector r = cu::QuatRotateVec(cu::QuatFromEulerDeg(0, facing, 0), {forward, right, up});
            return cu::FVector{eye.X + r.X, eye.Y + r.Y, eye.Z + r.Z};
        };
        const auto down = [](double deg) { return deg * 3.14159265358979 / 180; };
        const held::Xf turn = held::Turned(eye, yaw, yaw - 25, 35, {0, 0, 20});
        const cu::FVector got = head_bones::Compose(turn, {{0, 0, 0, 1}, place(yaw, 29 * std::cos(down(52)), 4, -29 * std::sin(down(52)))}).t;
        const cu::FVector want = place(yaw - 25, 29 * std::cos(down(17)), 4, 20 - 29 * std::sin(down(17)));
        CHECK(Near(got.X, want.X) && Near(got.Y, want.Y) && Near(got.Z, want.Z));

        // The hand goes as the paper does, on a mesh that is turned, off the origin and of another size. The rest stays.
        skeleton::Skeleton s;
        s.names = {"root", "spine", "arm_l", "hand_l", "arm_r", "leg"};
        s.parent = {-1, 0, 1, 2, 1, 0};
        s.bones = 6;
        s.scale = {2, 2, 2};
        const held::Xf mesh{cu::QuatFromEulerDeg(0, yaw - 90, 0), {1480, 310, 1760}};
        const auto inWorld = [&](const held::Xf& bone) {
            const cu::FVector r = cu::QuatRotateVec(mesh.q, bone.t);
            return cu::FVector{mesh.t.X + 2 * r.X, mesh.t.Y + 2 * r.Y, mesh.t.Z + 2 * r.Z};
        };
        const std::vector<held::Xf> rest(6, {{0, 0, 0, 1}, {3, 12, 58}});
        std::vector<held::Xf> pose = rest;
        std::vector<bool> moved(6, false);
        CHECK(held::TurnArms(s, turn, mesh, {"arm_l", "arm_r"}, pose, moved));
        CHECK((moved == std::vector<bool>{false, false, true, true, true, false}));
        const cu::FVector hand = inWorld(pose[3]), goes = head_bones::Compose(turn, {{0, 0, 0, 1}, inWorld(rest[3])}).t;
        CHECK(Near(hand.X, goes.X) && Near(hand.Y, goes.Y) && Near(hand.Z, goes.Z) && Near(pose[5].t.Z, 58));
        moved.assign(6, false);
        CHECK(!held::TurnArms(s, turn, mesh, {"arm_l", "gone"}, pose, moved) && moved == std::vector<bool>(6, false));
    }
}

// [head] lean_from: the body leans with a first-person lean, the head moved as
// far as the eye.
void TestHeadLean() {
    std::printf("-- head lean\n");
    namespace cu = ::cameraunlock::unreal;
    const profile::Profile p =
        profile::Parse("schema = 1\n[head]\nneck = \"neck_01\"\nlean_from = \"spine_01\"\n[first_person]\n", "lean");
    CHECK(p.head && p.head->leanFrom == "spine_01");
    CHECK(profile::Parse("schema = 1\n[head]\n[first_person]\n", "no lean").head->leanFrom.empty());
    CHECK(Throws([] { profile::Parse("schema = 1\n[head]\nlean_from = \"\"\n[first_person]\n", "empty"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[head]\nlean_from = \"spine_01\"\n", "no first person"); }));
    CHECK(Throws([] {
        profile::Parse("schema = 1\n[head]\nlean_from = \"spine_01\"\n[first_person]\nturn_body_yaw = 0\n", "body turn");
    }));
    CHECK(profile::Parse("schema = 1\n[head]\n[first_person]\nturn_body_yaw = 0\n", "body turn alone").head);

    // The Ascent's chain (CharacterMesh0): Root(0) pelvis(1) spine_01(2)
    // spine_02(3) spine_03(4) clavicle_r(5) neck_01(6) Head(7) thigh_l(8) and
    // an eye(9) in front of the head. X forward, Z up, cm.
    const std::vector<int> parent = {-1, 0, 1, 2, 3, 4, 4, 6, 1, 7};
    const cu::FQuat4d tipped = cu::QuatFromEulerDeg(-10, 15, 5);
    const std::vector<head_bones::Xf> rest = {
        {{0, 0, 0, 1}, {0, 0, 0}},     {{0, 0, 0, 1}, {0, 0, 95}},  {{0, 0, 0, 1}, {0, 0, 105}},
        {{0, 0, 0, 1}, {1, 0, 118}},   {{0, 0, 0, 1}, {2, 0, 132}}, {{0, 0, 0, 1}, {0, 15, 140}},
        {{0, 0, 0, 1}, {1, 0, 150}},   {tipped, {2, 0, 160}},       {{0, 0, 0, 1}, {0, -10, 90}},
        {tipped, {12, 0, 166}},
    };
    const std::vector<int> spine = head::lean::Spine(parent, 2, 6);
    CHECK((spine == std::vector<int>{2, 3, 4}));
    CHECK(head::lean::Spine(parent, 4, 6) == std::vector<int>{4});
    CHECK(head::lean::Spine(parent, 8, 6).empty() && head::lean::Spine(parent, 6, 6).empty());
    CHECK(head::lean::Spine(parent, -1, 6).empty());

    const auto distance = [](const cu::FVector& a, const cu::FVector& b) {
        const double x = a.X - b.X, y = a.Y - b.Y, z = a.Z - b.Z;
        return std::sqrt(x * x + y * y + z * z);
    };
    const auto same = [](const cu::FQuat4d& a, const cu::FQuat4d& b) {
        return std::fabs(a.X * b.X + a.Y * b.Y + a.Z * b.Z + a.W * b.W) > 1 - 1e-9;
    };
    // Each segment from spine_01 to the neck, and the neck to the head.
    const auto segments = [&](const std::vector<head_bones::Xf>& pose) {
        return std::array<double, 4>{distance(pose[2].t, pose[3].t), distance(pose[3].t, pose[4].t),
                                     distance(pose[4].t, pose[6].t), distance(pose[6].t, pose[7].t)};
    };
    const auto leaned = [&](const cu::FVector& by, double mostStretch) {
        std::vector<head_bones::Xf> pose = rest;
        const std::vector<bool> moved = head::lean::Lean(pose, parent, spine, 6, 7, by);
        const cu::FVector mark{rest[7].t.X + by.X, rest[7].t.Y + by.Y, rest[7].t.Z + by.Z};
        // The head lands where the eye went, turned as the animation had it.
        CHECK(distance(pose[7].t, mark) < 1e-6);
        CHECK(same(pose[7].q, rest[7].q) && same(pose[9].q, rest[9].q));
        // The eye in front of the head keeps its place on the head.
        CHECK(distance({pose[9].t.X - pose[7].t.X, pose[9].t.Y - pose[7].t.Y, pose[9].t.Z - pose[7].t.Z},
                       {rest[9].t.X - rest[7].t.X, rest[9].t.Y - rest[7].t.Y, rest[9].t.Z - rest[7].t.Z}) < 1e-6);
        // The legs and the hips stay; the bend starts at spine_01's joint and
        // carries the shoulders.
        CHECK(!moved[0] && !moved[1] && !moved[8] && moved[2] && moved[5] && moved[7] && moved[9]);
        CHECK(distance(pose[1].t, rest[1].t) == 0 && distance(pose[8].t, rest[8].t) == 0);
        CHECK(distance(pose[2].t, rest[2].t) < 1e-9);
        // The bend does the moving: the neck keeps its length, and each segment
        // below it stretches by no more than an eighth of the lean, where the
        // neck alone would have stretched by all of it. A head held at its
        // height while the spine tips is further from spine_01 than the
        // straight spine reached, and that much is stretch (a person leans
        // from the hips as well).
        const std::array<double, 4> was = segments(rest), now = segments(pose);
        for (std::size_t i = 0; i < 3; ++i) CHECK(now[i] - was[i] >= -1e-6 && now[i] - was[i] <= mostStretch);
        CHECK(std::fabs(now[3] - was[3]) < 1e-6);
        return pose;
    };
    // Back 25 cm, the lean that put the eye inside the head in split screen.
    leaned({-25, 0, 0}, 25.0 / 8);
    // To the side and forward.
    leaned({6, 20, 0}, 21.0 / 8);
    leaned({30, 0, 0}, 30.0 / 8);
    // Straight up there is nothing to bend: the three segments below the neck
    // take a third each.
    const std::vector<head_bones::Xf> risen = leaned({0, 0, 9}, 3.05);
    const std::array<double, 4> was = segments(rest), now = segments(risen);
    for (std::size_t i = 0; i < 3; ++i) CHECK(std::fabs(now[i] - was[i] - 3) < 0.05);
}

void TestFollow() {
    std::printf("-- follow\n");
    const profile::Profile p = profile::Parse(
        "schema = 1\n[[follow]]\ncomponent = \"pawn.FP_SpotLight_Light\"\nmultiplier = 1.5\n"
        "[[follow]]\ncomponent = \"pawn.[SpotLightComponent]\"\n", "follow");
    CHECK(p.follows.size() == 2);
    CHECK(p.follows[0].component.text == "pawn.FP_SpotLight_Light" && p.lightMultiplier == 1.5);
    CHECK(Throws([] { profile::Parse("schema = 1\n[[follow]]\nmultiplier = 2\n", "no component"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[[follow]]\ncomponent = \"pawn.L\"\nmultiplier = 6\n", "too far"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[[follow]]\ncomponent = \"pawn.L\"\nmultiplier = 1\n[[follow]]\ncomponent = \"pawn.M\"\nmultiplier = 2\n", "disagree"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[[follow]]\ncomponent = \"nowhere.L\"\n", "root"); }));
    // light = false: a dive mask worn on the face turns with the view, not by the LightMultiplier.
    const profile::Profile worn = profile::Parse(
        "schema = 1\n[[follow]]\ncomponent = \"pawn.Torch\"\n[[follow]]\ncomponent = \"pawn.Mask\"\nlight = false\n", "worn");
    CHECK(worn.follows.size() == 2 && worn.follows[0].light && !worn.follows[1].light);
    CHECK(Throws([] { profile::Parse("schema = 1\n[[follow]]\ncomponent = \"pawn.M\"\nlight = 1\n", "light not a bool"); }));
    // framed = true: a mask laid out for the game's FOV, stretched to the drawn one.
    const profile::Profile framed =
        profile::Parse("schema = 1\n[[follow]]\ncomponent = \"pawn.Mask\"\nlight = false\nframed = true\n", "framed");
    CHECK(framed.follows.size() == 1 && framed.follows[0].framed && !framed.follows[0].light);
    CHECK(!worn.follows[1].framed);
    CHECK(Throws([] { profile::Parse("schema = 1\n[[follow]]\ncomponent = \"pawn.M\"\nframed = true\n", "framed light"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[[follow]]\ncomponent = \"pawn.M\"\nlight = false\nframed = 1\n", "framed not a bool"); }));
    CHECK(Throws([] {
        profile::Parse("schema = 1\n[[follow]]\ncomponent = \"pawn.M\"\nlight = false\nframed = true\n[first_person]\n",
                       "framed first person");
    }));
    // The owner's GameFov 75 (vertical) at 32:9 against a game's 90 horizontal: 139.7 against 90 across.
    const double wide = 2 * std::atan(std::tan(37.5 * 3.14159265358979 / 180) * 32 / 9) * 180 / 3.14159265358979;
    {
        // Three times as large and as far off is in the same direction, in front of the eye and beside it.
        const cu::FVector eye{100, 200, 300}, at = hands::Grown(eye, {110, 195, 298}, 3);
        CHECK(Near(at.X, 130) && Near(at.Y, 185) && Near(at.Z, 294));
        const cu::FVector same = hands::Grown(eye, eye, 3);
        CHECK(same.X == 100 && same.Y == 200 && same.Z == 300);
        // What the engine rounded is not taken for a place of the game's, and what the game moved is.
        const follow::Relative own{{1, 2, 3}, {4, 5, 6}, {1, 1, 1}}, left{{1.001, 2, 3}, {4, 5, 6}, {1, 1, 1}};
        CHECK(&hands::OwnPlace(left, own, left) != &left && hands::OwnPlace(left, own, left).location.X == 1);
        follow::Relative moved = left;
        moved.rotation.Yaw = 7;
        CHECK(&hands::OwnPlace(moved, own, left) == &moved);
        moved = left;
        moved.scale.Z = 2;
        CHECK(&hands::OwnPlace(moved, own, left) == &moved);
        // A hit box on the sword keeps the whole of it as it is, however deep it hangs.
        const auto childrenOf = [](std::uintptr_t c) { return c < 3 ? std::vector<std::uintptr_t>{0, c + 1} : std::vector<std::uintptr_t>{}; };
        const auto only = [](std::uintptr_t hit) { return [hit](std::uintptr_t c) { return c == hit; }; };
        CHECK(hands::Colliding(1, childrenOf, only(3)) == 3 && hands::Colliding(1, childrenOf, only(1)) == 1);
        CHECK(hands::Colliding(2, childrenOf, only(1)) == 0 && hands::Colliding(1, childrenOf, only(4)) == 0);
        // One part's collision holds all of them back, also once it is off again, until another object has its place.
        hands::Refused refused;
        std::uintptr_t hitBox = 0;
        std::int32_t index = 5;
        const std::vector<std::uintptr_t> parts{1, 2};
        const auto any = [&] { return refused.Any(parts, [&](std::uintptr_t) { return index; }, [&](std::uintptr_t c) { return c == hitBox; }); };
        CHECK(!any());
        hitBox = 2;
        CHECK(any());
        hitBox = 0;
        CHECK(any());
        index = 6;
        CHECK(!any());
        // 3 hangs from 2 and 2 from 1: a gun in the arms is grown with them, and not once more by itself.
        const auto parentOf = [](std::uintptr_t c) -> std::uintptr_t { return c == 3 ? 2 : c == 2 ? 1 : 0; };
        using List = std::vector<std::uintptr_t>;
        CHECK((hands::Topmost(List{1, 3}, parentOf) == List{1}) && (hands::Topmost(List{3, 1}, parentOf) == List{1}));
        CHECK((hands::Topmost(List{3, 4, 4}, parentOf) == List{3, 4}) && hands::Topmost(List{}, parentOf).empty());
    }
    CHECK(Near(follow::FovStretch(90, wide), std::tan(wide * 3.14159265358979 / 360)));
    CHECK(follow::FovStretch(90, 90) == 1 && follow::FovStretch(0, 90) == 1 && follow::FovStretch(90, 180) == 1);
    CHECK(Near(follow::FovStretch(90, 53.13010235), 0.5));
    // A mask alone is no light, so [absent] may say the game has none.
    CHECK(profile::Parse("schema = 1\n[[follow]]\ncomponent = \"pawn.M\"\nlight = false\n[absent]\n\"light-follow\" = \"no torch\"\n",
                         "mask, no light")
              .absent.count("light-follow") == 1);
    CHECK(Throws([] {
        profile::Parse("schema = 1\n[[follow]]\ncomponent = \"pawn.L\"\nlight = true\n[absent]\n\"light-follow\" = \"x\"\n", "light and absent");
    }));

    namespace cu = ::cameraunlock::unreal;
    const cu::FQuat4d yaw40 = cu::QuatFromEulerDeg(0, 40, 0);
    const cu::FRotator half = cu::QuatToRotator(cu::QuatScaleTurn(yaw40, 0.5));
    CHECK(Near(half.Yaw, 20) && Near(half.Pitch, 0) && Near(half.Roll, 0));
    const cu::FRotator more = cu::QuatToRotator(cu::QuatScaleTurn(yaw40, 1.5));
    CHECK(Near(more.Yaw, 60));
    // A turn written the long way round (W < 0) still scales the short way.
    const cu::FQuat4d flipped{-yaw40.X, -yaw40.Y, -yaw40.Z, -yaw40.W};
    CHECK(Near(cu::QuatToRotator(cu::QuatScaleTurn(flipped, 0.5)).Yaw, 20));
    const cu::FQuat4d none = cu::QuatScaleTurn({0, 0, 0, 1}, 1.5);
    CHECK(Near(none.W, 1));
}

void TestFirstPerson() {
    std::printf("-- first person\n");
    CHECK(!profile::Parse("schema = 1\n", "none").firstPerson);
    const profile::Profile d = profile::Parse("schema = 1\n[first_person]\n", "defaults");
    CHECK(d.firstPerson && d.firstPerson->body.text == "pawn.Mesh" && d.firstPerson->bone == "head");
    CHECK(Near(d.firstPerson->eyeOffsetM[0], 0) && Near(d.firstPerson->eyeOffsetM[1], 0.1) && Near(d.firstPerson->eyeOffsetM[2], 0.1));
    CHECK(Near(d.firstPerson->fov, 0) && Near(d.firstPerson->nearClipM, 0.05) && d.firstPerson->startOn && d.firstPerson->key.empty());
    const profile::Profile p = profile::Parse(
        "schema = 1\n[first_person]\nbody = \"pawn.CharacterMesh0\"\nbone = \"Head\"\neye_offset_m = [0, 0.06, 0.14]\n"
        "fov = 70\nnear_clip_m = 0.03\nstart_on = false\n[hotkeys]\ntoggle = \"End\"\nfirst_person = \"V\"\n", "set");
    CHECK(p.firstPerson && p.firstPerson->body.text == "pawn.CharacterMesh0" && p.firstPerson->bone == "Head");
    CHECK(Near(p.firstPerson->eyeOffsetM[1], 0.06) && Near(p.firstPerson->eyeOffsetM[2], 0.14));
    CHECK(Near(p.firstPerson->fov, 70) && Near(p.firstPerson->nearClipM, 0.03) && !p.firstPerson->startOn);
    CHECK(p.firstPerson->key == "V" && p.hotkeys.toggle == "End");
    CHECK(Throws([] { profile::Parse("schema = 1\n[hotkeys]\nfirst_person = \"V\"\n", "no section"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[first_person]\neye_offset_m = [0, 1]\n", "two"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[first_person]\neye_offset_m = [0, \"up\", 1]\n", "text"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[first_person]\nfov = 200\n", "fov"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[first_person]\nnear_clip_m = 0\n", "near"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[first_person]\nbody = \"nowhere.Mesh\"\n", "root"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[first_person]\nmesh = \"pawn.Mesh\"\n", "unknown key"); }));
    using Facing = profile::FirstPerson::Facing;
    CHECK(d.firstPerson->facing == Facing::Control);
    CHECK(profile::Parse("schema = 1\n[first_person]\nfacing = \"camera\"\n", "camera").firstPerson->facing == Facing::Camera);
    CHECK(profile::Parse("schema = 1\n[first_person]\nfacing = \"control\"\n", "control").firstPerson->facing == Facing::Control);
    CHECK(Throws([] { profile::Parse("schema = 1\n[first_person]\nfacing = \"car\"\n", "facing"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[first_person]\nfacing = 1\n", "facing a number"); }));
    CHECK(Throws([] {
        profile::Parse("schema = 1\n[first_person]\nfacing = \"camera\"\n[[module]]\nname = \"unreal.the_ascent.steering\"\n",
                       "facing with steering");
    }));
    CHECK(d.firstPerson->hideComponents.empty());
    const profile::Profile hc =
        profile::Parse("schema = 1\n[first_person]\nhide_components = [\"pawn.SecondaryMesh\", \"pawn.TertiaryMesh\"]\n", "hc");
    CHECK(hc.firstPerson->hideComponents.size() == 2 && hc.firstPerson->hideComponents[0].text == "pawn.SecondaryMesh");
    CHECK(profile::Parse("schema = 1\n[first_person]\nhide_components = \"pawn.SecondaryMesh\"\n", "one")
              .firstPerson->hideComponents.size() == 1);
    CHECK(Throws([] { profile::Parse("schema = 1\n[first_person]\nhide_components = [\"pawn\"]\n", "a root"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[first_person]\nhide_components = [\"pawn.GetMesh()\"]\n", "a call"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[first_person]\nhide_components = [\"nowhere.Mesh\"]\n", "no root"); }));
    CHECK(d.firstPerson->spareBone.empty());
    CHECK(!d.firstPerson->keepOffWalls);
    CHECK(profile::Parse("schema = 1\n[first_person]\nkeep_off_walls = true\n", "off walls").firstPerson->keepOffWalls);
    CHECK(Throws([] { profile::Parse("schema = 1\n[first_person]\nkeep_off_walls = true\n[collision]\nenabled = false\n", "no sweep"); }));
    CHECK(profile::Parse("schema = 1\n[first_person]\nspare_bone = \"Align\"\n", "spare").firstPerson->spareBone == "Align");
    CHECK(Throws([] { profile::Parse("schema = 1\n[first_person]\nspare_bone = \"\"\n", "no spare"); }));
    CHECK(Throws([] {
        profile::Parse("schema = 1\n[first_person]\nspare_bone = \"Align\"\nhide_components = [\"pawn.Hair\"]\n", "both");
    }));
    CHECK(d.firstPerson->faceView.empty() && d.firstPerson->faceViewBefore.empty() && d.firstPerson->faceViewUnless.empty());
    const profile::Profile fv = profile::Parse(
        "schema = 1\n[first_person]\nface_view_before = \"AdjustMovementDirection\"\n"
        "face_view = [\"pawn.Mesh.AnimTickArray[1].PosePlayer.FaceAtRequest.Target.Position.X = aim_x\", "
        "\"pawn.Node.Y = aim_y\", \"pawn.Node.Z = -0.5\", \"pawn.Node.On = 1\"]\n"
        "face_view_unless = [\"pawn.CurrentSpecialMove\"]\n",
        "fv");
    using FaceValue = profile::FirstPerson::FaceViewWrite::Value;
    CHECK(fv.firstPerson->faceViewBefore == "AdjustMovementDirection" && fv.firstPerson->faceView.size() == 4);
    CHECK(fv.firstPerson->faceView[0].path.text == "pawn.Mesh.AnimTickArray[1].PosePlayer.FaceAtRequest.Target.Position.X");
    CHECK(fv.firstPerson->faceView[0].path.segments[1].index == 1);
    CHECK(fv.firstPerson->faceView[0].value == FaceValue::AimX && fv.firstPerson->faceView[1].value == FaceValue::AimY);
    CHECK(fv.firstPerson->faceView[2].value == FaceValue::Number && Near(fv.firstPerson->faceView[2].number, -0.5));
    CHECK(fv.firstPerson->faceView[3].value == FaceValue::Number && Near(fv.firstPerson->faceView[3].number, 1));
    CHECK(fv.firstPerson->faceViewUnless.size() == 1 && fv.firstPerson->faceViewUnless[0].text == "pawn.CurrentSpecialMove");
    const auto faceView = [](const std::string& rest) {
        return Throws([&] { profile::Parse("schema = 1\n[first_person]\nface_view_before = \"E\"\n" + rest, "fv"); });
    };
    CHECK(!faceView("face_view = [\"pawn.A = 2\"]\n"));
    CHECK(faceView("face_view = [\"pawn.A=2\"]\n"));
    CHECK(faceView("face_view = [\"pawn.A = \"]\n"));
    CHECK(faceView("face_view = [\"pawn.A = 2x\"]\n"));
    CHECK(faceView("face_view = [\"pawn.A = aim_z\"]\n"));
    CHECK(faceView("face_view = [\"pawn.A = inf\"]\n"));
    CHECK(faceView("face_view = [\"pawn = 1\"]\n"));
    CHECK(faceView("face_view = [\"controller.A = 1\"]\n"));
    CHECK(faceView("face_view = [\"pawn.GetA().B = 1\"]\n"));
    CHECK(faceView("face_view = [\"pawn.{A|B} = 1\"]\n"));
    CHECK(faceView(""));
    CHECK(Throws([] { profile::Parse("schema = 1\n[first_person]\nface_view = [\"pawn.A = 1\"]\n", "no event"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[first_person]\nface_view_unless = [\"pawn.A\"]\n", "unless alone"); }));
    CHECK(d.firstPerson->hold.empty());
    const profile::Profile held = profile::Parse(
        "schema = 1\n[first_person]\nhold = [\"pawn.bUseControllerRotationYaw = 1\", \"pawn.CharacterMovement.Speed = -2.5\"]\n",
        "hold");
    CHECK(held.firstPerson->hold.size() == 2 && held.firstPerson->hold[0].path.text == "pawn.bUseControllerRotationYaw");
    CHECK(Near(held.firstPerson->hold[0].value, 1) && Near(held.firstPerson->hold[1].value, -2.5));
    CHECK(held.firstPerson->hold[1].path.segments.size() == 2);
    const auto hold = [](const std::string& entry) {
        return Throws([&] { profile::Parse("schema = 1\n[first_person]\nhold = [\"" + entry + "\"]\n", "hold"); });
    };
    CHECK(!hold("pawn.A = 0"));
    CHECK(hold("pawn.A=1"));
    CHECK(hold("pawn.A = "));
    CHECK(hold("pawn.A = true"));
    CHECK(hold("pawn.A = nan"));
    CHECK(hold("pawn = 1"));
    CHECK(hold("controller.A = 1"));
    CHECK(hold("pawn.GetA().B = 1"));
    CHECK(hold("pawn.{A|B} = 1"));
    CHECK(hold("pawn.A[1].B = 1"));
    CHECK(hold("pawn.A:FloatProperty = 1"));
    CHECK(hold("pawn.*A = 1"));

    namespace cu = ::cameraunlock::unreal;
    // Facing +X: forward is +X, right is +Y.
    const cu::FVector ahead = first_person::EyeAt({10, 20, 150}, 0, {0.02, 0.06, 0.14});
    CHECK(Near(ahead.X, 24) && Near(ahead.Y, 22) && Near(ahead.Z, 156));
    // Facing +Y: forward is +Y and right is -X.
    const cu::FVector turned = first_person::EyeAt({0, 0, 0}, 90, {0.02, 0, 0.14});
    CHECK(Near(turned.X, -2) && Near(turned.Y, 14) && Near(turned.Z, 0));
    // Level, the pitched offset is the yaw one.
    const cu::FVector level = first_person::EyeAt({10, 20, 150}, 0, 0, {0.02, 0.06, 0.14});
    CHECK(Near(level.X, ahead.X) && Near(level.Y, ahead.Y) && Near(level.Z, ahead.Z));
    // Nosed up 90 degrees facing +X: forward is +Z, up is -X, right stays +Y.
    const cu::FVector climbing = first_person::EyeAt({0, 0, 0}, 90, 0, {0.02, 0.06, 0.14});
    CHECK(Near(climbing.X, -6) && Near(climbing.Y, 2) && Near(climbing.Z, 14));
    // Pitched 30 degrees facing +Y: the up offset leans back along -Y.
    const cu::FVector ramp = first_person::EyeAt({0, 0, 0}, 30, 90, {0, 0.2, 0});
    CHECK(Near(ramp.X, 0) && Near(ramp.Y, -10) && Near(ramp.Z, 20 * std::cos(30 * 3.14159265358979323846 / 180)));
}

void TestCameraFlight() {
    std::printf("-- camera flight\n");
    const first_person::Flown game{{-500, 0, 800}, {-50, 10, 0}, 40};
    const first_person::Flown eye{{0, 0, 170}, {0, 80, 0}, 90};
    const auto same = [](const first_person::Flown& a, const first_person::Flown& b) {
        const auto close = [](double x, double y) { return std::fabs(x - y) < 1e-6; };
        return close(a.location.X, b.location.X) && close(a.location.Y, b.location.Y) && close(a.location.Z, b.location.Z) &&
               close(a.rotation.Pitch, b.rotation.Pitch) && close(a.rotation.Yaw, b.rotation.Yaw) && close(a.fov, b.fov);
    };
    CHECK(same(first_person::Fly(game, eye, 0), game));
    CHECK(same(first_person::Fly(game, eye, 1), eye));
    const first_person::Flown half = first_person::Fly(game, eye, 0.5);
    CHECK(half.fov > 40 && half.fov < 90);
    CHECK(Near(half.rotation.Yaw, 45) && Near(half.rotation.Pitch, -25));
    // The short way round: from yaw 170 to -170 passes 180, not 0.
    const first_person::Flown across = first_person::Fly({{}, {0, 170, 0}, 90}, {{}, {0, -170, 0}, 90}, 0.5);
    CHECK(Near(std::remainder(across.rotation.Yaw, 360.0), 180) || Near(std::remainder(across.rotation.Yaw, 360.0), -180));
    // UE4 keeps the controller's look down 10 as pitch 350 while the camera
    // reads -10: the flight stays looking down, it does not tumble through up.
    const first_person::Flown down = first_person::Fly({{}, {-10, 0, 0}, 90}, {{}, {350, 0, 0}, 90}, 0.5);
    CHECK(Near(std::remainder(down.rotation.Pitch, 360.0), -10));
    const first_person::Flown rolled = first_person::Fly({{}, {0, 0, 350}, 90}, {{}, {0, 0, 10}, 90}, 0.5);
    CHECK(Near(std::remainder(rolled.rotation.Roll, 360.0), 0));
}

void TestGunHold() {
    std::printf("-- gun hold\n");
    namespace cu = ::cameraunlock::unreal;
    using ::cameraunlock::camera::head_bones::Xf;
    const auto close = [](double a, double b) { return std::fabs(a - b) < 1e-4; };
    const cu::FVector eye{100, 200, 170};
    const cu::FRotator level{0, 0, 0};
    const Xf fireAtRoot{{0, 0, 0, 1}, {20, 0, 3}};
    // Sights up: upright along the view, the muzzle the grip distance ahead of
    // the eye and the sight height below it.
    const Xf sights = gun::HeldGun(eye, level, {1100, 200, 170}, fireAtRoot, 1.0);
    const cu::FVector muzzle = gun::Add(sights.t, cu::QuatRotateVec(sights.q, fireAtRoot.t));
    CHECK(close(muzzle.X, eye.X + gun::kGripAheadOfEyeCm + 20) && close(muzzle.Y, eye.Y) &&
          close(muzzle.Z, eye.Z - gun::kSightsAboveBoreCm));
    CHECK(close(std::fabs(sights.q.W), 1));
    // At the hip: down and to the right of the eye, the fire point's X axis on the aim point.
    const cu::FVector aimPoint{600, 200, 170};
    const Xf hip = gun::HeldGun(eye, level, aimPoint, fireAtRoot, 0.0);
    CHECK(hip.t.X > eye.X && hip.t.Y > eye.Y && hip.t.Z < eye.Z);
    const cu::FVector fire = gun::Add(hip.t, cu::QuatRotateVec(hip.q, fireAtRoot.t));
    const cu::FVector barrel = cu::QuatRotateVec(hip.q, {1, 0, 0});
    cu::FVector toAim{};
    CHECK(gun::Unit(gun::Sub(aimPoint, fire), toAim) && gun::Dot(barrel, toAim) > 0.9999);

    // An arm of 30 and 25 cm, bent, with a finger under the hand, reaching a point in range.
    std::vector<Xf> pose = {
        {{0, 0, 0, 1}, {0, 0, 0}},     // shoulder
        {{0, 0, 0, 1}, {30, 0, 0}},    // elbow
        {{0, 0, 0, 1}, {30, 25, 0}},   // wrist
        {{0, 0, 0, 1}, {30, 30, 0}},   // finger
    };
    const std::vector<int> parent = {-1, 0, 1, 2};
    std::vector<bool> moved(pose.size(), false);
    const Xf target{cu::QuatFromEulerDeg(0, 30, 0), {35, 20, 10}};
    CHECK(gun::Reach(pose, parent, {0, 1, 2}, target, moved));
    CHECK(close(pose[2].t.X, 35) && close(pose[2].t.Y, 20) && close(pose[2].t.Z, 10));
    CHECK(close(gun::Length(gun::Sub(pose[1].t, pose[0].t)), 30) && close(gun::Length(gun::Sub(pose[2].t, pose[1].t)), 25));
    CHECK(close(pose[0].t.X, 0) && close(pose[0].t.Y, 0));
    // The finger keeps its 5 cm from the wrist, along the hand's new turn.
    const cu::FVector finger = gun::Add(pose[2].t, cu::QuatRotateVec(target.q, {0, 5, 0}));
    CHECK(close(pose[3].t.X, finger.X) && close(pose[3].t.Y, finger.Y) && close(pose[3].t.Z, finger.Z));
    CHECK(moved[0] && moved[1] && moved[2] && moved[3]);
    // An arm with no length moves nothing.
    std::vector<Xf> folded = {{{0, 0, 0, 1}, {0, 0, 0}}, {{0, 0, 0, 1}, {0, 0, 0}}, {{0, 0, 0, 1}, {0, 0, 0}}};
    std::vector<bool> none(folded.size(), false);
    CHECK(!gun::Reach(folded, {-1, 0, 1}, {0, 1, 2}, target, none));
    CHECK(!none[0] && !none[1] && !none[2]);
}

void TestEnumValue() {
    std::printf("-- enum values read off the UEnum\n");
    for (const Generation* g : {&kUE427, &kUE418, &kCasePreserving}) {
        World w(*g);
        const DiscoveryResult r = Discover(w.arena, w.arena.module, w.arena);
        CHECK(r.found.has_value());
        if (!r.found) continue;
        const cu::Objects& o = r.found->objects;
        std::string why;
        const auto none = cu::EnumValue(o, "/Script/Engine.EPhysBodyOp", "PBO_None", why);
        CHECK(none.has_value() && *none == 0);
        if (!none) std::printf("   %s: %s\n", g->label, why.c_str());
        const auto term = cu::EnumValue(o, "/Script/Engine.EPhysBodyOp", "PBO_Term", why);
        CHECK(term.has_value() && *term == 1);
        const auto collapsed = cu::EnumValue(o, "/Script/Engine.ESlateVisibility", "Collapsed", why);
        CHECK(collapsed.has_value() && *collapsed == 1);
        CHECK(!cu::EnumValue(o, "/Script/Engine.EPhysBodyOp", "PBO_Disable", why) &&
              why.find("no entry PBO_Disable") != std::string::npos);
        CHECK(!cu::EnumValue(o, "/Script/Engine.Actor", "PBO_None", why) && why.find("no enum") != std::string::npos);
        const std::uintptr_t en = w.obj["EPhysBodyOp"];
        // Before UE 4.16 an entry's value is a byte after its name, and before
        // that it is the entry's index.
        if (!g->casePreserving) {
            const std::uintptr_t pairs = w.arena.Heap(3 * 12), names = w.arena.Heap(3 * 8);
            const char* entries[] = {"PBO_None", "PBO_Term", "PBO_MAX"};
            for (int i = 0; i < 3; ++i) {
                w.arena.Put<std::uint32_t>(pairs + i * 12, w.NameId(entries[i]));
                w.arena.Put<std::uint8_t>(pairs + i * 12 + 8, static_cast<std::uint8_t>(i));
                w.arena.Put<std::uint32_t>(names + i * 8, w.NameId(entries[i]));
            }
            const std::uintptr_t original = w.arena.Ptr(en + 0x40);
            w.arena.Put<std::uint64_t>(en + 0x40, pairs);
            const auto byteTerm = cu::EnumValue(o, "/Script/Engine.EPhysBodyOp", "PBO_Term", why);
            CHECK(byteTerm.has_value() && *byteTerm == 1);
            w.arena.Put<std::uint64_t>(en + 0x40, names);
            const auto indexTerm = cu::EnumValue(o, "/Script/Engine.EPhysBodyOp", "PBO_Term", why);
            CHECK(indexTerm.has_value() && *indexTerm == 1);
            w.arena.Put<std::uint64_t>(en + 0x40, original);
        }
        // A second array ending in _MAX leaves the Names unknown.
        w.arena.Put<std::uint64_t>(en + 0x50, w.arena.Ptr(en + 0x40));
        w.arena.Put<std::uint64_t>(en + 0x58, w.arena.Or0<std::uint64_t>(en + 0x48));
        CHECK(!cu::EnumValue(o, "/Script/Engine.EPhysBodyOp", "PBO_None", why) &&
              why.find("2 arrays") != std::string::npos);
    }
}

void TestHeadOnline() {
    std::printf("-- head online\n");
    for (const Generation* g : {&kUE427, &kUE418}) {
        World w(*g);
        const DiscoveryResult r = Discover(w.arena, w.arena.module, w.arena);
        CHECK(r.found.has_value());
        if (!r.found) continue;
        const Reflection refl(r.found->objects, r.found->layout);
        std::string why;
        const auto net = FindNetFunctionFlags(refl, why);
        CHECK(net.has_value());
        if (!net) std::printf("   %s\n", why.c_str());
        else CHECK(net->net == kFuncNet && net->client == kFuncNetClient && net->server == (kFuncNetServer | kFuncNetValidate));
    }
    CHECK(!profile::Parse("schema = 1\n[head]\n", "none").head->online);
    const profile::Profile p = profile::Parse(
        "schema = 1\n[head]\nonline = \"pawn.Server_UpdateFreeLookCache(NewFreeLookCache)\"\nonline_hz = 25\n", "set");
    CHECK(p.head->online && p.head->online->text == "pawn.Server_UpdateFreeLookCache(NewFreeLookCache)");
    CHECK(Near(p.head->onlineHz, 25) && Near(profile::Parse("schema = 1\n[head]\n", "hz").head->onlineHz, 20));
    CHECK(Throws([] { profile::Parse("schema = 1\n[head]\nonline = \"pawn.FreeLookCache\"\n", "no call"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[head]\nonline = \"pawn.Server_Look()\"\n", "no parameter"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[head]\nonline = \"pawn.Server_Look(L)\"\nonline_hz = 0\n", "hz"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[head]\nonline = \"nowhere.Server_Look(L)\"\n", "root"); }));
    // The rotator the game's camera adds to the view itself.
    CHECK(!p.head->viewCarries);
    const profile::Profile carries = profile::Parse("schema = 1\n[head]\nview_carries = \"pawn.FreeLookCache\"\n", "carries");
    CHECK(carries.head->viewCarries && carries.head->viewCarries->text == "pawn.FreeLookCache");
    CHECK(Throws([] { profile::Parse("schema = 1\n[head]\nview_carries = \"pawn.GetLook()\"\n", "carries call"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[head]\nview_carries = \"nowhere.Look\"\n", "carries root"); }));

    // The turn the bones take: scaled, held to a neck's limits, roll negated.
    const cameraunlock::unreal::FRotator t = head_online::Turn({30, -30, 10, 0, 0, 0}, 2);
    CHECK(Near(t.Yaw, 60) && Near(t.Pitch, -head_bones::kDownLimit) && Near(t.Roll, -20));
    CHECK(Near(head_online::Turn({120, 0, 0, 0, 0, 0}, 1).Yaw, head_bones::kYawLimit));
}

// A call rel32 at `body[at]` to `target`, once the function is placed at `fn`.
void PatchCall(Arena& a, std::uintptr_t fn, std::size_t at, std::uintptr_t target) {
    a.Put<std::int32_t>(fn + at + 1, static_cast<std::int32_t>(target - (fn + at + 5)));
}

// A UE3 image: the native table names ULocalPlayer's DeProject native, whose
// thunk calls the implementation, which calls CalcSceneView, which spills its
// FVector& and FRotator& and hands them on to GetPlayerViewPoint.
void TestUe3(bool wide, bool filled) {
    Arena a;
    const std::uintptr_t name = wide ? a.Wide("intULocalPlayerexecDeProject") : a.Narrow("ULocalPlayerexecDeProject");
    a.Narrow("UGameViewportClientexecProject");
    const std::uintptr_t ret = a.Function({0xC3});
    const std::uintptr_t viewPoint = a.Function({
        0x48, 0x89, 0x5C, 0x24, 0x08,  // mov [rsp+8], rbx
        0xC3,                          // ret
    });
    const std::uintptr_t decoy = a.Function({
        0x31, 0xC0,  // xor eax, eax
        0xC3,        // ret
    });
    const std::vector<std::uint8_t> calc = {
        0x4C, 0x89, 0x44, 0x24, 0x18,  // mov [rsp+18h], r8    (the FVector&, home slot)
        0x4C, 0x89, 0x4C, 0x24, 0x20,  // mov [rsp+20h], r9    (the FRotator&)
        0x53,                          // push rbx
        0x57,                          // push rdi
        0x48, 0x83, 0xEC, 0x48,        // sub rsp, 48h
        0x4C, 0x89, 0xCF,              // mov rdi, r9
        0x48, 0x8B, 0xD9,              // mov rbx, rcx
        0x48, 0x8B, 0x54, 0x24, 0x70,  // mov rdx, [rsp+70h]   (the home slot, 58h further down)
        0x45, 0x33, 0xC0,              // xor r8d, r8d
        0xE8, 0, 0, 0, 0,              // call decoy           (FVector& only)
        0x48, 0x8B, 0x54, 0x24, 0x70,  // mov rdx, [rsp+70h]
        0x4C, 0x8B, 0xC7,              // mov r8, rdi
        0x48, 0x8B, 0x4B, 0x30,        // mov rcx, [rbx+30h]
        0xE8, 0, 0, 0, 0,              // call GetPlayerViewPoint
        0x48, 0x8B, 0xD0,              // mov rdx, rax
        0xE8, 0, 0, 0, 0,              // call decoy           (rdx and r8 are spent)
        0x48, 0x83, 0xC4, 0x48,        // add rsp, 48h
        0x5F,                          // pop rdi
        0x5B,                          // pop rbx
        0xC3,                          // ret
    };
    const std::uintptr_t calcSceneView = a.Function(calc);
    PatchCall(a, calcSceneView, 30, decoy);
    PatchCall(a, calcSceneView, 47, viewPoint);
    PatchCall(a, calcSceneView, 55, decoy);
    // The implementation also calls a helper that forwards nothing.
    const std::uintptr_t impl = a.Function({
        0x48, 0x83, 0xEC, 0x28,  // sub rsp, 28h
        0xE8, 0, 0, 0, 0,        // call a bare ret
        0xE8, 0, 0, 0, 0,        // call CalcSceneView
        0x48, 0x83, 0xC4, 0x28,  // add rsp, 28h
        0xC3,                    // ret
    });
    PatchCall(a, impl, 4, ret);
    PatchCall(a, impl, 9, calcSceneView);
    const std::uintptr_t thunk = a.Function({
        0x48, 0x83, 0xEC, 0x28,  // sub rsp, 28h
        0xE8, 0, 0, 0, 0,        // call impl
        0x48, 0x83, 0xC4, 0x28,  // add rsp, 28h
        0xC3,                    // ret
    });
    PatchCall(a, thunk, 4, impl);
    const std::uintptr_t entry = a.Data(24);
    a.Put(entry, name);
    a.Put(entry + 8, filled ? thunk : std::uintptr_t{0});

    CHECK(ue3::LooksLikeUe3(a, a.module));
    const ue3::Result r = ue3::Discover(a, a.module, a);
    if (!filled) {
        CHECK(!r.found && r.retry);
        return;
    }
    CHECK(r.found.has_value());
    if (!r.found) {
        std::printf("   %s\n", r.why.c_str());
        return;
    }
    CHECK_EQ(r.found->calcSceneView, calcSceneView);
    CHECK_EQ(r.found->getPlayerViewPoint, viewPoint);
    CHECK_EQ(r.found->viewPointReturn, calcSceneView + 52);
    CHECK(r.found->natives == (wide ? "intULocalPlayerexecDeProject (UTF-16)" : "ULocalPlayerexecDeProject"));
}

// Code `at` that loads `target` RIP-relative: lea r64, [rip + disp32].
std::vector<std::uint8_t> LeaOf(std::uint8_t rex, std::uint8_t modrm, std::uintptr_t at, std::uintptr_t target) {
    const std::int32_t d = static_cast<std::int32_t>(static_cast<std::intptr_t>(target - (at + 7)));
    std::vector<std::uint8_t> b{rex, 0x8D, modrm, 0, 0, 0, 0};
    std::memcpy(b.data() + 3, &d, 4);
    return b;
}

// GNearClippingPlane is the one float the handler bound next to r.SetNearClipPlane
// stores; a command bound further back, whose handler stores a different float, is not it.
void TestNearClippingPlane() {
    std::string why;
    {
        Arena a;
        CHECK_EQ(FindNearClippingPlane(a, a, a.module, why), std::uintptr_t{0});
        CHECK(why.find("r.SetNearClipPlane") != std::string::npos);
    }
    Arena a;
    const std::uintptr_t name = a.Wide("r.SetNearClipPlane");
    const std::uintptr_t plane = a.Data(16), other = a.Data(16);
    a.Put(plane, 10.0f);
    // A handler storing xmm6 to `store`.
    const auto handler = [&](std::uintptr_t store) {
        std::vector<std::uint8_t> body{0x48, 0x83, 0xEC, 0x38,              // sub rsp, 0x38
                                       0x90,                                // nop
                                       0x90,                                // nop
                                       0xF3, 0x0F, 0x11, 0x35, 0, 0, 0, 0,  // movss [rip+store], xmm6
                                       0x48, 0x83, 0xC4, 0x38,              // add rsp, 0x38
                                       0xC3};                               // ret
        const std::uintptr_t at = a.Function(body);
        const std::int32_t d = static_cast<std::int32_t>(static_cast<std::intptr_t>(store - (at + 14)));
        std::memcpy(body.data() + 10, &d, 4);
        a.PutBytes(at, body);
        return at;
    };
    const std::uintptr_t otherHandler = handler(other);
    const std::uintptr_t nearHandler = handler(plane);
    std::vector<std::uint8_t> init(64, 0x90);
    init.push_back(0xC3);
    const std::uintptr_t at = a.Function(init);
    const auto put = [&](std::size_t off, const std::vector<std::uint8_t>& b) { std::copy(b.begin(), b.end(), init.begin() + off); };
    put(2, LeaOf(0x48, 0x05, at + 2, otherHandler));
    put(20, LeaOf(0x48, 0x05, at + 20, nearHandler));
    put(40, LeaOf(0x48, 0x15, at + 40, name));
    a.PutBytes(at, init);
    why.clear();
    CHECK_EQ(FindNearClippingPlane(a, a, a.module, why), plane);
    CHECK(why.empty());
}

// A function holding `body`, with the rel32 of each call (e8) at the offsets in
// `calls` pointed at its target.
std::uintptr_t Calling(Arena& a, std::vector<std::uint8_t> body, const std::vector<std::pair<std::size_t, std::uintptr_t>>& calls) {
    const std::uintptr_t at = a.Function(body);
    for (const auto& [off, target] : calls) {
        const std::int32_t d = static_cast<std::int32_t>(static_cast<std::intptr_t>(target - (at + off + 5)));
        std::memcpy(body.data() + off + 1, &d, 4);
    }
    a.PutBytes(at, body);
    return at;
}

void TestAscentModule() {
    std::printf("-- the ascent module\n");
    std::ifstream in(std::filesystem::path(UHT_PROFILES_DIR) / "TheAscent-Win64-Shipping.toml", std::ios::binary);
    std::stringstream text;
    text << in.rdbuf();
    const profile::Profile shipped = profile::Parse(text.str(), "TheAscent-Win64-Shipping.toml");
    CHECK(shipped.modules == std::vector<std::string>{"unreal.the_ascent.steering"});
    CHECK(shipped.firstPerson.has_value());
    // Couch co-op keeps the Head bone shown, so the helmet and hair are what each player's own view loses.
    std::vector<std::string> hidden;
    for (const ue::Path& path : shipped.firstPerson->hideComponents) hidden.push_back(path.text);
    CHECK((hidden == std::vector<std::string>{"pawn.Head_Armor_Mesh", "pawn.Hair_Mesh"}));
    // Without it a safe area bends the walk round to the pushed key.
    std::vector<std::pair<std::string, double>> held;
    for (const auto& h : shipped.firstPerson->hold) held.emplace_back(h.path.text, h.value);
    CHECK((held == std::vector<std::pair<std::string, double>>{
                       {"pawn.PlayerInputHandlerComponent.MoodsToAllowMouseLooking", 0}}));
    CHECK(profile::Parse("schema = 1\n", "none").modules.empty());
    // One steers nothing and needs no first person, and is no UE4 or UE5 game's.
    const profile::Profile blur = profile::Parse("schema = 1\n[[module]]\nname = \"unreal.mirrors_edge.speed_blur\"\n", "blur");
    CHECK(blur.modules.size() == 1 && Throws([&] { profile::RefuseUe3Only(blur); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[first_person]\n[[module]]\nname = \"unreal.nope\"\n", "unknown"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[first_person]\n[[module]]\n", "unnamed"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[[module]]\nname = \"unreal.the_ascent.steering\"\n", "no first person"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[first_person]\n[[module]]\nname = \"unreal.the_ascent.steering\"\nspeed = 2\n", "key"); }));
}

void TestWeirdWestModule() {
    std::printf("-- the weird west module\n");
    CHECK(Throws([] {
        profile::Parse("schema = 1\n[first_person]\nbone = \"head\"\n[[module]]\nname = \"unreal.weird_west.steering\"\n"
                       "[[module]]\nname = \"unreal.the_ascent.steering\"\n",
                       "two steerings");
    }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[[module]]\nname = \"unreal.weird_west.steering\"\n", "no first person"); }));
    CHECK(profile::Parse("schema = 1\n[first_person]\n[[module]]\nname = \"unreal.abzu.steering\"\n", "abzu").modules.size() == 1);
    CHECK(Throws([] { profile::Parse("schema = 1\n[[module]]\nname = \"unreal.abzu.steering\"\n", "abzu, no first person"); }));
}

void TestAscentPointer() {
    std::printf("-- the ascent pointer\n");
    using ascent::pointer::Step;
    ascent::pointer::Hidden h;
    CHECK(!Step(h, false, 1.0f));  // never hidden: the game's value is left alone
    CHECK(Step(h, true, 0.8f) == std::optional<float>(0.0f));
    CHECK(!Step(h, true, 0.0f));  // left at 0, ours or the game's
    CHECK(Step(h, false, 0.0f) == std::optional<float>(0.8f));  // something to use, or the game's camera
    CHECK(!Step(h, false, 0.8f));
    // The game wrote its own value while the arrow was hidden: hidden again, and that value is given back.
    CHECK(Step(h, true, 1.0f) == std::optional<float>(0.0f));
    CHECK(Step(h, true, 0.5f) == std::optional<float>(0.0f));
    CHECK(Step(h, false, 0.0f) == std::optional<float>(0.5f));
    CHECK(Step(h, true, 1.0f) == std::optional<float>(0.0f));
    CHECK(!Step(h, false, 0.6f));
    CHECK(!h.hidden);
}

void TestAscentInside() {
    std::printf("-- the ascent's objective marker, inside the game\n");
    using ascent::inside::LetOntoTarget;
    bool shown = false;
    CHECK(!LetOntoTarget(shown, false, true));  // the game's own
    CHECK(LetOntoTarget(shown, true, true) == std::optional<bool>(false));
    CHECK(!LetOntoTarget(shown, true, false));
    CHECK(LetOntoTarget(shown, true, true) == std::optional<bool>(false));  // the game set it back
    CHECK(LetOntoTarget(shown, false, false) == std::optional<bool>(true));
    CHECK(!LetOntoTarget(shown, false, true));
    ascent::inside::Search search;
    CHECK(search.Due(100));
    search.Ended(100, false);
    CHECK(search.Due(101));  // nothing found yet: the sweep's own pace alone
    search.Ended(200, true);
    CHECK(!search.Due(3199) && search.Due(3200));
    // A crosshair the game builds again is wanted at once, even one that a pass under way has gone past.
    search.Ended(4000, true);
    search.AtOnce();
    CHECK(search.Due(4001));
    search.Ended(4100, true);
    CHECK(search.Due(4101));
    search.Ended(4200, true);
    CHECK(!search.Due(4201));
    // With first person off the mark is on the gun's own line, as far as the cursor on the mouse and to its end on a pad.
    {
        const cu::FVector gun{100, 200, 353}, end{2600, 200, 353};
        const auto at = [](const cu::FVector& a, double x, double y, double z) { return std::hypot(a.X - x, a.Y - y, a.Z - z) < 1e-6; };
        // Walked on from (59456, 14208) without a shot: read in the game on 2026-12-28.
        CHECK(at(ascent::FiresFrom({58973, 14366, 387}, {59456, 14366, 394}), 58973, 14366, 394));
        std::optional<cu::FVector> from;
        try {
            const ascent::AskedFrom asked(from, {58973, 14366, 387});
            CHECK(from && at(*from, 58973, 14366, 387));
            throw std::runtime_error("a call that failed");
        } catch (const std::runtime_error&) {
        }
        CHECK(!from);
        CHECK(at(ascent::ShotUpTo(gun, end, std::nullopt), 2600, 200, 353));
        CHECK(at(ascent::ShotUpTo(gun, end, cu::FVector{600, 200, 353}), 600, 200, 353));
        // The assist turned the shot off the cursor: the mark goes with the shot.
        CHECK(at(ascent::ShotUpTo(gun, end, cu::FVector{100, 700, 353}), 600, 200, 353));
        // Past the weapon's reach, and a gun that reaches nowhere.
        CHECK(at(ascent::ShotUpTo(gun, end, cu::FVector{9000, 200, 353}), 2600, 200, 353));
        CHECK(at(ascent::ShotUpTo(gun, gun, cu::FVector{600, 200, 353}), 100, 200, 353));
    }
    {
        const auto shows = [](bool plays, bool gun, bool gamepad, bool ring, bool flying) {
            const ascent::FromAbove s = ascent::ShowsFromAbove(plays, gun, gamepad, ring, flying);
            return std::array{s.ringAway, s.mark};
        };
        CHECK((shows(true, true, false, false, false) == std::array{true, true}) && (shows(true, true, true, true, false) == std::array{true, true}));
        // In flight either way: the ring stays away and the mark waits.
        CHECK((shows(true, true, false, false, true) == std::array{true, false}));
        // In a menu, with no gun out, and on a pad the game shows no ring to, it is all the game's.
        CHECK((shows(false, true, false, false, false) == std::array{false, false}) && (shows(true, false, false, false, false) == std::array{false, false}));
        CHECK((shows(true, true, true, false, false) == std::array{false, false}));
    }
    // One the game shows on its target itself is given back as it was.
    bool own = false;
    CHECK(!LetOntoTarget(own, true, false) && !LetOntoTarget(own, false, false));
}

void TestAscentStick() {
    // Movement first, then the aim stick, as Steam build 26652125's input holds them.
    const float input[] = {0.3f, -0.4f, 0.5f, -0.25f};
    const ascent::Stick pad = ascent::ReadStick(input, 2, true);
    CHECK(pad.right == 0.5f && pad.up == -0.25f);
    const ascent::Stick mouse = ascent::ReadStick(input, 2, false);
    CHECK(mouse.right == 0 && mouse.up == 0);
    const ascent::Stick unknown = ascent::ReadStick(input, std::nullopt, true);
    CHECK(unknown.right == 0 && unknown.up == 0);
    const float garbage[] = {0, 0, 1.0e6f, 0.2f};
    CHECK(ascent::ReadStick(garbage, 2, true).right == 0 && ascent::ReadStick(garbage, 2, true).up == 0);
    const float nan[] = {0, 0, 0.2f, std::numeric_limits<float>::quiet_NaN()};
    CHECK(ascent::ReadStick(nan, 2, true).right == 0);

    // Full right for half a second turns the view 100 degrees right; full up
    // for a quarter second looks 30 degrees up; left and down turn the other way.
    const ascent::StickTurn right = ascent::TurnBy({1.0f, 0.0f}, 0.5);
    CHECK(std::fabs(right.yaw - 100.0) < 1e-9 && right.pitch == 0);
    const ascent::StickTurn up = ascent::TurnBy({0.0f, 1.0f}, 0.25);
    CHECK(up.yaw == 0 && std::fabs(up.pitch - 30.0) < 1e-9);
    const ascent::StickTurn leftDown = ascent::TurnBy({-0.5f, -0.5f}, 0.1);
    CHECK(std::fabs(leftDown.yaw + 10.0) < 1e-9 && std::fabs(leftDown.pitch + 6.0) < 1e-9);
    const ascent::StickTurn still = ascent::TurnBy({}, 0.1);
    CHECK(still.yaw == 0 && still.pitch == 0);

    // Each player's input handler finds that player's own seat by its controller.
    struct Seat {
        std::uintptr_t controller;
    };
    const std::array<Seat, 4> seats{{{0x1000}, {0x2000}, {0}, {0}}};
    CHECK(ascent::SeatOf(seats, 0x1000) == std::optional<std::size_t>(0));
    CHECK(ascent::SeatOf(seats, 0x2000) == std::optional<std::size_t>(1));
    CHECK(!ascent::SeatOf(seats, 0x3000));
    CHECK(!ascent::SeatOf(seats, 0));
}

void TestAscentScan() {
    std::printf("-- the ascent scan\n");
    Arena a;
    const auto move = [&](std::uint32_t speed) {
        std::vector<std::uint8_t> b{0x8b, 0x81, 0x50, 0x01, 0, 0,        // mov eax, [rcx+0x150]
                                    0xf3, 0x45, 0x0f, 0x10, 0x40, 0x04,  // movss xmm8, [r8+4]
                                    0xf3, 0x0f, 0x59, 0x83, 0, 0, 0, 0,  // mulss xmm0, [rbx+speed]
                                    0xc3};                               // ret
        std::memcpy(b.data() + 16, &speed, 4);
        return a.Function(b);
    };
    move(0x164);
    const std::uintptr_t moveDirection = move(0x160);
    CHECK(ascent::FindMoveDirection(a, a, a.module, 0x150, 0x160) == std::set<std::uintptr_t>{moveDirection});
    CHECK(ascent::FindMoveDirection(a, a, a.module, 0x158, 0x160).empty());
    // A count loaded sign-extended.
    const auto moveSigned = [&](std::uint8_t rex) {
        return a.Function({rex,  0x63, 0x89, 0xc8, 0x02, 0, 0,     // movsxd r9, [rcx+0x2c8] (with REX 4C)
                           0xf3, 0x45, 0x0f, 0x10, 0x40, 0x04,     // movss xmm8, [r8+4]
                           0xf3, 0x0f, 0x59, 0xa6, 0xb8, 0x01, 0, 0,  // mulss xmm4, [rsi+0x1b8]
                           0xc3});                                 // ret
    };
    moveSigned(0x44);  // REX without W: not a 64-bit movsxd
    moveSigned(0x4d);  // REX.B: loads from [r9+0x2c8], not this
    const std::uintptr_t moveDirectionSigned = moveSigned(0x4c);
    CHECK(ascent::FindMoveDirection(a, a, a.module, 0x2c8, 0x1b8) == std::set<std::uintptr_t>{moveDirectionSigned});

    const std::uintptr_t gamepadAim = a.Function({0xc3});
    // The four arguments kept, then the ControlMode dispatch to the gamepad's aim.
    const auto aim = [&](std::uint32_t mode, bool keepsR9) {
        std::vector<std::uint8_t> b{0x48, 0x8b, 0xd9,                                                  // mov rbx, rcx
                                    0x48, 0x8b, 0xf2,                                                  // mov rsi, rdx
                                    0x49, 0x8b, 0xf8,                                                  // mov rdi, r8
                                    0x4d, 0x8b, keepsR9 ? std::uint8_t{0xf1} : std::uint8_t{0x90},     // mov r14, r9, or bytes that do not keep r9
                                    0x0f, 0xb6, 0x8b, 0, 0, 0, 0,                                      // movzx ecx, byte [rbx+mode]
                                    0x85, 0xc9,                                                        // test ecx, ecx
                                    0x74, 0x10,                                                        // je +0x10
                                    0x83, 0xf9, 0x01,                                                  // cmp ecx, 1
                                    0x75, 0x0b,                                                        // jne +0xb
                                    0x4d, 0x8b, 0xce,                                                  // mov r9, r14
                                    0x4c, 0x8b, 0xc7,                                                  // mov r8, rdi
                                    0x48, 0x8b, 0xd6,                                                  // mov rdx, rsi
                                    0x48, 0x8b, 0xcb,                                                  // mov rcx, rbx
                                    0xe8, 0, 0, 0, 0,                                                  // call the gamepad's aim
                                    0xc3};                                                             // ret
        std::memcpy(b.data() + 15, &mode, 4);
        return Calling(a, b, {{40, gamepadAim}});
    };
    aim(0x208, true);
    aim(0x204, false);
    const std::uintptr_t aimYaw = aim(0x204, true);
    CHECK((ascent::FindAimYaw(a, a, a.module, 0x204, 1) == std::map<std::uintptr_t, std::uintptr_t>{{aimYaw, gamepadAim}}));

    // The mode in edx and the fourth argument kept in rbp.
    const auto aimRbp = [&](std::uint8_t testModrm, std::uint8_t keptR9, std::uint8_t cmpModrm = 0xfa,
                            bool r8First = false, std::uint8_t movzxPrefix = 0x90) {
        std::vector<std::uint8_t> b{0x48, 0x8b, 0xd9,                    // mov rbx, rcx
                                    0x49, 0x8b, keptR9,                  // mov rbp, r9 (0xe9), or another register
                                    0x49, 0x8b, 0xf8,                    // mov rdi, r8
                                    0x48, 0x8b, 0xf2,                    // mov rsi, rdx
                                    movzxPrefix,                         // nop, or a REX prefix on the movzx
                                    0x0f, 0xb6, 0x93, 0x1c, 0x02, 0, 0,  // movzx edx, byte [rbx+0x21c]
                                    0x85, testModrm,                     // test edx, edx (0xd2)
                                    0x74, 0x10,                          // je +0x10
                                    0x83, cmpModrm, 0x01,                // cmp edx, 1 (0xfa)
                                    0x75, 0x0b,                          // jne +0xb
                                    0x4c, 0x8b, 0xcd,                    // mov r9, rbp
                                    0x4c, 0x8b, 0xc7,                    // mov r8, rdi
                                    0x48, 0x8b, 0xd6,                    // mov rdx, rsi
                                    0x48, 0x8b, 0xcb,                    // mov rcx, rbx
                                    0xe8, 0, 0, 0, 0,                    // call the gamepad's aim
                                    0xc3};                               // ret
        if (r8First) std::swap_ranges(b.begin() + 29, b.begin() + 32, b.begin() + 32);  // mov r8 before mov r9
        return Calling(a, b, {{41, gamepadAim}});
    };
    aimRbp(0xc9, 0xe9);                    // tests ecx, not the edx it read
    aimRbp(0xd2, 0xf1);                    // keeps r9 in rsi, but hands on rbp
    aimRbp(0xd2, 0xe9, 0xf9);              // compares ecx, not edx
    aimRbp(0xd2, 0xe9, 0xfa, true);        // hands r8 on before r9
    aimRbp(0xd2, 0xe9, 0xfa, false, 0x44); // REX.R: the movzx writes r10d
    const std::uintptr_t aimYawRbp = aimRbp(0xd2, 0xe9);
    CHECK((ascent::FindAimYaw(a, a, a.module, 0x21c, 1) == std::map<std::uintptr_t, std::uintptr_t>{{aimYawRbp, gamepadAim}}));
    CHECK(ascent::FindAimYaw(a, a, a.module, 0x21c, 2).empty());  // a build whose pad is another ControlMode

    // The gamepad's aim: the input kept in rbp, the stick read from it, and
    // rbp loaded again in the epilogue.
    const auto gamepad = [&](bool extra, std::initializer_list<std::uint8_t> keep = {0x48, 0x8b, 0xea}) {
        std::vector<std::uint8_t> b(keep);                               // mov rbp, rdx
        b.insert(b.end(), {
                           0xf3, 0x0f, 0x10, 0x75, 0x14,         // movss xmm6, [rbp+0x14]
                           0xf3, 0x44, 0x0f, 0x10, 0x45, 0x10});  // movss xmm8, [rbp+0x10]
        if (extra) b.insert(b.end(), {0xf3, 0x0f, 0x10, 0x45, 0x18});    // movss xmm0, [rbp+0x18]
        b.insert(b.end(), {0x49, 0x8b, 0x6b, 0x18,                       // mov rbp, [r11+0x18]
                           0xf3, 0x0f, 0x10, 0x45, 0x20,                 // movss xmm0, [rbp+0x20]: not the input
                           0xc3});                                       // ret
        return a.Function(b);
    };
    CHECK(ascent::FindAimStick(a, a, gamepad(false)) == std::optional<std::size_t>(4));
    CHECK(!ascent::FindAimStick(a, a, gamepad(true)));
    CHECK(ascent::FindAimStick(a, a, gamepad(false, {0x48, 0x89, 0xd5})) == std::optional<std::size_t>(4));  // the 89 form
    CHECK(!ascent::FindAimStick(a, a, gamepad(false, {0x4c, 0x8b, 0xe2})));  // r12, whose reads take a SIB byte
    CHECK(!ascent::FindAimStick(a, a, gamepadAim));

    // A stand-in for Steam build 26652125's gamepad aim (RVA 0x11e4140), split
    // the way its unwind entries split it: the first part ends before rdx is
    // kept in rbp, the stick is read in a later part and rbp is loaded again in
    // the part after that.
    const std::vector<std::uint8_t> split{0x48, 0x8b, 0xc4,                          // mov rax, rsp
                                          0x48, 0x89, 0x68, 0x10,                    // mov [rax+0x10], rbp
                                          0x57,                                      // push rdi
                                          0x48, 0x81, 0xec, 0x80, 0, 0, 0,           // sub rsp, 0x80
                                          0x49, 0x8b, 0xf9,                          // mov rdi, r9
                                          0x49, 0x8b, 0xf0,                          // mov rsi, r8
                                          0x48, 0x8b, 0xea,                          // mov rbp, rdx
                                          0x48, 0x8b, 0x99, 0x88, 0x01, 0, 0,        // mov rbx, [rcx+0x188]
                                          0xf3, 0x0f, 0x10, 0x75, 0x0c,              // movss xmm6, [rbp+0xc]
                                          0xf3, 0x44, 0x0f, 0x10, 0x45, 0x08,        // movss xmm8, [rbp+8]
                                          0x49, 0x8b, 0x6b, 0x18,                    // mov rbp, [r11+0x18]
                                          0x5f,                                      // pop rdi
                                          0xc3};                                     // ret
    CHECK(ascent::FindAimStick(a, a, a.Function(split, {15, 31, 42})) == std::optional<std::size_t>(2));
    CHECK(ascent::FindAimStick(a, a, a.Function(split)) == std::optional<std::size_t>(2));
    // The stick read only after rbp is loaded again is not the input's.
    std::vector<std::uint8_t> late(split.begin(), split.begin() + 31);
    late.insert(late.end(), {0x49, 0x8b, 0x6b, 0x18,                                 // mov rbp, [r11+0x18]
                             0xf3, 0x0f, 0x10, 0x75, 0x0c,                           // movss xmm6, [rbp+0xc]
                             0xf3, 0x44, 0x0f, 0x10, 0x45, 0x08,                     // movss xmm8, [rbp+8]
                             0xc3});
    CHECK(!ascent::FindAimStick(a, a, a.Function(late, {15, 31})));
    // Cut before rdx is kept, the old first-part-only read found nothing here.
    CHECK(ascent::FindAimStick(a, a, a.Function(split, {15})) == std::optional<std::size_t>(2));

    // The camera component, read first.
    const std::uintptr_t rotation = a.Function({0x48, 0x8b, 0x81, 0xa0, 0x02, 0, 0,  // mov rax, [rcx+0x2a0]
                                                0xc3});                              // ret
    const std::uintptr_t other = a.Function({0x48, 0x8b, 0x81, 0xa8, 0x02, 0, 0,  // mov rax, [rcx+0x2a8]
                                             0xc3});                              // ret
    const std::uintptr_t cameraThunk = Calling(a,
                                               {0x90,              // nop
                                                0xe8, 0, 0, 0, 0,  // call other
                                                0xe8, 0, 0, 0, 0,  // call rotation
                                                0xc3},             // ret
                                               {{1, other}, {6, rotation}});
    CHECK(ascent::FindCameraQuery(a, a, a.module, cameraThunk, 0x2a0) == std::set<std::uintptr_t>{rotation});

    // The radar: a marker's function asks for the players' point and calls the one that asks for the
    // rotation; a damage indicator's resolves the camera it keeps at 0x318. Others ask for both too.
    const std::uintptr_t point = a.Function({0x48, 0x8b, 0x81, 0x40, 0x08, 0, 0, 0xc3});
    const std::uintptr_t turns = Calling(a, {0x90, 0xe8, 0, 0, 0, 0, 0xc3}, {{1, rotation}});
    const std::uintptr_t setOut = a.Function({0x88, 0x91, 0xc8, 0x01, 0, 0, 0xc3});  // mov [rcx+0x1c8], dl; ret
    const std::uintptr_t takeIcon = a.Function({0xc3});
    const std::uintptr_t marker = Calling(a,
                                          {0xe8, 0, 0, 0, 0,  // call point
                                           0xe8, 0, 0, 0, 0,  // call setOut
                                           0x48, 0x8b, 0xcf,  // mov rcx, rdi
                                           0xe8, 0, 0, 0, 0,  // call takeIcon
                                           0xe8, 0, 0, 0, 0,  // call turns
                                           0xc3},
                                          {{0, point}, {5, setOut}, {13, takeIcon}, {18, turns}});
    const std::uintptr_t damage = Calling(a,
                                          {0x48, 0x8d, 0x8f, 0x18, 0x03, 0, 0,  // lea rcx, [rdi+0x318]
                                           0xe8, 0, 0, 0, 0,                    // call rotation
                                           0xc3},
                                          {{7, rotation}});
    Calling(a, {0xe8, 0, 0, 0, 0, 0xc3}, {{0, rotation}});
    Calling(a, {0xe8, 0, 0, 0, 0, 0xc3}, {{0, point}});
    const ascent::RadarCalls asks = ascent::FindRadarCalls(a, a, a.module, rotation, point, 0x318);
    CHECK(asks.point == std::set<std::uintptr_t>{marker + 5});
    CHECK((asks.rotation == std::set<std::uintptr_t>{turns + 6, damage + 12}));
    CHECK(asks.place == std::set<std::uintptr_t>{turns} && asks.takeIcon == std::set<std::uintptr_t>{takeIcon} &&
          asks.outOfRange == std::set<std::uint32_t>{0x1c8});
    CHECK(ascent::FindRadarCalls(a, a, a.module, other, point, 0x318).point.empty());

    const std::uintptr_t fireStart = a.Function({0xc3});
    const std::uintptr_t assist = a.Function({0xc3});
    const std::uintptr_t query = Calling(a,
                                         {0xe8, 0, 0, 0, 0,  // call fireStart
                                          0xe8, 0, 0, 0, 0,  // call assist
                                          0xc3},             // ret
                                         {{0, fireStart}, {5, assist}});
    const std::uintptr_t fires = Calling(a,
                                         {0x4c, 0x8d, 0x81, 0xb0, 0x08, 0, 0,  // lea r8, [rcx+0x8b0]
                                          0x48, 0x8d, 0x54, 0x24, 0x40,        // lea rdx, [rsp+0x40]
                                          0xe8, 0, 0, 0, 0,                    // call query
                                          0xc3},                               // ret
                                         {{12, query}});
    const std::uintptr_t fireEndThunk = Calling(a,
                                                {0xe8, 0, 0, 0, 0,  // call fires
                                                 0xc3},             // ret
                                                {{0, fires}});
    CHECK(ascent::FindAimPointQuery(a, a, a.module, fireEndThunk) == std::set<std::uintptr_t>{query});
    const std::uintptr_t fireStartThunk = Calling(a,
                                                  {0xe8, 0, 0, 0, 0,  // call other
                                                   0xe8, 0, 0, 0, 0,  // call fireStart
                                                   0xc3},             // ret
                                                  {{0, other}, {5, fireStart}});
    CHECK(ascent::FindFireStartPoint(a, a, a.module, fireStartThunk, query) == std::set<std::uintptr_t>{fireStart});

    // The game's projection, which drops the sign of the depth, and one that tests it as it is.
    const auto projection = [&](std::uint8_t andps) {
        return a.Function({0x0f, 0x28, 0xc1,                    // movaps xmm0, xmm1
                           0x0f, andps, 0xc2,                   // andps xmm0, xmm2
                           0x0f, 0x2f, 0x05, 0, 0, 0, 0,        // comiss xmm0, [rip]
                           0x77, 0x03,                          // ja +3
                           0x0f, 0x28, 0xcd,                    // movaps xmm1, xmm5
                           0xc3});                              // ret
    };
    const auto calls = [&](std::uintptr_t callee) { return Calling(a, {0xe8, 0, 0, 0, 0, 0xc3}, {{0, callee}}); };
    const std::uintptr_t dropsSign = projection(0x54);
    const auto placement = [&](std::uintptr_t callee, std::uint8_t keepsR9) {
        return Calling(a,
                       {0x4d, 0x8b, keepsR9,  // mov r14, r9 (0xf1), or mov r14, r14
                        0x4d, 0x8b, 0xf8,     // mov r15, r8
                        0x4c, 0x8b, 0xe2,     // mov r12, rdx
                        0x48, 0x8b, 0xf9,     // mov rdi, rcx
                        0xe8, 0, 0, 0, 0,     // call callee
                        0xc3},                // ret
                       {{12, callee}});
    };
    const std::uintptr_t places = placement(dropsSign, 0xf1);
    CHECK(ascent::FindWidgetPlacement(a, a, a.module, calls(calls(places))) == std::set<std::uintptr_t>{places});
    CHECK(ascent::FindWidgetPlacement(a, a, a.module, calls(calls(placement(projection(0x58), 0xf1)))).empty());
    // A build with the placement folded into its callers has nothing of its shape to detour.
    CHECK(ascent::FindWidgetPlacement(a, a, a.module, placement(dropsSign, 0xf1)).empty());
    CHECK(ascent::FindWidgetPlacement(a, a, a.module, calls(placement(dropsSign, 0xf6))).empty());
    // The objective's marker calls the projection too, from elsewhere, and is left alone.
    calls(dropsSign);
    CHECK(ascent::FindWidgetPlacement(a, a, a.module, calls(places)) == std::set<std::uintptr_t>{places});
}

// Where the first-person view starts, and how long the character is held to it.
void TestAscentFacing() {
    std::printf("-- the ascent facing\n");
    constexpr std::uintptr_t kOne = 0x1000, kTwo = 0x2000;
    ascent::GameAims aims;
    CHECK(Near(aims.Pointed(kOne, 85, 45, 1000), 85));  // never aimed
    aims.Note(kOne, 130, false, 1000);
    aims.Note(kTwo, -20, false, 1000);
    CHECK(Near(aims.Pointed(kOne, 85, 45, 1100), 130));
    CHECK(Near(aims.Pointed(kTwo, 0, 45, 1100), -20));
    CHECK(Near(aims.Pointed(kOne, 85, 45, 1000 + ascent::kAimFreshMs), 85));  // the game stopped aiming
    aims.Note(kOne, 90, true, 2000);
    aims.Note(kOne, -159, false, 2016);  // a key took the game off the pad
    CHECK(Near(aims.Pointed(kOne, -140, 45, 2020), 90));
    aims.Note(kOne, -159, false, 2000 + ascent::kPadJustLeftMs);
    CHECK(Near(aims.Pointed(kOne, -140, 45, 2000 + ascent::kPadJustLeftMs), -159));
    aims.Forget(kOne);
    CHECK(Near(aims.Pointed(kOne, 10, 45, 2501), 10));
    for (std::uintptr_t c = 0x3000; c <= 0x6000; c += 0x1000) aims.Note(c, 7, false, 3000);
    CHECK(Near(aims.Pointed(0x6000, 0, 45, 3001), 7));  // a controller made by a later level takes the oldest place

    ascent::KeptFacing k;
    CHECK(!k.Landed(true));  // nothing flew
    k.Keep(30);
    CHECK(!k.Landed(false));  // flying in
    k.Keep(std::nullopt);
    CHECK(!k.Landed(false));
    k.Keep(40);
    CHECK(!k.Landed(true));  // flying out
    k.Keep(std::nullopt);
    CHECK(k.Landed(true) && Near(k.last, 40));
    CHECK(!k.Landed(true));  // once
    k.Keep(40);
    k.Landed(true);
    k.Keep(std::nullopt);
    CHECK(!k.Landed(false));  // switched on again as it landed
}

// Player one's ammo panel in couch co-op, as the game lays it out at 1280x720: the two panels
// are 334 wide in a grid 39 from the right edge, player one's first.
void TestAscentAmmo() {
    std::printf("-- the ascent ammo panels\n");
    using cameraunlock::unreal::split::PartOf;
    using Two = cameraunlock::unreal::split::Two;
    using Three = cameraunlock::unreal::split::Three;
    using Four = cameraunlock::unreal::split::Four;
    // Measured at 1280x720 with four players: the grid is four panels wide, 39 from the window's right edge.
    const auto where = [](int player, int players, Two two, Three three, Four four) {
        const float grid = 334.0f * static_cast<float>(players);
        const ascent::ammo::Layout l{{{grid + 39 - 1922, -71}, {1922, 1081}}, {grid, 1010}, {334, 170}, player, players};
        const auto part = PartOf(player, players, two, three, four);
        const auto to = part ? ascent::ammo::MoveTo(l, *part) : std::nullopt;
        CHECK(to && to->scale == 1);
        // The panel's left and bottom edges, from the window's top left corner.
        return std::array<float, 2>{334.0f * static_cast<float>(player) + to->by.x - l.window.at.x, 1010 + to->by.y - l.window.at.y};
    };
    const auto at = [](const std::array<float, 2>& p, double left, double bottom) { return Near(p[0], left) && Near(p[1], bottom); };
    const double right = 1922 - 39 - 334, middle = 961 - 39 - 334, half = 540.5;
    const auto two = [&](int p, Two l) { return where(p, 2, l, Three::FavorTop, Four::Grid); };
    CHECK(at(two(0, Two::Vertical), 39, 1081) && at(two(1, Two::Vertical), right, 1081));
    CHECK(at(two(0, Two::Horizontal), right, half) && at(two(1, Two::Horizontal), right, 1081));
    const auto three = [&](int p, Three l) { return where(p, 3, Two::Vertical, l, Four::Grid); };
    CHECK(at(three(0, Three::FavorTop), right, half) && at(three(1, Three::FavorTop), 39, 1081) && at(three(2, Three::FavorTop), right, 1081));
    CHECK(at(three(0, Three::FavorBottom), 39, half) && at(three(1, Three::FavorBottom), right, half) &&
          at(three(2, Three::FavorBottom), right, 1081));
    const auto four = [&](int p, Four l) { return where(p, 4, Two::Vertical, Three::FavorTop, l); };
    CHECK(at(four(0, Four::Grid), 39, half) && at(four(1, Four::Grid), right, half) && at(four(2, Four::Grid), 39, 1081) &&
          at(four(3, Four::Grid), right, 1081));
    CHECK(at(four(1, Four::Vertical), 480.5 + 39, 1081) && at(four(2, Four::Vertical), middle + 480.5, 1081));
    // Folded away, so not laid out.
    CHECK(!ascent::ammo::MoveTo({{{-1215, -71}, {1922, 1081}}, {0, 0}, {0, 0}, 0, 2}, {0, 0, 0.5, 1}));
    // Player two downed: their panel is 290 wide, at the right of a column still 334 wide.
    const ascent::ammo::Layout downed{{{-1215, -71}, {1922, 1081}}, {668, 1010}, {290, 170}, 1, 2};
    const auto stays = ascent::ammo::MoveTo(downed, {0.5, 0, 0.5, 1});
    CHECK(stays && Near(stays->by.x, 0) && Near(stays->by.y, 0));
    const auto left = ascent::ammo::MoveTo(downed, {0, 0, 0.5, 1});
    CHECK(left && Near(668 - 290 + left->by.x + 1215, 39));
}

void TestAscentSplitHud() {
    std::printf("-- the ascent split hud\n");
    namespace hud = ascent::split_hud;
    // The radar covers the window, so what is in its top right corner goes to the part's.
    const hud::Rect window{{0, 0}, {1920, 1080}};
    const auto corner = [&](const cameraunlock::unreal::split::Part& part) {
        const float s = ascent::radar::ScaleFor(part);
        const auto c = hud::PlaceIn(window, window, part, hud::Across::Right, hud::Down::Top, {0, 0}, s);
        CHECK(c && Near(c->scale, s));
        return std::array<float, 2>{960 + 960 * s + c->by.x, 540 - 540 * s + c->by.y};
    };
    const auto at = [](const std::array<float, 2>& p, double x, double y) { return Near(p[0], x) && Near(p[1], y); };
    CHECK(at(corner({0, 0, 0.5, 1}), 960, 0) && at(corner({0.5, 0, 0.5, 1}), 1920, 0));
    CHECK(at(corner({0, 0, 1, 0.5}), 1920, 0) && at(corner({0, 0.5, 0.5, 0.5}), 960, 540) && at(corner({0.5, 0.5, 0.5, 0.5}), 1920, 540));
    // Smaller in a smaller part, but less than the part is.
    CHECK(ascent::radar::ScaleFor({0, 0, 1, 1}) == 1);
    CHECK(ascent::radar::ScaleFor({0, 0, 0.5, 1}) < 1 && ascent::radar::ScaleFor({0, 0, 0.5, 0.5}) < ascent::radar::ScaleFor({0, 0, 0.5, 1}));
    CHECK(ascent::radar::ScaleFor({0, 0, 0.5, 0.5}) > 0.5f);

    using hud::Change;
    using hud::Step;
    using hud::Transform;
    const auto moved = [](float x, float y, float s = 1) { return Transform{{x, y}, {s, s}, {}, 0}; };
    const auto is = [](const std::optional<Transform>& t, float x, float y, float s = 1) {
        return t && t->translation.x == x && t->translation.y == y && t->scale.x == s && t->scale.y == s;
    };
    hud::Held h;
    CHECK(!Step(h, std::nullopt, moved(5, 0)));  // never moved, so the game's
    CHECK(is(Step(h, Change{{-100, 0}, 0.5f}, moved(5, 0)), -95, 0, 0.5f));
    CHECK(!Step(h, Change{{-100, 0}, 0.5f}, moved(-95, 0, 0.5f)));
    CHECK(is(Step(h, Change{{-200, 10}, 0.5f}, moved(-95, 0, 0.5f)), -195, 10, 0.5f));  // the window changed size
    CHECK(is(Step(h, Change{{-200, 10}, 0.75f}, moved(-195, 10, 0.5f)), -195, 10, 0.75f));  // another player joined
    CHECK(is(Step(h, std::nullopt, moved(-195, 10, 0.75f)), 5, 0));
    CHECK(!Step(h, std::nullopt, moved(5, 0)));
    Step(h, Change{{-100, 0}}, moved(5, 0));
    CHECK(is(Step(h, Change{{-100, 0}}, moved(20, 0)), -80, 0));  // the game moved it meanwhile
    CHECK(is(Step(h, std::nullopt, moved(-80, 0)), 20, 0));
    Step(h, Change{{-100, 0}}, moved(5, 0));
    CHECK(!Step(h, std::nullopt, moved(30, 0)));  // the game moved it as the split ended
    // The game changes only the scale, or only the angle: its place is still the one it had.
    Step(h, Change{{-100, 0}, 0.5f}, moved(5, 0));
    CHECK(is(Step(h, Change{{-100, 0}, 0.5f}, moved(-95, 0, 2)), -95, 0, 1));
    CHECK(is(Step(h, std::nullopt, moved(-95, 0, 1)), 5, 0, 2));
    Step(h, Change{{-100, 0}}, moved(5, 0));
    Transform turned = moved(-95, 0);
    turned.angle = 30;
    const auto back = Step(h, std::nullopt, turned);
    CHECK(is(back, 5, 0) && back->angle == 30);
    // A margin shrinks with the widget: 20 by 10 at half scale in the bottom left of the right half.
    const auto corner2 = hud::PlaceIn({{100, 100}, {20, 10}}, {{0, 0}, {200, 100}}, {0.5, 0, 0.5, 1}, hud::Across::Left, hud::Down::Bottom, {8, 4}, 0.5f);
    CHECK(corner2 && Near(110 + corner2->by.x - 5, 104) && Near(105 + corner2->by.y + 2.5, 98));
}

// A marker for something behind the view the engine projected through is kept out of the picture:
// The Ascent's projection mirrors it in front, sliding the wrong way as the view turns.
void TestAscentMarkers() {
    std::printf("-- the ascent markers\n");
    using ascent::markers::OutOfPicture;
    const view::GivenView ahead{true, {100, 200, 50}, {0, 0, 0}};
    CHECK(!OutOfPicture(ahead, {600, 200, 50}));
    CHECK(!OutOfPicture(ahead, {110, 5200, 50}));  // far to the side, still ahead
    CHECK(OutOfPicture(ahead, {-400, 200, 50}));
    CHECK(OutOfPicture(ahead, {90, 5200, 50}));
    CHECK(OutOfPicture(ahead, {100, 200, 50}));
    // The head's turn decides, not the body's: 60 degrees to the right brings this one in and that one out.
    const view::GivenView turned{true, {100, 200, 50}, {0, 60, 0}};
    CHECK(!OutOfPicture(turned, {90, 5200, 50}));
    CHECK(OutOfPicture(turned, {110, -4800, 50}));
    const view::GivenView up{true, {0, 0, 0}, {80, 0, 0}};
    CHECK(!OutOfPicture(up, {-10, 0, 500}));
    CHECK(OutOfPicture(up, {10, 0, -500}));
}

// [reticle] movie: the Scaleform movie players whose viewport is the crosshair.
void TestMovieReticle() {
    std::printf("-- movie reticle\n");
    const profile::Profile p =
        profile::Parse("schema = 1\n[reticle]\nmovie = \"BP_GFxMoviePlayer_Reticle_C\"\ndistance_m = 100\n", "movie");
    CHECK(p.reticle && p.reticle->movies == std::vector<std::string>{"BP_GFxMoviePlayer_Reticle_C"} &&
          std::fabs(p.reticle->distanceCm - 10000.0) < 1e-6);
    CHECK(Throws([] { profile::Parse("schema = 1\n[reticle]\nmovie = \"M\"\nwidget = \"W\"\n", "movie and widget"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[reticle]\nmovie = \"M\"\nhud = \"H\"\n", "movie and hud"); }));

    using reticle::MovieRect;
    // A 500-unit square at the middle of a 3840 x 2160 virtual stage, on a
    // 1280 x 720 screen: three units a pixel.
    CHECK(std::fabs(reticle::MovieUnitsPerPixel(MovieRect{1670, 830, 500, 500}, 1280, 720) - 3.0) < 1e-9);
    // In screen pixels, rounded to whole ones: still centred.
    CHECK(std::fabs(reticle::MovieUnitsPerPixel(MovieRect{557, 277, 167, 167}, 1280, 720) - 1.0) < 0.002);
    // A badge in a corner, and a viewport centred across but not down, are not a crosshair's home.
    CHECK(reticle::MovieUnitsPerPixel(MovieRect{20, 20, 16, 16}, 1280, 720) == 0);
    CHECK(reticle::MovieUnitsPerPixel(MovieRect{1670, 1000, 500, 500}, 1280, 720) == 0);
    CHECK(reticle::MovieUnitsPerPixel(MovieRect{1670, 830, 0, 500}, 1280, 720) == 0);
    // 40 pixels right and 10 up at three units a pixel.
    CHECK((reticle::MovieMoved(MovieRect{1670, 830, 500, 500}, 3.0, 40, -10) == MovieRect{1790, 800, 500, 500}));

    // A viewport read back a few sets late is still one set here; the 17th set
    // back, or one never set, is not.
    reticle::MovieSetHistory sets;
    for (int i = 0; i < 20; ++i) sets.Add(MovieRect{556 - i * 10, 276, 166, 166});
    CHECK(sets.Holds(MovieRect{556 - 19 * 10, 276, 166, 166}));
    CHECK(sets.Holds(MovieRect{556 - 4 * 10, 276, 166, 166}));
    CHECK(!sets.Holds(MovieRect{556 - 3 * 10, 276, 166, 166}));
    // Read back a unit off, as Dead Island 2's GetViewport does.
    CHECK(sets.Holds(MovieRect{556 - 4 * 10 - 1, 275, 166, 166}));
    CHECK(!sets.Holds(MovieRect{556 - 4 * 10 - 5, 276, 166, 166}));
    CHECK(!sets.Holds(MovieRect{312, 275, 166, 166}));
    sets.Reset();
    CHECK(!sets.Holds(MovieRect{556 - 19 * 10, 276, 166, 166}));

    // In VR our mark in the world stands in for it: put away, the whole movie is off the screen, and neither that place
    // read back nor an earlier one is taken for a home, so it comes back to where the game had it.
    using Read = reticle::MoviePlace::Read;
    for (const auto& [game, width, height] : {std::tuple{MovieRect{556, 276, 166, 166}, 1280.0, 720.0}, std::tuple{MovieRect{2310, 470, 500, 500}, 5120.0, 1440.0},
                                              std::tuple{MovieRect{1670, 830, 500, 500}, 1280.0, 720.0}}) {
        reticle::MoviePlace place;
        CHECK(place.See(game, width, height) == Read::NewHome && place.home == game);
        const MovieRect away = place.Away(width);
        CHECK(away.x > width * place.perPixel && away.y == game.y && away.w == game.w && away.h == game.h);
        place.set = away;
        place.sets.Add(away);
        CHECK(place.See(MovieRect{away.x - 1, away.y - 1, away.w, away.h}, width, height) == Read::Kept && place.home == game);
        CHECK(place.Away(width) == away && place.set == away);
        // Put back by the game while it is away: known for that, so it is set again.
        CHECK(place.See(game, width, height) == Read::Kept && place.home == game && place.set != away);
        CHECK(reticle::MovieMoved(place.home, place.perPixel, 0, 0) == game);
        // The window resized meanwhile: the game's own place for it is the new home.
        const MovieRect larger{game.x * 2, game.y * 2, game.w * 2, game.h * 2};
        CHECK(place.See(larger, width * 2, height * 2) == Read::NewHome && place.home == larger);
        CHECK(place.See(MovieRect{20, 20, 16, 16}, width, height) == Read::NotCentred);
    }
}

// [reticle] hud: the HUD class whose canvas draws the crosshair texture.
void TestHudReticle() {
    std::printf("-- hud reticle\n");
    const profile::Profile p = profile::Parse("schema = 1\n[reticle]\nhud = \"HUD_C\"\ndistance_m = 200\n", "hud");
    CHECK(p.reticle && p.reticle->hud == "HUD_C" && std::fabs(p.reticle->distanceCm - 20000.0) < 1e-6);
    CHECK(Throws([] { profile::Parse("schema = 1\n[reticle]\nhud = \"\"\n", "empty hud"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[reticle]\nhud = \"H\"\nwidget = \"W\"\n", "hud and widget"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[reticle]\nhud = \"H\"\nwithin = \"W\"\n", "hud within"); }));

    // Ethan Carter's dot: 16 x 16 at (632, 352) on a 1280 x 720 canvas.
    using reticle::Quad;
    CHECK(reticle::IsCentredQuad(Quad{632, 352, 16, 16, 1, false}, 1280, 720));
    // The full-screen vignette, and a badge in a corner, are not it.
    CHECK(!reticle::IsCentredQuad(Quad{0, 0, 1280, 720, 1, false}, 1280, 720));
    CHECK(!reticle::IsCentredQuad(Quad{20, 20, 16, 16, 1, false}, 1280, 720));
    // A scaled position is where the engine puts it: 316 * 2 + 16 = 648, centred.
    CHECK(reticle::IsCentredQuad(Quad{316, 176, 8, 8, 2, true}, 1280, 720));
    CHECK(!reticle::IsCentredQuad(Quad{632, 352, 8, 8, 2, true}, 1280, 720));
    // DrawTextureSimple gives no size: its top left is taken as the point, and
    // a large centred texture's top left is too far out to be a dot.
    CHECK(reticle::IsCentredQuad(Quad{632, 352, 0, 0, 1, false}, 1280, 720));
    CHECK(!reticle::IsCentredQuad(Quad{490, 210, 0, 0, 1, false}, 1280, 720));
    CHECK(!reticle::IsCentredQuad(Quad{632, 352, 16, 16, 0, false}, 1280, 720));
    CHECK(!reticle::IsCentredQuad(Quad{632, 352, 16, 16, 1, false}, 0, 720));
    const auto [mx, my] = reticle::PositionMove(Quad{316, 176, 8, 8, 2, true}, -300, 40);
    CHECK(std::fabs(mx + 150) < 1e-6f && std::fabs(my - 20) < 1e-6f);
    const auto [ux, uy] = reticle::PositionMove(Quad{632, 352, 16, 16, 2, false}, -300, 40);
    CHECK(std::fabs(ux + 300) < 1e-6f && std::fabs(uy - 40) < 1e-6f);

    // In VR a mark of ours stands for the crosshair, so the game's is off the canvas, and comes back when VR ends.
    for (const Quad& q : {Quad{632, 352, 16, 16, 1, false}, Quad{316, 176, 8, 8, 2, true}, Quad{632, 352, 0, 0, 0.5f, true}}) {
        const auto [ox, oy] = reticle::MoveOffCanvas(q, 1280, 720);
        const float k = q.scalePosition ? q.scale : 1.0f;
        CHECK((q.x + ox) * k > 1280 && (q.y + oy) * k > 720);
    }
    using reticle::HudAim;
    HudAim aim;
    CHECK(aim.Now(1000) == HudAim::By::Game);
    aim.PutAway(1000);
    CHECK(aim.Now(1000) == HudAim::By::Away && aim.Now(1000 + HudAim::kStaleMs) == HudAim::By::Away);
    CHECK(aim.Now(1001 + HudAim::kStaleMs) == HudAim::By::Game);
    aim.PutAway(2000);
    aim.Set({1, 2, 3}, 2010);
    CHECK(aim.Now(2010) == HudAim::By::Aim && aim.Aim().Y == 2);
    CHECK(aim.Now(2011 + HudAim::kStaleMs) == HudAim::By::Game);
    aim.PutAway(3000);
    aim.Clear();
    CHECK(aim.Now(3000) == HudAim::By::Game);
}

// The canvas a HUD's Blueprint draws on goes to the window's picture, whatever size the headset's eyes have.
void TestHudCanvas() {
    std::printf("-- hud canvas\n");
    using hud_canvas::Size;
    // As The Vanishing of Ethan Carter's UCanvas has them.
    const hud_canvas::Fields f{0x40, 0x44, 0x30, 0x34, 0, 4};
    struct Drawn {
        Size size, asked;
        std::array<float, 2> clip;
        bool fitted;
    };
    const auto draw = [&](const Size& canvasSize, const Size& eye, const Size& window) {
        std::array<std::uint8_t, 0x50> canvas{};
        std::array<std::uint8_t, 8> params{};
        const std::array<float, 2> clip{static_cast<float>(canvasSize[0]), static_cast<float>(canvasSize[1])};
        std::memcpy(canvas.data() + 0x40, canvasSize.data(), 8);
        std::memcpy(canvas.data() + 0x30, clip.data(), 8);
        std::memcpy(params.data(), canvasSize.data(), 8);
        Drawn d{};
        d.fitted = hud_canvas::Fit(canvas.data(), params.data(), f, eye, window);
        std::memcpy(d.size.data(), canvas.data() + 0x40, 8);
        std::memcpy(d.clip.data(), canvas.data() + 0x30, 8);
        std::memcpy(d.asked.data(), params.data(), 8);
        return d;
    };
    const Size window{1280, 720};
    for (const Size& eye : {Size{1000, 700}, Size{1548, 1656}}) {
        const Drawn d = draw(eye, eye, window);
        CHECK(d.fitted && d.size == window && d.asked == window && d.clip[0] == 1280 && d.clip[1] == 720);
    }
    // Left as they are: a canvas that is the window's already, one of the game's own of another size, and any while the
    // window has no size, as when it is minimised.
    CHECK(!draw(window, {1000, 700}, window).fitted);
    const Drawn own = draw({512, 512}, {1000, 700}, window);
    CHECK(!own.fitted && own.size == Size({512, 512}) && own.clip[0] == 512 && own.asked == Size({512, 512}));
    CHECK(!draw({1000, 700}, {1000, 700}, {0, 0}).fitted);
}

// [reticle] screen_position: what the HUD's asks for the crosshair's place are answered with.
void TestHudAnswer() {
    std::printf("-- hud answer\n");
    using reticle::HudAnswer;
    using At = std::array<double, 2>;
    constexpr std::uintptr_t kMine = 0x1000, kOther = 0x2000;
    HudAnswer answer;
    CHECK(!answer.For(kMine, 1000) && !answer.LastPlaced());
    answer.Set(kMine, {0.4, 0.6}, 1000);
    CHECK(answer.For(kMine, 1000) == At({0.4, 0.6}) && !answer.For(kOther, 1000));
    CHECK(!answer.For(kMine, 1001 + HudAnswer::kStaleMs) && answer.LastPlaced() == At({0.4, 0.6}));
    // In VR a mark of ours stands for the crosshair, so the HUD's is past the edges, and that is no place it was seen at.
    answer.PutAway(kMine, 2000);
    const std::optional<At> away = answer.For(kMine, 2000);
    CHECK(away && (*away)[0] > 1.5 && (*away)[1] > 1.5 && !answer.For(kOther, 2000));
    CHECK(!answer.LastPlaced());
    // It comes back when VR ends: with the head's next frame, with a menu, or with nothing said for a while.
    CHECK(!answer.For(kMine, 2001 + HudAnswer::kStaleMs));
    answer.Set(kMine, {0.5, 0.575}, 2010);
    CHECK(answer.For(kMine, 2010) == At({0.5, 0.575}));
    answer.PutAway(kMine, 3000);
    answer.Clear();
    CHECK(!answer.For(kMine, 3000));
}

// A native thunk's call to the function it wraps is told from its calls into
// FFrame by RCX holding the object the thunk runs on.
void TestThisCalls() {
    std::printf("-- this calls\n");
    constexpr std::uintptr_t kBegin = 0x10000, kStep = 0x20000, kImpl = 0x30000, kOther = 0x40000;
    std::vector<std::uint8_t> b;
    const auto put = [&](std::initializer_list<std::uint8_t> bytes) { b.insert(b.end(), bytes); };
    const auto call = [&](std::uint8_t op, std::uintptr_t to) {
        const std::int32_t rel = static_cast<std::int32_t>(to - (kBegin + b.size() + 5));
        b.push_back(op);
        for (int i = 0; i < 4; ++i) b.push_back(static_cast<std::uint8_t>(rel >> (8 * i)));
    };
    put({0x48, 0x89, 0x5C, 0x24, 0x08});  // mov [rsp+8], rbx
    put({0x57});                          // push rdi
    put({0x48, 0x83, 0xEC, 0x20});        // sub rsp, 20h
    put({0x48, 0x8B, 0xFA});              // mov rdi, rdx: the frame
    put({0x48, 0x8B, 0xD9});              // mov rbx, rcx: the object
    put({0x48, 0x8B, 0xCF});              // mov rcx, rdi
    call(0xE8, kStep);
    put({0x48, 0x8B, 0xCF});              // mov rcx, rdi
    call(0xE8, kStep);
    put({0x48, 0x8B, 0x4B, 0x10});        // mov rcx, [rbx+10h]: a field, not the object
    call(0xE8, kOther);
    put({0x48, 0x8B, 0xCB});              // mov rcx, rbx
    call(0xE8, kImpl);
    put({0x48, 0x8B, 0x5C, 0x24, 0x30});  // mov rbx, [rsp+30h]
    put({0x48, 0x83, 0xC4, 0x20});        // add rsp, 20h
    put({0x5F});                          // pop rdi
    put({0xC3});                          // ret
    CHECK(ue::ThisCalls(b, kBegin) == (std::set<std::uintptr_t>{kImpl}));

    // A tail jump out with the object in RCX is the wrapped call too; a jump
    // inside the function is a branch; a 32-bit copy carries no pointer.
    b.clear();
    put({0x48, 0x8B, 0xD9});  // mov rbx, rcx
    put({0x48, 0x8B, 0xCA});  // mov rcx, rdx
    call(0xE8, kStep);
    put({0x8B, 0xCB});        // mov ecx, ebx
    call(0xE8, kOther);
    put({0x48, 0x8B, 0xCB});  // mov rcx, rbx
    put({0x74, 0x05});        // je: the object stays in rcx past a branch
    put({0xEB, 0x00});        // jmp: and past a jump over the other side
    call(0xE9, kImpl);
    put({0x48, 0x8B, 0xCB});  // mov rcx, rbx
    call(0xE9, kBegin);       // back to the start: a branch, not a call
    CHECK(ue::ThisCalls(b, kBegin) == (std::set<std::uintptr_t>{kImpl}));

    // DirectCalls takes them all, whatever they are called on; the short jumps are no calls.
    CHECK(ue::DirectCalls(b, kBegin) == (std::set<std::uintptr_t>{kStep, kOther, kImpl, kBegin}));
    // An E8 inside another instruction is not one either: mov rax, imm64.
    CHECK(ue::DirectCalls({0x48, 0xB8, 0xE8, 1, 0, 0, 0, 0, 0, 0, 0xC3}, kBegin).empty());
}

// As Unreal 5's ~FSceneViewFamilyContext does: mov rcx,[rbx+at]; test rcx,rcx; je; mov rax,[rcx]; mov edx,1; call [rax].
void AddDelete(std::vector<std::uint8_t>& b, std::uint32_t at, std::uint8_t andFree = 1) {
    for (const int byte : {0x48, 0x8B, 0x8B}) b.push_back(static_cast<std::uint8_t>(byte));
    for (int i = 0; i < 4; ++i) b.push_back(static_cast<std::uint8_t>(at >> (8 * i)));
    for (const int byte : {0x48, 0x85, 0xC9, 0x74, 0x0A, 0x48, 0x8B, 0x01, 0xBA, int{andFree}, 0, 0, 0, 0xFF, 0x10}) b.push_back(static_cast<std::uint8_t>(byte));
}

void TestUpscalersOfFrame() {
    std::printf("-- where an engine's frame has its upscalers\n");
    using Fields = std::set<std::size_t>;
    std::vector<std::uint8_t> b;
    CHECK(ue::FieldsDeleted(b).empty());
    AddDelete(b, 0x168), AddDelete(b, 0x170);
    b.push_back(0xC3);
    CHECK(ue::FieldsDeleted(b) == (Fields{0x168, 0x170}));
    b.clear();
    AddDelete(b, 0x168, 0);  // without giving its memory back
    CHECK(ue::FieldsDeleted(b).empty());

    Arena a;
    const auto deletes = [&](std::initializer_list<std::uint32_t> fields) {
        std::vector<std::uint8_t> code;
        for (const std::uint32_t at : fields) AddDelete(code, at);
        code.push_back(0xC3);
        return a.Function(code);
    };
    const auto upscalers = [&](std::initializer_list<std::uintptr_t> called) {
        const std::uintptr_t draw = a.Function(std::vector<std::uint8_t>(called.size() * 5 + 1, 0x90));
        std::uintptr_t at = draw;
        for (const std::uintptr_t to : called) {
            a.Put(at, std::uint8_t{0xE8});
            a.Put(at + 1, static_cast<std::int32_t>(to - (at + 5)));
            at += 5;
        }
        return ue::UpscalersOfFrame(a, a, a.module, draw);
    };
    const std::uintptr_t frames = deletes({0x168, 0x170, 0x178}), older = deletes({0x120, 0x128, 0x130, 0x138});
    const std::uintptr_t two = deletes({0x168, 0x170}), apart = deletes({0x108, 0x110, 0x130}), many = deletes({0x100, 0x108, 0x110, 0x118, 0x120});
    CHECK(upscalers({two, frames, apart, many}) == (Fields{0x168, 0x170, 0x178}));
    CHECK(upscalers({older}) == (Fields{0x120, 0x128, 0x130, 0x138}));
    CHECK(upscalers({frames, deletes({0x168, 0x170, 0x178})}) == (Fields{0x168, 0x170, 0x178}));
    CHECK(upscalers({frames, older}).empty());
    CHECK(upscalers({two, apart, many}).empty() && upscalers({}).empty());
}

void TestGettersOf() {
    std::printf("-- the engine's way to its renderer\n");
    constexpr std::uintptr_t kBegin = 0x140001000, kRenderer = kBegin + 0x900, kOther = kBegin + 0xA00;
    std::vector<std::uint8_t> b;
    const auto put = [&](std::initializer_list<std::uint8_t> bytes) { b.insert(b.end(), bytes); };
    const auto call = [&](std::uintptr_t to) {
        const auto rel = static_cast<std::int32_t>(to - (kBegin + b.size() + 5));
        put({0xE8});
        for (int i = 0; i < 4; ++i) b.push_back(static_cast<std::uint8_t>(rel >> (8 * i)));
    };
    // ABZU's Draw: GetRendererModule().BeginRenderingViewFamily(canvas, &family).
    const std::initializer_list<std::uint8_t> canvas{0x48, 0x8B, 0x54, 0x24, 0x70}, family{0x4C, 0x8D, 0x85, 0x50, 1, 0, 0},
        object{0x48, 0x8B, 0xC8}, vtable{0x4C, 0x8B, 0x08};
    call(kOther);
    put({0xFF, 0x50, 0x40});  // call [rax+0x40], on whatever is in rcx
    call(kRenderer);
    put(canvas), put(family), put(object), put(vtable);
    put({0x41, 0xFF, 0x51, 0x40});  // call [r9+0x40]
    CHECK(ue::GettersOf(b, kBegin, 0x40) == std::set<std::uintptr_t>{kRenderer});
    CHECK(ue::GettersOf(b, kBegin, 0x48).empty());
    // Another virtual call comes between the two.
    b.clear();
    call(kRenderer);
    put(object), put(vtable);
    put({0x41, 0xFF, 0x51, 0x08});
    put({0x41, 0xFF, 0x51, 0x40});
    CHECK(ue::GettersOf(b, kBegin, 0x40).empty());

    // Subnautica 2's: cmp byte [rsp+0x60], 0; mov rcx, [rax]; je; mov r9, [rcx+0x40]; the arguments; mov rcx, rax; call r9;
    // jmp; mov rdx, [rcx+0x130]; mov rcx, rax; call rdx.
    const auto throughRegister = [&](std::uint8_t slot, std::uint8_t callee) {
        b.clear();
        call(kRenderer);
        put({0x80, 0x7C, 0x24, 0x60, 0x00}), put({0x48, 0x8B, 0x08}), put({0x74, 0x17});
        put({0x4C, 0x8B, 0x49, slot}), put({0x4C, 0x8D, 0x85, 0x30, 2, 0, 0}), put({0x48, 0x8B, 0x55, 0x90}), put({0x48, 0x8B, 0xC8});
        put({0x41, 0xFF, callee}), put({0xEB, 0x0C});
        put({0x48, 0x8B, 0x91, 0x30, 1, 0, 0}), put({0x48, 0x8B, 0xC8}), put({0xFF, 0xD2});
    };
    throughRegister(0x40, 0xD1);
    CHECK(ue::GettersOf(b, kBegin, 0x40) == std::set<std::uintptr_t>{kRenderer});
    CHECK(ue::GettersOf(b, kBegin, 0x48).empty());
    throughRegister(0x48, 0xD1);
    CHECK(ue::GettersOf(b, kBegin, 0x40).empty());
    throughRegister(0x40, 0xD2);  // call r10, which holds something else
    CHECK(ue::GettersOf(b, kBegin, 0x40).empty());
    // A register that held the table, the answer or the function and is written to since holds it no more.
    const auto after = [&](std::initializer_list<std::uint8_t> code) {
        b.clear();
        call(kRenderer), put(code);
        return ue::GettersOf(b, kBegin, 0x40);
    };
    CHECK((after({0x48, 0x8B, 0x08, 0x48, 0x8B, 0xC8, 0x48, 0x8B, 0x51, 0x40, 0xFF, 0xD2}).empty()));  // mov rcx, rax before the function is read
    CHECK((after({0x48, 0x8B, 0x43, 0x10, 0x48, 0x8B, 0x08, 0x4C, 0x8B, 0x49, 0x40, 0x48, 0x8B, 0xC8, 0x41, 0xFF, 0xD1}).empty()));  // mov rax, [rbx+0x10]
    CHECK((after({0x48, 0x8B, 0x08, 0x4C, 0x8B, 0x49, 0x40, 0x48, 0x8B, 0xC8, 0x4C, 0x8B, 0x4B, 0x40, 0x41, 0xFF, 0xD1}).empty()));  // mov r9, [rbx+0x40]
    CHECK((after({0x48, 0x8B, 0x08, 0x4C, 0x8B, 0x49, 0x40, 0x48, 0x8B, 0xC8, 0x31, 0xC0, 0x41, 0xFF, 0xD1}) == std::set<std::uintptr_t>{kRenderer}));  // xor eax, eax, once rcx has it

    // GetRendererModule: sub rsp, 0x28; mov rax, [rip + 0x100]; test rax, rax.
    CHECK(ue::FirstGlobal({0x48, 0x83, 0xEC, 0x28, 0x48, 0x8B, 0x05, 0, 1, 0, 0, 0x48, 0x85, 0xC0}, kBegin) == kBegin + 11 + 0x100);
    CHECK(ue::FirstGlobal({0x8B, 0x05, 0, 1, 0, 0, 0xC3}, kBegin) == 0);
    CHECK(ue::FirstGlobal({0x74, 0x00, 0x48, 0x8B, 0x05, 0, 1, 0, 0, 0xC3}, kBegin) == 0);
}

void TestNotUe3() {
    Arena a;
    a.Narrow("ULocalPlayerexecDeProjectile");
    a.Wide("DeprojectScreenToWorld");
    CHECK(!ue3::LooksLikeUe3(a, a.module));
}

// Where the HUD's canvas crosshair goes for an aim its Project put at a point
// of the canvas.
void TestHudAimMove() {
    std::printf("-- hud aim move\n");
    namespace cu = cameraunlock::unreal;
    // In view: from the middle of the canvas to the point.
    const reticle::AimMove in = reticle::MoveToAim(cu::FVector{700, 300, 1}, 1280, 720);
    CHECK(!in.behind && in.dx == 60.0f && in.dy == -60.0f);
    const reticle::AimMove middle = reticle::MoveToAim(cu::FVector{640, 360, 0.5}, 1280, 720);
    CHECK(!middle.behind && middle.dx == 0.0f && middle.dy == 0.0f);
    // Out of view in front: held at the edge it went out by.
    const reticle::AimMove left = reticle::MoveToAim(cu::FVector{-50, 300, 1}, 1280, 720);
    CHECK(!left.behind && left.dx == -640.0f && left.dy == -60.0f);
    const reticle::AimMove low = reticle::MoveToAim(cu::FVector{1500, 900, 1}, 1280, 720);
    CHECK(!low.behind && low.dx == 640.0f && low.dy == 360.0f);
    // Behind the eye (depth 0 or less), or a point that is not a number: four canvases off.
    const reticle::AimMove behind = reticle::MoveToAim(cu::FVector{700, 300, 0}, 1280, 720);
    CHECK(behind.behind && behind.dx == 5120.0f && behind.dy == 2880.0f);
    CHECK(reticle::MoveToAim(cu::FVector{700, 300, -3}, 1280, 720).behind);
    // The edge itself is in view, and half an odd canvas is not rounded.
    const reticle::AimMove edge = reticle::MoveToAim(cu::FVector{1280, 720, 1}, 1280, 720);
    CHECK(!edge.behind && edge.dx == 640.0f && edge.dy == 360.0f);
    const reticle::AimMove odd = reticle::MoveToAim(cu::FVector{0, 0, 1}, 1281, 721);
    CHECK(!odd.behind && odd.dx == -640.5f && odd.dy == -360.5f);
    CHECK(reticle::MoveToAim(cu::FVector{std::nan(""), 300, 1}, 1280, 720).behind);
    CHECK(reticle::MoveToAim(cu::FVector{700, std::numeric_limits<double>::infinity(), 1}, 1280, 720).behind);
    CHECK(reticle::MoveToAim(cu::FVector{700, 300, std::nan("")}, 1280, 720).behind);
}

// The lens read off the engine's projection, and the line the shot takes
// through the game's crosshair point of the clean view.
void TestScreenPositionLens() {
    std::printf("-- screen position lens\n");
    namespace cu = cameraunlock::unreal;
    // A probe a tenth off the axis landing 160 px right of and 160 px above the middle of 1280 x 720.
    const reticle::Lens lens = reticle::LensOf(800, 200, 1280, 720, 0.1);
    CHECK(Near(lens.kx, 160.0 / 640.0 / 0.1) && Near(lens.ky, 160.0 / 360.0 / 0.1));
    // Left of the middle or below it reads backwards, which the caller refuses.
    const reticle::Lens backwards = reticle::LensOf(600, 400, 1280, 720, 0.1);
    CHECK(backwards.kx < 0 && backwards.ky < 0);

    const cu::FQuat4d level = cu::QuatFromEulerDeg(0, 0, 0);
    // The middle of the view is the view's own axis.
    const cu::FVector ahead = reticle::ShotDirection(level, {0.5, 0.5}, reticle::Lens{2, 4});
    CHECK(Near(ahead.X, 1) && Near(ahead.Y, 0) && Near(ahead.Z, 0));
    // Three quarters across and a quarter down: right by 0.5 / kx and up by 0.5 / ky, made a unit.
    const cu::FVector off = reticle::ShotDirection(level, {0.75, 0.25}, reticle::Lens{2, 4});
    const double len = std::sqrt(1 + 0.25 * 0.25 + 0.125 * 0.125);
    CHECK(Near(off.X, 1 / len) && Near(off.Y, 0.25 / len) && Near(off.Z, 0.125 / len));
    // The clean view's turn carries it.
    const cu::FQuat4d turned = cu::QuatFromEulerDeg(10, 40, 0);
    const cu::FVector carried = reticle::ShotDirection(turned, {0.75, 0.25}, reticle::Lens{2, 4});
    const cu::FVector expected = cu::QuatRotateVec(turned, {1 / len, 0.25 / len, 0.125 / len});
    CHECK(Near(carried.X, expected.X) && Near(carried.Y, expected.Y) && Near(carried.Z, expected.Z));
    CHECK(Near(std::sqrt(carried.X * carried.X + carried.Y * carried.Y + carried.Z * carried.Z), 1));
}

// The shared view frame is Unreal's own: crossing it changes no number.
void TestUeFrame() {
    std::printf("-- ue frame\n");
    namespace cu = cameraunlock::unreal;
    const Vec3 v = ue_frame::In(cu::FVector{1, -2, 3});
    CHECK(v.x == 1 && v.y == -2 && v.z == 3);
    const Rot r = ue_frame::In(cu::FRotator{10, -20, 30});
    CHECK(r.pitch == 10 && r.yaw == -20 && r.roll == 30);
    const cu::FVector back = ue_frame::Out(v);
    CHECK(back.X == 1 && back.Y == -2 && back.Z == 3);
    const cu::FRotator turn = ue_frame::Out(r);
    CHECK(turn.Pitch == 10 && turn.Yaw == -20 && turn.Roll == 30);
    // A flight keeps roll and location through the crossing at both ends.
    const first_person::Flown game{{-500, 20, 800}, {-50, 10, 7}, 40};
    const first_person::Flown eye{{0, 5, 170}, {0, 80, -4}, 90};
    const first_person::Flown start = first_person::Fly(game, eye, 0);
    CHECK(Near(start.location.X, -500) && Near(start.location.Y, 20) && Near(start.location.Z, 800) &&
          Near(start.rotation.Pitch, -50) && Near(start.rotation.Yaw, 10) && Near(start.rotation.Roll, 7) && Near(start.fov, 40));
    const first_person::Flown end = first_person::Fly(game, eye, 1);
    CHECK(Near(end.location.X, 0) && Near(end.location.Y, 5) && Near(end.location.Z, 170) && Near(end.rotation.Pitch, 0) &&
          Near(end.rotation.Yaw, 80) && Near(end.rotation.Roll, -4) && Near(end.fov, 90));
}

// Where a walk stops and what it says, by the kind of step it stopped at.
void TestPathStops(const Generation& g) {
    std::printf("-- profile paths that stop, %s\n", g.label);
    World w(g);
    const DiscoveryResult r = Discover(w.arena, w.arena.module, w.arena);
    CHECK(r.found.has_value());
    if (!r.found) return;
    const Reflection refl(r.found->objects, r.found->layout);
    int calls = 0;
    PathReader reader(refl,
                      [&calls](std::uintptr_t, std::uintptr_t, std::uint8_t* params) {
                          ++calls;
                          params[1] = 1;
                      },
                      [] { return 0.0; });
    const std::uintptr_t pawn = w.obj.at("pawn");
    std::string why;
    bool missing = false;

    // A function or a parameter the class does not have is missing, and nothing is called.
    auto v = reader.Read(ParsePath("pawn.Weapon.Missing()"), pawn, why, &missing);
    CHECK(!v && missing && why == "TestWeapon has no function Missing");
    v = reader.Read(ParsePath("pawn.GetState(Nope)"), pawn, why, &missing);
    CHECK(!v && missing && why == "GetState has no parameter Nope");
    CHECK_EQ(calls, 0);
    v = reader.Read(ParsePath("pawn.GetState()"), pawn, why, &missing);
    CHECK(v && !missing);
    CHECK_EQ(calls, 1);

    // A value that is not an object ends the walk, named by the steps taken to it.
    v = reader.Read(ParsePath("pawn.Health.Zoom"), pawn, why, &missing);
    CHECK(!v && !missing && why == "pawn.Health is 75, not an object to walk into");
    v = reader.Read(ParsePath("pawn.GetState().Zoom"), pawn, why, &missing);
    CHECK(!v && !missing && why == "pawn.GetState() is false, not an object to walk into");
    v = reader.Read(ParsePath("pawn.[TestWeapon].bAiming.Zoom"), pawn, why, &missing);
    CHECK(!v && !missing && why == "pawn.[TestWeapon].bAiming is false, not an object to walk into");
    v = reader.Read(ParsePath("pawn.<TestInput>.Mode.Zoom"), pawn, why, &missing);
    CHECK(!v && !missing && why == "pawn.<TestInput>.Mode is 1, not an object to walk into");

    // A struct holds no objects by class and has no functions.
    v = reader.Read(ParsePath("pawn.Aim.[TestWeapon]"), pawn, why, &missing);
    CHECK(!v && !missing && why == "pawn.Aim is a struct, which holds and owns no objects by class");
    v = reader.Read(ParsePath("pawn.Aim.<TestInput>"), pawn, why, &missing);
    CHECK(!v && !missing && why == "pawn.Aim is a struct, which holds and owns no objects by class");
    v = reader.Read(ParsePath("pawn.Aim.GetState()"), pawn, why, &missing);
    CHECK(!v && !missing && why == "pawn.Aim is a struct, which has no functions to call");

    v = reader.Read(ParsePath("pawn.Players[0]"), pawn, why, &missing);
    CHECK(!v && !missing && why == "path 'pawn.Players[0]': an array element is read on UE3 only");

    // A typed name the class lacks lists what it has under names that begin so.
    v = reader.Read(ParsePath("pawn.Health:FloatProperty"), pawn, why, &missing);
    CHECK(!v && missing && why == "TestPawn has no property Health of type FloatProperty (has Health IntProperty)");
    // A typed pattern lists nothing: the pattern's own '*' is matched as a character.
    v = reader.Read(ParsePath("pawn.Hea*:FloatProperty"), pawn, why, &missing);
    CHECK(!v && missing && why == "TestPawn has no property Hea* of type FloatProperty (nor one named like it)");
}

// Which vtable functions FindStructGetter reads as getters.
void TestStructGetterShapes() {
    std::printf("-- struct getter shapes\n");
    Arena a;
    std::string why;
    const auto vtable = [&](std::uintptr_t fn) {
        const std::uintptr_t vt = a.Data(16);
        a.Put(vt, fn);
        return vt;
    };
    // A function with no unwind entry: in the padding after one that has, with
    // nothing but nops in the 64 bytes that follow.
    const auto leaf = [&](const std::vector<std::uint8_t>& body) {
        const std::uintptr_t at = a.Function({0xC3}) + 16;
        a.PutBytes(at, body);
        a.Function(std::vector<std::uint8_t>(96, 0x90));
        return at;
    };
    const std::string none = "no function of 1 in the vtable reads every named field and hands it back through its out pointer";

    // The C3 in the immediate is not taken for the ret.
    const std::uintptr_t immediate = leaf({0xB8, 0xC3, 0, 0, 0,         // mov eax, 0xC3
                                           0x8B, 0x81, 0x60, 0x0E, 0, 0,  // mov eax, [rcx+0xE60]
                                           0x48, 0x8B, 0xC2,              // mov rax, rdx
                                           0xC3});                        // ret
    CHECK_EQ(FindStructGetter(a, a, a.module, vtable(immediate), {0xE60}, why), immediate);

    // A leaf that does not end in a ret is no getter.
    const std::uintptr_t jumps = leaf({0x8B, 0x81, 0x60, 0x0E, 0, 0,  // mov eax, [rcx+0xE60]
                                       0x48, 0x8B, 0xC2,              // mov rax, rdx
                                       0xE9, 0, 0, 0, 0});            // jmp
    why.clear();
    CHECK_EQ(FindStructGetter(a, a, a.module, vtable(jumps), {0xE60}, why), std::uintptr_t{0});
    CHECK(why == none);

    const std::vector<std::uint8_t> plain{0xF2, 0x0F, 0x10, 0x81, 0x60, 0x0E, 0, 0,  // movsd xmm0, [rcx+0xE60]
                                          0x48, 0x8B, 0xC2,                        // mov rax, rdx
                                          0xF2, 0x0F, 0x11, 0x02,                  // movsd [rdx], xmm0
                                          0xC3};                                   // ret
    const std::uintptr_t whole = a.Function(plain);
    // With no fields named, any function that hands back through its out pointer fits.
    CHECK_EQ(FindStructGetter(a, a, a.module, vtable(whole), {}, why), whole);
    // An entry that points into the middle of a function is not read.
    why.clear();
    CHECK_EQ(FindStructGetter(a, a, a.module, vtable(whole + 8), {}, why), std::uintptr_t{0});
    CHECK(why == none);

    // 64 bytes is a getter, 65 is not.
    const auto padded = [&](std::size_t nops) {
        std::vector<std::uint8_t> body(nops, 0x90);
        body.insert(body.end(), plain.begin(), plain.end());
        return a.Function(body);
    };
    const std::uintptr_t longest = padded(48), tooLong = padded(49);
    CHECK_EQ(FindStructGetter(a, a, a.module, vtable(longest), {0xE60}, why), longest);
    why.clear();
    CHECK_EQ(FindStructGetter(a, a, a.module, vtable(tooLong), {0xE60}, why), std::uintptr_t{0});
    CHECK(why == none);

    why.clear();
    CHECK_EQ(FindStructGetter(a, a, a.module, a.Data(16), {0xE60}, why), std::uintptr_t{0});
    CHECK(why == "the class default object's vtable holds no code");
}

// A slot of each of the three ways builds lay the object array out.
void TestObjectAt() {
    std::printf("-- object array slots\n");
    Arena a;
    const std::uintptr_t one = a.Heap(0x30), two = a.Heap(0x30), five = a.Heap(0x30);
    constexpr std::size_t kItem = 0x18;

    // Fixed: ObjObjects points at the items.
    const std::uintptr_t items = a.Heap(kItem * 8), fixedMember = a.Data(16);
    a.Put(fixedMember, items);
    a.Put(items + kItem * 1, one);
    a.Put(items + kItem * 2 + 8, two);
    const ObjectArray fixed{false, fixedMember, kItem, 0, 0x0C};
    CHECK_EQ(ObjectAt(a, fixed, 1), one);
    CHECK_EQ(ObjectAt(a, fixed, 0), std::uintptr_t{0});
    CHECK_EQ(ObjectAt(a, fixed, -1), std::uintptr_t{0});
    // The object pointer 8 bytes into its item.
    const ObjectArray packed{false, fixedMember, kItem, 8, 0x0C};
    CHECK_EQ(ObjectAt(a, packed, 2), two);

    // Chunked: ObjObjects points at a table of chunks of items.
    const std::uintptr_t chunk0 = a.Heap(kItem * 4), chunk1 = a.Heap(kItem * 4), table = a.Heap(32), chunkedMember = a.Data(16);
    a.Put(chunkedMember, table);
    a.Put(table, chunk0);
    a.Put(table + 8, chunk1);
    a.Put(chunk1 + kItem * 1, five);
    ObjectArray chunked{true, chunkedMember, kItem, 0, 0x14};
    chunked.chunkElements = 4;
    CHECK_EQ(ObjectAt(a, chunked, 5), five);
    CHECK_EQ(ObjectAt(a, chunked, 4), std::uintptr_t{0});
    // A slot in a chunk the table does not have.
    CHECK_EQ(ObjectAt(a, chunked, 9), std::uintptr_t{0});

    // Inline: ObjObjects is the table itself, of chunks of object pointers.
    const std::uintptr_t pointers0 = a.Heap(8 * 4), pointers1 = a.Heap(8 * 4), inlineTable = a.Data(32);
    a.Put(inlineTable, pointers0);
    a.Put(inlineTable + 8, pointers1);
    a.Put(pointers1 + 8 * 1, five);
    ObjectArray inlined{false, inlineTable, 8, 0, 0x10};
    inlined.inlineChunks = true;
    inlined.chunkElements = 4;
    CHECK_EQ(ObjectAt(a, inlined, 5), five);
    CHECK_EQ(ObjectAt(a, inlined, 1), std::uintptr_t{0});
    // Inline is asked first: the chunked flag changes nothing for it.
    inlined.chunked = true;
    CHECK_EQ(ObjectAt(a, inlined, 5), five);

    // An ObjObjects member that does not read.
    const ObjectArray nowhere{true, 0x1000, kItem, 0, 0x14};
    CHECK_EQ(ObjectAt(a, nowhere, 0), std::uintptr_t{0});
}

// The way a steered view faces and where a world point falls in its picture.
void TestSteeringView() {
    std::printf("-- steering view\n");
    namespace st = steering;
    namespace cu = ::cameraunlock::unreal;
    const auto is = [](const cu::FVector& v, double x, double y, double z) { return Near(v.X, x) && Near(v.Y, y) && Near(v.Z, z); };
    // X is ahead, Y to the right and Z up; yaw turns to the right and pitch up.
    CHECK(is(st::Ahead(0, 0), 1, 0, 0));
    CHECK(is(st::Ahead(0, 90), 0, 1, 0));
    CHECK(is(st::Ahead(90, 0), 0, 0, 1));
    CHECK(is(st::Ahead(0, -90), 0, -1, 0));
    CHECK(is(st::PointAlong({1, 2, 3}, {0, 1, 0}, 5), 1, 7, 3));
    CHECK(is(st::PointAlong({1, 2, 3}, st::Ahead(0, 180), 2), -1, 2, 3));
    const st::Vec3f f = st::ToFloats({1.5, -2.25, 3});
    CHECK(f.X == 1.5f && f.Y == -2.25f && f.Z == 3.0f);

    double x = 7, y = 7;
    constexpr auto H = ::cameraunlock::camera::FovAxis::Horizontal, V = ::cameraunlock::camera::FovAxis::Vertical;
    // A 16:9 picture 90 degrees wide: the right edge is as far right as ahead,
    // the top edge 9/16 of that up.
    CHECK(st::Project({100, 0, 0}, {0, 0, 0}, {0, 0, 0}, 90, H, 1280, 720, x, y) && Near(x, 0) && Near(y, 0));
    CHECK(st::Project({100, 100, 0}, {0, 0, 0}, {0, 0, 0}, 90, H, 1280, 720, x, y) && Near(x, 1) && Near(y, 0));
    CHECK(st::Project({100, -50, 0}, {0, 0, 0}, {0, 0, 0}, 90, H, 1280, 720, x, y) && Near(x, -0.5) && Near(y, 0));
    CHECK(st::Project({100, 0, 56.25}, {0, 0, 0}, {0, 0, 0}, 90, H, 1280, 720, x, y) && Near(x, 0) && Near(y, 1));
    CHECK(st::Project({100, 0, -56.25}, {0, 0, 0}, {0, 0, 0}, 90, H, 1280, 720, x, y) && Near(x, 0) && Near(y, -1));
    // A narrower view puts the same point further out.
    CHECK(st::Project({100, 50, 0}, {0, 0, 0}, {0, 0, 0}, 53.13010235415598, H, 1280, 720, x, y) && Near(x, 1));
    // From where the eye is, the way it faces.
    CHECK(st::Project({10, 120, 30}, {10, 20, 30}, {0, 90, 0}, 90, H, 1280, 720, x, y) && Near(x, 0) && Near(y, 0));
    CHECK(st::Project({-90, 120, 30}, {10, 20, 30}, {0, 90, 0}, 90, H, 1280, 720, x, y) && Near(x, 1) && Near(y, 0));
    CHECK(st::Project({0, 0, 100}, {0, 0, 0}, {90, 0, 0}, 90, H, 1280, 720, x, y) && Near(x, 0) && Near(y, 0));
    // A point no more than a unit ahead, or behind, is not in the picture, and
    // x and y are left as they were.
    x = 7, y = 7;
    CHECK(!st::Project({1, 0, 0}, {0, 0, 0}, {0, 0, 0}, 90, H, 1280, 720, x, y));
    CHECK(!st::Project({-100, 10, 10}, {0, 0, 0}, {0, 0, 0}, 90, H, 1280, 720, x, y));
    CHECK(x == 7 && y == 7);
    CHECK(st::Project({1.5, 0, 0}, {0, 0, 0}, {0, 0, 0}, 90, H, 1280, 720, x, y));
    // A vertical FOV (MaintainYFOV): the top edge is as far up as ahead at 90
    // degrees, and the right edge 16/9 of that across.
    CHECK(st::Project({100, 0, 100}, {0, 0, 0}, {0, 0, 0}, 90, V, 1280, 720, x, y) && Near(x, 0) && Near(y, 1));
    CHECK(st::Project({100, 177.77777777777777, 0}, {0, 0, 0}, {0, 0, 0}, 90, V, 1280, 720, x, y) && Near(x, 1) && Near(y, 0));
    // 32:9 at 5120x1440: a vertical 59 degrees spans 3.56 times as far across as up.
    const double up = std::tan(59 * st::kDegToRad / 2) * 100;
    CHECK(st::Project({100, up * 32 / 9, up}, {0, 0, 0}, {0, 0, 0}, 59, V, 5120, 1440, x, y) && Near(x, 1) && Near(y, 1));
    // The same view measured across: the horizontal FOV that draws it puts the corner in the same place.
    const double across = 2 * std::atan(std::tan(59 * st::kDegToRad / 2) * 32 / 9) / st::kDegToRad;
    CHECK(st::Project({100, up * 32 / 9, up}, {0, 0, 0}, {0, 0, 0}, across, H, 5120, 1440, x, y) && Near(x, 1) && Near(y, 1));
}

// The RenderWare 2D quad function's texture idiom, written one instruction per
// line with test-picked displacements and offsets.
std::vector<std::uint8_t> QuadIdiom(bool alignNop, std::size_t gap) {
    std::vector<std::uint8_t> b = {0x48, 0x89, 0x5c, 0x24, 0x08};  // mov [rsp+8], rbx
    b.insert(b.end(), {0x48, 0x8b, 0x05, 0x10, 0x20, 0x30, 0x00});  // mov rax, [rip+0x302010]
    for (std::size_t i = 0; i < gap; ++i) b.push_back(0x90);  // nop
    const std::vector<std::vector<std::uint8_t>> rest = {
        {0xc7, 0x45, 0xe0, 0xff, 0xff, 0xff, 0xff},  // mov dword [rbp-0x20], -1
        {0xc7, 0x45, 0xe4, 0x00, 0x00, 0x00, 0x00},  // mov dword [rbp-0x1c], 0
        {0x48, 0x85, 0xc0},                          // test rax, rax
        {0x74, 0x10},                                // je +0x10
        {0x48, 0x8b, 0x50, 0x48},                    // mov rdx, [rax+0x48]
        {0x48, 0x85, 0xd2},                          // test rdx, rdx
        {0x75, 0x04},                                // jne +4
        {0x48, 0x8b, 0x50, 0x30},                    // mov rdx, [rax+0x30]
        {0x48, 0x8d, 0x4d, 0xe0},                    // lea rcx, [rbp-0x20]
        {0xe8, 0x00, 0x01, 0x00, 0x00},              // call +0x100
    };
    for (const auto& l : rest) b.insert(b.end(), l.begin(), l.end());
    if (alignNop) b.insert(b.end(), {0x0f, 0x1f, 0x00});  // nop dword [rax]
    b.insert(b.end(), {0x0f, 0xb6, 0x43, 0x10});           // movzx eax, byte [rbx+0x10]
    for (int i = 0; i < 16; ++i) b.push_back(0xcc);
    return b;
}

}  // namespace

// The camera transition's code as a compiler lays it out: the active camera's
// index scaled by a camera's size (an imul, or a lea and a shift), three
// vectors copied out of the active camera, then its two angles.
std::vector<std::uint8_t> TransitionCode(bool imul, std::int32_t source, std::int32_t target, std::int32_t camPitch, std::int32_t camHeading) {
    std::vector<std::uint8_t> b(32, 0x90);
    const auto bytes = [&](std::initializer_list<std::uint8_t> v) { b.insert(b.end(), v); };
    const auto disp = [&](std::int32_t v) {
        for (int i = 0; i < 4; ++i) b.push_back(static_cast<std::uint8_t>(static_cast<std::uint32_t>(v) >> (8 * i)));
    };
    bytes({0x0f, 0xb6, 0x43, 0x60});  // movzx eax, byte [rbx+0x60]
    if (imul) {
        bytes({0x48, 0x69, 0xc8});  // imul rcx, rax, 0x200
        disp(0x200);
    } else {
        bytes({0x48, 0x8d, 0x0c, 0x80});  // lea rcx, [rax+rax*4]
        bytes({0x48, 0xc1, 0xe1, 0x06});  // shl rcx, 6
    }
    const auto copy = [&](std::int32_t from, std::int32_t to) {
        bytes({0xf2, 0x0f, 0x10, 0x84, 0x19}), disp(from);  // movsd xmm0, [rcx+rbx+from]
        bytes({0xf2, 0x0f, 0x11, 0x83}), disp(to);          // movsd [rbx+to], xmm0
        bytes({0x8b, 0x84, 0x19}), disp(from + 8);          // mov eax, [rcx+rbx+from+8]
        bytes({0x89, 0x83}), disp(to + 8);                  // mov [rbx+to+8], eax
    };
    copy(source, 0x500);
    copy(target, 0x50c);
    copy(source + 24, 0x518);
    bytes({0x8b, 0x84, 0x19}), disp(camPitch);  // mov eax, [rcx+rbx+camPitch]
    bytes({0x89, 0x83}), disp(0x134);        // mov [rbx+0x134], eax
    bytes({0xf3, 0x0f, 0x10, 0x84, 0x19}), disp(camHeading);  // movss xmm0, [rcx+rbx+camHeading]
    b.insert(b.end(), 16, 0x90);
    return b;
}

void TestGtaTrilogyCamera() {
    std::printf("-- the gta trilogy's camera\n");
    namespace gta = gta_trilogy;
    for (const bool imul : {true, false}) {
        const auto b = TransitionCode(imul, 0x300, 0x2b0, 0x284, 0x280);
        const auto found = gta::TransitionIdioms(b.data(), b.size());
        CHECK(found.size() == 1);
        if (found.size() != 1) continue;
        CHECK(found[0].source == 0x300 && found[0].target == 0x2b0 && found[0].camHeading == 0x280 && found[0].activeCam == 0x60);
        CHECK(found[0].camSize == (imul ? 0x200 : 0x140));
        CHECK(b[found[0].at] == 0xf2 && found[0].at == (imul ? 43u : 44u));
    }
    // Not three vectors that are no source, target and up: the target lies before the source.
    const auto backwards = TransitionCode(true, 0x2b0, 0x300, 0x284, 0x280);
    CHECK(gta::TransitionIdioms(backwards.data(), backwards.size()).empty());
    // Nor without the pitch angle straight after the heading angle.
    const auto apart = TransitionCode(true, 0x300, 0x2b0, 0x290, 0x280);
    CHECK(gta::TransitionIdioms(apart.data(), apart.size()).empty());

    // The mode is the 16-bit field read most through the scaled index.
    std::vector<std::uint8_t> reads;
    const auto word = [&](std::initializer_list<std::uint8_t> v) { reads.insert(reads.end(), v); };
    word({0x0f, 0xb7, 0x84, 0x1a, 0xc0, 0x01, 0x00, 0x00});        // movzx eax, word [rdx+rbx+0x1c0]
    word({0x66, 0x83, 0xbc, 0x1a, 0xc0, 0x01, 0x00, 0x00, 0x04});  // cmp word [rdx+rbx+0x1c0], 4
    word({0x0f, 0xbf, 0x84, 0x1a, 0xd0, 0x01, 0x00, 0x00});        // movsx eax, word [rdx+rbx+0x1d0]
    CHECK(!gta::ModeOffset(reads.data(), reads.size()));
    word({0x66, 0x39, 0x84, 0x1a, 0xc0, 0x01, 0x00, 0x00});  // cmp word [rdx+rbx+0x1c0], ax
    CHECK(gta::ModeOffset(reads.data(), reads.size()) == 0x1c0);
    word({0x0f, 0xb7, 0x84, 0x1a, 0xd0, 0x01, 0x00, 0x00});  // movzx eax, word [rdx+rbx+0x1d0]
    word({0x0f, 0xb7, 0x84, 0x1a, 0xd0, 0x01, 0x00, 0x00});  // movzx eax, word [rdx+rbx+0x1d0]
    CHECK(!gta::ModeOffset(reads.data(), reads.size()));

    // cmp word [rcx+rbx+0x1c0], 4; jne; movss xmm0, [rip+0x1000]; movss [rcx+rbx+0x190], xmm0:
    // the follow camera's pitch, and the mode it is read under.
    for (const bool nearJump : {false, true}) {
        std::vector<std::uint8_t> pitch(8, 0x90);
        const auto put = [&](std::initializer_list<std::uint8_t> v) { pitch.insert(pitch.end(), v); };
        put({0x66, 0x83, 0xbc, 0x19, 0xc0, 0x01, 0x00, 0x00, 0x04});  // cmp word [rcx+rbx+0x1c0], 4
        if (nearJump) put({0x75, 0x20});                              // jne
        else put({0x0f, 0x85, 0xff, 0x00, 0x00, 0x00});               // jne
        put({0xf3, 0x0f, 0x10, 0x05, 0x00, 0x10, 0x00, 0x00});        // movss xmm0, [rip+0x1000]
        const std::ptrdiff_t next = static_cast<std::ptrdiff_t>(pitch.size());
        put({0xf3, 0x0f, 0x11, 0x84, 0x19, 0x90, 0x01, 0x00, 0x00});  // movss [rcx+rbx+0x190], xmm0
        pitch.insert(pitch.end(), 16, 0x90);
        const auto read = gta::FollowPitchReads(pitch.data(), pitch.size(), 0x1c0);
        CHECK(read.size() == 1 && read[0].at == next + 0x1000 && read[0].mode == 4);
        // Not under another field's check, nor kept in another register than the one read.
        CHECK(gta::FollowPitchReads(pitch.data(), pitch.size(), 0x1c4).empty());
        pitch[static_cast<std::size_t>(next) + 3] = 0x8c;
        CHECK(gta::FollowPitchReads(pitch.data(), pitch.size(), 0x1c0).empty());
    }

    // The active camera's index read off the rip, and the first camera's mode a known distance past it.
    std::vector<std::uint8_t> active{0x0f, 0xb6, 0x05, 0x00, 0x10, 0x00, 0x00,   // movzx eax, byte [rip+0x1000]
                                     0x90,                                     // nop
                                     0x90,                                     // nop
                                     0x48, 0x8d, 0x0d, 0x33, 0x11, 0x00, 0x00};  // lea rcx, [rip+0x1133]
    const auto at = gta::ActiveCamReads(active.data(), active.size(), 0x13c);
    CHECK(at.size() == 1 && at[0] == 0x1007);
    CHECK(gta::ActiveCamReads(active.data(), active.size(), 0x140).empty());

    // Unreal's yaw -85.12 with the camera's pitch angle 0.05 is what Vice City drew at heading 1.4856 (rig run a3).
    CHECK(std::fabs(gta::YawOfHeading(1.4856) + 85.12) < 0.01 && std::fabs(gta::HeadingOfYaw(-85.12) - 1.4856) < 1e-3);
    CHECK(std::fabs(gta::PitchOfCamPitch(0.05) + 2.865) < 0.01);

    // Taken hold of facing where the game's camera does, the source put behind the target on that heading.
    gta::HeldView view;
    gta::SeenCamera seen;
    seen.heading = 0;
    seen.camPitch = 0.05f;
    seen.target[0] = 10, seen.target[1] = 20;
    seen.source[0] = 5, seen.source[1] = 20;
    gta::ViewStep step = gta::StepHeldView(view, seen);
    CHECK(view.held && step.heading == 0 && std::fabs(step.pitch - 0.05) < 1e-6 && step.writeSource && !step.writeCamPitch);
    CHECK(std::fabs(step.source[0] - 5) < 1e-5 && std::fabs(step.source[1] - 20) < 1e-5);
    // The game has not run a frame: nothing to read or write, and the input seen is kept for when it has.
    seen.source[0] = step.source[0], seen.source[1] = step.source[1];
    seen.input = seen.pitching = true;
    step = gta::StepHeldView(view, seen);
    CHECK(!step.writeSource && step.heading == 0);
    seen.input = seen.pitching = false;
    // A step sideways with the look input given: the string alone turns the camera to atan2(1, 5), and
    // what it turned beyond that, with the pitch, turns the view. The game's pitch is put back.
    seen.target[1] = 21;
    seen.source[0] = 5.2f, seen.source[1] = 20.1f;
    seen.heading = std::atan2(1.0, 5.0) + 0.01;
    seen.camPitch = 0.07f;
    step = gta::StepHeldView(view, seen);
    CHECK(std::fabs(step.heading - 0.01) < 1e-6 && std::fabs(step.pitch - 0.07) < 1e-6);
    CHECK(step.writeCamPitch && step.camPitch == 0.05f && step.writeSource);
    const double behind = std::hypot(10 - 5.2, 21 - 20.1);
    CHECK(std::fabs(step.source[0] - (10 - behind * std::cos(0.01))) < 1e-4 &&
          std::fabs(step.source[1] - (21 - behind * std::sin(0.01))) < 1e-4);
    // No look input, once the frames its last is read over have gone: the view keeps its heading and its
    // pitch whatever the game's camera did, and the game's easing of its own pitch is left to it.
    for (int i = 0; i < gta::kLookFrames + 2; ++i) {
        const double before = step.heading, pitchBefore = step.pitch;
        const float wrote[2]{view.wrote[0], view.wrote[1]};
        seen.target[0] += 0.1f, seen.target[1] += 1;
        seen.source[0] = wrote[0] + 0.3f, seen.source[1] = wrote[1] + 0.2f;
        seen.heading = std::atan2(seen.target[1] - wrote[1], seen.target[0] - wrote[0]) + 0.02;
        seen.camPitch = 0.04f - 0.01f * static_cast<float>(i);
        step = gta::StepHeldView(view, seen);
        if (i >= gta::kLookFrames - 1) {
            CHECK(step.heading == before && step.pitch == pitchBefore && !step.writeCamPitch && view.camPitchKept == seen.camPitch);
        } else {
            CHECK(std::fabs(step.heading - before - 0.02) < 1e-6);
            CHECK(std::fabs(step.pitch - pitchBefore - (seen.camPitch - 0.05f)) < 1e-6 && step.camPitch == 0.05f);
        }
    }
    // The source is never put closer than the hold length, however near the game drew its camera.
    seen.source[0] = seen.target[0] - 0.5f, seen.source[1] = seen.target[1];
    step = gta::StepHeldView(view, seen);
    CHECK(std::fabs(std::hypot(seen.target[0] - step.source[0], seen.target[1] - step.source[1]) - gta::kHoldLength) < 1e-4);
    // A character put somewhere else says nothing of the look input.
    const double kept = step.heading;
    seen.input = seen.pitching = true;
    seen.target[0] += 80;
    seen.source[0] += 80.4f;
    seen.heading = 2;
    step = gta::StepHeldView(view, seen);
    CHECK(step.heading == kept);
    // The view's pitch stops short of straight down.
    seen.input = seen.pitching = true;
    seen.target[0] += 0.1f;
    seen.source[0] += 0.3f;
    seen.heading = std::atan2(seen.target[1] - view.wrote[1], seen.target[0] - view.wrote[0]);
    seen.camPitch = view.camPitchKept + 3.0f;
    step = gta::StepHeldView(view, seen);
    CHECK(step.pitch == gta::kPitchLimit);
    CHECK(step.writeCamPitch && step.camPitch == view.camPitchKept);

    // Taken hold of with the game's camera at the end of its own pitch: the view starts there, and the
    // game's pitch is put near level, where look input still moves it either way.
    gta::HeldView steep;
    gta::SeenCamera down;
    gta::ViewStep lower;
    down.camPitch = 1.0f;
    down.target[0] = 10;
    down.source[0] = 5;
    lower = gta::StepHeldView(steep, down);
    CHECK(lower.pitch == 1.0 && lower.writeCamPitch && lower.camPitch == gta::kLevelBand && steep.camPitchKept == gta::kLevelBand);
    // With no look input, the game's pitch eased past the band is put back to its edge and the view's stays.
    down.source[0] = 5.5f;
    down.camPitch = -0.3f;
    lower = gta::StepHeldView(steep, down);
    CHECK(lower.pitch == 1.0 && lower.writeCamPitch && lower.camPitch == -gta::kLevelBand);
    // Look input from there: only what the game added to its kept pitch pitches the view.
    down.input = down.pitching = true;
    down.source[0] = 5.25f;
    down.camPitch = -gta::kLevelBand - 0.03f;
    lower = gta::StepHeldView(steep, down);
    CHECK(std::fabs(lower.pitch - 0.97) < 1e-6 && lower.writeCamPitch && lower.camPitch == -gta::kLevelBand);
    // Look input to the side alone while the game eases its pitch: the view turns and does not pitch.
    gta::HeldView level;
    gta::SeenCamera side;
    side.camPitch = 0.1f;
    side.target[0] = 10;
    side.source[0] = 5;
    gta::StepHeldView(level, side);
    side.input = true;
    side.source[0] = 5.5f;
    side.heading = 0.03;
    side.camPitch = 0.09f;
    gta::ViewStep turned = gta::StepHeldView(level, side);
    CHECK(std::fabs(turned.heading - 0.03) < 1e-6 && turned.pitch == 0.1f && !turned.writeCamPitch && level.camPitchKept == 0.09f);
    // The game ran a frame that left its camera where it was put and pitched it: that pitch is the view's.
    side.pitching = true;
    side.source[0] = level.wrote[0], side.source[1] = level.wrote[1];
    side.heading = turned.heading;
    side.camPitch = 0.12f;
    turned = gta::StepHeldView(level, side);
    CHECK(turned.writeSource && std::fabs(turned.pitch - 0.13) < 1e-6 && turned.writeCamPitch && turned.camPitch == 0.09f);

    // Cut short anywhere, the code is read no further than it goes and holds no match before its end.
    const auto whole = TransitionCode(true, 0x300, 0x2b0, 0x284, 0x280);
    for (std::size_t n = 0; n < whole.size(); ++n) {
        const std::vector<std::uint8_t> cut(whole.begin(), whole.begin() + static_cast<std::ptrdiff_t>(n));
        const auto found = gta::TransitionIdioms(cut.data(), cut.size());
        CHECK(found.size() <= 1 && (found.empty() || n >= whole.size() - 16));
        gta::ModeOffset(cut.data(), cut.size());
        gta::FollowPitchReads(cut.data(), cut.size(), 0x1c0);
        gta::ActiveCamReads(cut.data(), cut.size(), 0x13c);
    }

    // Let go of by a gate and taken hold of again with the game's camera where it was left, the view
    // keeps its pitch. Not once the game has turned its camera, nor after first person was switched off.
    seen.input = false;
    seen.camPitch = 0.05f;
    seen.heading = step.heading;
    gta::LetGoOf(view, false);
    CHECK(!view.held && gta::StepHeldView(view, seen).pitch == gta::kPitchLimit);
    gta::LetGoOf(view, false);
    seen.heading += 1;
    CHECK(std::fabs(gta::StepHeldView(view, seen).pitch - 0.05) < 1e-6);
    view.pitch = 1;
    gta::LetGoOf(view, true);
    CHECK(std::fabs(gta::StepHeldView(view, seen).pitch - 0.05) < 1e-6);

    // The module holds the game's camera, so it goes with facing = "camera", and it alone turns the body.
    const char* held = "schema = 1\n[first_person]\nbone = \"Head\"\nfacing = \"camera\"\nturn_body_yaw = 90\nfollow_camera = \"trailing\"\n"
                       "[[module]]\nname = \"unreal.gta_trilogy.steering\"\n";
    const profile::Profile p = profile::Parse(held, "gta");
    CHECK(p.modules == std::vector<std::string>{"unreal.gta_trilogy.steering"} && p.firstPerson->turnBodyYaw == 90.0);
    CHECK(p.firstPerson->followCamera == profile::FirstPerson::FollowCamera::Trailing);
    const profile::Profile plain = profile::Parse("schema = 1\n[first_person]\nbone = \"Head\"\n", "plain");
    CHECK(!plain.firstPerson->turnBodyYaw && !plain.firstPerson->followCamera);
    // The module is told how the game's camera follows the character, and nothing else is.
    const std::string steering = "[[module]]\nname = \"unreal.gta_trilogy.steering\"\n";
    const std::string first = "schema = 1\n[first_person]\nbone = \"Head\"\nfacing = \"camera\"\n";
    CHECK(profile::Parse((first + "follow_camera = \"turning\"\n" + steering).c_str(), "turning").firstPerson->followCamera ==
          profile::FirstPerson::FollowCamera::Turning);
    CHECK(Throws([&] { profile::Parse((first + steering).c_str(), "no follow_camera"); }));
    CHECK(Throws([&] { profile::Parse((first + "follow_camera = \"orbiting\"\n" + steering).c_str(), "unknown follow_camera"); }));
    CHECK(Throws([&] { profile::Parse((first + "follow_camera = \"turning\"\n").c_str(), "follow_camera alone"); }));
    CHECK(profile::Parse((first + "follow_camera = \"turning\"\nturn_body_yaw = 90\n" + steering).c_str(), "both").firstPerson->turnBodyYaw == 90.0);

    // A camera that turns a heading of its own: the game turns it behind the character as he walks,
    // and it is put back; while the player turns the view, what the game turned it by turns the view.
    // The pitch it keeps is held the same way.
    gta::HeldAngle turnedView;
    gta::HoldAngle(turnedView, 3.0f, 3.0f);
    gta::AngleStep t = gta::StepHeldAngle(turnedView, 3.0f, false);
    CHECK(turnedView.held && std::fabs(t.value - 3.0f) < 1e-6 && std::fabs(t.angle - 3.0) < 1e-6);
    t = gta::StepHeldAngle(turnedView, 3.0f, false);
    CHECK(!t.write && std::fabs(t.angle - 3.0) < 1e-6);
    t = gta::StepHeldAngle(turnedView, 3.4f, false);
    CHECK(t.write && t.value == 3.0f && std::fabs(t.angle - 3.0) < 1e-6);
    t = gta::StepHeldAngle(turnedView, 3.1f, true);
    CHECK(std::fabs(t.value - 3.1f) < 1e-6 && std::fabs(t.angle - 3.1) < 1e-6);
    // The game reads the stick a frame or two behind: its turn stays the player's for kLookFrames frames
    // from the last frame of input, and no longer.
    for (int i = 1; i < gta::kLookFrames; ++i) t = gta::StepHeldAngle(turnedView, t.value + 0.01f, false);
    const double settled = t.angle;
    CHECK(std::fabs(settled - (3.1 + 0.01 * (gta::kLookFrames - 1))) < 1e-5);
    t = gta::StepHeldAngle(turnedView, t.value + 0.3f, false);
    CHECK(t.write && t.angle == settled);
    // Those frames pass whether the game turned its camera in them or not: a look, a pause, then a
    // sidestep's turn is the game's own.
    gta::StepHeldAngle(turnedView, t.value, true);
    for (int i = 0; i < gta::kLookFrames; ++i) gta::StepHeldAngle(turnedView, t.value, false);
    t = gta::StepHeldAngle(turnedView, t.value + 0.2f, false);
    CHECK(t.write && t.angle == settled);
    // Across the angle's wrap the turn is the short way round.
    gta::HeldAngle wrapped;
    gta::HoldAngle(wrapped, 3.1f, 3.1f);
    gta::StepHeldAngle(wrapped, 3.1f, false);
    t = gta::StepHeldAngle(wrapped, -3.1f, true);
    CHECK(std::fabs(gta::Wrap(t.angle - (3.1 + (2 * uht::kPi - 6.2)))) < 1e-5);

    // Before the field the camera turns is known the view keeps its heading all the same: the game's own
    // turn does not move it, the player's does, and the first frame the field is known puts the camera back.
    gta::HeldAngle followed;
    gta::HoldAngle(followed, 3.0f, 3.0f);
    CHECK(std::fabs(gta::FollowHeldAngle(followed, 3.0f, false) - 3.0) < 1e-6 && followed.held);
    CHECK(std::fabs(gta::FollowHeldAngle(followed, 3.03f, false) - 3.0) < 1e-6);
    CHECK(std::fabs(gta::FollowHeldAngle(followed, 3.13f, true) - 3.1) < 1e-6);
    for (int i = 0; i < gta::kLookFrames; ++i) gta::FollowHeldAngle(followed, 3.13f, false);
    CHECK(std::fabs(gta::FollowHeldAngle(followed, 3.19f, false) - 3.1) < 1e-6);
    t = gta::StepHeldAngle(followed, 3.19f, false);
    CHECK(t.write && std::fabs(t.value - 3.1f) < 1e-6 && std::fabs(t.angle - 3.1) < 1e-6);
    // Near a wall the game draws its camera along another heading than the one it turns: the view starts
    // from the drawn one, the camera's own heading is brought to it, and a look that frame turns nothing yet.
    gta::HeldAngle walled;
    gta::HoldAngle(walled, 2.0f, 3.0f);
    t = gta::StepHeldAngle(walled, 3.0f, true);
    CHECK(t.write && std::fabs(t.value - 2.0f) < 1e-6 && std::fabs(t.angle - 2.0) < 1e-6);

    // The field that keeps the heading is the one that goes on holding the drawn heading's angle, a turn away or not.
    std::vector<float> fields(32, 0.0f);
    fields[3] = 0.045f;
    fields[7] = -3.0965f;
    fields[9] = 3.19f;
    fields[11] = 3.1867f + 4 * static_cast<float>(2 * uht::kPi);
    fields[12] = std::numeric_limits<float>::quiet_NaN();
    const auto fieldBytes = reinterpret_cast<const std::uint8_t*>(fields.data());
    const std::size_t fieldSize = fields.size() * sizeof(float);
    auto same = gta::SameAngle(fieldBytes, fieldSize, 3.1867f, nullptr);
    CHECK(same == (std::vector<std::int32_t>{28, 36}));
    fields[7] = -2.9f;
    same = gta::SameAngle(fieldBytes, fieldSize, 3.3832f, &same);
    CHECK(same == (std::vector<std::int32_t>{28}));
    CHECK(gta::SameAngle(fieldBytes, fieldSize, 1.0f, &same).empty());

    // It is found once one field alone has held the drawn heading at kLooks headings apart; a heading
    // that has not moved is not looked at again.
    const auto turnTo = [&](std::size_t at, float angle) {
        fields[at] = angle;
        return angle;
    };
    fields[9] = 0.0f;
    gta::AngleField field;
    CHECK(!field.Look(fieldBytes, fieldSize, turnTo(7, 3.19f)));
    CHECK(!field.Look(fieldBytes, fieldSize, 3.2f));
    CHECK(!field.Look(fieldBytes, fieldSize, turnTo(7, 3.3f)));
    CHECK(field.Look(fieldBytes, fieldSize, turnTo(7, -2.9f)) == std::optional<std::int32_t>(28) && !field.Missing());
    fields[7] = 1.0f;
    CHECK(field.Look(fieldBytes, fieldSize, 2.0f) == std::optional<std::int32_t>(28));
    // Another camera's fields start the search again.
    gta::AngleField other;
    CHECK(!other.Look(fieldBytes, fieldSize, turnTo(7, 1.5f)));
    CHECK(!other.Look(fieldBytes, fieldSize, turnTo(7, 1.6f)));
    other.Forget();
    CHECK(!other.Look(fieldBytes, fieldSize, turnTo(7, 1.7f)));
    CHECK(!other.Look(fieldBytes, fieldSize, turnTo(7, 1.8f)));
    CHECK(other.Look(fieldBytes, fieldSize, turnTo(7, 1.9f)) == std::optional<std::int32_t>(28));
    // Near a wall no field holds the heading the camera is drawn along: after kPatience such looks the field
    // counts as missing, and it is found all the same once one does.
    gta::AngleField nearWall;
    for (int i = 0; i < gta::AngleField::kPatience; ++i) {
        CHECK(!nearWall.Missing());
        CHECK(!nearWall.Look(fieldBytes, fieldSize, -1.0f - 0.1f * static_cast<float>(i)));
    }
    CHECK(nearWall.Missing());
    CHECK(!nearWall.Look(fieldBytes, fieldSize, turnTo(7, 2.1f)));
    CHECK(!nearWall.Look(fieldBytes, fieldSize, turnTo(7, 2.2f)));
    CHECK(nearWall.Look(fieldBytes, fieldSize, turnTo(7, 2.3f)) == std::optional<std::int32_t>(28) && !nearWall.Missing());
    // Two fields that go on holding it are not told apart, which counts as missing too.
    gta::AngleField twins;
    for (int i = 0; i < gta::AngleField::kLooks + gta::AngleField::kPatience - 1; ++i) {
        CHECK(!twins.Missing());
        fields[20] = turnTo(7, 0.1f * static_cast<float>(i));
        CHECK(!twins.Look(fieldBytes, fieldSize, fields[7]));
    }
    CHECK(twins.Missing());
    fields[20] = 0.0f;

    // The walk: a ped held facing the view moves the way the keys push.
    const float kQuarter = static_cast<float>(uht::kPi / 2);
    gta::WalkStep moved = gta::TurnedStep(0.0f, kQuarter, 0.0f, 1.0f);
    CHECK(std::fabs(moved.x + 1.0f) < 1e-6 && std::fabs(moved.y) < 1e-6);
    // The movement is laid along the way the body faced coming in, so it is turned from that heading.
    gta::WalkSteering walk;
    gta::WalkPed ped{0.3f, kQuarter, 0.0f, 2.0f};
    walk.Controlled(kQuarter, 0.0f, true);
    CHECK(walk.Steer(ped, 0.0f));
    CHECK(ped.heading == 0.0f && ped.goal == 0.0f);
    CHECK(std::fabs(ped.x + 2.0f * std::cos(0.3f)) < 1e-5 && std::fabs(ped.y - 2.0f * std::sin(0.3f)) < 1e-5);
    // Slowing down with the keys let go, the control function writes no goal and he keeps going the way
    // they last pushed.
    walk.Controlled(0.0f, 0.0f, false);
    ped.x = 0.0f, ped.y = 1.0f;
    CHECK(walk.Steer(ped, 0.0f) && std::fabs(ped.x + 1.0f) < 1e-6 && std::fabs(ped.y) < 1e-6);
    // Once he has stopped that way is forgotten: movement that comes with no keys pushed goes as the game laid it.
    ped.x = 0.0f, ped.y = 0.0f;
    CHECK(walk.Steer(ped, 0.0f));
    ped.y = 1.0f;
    CHECK(walk.Steer(ped, 0.0f) && std::fabs(ped.x) < 1e-6 && std::fabs(ped.y - 1.0f) < 1e-6);
    // The goal is the keys' angle less the game camera's orientation, and that camera has turned on from the
    // view: the step is square to the view all the same.
    gta::WalkPed askew{0.0f, kQuarter + 0.08f, 0.0f, 1.0f};
    walk.Controlled(kQuarter + 0.08f, -0.08f, true);
    CHECK(walk.Steer(askew, 0.0f) && std::fabs(askew.x + 1.0f) < 1e-6 && std::fabs(askew.y) < 1e-6);
    // A goal written after the control function (a fight's target, a gun's aim) leaves the ped alone and
    // forgets the keys' way.
    walk.Controlled(1.0f, 0.0f, true);
    gta::WalkPed aimed{0.3f, 2.0f, 0.0f, 1.0f};
    CHECK(!walk.Steer(aimed, 0.0f) && aimed.heading == 0.3f && aimed.goal == 2.0f && aimed.y == 1.0f);
    walk.Controlled(0.0f, 0.0f, false);
    gta::WalkPed after{0.0f, 0.0f, 0.0f, 1.0f};
    CHECK(walk.Steer(after, 0.0f) && std::fabs(after.x) < 1e-6 && std::fabs(after.y - 1.0f) < 1e-6);
    // A goal that is not the one the last steered frame left, with no keys pushed, is something else
    // turning him (a script, a walk to a car door): he is left alone until the keys are pushed again.
    walk.Controlled(0.7f, 0.0f, false);
    gta::WalkPed led{0.2f, 0.7f, 0.0f, 1.0f};
    CHECK(!walk.Steer(led, 0.0f) && led.heading == 0.2f && led.goal == 0.7f && led.x == 0.0f && led.y == 1.0f);
    walk.Controlled(0.7f, 0.0f, false);
    CHECK(!walk.Steer(led, 0.0f) && led.heading == 0.2f && led.goal == 0.7f);
    walk.Controlled(0.0f, 0.0f, true);
    led.goal = 0.0f;
    CHECK(walk.Steer(led, 0.5f) && led.heading == 0.5f && led.goal == 0.5f);
    // Steering that starts afresh takes whatever goal the game left: the keys' last way is gone with it.
    walk = gta::WalkSteering{};
    gta::WalkPed fresh{0.0f, 0.7f, 0.0f, 1.0f};
    walk.Controlled(0.7f, 0.0f, false);
    CHECK(walk.Steer(fresh, 0.0f) && fresh.goal == 0.0f && std::fabs(fresh.x) < 1e-6 && std::fabs(fresh.y - 1.0f) < 1e-6);
    // The goal handed to the control function is another float than the goal, in the same turn.
    for (const float goal : {0.0f, 1.0f, -1.0f, 3.14159f, -3.14159f}) {
        const float marked = gta::MarkedGoal(goal);
        CHECK(marked != goal && std::fabs(marked - goal) < 1e-6f && std::fabs(marked) <= std::fabs(goal) + 1e-30f);
    }

    // The velocity function's turn, in the shape HeadingReads and ShiftReads take: heading, the rate two
    // floats on times a constant, the goal between them, then two roots each with a float multiplied after.
    // The rip loads, the maxss, the disp8 multiply and the nops are this test's own: loads the heading and
    // goal searches pass over, a multiply ShiftReads does not take, and nops that put the last multiply past
    // the 24 bytes after a root.
    const std::vector<std::uint8_t> turnCode = {
        0xf3, 0x0f, 0x10, 0x9b, 0x84, 0x07, 0x00, 0x00,        // movss xmm3, [rbx+0x784]
        0xf3, 0x0f, 0x10, 0x0d, 0x00, 0x20, 0x00, 0x00,        // movss xmm1, [rip+0x2000]
        0xf3, 0x0f, 0x5f, 0xd9,                                // maxss xmm3, xmm1
        0xf3, 0x44, 0x0f, 0x10, 0x83, 0x8c, 0x07, 0x00, 0x00,  // movss xmm8, [rbx+0x78c]
        0xf3, 0x44, 0x0f, 0x59, 0x05, 0x00, 0x10, 0x00, 0x00,  // mulss xmm8, [rip+0x1000]
        0xf3, 0x0f, 0x10, 0x2d, 0x00, 0x30, 0x00, 0x00,        // movss xmm5, [rip+0x3000]
        0xf3, 0x0f, 0x10, 0x93, 0x88, 0x07, 0x00, 0x00,        // movss xmm2, [rbx+0x788]
        0xf3, 0x0f, 0x51, 0xd0,                                // sqrtss xmm2, xmm0
        0xf3, 0x0f, 0x59, 0x93, 0xe8, 0x06, 0x00, 0x00,        // mulss xmm2, [rbx+0x6e8]
        0xf3, 0x0f, 0x51, 0xe0,                                // sqrtss xmm4, xmm0
        0xf3, 0x0f, 0x59, 0x63, 0x10,                          // mulss xmm4, [rbx+0x10], disp8
        0xf3, 0x0f, 0x59, 0xa3, 0xe4, 0x06, 0x00, 0x00,        // mulss xmm4, [rbx+0x6e4]
        0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90,        // nop x8
        0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90,              // nop x7
        0xf3, 0x0f, 0x59, 0xa3, 0xf0, 0x06, 0x00, 0x00,        // mulss xmm4, [rbx+0x6f0], too far from a root
    };
    const auto turns = gta::HeadingReads(turnCode.data(), turnCode.size());
    CHECK(turns.size() == 1 && turns[0].at == 0 && turns[0].heading == 0x784 && turns[0].base == 3);
    CHECK(gta::ShiftReads(turnCode.data(), turnCode.size(), 3) == (std::set<std::int32_t>{0x6e4, 0x6e8}));
    CHECK(gta::ShiftReads(turnCode.data(), turnCode.size(), 5).empty());
    {
        // The rate off another register, or not multiplied, is not the turn.
        auto wrong = turnCode;
        wrong[24] = 0x85;
        CHECK(gta::HeadingReads(wrong.data(), wrong.size()).empty());
        wrong = turnCode;
        wrong[32] = 0x58;
        CHECK(gta::HeadingReads(wrong.data(), wrong.size()).empty());
    }

    // The control function: the camera mode test and the goal made from the keys and the camera's orientation,
    // in the shapes ControlIdioms and OrientationReads take. The call's target and the nops are this test's own.
    const std::vector<std::uint8_t> controlCode = {
        0x90, 0x90, 0x90, 0x90,                                // nop x4
        0x66, 0x83, 0xf8, 0x16,                                // cmp ax, 0x16
        0x0f, 0x87, 0x00, 0x01, 0x00, 0x00,                    // ja
        0xba, 0x10, 0x00, 0x45, 0x00,                          // mov edx, 0x450010
        0x0f, 0xa3, 0xc2,                                      // bt edx, eax
        0x0f, 0x83, 0x00, 0x01, 0x00, 0x00,                    // jae
        0xf3, 0x0f, 0x5c, 0x05, 0x00, 0x10, 0x00, 0x00,        // subss xmm0, [rip+0x1000]
        0xe8, 0x00, 0x20, 0x00, 0x00,                          // call
        0xf3, 0x0f, 0x11, 0x83, 0x88, 0x07, 0x00, 0x00,        // movss [rbx+0x788], xmm0
        0x90, 0x90, 0x90, 0x90,                                // nop x4
    };
    CHECK(gta::ControlIdioms(controlCode.data(), controlCode.size()) == std::vector<std::size_t>{4});
    CHECK(gta::OrientationReads(controlCode.data(), controlCode.size(), 0x788) == std::vector<std::int64_t>{28 + 8 + 0x1000});
    CHECK(gta::OrientationReads(controlCode.data(), controlCode.size(), 0x784).empty());
    {
        // An angle stored without the call that brings it into one turn is not the keys' goal.
        auto wrong = controlCode;
        wrong[36] = 0x90;
        CHECK(gta::OrientationReads(wrong.data(), wrong.size(), 0x788).empty());
        // The short-jump form of the mode test is another function's.
        wrong = controlCode;
        wrong[8] = 0x77;
        CHECK(gta::ControlIdioms(wrong.data(), wrong.size()).empty());
    }
    // Cut short anywhere, the code holds no more matches than the whole of it.
    for (std::size_t n = 0; n < turnCode.size(); ++n) {
        const std::vector<std::uint8_t> cut(turnCode.begin(), turnCode.begin() + static_cast<std::ptrdiff_t>(n));
        CHECK(gta::HeadingReads(cut.data(), cut.size()).size() <= gta::HeadingReads(turnCode.data(), turnCode.size()).size());
        CHECK(gta::ShiftReads(cut.data(), cut.size(), 3).size() <= gta::ShiftReads(turnCode.data(), turnCode.size(), 3).size());
    }
    for (std::size_t n = 0; n < controlCode.size(); ++n) {
        const std::vector<std::uint8_t> cut(controlCode.begin(), controlCode.begin() + static_cast<std::ptrdiff_t>(n));
        CHECK(gta::ControlIdioms(cut.data(), cut.size()).size() <= gta::ControlIdioms(controlCode.data(), controlCode.size()).size());
        CHECK(gta::OrientationReads(cut.data(), cut.size(), 0x788).size() <= 1);
    }
    CHECK(Throws([] {
        profile::Parse("schema = 1\n[first_person]\nbone = \"Head\"\n[[module]]\nname = \"unreal.gta_trilogy.steering\"\n", "control");
    }));
    CHECK(profile::Parse("schema = 1\n[first_person]\nbone = \"Head\"\nturn_body_yaw = 0\n", "alone").firstPerson->turnBodyYaw == 0.0);
    CHECK(Throws([] {
        profile::Parse("schema = 1\n[first_person]\nbone = \"Head\"\nturn_body_yaw = 0\n[[module]]\nname = \"unreal.the_ascent.steering\"\n",
                       "another module's body");
    }));
    CHECK(Throws([] {
        profile::Parse("schema = 1\n[first_person]\nbone = \"Head\"\nfacing = \"camera\"\nturn_body_yaw = 270\nfollow_camera = \"trailing\"\n"
                       "[[module]]\nname = \"unreal.gta_trilogy.steering\"\n",
                       "range");
    }));
    CHECK(Throws([] {
        profile::Parse("schema = 1\n[first_person]\nbone = \"Head\"\nfacing = \"camera\"\nturn_body_yaw = -181\nfollow_camera = \"trailing\"\n"
                       "[[module]]\nname = \"unreal.gta_trilogy.steering\"\n",
                       "range below");
    }));
    CHECK(Throws([] {
        profile::Parse("schema = 1\n[first_person]\nbone = \"Head\"\nfacing = \"camera\"\n[[module]]\nname = "
                       "\"unreal.weird_west.steering\"\n",
                       "another module's camera");
    }));
}

void TestIm2dQuadIdiom() {
    std::printf("-- im2d quad idiom\n");
    // Found at the texture global's load, with or without an aligning nop and a
    // short gap before the two stores.
    for (const bool nop : {false, true})
        for (const std::size_t gap : {std::size_t{0}, std::size_t{3}}) {
            const auto b = QuadIdiom(nop, gap);
            const auto found = reticle::Im2dIdioms(b.data(), b.size());
            CHECK(found.size() == 1 && found[0].load == 5);
            CHECK(found.size() == 1 && found[0].resource == 0x48 && found[0].fallback == 0x30);
        }
    // Not without the first vertex's colour read after the call.
    auto noColour = QuadIdiom(false, 0);
    for (std::size_t i = 0; i + 4 <= noColour.size(); ++i)
        if (noColour[i] == 0x0f && noColour[i + 1] == 0xb6) noColour[i + 3] = 0x14;
    CHECK(reticle::Im2dIdioms(noColour.data(), noColour.size()).empty());
    // Nor with the load too far before the stores.
    const auto distant = QuadIdiom(false, 9);
    CHECK(reticle::Im2dIdioms(distant.data(), distant.size()).empty());

    // The stride, from four vertices' colours read byte by byte with a float
    // load between them, at a test-picked stride.
    const auto colours = [](std::size_t stride, int vertices) {
        std::vector<std::uint8_t> b;
        for (int v = 0; v < vertices; ++v)
            for (std::uint8_t c = 0; c < 4; ++c) {
                b.insert(b.end(), {0x0f, 0xb6, 0x43, static_cast<std::uint8_t>(0x10 + v * stride + c)});  // movzx eax, byte [rbx+d]
                b.insert(b.end(), {0xf3, 0x0f, 0x10, 0x43, static_cast<std::uint8_t>(v * stride + 4)});  // movss xmm0, [rbx+d]
            }
        return b;
    };
    const auto four = colours(0x18, 4);
    CHECK(reticle::Im2dStride(four.data(), four.size()) == std::optional<std::size_t>(0x18));
    const auto three = colours(0x18, 3);
    CHECK(!reticle::Im2dStride(three.data(), three.size()));
    auto torn = colours(0x18, 4);  // the last vertex missing its colour's fourth byte
    torn[torn.size() - 6] = 0x6a;
    CHECK(!reticle::Im2dStride(torn.data(), torn.size()));

    // The move: from where the crosshair is drawn to where its aim lands.
    const std::array<double, 2> rest{632, 340.5}, at{383, 343};
    const auto m = reticle::MoveOfQuads(at, rest, 1264, 681);
    CHECK(m.valid && std::fabs(m.dx + 249) < 1e-9 && std::fabs(m.dy - 2.5) < 1e-9);
    // Off the frame in front: held at its edge.
    const auto edge = reticle::MoveOfQuads(std::array<double, 2>{-300, 900}, rest, 1264, 681);
    CHECK(edge.valid && std::fabs(edge.dx + 632) < 1e-9 && std::fabs(edge.dy - 340.5) < 1e-9);
    // Behind the eye: well off the screen, never the middle.
    const auto behind = reticle::MoveOfQuads(std::nullopt, rest, 1264, 681);
    CHECK(behind.valid && behind.dx > 1264 && behind.dy > 681);
    CHECK(!reticle::MoveOfQuads(at, std::nullopt, 1264, 681).valid);
    CHECK(!reticle::MoveOfQuads(at, rest, 0, 681).valid);

    // In VR our mark in the world stands in for the crosshairs: put away, each is off the screen from its first quad on,
    // and back as soon as they are placed again, are the game's, or nobody has put them away for a while.
    reticle::QuadMarks marks;
    const reticle::QuadMarks::Cover quarter{600, 320, 632, 340}, other{632, 340, 664, 360};
    CHECK(!marks.Draw("scope", quarter, 1000).valid);
    marks.PutAway(1264, 681, 1000);
    for (const char* name : {"scope", "never seen before"}) {
        const auto away = marks.Draw(name, quarter, 1100);
        CHECK(away.valid && quarter[0] + away.dx > 1264 && quarter[1] + away.dy > 681);
    }
    // The laser sight's dot goes with them, and is no crosshair: our mark never stands at it.
    const auto dot = marks.Draw("dot", quarter, 1100, true);
    CHECK(dot.valid && quarter[0] + dot.dx > 1264);
    CHECK(!marks.Draw("scope", quarter, 1000 + reticle::QuadMarks::kStaleMs + 1).valid);
    CHECK(!marks.Draw("dot", quarter, 1000 + reticle::QuadMarks::kStaleMs + 1, true).valid);
    marks.PutAway(1264, 681, 1100);
    marks.Clear();
    CHECK(!marks.Draw("scope", quarter, 1101).valid);
    // Placed again: what the frame's quads cover together, the move, and then a frame of the game's own.
    marks.PutAway(1264, 681, 1200);
    marks.Draw("scope", quarter, 1201);
    marks.Draw("scope", other, 1201);
    const auto drawn = marks.Drawn();
    CHECK(drawn.size() == 1 && drawn[0].first == "scope" && (drawn[0].second == reticle::QuadMarks::Cover{600, 320, 664, 360}));
    CHECK(!marks.Draw("scope", quarter, 1202).valid);
    marks.Move("scope", {-5, 3, true}, 1202);
    const auto placed = marks.Draw("scope", quarter, 1203);
    CHECK(!marks.Draw("dot", quarter, 1203, true).valid);
    CHECK(placed.valid && placed.dx == -5 && placed.dy == 3);
    CHECK(!marks.Draw("scope", quarter, 1203 + reticle::QuadMarks::kStaleMs).valid);
    CHECK(marks.Drawn().size() == 1 && marks.Drawn().empty());
    // Off the middle, where San Andreas has its guns' crosshair: our mark in VR goes by where the game drew it.
    reticle::QuadMarks away;
    const reticle::QuadMarks::Cover gun{654, 385, 702, 433};
    CHECK(!away.Shown(2000));
    away.PutAway(1280, 1024, 2000);
    CHECK(!away.Shown(2000));
    away.Draw("gun", gun, 2005);
    away.PutAway(1280, 1024, 2010);
    CHECK(away.Shown(2010) == gun);
    away.Draw("dot", quarter, 2011, true);
    away.PutAway(1280, 1024, 2012);
    CHECK(away.Shown(2012) == gun);
    // A frame of the view with none of the game's between, and then the gun is lowered.
    away.PutAway(1280, 1024, 2020);
    CHECK(away.Shown(2020) == gun && away.Shown(2010 + reticle::QuadMarks::kStaleMs) == gun);
    CHECK(!away.Shown(2011 + reticle::QuadMarks::kStaleMs));
    away.PutAway(1280, 1024, 2011 + reticle::QuadMarks::kStaleMs);
    CHECK(!away.Shown(2011 + reticle::QuadMarks::kStaleMs));
    away.Draw("gun", gun, 3000);
    away.PutAway(1280, 1024, 3001);
    away.Clear();
    CHECK(!away.Shown(3002));

    // A window with no size puts nothing away.
    marks.PutAway(0, 0, 1300);
    CHECK(!marks.Draw("scope", quarter, 1301).valid);

    // The clean ray through where a crosshair is drawn: the axis at the middle,
    // and off it as the clean view's FOV spreads it (tan 1 across, 1000 x 500).
    using reticle::Clean;
    const Clean level{{0, 0, 0}, {0, 0, 0}, 1.0};
    CHECK(reticle::RayThrough(level, {500.5, 249.5}, 1000, 500).straight);
    // At the middle the ray is the view's own axis, turned with it, FOV or none.
    const auto ahead = reticle::RayThrough(Clean{{0, 0, 0}, {0, 90, 0}, 0.0}, {500, 250}, 1000, 500);
    CHECK(ahead.valid && ahead.straight && std::fabs(ahead.dir.Y - 1) < 1e-6 && std::fabs(ahead.dir.X) < 1e-6);
    // Looking 45 up, the top edge (tan 0.5 up) is pitched further up by atan 0.5.
    const auto raised = reticle::RayThrough(Clean{{0, 0, 0}, {45, 0, 0}, 1.0}, {500, 0}, 1000, 500);
    CHECK(raised.valid && std::fabs(std::atan2(raised.dir.Z, raised.dir.X) * 180 / 3.14159265358979 - (45 + std::atan(0.5) * 180 / 3.14159265358979)) < 1e-6);
    const auto right = reticle::RayThrough(level, {1000, 250}, 1000, 500);
    CHECK(right.valid && !right.straight && std::fabs(right.dir.X - right.dir.Y) < 1e-9 && std::fabs(right.dir.Z) < 1e-9);
    // The top edge, half the width's tan up: y down on screen is z down in the world.
    const auto top = reticle::RayThrough(level, {500, 0}, 1000, 500);
    CHECK(top.valid && std::fabs(top.dir.Z / top.dir.X - 0.5) < 1e-9 && std::fabs(top.dir.Y) < 1e-9);
    // Turned 90 to the right the view faces +Y, and right of it is -X.
    const auto turned = reticle::RayThrough(Clean{{0, 0, 0}, {0, 90, 0}, 1.0}, {1000, 250}, 1000, 500);
    CHECK(turned.valid && std::fabs(turned.dir.Y + turned.dir.X) < 1e-6 && turned.dir.Y > 0);
    CHECK(!reticle::RayThrough(Clean{{0, 0, 0}, {0, 0, 0}, 0.0}, {1000, 250}, 1000, 500).valid);
    const profile::Profile p =
        profile::Parse("schema = 1\n[reticle]\nim2d_textures = [\"T_a_BC\", \"T_b_BC\"]\n", "im2d");
    CHECK(p.reticle && p.reticle->im2dTextures.size() == 2 && p.reticle->im2dTextures[1] == "T_b_BC");
    CHECK(Throws([] { profile::Parse("schema = 1\n[reticle]\nim2d_textures = [\"T_*\"]\n", "pattern"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[reticle]\nim2d_textures = [\"T\"]\nhud = \"H\"\n", "two modes"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[reticle]\nhud = \"H\"\nim2d_dots = [\"T_a\"]\n", "a dot alone"); }));
    CHECK(Throws([] { profile::Parse("schema = 1\n[reticle]\nim2d_textures = [\"T\"]\nim2d_dots = [\"T_*\"]\n", "a dot's pattern"); }));
    CHECK(profile::Load(std::filesystem::path(UHT_PROFILES_DIR).wstring(), L"ViceCity.exe").reticle->im2dDots.at(0) == "T_hud_laserdot_BC");
}

#ifdef UHT_PRERELEASE_PROFILES_DIR
#include "discovery_tests.prerelease.inc"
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
    Run("TestGeneration", [&] { TestGeneration(kUE427); });
    Run("TestGeneration", [&] { TestGeneration(kUE5); });
    Run("TestGeneration", [&] { TestGeneration(kUE57); });
    Run("TestGeneration", [&] { TestGeneration(kCompactArray); });
    Run("TestGeneration", [&] { TestGeneration(kUE418); });
    Run("TestGeneration", [&] { TestGeneration(kUE412); });
    Run("TestGeneration", [&] { TestGeneration(kUE49); });
    Run("TestGeneration", [&] { TestGeneration(kWonderlands); });
    Run("TestGeneration", [&] { TestGeneration(kSplitFiction); });
    Run("TestGeneration", [&] { TestGeneration(kCasePreserving); });
    Run("TestClassDefaultNotYetCreated", [] { TestClassDefaultNotYetCreated(); });
    Run("TestNativeFunctionsNotYetMade", [] { TestNativeFunctionsNotYetMade(); });
    Run("TestMarksArePutByAClassOfTheGames", [] { TestMarksArePutByAClassOfTheGames(); });
    Run("TestMarksArePutByTheWidgetsFunctionToo", [] { TestMarksArePutByTheWidgetsFunctionToo(); });
    Run("TestViewPointMadeAfterAttach", [] { TestViewPointMadeAfterAttach(); });
    Run("TestBaseVirtual", [] { TestBaseVirtual(); });
    Run("TestQwordScanSkipsUnreadablePage", [] { TestQwordScanSkipsUnreadablePage(); });
    Run("TestProcessMemory", [] { TestProcessMemory(); });
    Run("TestReticle", [] { TestReticle(); });
    Run("TestScreenCover", [] { TestScreenCover(); });
    Run("TestCollisionProfile", [] { TestCollisionProfile(); });
    Run("TestGameLineHit", [] { TestGameLineHit(); });
    Run("TestIm2dQuadIdiom", [] { TestIm2dQuadIdiom(); });
    Run("TestFollow", [] { TestFollow(); });
    Run("TestHead", [] { TestHead(); });
    Run("TestTurnBodyExcept", [] { TestTurnBodyExcept(); });
    Run("TestSwapOrder", [] { TestSwapOrder(); });
    Run("TestHeld", [] { TestHeld(); });
    Run("TestHeadLean", [] { TestHeadLean(); });
    Run("TestForeground", [] { TestForeground(); });
    Run("TestFirstPerson", [] { TestFirstPerson(); });
    Run("TestCameraFlight", [] { TestCameraFlight(); });
    Run("TestGunHold", [] { TestGunHold(); });
    Run("TestEnumValue", [] { TestEnumValue(); });
    Run("TestHeadOnline", [] { TestHeadOnline(); });
    Run("TestReticleNames", [] { TestReticleNames(); });
    Run("TestEyeFollowers", [] { TestEyeFollowers(); });
    Run("TestHideWhileTurned", [] { TestHideWhileTurned(); });
    Run("TestAdsProfile", [] { TestAdsProfile(); });
    Run("TestStereoProfile", [] { TestStereoProfile(); });
    Run("TestUserSettingsRead", [] { TestUserSettingsRead(); });
    Run("TestStereoEngine", [] { TestStereoEngine(); });
    Run("TestSharedExposure", [] { TestSharedExposure(); });
    Run("TestEffects", [] { TestEffects(); });
    Run("TestViewSettings", [] { TestViewSettings(); });
    Run("TestHeldBy", [] { TestHeldBy(); });
    Run("TestHeldMaterials", [] { TestHeldMaterials(); });
    Run("TestScopeGamma", [] { TestScopeGamma(); });
    Run("TestLeftOut", [] { TestLeftOut(); });
    Run("TestAbsentProfile", [] { TestAbsentProfile(); });
    Run("TestNewProfileKeys", [] { TestNewProfileKeys(); });
    Run("TestPaths", [&] { TestPaths(kUE427); });
    Run("TestPaths", [&] { TestPaths(kUE418); });
    Run("TestThirdPersonWhile", [&] { TestThirdPersonWhile(kUE427); });
    Run("TestThirdPersonWhile", [&] { TestThirdPersonWhile(kUE418); });
    Run("TestProfiles", [] { TestProfiles(); });
    Run("TestUe3", [&] { TestUe3(false, true); });
    Run("TestUe3", [&] { TestUe3(true, true); });
    Run("TestUe3", [&] { TestUe3(true, false); });
    Run("TestNotUe3", [] { TestNotUe3(); });
    Run("TestHudReticle", [] { TestHudReticle(); });
    Run("TestHudAnswer", [] { TestHudAnswer(); });
    Run("TestHudCanvas", [] { TestHudCanvas(); });
    Run("TestMovieReticle", [] { TestMovieReticle(); });
    Run("TestThisCalls", [] { TestThisCalls(); });
    Run("TestGettersOf", [] { TestGettersOf(); });
    Run("TestUpscalersOfFrame", [] { TestUpscalersOfFrame(); });
    Run("TestNearClippingPlane", [] { TestNearClippingPlane(); });
    Run("TestObjectHeaderRefusals", [] { TestObjectHeaderRefusals(); });
    Run("TestStructGetter", [] { TestStructGetter(); });
    Run("TestCameraView", [] { TestCameraView(); });
    Run("TestReticleHeight", [] { TestReticleHeight(); });
    Run("TestHogwartsLegacyProfile", [] { TestHogwartsLegacyProfile(); });
    Run("TestRoboCopProfile", [] { TestRoboCopProfile(); });
    Run("TestAscentModule", [] { TestAscentModule(); });
    Run("TestWeirdWestModule", [] { TestWeirdWestModule(); });
    Run("TestGtaTrilogyCamera", [] { TestGtaTrilogyCamera(); });
    Run("TestAscentScan", [] { TestAscentScan(); });
    Run("TestAscentFacing", [] { TestAscentFacing(); });
    Run("TestAscentAmmo", [] { TestAscentAmmo(); });
    Run("TestAscentSplitHud", [] { TestAscentSplitHud(); });
    Run("TestAscentMarkers", [] { TestAscentMarkers(); });
    Run("TestAscentPointer", [] { TestAscentPointer(); });
    Run("TestAscentInside", [] { TestAscentInside(); });
    Run("TestAscentStick", [] { TestAscentStick(); });
    Run("TestHudAimMove", [] { TestHudAimMove(); });
    Run("TestScreenPositionLens", [] { TestScreenPositionLens(); });
    Run("TestUeFrame", [] { TestUeFrame(); });
    Run("TestPathStops", [&] { TestPathStops(kUE427); });
    Run("TestPathStops", [&] { TestPathStops(kUE418); });
    Run("TestStructGetterShapes", [] { TestStructGetterShapes(); });
    Run("TestObjectAt", [] { TestObjectAt(); });
    Run("TestSteeringView", [] { TestSteeringView(); });
#ifdef UHT_PRERELEASE_PROFILES_DIR
    Run("PrereleaseTests", [] { PrereleaseTests(); });
#endif
    std::printf("%d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
