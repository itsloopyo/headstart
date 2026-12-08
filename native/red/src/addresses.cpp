// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "addresses.h"

#include <charconv>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <stdexcept>

namespace uht::red::addresses {
namespace {

class Scanner {
public:
    explicit Scanner(std::string_view text) : t_(text) {}

    [[noreturn]] void Fail(const std::string& what) const {
        throw std::runtime_error("the address file is not as expected at byte " + std::to_string(i_) + ": " + what);
    }
    void Space() {
        while (i_ < t_.size() && (t_[i_] == ' ' || t_[i_] == '\n' || t_[i_] == '\r' || t_[i_] == '\t')) ++i_;
    }
    bool Take(char c) {
        Space();
        if (i_ < t_.size() && t_[i_] == c) {
            ++i_;
            return true;
        }
        return false;
    }
    void Expect(char c) {
        if (!Take(c)) Fail(std::string("expected '") + c + "'");
    }
    // A string without escapes: none of the file's keys or values has one.
    std::string_view String() {
        Expect('"');
        const std::size_t start = i_;
        while (i_ < t_.size() && t_[i_] != '"') {
            if (t_[i_] == '\\') Fail("an escaped character in a string");
            ++i_;
        }
        if (i_ >= t_.size()) Fail("a string runs to the end");
        return t_.substr(start, i_++ - start);
    }

private:
    std::string_view t_;
    std::size_t i_ = 0;
};

std::uint32_t Hex(std::string_view s, Scanner& sc) {
    std::uint32_t v = 0;
    const auto r = std::from_chars(s.data(), s.data() + s.size(), v, 16);
    if (r.ec != std::errc{} || r.ptr != s.data() + s.size()) sc.Fail("'" + std::string(s) + "' is not hex");
    return v;
}

}  // namespace

File File::Parse(std::string_view text, const std::vector<image::Section>& sections) {
    File f;
    Scanner sc(text);
    sc.Expect('{');
    bool sawAddresses = false;
    do {
        const std::string_view key = sc.String();
        sc.Expect(':');
        if (key == "Addresses") {
            sawAddresses = true;
            sc.Expect('[');
            if (sc.Take(']')) continue;
            do {
                sc.Expect('{');
                std::string_view hash, symbol, offset;
                do {
                    const std::string_view k = sc.String();
                    sc.Expect(':');
                    const std::string_view v = sc.String();
                    if (k == "hash") hash = v;
                    else if (k == "symbol") symbol = v;
                    else if (k == "offset") offset = v;
                } while (sc.Take(','));
                sc.Expect('}');
                if (hash.empty() || offset.size() != 13 || offset[4] != ':') sc.Fail("an entry without a hash or a section:offset");
                std::uint32_t h = 0;
                const auto r = std::from_chars(hash.data(), hash.data() + hash.size(), h, 10);
                if (r.ec != std::errc{} || r.ptr != hash.data() + hash.size()) sc.Fail("hash '" + std::string(hash) + "' is not a number");
                const std::uint32_t section = Hex(offset.substr(0, 4), sc);
                const std::uint32_t off = Hex(offset.substr(5), sc);
                if (section == 0 || section > sections.size())
                    sc.Fail("section " + std::to_string(section) + " is not one of the exe's " + std::to_string(sections.size()));
                const std::uint32_t rva = off < sections[section - 1].size ? sections[section - 1].rva + off : kOutside;
                auto [it, fresh] = f.byHash_.try_emplace(h, rva);
                if (!fresh && it->second != rva) it->second = kAmbiguous;
                if (!symbol.empty()) {
                    auto [st, sfresh] = f.bySymbol_.try_emplace(std::string(symbol), rva);
                    if (!sfresh && st->second != rva) st->second = kAmbiguous;
                }
                ++f.count_;
            } while (sc.Take(','));
            sc.Expect(']');
        } else {
            const std::string_view v = sc.String();
            if (key == "Linker map timestamp") {
                // "1a2b3c4d (Thu Jan 01 00:00:00 2026)"
                const std::size_t space = v.find(' ');
                f.timestamp_ = Hex(v.substr(0, space), sc);
            }
        }
    } while (sc.Take(','));
    sc.Expect('}');
    if (!sawAddresses) sc.Fail("no Addresses list");
    if (f.timestamp_ == 0) sc.Fail("no Linker map timestamp");
    return f;
}

std::optional<std::uint32_t> File::Rva(std::uint32_t hash, std::string* why) const {
    const auto it = byHash_.find(hash);
    if (it == byHash_.end()) {
        if (why) *why = "no entry has hash " + std::to_string(hash);
        return std::nullopt;
    }
    if (it->second == kAmbiguous) {
        if (why) *why = "more than one entry has hash " + std::to_string(hash);
        return std::nullopt;
    }
    if (it->second == kOutside) {
        if (why) *why = "the entry with hash " + std::to_string(hash) + " lies past the end of its section";
        return std::nullopt;
    }
    return it->second;
}

std::optional<std::uint32_t> File::Rva(std::string_view symbol, std::string* why) const {
    const auto it = bySymbol_.find(std::string(symbol));
    if (it == bySymbol_.end()) {
        if (why) *why = "no entry is named " + std::string(symbol);
        return std::nullopt;
    }
    if (it->second == kAmbiguous) {
        if (why) *why = "more than one entry is named " + std::string(symbol);
        return std::nullopt;
    }
    if (it->second == kOutside) {
        if (why) *why = "the entry named " + std::string(symbol) + " lies past the end of its section";
        return std::nullopt;
    }
    return it->second;
}

File Load(const std::wstring& path, const image::Image& image) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("the game's address file is not beside its exe (cyberpunk2077_addresses.json)");
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    File f = File::Parse(text, image.Sections());
    if (f.Timestamp() != image.TimeDateStamp()) {
        char buf[160];
        std::snprintf(buf, sizeof buf, "the address file is for the build linked at %08x, and this exe was linked at %08x",
                      f.Timestamp(), image.TimeDateStamp());
        throw std::runtime_error(buf);
    }
    return f;
}

}  // namespace uht::red::addresses
