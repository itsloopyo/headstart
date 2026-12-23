// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "runtime.h"

#include <Windows.h>

#include <algorithm>
#include <cstring>
#include <functional>
#include <stdexcept>
#include <string_view>

namespace uht::unity {
namespace {

// What the names of the game's own assemblies start with.
constexpr std::string_view kGameAssemblies = "Assembly-CSharp";
constexpr unsigned long long kFindRetryMs = 500;
// The room field_static_get_value is given for a static field's value.
constexpr std::size_t kStaticFieldBytes = 1024;

bool IsNumeric(int code) {
    switch (code) {
        case il::kChar: case il::kI1: case il::kU1: case il::kI2: case il::kU2: case il::kI4: case il::kU4:
        case il::kI8: case il::kU8: case il::kR4: case il::kR8: case il::kI: case il::kU:
            return true;
        default:
            return false;
    }
}

double ReadNumber(int code, const void* p) {
    switch (code) {
        case il::kBoolean: return *static_cast<const bool*>(p) ? 1 : 0;
        case il::kChar: return *static_cast<const char16_t*>(p);
        case il::kI1: return *static_cast<const std::int8_t*>(p);
        case il::kU1: return *static_cast<const std::uint8_t*>(p);
        case il::kI2: return *static_cast<const std::int16_t*>(p);
        case il::kU2: return *static_cast<const std::uint16_t*>(p);
        case il::kI4: return *static_cast<const std::int32_t*>(p);
        case il::kU4: return *static_cast<const std::uint32_t*>(p);
        case il::kI8: case il::kI: return static_cast<double>(*static_cast<const std::int64_t*>(p));
        case il::kU8: case il::kU: return static_cast<double>(*static_cast<const std::uint64_t*>(p));
        case il::kR4: return *static_cast<const float*>(p);
        case il::kR8: return *static_cast<const double*>(p);
        default: throw std::logic_error("not a number type");
    }
}

// A class's type code, an enum's being the code of the integer under it.
int CodeOf(const il::Api& api, il::Class* c) {
    if (api.class_is_enum(c)) return api.type_get_type(api.class_enum_basetype(c));
    return api.type_get_type(api.class_get_type(c));
}

// The first method `take` takes of those on the class or a base with this name,
// parameter count and staticness.
template <class Take>
const il::Method* FirstMethod(const il::Api& api, il::Class* c, const std::string& name, std::uint32_t params, bool isStatic, Take take) {
    for (il::Class* t = c; t; t = api.class_get_parent(t)) {
        void* iter = nullptr;
        while (const il::Method* m = api.class_get_methods(t, &iter)) {
            if (name != api.method_get_name(m) || api.method_get_param_count(m) != params) continue;
            std::uint32_t implFlags = 0;
            if (((api.method_get_flags(m, &implFlags) & il::kMethodStatic) != 0) != isStatic) continue;
            if (take(m)) return m;
        }
    }
    return nullptr;
}

// The first of an enum's members `is` takes, or null.
template <class Is>
il::Field* EnumMember(const il::Api& api, il::Class* enumClass, Is is) {
    void* iter = nullptr;
    while (il::Field* f = api.class_get_fields(enumClass, &iter))
        if ((api.field_get_flags(f) & il::kFieldLiteral) && is(f)) return f;
    return nullptr;
}

}  // namespace

// A literal argument in the storage the parameter's type needs.
struct Runtime::ArgSlot {
    std::uint64_t raw = 0;
    void* pointer = nullptr;

    template <class T>
    void Store(T value) {
        std::memcpy(&raw, &value, sizeof value);
    }
    // What runtime_invoke takes for it: a reference itself, a value by its address.
    void* Passed() { return pointer ? pointer : &raw; }
};

std::size_t Runtime::MemberKeyHash::operator()(const MemberKey& k) const {
    std::size_t h = std::hash<std::string>{}(k.name);
    h ^= std::hash<il::Class*>{}(k.type) + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2);
    return h ^ ((static_cast<std::size_t>(k.params + 1) << 1) | (k.isStatic ? 1u : 0u));
}

Runtime::Runtime(const il::Api& api) : api_(api) {}

