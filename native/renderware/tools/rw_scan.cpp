// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// rw_scan <profile.toml> <exe>: runs a profile's [[find]] shapes over a
// game's exe file outside the game, laid out section by section as the loader
// would, as the backend runs them inside it, and prints what they found, where
// each value then lies and each [layout] field.

#include <Windows.h>

#include <cstdio>
#include <fstream>
#include <iterator>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "rw_find.h"
#include "rw_profile.h"

using namespace uht::rw;

namespace {

std::vector<std::uint8_t> ReadFile(const char* path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error(std::string("cannot open ") + path);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

template <class T>
T At(const std::vector<std::uint8_t>& bytes, std::size_t offset) {
    if (offset + sizeof(T) > bytes.size()) throw std::runtime_error("the file ends inside its PE headers");
    T out;
    std::memcpy(&out, bytes.data() + offset, sizeof(T));
    return out;
}

struct Mapped {
    std::vector<std::uint8_t> bytes;
    find::Image image;
};

Mapped Map(const std::vector<std::uint8_t>& file) {
    const auto dos = At<IMAGE_DOS_HEADER>(file, 0);
    if (dos.e_magic != IMAGE_DOS_SIGNATURE) throw std::runtime_error("not a PE file");
    const auto nt = At<IMAGE_NT_HEADERS32>(file, static_cast<std::size_t>(dos.e_lfanew));
    if (nt.Signature != IMAGE_NT_SIGNATURE || nt.OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR32_MAGIC)
        throw std::runtime_error("not a 32-bit PE image");
    Mapped m;
    const std::uint32_t size = nt.OptionalHeader.SizeOfImage;
    m.bytes.assign(size, 0);
    const std::size_t first = static_cast<std::size_t>(dos.e_lfanew) + offsetof(IMAGE_NT_HEADERS32, OptionalHeader) +
                              nt.FileHeader.SizeOfOptionalHeader;
    std::memcpy(m.bytes.data(), file.data(), std::min<std::size_t>(nt.OptionalHeader.SizeOfHeaders, file.size()));
    m.image.base = nt.OptionalHeader.ImageBase;
    m.image.size = size;
    for (WORD i = 0; i < nt.FileHeader.NumberOfSections; ++i) {
        const auto s = At<IMAGE_SECTION_HEADER>(file, first + i * sizeof(IMAGE_SECTION_HEADER));
        const std::uint32_t extent = std::min(std::max(s.Misc.VirtualSize, s.SizeOfRawData), size - s.VirtualAddress);
        if (s.SizeOfRawData) {
            const std::size_t n = std::min<std::size_t>({s.SizeOfRawData, extent, file.size() - s.PointerToRawData});
            std::memcpy(m.bytes.data() + s.VirtualAddress, file.data() + s.PointerToRawData, n);
        }
        if (s.Characteristics & IMAGE_SCN_MEM_EXECUTE)
            m.image.code.emplace_back(m.image.base + s.VirtualAddress, m.image.base + s.VirtualAddress + extent);
    }
    m.image.bytes = m.bytes.data();
    return m;
}

std::string Text(const std::vector<std::uint8_t>& bytes) { return {bytes.begin(), bytes.end()}; }

}  // namespace

int main(int argc, char** argv) {
    if (argc != 3) {
        std::fprintf(stderr, "usage: rw_scan <profile.toml> <exe>\n");
        return 2;
    }
    try {
        const profile::Profile p = profile::Parse(Text(ReadFile(argv[1])), argv[1]);
        const Mapped m = Map(ReadFile(argv[2]));
        std::printf("image: base %X, size %X, %zu code sections\n", m.image.base, m.image.size, m.image.code.size());
        const find::Names found = find::Resolve(p.finds, m.image, [](const std::string& line) { std::printf("%s\n", line.c_str()); });
        for (const auto& [name, value] : found) std::printf("found %s = %X\n", name.c_str(), value);
        int missing = 0;
        const auto get = [&](const std::string& n, std::string& out) {
            const auto it = found.find(n);
            char text[32];
            if (it == found.end()) {
                ++missing;
                out += " " + n + "?";
                return 0u;
            }
            std::snprintf(text, sizeof(text), "%X", it->second);
            out += text;
            return it->second;
        };
        for (const auto& [name, v] : p.values) {
            std::string line;
            std::uint32_t at = 0;
            for (const std::string& n : v.at) {
                std::string ignored;
                at += get(n, ignored);
            }
            char text[32];
            std::snprintf(text, sizeof(text), "%X", at);
            line += text;
            if (!v.index.empty()) {
                line += " + " + v.index + " * ";
                get(v.stride, line);
            }
            if (!v.hops.empty()) {
                line += ", hops";
                for (const std::string& h : v.hops) {
                    line += " ";
                    get(h, line);
                }
            }
            if (!v.mask.empty()) {
                line += ", mask ";
                get(v.mask, line);
            }
            std::printf("value %s = %s\n", name.c_str(), line.c_str());
        }
        for (const auto& [key, capture] : p.layout) {
            std::string line;
            get(capture, line);
            std::printf("layout %s = %s\n", key.c_str(), line.c_str());
        }
        for (const std::string& f : profile::FunctionsUsed(p)) {
            std::string line;
            get(f, line);
            std::printf("function %s = %s\n", f.c_str(), line.c_str());
        }
        return missing ? 1 : 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "rw_scan: %s\n", e.what());
        return 2;
    }
}
