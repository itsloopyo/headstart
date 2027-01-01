// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "path.h"

#include <algorithm>
#include <bit>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <stdexcept>

#include "code.h"

namespace uht::exported {
namespace {

bool NameEnd(const std::string& t, std::size_t i) {
    const char c = t[i];
    if (c == '.' || c == '(' || c == ')' || c == '[' || c == ']' || c == '+' || c == '&' || c == ',' || c == ' ' || c == '~') return true;
    if (c == '-' && i + 1 < t.size() && t[i + 1] == '>') return true;
    if (c == ':') return !(i + 1 < t.size() && t[i + 1] == ':') && !(i > 0 && t[i - 1] == ':');
    return false;
}

struct Parser {
    const std::string& t;
    std::size_t i = 0;

    [[noreturn]] void Fail(const std::string& why) const {
        throw std::invalid_argument("path '" + t + "': " + why + (i < t.size() ? " at '" + t.substr(i) + "'" : ""));
    }
    bool At(const char* s) const { return t.compare(i, std::strlen(s), s) == 0; }
    void Skip() {
        while (i < t.size() && t[i] == ' ') ++i;
    }
    std::string Name() {
        const std::size_t s = i;
        while (i < t.size()) {
            if (NameEnd(t, i)) break;
            ++i;
        }
        if (i == s) Fail("a name is missing");
        return t.substr(s, i - s);
    }
    std::int64_t Int() {
        bool negative = false;
        if (i < t.size() && t[i] == '-') negative = true, ++i;
        std::uint64_t v = 0;
        std::size_t digits = 0;
        if (At("0x") || At("0X")) {
            i += 2;
            while (i < t.size() && std::isxdigit(static_cast<unsigned char>(t[i]))) {
                const char c = static_cast<char>(std::tolower(static_cast<unsigned char>(t[i++])));
                v = v * 16 + static_cast<std::uint64_t>(c <= '9' ? c - '0' : c - 'a' + 10);
                ++digits;
            }
        } else {
            while (i < t.size() && std::isdigit(static_cast<unsigned char>(t[i]))) {
                v = v * 10 + static_cast<std::uint64_t>(t[i++] - '0');
                ++digits;
            }
        }
        if (!digits) Fail("a number is missing");
        return negative ? -static_cast<std::int64_t>(v) : static_cast<std::int64_t>(v);
    }
    std::vector<Arg> Args() {
        if (i >= t.size() || t[i] != '(') Fail("'(' is missing");
        ++i;
        std::vector<Arg> out;
        Skip();
        if (i < t.size() && t[i] == ')') return ++i, out;
        for (;;) {
            Skip();
            Arg a;
            if (i < t.size() && t[i] == '"') {
                const std::size_t s = ++i;
                while (i < t.size() && t[i] != '"') ++i;
                if (i >= t.size()) Fail("the closing '\"' is missing");
                a.text = t.substr(s, i++ - s);
            } else {
                a.value = Int();
            }
            out.push_back(std::move(a));
            Skip();
            if (i < t.size() && t[i] == ')') return ++i, out;
            if (i >= t.size() || t[i] != ',') Fail("',' or ')' is missing");
            ++i;
        }
    }
    std::string Inside(char open, char close) {
        if (i >= t.size() || t[i] != open) Fail(std::string("'") + open + "' is missing");
        const std::size_t s = ++i;
        bool quoted = false;
        for (int depth = 0; i < t.size() && (quoted || t[i] != close || depth > 0); ++i) {
            if (t[i] == '"') quoted = !quoted;
            else if (quoted) continue;
            else if (t[i] == open) ++depth;
            else if (t[i] == close) --depth;
        }
        if (i >= t.size()) Fail(std::string("'") + close + "' is missing");
        return t.substr(s, i++ - s);
    }
};

ReadAs ReadType(const std::string& word) {
    static const std::pair<const char*, ReadAs> kTypes[] = {
        {"u8", ReadAs::U8},   {"u16", ReadAs::U16}, {"u32", ReadAs::U32}, {"u64", ReadAs::U64},   {"i8", ReadAs::I8},
        {"i16", ReadAs::I16}, {"i32", ReadAs::I32}, {"i64", ReadAs::I64}, {"f32", ReadAs::F32},   {"f64", ReadAs::F64},
        {"bool", ReadAs::Bool}, {"ptr", ReadAs::Ptr},
    };
    for (const auto& [name, as] : kTypes)
        if (word == name) return as;
    throw std::invalid_argument("'" + word + "' is not a type (u8 u16 u32 u64 i8 i16 i32 i64 f32 f64 bool ptr)");
}

Type TypeOf(ReadAs as) {
    switch (as) {
        case ReadAs::U8: return {Kind::UInt, 1, "u8"};
        case ReadAs::U16: return {Kind::UInt, 2, "u16"};
        case ReadAs::U32: return {Kind::UInt, 4, "u32"};
        case ReadAs::U64: return {Kind::UInt, 8, "u64"};
        case ReadAs::I8: return {Kind::Int, 1, "i8"};
        case ReadAs::I16: return {Kind::Int, 2, "i16"};
        case ReadAs::I32: return {Kind::Int, 4, "i32"};
        case ReadAs::I64: return {Kind::Int, 8, "i64"};
        case ReadAs::F32: return {Kind::Float, 4, "f32"};
        case ReadAs::F64: return {Kind::Double, 8, "f64"};
        case ReadAs::Bool: return {Kind::Bool, 1, "bool"};
        case ReadAs::Ptr: return {Kind::Pointer, kPointerSize, "ptr"};
        case ReadAs::None: break;
    }
    return {};
}

bool Readable(Kind k) { return IsWord(k) || IsFloat(k); }

// Register or memory bits of a value of type `t`, made exact: a bool from al,
// a narrow integer extended by its sign or not.
Value Typed(std::uint64_t bits, const Type& t) {
    Value v;
    v.kind = t.kind;
    v.size = t.size ? t.size : 8;
    switch (t.kind) {
        case Kind::Bool: v.bits = (bits & 0xFF) != 0; break;
        case Kind::Int:
            if (v.size == 1) v.bits = static_cast<std::uint64_t>(static_cast<std::int64_t>(static_cast<std::int8_t>(bits)));
            else if (v.size == 2) v.bits = static_cast<std::uint64_t>(static_cast<std::int64_t>(static_cast<std::int16_t>(bits)));
            else if (v.size == 4) v.bits = static_cast<std::uint64_t>(static_cast<std::int64_t>(static_cast<std::int32_t>(bits)));
            else v.bits = bits;
            break;
        case Kind::UInt: v.bits = v.size >= 8 ? bits : bits & ((1ull << (8 * v.size)) - 1); break;
        case Kind::Float: v.bits = bits & 0xFFFFFFFFull; break;
        default: v.bits = bits;
    }
    return v;
}

std::optional<Value> ReadTyped(const cameraunlock::memory::Memory& mem, std::uintptr_t at, const Type& t) {
    std::uint64_t bits = 0;
    if (!at || !mem.Read(at, &bits, static_cast<std::size_t>(t.size ? t.size : 8))) return std::nullopt;
    return Typed(bits, t);
}

// The NUL-ended string at `at`, read a page at a time so one that ends just
// before an unmapped page still reads; nothing when it does not end within
// kMaxCString bytes.
constexpr std::size_t kMaxCString = 1024;
std::optional<std::string> ReadCString(const cameraunlock::memory::Memory& mem, std::uintptr_t at) {
    constexpr std::uintptr_t kPage = 0x1000;
    std::string out;
    while (out.size() < kMaxCString) {
        const std::size_t n = static_cast<std::size_t>(std::min<std::uintptr_t>(kPage - (at % kPage), kMaxCString - out.size()));
        char buf[kPage];
        if (!mem.Read(at, buf, n)) return std::nullopt;
        const auto* end = static_cast<const char*>(std::memchr(buf, 0, n));
        if (end) return out.append(buf, static_cast<std::size_t>(end - buf));
        out.append(buf, n);
        at += n;
    }
    return std::nullopt;
}

bool ContainsFolded(const std::string& haystack, const std::string& needle) {
    const auto fold = [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); };
    return std::search(haystack.begin(), haystack.end(), needle.begin(), needle.end(),
                       [&](char a, char b) { return fold(a) == fold(b); }) != haystack.end();
}

std::string Hex(std::uint64_t v) {
    char buf[32];
    snprintf(buf, sizeof(buf), "0x%llx", static_cast<unsigned long long>(v));
    return buf;
}

std::string Where(const Exports& e, std::uintptr_t at) {
    if (const Exports::ModuleInfo* m = e.ModuleOf(at)) return m->name + "+" + Hex(at - m->base);
    return Hex(at);
}

}  // namespace

