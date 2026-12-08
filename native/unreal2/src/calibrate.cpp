// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "calibrate.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <set>
#include <tuple>

namespace uht::ue2 {
namespace {

// Hard-coded from index 0 in this order (the engine's UnNames.h).
constexpr const char* kIntrinsic[] = {"None", "ByteProperty", "IntProperty", "BoolProperty", "FloatProperty", "ObjectProperty"};
constexpr int kIntrinsicCount = sizeof(kIntrinsic) / sizeof(kIntrinsic[0]);
constexpr int kMaxChain = 4096;
constexpr std::int32_t kHead = 0x80;
constexpr std::uintptr_t kArray = 12;  // TArray: {Data, Num, Max}

// BioShock's executables are large address aware, so on 64-bit Windows their
// heap runs past 2 GB.
bool Plausible(std::uintptr_t v) { return v >= 0x10000 && v < 0xFFFF0000u && (v & 3) == 0; }

// Whether the Num and Max after a TArray's Data at `at` are those of the name
// or the object array of an engine that has started; `count` takes its Num.
bool StartedArray(std::uintptr_t at, std::int32_t& count) {
    constexpr std::int32_t kLeast = 1000, kMost = 4000000, kMostRoom = 8000000;
    count = Or0<std::int32_t>(at + 4);
    const std::int32_t max = Or0<std::int32_t>(at + 8);
    return count >= kLeast && count <= kMost && max >= count && max <= kMostRoom;
}

template <class Fn>
void ForEachWord(const std::vector<Span>& spans, Fn&& fn) {
    constexpr std::size_t kChunk = 0x10000;
    std::vector<std::uint32_t> buffer(kChunk / 4);
    for (const Span& s : spans)
        for (std::uintptr_t at = s.begin & ~std::uintptr_t{3}; at + 4 <= s.end; at += kChunk) {
            const std::size_t want = std::min<std::size_t>(kChunk, (s.end - at) & ~std::size_t{3});
            if (!ReadBytes(at, buffer.data(), want)) continue;
            for (std::size_t i = 0; i < want / 4; ++i) fn(at + i * 4, static_cast<std::uintptr_t>(buffer[i]));
        }
}

std::string EntryText(std::uintptr_t entry, std::int32_t text, bool wide) {
    return wide ? Wide(entry + text, 1024) : Narrow(entry + text, 1024);
}

class Calibrator {
public:
    Calibrator(const std::vector<Span>& names, const std::vector<Span>& objects) : nameSpans_(names), objectSpans_(objects) {}

