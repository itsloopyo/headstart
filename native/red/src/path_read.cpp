// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "path_read.h"

#include <cstring>
#include <map>
#include <stdexcept>

#include "game.h"
#include "game_internal.h"
#include "red_value.h"

namespace uht::red::game {
namespace {

// A call's result, big enough for anything a path reads.
struct alignas(16) Value {
    std::uint8_t bytes[64]{};
};

// How a value of the reflection's `type` reads as a number.
value::Type TypeOf(const void* type) {
    using value::Kind;
    const std::uint64_t name = rtti::TypeName(type);
    static const std::uint64_t kBool = rtti::Name("Bool"), kInt8 = rtti::Name("Int8"), kInt16 = rtti::Name("Int16"),
                               kInt32 = rtti::Name("Int32"), kInt64 = rtti::Name("Int64"), kUint8 = rtti::Name("Uint8"),
                               kUint16 = rtti::Name("Uint16"), kUint32 = rtti::Name("Uint32"), kUint64 = rtti::Name("Uint64"),
                               kFloat = rtti::Name("Float"), kDouble = rtti::Name("Double");
    if (name == kBool) return {Kind::Bool, 1};
    if (name == kInt8) return {Kind::Signed, 1};
    if (name == kInt16) return {Kind::Signed, 2};
    if (name == kInt32) return {Kind::Signed, 4};
    if (name == kInt64) return {Kind::Signed, 8};
    if (name == kUint8) return {Kind::Unsigned, 1};
    if (name == kUint16) return {Kind::Unsigned, 2};
    if (name == kUint32) return {Kind::Unsigned, 4};
    if (name == kUint64) return {Kind::Unsigned, 8};
    if (name == kFloat) return {Kind::Float, 4};
    if (name == kDouble) return {Kind::Double, 8};
    if (rtti::TypeKind(type) == rtti::Kinds().enm) return {Kind::Enum, rtti::TypeSize(type)};
    return {};
}

// A bb. or player_bb. path's field, through the blackboard system's getter for its type.
bool ReadBlackboard(Frame& f, const path::Path& p, Value& v, const void*& type, std::string& why) {
    void* defHandle = f.Definition(p.a, why);
    if (!defHandle) return false;
    void* def = *static_cast<void**>(defHandle);
    if (!def) {
        why = "the blackboard definition " + p.a + " is not there";
        return false;
    }
    const rtti::Property field = rtti::FindProperty(rtti::ClassOf(def), p.b);
    if (!field.type) {
        why = "the blackboard definition " + p.a + " has no " + p.b;
        return false;
    }
    void* system = rtti::System("gameBlackboardSystem");
    if (!system) {
        why = "there is no blackboard system";
        return false;
    }
    rtti::Handle board;
    if (p.root == path::Path::Root::Blackboard) {
        void* get = rtti::Function(rtti::ClassOf(system), "Get");
        if (!get) throw std::runtime_error("the blackboard system has no Get");
        board = rtti::CallForHandle(system, get, {defHandle});
    } else {
        std::uint64_t id = 0;
        if (!f.EntityId(id, why)) return false;
        void* get = rtti::Function(rtti::ClassOf(system), "GetLocalInstanced");
        if (!get) throw std::runtime_error("the blackboard system has no GetLocalInstanced");
        board = rtti::CallForHandle(system, get, {&id, defHandle});
    }
    if (!board) {
        why = "the blackboard " + p.a + " is not there";
        return false;
    }
    static const std::uint64_t kBool = rtti::Name("gamebbScriptID_Bool"), kInt = rtti::Name("gamebbScriptID_Int32"),
                               kFloat = rtti::Name("gamebbScriptID_Float");
    const std::uint64_t fieldType = rtti::TypeName(field.type);
    const char* getter = fieldType == kBool ? "GetBool" : fieldType == kInt ? "GetInt" : fieldType == kFloat ? "GetFloat" : nullptr;
    if (!getter) {
        why = p.a + "." + p.b + " is not a Bool, Int32 or Float field";
        return false;
    }
    void* get = rtti::Function(rtti::ClassOf(board.get()), getter);
    if (!get) throw std::runtime_error(std::string("the blackboard has no ") + getter);
    rtti::Call(board.get(), get, v.bytes, {rtti::At(def, field)});
    type = rtti::ReturnType(get);
    return true;
}

// A system. or player. path's function of no arguments.
bool ReadCall(Frame& f, const path::Path& p, Value& v, const void*& type, std::string& why) {
    void* self = nullptr;
    if (p.root == path::Path::Root::System) {
        self = rtti::System(p.a);
        if (!self) {
            why = "there is no system " + p.a;
            return false;
        }
    } else {
        self = f.Player(why);
        if (!self) return false;
    }
    void* fn = rtti::Function(rtti::ClassOf(self), p.b);
    if (!fn) {
        why = "it has no function " + p.b;
        return false;
    }
    if (rtti::ParamCount(fn) != 0 || !rtti::ReturnType(fn)) {
        why = p.b + " takes arguments or returns nothing";
        return false;
    }
    // Only a number is read: a bool, an integer, a float or an enum, which fits the result.
    const std::uint8_t kind = rtti::TypeKind(rtti::ReturnType(fn));
    if ((kind != rtti::Kinds().fundamental && kind != rtti::Kinds().enm) || rtti::TypeSize(rtti::ReturnType(fn)) > sizeof(Value)) {
        why = p.b + " does not return a number";
        return false;
    }
    rtti::Call(self, fn, v.bytes, {});
    type = rtti::ReturnType(fn);
    return true;
}

}  // namespace

void* Frame::Player(std::string& why) {
    if (!playerTried_) {
        playerTried_ = true;
        if (void* system = rtti::System("cpPlayerSystem"); !system) {
            playerWhy_ = "there is no player system";
        } else {
            player_ = detail::PlayerOf(system);
            if (!player_) playerWhy_ = "there is no player";
        }
    }
    why = playerWhy_;
    return player_.get();
}

bool Frame::EntityId(std::uint64_t& id, std::string& why) {
    void* player = Player(why);
    if (!player) return false;
    if (!idRead_) {
        idRead_ = true;
        void* fn = rtti::Function(rtti::ClassOf(player), "GetEntityID");
        if (!fn) throw std::runtime_error("the player has no GetEntityID");
        Value v;
        rtti::Call(player, fn, v.bytes, {});
        std::memcpy(&id_, v.bytes, 8);
    }
    id = id_;
    return true;
}

void* Frame::Definition(const std::string& def, std::string& why) {
    if (!defsTried_) {
        defsTried_ = true;
        void* fn = rtti::GlobalFunction("GetAllBlackboardDefs");
        if (!fn) throw std::runtime_error("there is no global GetAllBlackboardDefs");
        defs_ = rtti::CallForHandle(nullptr, fn, {});
    }
    if (!defs_) {
        why = "GetAllBlackboardDefs gave nothing";
        return nullptr;
    }
    const rtti::Property p = rtti::FindProperty(rtti::ClassOf(defs_.get()), def);
    if (!p.type) {
        why = "the blackboard definitions have no " + def;
        return nullptr;
    }
    if (rtti::TypeKind(p.type) != rtti::Kinds().handle) {
        why = "the blackboard definitions' " + def + " is not a reference to a definition";
        return nullptr;
    }
    return rtti::At(defs_.get(), p);
}

bool Read(Frame& f, const path::Path& p, double& out, std::string& why) {
    Value v;
    const void* type = nullptr;
    const bool board = p.root == path::Path::Root::Blackboard || p.root == path::Path::Root::PlayerBlackboard;
    if (!(board ? ReadBlackboard(f, p, v, type, why) : ReadCall(f, p, v, type, why))) return false;
    if (!value::Decode(TypeOf(type), v.bytes, out, why)) return false;
    if (p.equals) {
        static std::map<std::pair<std::uint64_t, std::uint64_t>, std::int64_t> members;
        const std::pair key{rtti::Name(p.equals->first), rtti::Name(p.equals->second)};
        auto it = members.find(key);
        if (it == members.end()) it = members.emplace(key, rtti::EnumValue(p.equals->first, p.equals->second)).first;
        out = out == static_cast<double>(it->second) ? 1.0 : 0.0;
    }
    return true;
}

}  // namespace uht::red::game