Path ParsePath(const std::string& text) {
    Parser p{text};
    Path out;
    out.text = text;
    if (text.empty()) p.Fail("it is empty");
    if (p.At("arg") && text.size() > 3 && std::isdigit(static_cast<unsigned char>(text[3]))) {
        p.i = 3;
        out.root = Path::Root::Arg;
        out.arg = static_cast<int>(p.Int());
    } else if (p.At("instance(")) {
        p.i = 8;
        out.root = Path::Root::Instance;
        out.name = p.Inside('(', ')');
    } else if (p.At("global(")) {
        p.i = 6;
        out.root = Path::Root::Global;
        out.name = p.Inside('(', ')');
    } else if (p.At("wrap(")) {
        p.i = 4;
        out.root = Path::Root::Wrap;
        out.inner = std::make_shared<Path>(ParsePath(p.Inside('(', ')')));
    } else if (p.At("copy(")) {
        p.i = 4;
        out.root = Path::Root::Copy;
        out.inner = std::make_shared<Path>(ParsePath(p.Inside('(', ')')));
    } else if (p.At("view.")) {
        p.i = 5;
        out.root = Path::Root::View;
        out.name = p.Name();
        if (out.name != "zoom" && out.name != "zoomed" && out.name != "fov") p.Fail("view has zoom, zoomed and fov");
    } else {
        out.name = p.Name();
        if (p.i < text.size() && text[p.i] == '(') {
            out.root = Path::Root::Call;
            out.args = p.Args();
        } else {
            out.root = Path::Root::Symbol;
        }
    }
    while (p.i < text.size()) {
        Step s;
        if (text[p.i] == '.') {
            ++p.i;
            s.op = Step::Op::Call;
            s.name = p.Name();
            s.args = p.Args();
        } else if (text[p.i] == '[') {
            s.op = Step::Op::Member;
            s.name = p.Inside('[', ']');
        } else if (text[p.i] == '+') {
            ++p.i;
            s.op = Step::Op::Add;
            if (p.i < text.size() && text[p.i] == '[') s.name = p.Inside('[', ']');
            else s.offset = p.Int();
        } else if (text[p.i] == '-' && !p.At("->")) {
            s.op = Step::Op::Add;
            if (p.i + 1 < text.size() && text[p.i + 1] == '[') {
                ++p.i;
                s.name = p.Inside('[', ']');
                s.back = true;
            } else {
                s.offset = p.Int();
            }
        } else if (p.At("->")) {
            p.i += 2;
            s.op = Step::Op::Deref;
            if (p.i < text.size() && text[p.i] == '[') s.name = p.Inside('[', ']');
            else s.offset = p.Int();
        } else if (text[p.i] == ':' || text[p.i] == '&' || text[p.i] == '~') {
            break;
        } else {
            p.Fail("a step must be .Call(), [Getter], +offset, -offset, +[Member], -[Member], ->offset or ->[Member]");
        }
        out.steps.push_back(std::move(s));
    }
    if (p.i < text.size() && text[p.i] == ':') {
        ++p.i;
        std::size_t s = p.i;
        while (p.i < text.size() && std::isalnum(static_cast<unsigned char>(text[p.i]))) ++p.i;
        try {
            out.read = ReadType(text.substr(s, p.i - s));
        } catch (const std::invalid_argument& e) {
            p.Fail(e.what());
        }
    }
    if (p.i < text.size() && text[p.i] == '~') {
        const std::size_t s = ++p.i;
        while (p.i < text.size() && (std::isalnum(static_cast<unsigned char>(text[p.i])) || text[p.i] == '_')) ++p.i;
        if (p.i == s) p.Fail("'~' needs a word of letters, digits or '_'");
        out.contains = text.substr(s, p.i - s);
    }
    if (p.i < text.size() && text[p.i] == '&') {
        if (!out.contains.empty()) p.Fail("'~' gives 1 or 0, which '&' does not mask");
        ++p.i;
        if (p.i < text.size() && text[p.i] == '[') out.maskName = p.Inside('[', ']');
        else out.mask = static_cast<std::uint64_t>(p.Int());
    }
    if (p.i != text.size()) p.Fail("this is left over");
    return out;
}