    Calibration Run() {
        Calibration out;
        if (!FindNames())
            return Retry(out, names_.empty() ? "no name array opens with the intrinsic names None, ByteProperty, IntProperty" + Exported(nameSpans_)
                                             : std::to_string(names_.size()) + " name arrays open with the intrinsic names, not one");
        Reflection names(l_);
        const std::int32_t classId = names.FindName("Class"), coreId = names.FindName("Core"),
                           packageId = names.FindName("Package"), objectId = names.FindName("Object");
        if (classId < 0 || coreId < 0 || packageId < 0 || objectId < 0)
            return Retry(out, "the names Class, Core, Package and Object are not all in the name array yet");
        if (std::string why; !FindObjectsAndClassClass(classId, why)) return Retry(out, why);
        if (std::string why; !FindOuter(coreId, packageId, why)) return Fail(out, why);
        Reflection r(l_);
        const std::uintptr_t objectClass = ClassNamed(r, objectId);
        if (!objectClass) return Retry(out, "Core.Object's class is not in the object array yet");
        if (std::string why; !FindChildren(r, objectClass, why)) return Retry(out, why);
        if (std::string why; !FindPropertyLayout(r, objectClass, why)) return Fail(out, why);
        if (std::string why; !FindSuper(r, objectClass, why)) return Fail(out, why);
        if (std::string why; !FindFlags(Reflection(l_), objectClass, why)) return Fail(out, why);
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

    // TArray<FNameEntry*> {Data, Num, Max} whose first entries hold the
    // intrinsic names as UTF-16 or ASCII at one offset.
    bool FindNames() {
        std::set<std::tuple<std::uintptr_t, std::int32_t, bool>> found;
        ForEachWord(nameSpans_, [&](std::uintptr_t at, std::uintptr_t data) {
            std::int32_t count = 0;
            if (!Plausible(data) || !StartedArray(at, count)) return;
            std::uintptr_t entries[kIntrinsicCount];
            if (!ReadBytes(data, entries, sizeof(entries))) return;
            for (const std::uintptr_t e : entries)
                if (!Plausible(e & ~std::uintptr_t{3})) return;
            for (std::int32_t text = 0; text <= 0x20; text += 4)
                for (const bool wide : {true, false}) {
                    bool all = true;
                    for (int i = 0; i < kIntrinsicCount && all; ++i) all = EntryText(entries[i], text, wide) == kIntrinsic[i];
                    if (all) found.insert({at, text, wide});
                }
        });
        for (const auto& f : found) names_.push_back(f);
        if (found.size() != 1) return false;
        std::tie(l_.names, l_.nameText, l_.wideNames) = *found.begin();
        return true;
    }

    // The object array and UClass's own class object together: the array is
    // a TArray<UObject*>, and among its first objects is the one whose Class
    // points at itself, named "Class". Stock UE2 keeps that object static in
    // Core.dll and BioShock's engine on the heap, so neither is assumed. An
    // 8-byte FName holds a number of 0 after the index; a 4-byte one is
    // followed straight by the class.
    bool FindObjectsAndClassClass(std::int32_t classId, std::string& why) {
        constexpr std::int32_t kScan = 4096;
        std::set<std::tuple<std::uintptr_t, std::uintptr_t, std::int32_t, std::int32_t, std::int32_t>> found;
        std::vector<std::uintptr_t> objects(kScan);
        ForEachWord(objectSpans_, [&](std::uintptr_t at, std::uintptr_t data) {
            std::int32_t count = 0;
            if (!Plausible(data) || !StartedArray(at, count)) return;
            const std::int32_t scan = std::min(count, kScan);
            if (!ReadBytes(data, objects.data(), scan * sizeof(std::uintptr_t))) return;
            for (std::int32_t i = 0; i < scan; ++i) {
                const std::uintptr_t o = objects[i];
                if (!Plausible(o)) continue;
                std::uint32_t head[kHead / 4];
                if (!ReadBytes(o, head, sizeof(head))) continue;
                for (std::int32_t cls = 8; cls < kHead; cls += 4) {
                    if (head[cls / 4] != o) continue;
                    for (const std::int32_t size : {4, 8}) {
                        const std::int32_t name = cls - size;
                        if (name < 4 || static_cast<std::int32_t>(head[name / 4]) != classId) continue;
                        if (size == 8 && head[name / 4 + 1] != 0) continue;
                        found.insert({at, o, name, cls, size});
                    }
                }
            }
        });
        if (found.size() != 1) {
            why = std::to_string(found.size()) + " object arrays hold an object named Class that is its own class, not one";
            return false;
        }
        std::tie(l_.objects, classClass_, l_.name, l_.cls, l_.nameSize) = *found.begin();
        return true;
    }

    // Class's outer is the package Core, whose own outer is null.
    bool FindOuter(std::int32_t coreId, std::int32_t packageId, std::string& why) {
        std::vector<std::int32_t> found;
        for (std::int32_t k = 4; k < kHead; k += 4) {
            if (k >= l_.name && k < l_.name + l_.nameSize) continue;
            if (k == l_.cls) continue;
            const std::uintptr_t p = Ptr(classClass_ + k);
            if (!Plausible(p) || Or0<std::int32_t>(p + l_.name) != coreId) continue;
            const std::uintptr_t pc = Ptr(p + l_.cls);
            if (Plausible(pc) && Or0<std::int32_t>(pc + l_.name) == packageId && Ptr(p + k) == 0) {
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

    std::uintptr_t ClassNamed(const Reflection& r, std::int32_t nameId) const {
        const std::int32_t count = r.ObjectCount();
        for (std::int32_t i = 0; i < count; ++i) {
            const std::uintptr_t o = r.Object(i);
            if (o && Or0<std::int32_t>(o + l_.name) == nameId && r.Class(o) == classClass_ && r.Outer(o) == core_) return o;
        }
        return 0;
    }

    // Core.Object's children, linked by UField::Next, name its Outer, Name and
    // Class properties and the struct Vector it declares.
    // Unreal Engine 2 also links a class's properties alone (PropertyLink and
    // the like), so the walk has to pass Object's native function IsA too.
    bool FindChildren(const Reflection& r, std::uintptr_t objectClass, std::string& why) {
        constexpr int kWant = 5;
        const std::int32_t want[kWant] = {r.FindName("Outer"), r.FindName("Name"), r.FindName("Class"), r.FindName("Vector"), r.FindName("IsA")};
        std::vector<std::pair<std::int32_t, std::int32_t>> found;
        for (std::int32_t children = l_.cls + 4; children < l_.cls + 0x90; children += 4)
            for (std::int32_t next = l_.cls + 4; next < l_.cls + 0x40; next += 4) {
                if (next == children) continue;
                std::uintptr_t f = Ptr(objectClass + children);
                if (!Plausible(f)) break;
                bool seen[kWant] = {};
                bool owned = true;
                for (int n = 0; f && n < kMaxChain && owned; ++n, f = Ptr(f + next)) {
                    if (!Plausible(f) || r.Outer(f) != objectClass) owned = false;
                    const std::int32_t id = Or0<std::int32_t>(f + l_.name);
                    for (int w = 0; w < kWant; ++w) seen[w] = seen[w] || id == want[w];
                }
                if (owned && std::all_of(std::begin(seen), std::end(seen), [](bool b) { return b; })) found.push_back({children, next});
            }
        if (found.size() != 1) {
            why = found.empty() ? "Core.Object's script properties are not linked yet"
                                : std::to_string(found.size()) + " child and next offsets all walk Core.Object's children:";
            for (const auto& [children, next] : found) {
                char pair[32];
                std::snprintf(pair, sizeof(pair), " +0x%x/+0x%x", children, next);
                why += pair;
            }
            return false;
        }
        std::tie(l_.children, l_.next) = found[0];
        return true;
    }

    std::uintptr_t Child(const Reflection& r, std::uintptr_t type, const char* name) const {
        const std::int32_t id = r.FindName(name);
        std::uintptr_t f = Ptr(type + l_.children);
        for (int n = 0; f && n < kMaxChain; ++n, f = Ptr(f + l_.next))
            if (Or0<std::int32_t>(f + l_.name) == id) return f;
        return 0;
    }

    // Object.Outer, Object.Name and Object.Class say where UObject keeps them,
    // which is what was just measured.
    bool FindPropertyLayout(const Reflection& r, std::uintptr_t objectClass, std::string& why) {
        const std::uintptr_t outer = Child(r, objectClass, "Outer"), name = Child(r, objectClass, "Name"),
                             cls = Child(r, objectClass, "Class");
        const auto ints = [&](std::int32_t at, std::int32_t a, std::int32_t b, std::int32_t c) {
            return Or0<std::int32_t>(outer + at) == a && Or0<std::int32_t>(name + at) == b && Or0<std::int32_t>(cls + at) == c;
        };
        std::vector<std::int32_t> offsets, sizes;
        for (std::int32_t k = l_.next + 4; k < l_.next + 0x90; k += 4)
            if (ints(k, l_.outer, l_.name, l_.cls)) offsets.push_back(k);
        if (offsets.size() != 1) {
            why = "UProperty::Offset matches Object.Outer, Name and Class at " + std::to_string(offsets.size()) + " places, not one";
            return false;
        }
        l_.offset = offsets[0];
        for (std::int32_t k = l_.next + 8; k < l_.offset; k += 4)
            if (ints(k, 4, l_.nameSize, 4) && ints(k - 4, 1, 1, 1)) sizes.push_back(k);
        if (sizes.size() != 1) {
            why = "UProperty::ArrayDim and ElementSize read 1 and the pointer, FName and pointer sizes for Object.Outer, "
                  "Name and Class at " + std::to_string(sizes.size()) + " places, not one";
            return false;
        }
        l_.elementSize = sizes[0];
        l_.arrayDim = sizes[0] - 4;
        std::vector<std::int32_t> extras;
        for (std::int32_t k = l_.offset + 4; k < l_.offset + 0x80; k += 4)
            if (Ptr(outer + k) == objectClass && Ptr(cls + k) == classClass_) extras.push_back(k);
        if (extras.size() != 1) {
            why = "UObjectProperty::PropertyClass names Object for Object.Outer and Class for Object.Class at " +
                  std::to_string(extras.size()) + " places, not one";
            return false;
        }
        l_.propertyExtra = extras[0];
        return true;
    }

    // Class extends State, which extends Struct, which extends Field, which extends Object.
    bool FindSuper(const Reflection& r, std::uintptr_t objectClass, std::string& why) {
        const std::int32_t stateId = r.FindName("State"), structId = r.FindName("Struct"), fieldId = r.FindName("Field");
        std::vector<std::int32_t> supers;
        for (std::int32_t k = l_.cls + 4; k < l_.children + 0x40; k += 4) {
            if (k == l_.next || k == l_.children) continue;
            const std::uintptr_t state = Ptr(classClass_ + k);
            if (!Plausible(state) || Or0<std::int32_t>(state + l_.name) != stateId) continue;
            const std::uintptr_t strct = Ptr(state + k);
            if (!Plausible(strct) || Or0<std::int32_t>(strct + l_.name) != structId) continue;
            const std::uintptr_t field = Ptr(strct + k);
            if (Plausible(field) && Or0<std::int32_t>(field + l_.name) == fieldId && Ptr(field + k) == objectClass) supers.push_back(k);
        }
        if (supers.size() != 1) {
            why = "UStruct::SuperField leads Class to State, Struct, Field and Object at " + std::to_string(supers.size()) + " places, not one";
            return false;
        }
        l_.super = supers[0];
        return true;
    }

    // Object.IsA(name ClassName) returns a bool: ClassName is a parameter and
    // ReturnValue an out return parameter, while Object.Outer is neither.
    bool FindFlags(const Reflection& r, std::uintptr_t objectClass, std::string& why) {
        const std::uintptr_t isA = r.FindFunction(objectClass, "IsA");
        const std::uintptr_t param = isA ? Child(r, isA, "ClassName") : 0, result = isA ? Child(r, isA, "ReturnValue") : 0;
        const std::uintptr_t outer = Child(r, objectClass, "Outer");
        if (!param || !result) {
            why = "Core.Object has no function IsA with parameters ClassName and ReturnValue";
            return false;
        }
        std::vector<std::int32_t> found;
        for (std::int32_t k = l_.elementSize + 4; k < l_.offset; k += 4) {
            const auto p = Or0<std::uint32_t>(param + k), q = Or0<std::uint32_t>(result + k), o = Or0<std::uint32_t>(outer + k);
            if ((p & (CPF_Parm | CPF_ReturnParm)) == CPF_Parm && (q & (CPF_Parm | CPF_OutParm | CPF_ReturnParm)) == (CPF_Parm | CPF_OutParm | CPF_ReturnParm) &&
                !(o & (CPF_Parm | CPF_OutParm | CPF_ReturnParm)))
                found.push_back(k);
        }
        if (found.size() != 1) {
            why = "UProperty::PropertyFlags marks IsA's ClassName a parameter and its ReturnValue a return value at " +
                  std::to_string(found.size()) + " places, not one";
            return false;
        }
        l_.flags = found[0];
        return true;
    }

    // What an array the engine exports holds, for when it does not pass:
    // empty for spans searched rather than given.
    static std::string Exported(const std::vector<Span>& spans) {
        if (spans.size() != 1 || spans[0].end - spans[0].begin != kArray) return {};
        const std::uintptr_t at = spans[0].begin, data = Ptr(at);
        char line[160];
        std::snprintf(line, sizeof(line), " (the exported array at 0x%x holds 0x%x, %d of %d", static_cast<unsigned>(at), static_cast<unsigned>(data),
                      Or0<std::int32_t>(at + 4), Or0<std::int32_t>(at + 8));
        std::string out = line;
        if (const std::uintptr_t first = Ptr(data)) {
            std::uint8_t bytes[0x20];
            if (ReadBytes(first, bytes, sizeof(bytes))) {
                std::snprintf(line, sizeof(line), "; its first entry 0x%x starts", static_cast<unsigned>(first));
                out += line;
                for (const std::uint8_t b : bytes) {
                    std::snprintf(line, sizeof(line), " %02x", b);
                    out += line;
                }
            }
        }
        return out + ")";
    }

    const std::vector<Span>& nameSpans_;
    const std::vector<Span>& objectSpans_;
    Layout l_;
    std::vector<std::tuple<std::uintptr_t, std::int32_t, bool>> names_;
    std::uintptr_t classClass_ = 0, core_ = 0;
};

}  // namespace

Calibration Calibrate(const std::vector<Span>& names, const std::vector<Span>& objects) { return Calibrator(names, objects).Run(); }

}  // namespace uht::ue2
