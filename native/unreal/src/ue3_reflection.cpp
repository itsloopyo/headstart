// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "ue3_reflection.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <tuple>

#include <cameraunlock/memory/word_scan.h>

namespace uht::ue3 {
namespace {

// Hard-coded by every UE3 build in this order (UnNames.h), from index 0.
constexpr const char* kIntrinsic[] = {"None", "ByteProperty", "IntProperty", "BoolProperty", "FloatProperty",
                                      "ObjectProperty"};
constexpr int kIntrinsicCount = sizeof(kIntrinsic) / sizeof(kIntrinsic[0]);
constexpr std::size_t kMaxName = 1024;
constexpr int kMaxChain = 4096;
constexpr int kMaxSuper = 64;
// A pointer in the game, which is this DLL's own width. A TArray is {data,
// count, max}, so its count follows one pointer in.
constexpr std::int32_t kPtr = sizeof(std::uintptr_t);

// Heap and image pointers. UE3 builds that pack their classes to 4 bytes keep
// static objects on 4-byte boundaries, so 8-byte alignment is not asked for.
bool Plausible(std::uintptr_t v) {
    return v >= 0x10000 && static_cast<std::uint64_t>(v) < 0x7FFFFFFFFFFFull && (v & 3) == 0;
}

std::string Hex(std::int32_t v) {
    char text[16];
    std::snprintf(text, sizeof(text), "0x%x", static_cast<unsigned>(v));
    return text;
}

std::string Lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// a == b as Lower(a) == Lower(b) has them.
bool SameLower(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i)
        if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i]))) return false;
    return true;
}

// How a name entry says whether its text is UTF-16: a flag in bit 0 of its
// index word, or not at all (every name in one encoding).
constexpr std::int32_t kAllNarrow = -1, kAllWide = -2;

std::string EntryText(const cameraunlock::memory::Memory& mem, std::uintptr_t entry, std::int32_t textAt, std::int32_t indexAt) {
    bool wide = indexAt == kAllWide;
    if (indexAt >= 0) wide = (mem.Or0<std::uint32_t>(entry + indexAt) & 1) != 0;
    std::string out;
    if (!wide) return mem.Ascii(entry + textAt, kMaxName);
    for (std::size_t i = 0; i < kMaxName; ++i) {
        std::uint16_t c = 0;
        if (!mem.Get(entry + textAt + i * 2, c)) return {};
        if (c == 0) return out;
        if (c < 0x20 || c > 0x7e) return {};
        out.push_back(static_cast<char>(c));
    }
    return {};
}

// Each entry of the name pool at `pool`, `size` bytes long, from byte `from`:
// fn(offset, text). Returns the offset it stopped at: `size`, or the first
// entry that does not read as a name (where a pool still being filled ends).
template <class Fn>
std::int32_t WalkPool(const cameraunlock::memory::Memory& mem, std::uintptr_t pool, std::int32_t size, std::int32_t from, Fn&& fn) {
    constexpr std::int32_t kChunk = 0x10000, kPage = 0x1000;
    std::vector<char> buffer(kChunk);
    std::int32_t at = from;
    while (at < size) {
        // As much of the next chunk as reads, page by page where the whole does not.
        const std::int32_t want = std::min(kChunk, size - at);
        std::int32_t have = mem.Read(pool + at, buffer.data(), static_cast<std::size_t>(want)) ? want : 0;
        if (!have) {
            for (;;) {
                const std::uintptr_t here = pool + at + have;
                const auto step = static_cast<std::int32_t>(
                    std::min<std::uintptr_t>(want - have, kPage - (here & (kPage - 1))));
                if (!step || !mem.Read(here, buffer.data() + have, static_cast<std::size_t>(step))) break;
                have += step;
            }
        }
        std::int32_t i = 0;
        while (i + kNamePoolText < have) {
            std::uint32_t header = 0;
            std::memcpy(&header, buffer.data() + i, sizeof(header));
            const char* text = buffer.data() + i + kNamePoolText;
            const auto room = static_cast<std::size_t>(have - i - kNamePoolText);
            if (header & kNamePoolWide) {
                // UTF-16 text and NUL: stepped over whole, or the names after
                // it in the pool are never read.
                std::string utf8;
                std::size_t length = 0;
                bool ended = false;
                for (; (length + 1) * 2 <= room && length < kMaxName; ++length) {
                    std::uint16_t c = 0;
                    std::memcpy(&c, text + length * 2, sizeof(c));
                    if (c == 0) {
                        ended = true;
                        break;
                    }
                    if (c < 0x20 || (c >= 0xDC00 && c < 0xE000)) return at + i;
                    if (c < 0x80) {
                        utf8.push_back(static_cast<char>(c));
                    } else if (c < 0x800) {
                        utf8.push_back(static_cast<char>(0xC0 | (c >> 6)));
                        utf8.push_back(static_cast<char>(0x80 | (c & 0x3F)));
                    } else if (c < 0xD800 || c >= 0xE000) {
                        utf8.push_back(static_cast<char>(0xE0 | (c >> 12)));
                        utf8.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
                        utf8.push_back(static_cast<char>(0x80 | (c & 0x3F)));
                    } else {
                        // A character past U+FFFF, in two.
                        if ((length + 2) * 2 > room) break;
                        std::uint16_t low = 0;
                        std::memcpy(&low, text + (length + 1) * 2, sizeof(low));
                        if (low < 0xDC00 || low >= 0xE000) return at + i;
                        const std::uint32_t u = 0x10000 + ((static_cast<std::uint32_t>(c) - 0xD800) << 10) + (low - 0xDC00);
                        utf8.push_back(static_cast<char>(0xF0 | (u >> 18)));
                        utf8.push_back(static_cast<char>(0x80 | ((u >> 12) & 0x3F)));
                        utf8.push_back(static_cast<char>(0x80 | ((u >> 6) & 0x3F)));
                        utf8.push_back(static_cast<char>(0x80 | (u & 0x3F)));
                        ++length;
                    }
                }
                if (length >= kMaxName) return at + i;
                if (!ended) break;  // the entry runs on past what was read
                if (length == 0) return at + i;
                fn(at + i, utf8);
                i += kNamePoolText + static_cast<std::int32_t>((length + 1) * 2);
                continue;
            }
            const auto* nul = static_cast<const char*>(std::memchr(text, 0, room));
            if (!nul) break;  // the entry runs on past what was read
            const auto length = static_cast<std::size_t>(nul - text);
            if (length == 0 || length >= kMaxName) return at + i;
            for (std::size_t c = 0; c < length; ++c)
                if (text[c] < 0x20 || text[c] > 0x7e) return at + i;
            fn(at + i, std::string(text, length));
            i += kNamePoolText + static_cast<std::int32_t>(length) + 1;
        }
        if (i == 0) return at;
        at += i;
    }
    return at;
}

