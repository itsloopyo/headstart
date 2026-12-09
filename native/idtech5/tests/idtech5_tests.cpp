// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// The id Tech 5 backend against a synthetic image: type tables, RTTI, the code
// shapes discovery reads and the objects the sweep accepts are planted with
// the layouts measured in Wolfenstein: The New Order, then found again.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

#include <cameraunlock/logging/log_limit.h>

#include "check.h"
#include "id_discovery.h"
#include "id_frame.h"
#include "id_gates.h"
#include "id_path.h"
#include "id_profile.h"
#include "id_weapon.h"
#include "image_scan.h"
#include "live_objects.h"
#include "typeinfo.h"
#include "../../common/tests/profile_dirs.h"

#define CHECK_EQ(a, b) CHECK((a) == (b))

using namespace uht;
using namespace uht::idt;
namespace ip = uht::idt::profile;

namespace {

// One module (code, writable data, constant data) and a heap after it.
class Arena final : public cameraunlock::memory::Memory, public cameraunlock::memory::CodeMap {
public:
    static constexpr std::uintptr_t kBase = 0x140000000ull;
    static constexpr std::size_t kCode = 0x4000, kData = 0x8000, kConst = 0x4000, kHeap = 0x10000;

    Arena() : bytes_(kCode + kData + kConst + kHeap, 0) {
        map.base = kBase;
        map.end = kBase + kCode + kData + kConst;
        map.code.push_back({kBase, kBase + kCode});
        map.writable.push_back({kBase + kCode, kBase + kCode + kData});
        map.readonly.push_back({kBase + kCode + kData, kBase + kCode + kData + kConst});
        code_ = kBase + 0x100;
        data_ = kBase + kCode + 0x100;
        const_ = kBase + kCode + kData + 0x10;
        heap_ = kBase + kCode + kData + kConst;
    }

    bool Read(std::uintptr_t addr, void* out, std::size_t size) const override {
        if (addr < kBase || addr + size > kBase + bytes_.size()) return false;
        std::memcpy(out, bytes_.data() + (addr - kBase), size);
        return true;
    }

    // One function per planted body; no chained fragments.
    cameraunlock::memory::Range PartAt(std::uintptr_t at) const override {
        for (const cameraunlock::memory::Range& f : functions_)
            if (at >= f.begin && at < f.end) return f;
        return {};
    }
    std::uintptr_t RootOf(std::uintptr_t at) const override { return PartAt(at).begin; }
    std::vector<cameraunlock::memory::Range> Parts(std::uintptr_t root) const override {
        for (const cameraunlock::memory::Range& f : functions_)
            if (f.begin == root) return {f};
        return {};
    }

    void Put(std::uintptr_t at, const void* src, std::size_t n) { std::memcpy(bytes_.data() + (at - kBase), src, n); }
    template <class T>
    void PutV(std::uintptr_t at, T v) { Put(at, &v, sizeof(v)); }

    // A NUL-led, NUL-ended string in constant data.
    std::uintptr_t Str(const std::string& s) {
        const_ += 1;
        const std::uintptr_t at = const_;
        Put(at, s.c_str(), s.size() + 1);
        const_ = (at + s.size() + 1 + 8) & ~std::uintptr_t{7};
        return at;
    }
    std::uintptr_t Data(std::size_t n) {
        const std::uintptr_t at = data_;
        data_ = (data_ + n + 15) & ~std::uintptr_t{15};
        return at;
    }
    std::uintptr_t Const(std::size_t n) {
        const std::uintptr_t at = (const_ + 15) & ~std::uintptr_t{15};
        const_ = at + n;
        return at;
    }
    std::uintptr_t Heap(std::size_t n) {
        const std::uintptr_t at = heap_;
        heap_ = (heap_ + n + 15) & ~std::uintptr_t{15};
        return at;
    }
    // Where the next Function goes, for bodies that address relative to it.
    std::uintptr_t NextFunction() const { return code_; }
    // A function of `body`, which may hold rip-relative fixups made with Rip().
    std::uintptr_t Function(const std::vector<std::uint8_t>& body) {
        const std::uintptr_t at = code_;
        Put(at, body.data(), body.size());
        functions_.push_back({at, at + body.size()});
        code_ = (at + body.size() + 0x20) & ~std::uintptr_t{15};
        return at;
    }

