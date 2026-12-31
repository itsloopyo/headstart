// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <Windows.h>

#include <array>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>

#include "vr/vr_math.h"

// HeadStart's app as a game sees it: the two blocks of memory the two talk through (the table in
// crates/headstart-headset/src/vr/share.rs).
namespace uht::test {

// A process id that is nobody's, for the names of shared memory. Each run of the tests has its own, as two can be
// under way at once.
inline DWORD NoProcess(DWORD n) { return 0x80000000 | GetCurrentProcessId() << 3 | n; }

inline std::uint32_t U32(const unsigned char* block, std::size_t at) {
    std::uint32_t v;
    std::memcpy(&v, block + at, sizeof v);
    return v;
}

// The app's side of the View, written at the offsets of the table in share.rs and not through ViewBlock.
class App {
public:
    explicit App(DWORD process) {
        const std::wstring name = L"Local\\HeadStart.View." + std::to_wstring(process);
        mapping_ = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, 176, name.c_str());
        at_ = static_cast<unsigned char*>(MapViewOfFile(mapping_, FILE_MAP_WRITE, 0, 0, 0));
    }
    ~App() {
        UnmapViewOfFile(at_);
        CloseHandle(mapping_);
    }
    template <class T>
    void Put(std::size_t at, T v) {
        std::memcpy(at_ + at, &v, sizeof v);
    }
    void Write(std::uint32_t flags, std::uint64_t id, const std::optional<vr::Quat>& panel = std::nullopt) {
        Put<std::uint32_t>(8, ++sequence_);
        Put<std::uint32_t>(0, 0x31565348);
        Put<std::uint32_t>(4, 2);
        Put<std::uint32_t>(12, flags);
        Put<std::uint64_t>(16, id);
        for (std::size_t i = 0; i < 33; ++i) Put<float>(24 + i * 4, static_cast<float>(i) + 0.5f);
        if (panel) Put(140, *panel);
        Put<std::uint32_t>(156, 2064);
        Put<std::uint32_t>(160, 2208);
        if (turnAt) Put(164, *turnAt), Put<std::uint32_t>(12, flags | 2);
        if (raiseMm) Put<std::uint32_t>(12, U32(at_, 12) | raiseMm << 8);
        Put<std::uint32_t>(8, ++sequence_);
    }
    // The same with numbers of the caller's: the 33 floats from the head's pose to the panel's turn.
    void Write(std::uint32_t flags, std::uint64_t id, const std::array<float, 33>& numbers, std::uint32_t width, std::uint32_t height) {
        Put<std::uint32_t>(8, ++sequence_);
        Put<std::uint32_t>(0, 0x31565348);
        Put<std::uint32_t>(4, 2);
        Put<std::uint32_t>(12, flags);
        Put<std::uint64_t>(16, id);
        Put(24, numbers);
        Put<std::uint32_t>(156, width);
        Put<std::uint32_t>(160, height);
        if (turnAt) Put(164, *turnAt), Put<std::uint32_t>(12, flags | 2);
        if (raiseMm) Put<std::uint32_t>(12, U32(at_, 12) | raiseMm << 8);
        Put<std::uint32_t>(8, ++sequence_);
    }
    std::uint32_t sequence_ = 0;
    // Radians. Nothing is a HeadStart from before the setting.
    std::optional<float> turnAt;
    // It is in the numbers of the head's pose already.
    std::uint32_t raiseMm = 0;

private:
    HANDLE mapping_;
    unsigned char* at_;
};

inline std::uint64_t U64(const unsigned char* block, std::size_t at) {
    std::uint64_t v;
    std::memcpy(&v, block + at, sizeof v);
    return v;
}
inline float F32(const unsigned char* block, std::size_t at) {
    float v;
    std::memcpy(&v, block + at, sizeof v);
    return v;
}

// The app's look at what this process shows.
class Shown {
public:
    explicit Shown(DWORD process = GetCurrentProcessId()) : mapping_(Open(process)) {
        if (!mapping_) throw std::runtime_error("the block is not there");
        // Refused where the mapping is shorter than version 2.
        at = static_cast<const unsigned char*>(MapViewOfFile(mapping_, FILE_MAP_READ, 0, 0, 104));
        if (!at) throw std::runtime_error("the block is short");
    }
    ~Shown() {
        UnmapViewOfFile(at);
        CloseHandle(mapping_);
    }
    // Once the frame after `frames` is there.
    bool After(std::uint64_t frames) const {
        for (int i = 0; i < 1000 && U64(at, 32) <= frames; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        return U64(at, 32) == frames + 1 && U32(at, 8) % 2 == 0;
    }
    // Whether anything is said for the process.
    static bool There(DWORD process) {
        const HANDLE mapping = Open(process);
        if (mapping) CloseHandle(mapping);
        return mapping != nullptr;
    }
    const unsigned char* at;

private:
    static HANDLE Open(DWORD process) {
        const std::wstring name = L"Local\\HeadStart.Stereo." + std::to_wstring(process);
        return OpenFileMappingW(FILE_MAP_READ, FALSE, name.c_str());
    }
    HANDLE mapping_;
};

}  // namespace uht::test