std::uintptr_t PoolBase(const cameraunlock::memory::Memory& mem, std::uintptr_t table, std::uint32_t pool) {
    return mem.Ptr(table + kPtr * pool);
}
std::int32_t PoolSize(const cameraunlock::memory::Memory& mem, std::uintptr_t table, std::uint32_t pool) {
    return mem.Or0<std::int32_t>(table + kPtr * kNamePools + 4 * pool);
}

// A names array candidate: the entries the intrinsic names should be at, and
// where in an entry the text and the index word lie.
struct NameArray {
    std::uintptr_t at = 0;
    std::int32_t text = 0, index = 0;
};

std::optional<NameArray> NamesAt(const cameraunlock::memory::Memory& mem, std::uintptr_t at, std::uintptr_t data) {
    const std::int32_t count = mem.Or0<std::int32_t>(at + kPtr), max = mem.Or0<std::int32_t>(at + kPtr + 4);
    if (count < 1000 || count > 8000000 || max < count || max > 16000000) return std::nullopt;
    std::uintptr_t entries[kIntrinsicCount];
    if (!mem.Read(data, entries, sizeof(entries))) return std::nullopt;
    // Name entries may be packed byte to byte in a pool (Spec Ops: The Line's
    // run 0x15, 0x1D, 0x1C bytes apart), so they need no alignment.
    for (const std::uintptr_t e : entries)
        if (!Plausible(e & ~std::uintptr_t{3})) return std::nullopt;
    for (std::int32_t text = 4; text <= 0x28; text += 4) {
        const bool narrow = mem.BytesEqual(entries[0] + text, "None", 5);
        const bool wide = mem.BytesEqual(entries[0] + text, "N\0o\0n\0e\0\0", 10);
        if (!narrow && !wide) continue;
        // The index word, if the build keeps one ahead of the text.
        std::int32_t index = narrow ? kAllNarrow : kAllWide;
        for (std::int32_t k = 0; k < text; k += 4) {
            bool all = true;
            for (int i = 0; i < kIntrinsicCount && all; ++i)
                all = (mem.Or0<std::uint32_t>(entries[i] + k) >> 1) == static_cast<std::uint32_t>(i);
            if (all) index = k;
            if (all) break;
        }
        bool all = true;
        for (int i = 1; i < kIntrinsicCount && all; ++i) all = EntryText(mem, entries[i], text, index) == kIntrinsic[i];
        if (all) return NameArray{at, text, index};
    }
    return std::nullopt;
}

// Every pointer in `ranges` at 4-byte steps, for fields a 4-byte packed
// 64-bit build puts off 8-byte boundaries.
template <class Fn>
void ForEachPointerBy4(const cameraunlock::memory::Memory& mem, const std::vector<cameraunlock::memory::Range>& ranges, Fn&& fn) {
    constexpr std::size_t kChunk = 0x10000;
    std::vector<std::uint8_t> buffer(kChunk + kPtr);
    for (const cameraunlock::memory::Range& range : ranges) {
        for (std::uintptr_t at = range.begin & ~std::uintptr_t{3}; at + kPtr <= range.end; at += kChunk) {
            const std::size_t want = std::min<std::size_t>(kChunk + kPtr - 4, range.end - at);
            if (!mem.Read(at, buffer.data(), want)) continue;
            for (std::size_t i = 0; i + kPtr <= want && i < kChunk; i += 4) {
                std::uintptr_t v;
                std::memcpy(&v, buffer.data() + i, kPtr);
                fn(at + i, v);
            }
        }
    }
}

class Calibrator {
public:
    Calibrator(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module) : mem_(mem), module_(module) {}

    Calibration Run() {
        Calibration out;
        if (std::string why; !FindNames(why)) return Retry(out, why);
        l_.names = names_.at;
        l_.namePools = pools_;
        l_.nameText = names_.text;
        l_.nameIndex = names_.index;
        Reflection names(mem_, l_);
        const std::int32_t classId = names.FindName("Class"), coreId = names.FindName("Core"),
                           packageId = names.FindName("Package"), objectId = names.FindName("Object");
        if (classId < 0 || coreId < 0 || packageId < 0 || objectId < 0)
            return Retry(out, "the names Class, Core, Package and Object are not all in the name array yet");
        if (std::string why; !FindClassClass(classId, why)) return Retry(out, why);
        if (std::string why; !FindOuter(coreId, packageId, why)) return Fail(out, why);
        if (std::string why; !FindObjects(why)) return Fail(out, why);
        Reflection r(mem_, l_);
        const std::uintptr_t objectClass = ClassNamed(r, objectId);
        if (!objectClass) return Retry(out, "Core.Object's class is not in the object array yet");
        if (std::string why; !FindChildren(r, objectClass, why)) return Retry(out, why);
        if (std::string why; !FindPropertyLayout(r, objectClass, why)) return Fail(out, why);
        if (std::string why; !FindStructLayout(r, objectClass, why)) return Fail(out, why);
        out.layout = l_;
        return out;
    }

private:
    static Calibration Retry(Calibration& c, const std::string& why) {
        c.why = why;
        c.retry = true;
        return c;
    }
    static Calibration Fail(Calibration& c, const std::string& why) {
        c.why = why;
        return c;
    }

