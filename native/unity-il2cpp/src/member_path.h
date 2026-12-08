// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <string>
#include <variant>
#include <vector>

// A reflected path into the game, in the grammar the Mono backend's profiles use
// (managed/UniversalHeadTracking.Unity/Profiles/MemberPath.cs):
//
//   path   := root ('.' member)*
//   root   := '$' name                 the backend's own objects ($camera)
//           | 'find(' type ')'         the first live object of a Unity type
//           | type                     static members of a game type
//   type   := dotted.name ('<' type (',' type)* '>')?
//   member := name ('(' (arg (',' arg)*)? ')')?
//   arg    := number | "string" | true | false | 'typeof(' type ')'
//
// A dotted static root is cut into a type and its members once types are loaded:
// the longest prefix of the names that is a type. Parsing needs no game.
namespace uht::unity {

// The first `count` of `names`, joined by dots.
std::string Dotted(const std::vector<std::string>& names, std::size_t count);

struct TypeRef {
    std::vector<std::string> names;
    std::vector<TypeRef> arguments;
    std::string Text() const;
};

using Argument = std::variant<int, double, bool, std::string, TypeRef>;

struct Member {
    std::string name;
    bool call = false;
    std::vector<Argument> arguments;
    // A type's generic arguments, only on a static root's last name.
    std::vector<TypeRef> generic;
    bool hasGeneric = false;
};

struct MemberPath {
    enum class Root { Backend, Find, Static };
    std::string text;
    Root root = Root::Static;
    std::string rootName;                // $name
    TypeRef rootType;                    // find(T)
    std::vector<std::string> rootNames;  // the dotted names a static root is cut from
    std::vector<Member> members;         // after the root; for a static root, every name

    // Throws std::invalid_argument saying what is wrong and where.
    static MemberPath Parse(const std::string& text);
};

}  // namespace uht::unity