void Runtime::Index() {
    if (indexed_) return;
    indexed_ = true;
    std::size_t count = 0;
    const il::Assembly** assemblies = api_.domain_get_assemblies(api_.domain_get(), &count);
    for (std::size_t a = 0; a < count; ++a) {
        const il::Image* image = api_.assembly_get_image(assemblies[a]);
        const std::size_t classes = api_.image_get_class_count(image);
        for (std::size_t i = 0; i < classes; ++i) {
            il::Class* c = api_.image_get_class(image, i);
            if (!c) continue;
            byFullName_.emplace(FullName(c), c);
            const std::string simple = api_.class_get_name(c);
            bySimpleName_[simple].push_back(c);
        }
    }
}

std::string Runtime::FullName(il::Class* c) const {
    std::string name = api_.class_get_name(c);
    if (il::Class* outer = api_.class_get_declaring_type(c)) return FullName(outer) + "." + name;
    const std::string ns = api_.class_get_namespace(c);
    return ns.empty() ? name : ns + "." + name;
}

std::string Runtime::ClassName(il::Class* c) const { return api_.class_get_name(c); }

il::Class* Runtime::Find(const std::string& name) {
    Index();
    if (auto it = byFullName_.find(name); it != byFullName_.end()) return it->second;
    if (name.find('.') != std::string::npos) return nullptr;
    auto it = bySimpleName_.find(name);
    if (it == bySimpleName_.end()) return nullptr;
    if (it->second.size() == 1) return it->second[0];
    // Several types share the simple name: the game's own assembly decides.
    il::Class* game = nullptr;
    for (il::Class* c : it->second) {
        if (!std::string_view(api_.image_get_name(api_.class_get_image(c))).starts_with(kGameAssemblies)) continue;
        if (game) return nullptr;
        game = c;
    }
    return game;
}

il::Class* Runtime::Require(const char* assembly, const char* nameSpace, const char* name) {
    std::size_t count = 0;
    const il::Assembly** assemblies = api_.domain_get_assemblies(api_.domain_get(), &count);
    for (std::size_t a = 0; a < count; ++a) {
        const il::Image* image = api_.assembly_get_image(assemblies[a]);
        if (std::strcmp(api_.image_get_name(image), assembly) != 0) continue;
        if (il::Class* c = api_.class_from_name(image, nameSpace, name)) return c;
    }
    throw std::runtime_error(std::string("the game has no ") + nameSpace + "." + name + " in " + assembly);
}

il::Field* Runtime::FieldOf(il::Class* c, const std::string& name, bool isStatic) {
    MemberKey key{c, name, -1, isStatic};
    if (auto it = members_.find(key); it != members_.end()) return static_cast<il::Field*>(it->second);
    il::Field* found = nullptr;
    for (il::Class* t = c; t && !found; t = api_.class_get_parent(t)) {
        void* iter = nullptr;
        while (il::Field* f = api_.class_get_fields(t, &iter)) {
            if (name != api_.field_get_name(f)) continue;
            if (((api_.field_get_flags(f) & il::kFieldStatic) != 0) != isStatic) continue;
            found = f;
            break;
        }
    }
    members_.emplace(std::move(key), found);
    return found;
}

const il::Method* Runtime::GetterOf(il::Class* c, const std::string& name, bool isStatic) {
    return MethodOf(c, "get_" + name, 0, isStatic);
}

const il::Method* Runtime::MethodOf(il::Class* c, const std::string& name, int params, bool isStatic) {
    MemberKey key{c, name, params, isStatic};
    if (auto it = members_.find(key); it != members_.end()) return static_cast<const il::Method*>(it->second);
    const il::Method* found =
        FirstMethod(api_, c, name, static_cast<std::uint32_t>(params), isStatic, [](const il::Method*) { return true; });
    members_.emplace(std::move(key), const_cast<il::Method*>(found));
    return found;
}

const il::Method* Runtime::MethodOf(il::Class* c, const std::string& name, const std::vector<std::string>& params, bool isStatic) {
    return FirstMethod(api_, c, name, static_cast<std::uint32_t>(params.size()), isStatic, [&](const il::Method* m) {
        for (std::uint32_t i = 0; i < params.size(); ++i)
            if (FullName(api_.class_from_type(api_.method_get_param(m, i))) != params[i]) return false;
        return true;
    });
}

const il::Method* Runtime::RequireMethod(il::Class* c, const char* name, const std::vector<std::string>& params, bool isStatic) {
    if (const il::Method* m = MethodOf(c, name, params, isStatic)) return m;
    std::string list;
    for (const std::string& p : params) list += (list.empty() ? "" : ", ") + p;
    throw std::runtime_error("this game's build has no " + FullName(c) + "." + name + "(" + list + ") (stripped from the build)");
}