    bool FindNames(std::string& why) {
        std::vector<NameArray> found;
        cameraunlock::memory::ForEachPointer(mem_, module_.writable, [&](std::uintptr_t at, std::uintptr_t value) {
            if (!Plausible(value)) return;
            if (const auto n = NamesAt(mem_, at, value)) found.push_back(*n);
        });
        // Another record of the names' block can read as a longer array
        // (Arkham City's, a count of 0x5C000 over 0x124DB names). Only the
        // array's own count ends on the last name, which holds its index.
        if (found.size() > 1)
            found.erase(std::remove_if(found.begin(), found.end(), [&](const NameArray& n) { return !EndsOnLastName(n); }),
                        found.end());
        if (found.size() == 1) {
            names_ = found[0];
            return true;
        }
        if (!found.empty()) {
            why = std::to_string(found.size()) + " name arrays open with the intrinsic names None, ByteProperty, "
                                                 "IntProperty and end on their last name";
            return false;
        }
        return FindNamePools(why);
    }

    // The name pool table: its first pool opens with None and its entries end
    // exactly where its size says.
    bool FindNamePools(std::string& why) {
        std::vector<std::uintptr_t> found;
        cameraunlock::memory::ForEachPointer(mem_, module_.writable, [&](std::uintptr_t at, std::uintptr_t value) {
            if (!Plausible(value) || !mem_.BytesEqual(value + kNamePoolText, "None", 5)) return;
            const std::int32_t size = PoolSize(mem_, at, 0);
            if (size < 0x1000 || size > 0x10000000) return;
            std::int32_t names = 0;
            if (WalkPool(mem_, value, size, 0, [&](std::int32_t, const std::string&) { ++names; }) == size && names >= 1000)
                found.push_back(at);
        });
        if (found.size() != 1) {
            why = found.empty() ? "no name array opens with the intrinsic names None, ByteProperty, IntProperty, and no "
                                  "name pool opens with None"
                                : "no name array opens with the intrinsic names None, ByteProperty, IntProperty, and " +
                                      std::to_string(found.size()) + " name pools open with None";
            return false;
        }
        names_ = NameArray{found[0], kNamePoolText, kAllNarrow};
        pools_ = true;
        return true;
    }

    bool EndsOnLastName(const NameArray& n) const {
        const std::int32_t last = mem_.Or0<std::int32_t>(n.at + kPtr) - 1;
        const std::uintptr_t entry = mem_.Ptr(mem_.Ptr(n.at) + kPtr * static_cast<std::uintptr_t>(last));
        if (!Plausible(entry & ~std::uintptr_t{3})) return false;
        if (n.index >= 0) return (mem_.Or0<std::uint32_t>(entry + n.index) >> 1) == static_cast<std::uint32_t>(last);
        return !EntryText(mem_, entry, n.text, n.index).empty();
    }

    // UClass's own class object, the one object whose Class points at itself,
    // named "Class". Most builds keep it static in the image; one that
    // allocates its classes (Spec Ops: The Line) is searched through its
    // object array instead.
    bool FindClassClass(std::int32_t classId, std::string& why) {
        std::set<std::tuple<std::uintptr_t, std::int32_t, std::int32_t>> found;
        ForEachPointerBy4(mem_, module_.writable, [&](std::uintptr_t at, std::uintptr_t value) {
            if (value >= at || at - value > 0x80 || !module_.InModule(value) || (value & 3)) return;
            const auto cls = static_cast<std::int32_t>(at - value);
            for (std::int32_t name = std::max(8, cls - 0x18); name <= cls - 8; name += 4)
                if (mem_.Or0<std::int32_t>(value + name) == classId && mem_.Or0<std::int32_t>(value + name + 4) == 0)
                    found.insert({value, name, cls});
        });
        const bool inImage = !found.empty();
        if (!inImage) found = ClassClassOnHeap(classId);
        if (found.size() != 1) {
            why = std::to_string(found.size()) + " objects named Class are their own class " +
                  (inImage ? "in the image" : "in the object arrays") + ", not one";
            return false;
        }
        std::tie(classClass_, l_.name, l_.cls) = *found.begin();
        return true;
    }

    // Objects named Class that are their own class, in every array of pointers
    // to objects that each hold their own index at one offset.
    std::set<std::tuple<std::uintptr_t, std::int32_t, std::int32_t>> ClassClassOnHeap(std::int32_t classId) const {
        constexpr std::int32_t kHead = 0x80;
        std::set<std::tuple<std::uintptr_t, std::int32_t, std::int32_t>> found;
        cameraunlock::memory::ForEachPointer(mem_, module_.writable, [&](std::uintptr_t at, std::uintptr_t data) {
            if (!Plausible(data)) return;
            const std::int32_t count = mem_.Or0<std::int32_t>(at + kPtr), max = mem_.Or0<std::int32_t>(at + kPtr + 4);
            if (count < 1000 || count > 16000000 || max < count || max > 32000000) return;
            std::map<std::int32_t, int> agree;
            for (std::int32_t i = 1; i <= 40; ++i) {
                const std::uintptr_t o = mem_.Ptr(data + kPtr * static_cast<std::uintptr_t>(i));
                if (!Plausible(o)) continue;
                for (std::int32_t k = kPtr; k < kHead; k += 4)
                    if (mem_.Or0<std::int32_t>(o + k) == i) {
                        ++agree[k];
                        break;
                    }
            }
            if (std::none_of(agree.begin(), agree.end(), [](const auto& a) { return a.second >= 30; })) return;
            std::vector<std::uintptr_t> objects(static_cast<std::size_t>(count));
            if (!mem_.Read(data, objects.data(), objects.size() * sizeof(std::uintptr_t))) return;
            std::uint8_t head[kHead];
            for (const std::uintptr_t o : objects) {
                if (!Plausible(o) || !mem_.Read(o, head, sizeof head)) continue;
                for (std::int32_t cls = kPtr + 8; cls + kPtr <= kHead; cls += 4) {
                    std::uintptr_t self;
                    std::memcpy(&self, head + cls, sizeof self);
                    if (self != o) continue;
                    for (std::int32_t name = std::max(kPtr, cls - 0x18); name <= cls - 8; name += 4) {
                        std::int32_t id, number;
                        std::memcpy(&id, head + name, 4);
                        std::memcpy(&number, head + name + 4, 4);
                        if (id == classId && number == 0) found.insert({o, name, cls});
                    }
                }
            }
        });
        return found;
    }

