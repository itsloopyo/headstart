// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "rw_find.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>

namespace uht::rw::find {
namespace {

// More candidates than this after one shape means the shape is too loose to
// narrow anything down; it is treated as matching nowhere.
constexpr std::size_t kMostCandidates = 256;

int Hex(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

Token::As ParseAs(const std::string& kind, const std::string& token) {
    if (kind == "abs") return Token::As::Abs;
    if (kind == "rel") return Token::As::Rel;
    if (kind == "u8") return Token::As::U8;
    if (kind == "u32") return Token::As::U32;
    if (kind == "here") return Token::As::Here;
    throw std::invalid_argument("'" + token + "': the kind must be abs, rel, u8, u32 or here");
}

std::uint32_t Width(Token::As as) {
    switch (as) {
        case Token::As::U8: return 1;
        case Token::As::Here: return 0;
        default: return 4;
    }
}

std::string Hex32(std::uint32_t v) {
    char text[16];
    std::snprintf(text, sizeof(text), "%X", v);
    return text;
}

bool InCode(const Image& image, std::uint32_t address) {
    for (const auto& [start, end] : image.code)
        if (address >= start && address < end) return true;
    return false;
}

std::uint32_t Read32(const Image& image, std::uint32_t at) {
    std::uint32_t v;
    std::memcpy(&v, image.bytes + (at - image.base), 4);
    return v;
}

// What a capture of kind `as` reads at `at`, or false when the bytes cannot be one.
bool Read(const Image& image, Token::As as, std::uint32_t at, std::uint32_t& out) {
    switch (as) {
        case Token::As::Abs:
            out = Read32(image, at);
            return out >= image.base && out - image.base < image.size;
        case Token::As::Rel:
            out = at + 4 + Read32(image, at);
            return InCode(image, out);
        case Token::As::U8:
            out = image.bytes[at - image.base];
            return true;
        case Token::As::U32:
            out = Read32(image, at);
            return true;
        case Token::As::Here:
            out = at;
            return true;
    }
    return false;
}

struct Matcher {
    const Shape& shape;
    const Image& image;
    const Names& known;
    std::uint32_t end;

    // Every way the tokens from `i` on match at `at`: each skip is tried at
    // every length, so a site two readings of which capture different values
    // gives both, and the candidates then disagree instead of the first
    // reading winning.
    void All(std::size_t i, std::uint32_t at, Names captured, std::vector<Names>& out) const {
        for (; i < shape.tokens.size(); ++i) {
            const Token& t = shape.tokens[i];
            switch (t.kind) {
                case Token::Kind::Skip:
                    for (std::uint32_t n = 0; n <= t.most && at + n <= end; ++n) All(i + 1, at + n, captured, out);
                    return;
                case Token::Kind::Byte:
                    if (at >= end || (image.bytes[at - image.base] & t.mask) != t.value) return;
                    ++at;
                    break;
                case Token::Kind::Any:
                    if (at >= end) return;
                    ++at;
                    break;
                case Token::Kind::Capture:
                case Token::Kind::Equal: {
                    const std::uint32_t width = Width(t.as);
                    if (end - at < width) return;
                    std::uint32_t v = 0;
                    if (!Read(image, t.as, at, v)) return;
                    if (t.kind == Token::Kind::Equal) {
                        const auto own = captured.find(t.name);
                        const std::uint32_t want = own != captured.end() ? own->second : known.at(t.name);
                        if (v != want) return;
                    } else {
                        captured[t.name] = v;
                    }
                    at += width;
                    break;
                }
            }
        }
        if (std::find(out.begin(), out.end(), captured) == out.end()) out.push_back(std::move(captured));
    }
};

// The first token that reads a byte: a shape's search starts on it.
const Token* Lead(const Shape& s) {
    for (const Token& t : s.tokens)
        if (!(t.kind == Token::Kind::Capture && t.as == Token::As::Here)) return &t;
    return nullptr;
}

std::string Describe(const Shape& s) {
    const std::vector<std::string> names = Captures(s);
    std::string out;
    for (const std::string& n : names) out += (out.empty() ? "" : ", ") + n;
    return out.empty() ? "a check" : out;
}

// One word of a shape; `captured` holds the names captured before it.
Token ParseToken(const std::string& w, std::set<std::string>& captured) {
    Token t;
    if (w == "??") {
        t.kind = Token::Kind::Any;
    } else if (w.size() > 2 && w[0] == '.' && w[1] == '.') {
        t.kind = Token::Kind::Skip;
        const std::string n = w.substr(2);
        if (n.empty() || !std::all_of(n.begin(), n.end(), [](char c) { return c >= '0' && c <= '9'; }) || n.size() > 4)
            throw std::invalid_argument("'" + w + "': a skip is .. and up to 9999 bytes");
        t.most = static_cast<std::uint32_t>(std::stoul(n));
        if (t.most == 0) throw std::invalid_argument("'" + w + "' skips nothing");
    } else if ((w.front() == '<' && w.back() == '>') || (w.front() == '{' && w.back() == '}')) {
        const bool capture = w.front() == '<';
        const std::string inner = w.substr(1, w.size() - 2);
        const std::size_t colon = inner.find(':');
        t.kind = capture ? Token::Kind::Capture : Token::Kind::Equal;
        t.name = inner.substr(0, colon);
        if (!ValidName(t.name)) throw std::invalid_argument("'" + w + "': a name is letters, digits and _");
        if (colon == std::string::npos) {
            if (capture) throw std::invalid_argument("'" + w + "' needs a kind: <name:abs|rel|u8|u32|here>");
            t.as = Token::As::Abs;
        } else {
            t.as = ParseAs(inner.substr(colon + 1), w);
        }
        if (!capture && t.as == Token::As::Here) throw std::invalid_argument("'" + w + "': here reads no bytes to compare");
        if (capture && !captured.insert(t.name).second)
            throw std::invalid_argument("'" + w + "': " + t.name + " is captured twice; the second is {" + t.name + "}");
    } else if (w.size() == 2 && (Hex(w[0]) >= 0 || w[0] == '?') && (Hex(w[1]) >= 0 || w[1] == '?')) {
        t.kind = Token::Kind::Byte;
        t.mask = static_cast<std::uint8_t>((w[0] == '?' ? 0 : 0xF0) | (w[1] == '?' ? 0 : 0x0F));
        t.value = static_cast<std::uint8_t>(((w[0] == '?' ? 0 : Hex(w[0])) << 4) | (w[1] == '?' ? 0 : Hex(w[1])));
    } else {
        throw std::invalid_argument("'" + w + "' is not a byte, ??, a capture, {name} or ..N");
    }
    return t;
}

// The names every candidate gives one value; each the candidates disagree on
// is logged and left out.
Names Agreed(const std::vector<Names>& candidates, const Log& log) {
    Names out;
    for (const auto& [name, value] : candidates.front()) {
        std::set<std::uint32_t> values;
        for (const Names& c : candidates) values.insert(c.at(name));
        if (values.size() == 1) {
            out[name] = value;
            continue;
        }
        std::string list;
        for (const std::uint32_t v : values) list += (list.empty() ? "" : ", ") + Hex32(v);
        log("find: " + name + " is not found: the candidates disagree (" + list + ")");
    }
    return out;
}

}  // namespace

bool ValidName(const std::string& s) {
    if (s.empty()) return false;
    for (const char c : s)
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_')) return false;
    return true;
}

Shape Compile(const std::string& code, const std::string& in, std::uint32_t span) {
    Shape s;
    s.code = code;
    s.in = in;
    s.span = span;
    if (!in.empty() && span == 0) throw std::invalid_argument("a shape searched in " + in + " needs a span above 0");
    if (in.empty() && span != 0) throw std::invalid_argument("a span goes with in, the capture it is searched from");
    std::set<std::string> captured;
    std::istringstream words(code);
    for (std::string w; words >> w;) s.tokens.push_back(ParseToken(w, captured));
    if (s.tokens.empty()) throw std::invalid_argument("the shape is empty");
    if (s.tokens.front().kind == Token::Kind::Skip || s.tokens.back().kind == Token::Kind::Skip)
        throw std::invalid_argument("a shape neither starts nor ends with a skip");
    if (in.empty()) {
        const Token* first = Lead(s);
        if (!first || first->kind != Token::Kind::Byte || first->mask != 0xFF)
            throw std::invalid_argument("a shape searched through all the code starts with a whole byte (after any <name:here>)");
    }
    return s;
}

std::vector<std::string> Captures(const Shape& shape) {
    std::vector<std::string> out;
    for (const Token& t : shape.tokens)
        if (t.kind == Token::Kind::Capture) out.push_back(t.name);
    return out;
}

std::vector<std::string> Needs(const Shape& shape) {
    std::set<std::string> captured, out;
    if (!shape.in.empty()) out.insert(shape.in);
    for (const Token& t : shape.tokens) {
        if (t.kind == Token::Kind::Capture) captured.insert(t.name);
        if (t.kind == Token::Kind::Equal && !captured.count(t.name)) out.insert(t.name);
    }
    return {out.begin(), out.end()};
}

std::vector<Match> Search(const Shape& shape, const Image& image, const Names& known) {
    std::vector<std::pair<std::uint32_t, std::uint32_t>> areas;
    if (shape.in.empty()) {
        areas = image.code;
    } else {
        const std::uint32_t from = known.at(shape.in);
        for (const auto& [start, end] : image.code)
            if (from >= start && from < end) areas.emplace_back(from, from + std::min(shape.span, end - from));
    }
    std::vector<Match> out;
    const Token* first = Lead(shape);
    const bool literal = first && first->kind == Token::Kind::Byte && first->mask == 0xFF;
    for (const auto& [start, end] : areas) {
        const Matcher m{shape, image, known, end};
        for (std::uint32_t at = start; at < end; ++at) {
            if (literal) {
                const void* hit = std::memchr(image.bytes + (at - image.base), first->value, end - at);
                if (!hit) break;
                at = image.base + static_cast<std::uint32_t>(static_cast<const std::uint8_t*>(hit) - image.bytes);
            }
            std::vector<Names> readings;
            m.All(0, at, {}, readings);
            for (Names& r : readings) out.push_back({at, std::move(r)});
        }
    }
    return out;
}

Names Resolve(const std::vector<Shape>& shapes, const Image& image, const Log& log) {
    std::vector<Names> candidates{Names{}};
    std::map<std::string, std::size_t> capturedBy;
    for (std::size_t i = 0; i < shapes.size(); ++i) {
        const Shape& s = shapes[i];
        const std::string label = "find " + std::to_string(i + 1) + " (" + Describe(s) + ")";
        std::string lacking;
        for (const std::string& n : Needs(s))
            if (!candidates.front().count(n)) lacking += (lacking.empty() ? "" : ", ") + n;
        if (!lacking.empty()) {
            log(label + ": not searched, it needs " + lacking + ", which was not found");
            continue;
        }
        std::vector<Names> next;
        std::set<std::uint32_t> sites;
        const bool independent = Needs(s).empty();
        const std::vector<Match> once = independent ? Search(s, image, {}) : std::vector<Match>{};
        for (const Names& c : candidates) {
            for (const Match& m : independent ? once : Search(s, image, c)) {
                sites.insert(m.at);
                Names grown = c;
                grown.insert(m.captured.begin(), m.captured.end());
                if (std::find(next.begin(), next.end(), grown) == next.end()) next.push_back(std::move(grown));
                if (next.size() > kMostCandidates) break;
            }
            if (next.size() > kMostCandidates) break;
        }
        if (next.empty() && !s.in.empty()) {
            // A shape searched inside a function checks the shape that found
            // it: when it matches for no candidate, that shape's names go too.
            std::set<std::string> gone{s.in};
            for (const std::string& n : Captures(shapes[capturedBy.at(s.in)])) gone.insert(n);
            std::vector<Names> kept;
            for (Names c : candidates) {
                for (const std::string& n : gone) c.erase(n);
                if (std::find(kept.begin(), kept.end(), c) == kept.end()) kept.push_back(std::move(c));
            }
            candidates = std::move(kept);
            std::string list;
            for (const std::string& n : gone) list += (list.empty() ? "" : ", ") + n;
            log(label + ": matches nowhere in " + s.in + ", so " + list + " are not found");
            continue;
        }
        if (next.empty() || next.size() > kMostCandidates) {
            log(label + (next.empty() ? ": matches nowhere" : ": matches too many ways to narrow anything down"));
            continue;
        }
        candidates = std::move(next);
        for (const std::string& n : Captures(s)) capturedBy[n] = i;
        std::string at;
        for (const std::uint32_t a : sites) {
            if (at.size() > 40) {
                at += " ...";
                break;
            }
            at += " " + Hex32(a);
        }
        log(label + ": " + std::to_string(sites.size()) + (sites.size() == 1 ? " match at" : " matches at") + at + ", " +
            std::to_string(candidates.size()) + (candidates.size() == 1 ? " candidate" : " candidates"));
    }
    return Agreed(candidates, log);
}

}  // namespace uht::rw::find