bool Runtime::IsUnityObject(il::Class* c) {
    if (!unityObject_) {
        unityObject_ = Require(kCoreModule, "UnityEngine", "Object");
        cachedPtr_ = FieldOf(unityObject_, "m_CachedPtr", false);
        if (!cachedPtr_) throw std::runtime_error("UnityEngine.Object has no m_CachedPtr field");
    }
    return c == unityObject_ || api_.class_is_subclass_of(c, unityObject_, false);
}

bool Runtime::Destroyed(il::Object* o) {
    return o && IsUnityObject(o->klass) && !Native(o);
}

void* Runtime::Native(il::Object* o) {
    if (!o) return nullptr;
    if (!IsUnityObject(o->klass)) throw std::logic_error(FullName(o->klass) + " is no UnityEngine.Object, so it has no native one");
    return *reinterpret_cast<void**>(reinterpret_cast<char*>(o) + api_.field_get_offset(cachedPtr_));
}

Value Runtime::Box(il::Class* c, void* data) const { return {api_.value_box(c, data), c}; }

PathValue Runtime::Live(il::Object* o, const std::string& where) {
    if (!o || Destroyed(o)) return PathValue::NullAt(where);
    return PathValue::Of({o, o->klass});
}

PathValue Runtime::Invoke(const il::Method* m, const Value& target, void** args, const std::string& where) {
    il::Object* exception = nullptr;
    void* self = nullptr;
    if (target.object) self = api_.class_is_valuetype(target.klass) ? api_.object_unbox(target.object) : target.object;
    il::Object* result = api_.runtime_invoke(m, self, args, &exception);
    if (exception) return PathValue::NullAt(where + " (it threw " + FullName(exception->klass) + ")");
    return Live(result, where);
}

bool Runtime::Truthy(const Value& v) {
    if (v.Null()) return false;
    const int code = CodeOf(api_, v.klass);
    if (code == il::kBoolean || IsNumeric(code)) return ReadNumber(code, api_.object_unbox(v.object)) != 0;
    if (code == il::kString) return api_.string_length(reinterpret_cast<il::String*>(v.object)) > 0;
    if (code == il::kSzArray) return il::Length(reinterpret_cast<il::Array*>(v.object)) > 0;
    if (const il::Method* count = GetterOf(v.klass, "Count", false)) {
        const PathValue n = Invoke(count, v, nullptr, "Count");
        return n.Ok() && Number(n.value) > 0;
    }
    return true;
}

double Runtime::Number(const Value& v) {
    const int code = CodeOf(api_, v.klass);
    if (code == il::kBoolean || IsNumeric(code)) return ReadNumber(code, api_.object_unbox(v.object));
    if (code == il::kSzArray) return static_cast<double>(il::Length(reinterpret_cast<il::Array*>(v.object)));
    if (const il::Method* count = GetterOf(v.klass, "Count", false)) {
        const PathValue n = Invoke(count, v, nullptr, "Count");
        if (n.Ok()) return Number(n.value);
    }
    throw std::runtime_error("a " + FullName(v.klass) + " is not a number");
}

std::string Runtime::EnumName(const Value& v) const {
    if (v.Null() || !api_.class_is_enum(v.klass)) return {};
    const int code = CodeOf(api_, v.klass);
    const double value = ReadNumber(code, api_.object_unbox(v.object));
    il::Field* member = EnumMember(api_, v.klass, [&](il::Field* f) {
        std::uint64_t raw = 0;
        api_.field_static_get_value(f, &raw);
        return ReadNumber(code, &raw) == value;
    });
    return member ? api_.field_get_name(member) : std::string{};
}

bool Runtime::IsString(il::Class* c) const { return CodeOf(api_, c) == il::kString; }

std::string Runtime::Text(const Value& v) const {
    if (v.Null()) return "null";
    if (CodeOf(api_, v.klass) == il::kString) return il::Utf8(reinterpret_cast<il::String*>(v.object));
    return {};
}

