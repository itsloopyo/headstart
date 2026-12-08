// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

#include <cameraunlock/unreal/ue_reflection.h>

// Dotted walks through live objects by reflected name, for the values a game
// profile gates on: "pawn.bIsDead", "pawn.CurrentWeapon.bAiming",
// "game_mode.IsLoading()". A segment names a property of whatever the walk
// holds, or with "()" a UFunction called through ProcessEvent with its
// parameters zeroed, for its return value or, as "Name(Param)", for the out
// parameter Param. "{bIsDead|bDead}" takes the first name the object has.
// Names resolve against the live object's own class, so a Blueprint
// subclass's properties are found. An array property reads as its element
// count.
//
// Objects can also be found by class rather than by name. "[CameraComponent]"
// is the first object property, most derived class first, whose value is of
// that class. "<InputComponent>" is a live object of that class whose outer is
// the object the walk holds, and as a root, "<ConversationWidget_C>", any live
// object of that class. "<SkeletalMeshComponent@Hair>" takes only one so
// named. A class pattern matches any class in the object's chain, with a
// leading or trailing '*' matching any run.
namespace uht::ue {

namespace cu = ::cameraunlock::unreal;

struct Value {
    enum class Kind { Bool, Int, Real, Object } kind = Kind::Int;
    std::int64_t i = 0;
    double real = 0;
    std::uintptr_t object = 0;

    bool Truthy() const;
    std::string ToString() const;
};

struct Path {
    struct Segment {
        enum class Step { Property, Call, Holder, Owned };
        Step step = Step::Property;
        std::vector<std::string> names;  // Property: one, or the alternatives of {a|b}. Others: the one name or pattern.
        std::string out;                 // the out parameter a call is read for; empty for ReturnValue
        // "Name[n]": element n of the array property Name (UE3 only); -1 for none.
        int index = -1;
        // Property: "Name:ObjectProperty" takes only a property of that type,
        // for a Blueprint class with near-named members of other types (Voices
        // of the Void's mainPlayer_C has NewVar_5, an ObjectProperty, beside
        // NewVar_0, a BoolProperty). Empty takes the first of the name.
        std::string type;
        // Owned: "<Class@Name>" takes only an object whose own name matches Name
        // (Hogwarts Legacy's hair, SkeletalMeshComponent "Hair" beside Shoes,
        // Socks and the rest under the player's Customization). Empty takes any.
        std::string objectName;
    };
    std::string text;
    std::string root;      // a root's name, or the class pattern of "<Class>"
    bool anyRoot = false;  // "<Class>": any live object of the class
    std::vector<Segment> segments;
};

// Throws std::invalid_argument naming what is wrong with `text`.
Path ParsePath(const std::string& text);

class PathReader {
public:
    // Calls `function` on `object` with a zeroed parameter block of `size`
    // bytes, which it fills in place.
    using Invoke = std::function<void(std::uintptr_t object, std::uintptr_t function, std::uint8_t* params)>;
    // Milliseconds from any fixed point.
    using Clock = std::function<double()>;

    // A search of the object array for a live object by class reads this many
    // slots a call and carries on from there on the next, so no one frame pays
    // for the whole array. A pass that found none is not begun again for
    // kSearchAgainMs.
    static constexpr std::int32_t kSearchSlice = 16384;
    static constexpr double kSearchAgainMs = 1000.0;

    PathReader(const cu::Reflection& refl, Invoke invoke, Clock now)
        : refl_(refl), invoke_(std::move(invoke)), now_(std::move(now)) {}

    // The value at the end of `path`, walked from `root` (ignored for a
    // "<Class>" root). nullopt with `why` when a link is null or a name does
    // not resolve on the object it meets; `missing`, when given, says which.
    std::optional<Value> Read(const Path& path, std::uintptr_t root, std::string& why, bool* missing = nullptr);

private:
    std::optional<Value> ReadProperty(const cu::Field& f, const cameraunlock::memory::Memory& values, std::uintptr_t container,
                                      std::string& why) const;
    // What the function a call segment names hands back, called on `object`
    // of class `cls`. nullopt with `why`; `absent` is set when the class has no
    // such function or the function no such parameter.
    std::optional<Value> Call(std::uintptr_t object, std::uintptr_t cls, const Path::Segment& seg, std::string& why,
                              bool& absent);
    std::uintptr_t FindFunction(std::uintptr_t cls, const std::string& name);
    // The cached answer, which stays where it is for the reader's life.
    const std::optional<cu::Field>& FindProperty(std::uintptr_t type, const std::string& name, const std::string& propertyType);
    using MatchCache = std::unordered_map<std::uintptr_t, bool>;
    bool ClassMatches(std::uintptr_t cls, const std::string& pattern, MatchCache& cache) const;
    bool Live(std::uintptr_t obj) const;
    std::uintptr_t Holder(std::uintptr_t object, const std::string& pattern);
    std::uintptr_t Owned(std::uintptr_t outer, const std::string& pattern, const std::string& name = {});

    struct Search {
        std::uintptr_t found = 0;
        std::optional<double> passBegan;
        std::int32_t next = 0;  // the slot the pass in progress reads next; 0 between passes
    };

    const cu::Reflection& refl_;
    Invoke invoke_;
    Clock now_;
    // Transparent, so a lookup by the names a path holds copies none of them.
    std::map<std::tuple<std::uintptr_t, std::string, std::string>, std::optional<cu::Field>, std::less<>> properties_;
    std::map<std::tuple<std::uintptr_t, std::string>, std::uintptr_t, std::less<>> functions_;
    std::map<std::tuple<std::uintptr_t, std::string>, std::int32_t, std::less<>> holders_;  // class, pattern: property offset
    std::map<std::tuple<std::uintptr_t, std::string>, Search, std::less<>> owned_;         // outer (0 for any), pattern and "@name" when asked
    std::map<std::string, MatchCache> classMatches_;  // pattern: class, whether its chain matches
};

}  // namespace uht::ue