double AsNumber(const Value& v) {
    switch (v.kind) {
        case Kind::Int: return static_cast<double>(static_cast<std::int64_t>(v.bits));
        case Kind::Float: return std::bit_cast<float>(static_cast<std::uint32_t>(v.bits));
        case Kind::Double: return std::bit_cast<double>(v.bits);
        default: return static_cast<double>(v.bits);
    }
}

// What the constructor binds a path with, and how what does not bind is told:
// what is read from the code and this build does not give turns off what
// reads the path (Undiscovered); any other name that does not bind is a
// profile error.
struct BoundPath::Binding {
    const Path& path;
    const Binder& b;

    [[noreturn]] void Fail(const std::string& why) const { throw std::runtime_error("path '" + path.text + "': " + why); }
    [[noreturn]] void Undiscover(const Undiscovered& e) const { throw Undiscovered("path '" + path.text + "': " + e.what()); }

    Symbol Find(const std::string& name) const {
        try {
            return b.find(name);
        } catch (const Undiscovered& e) {
            Undiscover(e);
        } catch (const std::runtime_error& e) {
            Fail(e.what());
        }
    }

    std::int64_t MemberOffset(const std::string& name) const {
        try {
            return b.member(name);
        } catch (const Undiscovered& e) {
            Undiscover(e);
        } catch (const std::runtime_error& e) {
            Fail(e.what());
        }
    }