    // Class's outer is the package Core, whose own outer is null.
    bool FindOuter(std::int32_t coreId, std::int32_t packageId, std::string& why) {
        std::vector<std::int32_t> found;
        for (std::int32_t k = 8; k < 0x80; k += 4) {
            if (k == l_.name || k == l_.name + 4 || k == l_.cls) continue;
            const std::uintptr_t p = mem_.Ptr(classClass_ + k);
            if (!Plausible(p) || mem_.Or0<std::int32_t>(p + l_.name) != coreId) continue;
            const std::uintptr_t pc = mem_.Ptr(p + l_.cls);
            if (Plausible(pc) && mem_.Or0<std::int32_t>(pc + l_.name) == packageId && mem_.Ptr(p + k) == 0) {
                found.push_back(k);
                core_ = p;
            }
        }
        if (found.size() != 1) {
            why = "the Class class's outer, the package Core, is found at " + std::to_string(found.size()) + " offsets, not one";
            return false;
        }
        l_.outer = found[0];
        return true;
    }

    // The object array holds Class and Core at the slots their index words name.
    bool FindObjects(std::string& why) {
        std::set<std::pair<std::uintptr_t, std::int32_t>> found;
        cameraunlock::memory::ForEachPointer(mem_, module_.writable, [&](std::uintptr_t at, std::uintptr_t data) {
            if (!Plausible(data)) return;
            const std::int32_t count = mem_.Or0<std::int32_t>(at + kPtr), max = mem_.Or0<std::int32_t>(at + kPtr + 4);
            if (count < 1000 || count > 16000000 || max < count || max > 32000000) return;
            for (std::int32_t k = kPtr; k < 0x80; k += 4) {
                if (k == l_.name || k == l_.name + 4 || k == l_.cls || k == l_.outer || k == l_.outer + 4) continue;
                const std::int32_t i = mem_.Or0<std::int32_t>(classClass_ + k), j = mem_.Or0<std::int32_t>(core_ + k);
                if (i < 0 || j < 0 || i >= count || j >= count || i == j) continue;
                if (mem_.Ptr(data + kPtr * static_cast<std::uintptr_t>(i)) == classClass_ &&
                    mem_.Ptr(data + kPtr * static_cast<std::uintptr_t>(j)) == core_)
                    found.insert({at, k});
            }
        });
        if (found.size() != 1) {
            why = std::to_string(found.size()) + " object arrays hold Class and Core at their index words, not one";
            return false;
        }
        std::tie(l_.objects, l_.objectIndex) = *found.begin();
        return true;
    }

    std::uintptr_t ClassNamed(const Reflection& r, std::int32_t nameId) const {
        const std::int32_t count = r.ObjectCount();
        for (std::int32_t i = 0; i < count; ++i) {
            const std::uintptr_t o = r.Object(i);
            if (o && mem_.Or0<std::int32_t>(o + l_.name) == nameId && mem_.Or0<std::int32_t>(o + l_.name + 4) == 0 &&
                r.Class(o) == classClass_ && r.Outer(o) == core_)
                return o;
        }
        return 0;
    }

    // Core.Object's children, linked by UField::Next, name its Outer, Name and
    // Class properties and the struct Vector it declares. The property link
    // chain names the properties too, but never a struct.
    bool FindChildren(const Reflection& r, std::uintptr_t objectClass, std::string& why) {
        const std::int32_t want[] = {r.FindName("Outer"), r.FindName("Name"), r.FindName("Class"), r.FindName("Vector")};
        std::vector<std::pair<std::int32_t, std::int32_t>> found;
        for (std::int32_t children = l_.cls + kPtr; children < l_.cls + 0x90; children += 4)
            for (std::int32_t next = l_.cls + kPtr; next < l_.cls + 0x40; next += 4) {
                if (next == children) continue;
                std::uintptr_t f = mem_.Ptr(objectClass + children);
                if (!Plausible(f)) break;
                bool seen[4] = {};
                bool owned = true;
                for (int n = 0; f && n < kMaxChain && owned; ++n, f = mem_.Ptr(f + next)) {
                    if (!Plausible(f) || r.Outer(f) != objectClass) owned = false;
                    const std::int32_t id = mem_.Or0<std::int32_t>(f + l_.name);
                    for (int w = 0; w < 4; ++w) seen[w] = seen[w] || id == want[w];
                }
                if (owned && seen[0] && seen[1] && seen[2] && seen[3]) found.push_back({children, next});
            }
        if (found.size() != 1) {
            why = found.empty() ? "Core.Object's script properties are not linked yet"
                                : std::to_string(found.size()) + " child and next offsets both walk Core.Object's children";
            return false;
        }
        std::tie(l_.children, l_.next) = found[0];
        return true;
    }

    std::uintptr_t Child(const Reflection& r, std::uintptr_t type, const char* name) const {
        const std::int32_t id = r.FindName(name);
        std::uintptr_t f = mem_.Ptr(type + l_.children);
        for (int n = 0; f && n < kMaxChain; ++n, f = mem_.Ptr(f + l_.next))
            if (mem_.Or0<std::int32_t>(f + l_.name) == id) return f;
        return 0;
    }

