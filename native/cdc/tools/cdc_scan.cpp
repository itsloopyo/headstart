// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// cdc_scan <dxhr.exe | DXHRDC.exe>: maps the exe and applies its base relocations,
// as the loader would, and prints everything the backend's discovery finds in
// it, or why a part was not found. Offline proof that discovery still reads a
// build.

#include <Windows.h>

#include <cstdio>
#include <exception>
#include <stdexcept>
#include <optional>
#include <string>

#include <cameraunlock/memory/exe_mapper.h>

#include "code.h"
#include "discover.h"

using namespace uht::cdc;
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
        std::fprintf(stderr, "usage: cdc_scan <dxhr.exe | DXHRDC.exe>\n");
        return 2;
    }
    try {
        const DWORD mapped = GetTickCount();
        const code::Code code(code::FromHeaders(Map(argv[1])));
        const DWORD started = GetTickCount();
        const found::Found f = found::Discover(code);
        std::printf("indexed in %lu ms, found in %lu ms\n", started - mapped, GetTickCount() - started);
        const found::Camera& c = f.camera;
        std::printf("camera:\n");
        Row("update", c.update), Row("active", c.active), Row("tanHalfFov", c.tanHalfFov), Row("fovSlot", c.fovSlot);
        Row("worldSlot", c.worldSlot), Row("worldMember", c.worldMember), Row("managerWorldSlot", c.managerWorldSlot);
        Row("playerCamera", c.playerCamera);
        for (const std::uintptr_t r : c.renderReads) Row("render read", r);
        Part("frame", f.frame, [](const found::Frame& x) { Row("aspect", x.aspect), Row("nearPlane", x.nearPlane); });
        std::printf("trace:\n");
        [](const found::Trace& t) {
            Row("aimCast", t.aimCast), Row("world", t.world), Row("traceSlot", t.traceSlot), Row("kind", t.kind);
            std::printf("  %-22s %.4f\n", "unitsPerMetre", t.unitsPerMetre);
        }(f.trace);
        Part("hit", f.hit, [](const found::Hit& h) {
            Row("size", h.size), Row("point", h.point);
            if (h.normal) Row("normal", *h.normal);
            else std::printf("  %-22s NOT FOUND: %s\n", "normal", h.normalWhy.c_str());
        });
        Part("player", f.player, [](const found::Player& p) { Row("context", p.context), Row("slot", p.slot), Row("member", p.member); });
        Part("reticle", f.reticle, [](const found::Reticle& r) {
            Row("update", r.update), Row("movie", r.movie), Row("visibleRectSlot", r.visibleRectSlot), Row("stageSize", r.stageSize);
            Row("movieVtable", r.movieVtable), Row("setVariableSlot", r.setVariableSlot), Row("gfxMovie", r.gfxMovie), Row("gfxSlot", r.gfxSlot);
            Row("gfxSetVariable", r.gfxSetVariable), Row("gfxType", r.gfxType), Row("gfxNumberType", r.gfxNumberType), Row("gfxNumber", r.gfxNumber);
            Row("childVtable", r.childVtable), Row("parent", r.parent);
            Row("setVariable", r.setVariable), Row("visibleRect", r.visibleRect), Row("childSetVariable", r.childSetVariable);
            Row("childVisibleRect", r.childVisibleRect);
        });
        Part("sights", f.sights, [](const found::Sights& s) { Row("pawnOf", s.pawnOf), Row("isInState", s.isInState), Row("controller", s.controller), Row("state", s.state), Row("controllerVtable", s.controllerVtable); });
    } catch (const std::exception& e) {
        std::printf("FAILED: %s\n", e.what());
        return 1;
    }
    return 0;
}