    // A call of `s` with `args`, which are checked against its signature and
    // kept, as passed, in `out`.
    Callee Call(const Symbol& s, const std::vector<Arg>& args, BoundArgs& out) const {
        Callee c{s.address, s.undecorated, s.sig.type, {}};
        if (s.sig.member) c.params.push_back(types::kThis);
        c.params.insert(c.params.end(), s.sig.params.begin(), s.sig.params.end());
        if (s.sig.params.size() != args.size())
            Fail(s.undecorated + " takes " + std::to_string(s.sig.params.size()) + " arguments, the path gives " +
                 std::to_string(args.size()));
        if (c.params.size() > kPathCallArgs)
            Fail(s.undecorated + " takes " + std::to_string(c.params.size()) + " arguments with `this`; a path passes at most " +
                 std::to_string(kPathCallArgs));
        for (std::size_t k = 0; k < args.size(); ++k) {
            const Type& t = s.sig.params[k];
            if (!args[k].text) {
                if (!IsWord(t.kind)) Fail(s.undecorated + " takes a " + t.text + "; a path passes integers and text only");
                if (t.size > kPointerSize)
                    Fail(s.undecorated + " takes a " + t.text + ", which is two stack dwords; a path passes one-dword arguments");
                out.values.push_back(static_cast<std::uint64_t>(args[k].value));
                continue;
            }
            auto text = std::make_shared<Text>();
            text->chars = *args[k].text;
            text->word = reinterpret_cast<std::uintptr_t>(text->chars.c_str());
            if (t.text == "char const *") out.values.push_back(text->word);
            else if (t.text == "class ttl::string_base<char> const &") out.values.push_back(reinterpret_cast<std::uintptr_t>(&text->word));
            else Fail(s.undecorated + " takes a " + t.text + ", and text goes to a char const * or a ttl::string_base<char> const &");
            out.texts.push_back(std::move(text));
        }
        if (!Readable(s.sig.type.kind))
            Fail(s.undecorated + " returns " + (s.sig.type.text.empty() ? "nothing" : s.sig.type.text) + ", which a path cannot read");
        return c;
    }
};