    // Object.Outer, Object.Name and Object.Class say where UObject keeps them,
    // which is what was just measured.
    bool FindPropertyLayout(const Reflection& r, std::uintptr_t objectClass, std::string& why) {
        outerProp_ = Child(r, objectClass, "Outer");
        nameProp_ = Child(r, objectClass, "Name");
        classProp_ = Child(r, objectClass, "Class");
        const auto ints = [&](std::int32_t at, std::int32_t a, std::int32_t b, std::int32_t c) {
            return mem_.Or0<std::int32_t>(outerProp_ + at) == a && mem_.Or0<std::int32_t>(nameProp_ + at) == b &&
                   mem_.Or0<std::int32_t>(classProp_ + at) == c;
        };
        const auto sizes3 = [&](std::int32_t at, std::int32_t a, std::int32_t b, std::int32_t c) {
            return Size(outerProp_ + at) == a && Size(nameProp_ + at) == b && Size(classProp_ + at) == c;
        };
        std::vector<std::int32_t> offsets, sizes, dims, extras;
        for (std::int32_t k = l_.next + 4; k < l_.next + 0x90; k += 4)
            if (ints(k, l_.outer, l_.name, l_.cls)) offsets.push_back(k);
        if (offsets.empty()) {
            l_.shortSizes = true;
            for (std::int32_t k = l_.next + 4; k < l_.next + 0x90; k += 2)
                if (sizes3(k, l_.outer, l_.name, l_.cls)) offsets.push_back(k);
        }
        if (offsets.size() != 1) {
            why = "UProperty::Offset matches Object.Outer, Name and Class at " + std::to_string(offsets.size()) +
                  " places, as 32-bit or as 16-bit fields";
            return false;
        }
        l_.offset = offsets[0];
        // Outer and Class are object pointers; Name is an FName, two int32 on either width.
        if (!l_.shortSizes) {
            for (std::int32_t k = l_.next + kPtr; k < l_.offset; k += 4)
                if (ints(k, kPtr, 8, kPtr) && ints(k - 4, 1, 1, 1)) sizes.push_back(k);
            if (sizes.size() == 1) dims.push_back(sizes[0] - 4);
        } else {
            for (std::int32_t k = l_.next + 4; k < l_.offset; k += 2)
                if (sizes3(k, kPtr, 8, kPtr)) sizes.push_back(k);
            if (sizes.size() == 1)
                for (std::int32_t k = l_.next + 4; k < sizes[0]; k += 4)
                    if (ints(k, 1, 1, 1)) dims.push_back(k);
        }
        if (sizes.size() != 1 || dims.size() != 1) {
            why = "UProperty::ArrayDim and ElementSize read 1 and the pointer, FName and pointer sizes for Object.Outer, "
                  "Name and Class at " +
                  std::to_string(dims.size()) + " and " + std::to_string(sizes.size()) + " places";
            return false;
        }
        l_.elementSize = sizes[0];
        l_.arrayDim = dims[0];
        const std::uintptr_t objectClassOf = objectClass;
        for (std::int32_t k = (l_.offset + 4) & ~3; k < l_.offset + 0x80; k += 4)
            if (mem_.Ptr(outerProp_ + k) == objectClassOf && mem_.Ptr(classProp_ + k) == classClass_) extras.push_back(k);
        if (extras.size() != 1) {
            why = "UObjectProperty::PropertyClass names Object for Object.Outer and Class for Object.Class at " +
                  std::to_string(extras.size()) + " places";
            return false;
        }
        l_.propertyExtra = extras[0];
        return true;
    }

    // Class extends State, which extends Struct, which extends Field, and
    // UField ends with Next, so Field's size is Next's end.
    bool FindStructLayout(const Reflection& r, std::uintptr_t objectClass, std::string& why) {
        const std::int32_t stateId = r.FindName("State"), structId = r.FindName("Struct"), fieldId = r.FindName("Field");
        std::vector<std::int32_t> supers;
        // Older builds (Spec Ops: The Line) keep SuperField in UField, ahead of Next.
        for (std::int32_t k = l_.cls + kPtr; k < l_.children + 0x40; k += 4) {
            if (k == l_.next || k == l_.children) continue;
            const std::uintptr_t state = mem_.Ptr(classClass_ + k);
            if (!Plausible(state) || mem_.Or0<std::int32_t>(state + l_.name) != stateId) continue;
            const std::uintptr_t strct = mem_.Ptr(state + k);
            if (!Plausible(strct) || mem_.Or0<std::int32_t>(strct + l_.name) != structId) continue;
            const std::uintptr_t field = mem_.Ptr(strct + k);
            if (Plausible(field) && mem_.Or0<std::int32_t>(field + l_.name) == fieldId && mem_.Ptr(field + k) == objectClass) {
                supers.push_back(k);
                fieldClass_ = field;
            }
        }
        if (supers.size() != 1) {
            why = "UStruct::SuperField leads Class to State, Struct, Field and Object at " + std::to_string(supers.size()) + " places";
            return false;
        }
        l_.super = supers[0];
        std::int32_t objectEnd = 0;
        std::uintptr_t f = mem_.Ptr(objectClass + l_.children);
        for (int n = 0; f && n < kMaxChain; ++n, f = mem_.Ptr(f + l_.next)) {
            const std::string type = r.ClassName(f);
            if (type.size() < 8 || type.compare(type.size() - 8, 8, "Property") != 0) continue;
            objectEnd = std::max(objectEnd, Size(f + l_.offset) + Size(f + l_.elementSize) * mem_.Or0<std::int32_t>(f + l_.arrayDim));
        }
        // PropertiesSize is read at the width ElementSize and Offset have and,
        // where none matches at 32 bits, as a 16-bit half sharing its word
        // (Aliens: Colonial Marines, whose Object reads 0x0400003C there).
        std::vector<std::int32_t> sizes;
        std::string seen;
        const auto measure = [&](bool half) {
            const auto size = [&](std::uintptr_t at) { return half ? mem_.Or0<std::uint16_t>(at) : Size(at); };
            for (std::int32_t k = l_.next + 4; k < l_.children + 0x60; k += half ? 2 : 4) {
                if ((k >= l_.children && k < l_.children + kPtr) || (k >= l_.super && k < l_.super + kPtr)) continue;
                const std::int32_t fieldSize = size(fieldClass_ + k), objectSize = size(objectClass + k);
                if (fieldSize == l_.next + kPtr && objectSize >= objectEnd && objectSize <= objectEnd + 16) sizes.push_back(k);
                if (fieldSize == l_.next + kPtr || (objectSize >= objectEnd && objectSize <= objectEnd + 0x100))
                    seen += " +" + Hex(k) + " Field " + Hex(fieldSize) + " Object " + Hex(objectSize) + ";";
            }
        };
        measure(l_.shortSizes);
        if (sizes.empty() && !l_.shortSizes) {
            measure(true);
            l_.shortPropertiesSize = !sizes.empty();
        }
        if (sizes.size() != 1) {
            why = "UStruct::PropertiesSize gives Field its size and Object room for its properties at " +
                  std::to_string(sizes.size()) + " places, as 32-bit or as 16-bit fields (Field ends at " +
                  Hex(l_.next + kPtr) + ", Object's script properties at " + Hex(objectEnd) + "; near:" + seen + ")";
            return false;
        }
        l_.propertiesSize = sizes[0];
        return true;
    }

