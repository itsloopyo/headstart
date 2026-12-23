// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

#include "il2cpp_api.h"
#include "member_path.h"

// The game's types, members and values through the IL2CPP runtime, and member
// paths evaluated against them. Every value is an object: a reference type as
// itself, a value type boxed, so a path reads fields of a struct the same way as
// of a class. Main thread only, inside the game's own calls.
namespace uht::unity {

namespace il = ::uht::il2cpp;

// The assembly most of UnityEngine's types are in.
inline constexpr const char* kCoreModule = "UnityEngine.CoreModule.dll";

struct Value {
    il::Object* object = nullptr;
    il::Class* klass = nullptr;
    bool Null() const { return object == nullptr; }
};

enum class PathStatus { Ok, Null, Missing };

struct PathValue {
    PathStatus status = PathStatus::Missing;
    Value value;
    std::string detail;
    bool Ok() const { return status == PathStatus::Ok; }
    static PathValue Of(Value v) { return {PathStatus::Ok, v, {}}; }
    static PathValue NullAt(const std::string& where) { return {PathStatus::Null, {}, where + " is null"}; }
    static PathValue MissingAt(const std::string& what) { return {PathStatus::Missing, {}, what}; }
};

class Runtime {
public:
    explicit Runtime(const il::Api& api);

    const il::Api& Api() const { return api_; }

    // A loaded type by full name (nested types joined with '.'), or by a simple name
    // only one type has (the game's own assemblies decide a tie). Null when absent.
    il::Class* Find(const std::string& name);
    // A type the backend needs from the engine; throws when it is absent.
    il::Class* Require(const char* assembly, const char* nameSpace, const char* name);

    il::Field* FieldOf(il::Class* c, const std::string& name, bool isStatic);
    const il::Method* GetterOf(il::Class* c, const std::string& name, bool isStatic);
    // A method by name and parameter count on the class or a base; null when absent.
    const il::Method* MethodOf(il::Class* c, const std::string& name, int params, bool isStatic);
    // The same by the full names of its parameters' types, so an overload or a
    // generic method of the same name and count is not taken for it.
    const il::Method* MethodOf(il::Class* c, const std::string& name, const std::vector<std::string>& params, bool isStatic);
    // A method the backend needs, by parameter types; throws naming it when the game's build has none.
    const il::Method* RequireMethod(il::Class* c, const char* name, const std::vector<std::string>& params, bool isStatic);

    // What a value reads as for a gate.
    bool Truthy(const Value& v);
    // A number, or throws saying what the value is.
    double Number(const Value& v);
    // An enum value's member name; empty when the value is no enum member.
    std::string EnumName(const Value& v) const;
    std::string ClassName(il::Class* c) const;
    std::string FullName(il::Class* c) const;
    std::string Text(const Value& v) const;
    bool IsString(il::Class* c) const;
    // The items of an array or a List<T>; a value that is neither is its own one item.
    std::vector<Value> Items(const Value& v);

    bool IsUnityObject(il::Class* c);
    // A UnityEngine.Object whose native object is gone reads as null, as Unity's == does.
    bool Destroyed(il::Object* o);
    // The engine's own object behind a UnityEngine.Object; null for null and for a destroyed one.
    void* Native(il::Object* o);

    Value Box(il::Class* c, void* data) const;
    // Calls a getter or a method; an exception the game's code throws comes back as
    // the detail of a Null.
    PathValue Invoke(const il::Method* m, const Value& target, void** args, const std::string& where);

    // The value of a path: `roots` answers $name, `find` the first live object of a type.
    using Roots = std::function<bool(const std::string& name, Value& out)>;
    PathValue Evaluate(const MemberPath& path, const Roots& roots);
    // Drops what Evaluate keeps about a path that is about to be destroyed.
    void Forget(const MemberPath& path) { paths_.erase(&path); }

    std::function<il::Object*(il::Class*)> FindObject;

private:
    // One member of a path as it was last resolved, on the class it was read on.
    struct Step {
        il::Class* type = nullptr;
        const Member* member = nullptr;
        il::Field* field = nullptr;
        const il::Method* getter = nullptr;
        std::string where;
    };
    // What Evaluate keeps about one path.
    struct Cache {
        // A static root: the type its first names are, and the member after them.
        il::Class* type = nullptr;
        std::size_t first = 0;
        // A find() root: the object found, and when a miss is next looked for.
        il::Object* found = nullptr;
        unsigned long long nextFind = 0;
        std::vector<Step> steps;
    };
    struct MemberKey {
        il::Class* type;
        std::string name;
        // -1 for a field.
        int params;
        bool isStatic;
        bool operator==(const MemberKey&) const = default;
    };
    struct MemberKeyHash {
        std::size_t operator()(const MemberKey& k) const;
    };
    // A List<T>'s backing array and count, or null fields for a class that is no List<T>.
    struct ListFields {
        il::Field* items = nullptr;
        il::Field* size = nullptr;
    };
    struct ArgSlot;

    void Index();
    il::Class* Resolve(const TypeRef& r, std::string& missing);
    // The reference a path reads: null, or an object Unity has destroyed, is a Null at `where`.
    PathValue Live(il::Object* o, const std::string& where);

    // One member of `type`, read on `target`, or with no target when it is static.
    PathValue Read(il::Class* type, const Value& target, const Member& m, bool isStatic, Step& step);
    PathValue ReadField(il::Class* type, il::Field* f, const Value& target, bool isStatic, const std::string& where);
    PathValue CallMethod(il::Class* type, const Value& target, const Member& m, bool isStatic, const std::string& where);
    // Whether `candidate` takes the literal arguments, each left in its slot. A typeof()
    // that names no loaded type says so in `missing`.
    bool Takes(const il::Method* candidate, const std::vector<Argument>& arguments, std::vector<ArgSlot>& slots, std::string& missing);
    bool Fit(const Argument& a, il::Class* parameter, ArgSlot& slot, std::string& missing);

    // The object a find() root stands for now, or null.
    il::Object* Found(il::Class* type, Cache& cache);
    // Cuts a static root into its type and members: the longest run of its names that is a loaded type.
    bool CutStaticRoot(const MemberPath& path, Cache& cache);

    const il::Api& api_;
    bool indexed_ = false;
    std::unordered_map<std::string, il::Class*> byFullName_;
    std::unordered_map<std::string, std::vector<il::Class*>> bySimpleName_;
    std::unordered_map<MemberKey, void*, MemberKeyHash> members_;
    std::unordered_map<il::Class*, ListFields> lists_;
    std::unordered_map<const MemberPath*, Cache> paths_;
    il::Class* unityObject_ = nullptr;
    il::Field* cachedPtr_ = nullptr;
};

}  // namespace uht::unity
