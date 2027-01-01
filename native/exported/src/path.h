// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

#include "exports.h"

// Where a profile reads something from, written in exported names:
//
//   root   argN                     the hooked function's argument N; arg0 is `this`
//                                   for a member function
//          Name                     an exported variable: a pointer or a number reads
//                                   its value, a class or struct gives its address
//          Name(1, "a")             an exported static or global function, called
//          instance(Class)          the object Class's exported constructor is run on
//                                   as a static global (CRenderDevice's Device)
//          global(Function)         the global an exported function reads first
//          copy(arg0[Class::Getter])
//                                   where the hooked function copies the three floats
//                                   of its own member: the global its code stores them
//                                   in ([[copy]] only)
//          wrap(path)               an interface handle around the object `path`
//                                   gives, the way Chrome hands its IGame and
//                                   IBaseCamera to callers; the slot the object
//                                   sits in is the one the first call's code
//                                   loads through `this`
//          view.zoom                the drawn FOV against the reference, in tangents
//          view.zoomed              view.zoom below 0.95 (the sights or a scope)
//          view.fov                 the FOV the view is drawn at, degrees
//   step   .Class::Method(1, "a")   an exported member function, called on the value
//          [Class::Getter]          the member an exported getter reads: the address
//                                   of the field, through any pointer it follows
//          +0x10                    the address 0x10 on
//          -0x10                    the address 0x10 back: from a member to the
//                                   object holding it
//          +[Name] -[Name]          the same by the offset a [[member]] finds
//          ->0x10                   the pointer at 0x10 on
//          ->[Name]                 the same by the offset a [[member]] finds
//   end    :u8 :u16 :u32 :u64 :i8 :i16 :i32 :i64 :f32 :f64 :bool :ptr
//                                   the value at the address, read as that type
//          &0x20                    the integer masked
//          &[Name]                  the same by the mask a [[member]] finds
//          ~menu                    1 when the C string the pointer gives holds
//                                   `menu` in any case, else 0: a level's name
//
// A Name is a qualified C++ name ("ILevel::IsLoading", "g_pGameLevel") or the
// decorated one, which an overloaded name needs; a function the modules do not
// export is a [[symbol]] the profile finds in their code.
//
// A call's arguments are integers, or text in double quotes for a parameter
// that takes a string: a `char const *` is handed the text, and Chrome's
// `ttl::string_base<char> const &`, which is one pointer to its characters
// (as Dying Light 2's engine compares two, engine_x64_rwdi.dll+0x195E80), the
// address of a word holding that pointer. A quote cannot be passed.
namespace uht::exported {

enum class ReadAs { None, U8, U16, U32, U64, I8, I16, I32, I64, F32, F64, Bool, Ptr };

struct Arg {
    std::int64_t value = 0;
    std::optional<std::string> text;
};

struct Step {
    enum class Op { Call, Member, Add, Deref };
    Op op = Op::Call;
    std::string name;                // Call, Member; Add by a [[member]]
    std::vector<Arg> args;           // Call
    std::int64_t offset = 0;         // Add, Deref
    bool back = false;               // Add by a [[member]]: its offset taken off
};

struct Path {
    enum class Root { Arg, Symbol, Call, Instance, Global, View, Wrap, Copy };
    Root root = Root::Symbol;
    int arg = 0;
    std::string name;                // Symbol, Call, Instance, Global, View
    std::vector<Arg> args;           // Call
    std::shared_ptr<Path> inner;     // Wrap, Copy
    std::vector<Step> steps;
    ReadAs read = ReadAs::None;
    std::optional<std::uint64_t> mask;
    std::string maskName;  // &[Name]: the mask a [[member]] finds
    std::string contains;  // ~word
    std::string text;
};

// Throws std::invalid_argument naming what is wrong.
Path ParsePath(const std::string& text);

// A value on its way along a path: a number's bits (a float's in the low 32,
// a double's in all 64) and what it is.
struct Value {
    std::uint64_t bits = 0;
    Kind kind = Kind::Other;
    int size = 8;
};
double AsNumber(const Value& v);

// The most arguments, `this` included, a path passes to a function it calls:
// as many as a hook takes (hooks::kArgs).
constexpr std::size_t kPathCallArgs = 8;

// A function a bound path calls, with what its signature says.
struct Callee {
    std::uintptr_t address = 0;
    std::string name;
    Type returns;
    std::vector<Type> params;  // `this` first for a member
};

// What a bound path needs while the game runs.
struct Runtime {
    const cameraunlock::memory::Memory* mem = nullptr;
    // Calls `c` with `args` (`this` first for a member); nothing when the
    // object a member is called on does not read.
    std::function<std::optional<std::uint64_t>(const Callee& c, std::span<const std::uint64_t> args)> call;
    // The hooked function's arguments, when evaluated inside a hook.
    const std::uint64_t* hookArgs = nullptr;
    std::size_t hookArgCount = 0;
    // view.zoom, view.zoomed, view.fov.
    std::function<std::optional<double>(const std::string& name)> view;
};

// Something a path finds in the game's code or RTTI that this build does not
// give exactly one answer for: a [[symbol]], a [[member]], copy(), what a
// [Getter] reads, global() or instance(). What needs it is turned off; the
// message says which step found what.
struct Undiscovered : std::runtime_error {
    using std::runtime_error::runtime_error;
};

// What binding reads the modules with. The callbacks throw Undiscovered when
// a [[symbol]] or [[member]] is not found in this build.
struct Binder {
    const Exports* exports = nullptr;
    const cameraunlock::memory::Memory* mem = nullptr;
    // The types of the hooked function's parameters, `this` first, when the
    // path is read inside a hook; empty outside one.
    std::vector<Type> hookParams;
    // A name: the [[symbol]] the profile finds by it, else an export.
    std::function<Symbol(const std::string& name)> find;
    // The offset a [[member]] finds.
    std::function<std::int64_t(const std::string& name)> member;
    // Where the hooked function copies the three floats at this + member, for
    // copy(); empty where nothing is hooked that copies the camera.
    std::function<std::uintptr_t(std::int64_t member)> copied;
    // Static instances of a class, found from its exported constructors.
    std::function<std::vector<std::uintptr_t>(const std::vector<Symbol>& ctors)> instances;
    // Exported functions a name may stand for, for instance(): every
    // constructor of the class.
    std::function<std::vector<Symbol>(const std::string& klass)> constructors;
};

class BoundPath {
public:
    BoundPath() = default;
    // Resolves every name in `path` against the modules. Throws Undiscovered,
    // or std::runtime_error for a profile error, with the path and what does
    // not bind.
    BoundPath(const Path& path, const Binder& binder);