    std::int32_t Size(std::uintptr_t at) const {
        return l_.shortSizes ? mem_.Or0<std::uint16_t>(at) : mem_.Or0<std::int32_t>(at);
    }

    const cameraunlock::memory::Memory& mem_;
    const cameraunlock::memory::ModuleMap& module_;
    Layout l_;
    NameArray names_;
    bool pools_ = false;
    std::uintptr_t classClass_ = 0, core_ = 0, fieldClass_ = 0;
    std::uintptr_t outerProp_ = 0, nameProp_ = 0, classProp_ = 0;
};

}  // namespace

Calibration Calibrate(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module) { return Calibrator(mem, module).Run(); }

std::string Reflection::NameOf(std::int32_t index) const {
    if (const auto it = nameText_.find(index); it != nameText_.end()) return it->second;
    if (l_.namePools) {
        // Only an index that starts an entry is a name, so it is looked up in
        // what the walk of the pools has read rather than read in place.
        IndexNames();
        const auto it = nameText_.find(index);
        return it == nameText_.end() ? std::string{} : it->second;
    }
    const std::uintptr_t data = mem_.Ptr(l_.names);
    const std::int32_t count = mem_.Or0<std::int32_t>(l_.names + kPtr);
    if (index < 0 || index >= count) return {};
    const std::uintptr_t entry = mem_.Ptr(data + kPtr * static_cast<std::uintptr_t>(index));
    if (!entry) return {};
    std::string text = EntryText(mem_, entry, l_.nameText, l_.nameIndex);
    if (!text.empty()) nameText_.emplace(index, text);
    return text;
}

void Reflection::IndexNames() const {
    if (l_.namePools) {
        // Pools fill in order. The last one in use is still being filled, its
        // size its capacity: the walk stops where its names end and goes on
        // from there next time, after a look at the first character of the
        // next name (two bytes for a UTF-16 one, whose low byte can be 0). A
        // pool with a later one in use is full, whatever is left at its end.
        for (; poolIndexed_ < kNamePools; ++poolIndexed_, poolOffsetIndexed_ = 0) {
            const auto pool = static_cast<std::uint32_t>(poolIndexed_);
            const std::uintptr_t base = PoolBase(mem_, l_.names, pool);
            if (!base) return;
            const std::int32_t size = PoolSize(mem_, l_.names, pool);
            const std::uintptr_t next = base + static_cast<std::uintptr_t>(poolOffsetIndexed_);
            const bool wide = (mem_.Or0<std::uint32_t>(next) & kNamePoolWide) != 0;
            if (poolOffsetIndexed_ < size && (wide ? mem_.Or0<std::uint16_t>(next + kNamePoolText)
                                                   : mem_.Or0<std::uint8_t>(next + kNamePoolText)))
                poolOffsetIndexed_ =
                    WalkPool(mem_, base, size, poolOffsetIndexed_, [&](std::int32_t offset, const std::string& text) {
                        const auto id =
                            static_cast<std::int32_t>((pool << kNamePoolShift) | static_cast<std::uint32_t>(offset));
                        nameIds_.emplace(Lower(text), id);
                        nameText_.emplace(id, text);
                    });
            if (pool + 1 == static_cast<std::uint32_t>(kNamePools) || !PoolBase(mem_, l_.names, pool + 1)) return;
        }
        return;
    }
    const std::uintptr_t data = mem_.Ptr(l_.names);
    const std::int32_t count = mem_.Or0<std::int32_t>(l_.names + kPtr);
    for (; namesIndexed_ < count; ++namesIndexed_) {
        const std::uintptr_t entry = mem_.Ptr(data + kPtr * static_cast<std::uintptr_t>(namesIndexed_));
        if (!entry) continue;
        const std::string text = EntryText(mem_, entry, l_.nameText, l_.nameIndex);
        if (!text.empty()) nameIds_.emplace(Lower(text), namesIndexed_);
    }
}

std::int32_t Reflection::FindName(const std::string& name) const {
    const std::string key = Lower(name);
    if (const auto it = nameIds_.find(key); it != nameIds_.end()) return it->second;
    IndexNames();
    const auto it = nameIds_.find(key);
    return it == nameIds_.end() ? -1 : it->second;
}

std::string Reflection::Name(std::uintptr_t obj) const {
    std::string name = NameOf(mem_.Or0<std::int32_t>(obj + l_.name));
    const std::int32_t number = mem_.Or0<std::int32_t>(obj + l_.name + 4);
    if (number > 0) name += "_" + std::to_string(number - 1);
    return name;
}

