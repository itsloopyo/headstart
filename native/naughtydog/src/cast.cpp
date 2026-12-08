// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "cast.h"

#include <Windows.h>

#include <cmath>
#include <cstring>
#include <stdexcept>
#include <string>

namespace uht::nd::cast {
namespace {

using JobFn = void(__fastcall*)(void* job);
using OpenFn = void(__fastcall*)(void* job, int probes, int hitsPerProbe, int flags, int client, void* none, int zero);
using KickFn = void(__fastcall*)(void* job, const char* file, int line, const char* function, int probes);
using SettingsFn = void*(__fastcall*)(void* out, void* player);
using FilterFn = void(__fastcall*)(void* filter);

constexpr std::size_t kJobRoom = 0x200;
constexpr std::size_t kSettingsRoom = 0x80;

template <class T>
T Field(const std::uint8_t* p, std::uint32_t offset) {
    T v;
    std::memcpy(&v, p + offset, sizeof(v));
    return v;
}

}  // namespace

Caster::Caster(std::uintptr_t module, const found::Cast& c) : module_(module), c_(c) {
    if (c.bytes > kJobRoom) throw std::runtime_error("the engine's cast job is " + std::to_string(c.bytes) + " bytes, more than the room kept for it");
    for (const std::uint32_t field : {c.flags, c.probeCount, c.probes, c.filters, c.filtersEnd, c.hitCounts, c.hits})
        if (field + 8 > c.bytes)
            throw std::runtime_error("the engine's cast job keeps a field at +" + std::to_string(field) + ", past its " + std::to_string(c.bytes) + " bytes");
    // A hit keeps where it touched in its first 12 bytes, before its fraction.
    if (c.probeBytes < 0x20 || c.hitT < 0x10 || c.hitT + 4 > c.hitBytes)
        throw std::runtime_error("the engine's cast job keeps a probe in " + std::to_string(c.probeBytes) + " bytes and a hit's fraction at +" +
                                 std::to_string(c.hitT) + " of " + std::to_string(c.hitBytes) +
                                 ", which a start, an end, a point touched and a fraction do not fit");
}

Settings Caster::Settle(void* player) const {
    const found::Cast& c = c_;
    if (c.settingsFilter + c.filterBytes > kSettingsRoom || c.settingsFloats.size() != 3)
        throw std::runtime_error("the camera's aim probe settings do not fit the room kept for them");
    alignas(64) std::uint8_t settings[kSettingsRoom] = {};
    reinterpret_cast<SettingsFn>(module_ + c.settings)(settings, player);
    Settings s;
    s.filter.assign(settings + c.settingsFilter, settings + c.settingsFilter + c.filterBytes);
    reinterpret_cast<FilterFn>(module_ + c.filterDone)(settings + c.settingsFilter);
    s.start = Field<float>(settings, c.settingsFloats[0]);
    s.length = Field<float>(settings, c.settingsFloats[1]);
    s.radius = Field<float>(settings, c.settingsFloats[2]);
    if (!(s.start >= 0 && s.start < 10 && s.length > 1 && s.length < 10000 && s.radius >= 0 && s.radius < 1))
        throw std::runtime_error("the camera's aim probe settings read " + std::to_string(s.start) + " m ahead, " + std::to_string(s.length) +
                                 " m long and " + std::to_string(s.radius) + " m wide, which no probe is");
    return s;
}

void Caster::Cast(const Settings& with, const V3& from, const V3& to, double radius, int most, Answer& a) const {
    const found::Cast& c = c_;
    const std::uintptr_t m = module_;
    alignas(64) std::uint8_t job[kJobRoom];
    std::memset(job, 0, c.bytes);
    reinterpret_cast<JobFn>(m + c.construct)(job);
    const std::uint64_t table = m + c.vtable;
    std::memcpy(job, &table, sizeof(table));
    reinterpret_cast<OpenFn>(m + c.open)(job, 1, most, static_cast<int>(c.openFlags), static_cast<int>(c.client), nullptr, 0);
    a.ran = false;
    a.hits.clear();
    if (Field<std::uint32_t>(job, c.probeCount) == 1) {
        auto* probe = Field<float*>(job, c.probes);
        const float start[4] = {static_cast<float>(from.x), static_cast<float>(from.y), static_cast<float>(from.z), static_cast<float>(radius)};
        const float end[4] = {static_cast<float>(to.x), static_cast<float>(to.y), static_cast<float>(to.z), 1.0f};
        std::memcpy(probe, start, sizeof(start));
        std::memcpy(probe + 4, end, sizeof(end));
        auto* filters = Field<std::uint8_t*>(job, c.filters);
        if (Field<std::uint8_t*>(job, c.filtersEnd) - filters < static_cast<std::ptrdiff_t>(with.filter.size())) {
            reinterpret_cast<JobFn>(m + c.close)(job);
            throw std::runtime_error("the engine's cast job keeps less room for a probe's filter than the aim probe's " +
                                     std::to_string(with.filter.size()) + " bytes");
        }
        std::memcpy(filters, with.filter.data(), with.filter.size());
        // The kick's last argument, when not 0, replaces the probe count the job was opened with (it stores it at the
        // count only when nonzero, read 2026-11-12, 1.6.10721.0105).
        reinterpret_cast<KickFn>(m + c.kick)(job, __FILE__, __LINE__, "uht::nd::cast::Caster::Cast", 0);
        // Wait whatever the game's ready says: it says whether the job was opened this game frame, and the game may
        // have moved to the next while this ran; wait itself returns at once for a job that was not kicked or is
        // done, and the job lives on this stack, so it must be finished before it is closed.
        reinterpret_cast<JobFn>(m + c.wait)(job);
        a.ran = (Field<std::uint32_t>(job, c.flags) & c.done) && Field<std::uint32_t>(job, c.probeCount) == 1;
        if (a.ran) {
            // The probe's hits follow one another from its first, as the game's own cast of five hits a probe (7e70d0,
            // 1.6.10721.0105) walks them while its index is under the dword count.
            const std::uint32_t count = Field<std::uint32_t>(Field<std::uint8_t*>(job, c.hitCounts), 0);
            const std::uint8_t* hits = Field<std::uint8_t*>(job, c.hits);
            for (std::uint32_t i = 0; i < count && i < static_cast<std::uint32_t>(most); ++i) {
                const std::uint8_t* hit = hits + static_cast<std::size_t>(i) * c.hitBytes;
                Hit h;
                h.fraction = Field<float>(hit, c.hitT);
                h.contact = {Field<float>(hit, 0), Field<float>(hit, 4), Field<float>(hit, 8)};
                if (!(h.fraction >= 0 && h.fraction <= 1)) {
                    reinterpret_cast<JobFn>(m + c.close)(job);
                    throw std::runtime_error("the engine's cast answered a hit " + std::to_string(h.fraction) + " of the way along");
                }
                a.hits.push_back(h);
            }
        }
    }
    reinterpret_cast<JobFn>(m + c.close)(job);
}

}  // namespace uht::nd::cast
