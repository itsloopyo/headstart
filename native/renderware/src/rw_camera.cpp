// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "rw_camera.h"

#include <Windows.h>

#include <algorithm>
#include <cstring>
#include <map>

#include <cameraunlock/memory/safe_memory.h>

#include "rw_types.h"

namespace uht::rw::discovery {
namespace {

template <class T>
T At(std::uintptr_t address) {
    T out;
    std::memcpy(&out, reinterpret_cast<const void*>(address), sizeof(T));
    return out;
}

// How many of the checks below `object` passes, in order; kChecks when it is a camera.
constexpr int kChecks = 6;

int Unguarded(std::uintptr_t object, const IsReadable& readable, const IsCode& code, Camera& out) {
    if (object % 4 != 0 || !readable(object, camera::kExtent)) return 0;
    if (At<std::uint8_t>(object + camera::kType) != kTypeCamera) return 0;
    const auto projection = At<std::uint32_t>(object + camera::kProjection);
    if (projection != 1 && projection != 2) return 1;
    if (!code(At<std::uint32_t>(object + camera::kBeginUpdate)) || !code(At<std::uint32_t>(object + camera::kEndUpdate)))
        return 2;
    if (!code(At<std::uint32_t>(object + camera::kSync))) return 3;
    const auto frame = At<std::uint32_t>(object + camera::kFrame);
    if (!frame || frame % 4 != 0 || !readable(frame, frame::Extent()) || At<std::uint8_t>(frame + frame::kType) != kTypeFrame)
        return 4;
    const auto raster = At<std::uint32_t>(object + camera::kFrameBuffer);
    if (!raster || raster % 4 != 0 || !readable(raster, raster::kExtent)) return 5;
    const auto width = At<std::int32_t>(raster + raster::kWidth);
    const auto height = At<std::int32_t>(raster + raster::kHeight);
    if (width <= 0 || height <= 0 || width > 32768 || height > 32768) return 5;
    out.object = object;
    out.width = width;
    out.height = height;
    out.rasterType = At<std::uint8_t>(raster + raster::kType) & kRasterTypeMask;
    return kChecks;
}

int Guarded(std::uintptr_t object, const IsReadable& readable, const IsCode& code, Camera& out) {
    __try {
        return Unguarded(object, readable, code, out);
    } __except (cameraunlock::memory::MemoryFaultFilter(GetExceptionInformation())) {
        return 0;
    }
}

}  // namespace

// The game allocates and frees while this runs, so a page checked a moment
// ago can be gone by the read; a fault is a candidate that is not a camera.
bool LooksLikeCamera(std::uintptr_t object, const IsReadable& readable, const IsCode& code, Camera& out) {
    return Guarded(object, readable, code, out) == kChecks;
}

std::string Census(const std::vector<std::pair<std::uintptr_t, std::size_t>>& spans, const IsReadable& readable, const IsCode& code) {
    static const char* const kStage[kChecks] = {"type 4", "a projection of 1 or 2", "update callbacks in code",
                                                "a sync callback in code", "a frame of type 0", "a raster with a size"};
    int reached[kChecks + 1] = {};
    std::vector<std::uintptr_t> nearest;
    int best = 2;
    constexpr std::size_t kChunk = 1 << 20;
    std::vector<std::uint8_t> buffer(kChunk);
    for (const auto& [start, size] : spans) {
        for (std::size_t done = 0; done < size; done += kChunk) {
            const std::size_t n = std::min(kChunk, size - done);
            SIZE_T got = 0;
            if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(start + done), buffer.data(), n, &got)) continue;
            for (std::size_t i = (4 - (start + done) % 4) % 4; i + 4 <= got; i += 4) {
                if (buffer[i] != kTypeCamera) continue;
                Camera c;
                const int stage = Guarded(start + done + i, readable, code, c);
                ++reached[stage];
                if (stage > best) best = stage, nearest.clear();
                if (stage == best && nearest.size() < 4) nearest.push_back(start + done + i);
            }
        }
    }
    std::string out;
    char line[160];
    for (int stage = 1; stage < kChecks; ++stage) {
        std::snprintf(line, sizeof(line), "%s%d stopped short of %s", out.empty() ? "" : ", ", reached[stage], kStage[stage]);
        out += line;
    }
    std::snprintf(line, sizeof(line), "; %d cameras", reached[kChecks]);
    out += line;
    for (const std::uintptr_t a : nearest) {
        std::snprintf(line, sizeof(line), "; %08X:", static_cast<unsigned>(a));
        out += line;
        for (std::size_t k = 0; k < 0x90 && readable(a + k, 4); k += 4) {
            std::snprintf(line, sizeof(line), " %08X", At<std::uint32_t>(a + k));
            out += line;
        }
    }
    return out;
}