bool Reflection::NameIs(std::uintptr_t obj, std::string_view want) const {
    // A numbered name is spelt with "_<number - 1>" after it, so it is made whole.
    if (mem_.Or0<std::int32_t>(obj + l_.name + 4) > 0) return SameLower(Name(obj), want);
    const std::int32_t index = mem_.Or0<std::int32_t>(obj + l_.name);
    if (const auto it = nameText_.find(index); it != nameText_.end()) return SameLower(it->second, want);
    return SameLower(NameOf(index), want);
}

bool Reflection::IsA(std::uintptr_t obj, std::string_view className) const {
    std::uintptr_t c = Class(obj);
    for (int depth = 0; c && depth < kMaxSuper; ++depth, c = Super(c))
        if (NameIs(c, className)) return true;
    return false;
}

std::uintptr_t Reflection::Object(std::int32_t index) const {
    return mem_.Ptr(mem_.Ptr(l_.objects) + kPtr * static_cast<std::uintptr_t>(index));
}

std::optional<Property> Reflection::FindProperty(std::uintptr_t type, const std::string& name) const {
    // Kept while the type is the one at its address: a map's classes go with the map.
    const std::int32_t index = mem_.Or0<std::int32_t>(type + l_.objectIndex);
    auto it = props_.find(type);
    if (it != props_.end() && (it->second.first != index || Object(index) != type)) {
        props_.erase(it);
        it = props_.end();
    }
    if (it == props_.end()) {
        std::vector<std::pair<std::string, Property>> all;
        std::uintptr_t s = type;
        for (int depth = 0; s && depth < kMaxSuper; ++depth, s = Super(s)) {
            std::uintptr_t f = mem_.Ptr(s + l_.children);
            for (int n = 0; f && n < kMaxChain; ++n, f = mem_.Ptr(f + l_.next)) {
                const std::string kind = ClassName(f);
                if (kind.size() < 8 || kind.compare(kind.size() - 8, 8, "Property") != 0) continue;
                all.push_back({Lower(Name(f)), Property{f, kind, Size(f + l_.offset), Size(f + l_.elementSize),
                                                        mem_.Or0<std::int32_t>(f + l_.arrayDim)}});
            }
        }
        it = props_.emplace(type, std::make_pair(index, std::move(all))).first;
    }
    for (const auto& [n, p] : it->second.second)
        if (SameLower(n, name)) return p;
    return std::nullopt;
}

std::uintptr_t Reflection::FindFunction(std::uintptr_t cls, const std::string& name) const {
    const std::string key = Lower(name);
    std::uintptr_t s = cls;
    for (int depth = 0; s && depth < kMaxSuper; ++depth, s = Super(s)) {
        std::uintptr_t f = mem_.Ptr(s + l_.children);
        for (int n = 0; f && n < kMaxChain; ++n, f = mem_.Ptr(f + l_.next))
            if (ClassName(f) == "Function" && Lower(Name(f)) == key) return f;
    }
    return 0;
}

void Reflection::CoreSizes(std::string_view base, std::string_view derived, std::int32_t& from, std::int32_t& to) const {
    // Core's intrinsic classes, whose PropertiesSize is the size of their C++ object.
    std::uintptr_t baseClass = 0, derivedClass = 0;
    for (std::int32_t i = 0; i < ObjectCount() && !(baseClass && derivedClass); ++i) {
        const std::uintptr_t o = Object(i);
        if (!o || ClassName(o) != "Class") continue;
        const std::string name = Name(o);
        if (name == base && Name(Outer(o)) == "Core") baseClass = o;
        if (name == derived && Name(Outer(o)) == "Core") derivedClass = o;
    }
    from = baseClass ? PropertiesSize(baseClass) : 0;
    to = derivedClass ? PropertiesSize(derivedClass) : 0;
}

bool Reflection::FunctionFields(std::int32_t& from, std::int32_t& to) const {
    if (functionFrom_ < 0) CoreSizes("Struct", "Function", functionFrom_, functionTo_);
    from = functionFrom_;
    to = functionTo_;
    return from > 0 && to > from && to - from <= 0x100;
}

std::optional<std::uint8_t> Reflection::EnumValue(const Property& p, std::string_view entry, std::string& why) const {
    if (p.type != "ByteProperty") {
        why = Name(p.at) + " is a " + p.type + ", not a byte with an enum";
        return std::nullopt;
    }
    const std::uintptr_t e = Extra(p);
    if (!e || ClassName(e) != "Enum") {
        why = Name(p.at) + " is a byte declared with no enum";
        return std::nullopt;
    }
    // UEnum's own fields lie between the C++ sizes of UField and UEnum; its
    // names are the one TArray<FName> there.
    if (enumFrom_ < 0) CoreSizes("Field", "Enum", enumFrom_, enumTo_);
    if (!(enumFrom_ > 0 && enumTo_ >= enumFrom_ + kPtr + 8 && enumTo_ - enumFrom_ <= 0x40)) {
        why = "Core's Field and Enum classes leave no room for an enum's names (" + std::to_string(enumFrom_) + " to " +
              std::to_string(enumTo_) + " bytes)";
        return std::nullopt;
    }
    std::vector<std::vector<std::string>> lists;
    for (std::int32_t at = enumFrom_; at + kPtr + 8 <= enumTo_; at += 4) {
        const std::uintptr_t field = e + static_cast<std::uintptr_t>(at);
        const std::uintptr_t data = mem_.Ptr(field);
        const std::int32_t count = mem_.Or0<std::int32_t>(field + kPtr), max = mem_.Or0<std::int32_t>(field + kPtr + 4);
        if (!data || count <= 0 || count > 256 || max < count) continue;
        std::vector<std::string> names;
        for (std::int32_t k = 0; k < count; ++k) {
            const std::uintptr_t name = data + 8 * static_cast<std::uintptr_t>(k);
            std::string text = NameOf(mem_.Or0<std::int32_t>(name));
            const std::int32_t number = mem_.Or0<std::int32_t>(name + 4);
            if (text.empty() || number < 0) break;
            // A name ending in _<n> keeps n + 1 as its number, as Name spells it back.
            if (number > 0) text += "_" + std::to_string(number - 1);
            names.push_back(std::move(text));
        }
        if (static_cast<std::int32_t>(names.size()) == count) lists.push_back(std::move(names));
    }
    if (lists.size() != 1) {
        why = Name(e) + " holds " + std::to_string(lists.size()) + " lists of names, where one was looked for";
        return std::nullopt;
    }
    std::optional<std::uint8_t> value;
    for (std::size_t k = 0; k < lists[0].size(); ++k) {
        if (!SameLower(lists[0][k], entry)) continue;
        if (value) {
            why = Name(e) + " names " + std::string(entry) + " twice";
            return std::nullopt;
        }
        value = static_cast<std::uint8_t>(k);
    }
    if (!value) why = Name(e) + " has no " + std::string(entry);
    return value;
}

