// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "ue_path.h"

#include <cctype>
#include <cstdio>
#include <cstring>
#include <stdexcept>

namespace uht::ue {
namespace {

constexpr int kMaxSuper = 64;
const std::string kReturnValue = "ReturnValue";
const std::string kAnyType;

// Hands `fn` the class and then each class it derives from, nearest first,
// until `fn` returns true.
template <class Fn>
void UpChain(const cu::Reflection& refl, std::uintptr_t cls, Fn&& fn) {
    int depth = 0;
    for (std::uintptr_t c = cls; c && depth < kMaxSuper; c = refl.Super(c), ++depth)
        if (fn(c)) return;
}

bool IsIdentifier(const std::string& s) {
    if (s.empty() || std::isdigit(static_cast<unsigned char>(s[0]))) return false;
    for (char c : s)
        if (!std::isalnum(static_cast<unsigned char>(c)) && c != '_') return false;
    return true;
}

bool IsInt(const std::string& type) {
    static const char* const kInts[] = {"ByteProperty", "Int8Property", "Int16Property", "IntProperty",
                                        "Int64Property", "UInt16Property", "UInt32Property", "UInt64Property",
                                        "EnumProperty"};
    for (const char* t : kInts)
        if (type == t) return true;
    return false;
}

bool IsPattern(const std::string& s) {
    std::size_t begin = 0, end = s.size();
    if (begin < end && s[begin] == '*') ++begin;
    if (end > begin && s[end - 1] == '*') --end;
    return IsIdentifier(s.substr(begin, end - begin));
}

bool IsObject(const std::string& type) {
    return type == "ObjectProperty" || type == "ClassProperty" || type == "ObjectPtrProperty" ||
           type == "ClassPtrProperty";
}

// A call's parameter block, which lives in this process however the game is
// read, seen through the same Memory interface so one decoder serves both.
class Block final : public cameraunlock::memory::Memory {
public:
    explicit Block(const std::vector<std::uint8_t>& bytes) : bytes_(bytes) {}
    bool Read(std::uintptr_t addr, void* out, std::size_t size) const override {
        if (addr > bytes_.size() || size > bytes_.size() - addr) return false;
        std::memcpy(out, bytes_.data() + addr, size);
        return true;
    }

private:
    const std::vector<std::uint8_t>& bytes_;
};

Path::Segment ParseSegment(const std::string& text, std::string part) {
    Path::Segment seg;
    if (part.size() > 2 && ((part.front() == '[' && part.back() == ']') || (part.front() == '<' && part.back() == '>'))) {
        seg.step = part.front() == '[' ? Path::Segment::Step::Holder : Path::Segment::Step::Owned;
        std::string inner = part.substr(1, part.size() - 2);
        const std::size_t at = inner.find('@');
        if (at != std::string::npos) {
            if (seg.step != Path::Segment::Step::Owned)
                throw std::invalid_argument("path '" + text + "': only an owned object, as <Class@Name>, is picked by name");
            seg.objectName = inner.substr(at + 1);
            inner.resize(at);
            if (!IsPattern(seg.objectName))
                throw std::invalid_argument("path '" + text + "': '" + seg.objectName + "' is not an object name or pattern");
        }
        seg.names.push_back(inner);
        if (!IsPattern(seg.names[0]))
            throw std::invalid_argument("path '" + text + "': '" + seg.names[0] + "' is not a class name or pattern");
        return seg;
    }
    if (part.size() > 3 && part.back() == ']' && part.front() != '[') {
        const std::size_t open = part.find('[');
        const std::string digits = open == std::string::npos ? std::string{} : part.substr(open + 1, part.size() - open - 2);
        if (digits.empty() || digits.size() > 6 || digits.find_first_not_of("0123456789") != std::string::npos)
            throw std::invalid_argument("path '" + text + "': '" + part + "' does not index its array with a number");
        seg.index = std::stoi(digits);
        part.resize(open);
        if (part.find_first_of("(){}") != std::string::npos)
            throw std::invalid_argument("path '" + text + "': only a property can be indexed, as Name[0]");
    }
    if (const std::size_t open = part.find('('); open != std::string::npos) {
        if (part.back() != ')') throw std::invalid_argument("path '" + text + "': '" + part + "' does not close its call");
        seg.step = Path::Segment::Step::Call;
        seg.out = part.substr(open + 1, part.size() - open - 2);
        if (!seg.out.empty() && !IsIdentifier(seg.out))
            throw std::invalid_argument("path '" + text + "': '" + seg.out + "' is not a parameter name");
        part.resize(open);
    }
    if (const std::size_t colon = part.find(':'); colon != std::string::npos) {
        if (seg.step == Path::Segment::Step::Call)
            throw std::invalid_argument("path '" + text + "': a call takes no property type");
        seg.type = part.substr(colon + 1);
        part.resize(colon);
        if (!IsIdentifier(seg.type) || seg.type.size() <= 8 || seg.type.compare(seg.type.size() - 8, 8, "Property") != 0)
            throw std::invalid_argument("path '" + text + "': '" + seg.type + "' is not a property type, as ObjectProperty");
        if (part.size() > 2 && part.front() == '{')
            throw std::invalid_argument("path '" + text + "': alternative names take no property type");
    }
    if (part.size() > 2 && part.front() == '{' && part.back() == '}') {
        if (seg.step == Path::Segment::Step::Call)
            throw std::invalid_argument("path '" + text + "': a call cannot have alternative names");
        const std::string inner = part.substr(1, part.size() - 2);
        for (std::size_t at = 0;;) {
            const std::size_t bar = inner.find('|', at);
            seg.names.push_back(inner.substr(at, bar == std::string::npos ? std::string::npos : bar - at));
            if (bar == std::string::npos) break;
            at = bar + 1;
        }
    } else {
        seg.names.push_back(part);
    }
    // A property may be named by a pattern, for Blueprint members whose names
    // carry a GUID suffix; a function is named exactly.
    for (const std::string& name : seg.names)
        if (seg.step == Path::Segment::Step::Call ? !IsIdentifier(name) : !IsPattern(name))
            throw std::invalid_argument("path '" + text + "': '" + name + "' is not a name");
    return seg;
}

// The property a segment asked for and `type` lacks, as the message names it.
std::string AskedFor(const cu::Reflection& refl, std::uintptr_t type, const Path::Segment& seg) {
    std::string names = seg.names[0] + (seg.type.empty() ? "" : " of type " + seg.type);
    for (std::size_t n = 1; n < seg.names.size(); ++n) names += " or " + seg.names[n];
    if (!seg.type.empty()) {
        // What the class has under names that begin so, with their
        // types, for a profile that has the name or type wrong.
        std::string near;
        UpChain(refl, type, [&](std::uintptr_t c) {
            for (const cu::Field& p : refl.Properties(c))
                if (cu::NameMatches(seg.names[0] + "*", p.name)) near += (near.empty() ? "" : ", ") + p.name + " " + p.type;
            return false;
        });
        names += near.empty() ? " (nor one named like it)" : " (has " + near + ")";
    }
    return names;
}

// A segment as the walk so far is printed with it taken.
std::string Taken(const Path::Segment& seg) {
    switch (seg.step) {
        case Path::Segment::Step::Property: return "." + seg.names[0];
        case Path::Segment::Step::Call: return "." + seg.names[0] + "()";
        case Path::Segment::Step::Holder: return ".[" + seg.names[0] + "]";
        case Path::Segment::Step::Owned:
            return ".<" + seg.names[0] + (seg.objectName.empty() ? "" : "@" + seg.objectName) + ">";
    }
    return {};
}

}  // namespace

bool Value::Truthy() const {
    switch (kind) {
        case Kind::Bool:
        case Kind::Int: return i != 0;
        case Kind::Real: return real != 0;
        case Kind::Object: return object != 0;
    }
    return false;
}

std::string Value::ToString() const {
    char buf[48];
    switch (kind) {
        case Kind::Bool: return i ? "true" : "false";
        case Kind::Int: std::snprintf(buf, sizeof(buf), "%lld", static_cast<long long>(i)); return buf;
        case Kind::Real: std::snprintf(buf, sizeof(buf), "%g", real); return buf;
        case Kind::Object:
            std::snprintf(buf, sizeof(buf), "object 0x%llx", static_cast<unsigned long long>(object));
            return buf;
    }
    return "?";
}

Path ParsePath(const std::string& text) {
    Path path;
    path.text = text;
    std::size_t at = 0;
    for (bool first = true;; first = false) {
        const std::size_t dot = text.find('.', at);
        const std::string part = text.substr(at, dot == std::string::npos ? std::string::npos : dot - at);
        if (first) {
            if (part.size() > 2 && part.front() == '<' && part.back() == '>') {
                path.anyRoot = true;
                path.root = part.substr(1, part.size() - 2);
                if (!IsPattern(path.root))
                    throw std::invalid_argument("path '" + text + "': '" + path.root + "' is not a class name or pattern");
            } else if (!IsIdentifier(part)) {
                throw std::invalid_argument("path '" + text + "': '" + part + "' is not a root");
            } else {
                path.root = part;
            }
        } else {
            path.segments.push_back(ParseSegment(text, part));
        }
        if (dot == std::string::npos) break;
        at = dot + 1;
    }
    if (path.segments.empty() && !path.anyRoot)
        throw std::invalid_argument("path '" + text + "' names a root and nothing in it");
    return path;
}

std::optional<Value> PathReader::ReadProperty(const cu::Field& f, const cameraunlock::memory::Memory& values, std::uintptr_t container,
                                              std::string& why) const {
    Value v;
    // A leaf in memory that has gone (an object a level change freed) is unreadable, never
    // 0: a gate reading 0 would stand aside without its `unreadable` rule being asked.
    bool ok = true;
    const auto read = [&](std::uintptr_t a, auto zero) {
        decltype(zero) x = zero;
        if (!values.Get(a, x)) ok = false;
        return x;
    };
    const auto done = [&]() -> std::optional<Value> {
        if (ok) return v;
        why = f.name + " does not read";
        return std::nullopt;
    };
    if (f.type == "BoolProperty") {
        std::int32_t byte = 0;
        std::uint8_t mask = 0;
        if (!refl_.BoolBit(f, byte, mask)) {
            why = f.name + " has no bool layout";
            return std::nullopt;
        }
        v.kind = Value::Kind::Bool;
        v.i = (read(container + byte, std::uint8_t{}) & mask) ? 1 : 0;
        return done();
    }
    const std::uintptr_t at = container + f.offset;
    if (IsInt(f.type)) {
        v.kind = Value::Kind::Int;
        switch (f.size) {
            case 1: v.i = f.type == "Int8Property" ? std::int64_t{read(at, std::int8_t{})} : std::int64_t{read(at, std::uint8_t{})}; break;
            case 2: v.i = f.type == "UInt16Property" ? std::int64_t{read(at, std::uint16_t{})} : std::int64_t{read(at, std::int16_t{})}; break;
            case 4: v.i = f.type == "UInt32Property" ? std::int64_t{read(at, std::uint32_t{})} : std::int64_t{read(at, std::int32_t{})}; break;
            case 8: v.i = read(at, std::int64_t{}); break;
            default: why = f.name + " is a " + std::to_string(f.size) + "-byte integer"; return std::nullopt;
        }
        return done();
    }
    if (f.type == "FloatProperty") {
        v.kind = Value::Kind::Real;
        v.real = read(at, float{});
        return done();
    }
    if (f.type == "DoubleProperty") {
        v.kind = Value::Kind::Real;
        v.real = read(at, double{});
        return done();
    }
    if (IsObject(f.type)) {
        v.kind = Value::Kind::Object;
        v.object = read(at, std::uintptr_t{});
        return done();
    }
    if (f.type == "ArrayProperty") {
        v.kind = Value::Kind::Int;
        v.i = read(at + 8, std::int32_t{});
        return done();
    }
    why = f.name + " is a " + f.type + ", which a path cannot read";
    return std::nullopt;
}

std::uintptr_t PathReader::FindFunction(std::uintptr_t cls, const std::string& name) {
    if (const auto it = functions_.find(std::tie(cls, name)); it != functions_.end()) return it->second;
    const cu::Objects& objects = refl_.Objs();
    std::uintptr_t found = 0;
    UpChain(refl_, cls, [&](std::uintptr_t c) {
        const std::uintptr_t fn = objects.FindPath(objects.PathName(c) + ":" + name);
        if (fn && objects.ClassName(fn).find("Function") != std::string::npos) found = fn;
        return found != 0;
    });
    functions_.emplace(std::make_tuple(cls, name), found);
    return found;
}

const std::optional<cu::Field>& PathReader::FindProperty(std::uintptr_t type, const std::string& name,
                                                     const std::string& propertyType) {
    if (const auto it = properties_.find(std::tie(type, name, propertyType)); it != properties_.end()) return it->second;
    std::optional<cu::Field> found;
    if (propertyType.empty()) {
        found = refl_.Find(type, name);
    } else {
        UpChain(refl_, type, [&](std::uintptr_t c) {
            for (const cu::Field& f : refl_.Properties(c))
                if (f.type == propertyType && cu::NameMatches(name, f.name)) {
                    found = f;
                    break;
                }
            return found.has_value();
        });
    }
    return properties_.emplace(std::make_tuple(type, name, propertyType), std::move(found)).first->second;
}

bool PathReader::ClassMatches(std::uintptr_t cls, const std::string& pattern, MatchCache& cache) const {
    if (const auto it = cache.find(cls); it != cache.end()) return it->second;
    bool match = false;
    UpChain(refl_, cls, [&](std::uintptr_t c) {
        if (const auto it = cache.find(c); it != cache.end()) {
            match = it->second;
            return true;
        }
        match = cu::NameMatches(pattern, refl_.Objs().Name(c));
        return match;
    });
    cache.emplace(cls, match);
    return match;
}

bool PathReader::Live(std::uintptr_t obj) const {
    const cu::Objects& objects = refl_.Objs();
    const std::int32_t index = objects.mem->Or0<std::int32_t>(obj + cu::kUObjectIndex);
    return cu::ObjectAt(*objects.mem, objects.array, index) == obj && !objects.IsTemplate(obj);
}

std::uintptr_t PathReader::Holder(std::uintptr_t object, const std::string& pattern) {
    const cu::Objects& objects = refl_.Objs();
    const std::uintptr_t cls = objects.Class(object);
    MatchCache& matches = classMatches_[pattern];
    const auto holds = [&](std::int32_t offset) {
        const std::uintptr_t value = objects.mem->Ptr(object + offset);
        return value && ClassMatches(objects.Class(value), pattern, matches) ? value : 0;
    };
    if (const auto it = holders_.find(std::tie(cls, pattern)); it != holders_.end())
        if (const std::uintptr_t value = holds(it->second)) return value;
    std::uintptr_t held = 0;
    UpChain(refl_, cls, [&](std::uintptr_t c) {
        for (const cu::Field& f : refl_.Properties(c)) {
            if (!IsObject(f.type) || f.size != 8) continue;
            if (const std::uintptr_t value = holds(f.offset)) {
                holders_.insert_or_assign(std::make_tuple(cls, pattern), f.offset);
                held = value;
                return true;
            }
        }
        return false;
    });
    return held;
}

std::uintptr_t PathReader::Owned(std::uintptr_t outer, const std::string& pattern, const std::string& name) {
    const cu::Objects& objects = refl_.Objs();
    MatchCache& matches = classMatches_[pattern];
    const auto fits = [&](std::uintptr_t obj) {
        return (!outer || objects.Outer(obj) == outer) && ClassMatches(objects.Class(obj), pattern, matches) &&
               (name.empty() || cu::NameMatches(name, objects.Name(obj))) && Live(obj);
    };
    const std::string key = name.empty() ? pattern : pattern + "@" + name;
    auto at = owned_.find(std::tie(outer, key));
    if (at == owned_.end()) at = owned_.emplace(std::make_tuple(outer, key), Search{}).first;
    Search& search = at->second;
    if (search.found && fits(search.found)) return search.found;
    if (search.found) search = Search{};
    if (!search.next) {
        const double now = now_();
        if (search.passBegan && now - *search.passBegan < kSearchAgainMs) return 0;
        search.passBegan = now;
    }
    const std::int32_t count = cu::ObjectCount(*objects.mem, objects.array);
    const std::int32_t end = count - search.next > kSearchSlice ? search.next + kSearchSlice : count;
    for (std::int32_t i = search.next; i < end; ++i) {
        const std::uintptr_t obj = cu::ObjectAt(*objects.mem, objects.array, i);
        if (obj && fits(obj)) {
            search.found = obj;
            search.next = 0;
            return obj;
        }
    }
    search.next = end < count ? end : 0;
    return 0;
}

std::optional<Value> PathReader::Call(std::uintptr_t object, std::uintptr_t cls, const Path::Segment& seg,
                                      std::string& why, bool& absent) {
    const std::string& name = seg.names[0];
    const std::uintptr_t fn = FindFunction(cls, name);
    if (!fn) {
        why = refl_.Objs().Name(cls) + " has no function " + name;
        absent = true;
        return std::nullopt;
    }
    const std::string& param = seg.out.empty() ? kReturnValue : seg.out;
    const std::int32_t size = refl_.StructSize(fn);
    const std::optional<cu::Field>& result = FindProperty(fn, param, kAnyType);
    if (!result) {
        why = name + " has no parameter " + param;
        absent = true;
        return std::nullopt;
    }
    if (size <= 0 || result->offset < 0 || result->offset + result->size > size) {
        why = name + "'s parameter block does not hold " + param;
        return std::nullopt;
    }
    std::vector<std::uint8_t> params(static_cast<std::size_t>(size), 0);
    invoke_(object, fn, params.data());
    return ReadProperty(*result, Block(params), 0, why);
}

std::optional<Value> PathReader::Read(const Path& path, std::uintptr_t root, std::string& why, bool* missing) {
    const cu::Objects& objects = refl_.Objs();
    if (missing) *missing = false;
    const auto absent = [&](std::string text) {
        why = std::move(text);
        if (missing) *missing = true;
        return std::nullopt;
    };
    if (path.anyRoot) {
        root = Owned(0, path.root);
        if (!root) return absent("no live " + path.root);
    } else if (!root) {
        why = path.root + " is null";
        return std::nullopt;
    }
    if (path.segments.empty()) return Value{Value::Kind::Object, 0, 0, root};
    std::uintptr_t container = root;
    std::uintptr_t type = objects.Class(root);
    bool isObject = true;
    // The walk as a message prints it, written only once a struct step or a
    // message needs it: `walked` holds the root and the first `walkedTo` segments.
    std::string walked;
    std::size_t walkedTo = 0;
    const auto walkTo = [&](std::size_t end) -> std::string& {
        if (walked.empty()) walked = path.anyRoot ? "<" + path.root + ">" : path.root;
        for (; walkedTo < end; ++walkedTo) walked += Taken(path.segments[walkedTo]);
        return walked;
    };
    Value v;
    for (std::size_t i = 0; i < path.segments.size(); ++i) {
        const Path::Segment& seg = path.segments[i];
        if (seg.index >= 0) {
            why = "path '" + path.text + "': an array element is read on UE3 only";
            return std::nullopt;
        }
        if (seg.step == Path::Segment::Step::Holder || seg.step == Path::Segment::Step::Owned) {
            const bool holder = seg.step == Path::Segment::Step::Holder;
            if (!isObject) {
                why = walkTo(i) + " is a struct, which holds and owns no objects by class";
                return std::nullopt;
            }
            const std::uintptr_t found = holder ? Holder(container, seg.names[0]) : Owned(container, seg.names[0], seg.objectName);
            if (!found)
                return absent(objects.Name(type) + (holder ? " holds no " : " owns no live ") + seg.names[0] +
                              (seg.objectName.empty() ? "" : " named " + seg.objectName));
            v = Value{Value::Kind::Object, 0, 0, found};
        } else if (seg.step == Path::Segment::Step::Call) {
            if (!isObject) {
                why = walkTo(i) + " is a struct, which has no functions to call";
                return std::nullopt;
            }
            bool noSuch = false;
            const auto read = Call(container, type, seg, why, noSuch);
            if (!read) {
                if (noSuch && missing) *missing = true;
                return std::nullopt;
            }
            v = *read;
        } else {
            const cu::Field* f = nullptr;
            for (const std::string& name : seg.names)
                if (const std::optional<cu::Field>& found = FindProperty(type, name, seg.type)) {
                    f = &*found;
                    break;
                }
            if (!f) return absent(objects.Name(type) + " has no property " + AskedFor(refl_, type, seg));
            if (f->type == "StructProperty" && i + 1 < path.segments.size()) {
                container += f->offset;
                type = refl_.PropertyStruct(*f);
                isObject = false;
                walkTo(i) += "." + f->name;
                walkedTo = i + 1;
                continue;
            }
            const auto read = ReadProperty(*f, *objects.mem, container, why);
            if (!read) return std::nullopt;
            v = *read;
        }
        if (i + 1 == path.segments.size()) return v;
        if (v.kind != Value::Kind::Object) {
            why = walkTo(i + 1) + " is " + v.ToString() + ", not an object to walk into";
            return std::nullopt;
        }
        if (!v.object) {
            why = walkTo(i + 1) + " is null";
            return std::nullopt;
        }
        container = v.object;
        type = objects.Class(v.object);
        isObject = true;
    }
    return v;
}

}  // namespace uht::ue