std::vector<Camera> FromPointers(const std::vector<std::pair<std::uintptr_t, std::size_t>>& spans, const IsReadable& readable,
                                 const IsCode& code) {
    std::map<std::uintptr_t, Camera> found;
    for (const auto& [start, size] : spans) {
        if (!readable(start, size)) continue;
        for (std::uintptr_t at = (start + 3) & ~std::uintptr_t{3}; at + 4 <= start + size; at += 4) {
            const auto value = At<std::uint32_t>(at);
            if (value < 0x10000 || value % 4 != 0) continue;
            if (const auto it = found.find(value); it != found.end()) {
                it->second.globals.push_back(at);
                continue;
            }
            Camera c;
            if (!LooksLikeCamera(value, readable, code, c)) continue;
            c.globals.push_back(at);
            found.emplace(value, std::move(c));
        }
    }
    std::vector<Camera> out;
    for (auto& [object, c] : found) out.push_back(std::move(c));
    return out;
}

std::vector<Camera> FromObjects(const std::vector<std::pair<std::uintptr_t, std::size_t>>& spans, const IsReadable& readable,
                                const IsCode& code) {
    // The heap changes under the scan, so it is read a chunk at a time through
    // ReadProcessMemory, which fails where a page has gone instead of faulting.
    constexpr std::size_t kChunk = 1 << 20;
    std::vector<std::uint8_t> buffer(kChunk);
    std::vector<Camera> out;
    for (const auto& [start, size] : spans) {
        for (std::size_t done = 0; done < size; done += kChunk) {
            const std::size_t n = std::min(kChunk, size - done);
            SIZE_T got = 0;
            if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(start + done), buffer.data(), n, &got))
                continue;
            for (std::size_t i = (4 - (start + done) % 4) % 4; i + 4 <= got; i += 4) {
                if (buffer[i] != kTypeCamera) continue;
                Camera c;
                if (LooksLikeCamera(start + done + i, readable, code, c)) out.push_back(std::move(c));
            }
        }
    }
    return out;
}

std::uintptr_t ChooseScene(const std::vector<Camera>& found, int clientWidth, int clientHeight, std::string& why) {
    std::vector<const Camera*> onScreen;
    for (const Camera& c : found)
        if (c.rasterType == kRasterTypeCamera) onScreen.push_back(&c);
    if (onScreen.empty()) {
        why = found.empty() ? "no RwCamera was found" : "no RwCamera draws into a camera raster";
        return 0;
    }
    std::vector<const Camera*> matching;
    for (const Camera* c : onScreen)
        if (c->width == clientWidth && c->height == clientHeight) matching.push_back(c);
    if (matching.size() == 1) return matching.front()->object;
    if (matching.size() > 1) {
        why = std::to_string(matching.size()) + " RwCameras draw into a camera raster the size of the window";
        return 0;
    }
    const auto area = [](const Camera* c) { return static_cast<long long>(c->width) * c->height; };
    std::sort(onScreen.begin(), onScreen.end(), [&area](const Camera* a, const Camera* b) { return area(a) > area(b); });
    if (onScreen.size() > 1 && area(onScreen[0]) == area(onScreen[1])) {
        why = "two RwCameras draw into camera rasters of the same largest size, and neither is the window's";
        return 0;
    }
    return onScreen.front()->object;
}

}  // namespace uht::rw::discovery
