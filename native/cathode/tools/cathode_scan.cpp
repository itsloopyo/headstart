// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// cathode_scan <AI.exe>: maps the exe and applies its base relocations,
// as the loader would, and prints everything the backend's discovery finds in
// it, or why a part was not found. Offline proof that discovery still reads a
// build.

#include <Windows.h>

#include <cstdio>
#include <exception>
#include <optional>
#include <string>

#include <cameraunlock/memory/exe_mapper.h>

#include "code.h"
#include "discover.h"

using namespace uht::cathode;
namespace code = ::uht::obscure::code;

namespace {

std::uintptr_t g_base = 0, g_size = 0, g_preferred = 0;
// Read until the scan ends.
std::optional<cameraunlock::memory::MappedExe> g_exe;

// An address in the mapped copy as the exe's own; an offset as it is.
unsigned Show(std::uintptr_t v) { return static_cast<unsigned>(v >= g_base && v < g_base + g_size ? v - g_base + g_preferred : v); }

std::uintptr_t Map(const char* path) {
    g_exe = cameraunlock::memory::MapExe(path, cameraunlock::memory::PointersAt::WhereItLies);
    const cameraunlock::memory::MappedExe& m = *g_exe;
    std::printf("mapped at %08X (preferred %08X), %zu relocations applied; addresses below are at the preferred base\n",
                static_cast<unsigned>(m.Address()), static_cast<unsigned>(m.PreferredBase()), m.Relocations());
    g_base = m.Address();
    g_size = m.SizeOfImage();
    g_preferred = static_cast<std::uintptr_t>(m.PreferredBase());
    return g_base;
}

void Row(const char* name, std::uintptr_t v) { std::printf("  %-22s %X\n", name, Show(v)); }

template <class T, class F>
void Part(const char* name, const found::Part<T>& p, F&& print) {
    if (!p.value) {
        std::printf("%s: NOT FOUND: %s\n", name, p.why.c_str());
        return;
    }
    std::printf("%s:\n", name);
    print(*p.value);
}

}  // namespace

int main(int argc, char** argv) {
    if (argc != 2) {
        std::fprintf(stderr, "usage: cathode_scan <AI.exe>\n");
        return 2;
    }
    try {
        const DWORD mapped = GetTickCount();
        const code::Code code(code::FromHeaders(Map(argv[1])));
        const DWORD started = GetTickCount();
        const found::Found f = found::Discover(code);
        std::printf("indexed in %lu ms, found in %lu ms\n", started - mapped, GetTickCount() - started);
        Part("tasks", f.tasks, [](const found::Tasks& t) {
            for (const auto& [name, at] : t.byName) Row(name.c_str(), at);
        });
        std::printf("publish:\n");
        [](const found::Publish& p) {
            Row("function", p.function), Row("primary", p.primary), Row("primaryEnabled", p.primaryEnabled);
            Row("primarySuppressed", p.primarySuppressed), Row("secondaryLive", p.secondaryLive), Row("secondary", p.secondary);
            Row("playerCameras[0]", p.playerCameras[0]), Row("playerCameras[1]", p.playerCameras[1]);
            Row("orientation", p.orientation), Row("position", p.position), Row("fov", p.fov);
            Row("derive", p.derive), Row("derivedEye", p.derivedEye), Row("derivedForward", p.derivedForward);
        }(f.publish);
        Part("pause", f.pause, [](const found::Pause& p) { Row("holder", p.holder), Row("field", p.field), Row("mask", p.mask); });
        Part("raycast", f.raycast, [](const found::Raycast& r) {
            Row("function", r.function), Row("world", r.world);
            for (std::size_t i = 0; i < r.layers.size(); ++i) std::printf("  layer %zu %s\n", i, r.layers[i].c_str());
        });
        Part("hud", f.hud, [](const found::Hud& h) { Row("manager", h.manager), Row("find", h.find), Row("player", h.player), Row("viewport", h.viewport); });
        Part("modifier", f.modifier, [](const found::Modifier& m) {
            Row("find", m.find), Row("type", m.type), Row("name", m.name), Row("requested", m.requested);
        });
    } catch (const std::exception& e) {
        std::printf("FAILED: %s\n", e.what());
        return 1;
    }
    return 0;
}