void BoundPath::BindRoot(const Binding& bind, Kind& cur, bool& address) {
    const Path& path = bind.path;
    const Binder& b = bind.b;
    switch (path.root) {
        case Path::Root::Arg:
            if (b.hookParams.empty()) bind.Fail("arg" + std::to_string(path.arg) + " is only read inside a hook");
            if (path.arg < 0 || static_cast<std::size_t>(path.arg) >= b.hookParams.size())
                bind.Fail("the hooked function has " + std::to_string(b.hookParams.size()) + " arguments, `this` included");
            rootKind_ = b.hookParams[static_cast<std::size_t>(path.arg)].kind;
            rootType_ = b.hookParams[static_cast<std::size_t>(path.arg)];
            cur = rootKind_;
            if (!Readable(cur)) bind.Fail("arg" + std::to_string(path.arg) + " is a " + rootType_.text + ", which a path cannot read");
            break;
        case Path::Root::Symbol: {
            const Symbol s = bind.Find(path.name);
            if (!s.sig.data) bind.Fail(s.undecorated + " is a function; call it with ()");
            rootAddress_ = s.address;
            rootType_ = s.sig.type;
            if (rootType_.kind == Kind::Value) cur = Kind::Pointer, address = true;
            else if (Readable(rootType_.kind)) cur = rootType_.kind;
            else bind.Fail(s.undecorated + " is a " + rootType_.text + ", which a path cannot read");
            described_.push_back(path.name + " = " + s.undecorated + ", " + Where(*b.exports, s.address));
            break;
        }
        case Path::Root::Call: {
            const Symbol s = bind.Find(path.name);
            if (s.sig.data) bind.Fail(s.undecorated + " is a variable, not a function");
            if (s.sig.member) bind.Fail(s.undecorated + " is a member function; call it on an object with .Name()");
            rootCall_ = bind.Call(s, path.args, rootArgs_);
            cur = s.sig.type.kind;
            described_.push_back(path.name + " = " + s.undecorated + ", " + Where(*b.exports, s.address));
            break;
        }
        case Path::Root::Instance: {
            const std::vector<Symbol> ctors = b.constructors(path.name);
            if (ctors.empty()) bind.Fail("no module exports a constructor of " + path.name);
            const std::vector<std::uintptr_t> found = b.instances(ctors);
            if (found.size() != 1) {
                std::string list;
                for (const std::uintptr_t a : found) list += " " + Where(*b.exports, a);
                bind.Undiscover(Undiscovered(std::to_string(found.size()) + " static instances of " + path.name + " are constructed" +
                                          (list.empty() ? "" : ":" + list) + "; this needs exactly one"));
            }
            rootAddress_ = found.front();
            cur = Kind::Pointer;
            address = true;
            described_.push_back("instance(" + path.name + ") = " + Where(*b.exports, rootAddress_));
            break;
        }
        case Path::Root::Global: {
            const Symbol s = bind.Find(path.name);
            if (s.sig.data) bind.Fail(s.undecorated + " is a variable; global() takes a function");
            try {
                rootAddress_ = code::FirstGlobal(*b.mem, s.address);
            } catch (const std::runtime_error& e) {
                bind.Undiscover(Undiscovered(s.undecorated + ": " + e.what()));
            }
            cur = Kind::Pointer;
            address = true;
            described_.push_back("global(" + path.name + ") = " + Where(*b.exports, rootAddress_));
            break;
        }
        case Path::Root::View:
            cur = Kind::Double;
            break;
        case Path::Root::Copy: {
            if (!b.copied) bind.Fail("copy() reads where the [view] hook copies the camera, and this is not read in [view]");
            const BoundPath inner(*path.inner, b);
            const std::optional<std::int64_t> member = inner.OffsetFromThis();
            if (!member) bind.Fail("copy() takes a member of arg0, reached by [Getter] and +offset steps, not " + path.inner->text);
            try {
                rootAddress_ = b.copied(*member);
            } catch (const Undiscovered& e) {
                bind.Undiscover(e);
            }
            for (const std::string& line : inner.Describe()) described_.push_back(line);
            described_.push_back("copy(" + path.inner->text + ") = " + Where(*b.exports, rootAddress_));
            cur = Kind::Pointer;
            address = true;
            break;
        }
        case Path::Root::Wrap:
            inner_ = std::make_shared<BoundPath>(*path.inner, b);
            if (inner_->Result() != Kind::Pointer || inner_->EndsAtAddress())
                bind.Fail("wrap() takes a path that reads a pointer to the object, not " + path.inner->text);
            for (const std::string& line : inner_->Describe()) described_.push_back(line);
            cur = Kind::Pointer;
            address = true;
            break;
    }
}

