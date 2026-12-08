// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// red3_scan <witcher3.exe>: maps a copy of the exe as the loader lays it out
// and prints what the backend's discovery finds, or why a part was not found.
// Offline proof that discovery reads a build.

#include <Windows.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <exception>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

#include "discover.h"
#include <cameraunlock/memory/msvc_rtti.h>

using namespace uht::red3;

namespace {

struct Mapped {
    const std::uint8_t* at = nullptr;
    std::uint64_t imageBase = 0;
};

Mapped Map(const std::wstring& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("cannot open the exe");
    const std::vector<char> file((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(file.data());
    if (file.size() < sizeof(IMAGE_DOS_HEADER) || dos->e_magic != IMAGE_DOS_SIGNATURE) throw std::runtime_error("not an MZ file");
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(file.data() + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64)
        throw std::runtime_error("not a 64-bit PE file");
    auto* at = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, nt->OptionalHeader.SizeOfImage, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    if (!at) throw std::runtime_error("cannot allocate the image");
    std::memcpy(at, file.data(), nt->OptionalHeader.SizeOfHeaders);
    const IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt);
    for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++s) {
        if (s->VirtualAddress > nt->OptionalHeader.SizeOfImage) throw std::runtime_error("a section starts past the image");
        std::size_t n = (std::min)(static_cast<std::size_t>(s->SizeOfRawData),
                                   file.size() - (std::min)(file.size(), static_cast<std::size_t>(s->PointerToRawData)));
        n = (std::min)(n, static_cast<std::size_t>(nt->OptionalHeader.SizeOfImage - s->VirtualAddress));
        if (n) std::memcpy(at + s->VirtualAddress, file.data() + s->PointerToRawData, n);
    }
    return {at, nt->OptionalHeader.ImageBase};
}

template <class T, class Print>
void Show(const char* what, const found::Part<T>& p, Print print) {
    if (p.value) {
        std::printf("%s:\n", what);
        print(*p.value);
    } else {
        std::printf("%s: not found: %s\n", what, p.why.c_str());
    }
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc != 2) {
        std::fprintf(stderr, "usage: red3_scan <witcher3.exe>\n");
        return 2;
    }
    try {
        const Mapped m = Map(argv[1]);
        const cameraunlock::memory::pe::Image image(m.at, m.imageBase);
        const DWORD started = GetTickCount();
        const cameraunlock::memory::pe::Rtti rtti(image);
        const found::Found f = found::Discover(image, rtti);
        std::printf("%zu classes with RTTI; found in %lu ms\n", rtti.Count(), GetTickCount() - started);
        const found::View& v = f.view;
        std::printf("view: calc +0x%X, IViewportHook at +0x%X in the game, camera copy +0x%X\n", v.calc, v.hookInGame, v.copy);
        std::printf("  camera: rotation +0x%X, fov +0x%X, aspect +0x%X, near +0x%X, last frame +0x%X\n", v.camera.rotation, v.camera.fov,
                    v.camera.aspect, v.camera.nearPlane, v.camera.lastFrame);
        std::printf("  free camera +0x%X, active world +0x%X (from the hook), director +0x%X in the world, last frame set +0x%X, handle object +0x%X\n",
                    v.freeCamera, v.activeWorld, v.director, v.lastFrameSet, v.handleObject);
        const found::Gates& g = f.gates;
        std::printf("gates: paused +0x%X, non-gameplay scene +0x%X, blackscreen +0x%X (adjust %d), stack +0x%X count +0x%X, "
                    "CCustomCamera vtable +0x%X\n",
                    g.paused, g.nonGameplayScene, g.blackscreen.rva, g.blackscreen.adjust, g.stack, g.stackCount, g.customCamera);
        Show("last frame", f.lastFrame, [](const found::LastFrame& l) { std::printf("  time +0x%X\n", l.time); });
        Show("player", f.player, [](const found::Player& p) {
            std::printf("  handle +0x%X, alive +0x%X, state name +0x%X (adjust %d), names pool +0x%X, name create +0x%X\n", p.handle, p.alive,
                        p.stateName.rva, p.stateName.adjust, p.namesPool, p.nameCreate);
        });
        Show("head", f.head, [](const found::Head& h) {
            std::printf("  head bone +0x%X (adjust %d), bone matrix vtable +0x%X\n", h.headBone.rva, h.headBone.adjust, h.boneMatrixSlot);
        });
        Show("trace", f.trace, [](const found::Trace& t) {
            std::printf("  physics +0x%X, slot +0x%X, groups +0x%X (names +0x%X, count +0x%X), default groups +0x%X +0x%X\n", t.physics, t.slot,
                        t.groups, t.groupNames, t.groupCount, t.defaultGroup[0], t.defaultGroup[1]);
            std::printf("  result 0x%X bytes starting from +0x%X, unset +0x%X, hit position +0x%X, normal +0x%X\n", t.resultSize, t.resultStart,
                        t.resultUnset, t.hitPosition, t.hitNormal);
        });
        Show("markers", f.markers, [](const found::Markers& m) {
            std::printf("  WorldVectorToViewRatio +0x%X (adjust %d), its projection +0x%X, called from +0x%X\n", m.viewRatio.rva, m.viewRatio.adjust, m.project, m.projectCall);
            std::printf("  a script function's run +0x%X, a script frame's function +0x%X, a function's name +0x%X\n", m.run, m.frameFunction, m.functionName);
        });
        Show("body", f.body, [](const found::Body& b) {
            const auto native = [](const char* name, const found::Native& n) { std::printf("  %s +0x%X (adjust %d)\n", name, n.rva, n.adjust); };
            std::printf("  script handlers +0x%X, the four byte copy +0x%X\n", b.script.opcodes, b.script.copyFour);
            std::printf("  moving agent +0x%X in the actor; in it the adjustor +0x%X, move speed +0x%X, move direction +0x%X\n", b.movingAgent,
                        b.adjustor, b.moveSpeed, b.moveDirection);
            std::printf("  requests +0x%X, count +0x%X, each 0x%X with its name at +0x%X\n", b.requests, b.requestCount, b.requestSize, b.requestName);
            native("CreateNewRequest", b.createRequest);
            native("CancelByName", b.cancelByName);
            native("Continuous", b.continuous);
            native("DontEnd", b.dontEnd);
            native("ReplaceRotation", b.replaceRotation);
            native("RotateTo", b.rotateTo);
            native("MaxRotationAdjustmentSpeed", b.maxRotationSpeed);
            native("LockMovementInDirection", b.lockMovement);
            native("SetBehaviorVariable", b.setBehaviorVariable);
            native("SetGameplayMoveDirection", b.setMoveDirection);
            native("SetDesiredHeading", b.setDesiredHeading);
            native("SetDesiredPitch", b.setDesiredPitch);
            native("SetAllowAutoRotation", b.setAllowAutoRotation);
            std::printf("  allow auto rotation +0x%X in the camera\n", b.allowAutoRotation);
        });
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "red3_scan: %s\n", e.what());
        return 1;
    }
}
