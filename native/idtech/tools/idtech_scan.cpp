// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// Runs id Tech discovery against a game executable on disk, with no game
// running:
//   idtech_scan <Doom3.exe, brink.exe, NewColossus_x64vk.exe...> [profile.toml]
// With a profile, its object [[gate]] paths are also bound against the
// image's type tables, and each class a path is rooted at is given its
// vtable, as the backend does at startup.
// The 32-bit build reads 32-bit games and the 64-bit build 64-bit ones. The
// file is laid out at its section addresses in memory this process owns and
// its relocations applied, so pointers in its data hold this copy's
// addresses. None of its code runs. An image whose code is not in the file
// as it runs has nothing to find on disk.

#include <Windows.h>

#include <cstdio>
#include <algorithm>
#include <cstring>
#include <fstream>
#include <iterator>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "id_path.h"
#include "image_scan.h"
#include "idtech_discovery.h"
#include "idtech_profile.h"
#include "idtech_world.h"
#include "live_objects.h"
#include <cameraunlock/memory/process_memory.h>
#include "typeinfo.h"

namespace {

std::uintptr_t MapImage(const wchar_t* path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("cannot open the file");
    const std::vector<char> file((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(file.data());
    if (file.size() < sizeof(IMAGE_DOS_HEADER) || dos->e_magic != IMAGE_DOS_SIGNATURE) throw std::runtime_error("not a PE file");
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(file.data() + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR_MAGIC)
        throw std::runtime_error("not a PE image of this tool's architecture; use the other build");
    const std::size_t size = nt->OptionalHeader.SizeOfImage;
    auto* image = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    if (!image) throw std::runtime_error("VirtualAlloc failed");
    std::memcpy(image, file.data(), nt->OptionalHeader.SizeOfHeaders);
    const IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt);
    for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++s) {
        const std::size_t raw = std::min<std::size_t>(s->SizeOfRawData, file.size() - std::min<std::size_t>(s->PointerToRawData, file.size()));
        if (!raw) continue;
        if (s->VirtualAddress + raw > size) throw std::runtime_error("a section runs past the image");
        std::memcpy(image + s->VirtualAddress, file.data() + s->PointerToRawData, raw);
    }
    const std::intptr_t delta = reinterpret_cast<std::intptr_t>(image) - static_cast<std::intptr_t>(nt->OptionalHeader.ImageBase);
    const auto& relocDir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_BASERELOC];
    for (std::uint32_t at = 0; at < relocDir.Size;) {
        const auto* block = reinterpret_cast<const IMAGE_BASE_RELOCATION*>(image + relocDir.VirtualAddress + at);
        if (block->SizeOfBlock < sizeof(IMAGE_BASE_RELOCATION)) break;
        const auto* entries = reinterpret_cast<const std::uint16_t*>(block + 1);
        const std::size_t count = (block->SizeOfBlock - sizeof(IMAGE_BASE_RELOCATION)) / 2;
        for (std::size_t k = 0; k < count; ++k) {
            auto* slot = image + block->VirtualAddress + (entries[k] & 0xFFF);
            if ((entries[k] >> 12) == IMAGE_REL_BASED_DIR64) *reinterpret_cast<std::int64_t*>(slot) += delta;
            else if ((entries[k] >> 12) == IMAGE_REL_BASED_HIGHLOW) *reinterpret_cast<std::int32_t*>(slot) += static_cast<std::int32_t>(delta);
        }
        at += block->SizeOfBlock;
    }
    return reinterpret_cast<std::uintptr_t>(image);
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc != 2 && argc != 3) {
        std::fprintf(stderr, "usage: idtech_scan <game executable> [profile.toml]\n");
        return 2;
    }
    try {
        const std::uintptr_t base = MapImage(argv[1]);
        const cameraunlock::memory::LoadedModule module(base, cameraunlock::memory::Pages::Copied);
        const cameraunlock::memory::ProcessMemory mem;
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
        std::printf("fingerprint: timestamp 0x%08lx, image size 0x%08lx\n", nt->FileHeader.TimeDateStamp, nt->OptionalHeader.SizeOfImage);
        const uht::idtech::DiscoveryResult r = uht::idtech::Discover(mem, module.Map(), module);
        if (!r.found) std::printf("not found: %s\n", r.why.c_str());
        else for (const std::string& line : uht::idtech::Describe(*r.found, module.Map())) std::printf("%s\n", line.c_str());
#if defined(_WIN64)
        if (r.found && r.found->generation == uht::idtech::Generation::Later) {
            std::string why;
            const std::optional<uht::idt::TypeInfo> t = uht::idt::TypeInfo::Find(mem, module.Map(), why, {"renderView_t", "idLogicUIElement"});
            if (!t) {
                std::printf("type tables: not found: %s\n", why.c_str());
            } else {
                const uht::idt::Field* rf = t->FindField("idRenderView", "r");
                const uht::idt::Field* gf = t->FindField("idRenderView", "g");
                const bool handed = rf && gf && gf->offset == 0 && gf->type == "renderView_t" && gf->declarator.empty() &&
                                    uht::idtech::CopiesHandedView(mem, module.Map(), r.found->render, rf->offset);
                std::printf("type tables: %zu classes; the render function %s handed the idRenderView and copies its g into r first\n",
                            t->Count(), handed ? "is" : "is not");
                const std::optional<uht::idt::ListLayout> list = uht::idt::ListLayoutOf(*t, why);
                if (list) std::printf("idList: storage +0x%x, count +0x%x\n", list->data, list->num);
                else std::printf("idList: not found: %s\n", why.c_str());
                if (const uht::idt::Field* object = t->FindField("idSharedPtrData", "pointer"))
                    std::printf("idSharedPtrData: pointer +0x%x\n", object->offset);
                std::size_t pointers = 0;
                std::vector<std::int32_t> dataAt;
                t->ForEach([&](const uht::idt::ClassInfo& c) {
                    if (c.name.rfind("idSharedPtr <", 0) != 0 && c.name.rfind("idWeakPtr <", 0) != 0) return;
                    for (const uht::idt::Field& f : c.fields)
                        if (f.name == "data" && f.type == "idSharedPtrData" && f.declarator == "*") {
                            ++pointers;
                            if (std::find(dataAt.begin(), dataAt.end(), f.offset) == dataAt.end()) dataAt.push_back(f.offset);
                        }
                });
                std::printf("idSharedPtr and idWeakPtr: %zu records with idSharedPtrData* data, at", pointers);
                for (std::int32_t at : dataAt) std::printf(" +0x%x", static_cast<unsigned>(at));
                std::printf("\n");
            }
        }
#endif
        if (argc == 3) {
            std::ifstream in(argv[2], std::ios::binary);
            if (!in) throw std::runtime_error("cannot open the profile");
            std::stringstream text;
            text << in.rdbuf();
            const uht::idtech::profile::Profile p = uht::idtech::profile::Parse(text.str(), "profile");
            std::optional<uht::idt::TypeInfo> types;
            const auto typeTables = [&]() -> const uht::idt::TypeInfo& {
                if (!types) {
                    std::string why;
                    types = uht::idt::TypeInfo::Find(mem, module.Map(), why, {"renderView_t", "idLogicUIElement"});
                    if (!types) throw std::runtime_error("the image's type tables were not found: " + why);
                    std::printf("type tables: %zu classes\n", types->Count());
                }
                return *types;
            };
            for (const auto& gate : p.gates) {
                if (!gate.path.object) continue;
                typeTables();
                // A view_near gate's path ends at the point it measures from.
                const bool point = gate.kind == uht::profile::BasicGate<uht::idtech::profile::Path>::Kind::ViewNear;
                uht::idt::BoundPath b = point ? uht::idt::BindObject(*gate.path.object, *types, "idVec3")
                                              : uht::idt::Bind(*gate.path.object, *types);
                uht::idt::FindVtables(b, mem, module.Map());
#if defined(_WIN64)
                if (gate.path.object->root == "gameFrameParms_t") {
                    // The static idCommonLocal gets its vtable when the game
                    // starts, so a file on disk, and the data of a dump once
                    // relocated here, hold none.
                    const uht::idtech::FrameParms f = uht::idtech::FindFrameParms(mem, module.Map());
                    if (!f.at)
                        std::printf("gate %s: leaf +0x%x (%d bytes); idCommonLocal's gameFrameParms_t not found: %s\n", gate.path.text.c_str(),
                                    b.leafOffset, b.leafSize, f.why.c_str());
                    else if (!f.common)
                        std::printf("gate %s: leaf +0x%x (%d bytes); idCommonLocal's gameFrameParms_t at +0x%x; the object: %s\n",
                                    gate.path.text.c_str(), b.leafOffset, b.leafSize, static_cast<unsigned>(f.at), f.why.c_str());
                    else
                        std::printf("gate %s: leaf +0x%x (%d bytes); idCommonLocal +0x%llx, its gameFrameParms_t at +0x%x\n", gate.path.text.c_str(),
                                    b.leafOffset, b.leafSize, static_cast<unsigned long long>(f.common - base), static_cast<unsigned>(f.at));
                    continue;
                }
#endif
                const uht::idt::Shape shape = uht::idt::ShapeOf(mem, module.Map(), *types, gate.path.object->root);
                std::printf("gate %s: leaf +0x%x (%d bytes), %zu steps; %s vtable +0x%llx, %zu members\n", gate.path.text.c_str(),
                            b.leafOffset, b.leafSize, b.steps.size(), shape.cls.c_str(),
                            static_cast<unsigned long long>(shape.vtable - base), shape.members.size());
            }
            if (p.reticleAimPoint) {
                uht::idt::BoundPath b = uht::idt::BindObject(*p.reticleAimPoint->object, typeTables(), "idVec3");
                uht::idt::FindVtables(b, mem, module.Map());
                std::printf("aim point %s: leaf +0x%x, %zu steps\n", p.reticleAimPoint->text.c_str(), b.leafOffset, b.steps.size());
            }
#if !defined(_WIN64)
            // BRINK's crosshair windows are in gamex86.dll, the file to scan for them.
            if (!p.reticleWindows.empty()) {
                const uht::idtech::SdUiResult s = uht::idtech::DiscoverSdUi(mem, module.Map());
                if (!s.found) std::printf("sdUI: not found: %s\n", s.why.c_str());
                else
                    std::printf("sdUI: sdUIWindow vtable +0x%x, ApplyLayout +0x%x, the rect's Set +0x%x; name +0x%x (characters +0x%x), parent node +0x%x, node window +0x%x, rect +0x%x (value +0x%x), layout flag +0x%x mask 0x%x\n",
                                static_cast<unsigned>(s.found->vtable - base), static_cast<unsigned>(s.found->applyLayout - base),
                                static_cast<unsigned>(s.found->setVec4 - base), s.found->nameAt, s.found->nameChars, s.found->parentNode,
                                s.found->nodeWindow, s.found->rectProperty, s.found->rectValue, s.found->dirtyAt, s.found->dirtyMask);
            }
#endif
#if defined(_WIN64)
            if (p.reticleInWorld) {
                const uht::idt::TypeInfo& t = typeTables();
                const uht::idt::ClassInfo* parms = t.Class("idRenderModelParms");
                const uht::idt::Field* view = t.FindField("idRenderView", "viewMatrix");
                const uht::idt::Field* projection = t.FindField("idRenderView", "projectionMatrix");
                if (!parms || !view || !projection) throw std::runtime_error("no idRenderModelParms, or no idRenderView viewMatrix and projectionMatrix");
                const auto bit = [parms](const char* name) {
                    const std::optional<uht::idt::Bit> b = uht::idt::BitfieldBool(*parms, name);
                    if (!b) throw std::runtime_error(std::string("idRenderModelParms.") + name + " is not a one-bit bool");
                    return *b;
                };
                const uht::idtech::ModelMatrixBuilder b = uht::idtech::FindModelMatrixBuilder(
                    mem, module.Map(), module, {view->offset, projection->offset, bit("mvpIsIdentity"), bit("mvpIsWorldGui"), bit("viewOriented")});
                if (!b.entry) std::printf("model matrix builder: not found: %s\n", b.why.c_str());
                else std::printf("model matrix builder: +0x%llx, parms +0x%x, placement +0x%x\n", static_cast<unsigned long long>(b.entry - base), b.parms, b.matrix);
            }
#endif
#if defined(_WIN64)
            if (!p.reticleSprites.empty()) {
                bool drawContext = false;
                std::string swfWhy;
                const uht::idtech::world::hud::SwfLayout l = uht::idtech::world::hud::SwfLayoutOf(typeTables(), drawContext, swfWhy);
                if (!swfWhy.empty()) std::printf("swf layout: not found: %s\n", swfWhy.c_str());
                else if (l.flat) std::printf("swf layout: flat, display list +0x%x, idList storage +0x%x count +0x%x\n", l.flatLayout.displayList, l.flatLayout.listData, l.flatLayout.listNum);
                else std::printf("swf layout: render state tx +0x%x ty +0x%x\n", l.stateTx, l.stateTy);
            }
            if (!p.reticleSprites.empty() && r.found && r.found->renderSprite && typeTables().FindField("idRenderModelGui", "viewport"))
                std::printf("swf: the type tables give idRenderModelGui.viewport, so the sprites' gui is sized from it\n");
            else if (!p.reticleSprites.empty() && r.found && r.found->renderSprite) {
                const uht::idtech::SwfDrawSize s = uht::idtech::FindSwfDrawSize(mem, module.Map(), module, r.found->renderSprite);
                if (s.at < 0) std::printf("swf draw context: not found: %s\n", s.why.c_str());
                else std::printf("swf draw context: width +0x%x, height +0x%x\n", static_cast<unsigned>(s.at), static_cast<unsigned>(s.at + 4));
            }
            if (!p.reticleCanvas.empty()) {
                for (const char* cls : {"idUiShapePool", "idUiShapePerViewDataPool"}) {
                    const std::uintptr_t vtable = uht::idt::VtableOf(mem, module.Map(), cls);
                    if (!vtable) {
                        std::printf("%s: no RTTI vtable\n", cls);
                        continue;
                    }
                    const uht::idtech::PoolRelease release = uht::idtech::FindPoolRelease(mem, module.Map(), vtable, cls);
                    if (!release.fn) {
                        std::printf("%s: release not found: %s\n", cls, release.why.c_str());
                        continue;
                    }
                    std::printf("%s: vtable +0x%llx, resize +0x%llx, release +0x%llx clears", cls, static_cast<unsigned long long>(vtable - base),
                                static_cast<unsigned long long>(release.resize - base), static_cast<unsigned long long>(release.fn - base));
                    for (std::int32_t f : release.cleared) std::printf(" +0x%x", static_cast<unsigned>(f));
                    std::printf("; canvas id +0x%x\n", static_cast<unsigned>(release.canvasIdAt));
                }
            }
#endif
        }
        return r.found ? 0 : 1;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
}
