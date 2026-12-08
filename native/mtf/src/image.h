// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

// The game's image as the backend reads it: its committed ranges, sorted by
// what the pages allow (code, read-only data, writable data). The ranges come
// from the pages of the running game, never from the section table's flags,
// which do not describe them in every game (Resident Evil 5). A test builds
// one over a buffer of its own.
namespace uht::mtf::image {

struct Range {
    std::uintptr_t begin = 0, end = 0;
    bool Holds(std::uintptr_t p, std::size_t n = 1) const { return p >= begin && p + n <= end && p + n >= p; }
};

class Image {
public:
    Image(std::uintptr_t base, std::uintptr_t end, std::vector<Range> code, std::vector<Range> readOnly, std::vector<Range> writable)
        : base_(base), end_(end), code_(std::move(code)), readOnly_(std::move(readOnly)), writable_(std::move(writable)) {}

    // The running exe's image, read from its pages.
    static Image Running();

    std::uintptr_t Base() const { return base_; }
    bool Holds(std::uintptr_t p) const { return p >= base_ && p < end_; }
    bool InCode(std::uintptr_t p) const { return In(code_, p); }
    bool InData(std::uintptr_t p) const { return In(readOnly_, p) || In(writable_, p); }
    bool InWritable(std::uintptr_t p) const { return In(writable_, p); }
    const std::vector<Range>& Code() const { return code_; }
    const std::vector<Range>& ReadOnly() const { return readOnly_; }
    const std::vector<Range>& Writable() const { return writable_; }

    // A dword of the image, or false where none is mapped.
    bool U32(std::uintptr_t p, std::uint32_t& out) const;
    // A pointer of the image (the backend's own size), or false where none is mapped.
    bool Ptr(std::uintptr_t p, std::uintptr_t& out) const;
    // The NUL-ended printable string at `p` (at most 127 characters), or "".
    std::string CString(std::uintptr_t p) const;
    // "exe+1234" for a log line.
    std::string Name(std::uintptr_t p) const;

private:
    static bool In(const std::vector<Range>& ranges, std::uintptr_t p);
    std::uintptr_t base_, end_;
    std::vector<Range> code_, readOnly_, writable_;
};

// Every address in `r` where `bytes` starts (`bytes` may hold -1 for "any byte").
// Throws when a page of `r` cannot be read.
std::vector<std::uintptr_t> Find(const Range& r, const std::vector<int>& bytes);

// Every pointer-aligned address in `r` holding the pointer `value`. Throws as Find does.
std::vector<std::uintptr_t> FindPtr(const Range& r, std::uintptr_t value);

}  // namespace uht::mtf::image