    cameraunlock::memory::ModuleMap map;

private:
    std::vector<std::uint8_t> bytes_;
    std::vector<cameraunlock::memory::Range> functions_;
    std::uintptr_t code_, data_, const_, heap_;
};

void Imm32(std::vector<std::uint8_t>& b, std::uint32_t v) {
    for (int i = 0; i < 4; ++i) b.push_back(static_cast<std::uint8_t>(v >> (i * 8)));
}

// lea r8, [rip + target], as code at `at` would encode it.
void LeaR8(std::vector<std::uint8_t>& b, std::uintptr_t fnAt, std::uintptr_t target) {
    const std::uintptr_t insn = fnAt + b.size();
    b.insert(b.end(), {0x4C, 0x8D, 0x05});  // lea r8, [rip + target]
    Imm32(b, static_cast<std::uint32_t>(target - (insn + 7)));
}

void Call(std::vector<std::uint8_t>& b, std::uintptr_t fnAt, std::uintptr_t target) {
    const std::uintptr_t insn = fnAt + b.size();
    b.push_back(0xE8);
    Imm32(b, static_cast<std::uint32_t>(target - (insn + 5)));
}

struct PlantedField {
    const char* type;
    const char* declarator;
    const char* name;
    std::int32_t offset, size;
};

struct PlantedClass {
    const char* name;
    const char* super;
    std::uint64_t size;
    std::vector<PlantedField> fields;
};

// Planted the way a build lays its type tables out. Wolfenstein: one array of
// 0x38-byte records naming the module's literals. Void (Dishonored 2): 0x40-byte
// records in several arrays, every string a heap copy. DOOM (2016), id Tech 6:
// 0x38-byte records with the field table at +0x20, a zero at +0x18.
struct TypeLayout {
    std::size_t recordSize = 0x38;
    bool heapStrings = false;
    std::size_t perArray = 0;  // records per array; 0 for one array
    std::uintptr_t tableAt = 0x28;
    std::size_t fieldStride = TypeInfo::kFieldSize;
    // Wolfenstein II keeps its records in constant data, their tables in
    // either section.
    bool recordsConst = false;
    bool tablesConst = false;
    // Indiana Jones and the Great Circle keeps a pointer at +0x28 too.
    bool pointerAt28 = false;
    // DOOM: The Dark Ages keeps the size at +0x18, a hash-like word at +0x10
    // and a pointer at +0x30.
    std::uintptr_t sizeAt = 0x10;
};

// The classTypeInfo records with the measured field layout. Returns the
// renderView_t record.
std::uintptr_t PlantTypes(Arena& a, const std::vector<PlantedClass>& classes, TypeLayout layout = {}) {
    const auto str = [&](const std::string& text) {
        if (!layout.heapStrings) return a.Str(text);
        const std::uintptr_t at = a.Heap(text.size() + 1);
        a.Put(at, text.c_str(), text.size() + 1);
        return at;
    };
    const std::uintptr_t empty = a.Str("");
    std::vector<std::uintptr_t> tables;
    for (const PlantedClass& c : classes) {
        if (c.fields.empty()) {
            tables.push_back(0);
            continue;
        }
        const std::size_t tableSize = (c.fields.size() + 1) * layout.fieldStride;
        const std::uintptr_t table = layout.tablesConst ? a.Const(tableSize) : a.Data(tableSize);
        for (std::size_t i = 0; i < c.fields.size(); ++i) {
            const PlantedField& f = c.fields[i];
            const std::uintptr_t e = table + i * layout.fieldStride;
            a.PutV<std::uint64_t>(e, str(f.type));
            a.PutV<std::uint64_t>(e + 8, *f.declarator ? str(f.declarator) : empty);
            a.PutV<std::uint64_t>(e + 0x10, str(f.name));
            a.PutV<std::int32_t>(e + 0x18, f.offset);
            a.PutV<std::int32_t>(e + 0x1C, f.size);
            a.PutV<std::uint64_t>(e + 0x28, empty);
        }
        tables.push_back(table);
    }
    const std::size_t per = layout.perArray ? layout.perArray : classes.size();
    std::uintptr_t array = 0, seed = 0;
    for (std::size_t i = 0; i < classes.size(); ++i) {
        if (i % per == 0) {
            // An unrelated word between arrays, as other data sits between them.
            a.PutV<std::uint64_t>(layout.recordsConst ? a.Const(8) : a.Data(8), 0x1234);
            const std::size_t arraySize = (per + 1) * layout.recordSize;
            array = layout.recordsConst ? a.Const(arraySize) : a.Data(arraySize);
        }
        const std::uintptr_t r = array + (i % per) * layout.recordSize;
        a.PutV<std::uint64_t>(r, str(classes[i].name));
        a.PutV<std::uint64_t>(r + 8, *classes[i].super ? str(classes[i].super) : empty);
        if (layout.sizeAt != 0x10) {
            a.PutV<std::uint64_t>(r + 0x10, 0x5a17c3e2ffffffffull);
            a.PutV<std::uint64_t>(r + 0x30, a.Data(8));
        }
        a.PutV<std::uint64_t>(r + layout.sizeAt, classes[i].size);
        a.PutV<std::uint64_t>(r + layout.tableAt, tables[i]);
        // id Tech 6 keeps a pointer to the module's data past the table,
        // as DOOMx64.exe's records do at +0x30.
        if (layout.tableAt == 0x20) a.PutV<std::uint64_t>(r + 0x30, a.Data(8));
        if (layout.pointerAt28) a.PutV<std::uint64_t>(r + 0x28, a.Data(8));
        // A template instance's record keeps a pointer in each slot a plain
        // record keeps zero.
        if (std::string(classes[i].name).find(" <") != std::string::npos) {
            if (layout.tableAt == 0x28) {
                a.PutV<std::uint64_t>(r + 0x20, a.Data(8));
            } else {
                a.PutV<std::uint64_t>(r + 0x18, a.Data(8));
                a.PutV<std::uint64_t>(r + 0x28, a.Data(8));
            }
        }
        if (std::string(classes[i].name) == "renderView_t") seed = r;
    }
    return seed;
}

// RTTI for `name`: type descriptor in writable data, complete object locator
// and vtable in constant data. Returns the vtable.
std::uintptr_t PlantRtti(Arena& a, const std::string& name, std::uintptr_t method) {
    const std::string decorated = ".?AV" + name + "@@";
    const std::uintptr_t td = a.Data(0x10 + decorated.size() + 2);
    a.Put(td + 0x10, decorated.c_str(), decorated.size() + 1);
    const std::uintptr_t col = a.Const(0x18);
    a.PutV<std::uint32_t>(col, 1);
    a.PutV<std::uint32_t>(col + 4, 0);
    a.PutV<std::uint32_t>(col + 0x0C, static_cast<std::uint32_t>(td - Arena::kBase));
    a.PutV<std::uint32_t>(col + 0x14, static_cast<std::uint32_t>(col - Arena::kBase));
    const std::uintptr_t slot = a.Const(0x18);
    a.PutV<std::uint64_t>(slot, col);
    a.PutV<std::uint64_t>(slot + 8, method);
    return slot + 8;
}

// The classes discovery reads, at Wolfenstein's offsets.
std::vector<PlantedClass> EngineClasses() {
    return {
        {"idClass", "", 8, {}},
        {"renderView_t", "", 0x1980,
         {{"bool", "", "inhibitModelFovScale", 0xF, 1}, {"float", "", "fov_x", 0x10, 4}, {"float", "", "fov_y", 0x14, 4},
          {"bool", "", "useExplicitProjectionMatrix", 0x5C, 1},
          {"idVec3", "", "vieworg", 0x60, 12}, {"idMat3", "", "viewaxis", 0x6C, 36}}},
        {"idRenderView", "", 0x3660, {{"renderView_t", "", "g", 0, 0x1980}, {"renderView_t", "", "r", 0x1A40, 0x1980}}},
        {"idRenderModelParms", "", 0xD8, {{"idVec3", "", "origin", 0, 12}, {"float", "", "fovScale", 0x68, 4}, {"float", "", "modelDepthHack", 0x6C, 4}}},
        {"idGame", "", 8, {}},
        {"idGameLocal", "idGame", 0x200,
         {{"idList < idPlayer * , TAG_IDLIST >", "", "playerEntities", 0x40, 24},
          {"bool", "", "gameIsPaused", 0x80, 1},
          {"gameState_t", "", "gamestate", 0x84, 4},
          {"arkGameLogicManager", "", "m_gameLogic", 0x100, 0x40}}},
        {"arkGameLogicManager", "", 0x40, {}},
        {"arkGameLogicState", "", 0x48, {{"arkGameLogicManager", "*", "m_gameLogic", 8, 8}, {"bool", "", "m_isStateActive", 0x40, 1}}},
        {"arkGameLogicStatePause", "arkGameLogicState", 0x50, {}},
        {"arkGameLogicStateInGame", "arkGameLogicState", 0x50, {}},
        {"idEventReceiver", "idClass", 0x18, {}},
        {"idEntity", "idEventReceiver", 0x378, {{"int", "", "entityNumber", 0x218, 4}}},
        {"idClientGame", "", 0x5000, {{"idClip", "", "clip", 0x4248, 0x100}}},
        {"idHands", "idEventReceiver", 0x40, {{"idPresentablePlayer", "*", "owner", 0x18, 8}, {"bool", "", "isZooming", 0x20, 1}}},
        // A one-bit bool with no sized field before it, whose byte the tables do not give.
        {"idPresentable", "", 0x538, {{"bool", "", "inMenu", 0, -1}}},
        {"idPresentablePlayer", "idPresentable", 0x200,
         {{"idHands", "", "hands", 0x100, 0x40},
          {"idHands", "*", "otherHands", 0x150, 8},
          {"bool", "", "wantZoom", 0x160, 1},
          {"float", "", "zoomScale", 0x164, 4},
          {"idEntityPtr < idEntity >", "", "controlledEntity", 0x168, 4},
          {"idHands", "[2]", "spare", 0x170, 0x80},
          {"idSWFSpriteInstance", "*", "crossHair", 0x1E0, 8},
          {"idView", "*", "view", 0x1E8, 8},
          {"idVec3", "", "firstPersonViewOrigin", 0x1F0, 12},
          // One-bit bools packed from the end of the field before them.
          {"bool", "", "zoomedIn", 0, -1},
          {"bool", "", "photoMode", 0, -1}}},
        {"idSWFSpriteInstance", "", 0xC0, {{"idList < swfDisplayEntry_t , TAG_SWF >", "", "displayList", 0x58, 24}}},
        {"idList < swfDisplayEntry_t , TAG_SWF >", "", 0x18,
         {{"swfDisplayEntry_t", "*", "list", 0, 8}, {"int", "", "num", 8, 4}, {"int", "", "size", 0xC, 4}}},
        {"swfMatrix_t", "", 0x18, {{"float", "", "xx", 0, 4}, {"float", "", "tx", 0x10, 4}, {"float", "", "ty", 0x14, 4}}},
        {"swfRenderState_t", "", 0x70, {{"swfMatrix_t", "", "matrix", 0, 24}}},
        {"trace_t", "", 0x80, {{"float", "", "fraction", 0, 4}, {"idVec3", "", "endpos", 4, 12}}},
        {"swfDisplayEntry_t", "", 0x58, {{"swfMatrix_t", "", "matrix", 0x8, 24}, {"swfColorXform_t", "", "cxf", 0x20, 32}}},
        {"swfColorXform_t", "", 0x20, {{"idVec4", "", "mul", 0, 16}, {"idVec4", "", "add", 0x10, 16}}},
        {"idView", "", 0x3200,
         {{"renderView_t", "", "gameview", 0x20, 0x1980},
          {"float", "[16]", "worldSpaceMVPMatrix", 0x317C, 64},
          {"int", "", "lastMatrixUpdateFrame", 0x31BC, 4}}},
    };
}

void TestFrame() {
    // A level view looking down +X: forward (1,0,0), left (0,1,0), up (0,0,1).
    Mat3 level;
    const Rot r0 = AxisToRot(level);
    CHECK(std::fabs(r0.pitch) < 1e-6 && std::fabs(r0.yaw) < 1e-6 && std::fabs(r0.roll) < 1e-6);

    // A right turn in the shared frame is a turn toward -Y (right) in id Tech.
    const Mat3 right = RotToAxis({0, 30, 0});
    CHECK(right.m[1] < -0.49f && right.m[1] > -0.51f);
    // Pitch up raises forward.
    CHECK(RotToAxis({20, 0, 0}).m[2] > 0.34f);

    // Every rotation survives the round trip, roll included.
    const Rot cases[] = {{10, 20, 30}, {-45, 170, -15}, {80, -90, 5}, {-5, -179, 60}, {0, 0, -90}};
    for (const Rot& r : cases) {
        const Mat3 a = RotToAxis(r);
        CHECK(Orthonormal(a));
        const Rot back = AxisToRot(a);
        CHECK(std::fabs(back.pitch - r.pitch) < 1e-3);
        CHECK(std::fabs(std::remainder(back.yaw - r.yaw, 360.0)) < 1e-3);
        CHECK(std::fabs(std::remainder(back.roll - r.roll, 360.0)) < 1e-3);
    }

    // Positions: inches to centimetres with Y mirrored, and back.
    const uht::Vec3 cm = ToShared({10, 20, 30}, 2.54);
    CHECK(std::fabs(cm.x - 25.4) < 1e-4 && std::fabs(cm.y + 50.8) < 1e-4 && std::fabs(cm.z - 76.2) < 1e-4);
    const idt::Vec3 back = FromShared(cm, 2.54);
    CHECK(std::fabs(back.x - 10) < 1e-4 && std::fabs(back.y - 20) < 1e-4 && std::fabs(back.z - 30) < 1e-4);

    Mat3 bad;
    bad.m[0] = 2;
    CHECK(!Orthonormal(bad));

    CHECK(Unplaced({0, 0, 0}, Mat3{}));
    CHECK(!Unplaced({0, 0, 0.5f}, Mat3{}));
    CHECK(!Unplaced({0, 0, 0}, RotToAxis({0, 1, 0})));

    // A point 10 ahead and 2 left of a view turned 30 degrees and moved
    // sits 10 ahead and 2 left of a level view at the origin once rebased.
    const Mat3 turned = RotToAxis({0, 30, 0});
    const idt::Vec3 eye{5, -3, 1};
    const idt::Vec3 p{eye.x + 10 * turned.m[0] + 2 * turned.m[3], eye.y + 10 * turned.m[1] + 2 * turned.m[4],
                      eye.z + 10 * turned.m[2] + 2 * turned.m[5]};
    const idt::Vec3 q = Rebase(p, eye, turned, {0, 0, 0}, level);
    CHECK(std::fabs(q.x - 10) < 1e-4 && std::fabs(q.y - 2) < 1e-4 && std::fabs(q.z) < 1e-4);
    const idt::Vec3 there = Rebase(q, {0, 0, 0}, level, eye, turned);
    CHECK(std::fabs(there.x - p.x) < 1e-4 && std::fabs(there.y - p.y) < 1e-4 && std::fabs(there.z - p.z) < 1e-4);

    CHECK(SamePose({1, 2, 3}, {4, 5, 6}, {1, 2, 3}, {4, 5, 6}));
    CHECK(!SamePose({1, 2, 3}, {4, 5, 6}, {1, 2, 3.5}, {4, 5, 6}));
    CHECK(!SamePose({1, 2, 3}, {4, 5, 6}, {1, 2, 3}, {4, 5, 6.5}));
}

// Bytes at a base, read whole, for scans over more than one 64 KB chunk.
class Flat final : public cameraunlock::memory::Memory {
public:
    static constexpr std::uintptr_t kBase = 0x10000000ull;
    explicit Flat(std::size_t n) : bytes(n, 0) {}
    bool Read(std::uintptr_t addr, void* out, std::size_t size) const override {
        if (addr < kBase || addr + size > kBase + bytes.size()) return false;
        std::memcpy(out, bytes.data() + (addr - kBase), size);
        return true;
    }
    void Put(std::size_t at, const std::string& s) { std::memcpy(bytes.data() + at, s.data(), s.size()); }
    std::vector<std::uint8_t> bytes;
};

std::vector<std::uintptr_t> NaiveFind(const Flat& m, const std::vector<cameraunlock::memory::Range>& ranges, const std::string& needle) {
    std::vector<std::uintptr_t> out;
    for (const cameraunlock::memory::Range& r : ranges)
        for (std::uintptr_t at = r.begin; at + needle.size() <= r.end; ++at)
            if (std::memcmp(m.bytes.data() + (at - Flat::kBase), needle.data(), needle.size()) == 0) out.push_back(at);
    return out;
}

void TestImageScan() {
    Flat m(0x30000);
    for (std::size_t i = 0; i < m.bytes.size(); i += 7) m.bytes[i] = static_cast<std::uint8_t>(i * 31);
    const std::string text = std::string(1, '\0') + "Ab" + std::string(1, '\0');
    // One whose leading NUL is the first chunk's last byte, two sharing a NUL,
    // one whose leading NUL is the first range's last byte, and one with no
    // NUL before it.
    for (std::size_t at : {std::size_t{0x8000}, std::size_t{0xFFFF}, std::size_t{0x12000}, std::size_t{0x12003}, std::size_t{0x1FFFF}})
        m.Put(at, text);
    m.Put(0x22000, "xAb" + std::string(1, '\0'));
    m.Put(0x23000, std::string(8, '\0'));
    const std::vector<cameraunlock::memory::Range> ranges{{Flat::kBase, Flat::kBase + 0x20000}, {Flat::kBase + 0x20000, Flat::kBase + 0x30000}};
    for (const std::string& needle : {text, std::string("Ab") + '\0', std::string(2, '\0') + "Ab", std::string(4, '\0'),
                                      std::string(1, '\0') + "zz"})
        CHECK_EQ(cameraunlock::memory::FindBytes(m, ranges, needle), NaiveFind(m, ranges, needle));
    const std::vector<std::uintptr_t> strings = cameraunlock::memory::FindCString(m, ranges, "Ab");
    CHECK_EQ(strings.size(), std::size_t{4});
    CHECK(std::find(strings.begin(), strings.end(), Flat::kBase + 0x22001) == strings.end());
    CHECK(std::find(strings.begin(), strings.end(), Flat::kBase + 0x20000) == strings.end());

    // Calls, one across the first chunk's end, and E8s that lead nowhere wanted.
    Flat code(0x20000);
    const auto call = [&code](std::size_t at, std::uintptr_t target) {
        code.bytes[at] = 0xE8;
        const auto rel = static_cast<std::int32_t>(target - (Flat::kBase + at + 5));
        std::memcpy(code.bytes.data() + at + 1, &rel, 4);
    };
    const std::uintptr_t target = Flat::kBase + 0x1000;
    call(0x200, target);
    call(0xFFFD, target);
    call(0x15000, Flat::kBase + 0x2000);
    code.bytes[0x1FFFE] = 0xE8;
    const std::vector<CallRef> calls = RelCallRefs(code, {{Flat::kBase, Flat::kBase + 0x20000}}, {target});
    CHECK_EQ(calls.size(), std::size_t{2});
    CHECK(calls.size() == 2 && calls[0].at == Flat::kBase + 0x200 && calls[1].at == Flat::kBase + 0xFFFD && calls[1].target == target);

    ::cameraunlock::logging::LogLimit limit(2);
    CHECK(!limit.Spent());
    CHECK_EQ(std::string(limit.Take()), std::string());
    CHECK_EQ(std::string(limit.Take()), std::string("; no more lines like this are logged"));
    CHECK(limit.Spent());
    CHECK(limit.Take() == nullptr);
}

void TestTypeInfo() {
    Arena a;
    // A string that only ends in the seed must not be taken for it.
    a.Str("not_renderView_t");
    const std::uintptr_t seed = PlantTypes(a, EngineClasses());
    std::string why;
    const std::optional<TypeInfo> t = TypeInfo::Find(a, a.map, why);
    CHECK(t.has_value());
    if (!t) return;
    CHECK_EQ(t->Seed(), seed);
    CHECK_EQ(t->Count(), EngineClasses().size());
    const ClassInfo* rv = t->Class("renderView_t");
    CHECK(rv && rv->size == 0x1980 && rv->fields.size() == 6);
    const Field* org = t->FindField("renderView_t", "vieworg");
    CHECK(org && org->offset == 0x60 && org->size == 12 && org->type == "idVec3");
    // Through the superclass.
    const ClassInfo* in = nullptr;
    const Field* num = t->FindField("idEntity", "entityNumber", &in);
    CHECK(num && num->offset == 0x218 && in && in->name == "idEntity");
    CHECK(t->FindField("idHands", "entityNumber") == nullptr);
    const Field* owner = t->FindField("idHands", "owner");
    CHECK(owner && owner->Pointers() == 1);
    CHECK(t->DerivesFrom("idEntity", "idClass"));
    CHECK(!t->DerivesFrom("idClass", "idEntity"));

    Arena none;
    none.Str("renderView_t");
    CHECK(!TypeInfo::Find(none, none.map, why).has_value());
}

void TestVoidTypeInfo() {
    Arena a;
    const std::uintptr_t seed = PlantTypes(a, EngineClasses(), {0x40, true, 4});
    std::string why;
    const std::optional<TypeInfo> t = TypeInfo::Find(a, a.map, why);
    CHECK(t.has_value());
    if (!t) return;
    CHECK_EQ(t->Seed(), seed);
    CHECK_EQ(t->Count(), EngineClasses().size());
    const Field* org = t->FindField("renderView_t", "vieworg");
    CHECK(org && org->offset == 0x60 && org->type == "idVec3");
    const ClassInfo* in = nullptr;
    const Field* num = t->FindField("idEntity", "entityNumber", &in);
    CHECK(num && num->offset == 0x218 && in && in->name == "idEntity");

    Arena none;
    std::vector<PlantedClass> classes = EngineClasses();
    classes.erase(classes.begin() + 1);  // no renderView_t: not id Tech 5
    PlantTypes(none, classes, {0x40, true, 4});
    CHECK(!TypeInfo::Find(none, none.map, why).has_value());
}

void TestTech6TypeInfo() {
    Arena a;
    const std::uintptr_t seed = PlantTypes(a, EngineClasses(), {0x38, false, 0, 0x20});
    std::string why;
    const std::optional<TypeInfo> t = TypeInfo::Find(a, a.map, why);
    CHECK(t.has_value());
    if (!t) return;
    CHECK_EQ(t->Seed(), seed);
    CHECK_EQ(t->Count(), EngineClasses().size());
    const ClassInfo* rv = t->Class("renderView_t");
    CHECK(rv && rv->fields.size() == 6);
    const Field* org = t->FindField("renderView_t", "vieworg");
    CHECK(org && org->offset == 0x60 && org->type == "idVec3");
    const ClassInfo* in = nullptr;
    const Field* num = t->FindField("idEntity", "entityNumber", &in);
    CHECK(num && num->offset == 0x218 && in && in->name == "idEntity");
}

// Indiana Jones and the Great Circle: id Tech 6's layout with a pointer at
// +0x28, records in constant data, and no renderView_t record; a reader names
// another class to seed it with.
void TestTech7TypeInfo() {
    std::vector<PlantedClass> classes = EngineClasses();
    classes.erase(classes.begin() + 1);  // no renderView_t record
    classes.push_back({"idLogicUIElement", "", 0xd0,
                       {{"idStr", "", "name", 0x8, 0x30},
                        {"idVec2", "", "position", 0x60, 8},
                        {"idVec4", "", "layoutRectangle", 0x9c, 16},
                        {"bool", "", "visible", 0xac, 1}}});
    Arena a;
    // A struct naming idEntity, ahead of the records in constant data, with
    // the zeros but not the pointer: not a record, so it does not stand in for
    // idEntity's.
    const std::uintptr_t decoy = a.Const(0x40);
    a.PutV<std::uint64_t>(decoy, a.Str("idEntity"));
    a.PutV<std::uint64_t>(decoy + 8, a.Str(""));
    a.PutV<std::uint64_t>(decoy + 0x10, 0x100);
    PlantTypes(a, classes, {0x38, false, 0, 0x20, TypeInfo::kFieldSize, true, true, true});
    std::string why;
    CHECK(!TypeInfo::Find(a, a.map, why).has_value());
    CHECK(why.find("no renderView_t record") != std::string::npos && why.find("6, 7 or 8") != std::string::npos);
    const std::optional<TypeInfo> t = TypeInfo::Find(a, a.map, why, {"renderView_t", "idLogicUIElement"});
    CHECK(t.has_value());
    if (!t) return;
    CHECK_EQ(t->Count(), classes.size());
    const Field* layout = t->FindField("idLogicUIElement", "layoutRectangle");
    CHECK(layout && layout->offset == 0x9c && layout->type == "idVec4");
    const ClassInfo* in = nullptr;
    const Field* num = t->FindField("idEntity", "entityNumber", &in);
    CHECK(num && num->offset == 0x218 && in && in->name == "idEntity");
}

// Wolfenstein II: the id Tech 5 record layout, field entries 0x50 apart.
void TestWideFieldTypeInfo() {
    Arena a;
    const std::uintptr_t seed = PlantTypes(a, EngineClasses(), {0x38, false, 0, 0x28, TypeInfo::kFieldSizeWide});
    std::string why;
    const std::optional<TypeInfo> t = TypeInfo::Find(a, a.map, why);
    CHECK(t.has_value());
    if (!t) return;
    CHECK_EQ(t->Seed(), seed);
    const ClassInfo* rv = t->Class("renderView_t");
    CHECK(rv && rv->fields.size() == 6);
    const Field* org = t->FindField("renderView_t", "vieworg");
    CHECK(org && org->offset == 0x60 && org->type == "idVec3");
    const ClassInfo* in = nullptr;
    const Field* num = t->FindField("idEntity", "entityNumber", &in);
    CHECK(num && num->offset == 0x218 && in && in->name == "idEntity");
}

// DOOM: The Dark Ages: 0x40-byte records in writable data, the size at
// +0x18, the table at +0x28, a pointer at +0x30, field entries 0x58 apart.
void TestTech8TypeInfo() {
    Arena a;
    const std::uintptr_t seed = PlantTypes(
        a, EngineClasses(), {0x40, false, 0, 0x28, TypeInfo::kFieldSizeWider, false, false, false, 0x18});
    std::string why;
    const std::optional<TypeInfo> t = TypeInfo::Find(a, a.map, why);
    CHECK(t.has_value());
    if (!t) return;
    CHECK_EQ(t->Seed(), seed);
    CHECK_EQ(t->Count(), EngineClasses().size());
    const ClassInfo* rv = t->Class("renderView_t");
    CHECK(rv && rv->size == 0x1980 && rv->fields.size() == 6);
    const Field* org = t->FindField("renderView_t", "vieworg");
    CHECK(org && org->offset == 0x60 && org->type == "idVec3");
    const ClassInfo* in = nullptr;
    const Field* num = t->FindField("idEntity", "entityNumber", &in);
    CHECK(num && num->offset == 0x218 && in && in->name == "idEntity");
}

// Where Wolfenstein II puts them: records in constant data, their tables in
// constant or writable data. A record in writable data with its table in
// constant data is not one.
void TestTypeInfoPlaces() {
    {
        Arena a;
        const std::uintptr_t seed =
            PlantTypes(a, EngineClasses(), {0x38, false, 0, 0x28, TypeInfo::kFieldSizeWide, true, true});
        std::string why;
        const std::optional<TypeInfo> t = TypeInfo::Find(a, a.map, why);
        CHECK(t.has_value());
        if (t) {
            CHECK_EQ(t->Seed(), seed);
            const Field* org = t->FindField("renderView_t", "vieworg");
            CHECK(org && org->offset == 0x60 && org->type == "idVec3");
        }
    }
    {
        Arena a;
        const std::uintptr_t seed =
            PlantTypes(a, EngineClasses(), {0x38, false, 0, 0x28, TypeInfo::kFieldSizeWide, true, false});
        std::string why;
        const std::optional<TypeInfo> t = TypeInfo::Find(a, a.map, why);
        CHECK(t.has_value());
        if (t) CHECK_EQ(t->Seed(), seed);
    }
    {
        Arena a;
        PlantTypes(a, EngineClasses(), {0x38, false, 0, 0x28, TypeInfo::kFieldSize, false, true});
        std::string why;
        CHECK(!TypeInfo::Find(a, a.map, why).has_value());
        CHECK(why.find("no renderView_t record") != std::string::npos);
    }
}

// A seed whose table measures neither stride is named in the reason; one
// that does not measure gives way to the next record of the name.
void TestTypeInfoStride() {
    {
        Arena a;
        PlantTypes(a, EngineClasses(), {0x38, false, 0, 0x28, 0x60});
        std::string why;
        CHECK(!TypeInfo::Find(a, a.map, why).has_value());
        CHECK(why.find("0x48, 0x50 or 0x58") != std::string::npos);
    }
    {
        Arena a;
        // A renderView_t of two fields first, which no stride can be read off.
        PlantTypes(a, {{"renderView_t", "", 0x10, {{"float", "", "fov_x", 0, 4}, {"float", "", "fov_y", 4, 4}}}});
        const std::uintptr_t seed = PlantTypes(a, EngineClasses());
        std::string why;
        const std::optional<TypeInfo> t = TypeInfo::Find(a, a.map, why);
        CHECK(t.has_value());
        if (t) {
            CHECK_EQ(t->Seed(), seed);
            // The class is the record that measured, not the one before it.
            const Field* org = t->FindField("renderView_t", "vieworg");
            CHECK(org && org->offset == 0x60 && org->type == "idVec3");
        }
    }
}

// Code that reads and sets idGameLocal's gamestate at `at`: compares with
// each of `compared` and stores each of `stored`, as TNO's code does.
void PlantGameStates(Arena& a, std::uint32_t at, std::vector<std::int8_t> compared, std::vector<std::int32_t> stored) {
    std::vector<std::uint8_t> b;
    for (std::int8_t c : compared) {
        b.insert(b.end(), {0x83, 0xB9});  // cmp dword [rcx + at], c
        Imm32(b, at);
        b.push_back(static_cast<std::uint8_t>(c));
    }
    for (std::int32_t v : stored) {
        b.insert(b.end(), {0xC7, 0x81});  // mov dword [rcx + at], v
        Imm32(b, at);
        Imm32(b, static_cast<std::uint32_t>(v));
    }
    b.push_back(0xC3);
    a.Function(b);
}

void TestDiscovery() {
    Arena a;
    PlantTypes(a, EngineClasses());
    const std::uintptr_t setupText = a.Str("idRenderView: MVP Matrix Invert failed!\n");
    // Two functions name the string; only Setup carries idRenderView.r.
    std::vector<std::uint8_t> other;
    const std::uintptr_t otherAt = 0x140000100ull;
    LeaR8(other, otherAt, setupText);
    other.push_back(0xC3);
    CHECK_EQ(a.Function(other), otherAt);
    std::vector<std::uint8_t> setup;
    const std::uintptr_t setupAt = 0x140000120ull;
    setup.insert(setup.end(), {0x48, 0x8D, 0x8B});  // lea rcx, [rbx + 0x1A40]
    Imm32(setup, 0x1A40);
    LeaR8(setup, setupAt, setupText);
    setup.push_back(0xC3);
    CHECK_EQ(a.Function(setup), setupAt);
    CHECK_EQ(FunctionNaming(a, a.map, a, "idRenderView: MVP Matrix Invert failed!", 0x1A40), setupAt);
    CHECK_EQ(FunctionNaming(a, a.map, a, "idRenderView: MVP Matrix Invert failed!", 0x9999), std::uintptr_t{0});

    // Three labelled traces call Translation, one calls something else; a
    // label for another operation does not vote. Each trace loads the client
    // game from a global and adds its clip; the first also loads another
    // global, which loses the vote.
    std::vector<std::uint8_t> translation{0x4C, 0x8B, 0xD0,  // mov r10, rax
                                          0x4D, 0x8B, 0xC8,  // mov r9, r8
                                          0x4D, 0x85, 0xC9,  // test r9, r9
                                          0xC3};
    const std::uintptr_t translationAt = a.Function(translation);
    std::vector<std::uint8_t> decoy{0xC3};
    const std::uintptr_t decoyAt = a.Function(decoy);
    const char* files[] = {"w:\\tech5\\a.cpp(10) : Translation", "w:\\tech5\\b.cpp(20) : Translation",
                           "w:\\tech5\\c.cpp(30) : Translation", "w:\\tech5\\d.cpp(40) : Translation"};
    const std::uintptr_t clientGlobal = a.Data(8);
    const std::uintptr_t otherGlobal = a.Data(8);
    const auto movRip = [](std::vector<std::uint8_t>& b, std::uintptr_t fnAt, std::uint8_t modrm, std::uintptr_t target) {
        const std::uintptr_t insn = fnAt + b.size();
        b.insert(b.end(), {0x48, 0x8B, modrm});  // mov reg, [rip + target]
        Imm32(b, static_cast<std::uint32_t>(target - (insn + 7)));
    };
    // Far enough apart that no call site's look-back reaches the one before.
    constexpr std::uintptr_t kSites = 0x140000400ull, kSpacing = 0x200;
    for (int i = 0; i < 4; ++i) {
        const std::uintptr_t label = a.Str(files[i]);
        std::vector<std::uint8_t> caller;
        const std::uintptr_t at = kSites + static_cast<std::uintptr_t>(i) * kSpacing;
        if (i == 0) movRip(caller, at, 0x15, otherGlobal);  // mov rdx, [rip + other]
        movRip(caller, at, 0x05, clientGlobal);              // mov rax, [rip + client]
        caller.insert(caller.end(), {0x48, 0x8D, 0x88});      // lea rcx, [rax + 0x4248]
        Imm32(caller, 0x4248);
        LeaR8(caller, at, label);
        caller.insert(caller.end(), {0x4C, 0x89, 0x44, 0x24, 0x50});  // mov [rsp+0x50], r8
        Call(caller, at, i == 3 ? decoyAt : translationAt);
        caller.push_back(0xC3);
        a.Put(at, caller.data(), caller.size());
    }
    const std::uintptr_t contents = a.Str("w:\\tech5\\e.cpp(50) : Contents");
    std::vector<std::uint8_t> caller;
    const std::uintptr_t contentsAt = kSites + 4 * kSpacing;
    LeaR8(caller, contentsAt, contents);
    Call(caller, contentsAt, decoyAt);
    a.Put(contentsAt, caller.data(), caller.size());
    CHECK_EQ(VoteLabelledCallee(a, a.map, "Translation"), translationAt);
    CHECK_EQ(VoteLabelledGlobal(a, a.map, "Translation", translationAt, 0x4248), clientGlobal);
    // Without the clip offset at the call sites nothing is voted.
    CHECK_EQ(VoteLabelledGlobal(a, a.map, "Translation", translationAt, 0x9999), std::uintptr_t{0});

    // The sprite draw is the one function naming its NULL check; a longer
    // string that only starts the same is not it.
    const std::uintptr_t spriteText = a.Str("%s: RenderSprite: spriteInstance == NULL");
    const std::uintptr_t longer = a.Str("%s: RenderSprite: spriteInstance == NULL!");
    std::vector<std::uint8_t> nearMiss;
    LeaR8(nearMiss, a.NextFunction(), longer);
    nearMiss.push_back(0xC3);
    a.Function(nearMiss);
    std::vector<std::uint8_t> sprite;
    const std::uintptr_t spriteAt = a.NextFunction();
    LeaR8(sprite, spriteAt, spriteText);
    sprite.push_back(0xC3);
    CHECK_EQ(a.Function(sprite), spriteAt);
    CHECK_EQ(FunctionNaming(a, a.map, a, "%s: RenderSprite: spriteInstance == NULL"), spriteAt);

    // The rig's builder names its camera and writes the origin; a function
    // naming the same string without the origin is not it.
    const std::uintptr_t rigText = a.Str("player_camera_game");
    std::vector<std::uint8_t> rigDecoy;
    LeaR8(rigDecoy, a.NextFunction(), rigText);
    rigDecoy.push_back(0xC3);
    a.Function(rigDecoy);
    std::vector<std::uint8_t> rig;
    const std::uintptr_t rigAt = a.NextFunction();
    LeaR8(rig, rigAt, rigText);
    rig.insert(rig.end(), {0xF3, 0x0F, 0x11, 0x81});  // movss [rcx + 0x1F0], xmm0
    Imm32(rig, 0x1F0);
    rig.push_back(0xC3);
    CHECK_EQ(a.Function(rig), rigAt);
    CHECK_EQ(FunctionNaming(a, a.map, a, "player_camera_game", 0x1F0), rigAt);
    CHECK_EQ(FunctionNaming(a, a.map, a, "player_camera_game"), std::uintptr_t{0});  // two name it

    // idView's constructor stores -1 to lastMatrixUpdateFrame and touches the
    // matrix; only the rebuild compares the frame.
    std::vector<std::uint8_t> ctor{0xC7, 0x81};  // mov dword [rcx + 0x31BC], -1
    Imm32(ctor, 0x31BC);
    Imm32(ctor, 0xFFFFFFFF);
    ctor.insert(ctor.end(), {0x48, 0x8D, 0x81});  // lea rax, [rcx + 0x317C]
    Imm32(ctor, 0x317C);
    ctor.push_back(0xC3);
    a.Function(ctor);
    std::vector<std::uint8_t> rebuild{0x39, 0x81};  // cmp [rcx + 0x31BC], eax
    Imm32(rebuild, 0x31BC);
    rebuild.insert(rebuild.end(), {0x48, 0x8D, 0x81});  // lea rax, [rcx + 0x317C]
    Imm32(rebuild, 0x317C);
    rebuild.push_back(0xC3);
    const std::uintptr_t rebuildAt = a.Function(rebuild);
    CHECK_EQ(FunctionComparing(a, a.map, a, 0x31BC, 0x317C), rebuildAt);
    CHECK_EQ(FunctionComparing(a, a.map, a, 0x31BC, 0x9999), std::uintptr_t{0});

    // The model MVP builder asks whether the render copy inhibits the model
    // FOV (cmp byte [rsi + 0x1A4F], 0) and scales its fov_y (mulss xmm0,
    // [rsi + 0x1A54]); a function asking the same without the FOV is not it.
    std::vector<std::uint8_t> asks{0x80, 0xBE};  // cmp byte [rsi + 0x1A4F], 0
    Imm32(asks, 0x1A4F);
    asks.push_back(0x00);
    std::vector<std::uint8_t> mvp = asks;
    mvp.insert(mvp.end(), {0xF3, 0x0F, 0x59, 0x86});  // mulss xmm0, [rsi + 0x1A54]
    Imm32(mvp, 0x1A54);
    mvp.push_back(0xC3);
    asks.push_back(0xC3);
    a.Function(asks);
    const std::uintptr_t mvpAt = a.Function(mvp);
    CHECK_EQ(FunctionComparingByte(a, a.map, a, 0x1A4F, 0x1A54), mvpAt);
    CHECK_EQ(FunctionComparingByte(a, a.map, a, 0x1A4F, 0x9999), std::uintptr_t{0});
    // Comparing the dword there is not asking about the byte.
    CHECK_EQ(FunctionComparing(a, a.map, a, 0x1A4F, 0x1A54), std::uintptr_t{0});

    const std::uintptr_t gameVtable = PlantRtti(a, "idGameLocal", translationAt);
    {
        // No code compares the gamestate: refused.
        const DiscoveryResult none = Discover(a, a.map, a);
        CHECK(!none.found && none.why.find("compared with 0 states") != std::string::npos);
    }
    PlantGameStates(a, 0x84, {3, 3, 1}, {2, 3, 5});
    const DiscoveryResult r = Discover(a, a.map, a);
    CHECK(r.found.has_value());
    if (!r.found) {
        std::printf("  discovery: %s\n", r.why.c_str());
        return;
    }
    const Discovery& d = *r.found;
    CHECK_EQ(d.setup, setupAt);
    CHECK_EQ(d.translation, translationAt);
    CHECK_EQ(d.gameVtable, gameVtable);
    CHECK_EQ(d.clientGlobal, clientGlobal);
    const Layout& l = d.layout;
    CHECK(l.game == 0 && l.render == 0x1A40 && l.vieworg == 0x60 && l.viewaxis == 0x6C && l.fovY == 0x14 && !l.fovRadians);
    CHECK(l.explicitProjection == 0x5C && l.gamestate == 0x84 && l.paused == 0x80 && l.players == 0x40);
    CHECK(l.entityNumber == 0x218 && l.clientClip == 0x4248);
    CHECK(l.fovX == 0x10 && l.viewGameview == 0x20 && l.viewMatrix == 0x317C && l.viewMatrixFrame == 0x31BC);
    CHECK_EQ(d.spriteRender, spriteAt);
    CHECK_EQ(d.viewMatrixUpdate, rebuildAt);
    CHECK(l.inhibitModelFovScale == 0xF && l.modelFovScale == 0x68);
    CHECK_EQ(d.modelMvp, mvpAt);
    // The crosshair's alpha, as the Game Pass build lays it out.
    CHECK(l.spriteDisplayList == 0x58 && l.displayEntrySize == 0x58 && l.displayEntryAlpha == 0x2C);
    CHECK(l.gameStateActive == 3 && l.gameStateLast == 5);
    CHECK(l.listData == 0 && l.listNum == 8);
    CHECK(l.stateTx == 4 && l.stateTy == 5);
    CHECK(l.traceSize == 0x80 && l.traceFraction == 0);
}

// What discovery refuses: a gamestate compared most with a state the game
// never sets, a tie, and a Translation that does not test its result first;
// and with no idList record, no player list or sprite display list.
void TestDiscoveryRefusals() {
    const auto discover = [](std::vector<std::int8_t> compared, std::vector<std::int32_t> stored, std::vector<std::uint8_t> translation,
                             bool lists) {
        Arena a;
        std::vector<PlantedClass> classes = EngineClasses();
        if (!lists) std::erase_if(classes, [](const PlantedClass& c) { return std::string(c.name).rfind("idList <", 0) == 0; });
        PlantTypes(a, classes);
        const std::uintptr_t text = a.Str("idRenderView: MVP Matrix Invert failed!\n");
        std::vector<std::uint8_t> setup{0x48, 0x8D, 0x8B};  // lea rcx, [rbx + 0x1A40]
        Imm32(setup, 0x1A40);
        const std::uintptr_t setupAt = a.NextFunction();
        LeaR8(setup, setupAt, text);
        setup.push_back(0xC3);
        a.Function(setup);
        const std::uintptr_t translationAt = a.Function(translation);
        const std::uintptr_t label = a.Str("w:\\tech5\\a.cpp(10) : Translation");
        std::vector<std::uint8_t> caller;
        const std::uintptr_t callerAt = a.NextFunction();
        LeaR8(caller, callerAt, label);
        Call(caller, callerAt, translationAt);
        caller.push_back(0xC3);
        a.Function(caller);
        PlantRtti(a, "idGameLocal", setupAt);
        PlantGameStates(a, 0x84, compared, stored);
        return Discover(a, a.map, a);
    };
    const std::vector<std::uint8_t> tests{0x4D, 0x85, 0xC0, 0xC3};  // test r8, r8; ret
    const DiscoveryResult unset = discover({3, 3}, {2, 5}, tests, true);
    CHECK(!unset.found && unset.why.find("no one state compared most and also set") != std::string::npos);
    const DiscoveryResult tie = discover({3, 1}, {1, 3}, tests, true);
    CHECK(!tie.found && tie.why.find("no one state compared most") != std::string::npos);
    const DiscoveryResult found = discover({3}, {3}, tests, true);
    CHECK(found.found && found.found->translation != 0 && found.found->layout.gameStateLast == 3);
    // r8 overwritten before the test: not the result.
    const DiscoveryResult moved = discover({3}, {3}, {0x4D, 0x8B, 0xC1, 0x4D, 0x85, 0xC0, 0xC3}, true);  // mov r8, r9; test r8, r8
    CHECK(moved.found && moved.found->translation == 0 && moved.found->translationWhy.find("third argument") != std::string::npos);
    const DiscoveryResult call = discover({3}, {3}, {0xE8, 0, 0, 0, 0, 0x4D, 0x85, 0xC0, 0xC3}, true);  // a call before the test
    // mov r8, 0 before the test
    const DiscoveryResult imm = discover({3}, {3}, {0x49, 0xB8, 0, 0, 0, 0, 0, 0, 0, 0, 0x4D, 0x85, 0xC0, 0xC3}, true);
    CHECK(imm.found && imm.found->translation == 0);
    CHECK(call.found && call.found->translation == 0);
    const DiscoveryResult noLists = discover({3}, {3}, tests, false);
    CHECK(noLists.found);
    if (noLists.found) {
        const Layout& l = noLists.found->layout;
        CHECK(l.listData == -1 && l.players == -1 && l.spriteDisplayList == -1 && l.displayEntryAlpha == -1);
        CHECK(l.listWhy.find("0 idList records") != std::string::npos);
    }
}

// idList's storage and count from every idList and idListBase record, which
// have to agree; idListMap and idStaticList records do not count.
void TestListLayout() {
    using uht::idt::ClassInfo;
    const auto list = [](const char* name, std::int32_t data, std::int32_t num) {
        return ClassInfo{name, "", 0x18, {{"int", "*", "list", data, 8}, {"int", "", "num", num, 4}}};
    };
    std::string why;
    const std::optional<ListLayout> one =
        ListLayoutOf(TypeInfo::Of({list("idList < int , TAG_IDLIST >", 0, 8), list("idListBase < idStr >", 0, 8), list("idListMap < a , b >", 8, 0),
                                   list("idStaticList < int , 4 >", 8, 0), list("idList", 8, 0)}),
                     why);
    CHECK(one && one->data == 0 && one->num == 8 && why.empty());
    CHECK(!ListLayoutOf(TypeInfo::Of({list("idList < int >", 0, 8), list("idList < float >", 8, 0)}), why));
    CHECK(why.find("2 idList records in the type tables give 2 places") != std::string::npos);
}

// Dishonored 2's names, as its live type tables have them: the render view's
// two copies m_gameRV and m_renderRV, m_gamestate with no pause flag or player
// list, the fields of view in radians and idView's matrix viewProjectionMatrix.
void TestVoidDiscovery() {
    Arena a;
    std::vector<PlantedClass> classes = EngineClasses();
    for (PlantedClass& c : classes) {
        const std::string n = c.name;
        if (n == "renderView_t")
            c.fields = {{"float", "", "fov_x_RADIANS", 0x9C, 4}, {"float", "", "fov_y_RADIANS", 0xA0, 4},
                        {"idVec3", "", "vieworg", 0xA8, 12}, {"idMat3", "", "viewaxis", 0xCC, 36},
                        {"bool", "", "useExplicitProjectionMatrix", 0x140, 1}};
        if (n == "idRenderView")
            c.fields = {{"renderView_t", "", "m_gameRV", 0, 0x39C0}, {"renderView_t", "", "m_renderRV", 0x39D0, 0x39C0}};
        if (n == "idGameLocal")
            c.fields = {{"arkPhysicsWorldLocal", "", "m_physicsWorld", 0x60280, 0x188440}, {"gameState_t", "", "m_gamestate", 0x341058, 4}};
        if (n == "idView")
            c.fields = {{"renderView_t", "", "gameview", 0, 0x39C0}, {"idRenderMatrix", "", "viewProjectionMatrix", 0x3EB0, 64},
                        {"int", "", "lastMatrixUpdateFrame", 0x3EF0, 4}};
    }
    std::erase_if(classes, [](const PlantedClass& c) { return std::string(c.name) == "idClientGame"; });
    PlantTypes(a, classes, {0x40, true, 3});
    const std::uintptr_t text = a.Str("idRenderView: MVP Matrix Invert failed!\n");
    std::vector<std::uint8_t> setup{0x48, 0x8D, 0x8B};  // lea rcx, [rbx + 0x39D0]
    Imm32(setup, 0x39D0);
    const std::uintptr_t setupAt = a.NextFunction();
    LeaR8(setup, setupAt, text);
    a.Function(setup);
    PlantRtti(a, "idGameLocal", setupAt);

    // The cast dispatcher names its profiler zone. Three callers read the
    // physics world off idGameLocal; only the line check stores its fourth
    // argument as it came. One decoy zeroes r9 first, the other reads no world.
    const std::uintptr_t zone = a.Str("TtWorldCastRay");
    std::vector<std::uint8_t> cast;
    const std::uintptr_t castAt = a.NextFunction();
    LeaR8(cast, castAt, zone);
    cast.push_back(0xC3);
    a.Function(cast);
    const auto caller = [&](std::vector<std::uint8_t> head, bool world) {
        if (world) {
            head.insert(head.end(), {0x48, 0x8B, 0x88});  // mov rcx, [rax + 0x60410]
            Imm32(head, 0x60410);
        }
        head.insert(head.end(), {0x44, 0x89, 0x4C, 0x24, 0x44});  // mov [rsp + 0x44], r9d
        const std::uintptr_t at = a.NextFunction();
        Call(head, at, castAt);
        head.push_back(0xC3);
        return a.Function(head);
    };
    caller({0x45, 0x33, 0xC9}, true);  // xor r9d, r9d
    caller({}, false);
    const std::uintptr_t line = caller({}, true);
    PlantGameStates(a, 0x341058, {3, 3}, {4, 2, 1, 3});

    const DiscoveryResult r = Discover(a, a.map, a);
    CHECK(r.found.has_value());
    if (!r.found) {
        std::printf("  discovery: %s\n", r.why.c_str());
        return;
    }
    const Layout& l = r.found->layout;
    CHECK(r.found->setup == setupAt && l.game == 0 && l.render == 0x39D0);
    CHECK(l.fovRadians && l.fovY == 0xA0 && l.fovX == 0x9C && l.vieworg == 0xA8 && l.viewaxis == 0xCC && l.explicitProjection == 0x140);
    CHECK(l.gamestate == 0x341058 && l.paused == -1 && l.players == -1 && l.gameStateActive == 3 && l.gameStateLast == 4);
    CHECK(l.viewGameview == 0 && l.viewMatrix == 0x3EB0 && l.viewMatrixFrame == 0x3EF0);
    // No idClientGame: the lean traces with the level's line check.
    CHECK(l.clientClip == -1 && r.found->clientGlobal == 0);
    CHECK(r.found->worldLine == line);
    // No inhibitModelFovScale in Void's renderView_t: no model is drawn at a FOV of its own.
    CHECK(l.inhibitModelFovScale == -1 && r.found->modelMvp == 0);
}

void TestShape() {
    Arena a;
    PlantTypes(a, EngineClasses());
    std::string why;
    const std::optional<TypeInfo> t = TypeInfo::Find(a, a.map, why);
    CHECK(t.has_value());
    if (!t) return;
    std::vector<std::uint8_t> ret{0xC3};
    const std::uintptr_t method = a.Function(ret);
    const std::uintptr_t playerVt = PlantRtti(a, "idPresentablePlayer", method);
    const std::uintptr_t handsVt = PlantRtti(a, "idHands", method);
    CHECK_EQ(VtableOf(a, a.map, "idHands"), handsVt);
    CHECK_EQ(VtableOf(a, a.map, "idNothing"), std::uintptr_t{0});

    const Shape s = ShapeOf(a, a.map, *t, "idPresentablePlayer");
    CHECK_EQ(s.vtable, playerVt);
    // The embedded hands count; the pointer and the array do not.
    CHECK_EQ(s.members.size(), std::size_t{1});
    CHECK(s.members.size() == 1 && s.members[0].offset == 0x100 && s.members[0].vtable == handsVt);
    CHECK(s.members.size() == 1 && s.members[0].backPointers.size() == 1 && s.members[0].backPointers[0] == 0x118);

    const std::uintptr_t live = a.Heap(0x200);
    a.PutV<std::uint64_t>(live, playerVt);
    a.PutV<std::uint64_t>(live + 0x100, handsVt);
    a.PutV<std::uint64_t>(live + 0x118, live);
    CHECK(HasShape(a, s, live));
    CHECK_EQ(RttiName(a, a.map, live), std::string("idPresentablePlayer"));
    // A copy of the live object elsewhere: its hands still name the original.
    const std::uintptr_t copy = a.Heap(0x200);
    a.PutV<std::uint64_t>(copy, playerVt);
    a.PutV<std::uint64_t>(copy + 0x100, handsVt);
    a.PutV<std::uint64_t>(copy + 0x118, live);
    CHECK(!HasShape(a, s, copy));
    // Reused memory that kept only the first vtable.
    const std::uintptr_t stale = a.Heap(0x200);
    a.PutV<std::uint64_t>(stale, playerVt);
    CHECK(!HasShape(a, s, stale));

    bool threw = false;
    try {
        ShapeOf(a, a.map, *t, "idEntity");  // in the tables, no RTTI
    } catch (const std::runtime_error&) {
        threw = true;
    }
    CHECK(threw);
}

void TestPaths() {
    Arena a;
    PlantTypes(a, EngineClasses());
    std::string why;
    const TypeInfo t = *TypeInfo::Find(a, a.map, why);

    const Path p = ParsePath("<idPresentablePlayer>.wantZoom");
    CHECK(p.classRoot && p.root == "idPresentablePlayer" && p.fields.size() == 1);
    CHECK_EQ(RootClass(ParsePath("game.gameIsPaused")), std::string("idGameLocal"));
    CHECK_EQ(RootClass(ParsePath("client.clip")), std::string("idClientGame"));
    for (const char* bad : {"pawn.x", "<idX.y", "game", "game.", "game..x", "<idX>", "game.a b"}) {
        bool threw = false;
        try {
            ParsePath(bad);
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        CHECK(threw);
    }

    const std::uintptr_t player = a.Heap(0x200);
    const std::uintptr_t other = a.Heap(0x40);
    a.PutV<std::uint8_t>(player + 0x160, 1);
    a.PutV<float>(player + 0x164, 0.75f);
    a.PutV<std::int32_t>(player + 0x168, 0x1FFF);
    a.PutV<std::uint8_t>(player + 0x100 + 0x20, 1);
    a.PutV<std::uint64_t>(player + 0x150, other);
    a.PutV<std::uint8_t>(other + 0x20, 0);

    const auto read = [&](const char* text) { return Read(a, Bind(ParsePath(text), t), player); };
    CHECK(read("<idPresentablePlayer>.wantZoom") == 1.0);
    CHECK(read("<idPresentablePlayer>.zoomScale") == 0.75);
    CHECK(read("<idPresentablePlayer>.controlledEntity") == 0x1FFF);
    CHECK(read("<idPresentablePlayer>.hands.isZooming") == 1.0);          // embedded
    CHECK(read("<idPresentablePlayer>.otherHands.isZooming") == 0.0);     // through a pointer
    CHECK(read("<idPresentablePlayer>.otherHands") == 1.0);               // a set pointer is truthy
    a.PutV<std::uint64_t>(player + 0x150, 0);
    CHECK(!read("<idPresentablePlayer>.otherHands.isZooming").has_value());  // a null link does not read
    CHECK(!Read(a, Bind(ParsePath("<idPresentablePlayer>.wantZoom"), t), 0).has_value());
    // One-bit bools: the second bool of the run is the byte's second bit.
    const BoundPath photo = Bind(ParsePath("<idPresentablePlayer>.photoMode"), t);
    CHECK(photo.leaf == BoundPath::Leaf::Bit && photo.leafOffset == 0x1FC && photo.leafMask == 0x02);
    a.PutV<std::uint8_t>(player + 0x1FC, 0x02);
    CHECK(read("<idPresentablePlayer>.photoMode") == 1.0);
    CHECK(read("<idPresentablePlayer>.zoomedIn") == 0.0);
    a.PutV<std::uint8_t>(player + 0x1FC, 0x01);
    CHECK(read("<idPresentablePlayer>.photoMode") == 0.0);
    CHECK(read("<idPresentablePlayer>.zoomedIn") == 1.0);
    // Found in the base class, where nothing places it.
    bool unplaced = false;
    try {
        Bind(ParsePath("<idPresentablePlayer>.inMenu"), t);
    } catch (const std::runtime_error& e) {
        unplaced = std::string(e.what()).find("idPresentable.inMenu is a bitfield bool") != std::string::npos;
    }
    CHECK(unplaced);

    // Object paths: an embedded object's address, a pointer's target.
    const std::uintptr_t cross = a.Heap(0x100);
    a.PutV<std::uint64_t>(player + 0x1E0, cross);
    const BoundPath origin = BindObject(ParsePath("<idPresentablePlayer>.firstPersonViewOrigin"), t, "idVec3");
    CHECK(origin.leaf == BoundPath::Leaf::Object && origin.leafOffset == 0x1F0 && origin.steps.empty());
    CHECK(Address(a, origin, player) == std::optional<std::uintptr_t>(player + 0x1F0));
    const BoundPath crossHair = BindObject(ParsePath("<idPresentablePlayer>.crossHair"), t, "idSWFSpriteInstance");
    CHECK(Address(a, crossHair, player) == std::optional<std::uintptr_t>(cross));
    const std::uintptr_t idView = a.Heap(0x3200);
    a.PutV<std::uint64_t>(player + 0x1E8, idView);
    const BoundPath gameview = BindObject(ParsePath("<idPresentablePlayer>.view.gameview"), t, "renderView_t");
    CHECK(Address(a, gameview, player) == std::optional<std::uintptr_t>(idView + 0x20));
    a.PutV<std::uint64_t>(player + 0x1E0, 0);
    CHECK(!Address(a, crossHair, player).has_value());  // a null pointer has no object
    for (const auto& [text, type] : std::vector<std::pair<const char*, const char*>>{
             {"<idPresentablePlayer>.firstPersonViewOrigin", "idMat3"}, {"<idPresentablePlayer>.wantZoom", "idVec3"},
             {"<idPresentablePlayer>.spare", "idHands"}}) {
        bool threw = false;
        try {
            BindObject(ParsePath(text), t, type);
        } catch (const std::runtime_error&) {
            threw = true;
        }
        CHECK(threw);
    }
    bool threwLogic = false;
    try {
        Address(a, Bind(ParsePath("<idPresentablePlayer>.wantZoom"), t), player);
    } catch (const std::logic_error&) {
        threwLogic = true;
    }
    CHECK(threwLogic);

    for (const char* bad : {"<idPresentablePlayer>.nope", "<idNope>.x", "<idPresentablePlayer>.spare",
                            "<idPresentablePlayer>.wantZoom.x", "game.playerEntities"}) {
        bool threw = false;
        try {
            Bind(ParsePath(bad), t);
        } catch (const std::runtime_error&) {
            threw = true;
        }
        CHECK(threw);
    }
}

// Void's Scaleform crosshair element: its update either places the crosshair
// over a world point and clears the latch, or centres it and sets the latch.
void TestElementReticle() {
    Arena a;
    PlantTypes(a, EngineClasses());
    std::vector<std::uint8_t> ret{0xC3};
    const std::uintptr_t plain = a.Function(ret);
    const std::uintptr_t place = a.Function(ret);
    const std::uintptr_t centre = a.Function(ret);
    // call target; mov byte [rsi + 0x94], value
    const auto callThenLatch = [&](std::vector<std::uint8_t>& b, std::uintptr_t at, std::uintptr_t target, std::uint8_t value) {
        Call(b, at, target);
        b.insert(b.end(), {0xC6, 0x86, 0x94, 0x00, 0x00, 0x00, value});  // mov byte ptr [rsi + 0x94], value
    };
    std::vector<std::uint8_t> decoy;
    const std::uintptr_t decoyAt = a.NextFunction();
    callThenLatch(decoy, decoyAt, place, 0);
    decoy.push_back(0xC3);
    a.Function(decoy);
    std::vector<std::uint8_t> update;
    const std::uintptr_t updateAt = a.NextFunction();
    callThenLatch(update, updateAt, centre, 1);
    callThenLatch(update, updateAt, place, 0);
    update.push_back(0xC3);
    a.Function(update);

    const std::uintptr_t vtable = PlantRtti(a, "arkHUDElementCrosshair", plain);
    a.PutV<std::uint64_t>(vtable + 8, decoyAt);
    a.PutV<std::uint64_t>(vtable + 16, updateAt);
    const ElementReticle found = FindElementReticle(a, a.map, a, "arkHUDElementCrosshair");
    CHECK(found.update == updateAt && found.place == place && found.latch == 0x94);
    CHECK(FindElementReticle(a, a.map, a, "arkHUDElementNothing").update == 0);
}

// Void's markers: idView's matrix rebuild has a getter and two projections as
// callers. The marker world-to-screen is the one wrapper of a projection with a
// single caller; the screen-to-world wraps the getter; the origin/axis
// accessor is the marker functions' callee that copies the view out.
// Where a point lands on a screen `w` by `h` through a lens of half-angle
// tangents `tanX` and `tanY` from the id Tech view (eye, axis); a direction
// when `direction` is set. False behind the eye.
struct Lens {
    double tanX, tanY;
    int w, h;
};

bool Pixel(const double p[3], bool direction, const idt::Vec3& eye, const Mat3& axis, const Lens& lens, double& x, double& y) {
    const double d[3] = {direction ? p[0] : p[0] - eye.x, direction ? p[1] : p[1] - eye.y, direction ? p[2] : p[2] - eye.z};
    const auto along = [&](int row) { return d[0] * axis.Row(row)[0] + d[1] * axis.Row(row)[1] + d[2] * axis.Row(row)[2]; };
    const double ahead = along(0), left = along(1), up = along(2);
    if (!(ahead > 0)) return false;
    x = lens.w * 0.5 * (1.0 - left / ahead / lens.tanX);
    y = lens.h * 0.5 * (1.0 - up / ahead / lens.tanY);
    return true;
}

// The gun Wolfenstein draws at its own FOV stays pointed at the shot under a
// head turn and a lean, at 16:9, 21:9 and 32:9 (owner, 2026-12-06: "when I look
// right the gun travels left slightly, so isn't pointed at the reticle"). The
// world is drawn at fov_y from g_fov 80 on a 16:9 reference, widened across by
// the screen's shape (idView::CalcFOV); the gun at fov_y times its fovScale with
// the viewport's shape across, as the model MVP builder makes it. Where the
// gun's barrel points (its vanishing point) must be where the world puts the
// clean aim, and its barrel must lie along the clean aim's line on screen,
// which runs through the crosshair; the gun left where the game put it (what
// was drawn before) misses by many pixels.
void TestHeldGunOnTheAim() {
    constexpr double kCmPerUnit = 2.54;
    const double fovY = 2.0 * std::atan(std::tan(40.0 * kRadPerDeg) / (16.0 / 9.0)) / kRadPerDeg;
    const idt::Vec3 cleanOrg{-5712.0f, 3296.0f, 223.2f};
    const uht::Rot cleanRot{-8.0, 37.0, 0.0};
    const Mat3 cleanAxis = RotToAxis(cleanRot);
    struct Head {
        uht::Rot turn;
        uht::Vec3 leanCm;  // in the clean view's frame: ahead, right, up
    };
    const Head heads[] = {{{0, 15, 0}, {0, 0, 0}}, {{0, -25, 0}, {0, 0, 0}}, {{10, 12, 4}, {0, 0, 0}},
                          {{-6, 20, -3}, {2, 6, 3}}, {{0, 0, 0}, {0, 10, 0}}};
    const int screens[][2] = {{1920, 1080}, {2560, 1080}, {5120, 1440}};
    // The hip at g_fov 100 (80/100 x (1 - 0.1465 x 20/40)), a narrower and a wider scale.
    const double scales[] = {0.74140, 0.85, 1.2};
    // The gun: its root ahead, right and down of the clean eye, its barrel along the clean aim, in units.
    const double rootAhead = 12, rootRight = 5, rootDown = 6;
    float model[16] = {};
    for (int i = 0; i < 3; ++i) {
        const double root = cleanOrg.x * (i == 0) + cleanOrg.y * (i == 1) + cleanOrg.z * (i == 2) + rootAhead * cleanAxis.Row(0)[i] -
                            rootRight * cleanAxis.Row(1)[i] - rootDown * cleanAxis.Row(2)[i];
        for (int j = 0; j < 3; ++j) model[i * 4 + j] = cleanAxis.Row(j)[i];
        model[i * 4 + 3] = static_cast<float>(root);
    }
    model[15] = 1.0f;
    const auto place = [](const float m[16], double along, double out[3]) {
        for (int i = 0; i < 3; ++i) out[i] = m[i * 4] * along + m[i * 4 + 3];
    };
    double worst = 0, unturnedWorst = 0;
    for (const auto& screen : screens) {
        const double aspect = static_cast<double>(screen[0]) / screen[1];
        const double tanY = std::tan(0.5 * fovY * kRadPerDeg);
        const Lens world{tanY * aspect, tanY, screen[0], screen[1]};
        for (const double scale : scales) {
            const double gunTanY = std::tan(0.5 * fovY * scale * kRadPerDeg);
            const Lens gun{gunTanY * aspect, gunTanY, screen[0], screen[1]};
            const double ratio = weapon::FovRatio(fovY, scale, false);
            CHECK(std::fabs(ratio - gunTanY / tanY) < 1e-12);
            for (const Head& head : heads) {
                const Mat3 drawnAxis = RotToAxis({cleanRot.pitch + head.turn.pitch, cleanRot.yaw + head.turn.yaw, cleanRot.roll + head.turn.roll});
                idt::Vec3 drawnOrg = cleanOrg;
                const double lean[3] = {head.leanCm.x / kCmPerUnit, head.leanCm.y / kCmPerUnit, head.leanCm.z / kCmPerUnit};
                drawnOrg.x += static_cast<float>(lean[0] * cleanAxis.m[0] - lean[1] * cleanAxis.m[3] + lean[2] * cleanAxis.m[6]);
                drawnOrg.y += static_cast<float>(lean[0] * cleanAxis.m[1] - lean[1] * cleanAxis.m[4] + lean[2] * cleanAxis.m[7]);
                drawnOrg.z += static_cast<float>(lean[0] * cleanAxis.m[2] - lean[1] * cleanAxis.m[5] + lean[2] * cleanAxis.m[8]);

                const std::optional<weapon::Move> move = weapon::GunMove(cleanOrg, cleanAxis, drawnOrg, drawnAxis, ratio, kCmPerUnit);
                CHECK(move.has_value());
                if (!move) continue;
                float moved[16];
                weapon::MoveModel(*move, model, moved);

                // Where the world puts the clean aim far off, and the crosshair on a wall 7 m down it.
                const double aim[3] = {cleanAxis.m[0], cleanAxis.m[1], cleanAxis.m[2]};
                const double hit[3] = {cleanOrg.x + aim[0] * 700 / kCmPerUnit, cleanOrg.y + aim[1] * 700 / kCmPerUnit,
                                       cleanOrg.z + aim[2] * 700 / kCmPerUnit};
                double vx = 0, vy = 0, rx = 0, ry = 0;
                CHECK(Pixel(aim, true, drawnOrg, drawnAxis, world, vx, vy) && Pixel(hit, false, drawnOrg, drawnAxis, world, rx, ry));
                const auto barrelPoints = [&](const float m[16], double& gx, double& gy, double pts[3][2]) {
                    const double dir[3] = {m[0], m[4], m[8]};
                    bool ok = Pixel(dir, true, drawnOrg, drawnAxis, gun, gx, gy);
                    const double depths[3] = {0, 20, 60};
                    for (int k = 0; k < 3; ++k) {
                        double p[3];
                        place(m, depths[k], p);
                        ok = ok && Pixel(p, false, drawnOrg, drawnAxis, gun, pts[k][0], pts[k][1]);
                    }
                    return ok;
                };
                double gx = 0, gy = 0, pts[3][2] = {};
                CHECK(barrelPoints(moved, gx, gy, pts));
                // The barrel points where the world puts the aim.
                worst = std::max(worst, std::hypot(gx - vx, gy - vy));
                // What the gun holds on the clean aim, drawn, lies on the
                // world's picture of the aim, the line through the crosshair:
                // the lean's parallax is the world's.
                for (const double depth : {10.0, 40.0, 120.0}) {
                    double q[3], m[3], qx = 0, qy = 0;
                    for (int i = 0; i < 3; ++i) q[i] = (i == 0 ? cleanOrg.x : i == 1 ? cleanOrg.y : cleanOrg.z) + aim[i] * depth;
                    for (int i = 0; i < 3; ++i) m[i] = move->r[i * 3] * q[0] + move->r[i * 3 + 1] * q[1] + move->r[i * 3 + 2] * q[2] + move->t[i];
                    CHECK(Pixel(m, false, drawnOrg, drawnAxis, gun, qx, qy));
                    const double ex = rx - vx, ey = ry - vy, length = std::hypot(ex, ey);
                    const double off = length < 1.0 ? std::hypot(qx - vx, qy - vy) : std::fabs(ex * (qy - vy) - ey * (qx - vx)) / length;
                    worst = std::max(worst, off);
                }
                double ux = 0, uy = 0, upts[3][2] = {};
                if (barrelPoints(model, ux, uy, upts) && (head.turn.yaw != 0 || head.turn.pitch != 0))
                    unturnedWorst = std::max(unturnedWorst, std::hypot(ux - vx, uy - vy));
            }
        }
    }
    CHECK(worst < 0.5);
    // Left where the game put it, the gun points tens of pixels off the aim.
    CHECK(unturnedWorst > 50);
    std::printf("  gun on the aim within %.3f px; left unturned, %.0f px off\n", worst, unturnedWorst);

    // At the world's own FOV and with no head on the view, nothing moves.
    const std::optional<weapon::Move> none = weapon::GunMove(cleanOrg, cleanAxis, cleanOrg, cleanAxis, 1.0, kCmPerUnit);
    CHECK(none.has_value());
    if (none) {
        float same[16];
        weapon::MoveModel(*none, model, same);
        for (int i = 0; i < 16; ++i) CHECK(std::fabs(same[i] - model[i]) < 1e-3f * (1.0f + std::fabs(model[i])));
    }
    // An aim behind the drawn view gives no move.
    CHECK(!weapon::GunMove(cleanOrg, cleanAxis, cleanOrg, RotToAxis({cleanRot.pitch, cleanRot.yaw + 180, 0}), 0.8, kCmPerUnit));
    // A fovScale of 1 is the world's width; radians and degrees agree.
    CHECK(std::fabs(weapon::FovRatio(50, 1.0, false) - 1.0) < 1e-12);
    CHECK(std::fabs(weapon::FovRatio(50 * kRadPerDeg, 0.8, true) - weapon::FovRatio(50, 0.8, false)) < 1e-12);
}

void TestMarkerProjection() {
    Arena a;
    constexpr std::uint32_t kMatrix = 0x3EB0, kOrigin = 0xA8, kAxis = 0xCC;
    std::vector<std::uint8_t> rebuild{0x39, 0x81, 0xF0, 0x3E, 0x00, 0x00, 0xC3};  // cmp [rcx + 0x3EF0], eax
    const std::uintptr_t rebuildAt = a.Function(rebuild);
    const auto callThen = [&](std::uintptr_t target, std::vector<std::uint8_t> tail) {
        std::vector<std::uint8_t> b;
        const std::uintptr_t at = a.NextFunction();
        Call(b, at, target);
        b.insert(b.end(), tail.begin(), tail.end());
        b.push_back(0xC3);
        return a.Function(b);
    };
    const std::uintptr_t getter = callThen(rebuildAt, {0x0F, 0x10, 0x83, 0xB0, 0x3E, 0x00, 0x00});      // movups xmm0, [rbx + 0x3EB0]
    callThen(rebuildAt, {0xF3, 0x0F, 0x10, 0x83, 0xB0, 0x3E, 0x00, 0x00});                             // movss reads one float: no getter
    const std::uintptr_t project = callThen(rebuildAt, {0xF3, 0x0F, 0x59, 0x87, 0xB0, 0x3E, 0x00, 0x00});  // mulss xmm0, [rdi + 0x3EB0]
    const std::uintptr_t crosshairProject = callThen(rebuildAt, {0xF3, 0x0F, 0x59, 0x87, 0xB0, 0x3E, 0x00, 0x00});  // mulss xmm0, [rdi + 0x3EB0]
    const std::uintptr_t worldToScreen = callThen(project, {});
    const std::uintptr_t screenToWorld = callThen(getter, {});
    callThen(crosshairProject, {});
    callThen(crosshairProject, {});
    const std::vector<std::uint8_t> copy{0x8B, 0x81, 0xA8, 0x00, 0x00, 0x00,  // mov eax, [rcx + 0xA8]
                                         0x89, 0x02,                          // mov [rdx], eax
                                         0x8B, 0x81, 0xCC, 0x00, 0x00, 0x00,  // mov eax, [rcx + 0xCC]
                                         0x41, 0x89, 0x00,                    // mov [r8], eax
                                         0xC3};                               // ret
    const std::uintptr_t accessor = a.Function(copy);
    const std::uintptr_t elsewhere = a.Function(copy);

    // A marker function reads the view, asks a helper of its own whether the
    // marker is in front, projects and unprojects; another only projects; the
    // rest of the game reads the view and unprojects too.
    std::vector<std::uint8_t> inFront;
    const std::uintptr_t inFrontAt = a.NextFunction();
    Call(inFront, inFrontAt, accessor);
    const std::uintptr_t helperReads = inFrontAt + inFront.size();
    inFront.push_back(0xC3);
    a.Function(inFront);
    // A helper the game shares reads the view too: its calls keep the game's.
    std::vector<std::uint8_t> shared;
    const std::uintptr_t sharedAt = a.NextFunction();
    Call(shared, sharedAt, accessor);
    shared.push_back(0xC3);
    a.Function(shared);
    callThen(sharedAt, {});
    std::vector<std::uint8_t> marker;
    const std::uintptr_t markerAt = a.NextFunction();
    Call(marker, markerAt, inFrontAt);
    Call(marker, markerAt, sharedAt);
    Call(marker, markerAt, accessor);
    const std::uintptr_t readsView = markerAt + marker.size();
    Call(marker, markerAt, worldToScreen);
    Call(marker, markerAt, screenToWorld);
    const std::uintptr_t unprojects = markerAt + marker.size();
    marker.push_back(0xC3);
    a.Function(marker);
    callThen(worldToScreen, {});
    std::vector<std::uint8_t> game;
    const std::uintptr_t gameAt = a.NextFunction();
    Call(game, gameAt, accessor);
    Call(game, gameAt, elsewhere);
    Call(game, gameAt, screenToWorld);
    game.push_back(0xC3);
    a.Function(game);

    const MarkerProjection found = FindMarkerProjection(a, a.map, a, rebuildAt, kMatrix, kOrigin, kAxis);
    CHECK_EQ(found.worldToScreen, worldToScreen);
    CHECK_EQ(found.screenToWorld, screenToWorld);
    CHECK_EQ(found.originAxis, accessor);
    CHECK(found.markerReturns == (std::vector<std::uintptr_t>{helperReads, readsView, unprojects}));
    CHECK_EQ(FindMarkerProjection(a, a.map, a, rebuildAt, 0x9999, kOrigin, kAxis).worldToScreen, std::uintptr_t{0});
    CHECK_EQ(FindMarkerProjection(a, a.map, a, rebuildAt, kMatrix, 0x10, kAxis).worldToScreen, std::uintptr_t{0});

    // A second getter leaves it ambiguous.
    callThen(rebuildAt, {0x0F, 0x10, 0x83, 0xB0, 0x3E, 0x00, 0x00});  // movups xmm0, [rbx + 0x3EB0]
    CHECK_EQ(FindMarkerProjection(a, a.map, a, rebuildAt, kMatrix, kOrigin, kAxis).worldToScreen, std::uintptr_t{0});
}

// A state the type tables list only by its class, held somewhere in the
// manager embedded in idGameLocal, as Void keeps its game-logic states.
void TestHeldPaths() {
    Arena a;
    PlantTypes(a, EngineClasses());
    std::string why;
    const TypeInfo t = *TypeInfo::Find(a, a.map, why);
    std::vector<std::uint8_t> ret{0xC3};
    const std::uintptr_t method = a.Function(ret);
    const std::uintptr_t pauseVt = PlantRtti(a, "arkGameLogicStatePause", method);
    const std::uintptr_t inGameVt = PlantRtti(a, "arkGameLogicStateInGame", method);

    const std::uintptr_t game = a.Heap(0x200);
    const std::uintptr_t manager = game + 0x100;
    const std::uintptr_t pause = a.Heap(0x50), inGame = a.Heap(0x50), other = a.Heap(0x50);
    a.PutV<std::uint64_t>(pause, pauseVt);
    a.PutV<std::uint64_t>(inGame, inGameVt);
    a.PutV<std::uint8_t>(inGame + 0x40, 1);
    a.PutV<std::uint64_t>(manager + 0x08, other);  // a pointer to something else
    a.PutV<std::uint64_t>(manager + 0x18, inGame);
    a.PutV<std::uint64_t>(manager + 0x30, pause);

    BoundPath paused = Bind(ParsePath("game.m_gameLogic.<arkGameLogicStatePause>.m_isStateActive"), t);
    bool threwLogic = false;
    try {
        Read(a, paused, game);
    } catch (const std::logic_error&) {
        threwLogic = true;
    }
    CHECK(threwLogic);  // no vtable until FindVtables
    FindVtables(paused, a, a.map);
    BoundPath playing = Bind(ParsePath("game.m_gameLogic.<arkGameLogicStateInGame>.m_isStateActive"), t);
    FindVtables(playing, a, a.map);
    CHECK(Read(a, paused, game) == 0.0);
    CHECK(Read(a, playing, game) == 1.0);
    a.PutV<std::uint8_t>(pause + 0x40, 1);
    CHECK(Read(a, paused, game) == 1.0);

    // The state moves to another slot: found again there.
    a.PutV<std::uint64_t>(manager + 0x30, 0);
    a.PutV<std::uint64_t>(manager + 0x38, pause);
    CHECK(Read(a, paused, game) == 1.0);
    // Gone from the manager: the path does not read.
    a.PutV<std::uint64_t>(manager + 0x38, 0);
    CHECK(!Read(a, paused, game).has_value());
    // A pointer just past the manager is not in it.
    a.PutV<std::uint64_t>(manager + 0x40, pause);
    CHECK(!Read(a, paused, game).has_value());

    for (const char* bad : {"game.m_gameLogic.<arkGameLogicStatePause>", "game.m_gameLogic.<arkNope>.m_isStateActive",
                            "game.m_gameLogic.<arkGameLogicStatePause>.nope"}) {
        bool threw = false;
        try {
            Bind(ParsePath(bad), t);
        } catch (const std::runtime_error&) {
            threw = true;
        }
        CHECK(threw);
    }
    // In the tables, but no RTTI to know it by.
    BoundPath noRtti = Bind(ParsePath("game.m_gameLogic.<arkGameLogicState>.m_isStateActive"), t);
    bool threw = false;
    try {
        FindVtables(noRtti, a, a.map);
    } catch (const std::runtime_error&) {
        threw = true;
    }
    CHECK(threw);
    for (const char* bad : {"game.<>.x", "game.<a b>.x", "game.<x.y"}) {
        bool threwParse = false;
        try {
            ParsePath(bad);
        } catch (const std::invalid_argument&) {
            threwParse = true;
        }
        CHECK(threwParse);
    }
}

bool Throws(const std::string& text) {
    try {
        ip::Parse(text, "test");
    } catch (const std::runtime_error&) {
        return true;
    }
    return false;
}

// The hold a profile's gates put on the pose, from what their paths read.
void TestGateHold() {
    std::map<std::string, std::optional<double>> values;
    const PathReader read = [&values](const BoundPath& b) { return values.at(b.path.text); };
    const auto bound = [](const std::string& text) {
        BoundPath b;
        b.path = ParsePath(text);
        return b;
    };
    const auto gate = [&](Gate::Kind kind, const std::string& text, double value, const std::string& reason) {
        BoundGate b;
        b.gate.kind = kind;
        b.gate.path = ParsePath(text);
        b.gate.value = value;
        b.gate.reason = reason;
        b.path = bound(text);
        return b;
    };

    struct Case {
        Gate::Kind kind;
        double value, read;
        bool holds;
    };
    const Case cases[] = {
        {Gate::Kind::WhileTrue, 0, 1, true},      {Gate::Kind::WhileTrue, 0, 0, false},
        {Gate::Kind::WhileFalse, 0, 0, true},     {Gate::Kind::WhileFalse, 0, 2, false},
        {Gate::Kind::WhileEquals, 3, 3, true},    {Gate::Kind::WhileEquals, 3, 4, false},
        {Gate::Kind::UnlessEquals, 3, 4, true},   {Gate::Kind::UnlessEquals, 3, 3, false},
        {Gate::Kind::WhileAbove, 3, 3.5, true},   {Gate::Kind::WhileAbove, 3, 3, false},
        {Gate::Kind::WhileBelow, 3, 2.5, true},   {Gate::Kind::WhileBelow, 3, 3, false},
        {Gate::Kind::Class, 0, 1, false},         {Gate::Kind::ViewNear, 0, 1, false},
    };
    for (const Case& c : cases) {
        values = {{"game.a", c.read}};
        CHECK_EQ(GateHold({gate(c.kind, "game.a", c.value, "held")}, read), std::string(c.holds ? "held" : ""));
    }

    // An unreadable path holds by default and names itself; pass lets it through.
    values = {{"game.a", std::nullopt}};
    BoundGate unreadable = gate(Gate::Kind::WhileTrue, "game.a", 0, "a menu");
    CHECK_EQ(GateHold({unreadable}, read), std::string("a menu (game.a does not read)"));
    unreadable.gate.unreadable = Gate::Unreadable::Pass;
    CHECK_EQ(GateHold({unreadable}, read), std::string());

    // The first gate that holds gives the reason.
    values = {{"game.a", 1}, {"game.b", 1}};
    CHECK_EQ(GateHold({gate(Gate::Kind::WhileFalse, "game.a", 0, "first"), gate(Gate::Kind::WhileTrue, "game.b", 0, "second"),
                       gate(Gate::Kind::WhileTrue, "game.a", 0, "third")},
                      read),
             std::string("second"));
    CHECK_EQ(GateHold({}, read), std::string());

    // unless: aside while every one reads truthy, an unreadable one false.
    BoundGate g = gate(Gate::Kind::WhileTrue, "game.a", 0, "held");
    g.unless = {bound("game.u"), bound("game.v")};
    values = {{"game.a", 1}, {"game.u", 1}, {"game.v", 1}};
    CHECK_EQ(GateHold({g}, read), std::string());
    values["game.v"] = 0;
    CHECK_EQ(GateHold({g}, read), std::string("held"));
    values["game.v"] = std::nullopt;
    CHECK_EQ(GateHold({g}, read), std::string("held"));
    // unless_any: aside while any one does.
    g.unless.clear();
    g.unlessAny = {bound("game.u"), bound("game.v")};
    values = {{"game.a", 1}, {"game.u", 0}, {"game.v", 1}};
    CHECK_EQ(GateHold({g}, read), std::string());
    values["game.v"] = std::nullopt;
    CHECK_EQ(GateHold({g}, read), std::string("held"));
    // Both: every unless, or any unless_any.
    g.unless = {bound("game.w")};
    values = {{"game.a", 1}, {"game.u", 0}, {"game.v", 0}, {"game.w", 1}};
    CHECK_EQ(GateHold({g}, read), std::string());
    values["game.w"] = 0;
    values["game.u"] = 2;
    CHECK_EQ(GateHold({g}, read), std::string());
    values["game.u"] = 0;
    CHECK_EQ(GateHold({g}, read), std::string("held"));

    // A cutscene gate holds while CutsceneTracking is off, its default.
    BoundGate cutscene = gate(Gate::Kind::WhileTrue, "game.a", 0, "a cutscene");
    cutscene.gate.cutscene = true;
    values = {{"game.a", 1}};
    CHECK_EQ(GateHold({cutscene}, read), std::string("a cutscene"));
}

void TestProfiles() {
    int parsed = 0;
    for (const auto& entry : ShippedProfiles(UHT_PROFILES_DIR)) {
        if (entry.path().extension() != ".toml") continue;
        std::ifstream in(entry.path(), std::ios::binary);
        std::stringstream text;
        text << in.rdbuf();
        bool ok = true;
        try {
            const ip::Profile p = ip::Parse(text.str(), entry.path().filename().string());
            ok = !p.exes.empty() && !p.name.empty();
        } catch (const std::exception& e) {
            std::printf("  %s\n", e.what());
            ok = false;
        }
        CHECK(ok);
        ++parsed;
    }
    CHECK(parsed > 0 || ShippedProfileDirs(UHT_PROFILES_DIR).empty());

    CHECK(Throws("schema = 1\n[lacks]\nhead = \"\"\n"));
    CHECK(Throws("schema = 1\n[lacks]\ncrosshair = \"x\"\n"));
    const ip::Profile none = ip::Load(std::filesystem::path(UHT_PROFILES_DIR).wstring(), L"NoSuchGame.exe");
    CHECK(none.source.rfind("engine defaults", 0) == 0 && none.collision.enabled && !none.collision.mask);

    const std::string head = "schema = 1\n[game]\nname = \"x\"\nengine = \"idtech5\"\nexe = \"x.exe\"\n";
    CHECK(!Throws(head));
    CHECK(!Throws(head + "[gates]\nlevel = false\npaused = false\n[view]\nunits_per_metre = 1.0\n"));
    CHECK(!Throws(head + "[[gate]]\nkind = \"while_true\"\npath = \"game.gameIsPaused\"\nunless = [\"<idX>.y\"]\n"));
    CHECK(Throws(head + "[gates]\ncursor = true\n"));                                  // not an id Tech gate
    CHECK(Throws(head + "[[gate]]\nkind = \"class\"\npath = \"<idX>.y\"\nforbid = [\"z\"]\n"));
    CHECK(Throws(head + "[[gate]]\nkind = \"while_true\"\npath = \"pawn.x\"\n"));     // not an id Tech root
    CHECK(Throws(head + "[[follow]]\ncomponent = \"<idX>.light\"\n"));                // no follow yet
    CHECK(Throws(head + "[collision]\nmask = 0\n"));
    CHECK(!Throws(head + "[reticle]\nelement = \"arkHUDElementCrosshair\"\nmask = 0x800\n"));
    CHECK(Throws(head + "[reticle]\nelement = \"arkHUDElementCrosshair\"\n"));                       // no mask
    CHECK(Throws(head + "[reticle]\nelement = \"x\"\nsprite = \"<idX>.y\"\nmask = 1\n"));      // element stands alone
    CHECK(Throws(head + "[collision]\nchannel = 2\n"));                               // an Unreal key
    CHECK(Throws(head + "[view]\nunits_per_metre = 0\n"));
    CHECK(Throws("schema = 1\n[game]\nengine = \"unreal\"\n"));
}

void TheWolfensteinProfileReads() {
    const ip::Profile wolf = ip::Load(std::filesystem::path(UHT_PROFILES_DIR).wstring(), L"WolfNewOrder_x64.exe");
    CHECK(wolf.ads && wolf.ads->aiming.size() == 1 && wolf.ads->aiming[0].root == "idPresentablePlayer");
    CHECK(wolf.collision.mask == std::optional<std::uint32_t>(0x802085));
    CHECK(std::fabs(wolf.collision.radiusCm - 12.7) < 1e-9 && wolf.levelGate && wolf.pausedGate);
    CHECK(std::fabs(wolf.unitsPerMetre - 39.3701) < 1e-9);
    CHECK(wolf.reticle && wolf.reticle->mask == 0x802085 && wolf.reticle->follow.size() == 2 &&
          wolf.reticle->view.text == "<idPresentablePlayer>.view.gameview");
    CHECK(wolf.rig && wolf.rig->function == "player_camera_game" && wolf.rig->onlyWhile && wolf.rig->onlyWhileEquals == 8191);
    CHECK(wolf.lacksHead && wolf.lacksLight && wolf.lacksHead->find("hands") != std::string::npos);
    CHECK(wolf.gates.size() == 1 && wolf.gates[0].path.text == "<idPlayer>.controlledCameraEntity" &&
          wolf.gates[0].kind == uht::profile::BasicGate<uht::idt::Path>::Kind::UnlessEquals && wolf.gates[0].value == 8191);
}

}  // namespace

int main() {
    uht::test::Run("TestFrame", [] { TestFrame(); });
    uht::test::Run("TestImageScan", [] { TestImageScan(); });
    uht::test::Run("TestTypeInfo", [] { TestTypeInfo(); });
    uht::test::Run("TestVoidTypeInfo", [] { TestVoidTypeInfo(); });
    uht::test::Run("TestTech6TypeInfo", [] { TestTech6TypeInfo(); });
    uht::test::Run("TestTech7TypeInfo", [] { TestTech7TypeInfo(); });
    uht::test::Run("TestWideFieldTypeInfo", [] { TestWideFieldTypeInfo(); });
    uht::test::Run("TestTech8TypeInfo", [] { TestTech8TypeInfo(); });
    uht::test::Run("TestTypeInfoPlaces", [] { TestTypeInfoPlaces(); });
    uht::test::Run("TestTypeInfoStride", [] { TestTypeInfoStride(); });
    uht::test::Run("TestDiscovery", [] { TestDiscovery(); });
    uht::test::Run("TestDiscoveryRefusals", [] { TestDiscoveryRefusals(); });
    uht::test::Run("TestListLayout", [] { TestListLayout(); });
    uht::test::Run("TestVoidDiscovery", [] { TestVoidDiscovery(); });
    uht::test::Run("TestShape", [] { TestShape(); });
    uht::test::Run("TestPaths", [] { TestPaths(); });
    uht::test::Run("TestHeldPaths", [] { TestHeldPaths(); });
    uht::test::Run("TestElementReticle", [] { TestElementReticle(); });
    uht::test::Run("TestMarkerProjection", [] { TestMarkerProjection(); });
    uht::test::Run("TestHeldGunOnTheAim", [] { TestHeldGunOnTheAim(); });
    uht::test::Run("TestGateHold", [] { TestGateHold(); });
    uht::test::Run("TestProfiles", [] { TestProfiles(); });
    uht::test::Run("TheWolfensteinProfileReads", [] { TheWolfensteinProfileReads(); });
    return uht::test::Tally();
}