    const Path& Of() const { return path_; }
    // What the path ends in: an address (with no read) or a value.
    Kind Result() const { return result_; }
    bool EndsAtAddress() const { return endsAtAddress_; }

    // Nothing when a pointer on the way is null, a read fails or a member call's object does not read.
    std::optional<Value> Evaluate(const Runtime& rt) const;
    std::optional<double> Number(const Runtime& rt) const;
    // The address the path ends at; nothing as Evaluate.
    std::optional<std::uintptr_t> Address(const Runtime& rt) const;

    // Lines describing what each name bound to, for the log.
    std::vector<std::string> Describe() const;

    // For arg0 followed only by members and offsets: where it ends from arg0.
    std::optional<std::int64_t> OffsetFromThis() const;

private:
    // A text argument, where its call is handed it: the characters, and the
    // word holding their address for a string passed by reference.
    struct Text {
        std::string chars;
        std::uintptr_t word = 0;
    };
    // A call's arguments after `this`, as passed; text kept alive here.
    struct BoundArgs {
        std::vector<std::uint64_t> values;
        std::vector<std::shared_ptr<Text>> texts;
    };
    struct BoundStep {
        Step::Op op = Step::Op::Call;
        Callee callee;
        BoundArgs args;
        std::vector<std::int64_t> chain;  // Member: pointers followed, then the field
        std::int64_t offset = 0;
    };
    // What the constructor binds with (path.cpp); it binds the root, then
    // each step, carrying what the path holds so far: its kind, and whether
    // it is an address rather than a value read.
    struct Binding;
    void BindHandle(const Binding& bind);
    void BindRoot(const Binding& bind, Kind& cur, bool& address);
    BoundStep BindStep(const Binding& bind, const Step& step, Kind& cur, bool& address);

    Path path_;
    std::uintptr_t rootAddress_ = 0;  // Symbol, Instance, Global, Copy, or a handle getter that reads a global
    Type rootType_;                   // Symbol
    Callee rootCall_;                 // Call
    BoundArgs rootArgs_;              // Call
    Kind rootKind_ = Kind::Other;     // Arg
    std::shared_ptr<BoundPath> inner_;              // Wrap
    // Wrap: the handle the steps after it are handed, with the object at the
    // slot the first call after wrap() reads through this.
    mutable std::vector<std::uintptr_t> wrapper_;
    std::size_t wrapSlot_ = 0;
    std::vector<BoundStep> steps_;
    std::optional<std::uint64_t> mask_;  // the '&' mask, bound
    Kind result_ = Kind::Other;
    bool endsAtAddress_ = false;
    std::vector<std::string> described_;
};

}  // namespace uht::exported
