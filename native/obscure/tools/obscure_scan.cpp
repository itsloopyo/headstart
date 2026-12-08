// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// obscure_scan <Obscure.exe>: maps the exe and applies its base relocations,
// as the loader would, and prints everything the backend's discovery finds in
// it, or why a part was not found. Offline proof that discovery still reads a
// build.

#include <Windows.h>

#include <cstdio>
#include <exception>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "code.h"
#include "discover.h"

using namespace uht::obscure;

namespace {

std::uintptr_t g_base = 0, g_size = 0, g_preferred = 0;

// An address in the mapped copy as the exe's own; an offset as it is.
unsigned Show(std::uintptr_t v) { return static_cast<unsigned>(v >= g_base && v < g_base + g_size ? v - g_base + g_preferred : v); }

std::uintptr_t Map(const char* path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error(std::string("cannot open ") + path);
    const std::vector<char> file((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(file.data());
    if (file.size() < sizeof(IMAGE_DOS_HEADER) || dos->e_magic != IMAGE_DOS_SIGNATURE) throw std::runtime_error("not an MZ file");
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(file.data() + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->FileHeader.Machine != IMAGE_FILE_MACHINE_I386)
        throw std::runtime_error("not a 32-bit PE file");
    const std::uintptr_t preferred = nt->OptionalHeader.ImageBase;
    // The exe's own range is usually taken in this process (the loader maps
    // other things low), so it goes anywhere and its base relocations are applied.
    auto* at = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, nt->OptionalHeader.SizeOfImage, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    if (!at) throw std::runtime_error("cannot allocate the image");
    const std::uintptr_t base = reinterpret_cast<std::uintptr_t>(at);
    std::memcpy(at, file.data(), nt->OptionalHeader.SizeOfHeaders);
    const IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt);
    for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++s) {
        if (s->VirtualAddress > nt->OptionalHeader.SizeOfImage) throw std::runtime_error("a section starts past the image");
        std::size_t n = (std::min)(static_cast<std::size_t>(s->SizeOfRawData), file.size() - (std::min)(file.size(), static_cast<std::size_t>(s->PointerToRawData)));
        n = (std::min)(n, static_cast<std::size_t>(nt->OptionalHeader.SizeOfImage - s->VirtualAddress));
        if (n) std::memcpy(at + s->VirtualAddress, file.data() + s->PointerToRawData, n);
    }
    const IMAGE_DATA_DIRECTORY& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_BASERELOC];
    if (!dir.VirtualAddress || !dir.Size) throw std::runtime_error("the exe has no base relocations, so it can only be read at its own base");
    const std::uint32_t delta = static_cast<std::uint32_t>(base - preferred);
    std::size_t fixed = 0;
    for (std::uint32_t off = 0; off + sizeof(IMAGE_BASE_RELOCATION) <= dir.Size;) {
        const auto* block = reinterpret_cast<const IMAGE_BASE_RELOCATION*>(at + dir.VirtualAddress + off);
        if (block->SizeOfBlock < sizeof(IMAGE_BASE_RELOCATION)) break;
        const auto* entries = reinterpret_cast<const std::uint16_t*>(block + 1);
        const std::size_t count = (block->SizeOfBlock - sizeof(IMAGE_BASE_RELOCATION)) / 2;
        for (std::size_t i = 0; i < count; ++i) {
            const unsigned type = entries[i] >> 12;
            if (type == IMAGE_REL_BASED_ABSOLUTE) continue;
            if (type != IMAGE_REL_BASED_HIGHLOW) throw std::runtime_error("a base relocation of a type other than HIGHLOW");
            const std::size_t where = block->VirtualAddress + (entries[i] & 0xFFF);
            if (where + 4 > nt->OptionalHeader.SizeOfImage) throw std::runtime_error("a base relocation points past the image");
            *reinterpret_cast<std::uint32_t*>(at + where) += delta;
            ++fixed;
        }
        off += block->SizeOfBlock;
    }
    std::printf("mapped at %08X (preferred %08X), %zu relocations applied; addresses below are at the preferred base\n",
                static_cast<unsigned>(base), static_cast<unsigned>(preferred), fixed);
    g_base = base;
    g_size = nt->OptionalHeader.SizeOfImage;
    g_preferred = preferred;
    return base;
}

void Row(const char* name, std::uintptr_t v) { std::printf("  %-28s %X\n", name, Show(v)); }