std::vector<Value> Runtime::Items(const Value& v) {
    std::vector<Value> out;
    if (v.Null()) return out;
    auto add = [&](il::Array* array, std::uintptr_t count) {
        auto** items = static_cast<il::Object**>(il::Elements(array));
        const std::uintptr_t length = il::Length(array);
        for (std::uintptr_t i = 0; i < count && i < length; ++i)
            if (items[i] && !Destroyed(items[i])) out.push_back({items[i], items[i]->klass});
    };
    if (api_.type_get_type(api_.class_get_type(v.klass)) == il::kSzArray) {
        auto* array = reinterpret_cast<il::Array*>(v.object);
        add(array, il::Length(array));
        return out;
    }
    auto list = lists_.find(v.klass);
    if (list == lists_.end()) {
        ListFields fields{FieldOf(v.klass, "_items", false), FieldOf(v.klass, "_size", false)};
        if (!fields.items || !fields.size || FullName(v.klass).rfind("System.Collections.Generic.List", 0) != 0) fields = {};
        list = lists_.emplace(v.klass, fields).first;
    }
    if (list->second.items) {
        char* base = reinterpret_cast<char*>(v.object);
        auto* array = *reinterpret_cast<il::Array**>(base + api_.field_get_offset(list->second.items));
        const std::int32_t count = *reinterpret_cast<std::int32_t*>(base + api_.field_get_offset(list->second.size));
        if (array && count > 0) add(array, static_cast<std::uintptr_t>(count));
        return out;
    }
    out.push_back(v);
    return out;
}

il::Class* Runtime::Resolve(const TypeRef& r, std::string& missing) {
    const std::string name = Dotted(r.names, r.names.size());
    if (!r.arguments.empty()) {
        missing = "generic type " + r.Text() + ": the IL2CPP backend reads no generic types by name";
        return nullptr;
    }
    il::Class* c = Find(name);
    if (!c) missing = "type " + name + " is not loaded";
    return c;
}

bool Runtime::Fit(const Argument& a, il::Class* parameter, ArgSlot& slot, std::string& missing) {
    const int code = CodeOf(api_, parameter);
    slot = {};
    if (const int* whole = std::get_if<int>(&a)) {
        if (code == il::kR4) slot.Store(static_cast<float>(*whole));
        else if (code == il::kR8) slot.Store(static_cast<double>(*whole));
        else if (IsNumeric(code)) slot.Store(static_cast<std::int64_t>(*whole));
        else return false;
        return true;
    }
    if (const double* real = std::get_if<double>(&a)) {
        if (code == il::kR4) slot.Store(static_cast<float>(*real));
        else if (code == il::kR8) slot.Store(*real);
        else return false;
        return true;
    }
    if (const bool* flag = std::get_if<bool>(&a)) {
        if (code != il::kBoolean) return false;
        slot.raw = *flag ? 1 : 0;
        return true;
    }
    if (const std::string* text = std::get_if<std::string>(&a)) {
        if (code == il::kString) {
            slot.pointer = api_.string_new(text->c_str());
            return true;
        }
        if (!api_.class_is_enum(parameter)) return false;
        il::Field* member = EnumMember(api_, parameter, [&](il::Field* f) { return *text == api_.field_get_name(f); });
        if (!member) return false;
        api_.field_static_get_value(member, &slot.raw);
        return true;
    }
    il::Class* named = Resolve(std::get<TypeRef>(a), missing);
    if (!named || FullName(parameter) != "System.Type") return false;
    slot.pointer = api_.type_get_object(api_.class_get_type(named));
    return true;
}

bool Runtime::Takes(const il::Method* candidate, const std::vector<Argument>& arguments, std::vector<ArgSlot>& slots, std::string& missing) {
    for (std::size_t i = 0; i < arguments.size(); ++i) {
        il::Class* parameter = api_.class_from_type(api_.method_get_param(candidate, static_cast<std::uint32_t>(i)));
        if (!Fit(arguments[i], parameter, slots[i], missing)) return false;
    }
    return true;
}

PathValue Runtime::CallMethod(il::Class* type, const Value& target, const Member& m, bool isStatic, const std::string& where) {
    const std::size_t count = m.arguments.size();
    std::vector<ArgSlot> slots(count);
    std::string missing;
    // A typeof() that names no loaded type ends the search: the path is missing, whatever the overload.
    const il::Method* method = FirstMethod(api_, type, m.name, static_cast<std::uint32_t>(count), isStatic, [&](const il::Method* candidate) {
        return Takes(candidate, m.arguments, slots, missing) || !missing.empty();
    });
    if (!missing.empty()) return PathValue::MissingAt(missing);
    if (!method) return PathValue::MissingAt(FullName(type) + "." + m.name + " with " + std::to_string(count) + " argument(s)");
    std::vector<void*> args(count);
    for (std::size_t i = 0; i < count; ++i) args[i] = slots[i].Passed();
    if (isStatic) api_.runtime_class_init(type);
    return Invoke(method, target, args.empty() ? nullptr : args.data(), where);
}

