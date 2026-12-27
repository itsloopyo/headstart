// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// A game with a VR mod, for HeadStart's side of VR to be tried on without one:
//   uht_java_vr_scene <UniversalHeadTracking.Java.dll> <a folder of its own> [seconds]
// It says its process id, and draws until then. Its head comes from crates/headstart-headset's scripted_headset:
//   cargo run -p headstart-headset --features test-support --example scripted_headset -- <id> <folder> [step ...]
// check-vr-scene.mjs beside this file says whether what came out there is the room of vr_scene.h.

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <iterator>

#include "vr_scene.h"

int wmain(int argc, wchar_t** argv) {
    using namespace uht::test;
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc < 3) {
        std::printf("uht_java_vr_scene <UniversalHeadTracking.Java.dll> <a folder of its own> [seconds]\n");
        return 2;
    }
    try {
        const std::filesystem::path folder = argv[2];
        std::filesystem::create_directories(folder);
        SwitchVr(folder, true);
        const VrFunctions vr(LoadApart(argv[1], folder));
        const GlContext game;
        Scene scene(game);
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(argc > 3 ? _wtoi(argv[3]) : 60);
        std::printf("process %lu, interface %d\n", GetCurrentProcessId(), vr.version());
        int was = -2;
        long long counts[5]{};
        while (std::chrono::steady_clock::now() < until) {
            HeadStartVrFrame frame;
            const std::int32_t state = vr.begin(&frame);
            if (state != was) std::printf("state %d, %u x %u\n", state, frame.width, frame.height);
            was = state;
            if (state == HEADSTART_VR_FAILED) return 1;
            if (state != HEADSTART_VR_OFF) {
                const HeadStartVrPictures pictures = state == HEADSTART_VR_WORLD ? scene.Draw(frame) : scene.Flat();
                ++counts[vr.show(&pictures) + 2];
            } else {
                vr.end();
            }
            // Nothing else keeps a pace without a headset.
            if (state < HEADSTART_VR_FLAT) Sleep(10);
        }
        vr.end();
        std::printf("%lld pictures taken, %lld left out, %lld misused, %lld failed; OpenGL error 0x%x\n", counts[3], counts[2], counts[0], counts[1], glGetError());
        return 0;
    } catch (const std::exception& e) {
        std::printf("%s\n", e.what());
        return 1;
    }
}