void Rows(const char* name, const std::vector<std::uintptr_t>& v) {
    std::printf("  %-28s", name);
    for (const auto x : v) std::printf(" %X", Show(x));
    std::printf("\n");
}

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
        std::fprintf(stderr, "usage: obscure_scan <Obscure.exe>\n");
        return 2;
    }
    try {
        const code::Code code(code::FromHeaders(Map(argv[1])));
        const DWORD started = GetTickCount();
        found::Found f = found::Discover(code);
        // The dev part is found only in a dev build's Discover; the scan always reads it.
        f.dev.value.reset();
        try {
            if (!f.screen.value) throw std::runtime_error("the display's frame was not found: " + f.screen.why);
            f.dev.value = found::FindDev(code, f.core, *f.screen.value);
        } catch (const std::exception& e) {
            f.dev.why = e.what();
        }
        std::printf("found in %lu ms\n", GetTickCount() - started);
        const auto& c = f.core;
        std::printf("core:\n");
        Row("display", c.display), Row("game", c.game), Row("render", c.render), Row("draw", c.draw);
        Row("setCamera", c.setCamera), Row("levelSetCameraReturn", c.levelSetCameraReturn);
        Row("setFov", c.setFov), Row("buildView", c.buildView), Row("buildProjection", c.buildProjection), Row("buildPlanes", c.buildPlanes);
        Row("playerUpdate", c.playerUpdate), Row("playerTint", c.playerTint);
        Row("renderDisplay", c.renderDisplay), Row("renderWorld", c.renderWorld), Row("renderCamera", c.renderCamera);
        Row("worldCamera", c.worldCamera), Row("levelWorld", c.levelWorld), Row("players", c.players);
        Row("playerCharacter", c.playerCharacter);
        Row("displaySetView", c.displaySetView), Row("displaySetProjection", c.displaySetProjection);
        Row("camera.fovX", c.camera.fovX), Row("camera.fovY", c.camera.fovY), Row("camera.near", c.camera.nearPlane);
        Row("camera.eye", c.camera.eye), Row("camera.right", c.camera.right), Row("camera.up", c.camera.up);
        Row("camera.forward", c.camera.forward), Row("camera.viewDirty", c.camera.viewDirty);
        Row("camera.planesDirty", c.camera.planesDirty), Row("camera.projection", c.camera.projection);
        Part("screen", f.screen, [](const found::Screen& s) {
            Row("present", s.present), Row("vtable", s.vtable), Row("device", s.device), Row("width", s.width);
            Row("height", s.height), Row("begin2D", s.begin2D), Row("end2D", s.end2D), Row("fill", s.fill);
        });
        Part("body", f.body, [](const found::Body& b) {
            Row("characterSkeleton", b.characterSkeleton), Row("position", b.position), Row("facing", b.facing);
            Row("setDirection", b.setDirection), Row("skeletonWorld", b.skeletonWorld), Row("boneCount", b.boneCount);
            Row("bones", b.bones), Row("boneSize", b.boneSize), Row("boneName", b.boneName), Row("boneParent", b.boneParent);
            Row("boneMatrix", b.boneMatrix), Row("boneOrigin", b.boneOrigin), Row("boneSkin", b.boneSkin);
            Row("skin", b.skin), Row("meshDestroy", b.meshDestroy), Row("meshSkeleton", b.meshSkeleton);
        });
        Part("items", f.items, [](const found::Items& it) {
            Rows("guns", it.guns), Rows("flashlights", it.flashlights);
            Row("direction", it.direction), Row("muzzle", it.muzzle), Row("fire", it.fire);
            Row("owner", it.owner), Row("lockedMonster", it.lockedMonster), Row("lockedObject", it.lockedObject);
        });
        Part("aim", f.aim, [](const found::Aim& a) { Row("state", a.state), Row("aiming", a.aiming); });
        Part("collision", f.collision, [](const found::Collision& k) {
            Row("world", k.world), Row("segment", k.segment), Row("clear", k.clear), Row("construct", k.construct);
            Row("rewind", k.rewind), Row("next", k.next), Row("hitObject", k.hitObject);
            Row("hitPoint", k.hitPoint), Row("hitNormal", k.hitNormal), Row("objectCollision", k.objectCollision);
            Row("collisionType", k.collisionType), Row("passes[0]", k.passes[0]), Row("passes[1]", k.passes[1]);
        });
        Part("input", f.input, [](const found::Input& i) {
            Row("input", i.input), Row("controllers", i.controllers), Row("firstNode", i.firstNode);
            Row("nodeController", i.nodeController), Row("nodeNext", i.nodeNext), Row("type", i.type), Row("polled", i.polled);
            if (!i.nodesWhy.empty()) std::printf("  nodes not read: %s\n", i.nodesWhy.c_str());
            Row("mouse", i.mouse), Row("rightX", i.rightX), Row("rightY", i.rightY), Row("firstAxis", i.firstAxis);
            Row("axisController", i.axisController), Row("keyboard", i.keyboard), Row("mouseType", i.mouseType);
            Row("firstPad", i.firstPad), Row("lastPad", i.lastPad), Row("pollRead", i.pollRead);
        });
        Part("actions", f.actions, [](const found::Actions& a) {
            Row("evaluate", a.evaluate), Row("evaluated", a.evaluated), Row("frameMs", a.frameMs), Row("keys", a.keys);
            Row("keyTable", a.keyTable), Row("code", a.code), Row("value", a.value), Row("pressed", a.pressed);
            Row("released", a.released), Row("held", a.held), Row("action", a.action), Row("aim", a.aim);
            Row("target", a.target), Row("character", a.character), Rows("slots", a.slots);
        });
        Part("hud", f.hud, [](const found::Hud& h) {
            Row("draw", h.draw), Row("playerHud", h.playerHud), Rows("labelDraws", h.labelDraws), Row("left", h.left);
        });
        Part("wide", f.wide, [](const found::Wide& w) {
            Row("updateRect", w.updateRect), Row("fullscreen", w.fullscreen), Row("keep43", w.keep43), Row("left", w.left);
            Row("height", w.height);
            Row("worldSetScreen", w.worldSetScreen), Row("itemDraw", w.itemDraw), Row("itemDrawReturn", w.itemDrawReturn);
            Row("screenshot", w.screenshot);
        });
        Part("files", f.files, [](const found::Files& fl) { Row("open", fl.open), Row("readMode", static_cast<std::uintptr_t>(fl.readMode)); });
        Part("dev", f.dev, [](const found::Dev& d) {
            Row("setFog", d.setFog), Row("fps", d.fps), Row("timer", d.timer), Row("frameMs", d.frameMs);
        });
        return 0;
    } catch (const std::exception& e) {
        std::printf("FAILED: %s\n", e.what());
        return 1;
    }
}