PathValue Runtime::ReadField(il::Class* type, il::Field* f, const Value& target, bool isStatic, const std::string& where) {
    il::Class* fieldClass = api_.class_from_type(api_.field_get_type(f));
    const bool valueType = api_.class_is_valuetype(fieldClass);
    auto read = [&](void* at) { return valueType ? PathValue::Of(Box(fieldClass, at)) : Live(*static_cast<il::Object**>(at), where); };
    if (!isStatic) return read(reinterpret_cast<char*>(target.object) + api_.field_get_offset(f));
    api_.runtime_class_init(type);
    alignas(16) unsigned char buffer[kStaticFieldBytes] = {};
    api_.field_static_get_value(f, buffer);
    return read(buffer);
}

PathValue Runtime::Read(il::Class* type, const Value& target, const Member& m, bool isStatic, Step& step) {
    if (step.type != type || step.member != &m) {
        step.type = type;
        step.member = &m;
        step.where = ClassName(type) + "." + m.name;
        step.field = m.call ? nullptr : FieldOf(type, m.name, isStatic);
        step.getter = m.call || step.field ? nullptr : GetterOf(type, m.name, isStatic);
    }
    if (m.call) return CallMethod(type, target, m, isStatic, step.where);
    if (step.field) return ReadField(type, step.field, target, isStatic, step.where);
    if (step.getter) {
        if (isStatic) api_.runtime_class_init(type);
        return Invoke(step.getter, target, nullptr, step.where);
    }
    return PathValue::MissingAt(FullName(type) + "." + m.name);
}

il::Object* Runtime::Found(il::Class* type, Cache& cache) {
    // Finding walks every live object: the one found is kept until it is
    // destroyed, and a miss is not looked for again for half a second.
    const unsigned long long now = GetTickCount64();
    if ((!cache.found || Destroyed(cache.found)) && now >= cache.nextFind) {
        cache.found = FindObject(type);
        cache.nextFind = now + kFindRetryMs;
    }
    return cache.found && !Destroyed(cache.found) ? cache.found : nullptr;
}

bool Runtime::CutStaticRoot(const MemberPath& path, Cache& cache) {
    const std::size_t most = std::min(path.rootNames.size(), path.members.size() - 1);
    for (std::size_t n = most; n >= 1; --n) {
        if (path.members[n - 1].hasGeneric) continue;
        if (il::Class* c = Find(Dotted(path.rootNames, n))) {
            cache.type = c;
            cache.first = n;
            return true;
        }
    }
    return false;
}

PathValue Runtime::Evaluate(const MemberPath& path, const Roots& roots) {
    Cache& cache = paths_[&path];
    if (cache.steps.size() != path.members.size()) cache.steps.resize(path.members.size());
    Value current;
    std::size_t start = 0;
    switch (path.root) {
        case MemberPath::Root::Backend:
            if (!roots(path.rootName, current)) return PathValue::MissingAt("$" + path.rootName + " is not a root this backend has");
            if (current.Null() || Destroyed(current.object)) return PathValue::NullAt("$" + path.rootName);
            break;
        case MemberPath::Root::Find: {
            std::string missing;
            il::Class* type = Resolve(path.rootType, missing);
            if (!type) return PathValue::MissingAt(missing);
            il::Object* found = Found(type, cache);
            if (!found) return PathValue::NullAt("find(" + path.rootType.Text() + ")");
            current = {found, found->klass};
            break;
        }
        case MemberPath::Root::Static: {
            if (!cache.type && !CutStaticRoot(path, cache)) return PathValue::MissingAt("no loaded type is named by '" + path.text + "'");
            PathValue first = Read(cache.type, {}, path.members[cache.first], true, cache.steps[cache.first]);
            if (!first.Ok()) return first;
            current = first.value;
            start = cache.first + 1;
            break;
        }
    }
    for (std::size_t i = start; i < path.members.size(); ++i) {
        PathValue v = Read(current.klass, current, path.members[i], false, cache.steps[i]);
        if (!v.Ok()) return v;
        current = v.value;
    }
    return PathValue::Of(current);
}

}  // namespace uht::unity