BoundPath::BoundStep BoundPath::BindStep(const Binding& bind, const Step& step, Kind& cur, bool& address) {
    const Binder& b = bind.b;
    if (cur != Kind::Pointer) bind.Fail("'" + step.name + "' follows a value that is not a pointer");
    BoundStep bs;
    bs.op = step.op;
    bs.offset = step.offset;
    switch (step.op) {
        case Step::Op::Call: {
            const Symbol s = bind.Find(step.name);
            if (s.sig.data || !s.sig.member) bind.Fail(s.undecorated + " is not a member function");
            bs.callee = bind.Call(s, step.args, bs.args);
            cur = s.sig.type.kind;
            address = false;
            described_.push_back(step.name + " = " + s.undecorated + ", " + Where(*b.exports, s.address));
            break;
        }
        case Step::Op::Member: {
            const Symbol s = bind.Find(step.name);
            if (s.sig.data || !s.sig.member) bind.Fail(s.undecorated + " is not a member function");
            try {
                bs.chain = code::MemberChain(*b.mem, s.address);
            } catch (const std::runtime_error& e) {
                bind.Undiscover(Undiscovered(s.undecorated + ": " + e.what()));
            }
            std::string chain;
            for (std::size_t k = 0; k < bs.chain.size(); ++k)
                chain += (k + 1 < bs.chain.size() ? "->" : "+") + Hex(static_cast<std::uint64_t>(bs.chain[k]));
            described_.push_back("[" + step.name + "] reads this" + chain);
            cur = Kind::Pointer;
            address = true;
            break;
        }
        case Step::Op::Add:
            if (!step.name.empty()) {
                const std::int64_t offset = bind.MemberOffset(step.name);
                bs.offset = step.back ? -offset : offset;
                described_.push_back(std::string(step.back ? "-" : "+") + "[" + step.name + "] = " +
                                     Hex(static_cast<std::uint64_t>(offset)));
            }
            address = true;
            break;
        case Step::Op::Deref:
            if (!step.name.empty()) {
                bs.offset = bind.MemberOffset(step.name);
                described_.push_back("->[" + step.name + "] = " + Hex(static_cast<std::uint64_t>(bs.offset)));
            }
            address = false;
            break;
    }
    return bs;
}

