// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "resources.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <fstream>
#include <iterator>
#include <optional>
#include <stdexcept>

namespace uht::odyssey::resources {

namespace {

std::vector<std::uint8_t> ReadAll(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        // path::string() throws for a folder the ANSI code page cannot spell.
        const auto name = path.u8string();
        throw std::runtime_error("cannot open " + std::string(name.begin(), name.end()));
    }
    return std::vector<std::uint8_t>((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

template <class T>
T Get(const std::vector<std::uint8_t>& b, std::size_t at, const char* what) {
    if (at > b.size() || b.size() - at < sizeof(T)) throw std::runtime_error(std::string(what) + " runs past the end of the file");
    T v;
    std::memcpy(&v, b.data() + at, sizeof v);
    return v;
}

// The text from `at` up to the first `end`, and where the scan stopped.
std::string Until(const std::vector<std::uint8_t>& b, std::size_t& at, std::uint8_t end, const char* what) {
    const auto stop = std::find(b.begin() + static_cast<std::ptrdiff_t>(std::min(at, b.size())), b.end(), end);
    if (stop == b.end()) throw std::runtime_error(std::string(what) + " is not terminated");
    std::string out(b.begin() + static_cast<std::ptrdiff_t>(at), stop);
    at = static_cast<std::size_t>(stop - b.begin()) + 1;
    return out;
}

// The number in a label "action284a": the digits after "action".
std::optional<std::uint32_t> LabelNumber(const std::string& label) {
    if (label.rfind("action", 0) != 0) return std::nullopt;
    std::size_t i = 6;
    std::uint32_t n = 0;
    while (i < label.size() && std::isdigit(static_cast<unsigned char>(label[i]))) n = n * 10 + static_cast<std::uint32_t>(label[i++] - '0');
    if (i == 6) return std::nullopt;
    return n;
}

}  // namespace

std::vector<Row> ParseRows(const std::vector<std::uint8_t>& b) {
    if (b.size() < 9 || std::memcmp(b.data(), "2DA V2.b\n", 9) != 0) throw std::runtime_error("keymap.2da is not a binary 2DA (V2.b)");
    std::size_t at = 9;
    const std::string header = Until(b, at, 0, "the column names");
    std::vector<std::string> columns;
    for (std::size_t s = 0; s < header.size();) {
        const std::size_t tab = header.find('\t', s);
        if (tab == std::string::npos) throw std::runtime_error("the column names do not end in a tab");
        columns.push_back(header.substr(s, tab - s));
        s = tab + 1;
    }
    const auto nameColumn = std::find(columns.begin(), columns.end(), "name");
    if (nameColumn == columns.end()) throw std::runtime_error("keymap.2da has no name column");
    const std::uint32_t rows = Get<std::uint32_t>(b, at, "the row count");
    at += 4;
    std::vector<Row> out(rows);
    for (Row& r : out) r.label = Until(b, at, '\t', "a row label");
    const std::size_t cells = static_cast<std::size_t>(rows) * columns.size();
    const std::size_t offsets = at;
    const std::size_t data = offsets + cells * 2 + 2;
    const std::size_t column = static_cast<std::size_t>(nameColumn - columns.begin());
    for (std::size_t r = 0; r < rows; ++r) {
        std::size_t cell = data + Get<std::uint16_t>(b, offsets + (r * columns.size() + column) * 2, "a cell offset");
        out[r].name = Until(b, cell, 0, "a cell");
    }
    return out;
}

std::uint32_t PairAction(const std::vector<Row>& rows, const std::string& first, const std::string& second) {
    std::optional<std::uint32_t> found[2];
    const std::string* names[2] = {&first, &second};
    for (const Row& r : rows)
        for (int k = 0; k < 2; ++k) {
            if (r.name != *names[k]) continue;
            if (found[k]) throw std::runtime_error("keymap.2da names two rows " + *names[k]);
            found[k] = LabelNumber(r.label);
            if (!found[k]) throw std::runtime_error("keymap.2da's " + *names[k] + " row is labelled " + r.label + ", which gives no action number");
        }
    for (int k = 0; k < 2; ++k)
        if (!found[k]) throw std::runtime_error("keymap.2da names no row " + *names[k]);
    if (*found[0] != *found[1])
        throw std::runtime_error("keymap.2da gives " + first + " action " + std::to_string(*found[0]) + " and " + second + " action " +
                                 std::to_string(*found[1]) + ", not one pair");
    return *found[0];
}

std::vector<std::uint8_t> Read(const std::filesystem::path& gameDir, const std::string& name, const std::string& extension, std::uint16_t type,
                               bool overrideFirst) {
    const std::string file = name + "." + extension;
    const std::filesystem::path override = gameDir / "override" / file;
    if (overrideFirst && std::filesystem::exists(override)) return ReadAll(override);
    const std::vector<std::uint8_t> key = ReadAll(gameDir / "chitin.key");
    if (key.size() < 24 || std::memcmp(key.data(), "KEY V1  ", 8) != 0) throw std::runtime_error("chitin.key is not a KEY V1 file");
    const std::uint32_t bifs = Get<std::uint32_t>(key, 8, "chitin.key's header"), resources = Get<std::uint32_t>(key, 12, "chitin.key's header");
    const std::uint32_t bifTable = Get<std::uint32_t>(key, 16, "chitin.key's header"), resourceTable = Get<std::uint32_t>(key, 20, "chitin.key's header");
    std::optional<std::uint32_t> id;
    for (std::uint32_t i = 0; i < resources; ++i) {
        const std::size_t at = resourceTable + static_cast<std::size_t>(i) * 22;
        char listed[17] = {};
        if (at + 22 > key.size()) throw std::runtime_error("chitin.key's resource table runs past the end of the file");
        std::memcpy(listed, key.data() + at, 16);
        if (Get<std::uint16_t>(key, at + 16, "a resource") != type || _stricmp(listed, name.c_str()) != 0) continue;
        if (id) throw std::runtime_error("chitin.key lists " + file + " twice");
        id = Get<std::uint32_t>(key, at + 18, "a resource");
    }
    if (!id) throw std::runtime_error("chitin.key lists no " + file);
    const std::uint32_t bif = *id >> 20;
    if (bif >= bifs) throw std::runtime_error(file + " is in BIF " + std::to_string(bif) + " of " + std::to_string(bifs));
    const std::size_t entry = bifTable + static_cast<std::size_t>(bif) * 12;
    const std::uint32_t nameAt = Get<std::uint32_t>(key, entry + 4, "a BIF entry");
    const std::uint16_t nameLength = Get<std::uint16_t>(key, entry + 8, "a BIF entry");
    if (nameAt + static_cast<std::size_t>(nameLength) > key.size()) throw std::runtime_error("a BIF's name runs past the end of chitin.key");
    std::string bifName(key.begin() + nameAt, key.begin() + nameAt + nameLength);
    bifName.erase(std::find(bifName.begin(), bifName.end(), '\0'), bifName.end());
    std::replace(bifName.begin(), bifName.end(), '\\', '/');
    const std::vector<std::uint8_t> bytes = ReadAll(gameDir / bifName);
    if (bytes.size() < 20 || std::memcmp(bytes.data(), "BIFFV1  ", 8) != 0) throw std::runtime_error(bifName + " is not a BIFF V1 file");
    const std::uint32_t variable = Get<std::uint32_t>(bytes, 8, "the BIF's header"), table = Get<std::uint32_t>(bytes, 16, "the BIF's header");
    const std::uint32_t index = *id & 0xFFFFF;
    if (index >= variable) throw std::runtime_error(file + " is resource " + std::to_string(index) + " of " + bifName + "'s " + std::to_string(variable));
    const std::size_t row = table + static_cast<std::size_t>(index) * 16;
    if ((Get<std::uint32_t>(bytes, row, "the BIF's resource table") & 0xFFFFF) != index)
        throw std::runtime_error(bifName + "'s resource " + std::to_string(index) + " is not the one chitin.key names");
    const std::uint32_t offset = Get<std::uint32_t>(bytes, row + 4, "the BIF's resource table");
    const std::uint32_t size = Get<std::uint32_t>(bytes, row + 8, "the BIF's resource table");
    if (offset > bytes.size() || bytes.size() - offset < size) throw std::runtime_error(file + " runs past the end of " + bifName);
    return {bytes.begin() + offset, bytes.begin() + offset + size};
}

int ScriptInteger(const std::string& source, const std::string& name) {
    // Comments become spaces, so a declaration commented out is not one.
    std::string text = source;
    for (std::size_t i = 0; i + 1 < text.size(); ++i) {
        if (text[i] == '/' && text[i + 1] == '/') {
            while (i < text.size() && text[i] != '\n') text[i++] = ' ';
        } else if (text[i] == '/' && text[i + 1] == '*') {
            const std::size_t end = text.find("*/", i + 2);
            const std::size_t stop = end == std::string::npos ? text.size() : end + 2;
            std::fill(text.begin() + static_cast<std::ptrdiff_t>(i), text.begin() + static_cast<std::ptrdiff_t>(stop), ' ');
            i = stop - 1;
        }
    }
    std::optional<int> found;
    for (std::size_t at = text.find(name); at != std::string::npos; at = text.find(name, at + 1)) {
        // The name whole, declared `int NAME = value;`.
        const auto word = [](char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; };
        if ((at > 0 && word(text[at - 1])) || (at + name.size() < text.size() && word(text[at + name.size()]))) continue;
        std::size_t before = at;
        while (before > 0 && (text[before - 1] == ' ' || text[before - 1] == '	')) --before;
        if (before < 3 || text.compare(before - 3, 3, "int") != 0 || (before > 3 && word(text[before - 4]))) continue;
        std::size_t i = at + name.size();
        while (i < text.size() && (text[i] == ' ' || text[i] == '	')) ++i;
        if (i >= text.size() || text[i] != '=') continue;
        ++i;
        while (i < text.size() && (text[i] == ' ' || text[i] == '	')) ++i;
        const bool negative = i < text.size() && text[i] == '-';
        if (negative) ++i;
        const std::size_t digits = i;
        long long value = 0;
        while (i < text.size() && std::isdigit(static_cast<unsigned char>(text[i])) && value < 0x7FFFFFFF) value = value * 10 + (text[i++] - '0');
        while (i < text.size() && (text[i] == ' ' || text[i] == '	')) ++i;
        if (i == digits || i >= text.size() || text[i] != ';' || value > 0x7FFFFFFF)
            throw std::runtime_error("nwscript.nss declares " + name + " as something other than a whole number");
        if (found) throw std::runtime_error("nwscript.nss declares " + name + " twice");
        found = static_cast<int>(negative ? -value : value);
    }
    if (!found) throw std::runtime_error("nwscript.nss declares no " + name);
    return *found;
}

}  // namespace uht::odyssey::resources
