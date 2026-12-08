// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

#include <cameraunlock/memory/x86_decode.h>

namespace uht::nd::found {

// A PE image laid out as the loader maps it: headers at 0, each section at its RVA.
class Image {
public:
    // `pointersAt` is the address the image's absolute pointers count from: where it was loaded, or for a file
    // mapped without its relocations, its preferred base.
    Image(const std::uint8_t* base, std::size_t size, std::uint64_t pointersAt);

    const std::uint8_t* Base() const { return base_; }
    std::uint64_t PointersAt() const { return pointersAt_; }
    bool Has(std::uint64_t rva, std::uint64_t len) const { return rva + len <= size_ && rva + len >= rva; }
    // Every RVA in the read-only data and the code where `bytes` occur.
    std::vector<std::uint32_t> FindData(const void* bytes, std::size_t n) const;
    // Every RVA in the code where a 32-bit little-endian `value` occurs.
    std::vector<std::uint32_t> FindDword(std::uint32_t value) const;
    // The instructions in the code whose RIP-relative operand names `target`.
    std::vector<std::uint32_t> RipRefs(std::uint32_t target) const;
    // The instructions in the code whose RIP-relative operand names a target in [begin, end), with the target.
    std::vector<std::pair<std::uint32_t, std::uint32_t>> RipRefsBetween(std::uint32_t begin, std::uint32_t end) const;
    // The rel32 calls in the code to `target`.
    std::vector<std::uint32_t> CallsTo(std::uint32_t target) const;
    // Whether the read-only data holds a pointer to `rva`, as a table of virtual functions does.
    bool PointedAt(std::uint32_t rva) const;
    // [begin, end) of the exception directory's entry holding `rva`: one part of
    // a function the compiler split, or all of one it did not; nothing for a leaf.
    std::optional<std::pair<std::uint32_t, std::uint32_t>> PartOf(std::uint32_t rva) const;
    // The start of the function holding `rva`, its chained parts followed back
    // to the one that starts it.
    std::optional<std::uint32_t> FunctionOf(std::uint32_t rva) const;
    std::optional<::cameraunlock::memory::Insn> Decode(std::uint32_t rva) const;
    // The instructions from `begin` up to `end`, stopping early at one that does not decode.
    std::vector<::cameraunlock::memory::Insn> DecodeRange(std::uint32_t begin, std::uint32_t end) const;

private:
    const std::uint8_t* base_;
    std::size_t size_;
    std::uint64_t pointersAt_;
    std::pair<std::uint32_t, std::uint32_t> text_{}, rdata_{}, pdata_{};
};

}  // namespace uht::nd::found