void BoundPath::BindHandle(const Binding& bind) {
    if (steps_.empty() || steps_.front().op != Step::Op::Call)
        bind.Fail("wrap() hands its handle to a member function; follow it with .Name()");
    const Callee& first = steps_.front().callee;
    const auto& b = bind.b;
    // Dying Light 2 build 27228168: GetIGuiManager ignores this and returns
    // a field of a global object. Read both pointers at use time so a null
    // global during a level change stops the path before the field read.
    if (kPointerSize == 8 && first.returns.kind == Kind::Pointer && first.params.size() == 1) {
        std::uint8_t bytes[15];
        if (b.mem->Read(first.address, bytes, sizeof bytes) &&
            !std::memcmp(bytes, "\x48\x8B\x05", 3) && !std::memcmp(bytes + 7, "\x48\x8B\x80", 3) && bytes[14] == 0xC3) {
            std::int32_t global, field;
            std::memcpy(&global, bytes + 3, sizeof global);
            std::memcpy(&field, bytes + 10, sizeof field);
            rootAddress_ = first.address + 7 + global;
            steps_.front().op = Step::Op::Deref;
            steps_.front().offset = field;
            described_.push_back(first.name + " reads a global object's field instead of the handle");
            return;
        }
    }
    // The first thing the call does through `this` is load the object's
    // pointer out of the handle: mov r, [ecx + d].
    std::optional<std::int64_t> found;
    std::uintptr_t pc = first.address;
    for (int i = 0; i < 24 && !found; ++i) {
        const code::Insn in = code::Decode(*b.mem, pc);
        if (in.error) bind.Undiscover(Undiscovered(first.name + ": the code at " + Hex(pc) + " does not decode"));
        if (in.Memory() && !in.ripRelative && in.base == 1 && in.index < 0) {
            if (in.vex || in.map != 0 || in.opcode != 0x8B || !in.word)
                bind.Undiscover(Undiscovered(first.name + " first uses this at " + Hex(pc) + " other than to load a pointer from it"));
            found = in.disp;
        } else if (in.ret || in.jump || in.call) {
            bind.Undiscover(Undiscovered(first.name + " loads nothing through this before it " + (in.ret ? "returns" : "branches")));
        } else if (code::MayWrite(in, 1)) {
            bind.Undiscover(Undiscovered(first.name + " writes over this at " + Hex(pc) + " before it loads through it"));
        }
        pc += in.len;
    }
    if (!found) bind.Undiscover(Undiscovered(first.name + " loads nothing through this in its first 24 instructions"));
    const std::int64_t at = *found;
    if (at <= 0 || at % static_cast<std::int64_t>(kPointerSize) != 0 || at > 0x40)
        bind.Undiscover(Undiscovered(first.name + " first loads this+" + Hex(static_cast<std::uint64_t>(at)) +
                                     ", which is not a pointer slot past the vtable near the start of the handle wrap() makes"));
    wrapSlot_ = static_cast<std::size_t>(at) / kPointerSize;
    wrapper_.assign(wrapSlot_ + 1, 0);
    described_.push_back("wrap() puts the object at handle+" + Hex(static_cast<std::uint64_t>(at)) + ", where " + first.name +
                         " reads it");
}

BoundPath::BoundPath(const Path& path, const Binder& b) : path_(path) {
    const Binding bind{path, b};
    Kind cur = Kind::Other;
    bool address = false;
    BindRoot(bind, cur, address);
    for (const Step& step : path.steps) steps_.push_back(BindStep(bind, step, cur, address));
    if (path.root == Path::Root::Wrap) BindHandle(bind);
    if (path.read != ReadAs::None) {
        if (cur != Kind::Pointer) bind.Fail("':' reads at an address, and the path does not end at one");
        cur = TypeOf(path.read).kind;
        address = false;
    }
    if (!path.contains.empty()) {
        if (cur != Kind::Pointer || address)
            bind.Fail("'~' looks in the string a pointer gives; end the path at one (a call returning char*, or :ptr)");
        cur = Kind::Bool;
        address = false;
    }
    if ((path.mask || !path.maskName.empty()) && !IsInteger(cur))
        bind.Fail("'&' masks an integer, and the path does not end in one");
    mask_ = path.mask;
    if (!path.maskName.empty()) {
        mask_ = static_cast<std::uint64_t>(bind.MemberOffset(path.maskName));
        described_.push_back("&[" + path.maskName + "] = " + Hex(*mask_));
    }
    result_ = cur;
    endsAtAddress_ = address;
}

