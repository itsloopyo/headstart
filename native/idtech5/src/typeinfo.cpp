// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "typeinfo.h"

#include <algorithm>
#include <cstdio>
#include <set>
#include <utility>
#include <vector>

#include "image_scan.h"
#include <cameraunlock/memory/word_scan.h>

namespace uht::idt {
namespace {

constexpr std::uint64_t kOpaqueSize = 0xFFFFFFFF;
constexpr std::uint64_t kMaxSize = 0x4000000;
constexpr std::size_t kMaxFields = 8192;
constexpr std::size_t kMaxName = 1024;

bool Printable(const std::string& s) {
    for (char c : s)
        if (c <= 0x20 || c >= 0x7f) return false;
    return !s.empty();
}

bool InRanges(const std::vector<cameraunlock::memory::Range>& ranges, std::uintptr_t at) {
    for (const cameraunlock::memory::Range& r : ranges)
        if (at >= r.begin && at < r.end) return true;
    return false;
}

// Where a record keeps its field table. id Tech 5 has a zero at +0x20 and
// the table at +0x28; id Tech 6 (DOOM 2016, DOOMx64.exe) a zero at +0x18, the
// table at +0x20 and a zero at +0x28. An image is read in one layout or the
// other, the one its seed record (which has fields) is found in, so a slot of
// the other layout's shape is never taken for a record.
struct Layout {
    std::uintptr_t table;
    std::uintptr_t zeros[2];
    std::uintptr_t pointer = 0;  // where a word is never zero; 0 for none
    std::uintptr_t size = 0x10;  // the class's size
};
constexpr Layout kTech5{0x28, {0x20, 0x20}};
constexpr Layout kTech6{0x20, {0x18, 0x28}};
// Indiana Jones and the Great Circle (TheGreatCircle.exe, Game Pass build
// 0x6a16be24): id Tech 6's layout with a pointer at +0x28 where DOOM has a
// zero (idLogicUISystemController_CrosshairRelic's record at RVA 0x35120a8,
// idClass's, idEntity's, idVec3's and idLogicUIElement's all have one), its
// records in constant data. Read only where no other layout found a seed.
constexpr Layout kTech7{0x20, {0x18, 0x18}, 0x28};
// DOOM: The Dark Ages (DOOMTheDarkAges.exe, Xbox app build 1.12.62.0): 0x40
// bytes in writable data, the size a slot later at +0x18 (+0x10 holds another
// word, never a believable size), a zero at +0x20, the table at +0x28 and a
// pointer at +0x30 (renderView_t's record at RVA 0x90a9610, idRenderView's at
// 0x90a9718, idPlayer's at 0x90b2988), its field entries 0x58 apart.
constexpr Layout kTech8{0x28, {0x20, 0x20}, 0x30, 0x18};

// Text a type or field name can be: printable, spaces allowed (template
// types are spelled out with them).
bool Text(const std::string& s) {
    for (char c : s)
        if (c < 0x20 || c >= 0x7f) return false;
    return !s.empty();
}

// Whether a record sits at `r`, whose size word has already passed: the
// layout's zeros, a field table in one of `tables` or none, a superclass
// string (empty counts) and a printable name. The strings are the module's
// own literals in Wolfenstein and DOOM and heap copies in Void.
//
// A template instance's record is named as its fields' types are, with
// spaces ("idList < swfDisplayEntry_t , TAG_SWF , false >"), and keeps a
// pointer (its template arguments' table) in every slot a plain record keeps
// zero. Measured on idList records: DOOM Eternal's at RVA 0x3bc9b60 (+0x18
// and +0x28), The New Order's at 0x1570cc8 (+0x20), Wolfenstein II's at
// 0x2588cd0 (+0x20), The Dark Ages's at 0x873a038 (+0x20) and Indiana Jones's
// at 0x3053178 (+0x18).
bool IsRecord(const cameraunlock::memory::Memory& mem, const std::vector<const std::vector<cameraunlock::memory::Range>*>& tables, std::uintptr_t r, const Layout& layout) {
    std::size_t pointers = 0;
    for (std::uintptr_t z : layout.zeros) {
        std::uint64_t slot = 1;
        if (!mem.Get(r + z, slot)) return false;
        if (slot == 0) continue;
        std::uint8_t first = 0;
        if (slot > UINTPTR_MAX || !mem.Get(static_cast<std::uintptr_t>(slot), first)) return false;
        ++pointers;
    }
    const bool templated = pointers != 0;
    if (templated && pointers != sizeof layout.zeros / sizeof layout.zeros[0]) return false;
    if (layout.pointer && !mem.Ptr(r + layout.pointer)) return false;
    const std::uintptr_t table = mem.Ptr(r + layout.table);
    if (table) {
        bool in = false;
        for (const std::vector<cameraunlock::memory::Range>* t : tables) in = in || InRanges(*t, table);
        if (!in) return false;
    }
    const std::uintptr_t name = mem.Ptr(r);
    const std::uintptr_t super = mem.Ptr(r + 8);
    if (!name || !super) return false;
    std::uint8_t first = 0;
    if (!mem.Get(super, first)) return false;
    const std::string text = mem.Ascii(name, kMaxName);
    if (!templated) return Printable(text);
    return Text(text) && text.front() != ' ' && text.find(" <") != std::string::npos;
}

bool BelievableSize(std::uint64_t size) { return (size > 0 && size < kMaxSize) || size == kOpaqueSize; }

ClassInfo ReadRecord(const cameraunlock::memory::Memory& mem, std::uintptr_t r, const Layout& layout, std::size_t stride) {
    ClassInfo c;
    c.name = mem.Ascii(mem.Ptr(r), kMaxName);
    c.super = mem.Ascii(mem.Ptr(r + 8), kMaxName);
    c.size = mem.Or0<std::uint64_t>(r + layout.size);
    const std::uintptr_t table = mem.Ptr(r + layout.table);
    if (!table) return c;
    for (std::size_t i = 0; i < kMaxFields; ++i) {
        const std::uintptr_t e = table + i * stride;
        Field f;
        f.type = mem.Ascii(mem.Ptr(e), kMaxName);
        f.name = mem.Ascii(mem.Ptr(e + 0x10), kMaxName);
        if (f.type.empty() || f.name.empty()) break;
        f.declarator = mem.Ascii(mem.Ptr(e + 8), kMaxName);
        f.offset = mem.Or0<std::int32_t>(e + 0x18);
        f.size = mem.Or0<std::int32_t>(e + 0x1C);
        c.fields.push_back(std::move(f));
    }
    return c;
}

// How far apart a table's field entries are: 0x48 in Wolfenstein: The New
// Order, Void and DOOM, 0x50 in Wolfenstein II, 0x58 in DOOM: The Dark Ages.
// The one where the next three entries all name a type and a field, read off
// the seed record's table, which has more than three fields in every build.
std::size_t FieldStride(const cameraunlock::memory::Memory& mem, std::uintptr_t table) {
    for (std::size_t stride : {TypeInfo::kFieldSize, TypeInfo::kFieldSizeWide, TypeInfo::kFieldSizeWider}) {
        bool named = true;
        for (std::size_t i = 1; i <= 3 && named; ++i) {
            const std::uintptr_t e = table + i * stride;
            named = Text(mem.Ascii(mem.Ptr(e), kMaxName)) && Text(mem.Ascii(mem.Ptr(e + 0x10), kMaxName));
        }
        if (named) return stride;
    }
    return 0;
}

}  // namespace

int Field::Pointers() const {
    int n = 0;
    for (char c : declarator) n += c == '*';
    return n;
}

std::optional<TypeInfo> TypeInfo::Find(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, std::string& why, const std::vector<std::string>& seeds) {
    // Wolfenstein keeps its records in one array, 0x38 apart; Void (Dishonored
    // 2) in many, 0x40 apart, filled by each file's static initialisers. Every
    // record-shaped slot in writable data is taken, the size word first as
    // the cheap test. The id Tech 5 layout is tried first, then id Tech 6's.
    // Wolfenstein II (NewColossus_x64vk.exe) keeps its records, in the id
    // Tech 5 layout, in constant data instead; that is read when writable
    // data holds no seed in either layout. Indiana Jones's layout is tried
    // next, in both, and DOOM: The Dark Ages's last.
    // Records in writable data keep their tables there too; records in
    // constant data may keep them in either.
    struct Pass {
        const std::vector<cameraunlock::memory::Range>* records;
        std::vector<const std::vector<cameraunlock::memory::Range>*> tables;
        const Layout* layout;
    };
    const Pass passes[] = {{&map.writable, {&map.writable}, &kTech5},
                           {&map.writable, {&map.writable}, &kTech6},
                           {&map.readonly, {&map.readonly, &map.writable}, &kTech5},
                           {&map.readonly, {&map.readonly, &map.writable}, &kTech6},
                           {&map.writable, {&map.writable}, &kTech7},
                           {&map.readonly, {&map.readonly, &map.writable}, &kTech7},
                           {&map.writable, {&map.writable}, &kTech8}};
    std::vector<std::uintptr_t> unmeasured;
    // Each pass's records, read once. A seed is looked for in every pass
    // before the next seed is, so a later seed never changes the layout an
    // image whose first seed is found is read in.
    constexpr std::size_t kPasses = sizeof passes / sizeof passes[0];
    std::optional<std::vector<std::uintptr_t>> passRecords[kPasses];
    for (const std::string& seed : seeds) {
        for (std::size_t p = 0; p < kPasses; ++p) {
            const Pass& pass = passes[p];
            const Layout* layout = pass.layout;
            if (!passRecords[p]) {
                passRecords[p].emplace();
                cameraunlock::memory::ForEachQword(mem, *pass.records, [&](std::uintptr_t at, std::uint64_t size) {
                    if (BelievableSize(size) && IsRecord(mem, pass.tables, at - layout->size, *layout)) passRecords[p]->push_back(at - layout->size);
                });
            }
            const std::vector<std::uintptr_t>& records = *passRecords[p];
            // Every record naming the seed is tried until one's table measures.
            std::uintptr_t seedAt = 0;
            std::size_t stride = 0;
            for (std::uintptr_t r : records) {
                if (mem.Ascii(mem.Ptr(r), kMaxName) != seed || !mem.Ptr(r + layout->table)) continue;
                stride = FieldStride(mem, mem.Ptr(r + layout->table));
                if (stride) {
                    seedAt = r;
                    break;
                }
                if (std::find(unmeasured.begin(), unmeasured.end(), r) == unmeasured.end()) unmeasured.push_back(r);
            }
            if (!seedAt) continue;
            TypeInfo info;
            info.seed_ = seedAt;
            // The seed's own record first: one of its name that came before it
            // and did not measure is not the class.
            ClassInfo seedClass = ReadRecord(mem, seedAt, *layout, stride);
            info.classes_.try_emplace(seedClass.name, std::move(seedClass));
            for (std::uintptr_t r : records) {
                ClassInfo c = ReadRecord(mem, r, *layout, stride);
                // A name registered twice keeps its first record, as the engine's
                // own lookup by name would.
                info.classes_.try_emplace(c.name, std::move(c));
            }
            return info;
        }
    }
    std::string named;
    for (const std::string& seed : seeds) named += (named.empty() ? "" : " or ") + seed;
    if (unmeasured.empty()) {
        why = "no " + named + " record with a field table in the module's writable or constant data, in the id Tech 5, 6, 7 or 8 layout";
    } else {
        char at[32];
        std::snprintf(at, sizeof at, "+0x%llx", static_cast<unsigned long long>(unmeasured.front() - map.base));
        why = std::to_string(unmeasured.size()) + " " + named + " record(s), the first at " + at +
              ", whose field tables have no named entries 0x48, 0x50 or 0x58 apart";
    }
    return std::nullopt;
}

TypeInfo TypeInfo::Of(std::vector<ClassInfo> classes) {
    TypeInfo info;
    for (ClassInfo& c : classes) info.classes_.try_emplace(c.name, std::move(c));
    return info;
}

const ClassInfo* TypeInfo::Class(const std::string& name) const {
    const auto it = classes_.find(name);
    return it == classes_.end() ? nullptr : &it->second;
}

const Field* TypeInfo::FindField(const std::string& cls, const std::string& name, const ClassInfo** in) const {
    const Field* found = nullptr;
    AnyInChain(Class(cls), [&](const ClassInfo& c) {
        for (const Field& f : c.fields) {
            if (f.name != name) continue;
            if (in) *in = &c;
            found = &f;
            return true;
        }
        return false;
    });
    return found;
}

bool TypeInfo::DerivesFrom(const std::string& cls, const std::string& base) const {
    return AnyInChain(Class(cls), [&base](const ClassInfo& c) { return c.name == base; });
}

std::optional<Bit> BitfieldBool(const ClassInfo& cls, const std::string& name) {
    std::int32_t runStart = 0, bit = 0;
    // A run with no sized field before it starts where the class's own fields
    // do, which the tables do not say for a class with a base.
    bool plain = false;
    for (const Field& f : cls.fields) {
        if (f.size >= 0) {
            runStart = f.offset + f.size;
            bit = 0;
            plain = true;
            continue;
        }
        const bool oneBitBool = f.type == "bool" && f.declarator.empty() && f.size == -1;
        if (f.name == name) {
            if (!oneBitBool || !plain) return std::nullopt;
            return Bit{runStart + bit / 8, static_cast<std::uint8_t>(1u << (bit % 8))};
        }
        plain = plain && oneBitBool;
        ++bit;
    }
    return std::nullopt;
}

std::optional<ListLayout> ListLayoutOf(const TypeInfo& types, std::string& why) {
    std::set<std::pair<std::int32_t, std::int32_t>> found;
    std::size_t records = 0;
    types.ForEach([&](const ClassInfo& c) {
        const std::size_t open = c.name.rfind("idListBase", 0) == 0 ? 10 : c.name.rfind("idList", 0) == 0 ? 6 : 0;
        if (!open || c.name.find('<') == std::string::npos || c.name.find_first_not_of(' ', open) != c.name.find('<')) return;
        const Field* list = nullptr;
        const Field* num = nullptr;
        for (const Field& f : c.fields) {
            if (f.name == "list" && f.Pointers() == 1) list = &f;
            if (f.name == "num" && f.type == "int" && f.declarator.empty() && f.size == 4) num = &f;
        }
        if (!list || !num) return;
        ++records;
        found.insert({list->offset, num->offset});
    });
    if (found.size() != 1) {
        why = std::to_string(records) + " idList records in the type tables give " + std::to_string(found.size()) +
              " places for the storage and count, not one";
        return std::nullopt;
    }
    return ListLayout{found.begin()->first, found.begin()->second};
}

}  // namespace uht::idt
