// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "path.h"

#include <bit>
#include <cctype>
#include <cstring>
#include <stdexcept>

namespace uht::pdb {
namespace {

bool IdentChar(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; }

// The integer `bits` holds as a value of `type`: cut to its size, and signed
// where the type is.
double FromBits(std::uint64_t bits, const Type& type) {
    const std::uint64_t size = type.size ? type.size : 8;
    if (type.kind == Kind::Float) {
        if (size == 8) return std::bit_cast<double>(bits);
        return std::bit_cast<float>(static_cast<std::uint32_t>(bits));
    }
    if (size < 8) bits &= (std::uint64_t{1} << (size * 8)) - 1;
    if (type.kind == Kind::Int && size < 8 && (bits >> (size * 8 - 1)) & 1) bits |= ~((std::uint64_t{1} << (size * 8)) - 1);
    if (type.kind == Kind::Int) return static_cast<double>(static_cast<std::int64_t>(bits));
    if (type.kind == Kind::Bool) return bits ? 1.0 : 0.0;
    return static_cast<double>(bits);
}

class Parser {
public:
    explicit Parser(const std::string& text) : s_(text) {}

    void Skip() {
        while (at_ < s_.size() && std::isspace(static_cast<unsigned char>(s_[at_]))) ++at_;
    }
    bool Eat(char c) {
        Skip();
        if (at_ < s_.size() && s_[at_] == c) return ++at_, true;
        return false;
    }
    bool Done() {
        Skip();
        return at_ == s_.size();
    }
    std::string Ident(bool qualified) {
        Skip();
        const std::size_t from = at_;
        for (;;) {
            while (at_ < s_.size() && IdentChar(s_[at_])) ++at_;
            if (qualified && at_ + 2 < s_.size() && s_[at_] == ':' && s_[at_ + 1] == ':' && IdentChar(s_[at_ + 2])) {
                at_ += 2;
                continue;
            }
            break;
        }
        if (at_ == from) Fail("a name");
        return s_.substr(from, at_ - from);
    }
    std::uint64_t Integer() {
        Skip();
        const bool negative = at_ < s_.size() && s_[at_] == '-';
        if (negative) ++at_;
        const std::size_t from = at_;
        const bool hex = at_ + 1 < s_.size() && s_[at_] == '0' && (s_[at_ + 1] == 'x' || s_[at_ + 1] == 'X');
        if (hex) at_ += 2;
        while (at_ < s_.size() && (hex ? std::isxdigit(static_cast<unsigned char>(s_[at_])) : std::isdigit(static_cast<unsigned char>(s_[at_]))))
            ++at_;
        if (at_ == from + (hex ? 2 : 0)) Fail("a number");
        const std::uint64_t v = std::stoull(s_.substr(from, at_ - from), nullptr, hex ? 16 : 10);
        return negative ? ~v + 1 : v;
    }
    std::uint64_t Literal() {
        Skip();
        if (s_.compare(at_, 4, "true") == 0 && (at_ + 4 == s_.size() || !IdentChar(s_[at_ + 4]))) return at_ += 4, 1;
        if (s_.compare(at_, 5, "false") == 0 && (at_ + 5 == s_.size() || !IdentChar(s_[at_ + 5]))) return at_ += 5, 0;
        return Integer();
    }
    std::size_t At() const { return at_; }
    bool AtName() {
        Skip();
        return at_ < s_.size() && (std::isalpha(static_cast<unsigned char>(s_[at_])) || s_[at_] == '_');
    }
    [[noreturn]] void Fail(const char* wanted) const {
        throw std::runtime_error("path \"" + s_ + "\": expected " + wanted + " at character " + std::to_string(at_ + 1));
    }

private:
    const std::string& s_;
    std::size_t at_ = 0;
};

}  // namespace

Path Path::Parse(const std::string& text) {
    Path p;
    p.text_ = text;
    Parser in(p.text_);
    p.root_ = in.Ident(true);
    if (p.root_.size() > 3 && p.root_.compare(0, 3, "arg") == 0 &&
        p.root_.find_first_not_of("0123456789", 3) == std::string::npos)
        p.arg_ = std::stoi(p.root_.substr(3));
    if (in.Eat('(')) {
        if (p.arg_ >= 0) in.Fail("a member, not a call, after an argument");
        p.call_ = true;
        if (!in.Eat(')')) {
            do p.args_.push_back(in.Literal());
            while (in.Eat(','));
            if (!in.Eat(')')) in.Fail("')'");
        }
    }
    while (!in.Done()) {
        if (in.Eat('.')) {
            p.steps_.push_back({in.Ident(false), 0});
        } else if (in.Eat('[')) {
            if (in.AtName()) {
                std::string name = in.Ident(false);
                p.steps_.push_back({"", 0, std::move(name), in.At()});
            } else {
                p.steps_.push_back({"", in.Integer()});
            }
            if (!in.Eat(']')) in.Fail("']'");
        } else {
            in.Fail("'.', '[' or the end");
        }
    }
    return p;
}

Bound Path::Bind(const Symbols& symbols, const std::vector<Type>& hookParams) const {
    const auto fail = [&](const std::string& why) { return std::runtime_error("path \"" + text_ + "\": " + why); };
    Bound b;
    b.text_ = text_;
    Type type;
    bool isValue = true;  // the current place is a value (an argument, a return) rather than memory
    try {
        if (arg_ >= 0) {
            if (static_cast<std::size_t>(arg_) >= hookParams.size())
                throw fail("the hooked function takes " + std::to_string(hookParams.size()) + " arguments");
            b.root_ = Bound::Root::Arg;
            b.arg_ = arg_;
            type = hookParams[static_cast<std::size_t>(arg_)];
        } else {
            const Symbol sym = symbols.Find(root_);
            b.address_ = sym.address;
            if (call_) {
                if (!sym.function) throw fail(root_ + " is data, not a function");
                const std::vector<Type> params = symbols.Params(sym.type);
                if (params.size() != args_.size())
                    throw fail(root_ + " takes " + std::to_string(params.size()) + " arguments, given " + std::to_string(args_.size()));
                if (params.size() > 4) throw fail("a call takes at most four arguments");
                for (const Type& p : params)
                    if (!IsInteger(p.kind)) throw fail(root_ + " takes a " + p.name + "; only integers, bools and pointers can be passed");
                b.root_ = Bound::Root::Call;
                b.args_ = args_;
                b.returns_ = symbols.Target(sym.type);
                if (!IsNumber(b.returns_)) throw fail(root_ + " returns " + b.returns_.name + ", not a number or a pointer");
                type = b.returns_;
            } else {
                if (sym.function) throw fail(root_ + " is a function; call it as " + root_ + "()");
                b.root_ = Bound::Root::Global;
                type = sym.type;
                isValue = false;
                b.hops_.push_back({false, 0});
            }
        }
        std::size_t shown = 0;  // what the enumerators' values add to the text so far
        for (std::size_t i = 0; i < steps_.size(); ++i) {
            if (b.bitWidth_) throw fail("a bitfield has no members");
            Step step = steps_[i];
            if (!step.indexName.empty()) {
                const std::int64_t index = symbols.Constant(step.indexName);
                if (index < 0) throw fail(step.indexName + " is " + std::to_string(index) + ", not an index");
                step.index = static_cast<std::uint64_t>(index);
                const std::string value = " = " + std::to_string(index);
                b.text_.insert(step.indexEnd + shown, value);
                shown += value.size();
            }
            if (type.kind == Kind::Pointer) {
                const Type target = symbols.Target(type);
                if (step.member.empty()) {
                    b.hops_.push_back({true, step.index * target.size});
                    type = target;
                } else {
                    const Member m = symbols.FindMember(target, step.member);
                    b.hops_.push_back({true, m.offset});
                    type = m.type;
                    b.bitPosition_ = m.bitPosition, b.bitWidth_ = m.bitWidth;
                }
                isValue = false;
                continue;
            }
            if (isValue) throw fail("cannot take a member of the " + type.name + " a call or argument returns by value");
            if (step.member.empty()) {
                if (type.kind != Kind::Array) throw fail(type.name + " is not an array or a pointer");
                const Type element = symbols.Target(type);
                if (step.index >= symbols.Count(type))
                    throw fail("index " + std::to_string(step.index) + " is past the array's " + std::to_string(symbols.Count(type)));
                b.hops_.back().offset += step.index * element.size;
                type = element;
            } else {
                const Member m = symbols.FindMember(type, step.member);
                b.hops_.back().offset += m.offset;
                type = m.type;
                b.bitPosition_ = m.bitPosition, b.bitWidth_ = m.bitWidth;
            }
        }
    } catch (const std::runtime_error& e) {
        const std::string what = e.what();
        if (what.rfind("path \"", 0) == 0) throw;
        throw fail(what);
    }
    b.leaf_ = type;
    return b;
}

void Bound::SetArg(std::uint64_t* args, double v) const {
    if (leaf_.kind != Kind::Float) throw std::logic_error("path " + text_ + " is not a float argument");
    if (leaf_.size == 8) args[arg_] = std::bit_cast<std::uint64_t>(v);
    else args[arg_] = (args[arg_] & ~std::uint64_t{0xffffffff}) | std::bit_cast<std::uint32_t>(static_cast<float>(v));
}

std::uint64_t Bound::RootValue(const std::uint64_t* args) const {
    if (root_ == Root::Arg) {
        if (!args) throw std::logic_error("path " + text_ + " read outside the hook whose argument it names");
        return args[arg_];
    }
    using Fn = std::uint64_t (*)(std::uint64_t, std::uint64_t, std::uint64_t, std::uint64_t);
    std::uint64_t a[4] = {};
    for (std::size_t i = 0; i < args_.size(); ++i) a[i] = args_[i];
    return reinterpret_cast<Fn>(address_)(a[0], a[1], a[2], a[3]);
}

std::optional<std::uintptr_t> Bound::Address(const cameraunlock::memory::Memory& mem, const std::uint64_t* args) const {
    std::uintptr_t at = 0;
    std::size_t first = 0;
    if (root_ == Root::Global) {
        at = address_ + hops_.front().offset;
        first = 1;
    } else {
        if (hops_.empty()) return std::nullopt;
        // A value root's first hop follows the pointer the value is.
        at = static_cast<std::uintptr_t>(RootValue(args));
        if (!at) return std::nullopt;
        at += hops_.front().offset;
        first = 1;
    }
    for (std::size_t i = first; i < hops_.size(); ++i) {
        if (hops_[i].deref) {
            std::uintptr_t next = 0;
            if (!mem.Get(at, next) || !next) return std::nullopt;
            at = next;
        }
        at += hops_[i].offset;
    }
    return at;
}

void Bound::RequireNumber() const {
    if (!IsNumber(leaf_)) throw std::runtime_error("path \"" + text_ + "\" is a " + leaf_.name + ", not a number, bool or pointer");
}

std::optional<double> Bound::Number(const cameraunlock::memory::Memory& mem, const std::uint64_t* args) const {
    if (root_ != Root::Global && hops_.empty()) {
        if (root_ == Root::Call && leaf_.kind == Kind::Float) {
            std::uint64_t a[4] = {};
            for (std::size_t i = 0; i < args_.size(); ++i) a[i] = args_[i];
            if (leaf_.size == 8)
                return reinterpret_cast<double (*)(std::uint64_t, std::uint64_t, std::uint64_t, std::uint64_t)>(address_)(a[0], a[1], a[2], a[3]);
            return reinterpret_cast<float (*)(std::uint64_t, std::uint64_t, std::uint64_t, std::uint64_t)>(address_)(a[0], a[1], a[2], a[3]);
        }
        return FromBits(RootValue(args), leaf_);
    }
    const std::optional<std::uintptr_t> at = Address(mem, args);
    if (!at) return std::nullopt;
    return ReadNumber(mem, *at, leaf_, bitPosition_, bitWidth_);
}

ThreeFloats LayOutThree(const Symbols& s, const Type& type, const std::string& what) {
    ThreeFloats out;
    Type element;
    if (type.kind == Kind::Array) {
        element = s.Target(type);
        if (s.Count(type) != 3) throw std::runtime_error(what + " is an array of " + std::to_string(s.Count(type)) + ", not 3");
        for (int i = 0; i < 3; ++i) out.offset[i] = static_cast<std::uint64_t>(i) * element.size;
    } else if (type.kind == Kind::Struct) {
        const char* names[3] = {"x", "y", "z"};
        for (int i = 0; i < 3; ++i) {
            const Member m = s.FindMember(type, names[i]);
            if (i && m.type.kind != element.kind) throw std::runtime_error(what + ": x, y and z differ in type");
            element = m.type;
            out.offset[i] = m.offset;
        }
    } else {
        throw std::runtime_error(what + " is a " + type.name + ", not three floats");
    }
    if (element.kind != Kind::Float) throw std::runtime_error(what + " holds " + element.name + ", not floats");
    out.doubles = element.size == 8;
    return out;
}

bool LoadThree(const cameraunlock::memory::Memory& mem, std::uintptr_t at, const ThreeFloats& layout, double out[3]) {
    for (int i = 0; i < 3; ++i) {
        if (layout.doubles) {
            if (!mem.Get(at + layout.offset[i], out[i])) return false;
        } else {
            float f = 0;
            if (!mem.Get(at + layout.offset[i], f)) return false;
            out[i] = f;
        }
    }
    return true;
}

void StoreThree(void* at, const ThreeFloats& layout, const double v[3]) {
    auto* bytes = static_cast<unsigned char*>(at);
    for (int i = 0; i < 3; ++i) {
        if (layout.doubles) {
            std::memcpy(bytes + layout.offset[i], &v[i], sizeof(double));
        } else {
            const float f = static_cast<float>(v[i]);
            std::memcpy(bytes + layout.offset[i], &f, sizeof(float));
        }
    }
}

std::optional<double> ReadNumber(const cameraunlock::memory::Memory& mem, std::uintptr_t address, const Type& type, std::uint32_t bitPosition,
                                 std::uint32_t bitWidth) {
    if (type.kind == Kind::Float) {
        if (type.size == 8) {
            double d = 0;
            if (!mem.Get(address, d)) return std::nullopt;
            return d;
        }
        float f = 0;
        if (!mem.Get(address, f)) return std::nullopt;
        return f;
    }
    if (!IsInteger(type.kind) || type.size == 0 || type.size > 8) return std::nullopt;
    std::uint64_t bits = 0;
    if (!mem.Read(address, &bits, static_cast<std::size_t>(type.size))) return std::nullopt;
    if (bitWidth) {
        bits = (bits >> bitPosition) & (bitWidth >= 64 ? ~std::uint64_t{0} : (std::uint64_t{1} << bitWidth) - 1);
        if (type.kind == Kind::Int && (bits >> (bitWidth - 1)) & 1) bits |= ~((std::uint64_t{1} << bitWidth) - 1);
        return type.kind == Kind::Int ? static_cast<double>(static_cast<std::int64_t>(bits)) : static_cast<double>(bits);
    }
    return FromBits(bits, type);
}

}  // namespace uht::pdb