std::optional<Value> BoundPath::Evaluate(const Runtime& rt) const {
    const cameraunlock::memory::Memory& mem = *rt.mem;
    Value v;
    switch (path_.root) {
        case Path::Root::Arg:
            if (!rt.hookArgs || static_cast<std::size_t>(path_.arg) >= rt.hookArgCount) return std::nullopt;
            v = Typed(rt.hookArgs[path_.arg], rootType_);
            break;
        case Path::Root::Symbol:
            if (rootType_.kind == Kind::Value) {
                v = {rootAddress_, Kind::Pointer, kPointerSize};
            } else {
                const auto read = ReadTyped(mem, rootAddress_, rootType_);
                if (!read) return std::nullopt;
                v = *read;
            }
            break;
        case Path::Root::Call: {
            const auto r = rt.call(rootCall_, rootArgs_.values);
            if (!r) return std::nullopt;
            v = Typed(*r, rootCall_.returns);
            break;
        }
        case Path::Root::Instance:
        case Path::Root::Global:
        case Path::Root::Copy:
            v = {rootAddress_, Kind::Pointer, kPointerSize};
            break;
        case Path::Root::Wrap: {
            const auto object = inner_->Evaluate(rt);
            if (!object || !object->bits) return std::nullopt;
            if (rootAddress_) {
                v = {mem.Ptr(rootAddress_), Kind::Pointer, kPointerSize};
                break;
            }
            wrapper_[wrapSlot_] = static_cast<std::uintptr_t>(object->bits);
            v = {reinterpret_cast<std::uintptr_t>(wrapper_.data()), Kind::Pointer, kPointerSize};
            break;
        }
        case Path::Root::View: {
            if (!rt.view) return std::nullopt;
            const auto n = rt.view(path_.name);
            if (!n) return std::nullopt;
            v = {std::bit_cast<std::uint64_t>(*n), Kind::Double, 8};
            break;
        }
    }
    for (const BoundStep& s : steps_) {
        if (!v.bits) return std::nullopt;
        switch (s.op) {
            case Step::Op::Call: {
                std::uint64_t args[kPathCallArgs] = {v.bits};
                std::copy(s.args.values.begin(), s.args.values.end(), args + 1);
                const auto r = rt.call(s.callee, std::span<const std::uint64_t>(args, s.args.values.size() + 1));
                if (!r) return std::nullopt;
                v = Typed(*r, s.callee.returns);
                break;
            }
            case Step::Op::Member: {
                std::uintptr_t at = static_cast<std::uintptr_t>(v.bits);
                for (std::size_t k = 0; k + 1 < s.chain.size(); ++k) {
                    at = mem.Ptr(at + static_cast<std::uintptr_t>(s.chain[k]));
                    if (!at) return std::nullopt;
                }
                v = {at + static_cast<std::uintptr_t>(s.chain.back()), Kind::Pointer, kPointerSize};
                break;
            }
            case Step::Op::Add:
                v.bits += static_cast<std::uint64_t>(s.offset);
                break;
            case Step::Op::Deref: {
                const std::uintptr_t p = mem.Ptr(static_cast<std::uintptr_t>(v.bits + static_cast<std::uint64_t>(s.offset)));
                if (!p) return std::nullopt;
                v = {p, Kind::Pointer, kPointerSize};
                break;
            }
        }
    }
    if (path_.read != ReadAs::None) {
        const auto read = ReadTyped(mem, static_cast<std::uintptr_t>(v.bits), TypeOf(path_.read));
        if (!read) return std::nullopt;
        v = *read;
    }
    if (!path_.contains.empty()) {
        if (!v.bits) return std::nullopt;
        const auto text = ReadCString(mem, static_cast<std::uintptr_t>(v.bits));
        if (!text) return std::nullopt;
        v = {ContainsFolded(*text, path_.contains) ? 1u : 0u, Kind::Bool, 1};
    }
    if (mask_) v.bits &= *mask_;
    return v;
}

std::optional<double> BoundPath::Number(const Runtime& rt) const {
    const auto v = Evaluate(rt);
    if (!v) return std::nullopt;
    return AsNumber(*v);
}

std::optional<std::uintptr_t> BoundPath::Address(const Runtime& rt) const {
    const auto v = Evaluate(rt);
    if (!v || v->kind != Kind::Pointer || !v->bits) return std::nullopt;
    return static_cast<std::uintptr_t>(v->bits);
}

std::vector<std::string> BoundPath::Describe() const { return described_; }

std::optional<std::int64_t> BoundPath::OffsetFromThis() const {
    if (path_.root != Path::Root::Arg || path_.arg != 0 || path_.read != ReadAs::None || mask_ || !path_.contains.empty()) return std::nullopt;
    std::int64_t at = 0;
    for (const BoundStep& s : steps_) {
        if (s.op == Step::Op::Add) at += s.offset;
        else if (s.op == Step::Op::Member && s.chain.size() == 1) at += s.chain.front();
        else return std::nullopt;
    }
    return at;
}

}  // namespace uht::exported
