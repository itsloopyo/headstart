// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <stdexcept>
#include <string>
#include <variant>

#include "check.h"
#include "member_path.h"

namespace {

using uht::test::Throws;
using uht::unity::MemberPath;
using uht::unity::TypeRef;

void Roots() {
    const MemberPath backend = MemberPath::Parse("$camera.isActiveAndEnabled");
    CHECK(backend.root == MemberPath::Root::Backend && backend.rootName == "camera");
    CHECK(backend.members.size() == 1 && backend.members[0].name == "isActiveAndEnabled" && !backend.members[0].call);

    const MemberPath find = MemberPath::Parse("find(Game.PlayerCharacter).WorldCamera");
    CHECK(find.root == MemberPath::Root::Find && find.rootType.Text() == "Game.PlayerCharacter");
    CHECK(find.members.size() == 1 && find.members[0].name == "WorldCamera");

    // A static root keeps every name: which of them name the type is settled in game.
    const MemberPath stat = MemberPath::Parse("TheForest.Utils.LocalPlayer.IsInWorld");
    CHECK(stat.root == MemberPath::Root::Static && stat.rootNames.size() == 4 && stat.members.size() == 4);
}

void Calls() {
    const MemberPath p = MemberPath::Parse("Mgr.Instance.Get(3, 2.5, \"a b\", true, typeof(UnityEngine.Camera)).x");
    CHECK(p.rootNames.size() == 3);  // the names stop at the first call
    const auto& args = p.members[2].arguments;
    CHECK(p.members[2].call && args.size() == 5);
    CHECK(std::get<int>(args[0]) == 3 && std::get<double>(args[1]) == 2.5 && std::get<std::string>(args[2]) == "a b");
    CHECK(std::get<bool>(args[3]) && std::get<TypeRef>(args[4]).Text() == "UnityEngine.Camera");
    CHECK(MemberPath::Parse("Equip.GetEquipmentAction()").members[1].arguments.empty());
    CHECK(MemberPath::Parse("List<int, Foo.Bar>.Instance").members[0].hasGeneric);
}

void Refusals() {
    CHECK(Throws([] { MemberPath::Parse(""); }));
    CHECK(Throws([] { MemberPath::Parse("LonelyType"); }));
    CHECK(Throws([] { MemberPath::Parse("A.b("); }));
    CHECK(Throws([] { MemberPath::Parse("A.b)"); }));
    CHECK(Throws([] { MemberPath::Parse("$"); }));
    CHECK(Throws([] { MemberPath::Parse("find(A"); }));
}

// What Parse says is wrong, word for word.
std::string Error(const std::string& text) {
    try {
        MemberPath::Parse(text);
    } catch (const std::invalid_argument& e) {
        return e.what();
    }
    return {};
}

void Arguments() {
    const MemberPath numbers = MemberPath::Parse("A.b(-3, +2, -1.5, 0.25)");
    const auto& n = numbers.members[1].arguments;
    CHECK(n.size() == 4 && std::get<int>(n[0]) == -3 && std::get<int>(n[1]) == 2 && std::get<double>(n[2]) == -1.5 &&
          std::get<double>(n[3]) == 0.25);
    CHECK(MemberPath::Parse("A.b( 1 , false )").members[1].arguments.size() == 2);
    CHECK(!std::get<bool>(MemberPath::Parse("A.b(false)").members[1].arguments[0]));
    CHECK(std::get<std::string>(MemberPath::Parse("A.b(\"\")").members[1].arguments[0]).empty());
    const MemberPath typed = MemberPath::Parse("A.b(typeof(List< Foo.Bar , Map<int,Baz> >))");
    const TypeRef& generic = std::get<TypeRef>(typed.members[1].arguments[0]);
    CHECK(generic.Text() == "List<Foo.Bar,Map<int,Baz>>" && generic.names.size() == 1 && generic.arguments.size() == 2 &&
          generic.arguments[0].names.size() == 2);
    CHECK(Error("A.b(x)") == "'A.b(x)': expected an argument at 4");
    CHECK(Error("A.b(1 2)") == "'A.b(1 2)': expected ',' or ')' at 6");
    CHECK(Error("A.b(\"open)") == "'A.b(\"open)': expected '\"' at 10");
    CHECK(Error("A.b(typeof(Foo)") == "'A.b(typeof(Foo)': expected ',' or ')' at 15");
    CHECK(Error("A.b(typeof(Foo") == "'A.b(typeof(Foo': expected ')' at 14");
    CHECK(Error("A.b(1,") == "'A.b(1,': expected an argument at 6");
}

void Shapes() {
    const MemberPath chain = MemberPath::Parse("$player.cameras.Get(1).transform");
    CHECK(chain.members.size() == 3 && chain.members[1].call && !chain.members[2].call && chain.rootNames.empty() &&
          chain.text == "$player.cameras.Get(1).transform");
    CHECK(MemberPath::Parse("$camera").members.empty());
    const MemberPath find = MemberPath::Parse("find(Pool<Enemy>).Count");
    CHECK(find.rootType.names.size() == 1 && find.rootType.arguments.size() == 1 && find.rootType.Text() == "Pool<Enemy>");
    CHECK(MemberPath::Parse("find(Player)").members.empty());
    // A static root's names stop at a generic type as they do at a call.
    const MemberPath generic = MemberPath::Parse("Game.Singleton<Hud>.Instance.cross");
    CHECK(generic.rootNames.size() == 2 && generic.members.size() == 4 && generic.members[1].hasGeneric &&
          generic.members[1].generic.size() == 1 && !generic.members[0].hasGeneric);
    CHECK(MemberPath::Parse("Outer+Inner.List`1.x_1").members[0].name == "Outer+Inner");
    CHECK(uht::unity::Dotted({"A", "B", "C"}, 2) == "A.B" && uht::unity::Dotted({"A"}, 1) == "A" && uht::unity::Dotted({"A"}, 0).empty());
    CHECK(Error("") == "an empty path");
    CHECK(Error("LonelyType") == "'LonelyType' names no member after its type");
    CHECK(Error("A.b)") == "'A.b)': unexpected ')' at 3");
    CHECK(Error("A.b c") == "'A.b c': unexpected ' ' at 3");
    CHECK(Error("A..b") == "'A..b': expected a name at 2");
    CHECK(Error("$") == "'$': expected a name at 1");
    CHECK(Error("find(A") == "'find(A': expected ')' at 6");
    CHECK(Error("find(A<B).x") == "'find(A<B).x': expected '>' at 8");
}

}  // namespace

void RunPathTests() {
    Roots();
    Calls();
    Refusals();
    Arguments();
    Shapes();
}