bool Reflection::FuncOffset(std::int32_t& at, std::string& why) const {
    if (!code_) {
        // Not cached: the code map can still come (UseCode).
        why = "the game module's code map is not known yet";
        return false;
    }
    if (funcAt_ == -1) {
        std::int32_t from = 0, to = 0;
        if (!FunctionFields(from, to)) {
            funcAt_ = -2;
            funcWhy_ = "where a UFunction keeps its code is not known in this build (Struct " + std::to_string(from) +
                       " bytes, Function " + std::to_string(to) + ")";
        } else {
            // Every function Core.Object declares has code, natives and script
            // alike (a script one runs through ProcessInternal), so the slot
            // of the UFunction's own fields that points into code for them is
            // Func. A build may have cooked natives out (null there; Arkham
            // City 40 of 274), and the flags before it can look like an
            // address for some functions: the slot taken is the one that
            // points into code for nearly all of them (nine in ten), or for
            // three quarters and null for every other, well clear of any
            // other slot.
            std::vector<std::uintptr_t> functions;
            for (std::int32_t i = 0; i < ObjectCount(); ++i) {
                const std::uintptr_t o = Object(i);
                if (!o || ClassName(o) != "Function") continue;
                const std::uintptr_t owner = Outer(o);
                if (Name(owner) == "Object" && Name(Outer(owner)) == "Core") functions.push_back(o);
            }
            std::int32_t best = -1;
            std::size_t bestCount = 0, nextCount = 0, bestNull = 0;
            for (std::int32_t off = from; off + static_cast<std::int32_t>(kPtr) <= to; off += static_cast<std::int32_t>(kPtr)) {
                std::size_t n = 0, nulls = 0;
                for (const std::uintptr_t f : functions) {
                    const std::uintptr_t v = mem_.Ptr(f + static_cast<std::uintptr_t>(off));
                    n += code_->InCode(v) ? 1 : 0;
                    nulls += v == 0 ? 1 : 0;
                }
                if (n > bestCount) {
                    nextCount = bestCount;
                    bestCount = n;
                    bestNull = nulls;
                    best = off;
                } else if (n > nextCount) {
                    nextCount = n;
                }
            }
            if (functions.size() < 3) {
                funcAt_ = -2;
                funcWhy_ = "Core.Object has " + std::to_string(functions.size()) +
                           " functions loaded, too few to tell where a UFunction keeps its code";
            } else if ((bestCount * 10 < functions.size() * 9 &&
                        (bestCount * 4 < functions.size() * 3 || bestCount + bestNull != functions.size())) ||
                       // Clear of the rest: under half of it, or under three
                       // quarters when it points into code for every one of
                       // them (Colonial Marines has a slot that looks like
                       // code for 172 of 334 in some runs and fewer in others).
                       (nextCount * 2 >= bestCount && (bestCount != functions.size() || nextCount * 4 >= bestCount * 3))) {
                funcAt_ = -2;
                funcWhy_ = "no slot of a UFunction points into code for nearly all of Core.Object's " + std::to_string(functions.size()) +
                           " functions (or three quarters, null for the rest) and clear of the other slots (under half of it, or three quarters for one that covers all; best " + std::to_string(bestCount) +
                           " in code and " + std::to_string(bestNull) + " null, next " + std::to_string(nextCount) +
                           "), so where a UFunction keeps its code is not known";
            } else {
                funcAt_ = best;
            }
        }
    }
    at = funcAt_;
    why = funcWhy_;
    return funcAt_ >= 0;
}

std::uintptr_t Reflection::FindCallable(std::uintptr_t cls, const std::string& name, std::string& why) const {
    const std::uintptr_t fn = FindFunction(cls, name);
    if (!fn) {
        why = Name(cls) + " has no function " + name;
        return 0;
    }
    std::int32_t at = 0;
    if (!FuncOffset(at, why)) {
        why += ", so " + name + " is not called";
        return 0;
    }
    if (code_->InCode(mem_.Ptr(fn + static_cast<std::uintptr_t>(at)))) return fn;
    why = Name(cls) + "." + name + " has no code in this build (cooked out), so calling it would jump to nothing";
    return 0;
}

std::uintptr_t Reflection::CodeOf(std::uintptr_t function, std::string& why) const {
    std::int32_t at = 0;
    if (!FuncOffset(at, why)) return 0;
    const std::uintptr_t code = mem_.Ptr(function + static_cast<std::uintptr_t>(at));
    if (code_->InCode(code)) return code;
    why = Name(function) + " has no code in this build";
    return 0;
}

std::optional<std::uint32_t> Reflection::BoolMask(const Property& p) const {
    const std::uint32_t mask = mem_.Or0<std::uint32_t>(p.at + l_.propertyExtra);
    if (!mask || (mask & (mask - 1))) return std::nullopt;
    return mask;
}

}  // namespace uht::ue3
