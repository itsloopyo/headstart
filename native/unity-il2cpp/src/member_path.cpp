// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "member_path.h"

#include <cctype>
#include <cstdlib>
#include <stdexcept>
#include <string_view>

namespace uht::unity {
namespace {

constexpr std::string_view kNumberCharacters = "+-0123456789.";

class Reader {
public:
    explicit Reader(const std::string& s) : s_(s) {}

    bool AtEnd() const { return i_ >= s_.size(); }
    char Peek() const { return i_ < s_.size() ? s_[i_] : '\0'; }
    void Next() { ++i_; }

    // Steps over `word` when the text goes on with it.
    bool Take(std::string_view word) {
        if (s_.compare(i_, word.size(), word) != 0) return false;
        i_ += word.size();
        return true;
    }

    [[noreturn]] void Fail(const std::string& what) const {
        throw std::invalid_argument("'" + s_ + "': " + what + " at " + std::to_string(i_));
    }

    void Expect(char c) {
        if (Peek() != c) Fail(std::string("expected '") + c + "'");
        ++i_;
    }

    std::string Name() {
        const std::size_t start = i_;
        while (!AtEnd()) {
            const char c = Peek();
            if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '`' || c == '+')) break;
            ++i_;
        }
        if (i_ == start) Fail("expected a name");
        return s_.substr(start, i_ - start);
    }

    TypeRef Type() {
        TypeRef t;
        t.names.push_back(Name());
        while (Peek() == '.') {
            ++i_;
            t.names.push_back(Name());
        }
        if (Peek() == '<') t.arguments = TypeArguments();
        return t;
    }

    // Members separated by dots; `first` when the path opens with them (a static root).
    std::vector<Member> Members(bool first) {
        std::vector<Member> list;
        bool needDot = !first;
        while (!AtEnd()) {
            if (needDot) {
                if (Peek() != '.') break;
                ++i_;
            }
            needDot = true;
            list.push_back(OneMember());
        }
        return list;
    }

private:
    void Spaces() {
        while (!AtEnd() && Peek() == ' ') ++i_;
    }

    std::vector<TypeRef> TypeArguments() {
        Expect('<');
        std::vector<TypeRef> list;
        for (;;) {
            Spaces();
            list.push_back(Type());
            Spaces();
            if (Peek() == ',') {
                ++i_;
                continue;
            }
            Expect('>');
            return list;
        }
    }

    Member OneMember() {
        Member m;
        m.name = Name();
        if (Peek() == '<') {
            m.generic = TypeArguments();
            m.hasGeneric = true;
        }
        if (Peek() == '(') {
            m.call = true;
            m.arguments = Arguments();
        }
        return m;
    }

    std::vector<Argument> Arguments() {
        Expect('(');
        std::vector<Argument> list;
        Spaces();
        while (Peek() != ')') {
            list.push_back(Arg());
            Spaces();
            if (Peek() == ',') {
                ++i_;
                Spaces();
            } else if (Peek() != ')') {
                Fail("expected ',' or ')'");
            }
        }
        ++i_;
        return list;
    }

    Argument Arg() {
        if (Peek() == '"') {
            ++i_;
            std::string out;
            while (!AtEnd() && Peek() != '"') out += s_[i_++];
            Expect('"');
            return out;
        }
        if (Take("typeof(")) {
            TypeRef t = Type();
            Expect(')');
            return t;
        }
        if (Take("true")) return true;
        if (Take("false")) return false;
        const std::size_t start = i_;
        while (!AtEnd() && kNumberCharacters.find(Peek()) != std::string_view::npos) ++i_;
        const std::string raw = s_.substr(start, i_ - start);
        if (raw.empty()) Fail("expected an argument");
        if (raw.find('.') != std::string::npos) return std::strtod(raw.c_str(), nullptr);
        return static_cast<int>(std::strtol(raw.c_str(), nullptr, 10));
    }

    const std::string& s_;
    std::size_t i_ = 0;
};

}  // namespace

std::string Dotted(const std::vector<std::string>& names, std::size_t count) {
    std::string out;
    for (std::size_t i = 0; i < count; ++i) out += (i ? "." : "") + names[i];
    return out;
}

std::string TypeRef::Text() const {
    std::string out = Dotted(names, names.size());
    if (!arguments.empty()) {
        out += "<";
        for (std::size_t i = 0; i < arguments.size(); ++i) out += (i ? "," : "") + arguments[i].Text();
        out += ">";
    }
    return out;
}

MemberPath MemberPath::Parse(const std::string& text) {
    if (text.empty()) throw std::invalid_argument("an empty path");
    Reader p(text);
    MemberPath path;
    path.text = text;
    if (p.Peek() == '$') {
        p.Next();
        path.root = Root::Backend;
        path.rootName = p.Name();
        path.members = p.Members(false);
    } else if (p.Take("find(")) {
        path.root = Root::Find;
        path.rootType = p.Type();
        p.Expect(')');
        path.members = p.Members(false);
    } else {
        path.root = Root::Static;
        path.members = p.Members(true);
        for (const Member& m : path.members) {
            path.rootNames.push_back(m.name);
            if (m.call || m.hasGeneric) break;
        }
    }
    if (!p.AtEnd()) p.Fail(std::string("unexpected '") + p.Peek() + "'");
    if (path.root == Root::Static && path.members.size() < 2)
        throw std::invalid_argument("'" + text + "' names no member after its type");
    return path;
}

}  // namespace uht::unity
