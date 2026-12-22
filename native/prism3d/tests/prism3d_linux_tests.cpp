// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// The Linux plugin as the game uses it: loaded by its path, asked for input every frame, unloaded.
// prism3d_tests.cpp is the Windows plugin's.

#include <arpa/inet.h>
#include <dlfcn.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <thread>

#include "device.h"
#include "scssdk_input.h"

namespace {

using namespace uht::prism3d;
namespace fs = std::filesystem;

int g_checks = 0, g_failures = 0;
#define CHECK(cond) (++g_checks, (cond) ? void() : (++g_failures, void(std::printf("FAILED line %d: %s\n", __LINE__, #cond))))

scs_input_device_t g_device{};
std::string g_name;
int g_registered = 0;

SCSAPI_RESULT Register(const scs_input_device_t* const device) {
    g_device = *device;
    g_name = device->name;
    ++g_registered;
    return SCS_RESULT_ok;
}
SCSAPI_VOID LogLine(const scs_log_type_t, const scs_string_t) {}

// One frame's reading, which the game starts over after every input whose value changed.
Inputs Frame() {
    static Inputs in;
    scs_u32_t flags = SCS_INPUT_EVENT_CALLBACK_FLAG_first_in_frame;
    for (int asked = 0; asked < 200; ++asked) {
        scs_input_event_t e{};
        if (g_device.input_event_callback(&e, flags, g_device.callback_context) != SCS_RESULT_ok) return in;
        flags = 0;
        if (e.input_index == 0) {
            if (in.on != (e.value_bool.value != 0)) flags = SCS_INPUT_EVENT_CALLBACK_FLAG_first_in_frame;
            in.on = e.value_bool.value != 0;
        } else {
            float& axis = in.axes.at(e.input_index - 1);
            if (axis != e.value_float.value) flags = SCS_INPUT_EVENT_CALLBACK_FLAG_first_in_frame;
            axis = e.value_float.value;
        }
    }
    throw std::runtime_error("the game's frame never ends");
}

int FreePort() {
    const int s = socket(AF_INET, SOCK_DGRAM, 0);
    sockaddr_in at{};
    at.sin_family = AF_INET;
    socklen_t size = sizeof at;
    if (bind(s, reinterpret_cast<sockaddr*>(&at), sizeof at) != 0 || getsockname(s, reinterpret_cast<sockaddr*>(&at), &size) != 0)
        throw std::runtime_error("no free UDP port");
    close(s);
    return ntohs(at.sin_port);
}

// Frames with `pose` (OpenTrack's order and units) sent before each, for `ms`; the last one. The yaw
// trembles, as a head does: a pose that never changes is taken for a tracker that lost the face.
Inputs Play(int port, std::array<double, 6> pose, int ms) {
    const int s = socket(AF_INET, SOCK_DGRAM, 0);
    sockaddr_in to{};
    to.sin_family = AF_INET;
    to.sin_port = htons(static_cast<std::uint16_t>(port));
    to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    Inputs in;
    double tremble = 0.01;
    const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    while (std::chrono::steady_clock::now() < until) {
        pose[3] += tremble, tremble = -tremble;
        sendto(s, pose.data(), sizeof pose, 0, reinterpret_cast<const sockaddr*>(&to), sizeof to);
        in = Frame();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    close(s);
    return in;
}

bool Near(float a, float b) { return std::fabs(a - b) < 0.002f; }

std::string ReadAll(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), {});
}

void* Load(const fs::path& plugin) {
    void* loaded = dlopen(plugin.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!loaded) throw std::runtime_error(dlerror());
    return loaded;
}

void Run(const fs::path& root) {
    const fs::path from = UHT_PRISM3D_PLUGIN;
    const fs::path plugin = root / "plugins" / from.filename();
    fs::create_directories(plugin.parent_path());
    fs::copy_file(from, plugin);
    // Where HeadStart keeps a game's files, under the folders the environment names.
    setenv("XDG_CONFIG_HOME", (root / "config").c_str(), 1);
    setenv("XDG_DATA_HOME", (root / "data").c_str(), 1);
    // No window here, and no key of whoever runs the test.
    unsetenv("DISPLAY");
    const fs::path settings = root / "config/com.cameraunlock.desktop/games/uht_prism3d_linux_tests.ini";
    const fs::path log = root / "data/com.cameraunlock.desktop/logs/uht_prism3d_linux_tests.log";
    fs::create_directories(settings.parent_path());
    const int port = FreePort();
    std::ofstream(settings) << "[Network]\nUdpPort=" << port << "\n";

    void* loaded = Load(plugin);
    const auto init = reinterpret_cast<scs_result_t (*)(scs_u32_t, const scs_input_init_params_t*)>(dlsym(loaded, "scs_input_init"));
    const auto shutdown = reinterpret_cast<void (*)()>(dlsym(loaded, "scs_input_shutdown"));
    if (!init || !shutdown) throw std::runtime_error("the plugin does not show the game its two entry points");
    scs_input_init_params_v100_t params{};
    params.common.game_name = "American Truck Simulator", params.common.game_id = "ats";
    params.common.log = LogLine;
    params.register_device = Register;
    CHECK(init(0, &params) == SCS_RESULT_unsupported);
    if (init(SCS_INPUT_VERSION_1_00, &params) != SCS_RESULT_ok) throw std::runtime_error("the plugin did not start:\n" + ReadAll(log));
    CHECK(g_registered == 1 && g_name == kDeviceName && g_device.input_count == kInputs);
    CHECK(!Frame().on);

    const Inputs in = Play(port, {10, 5, -8, 90, 18, 9}, 700);
    CHECK(in.on);
    CHECK(Near(std::fabs(in.axes[0]), 0.5f) && Near(std::fabs(in.axes[1]), 0.1f) && Near(std::fabs(in.axes[2]), 0.05f));
    CHECK(Near(std::fabs(in.axes[3]), 0.1f) && Near(std::fabs(in.axes[4]), 0.05f) && Near(std::fabs(in.axes[5]), 0.08f));

    // HeadStart moves the file once the game has it, and the game unloads its plugins and loads them again.
    fs::rename(plugin, root / "plugins/UniversalHeadTracking.Prism3D.loaded");
    shutdown();
    dlclose(loaded);
    void* again = dlopen(plugin.c_str(), RTLD_NOW | RTLD_NOLOAD);
    CHECK(again != nullptr);
    CHECK(init(SCS_INPUT_VERSION_1_00, &params) == SCS_RESULT_ok && g_registered == 2);
    CHECK(Play(port, {0, 0, 0, 90, 0, 0}, 300).on);

    std::ofstream(settings, std::ios::app) << "[Position]\nPositionEnabled=false\n";
    std::this_thread::sleep_for(std::chrono::milliseconds(300));

    const std::string said = ReadAll(log);
    CHECK(said.find("backend: running") != std::string::npos);
    CHECK(said.find("no key works in this game: ") != std::string::npos);
    CHECK(said.find("FATAL") == std::string::npos);
    CHECK(said.find("config: read again after an edit") != std::string::npos);
    if (g_failures) std::printf("%s", said.c_str());
}

}  // namespace

int main() {
    std::string made = (fs::temp_directory_path() / "headstart-prism3d-XXXXXX").string();
    if (!mkdtemp(made.data())) return 1;
    try {
        Run(made);
    } catch (const std::exception& e) {
        std::printf("FAILED: %s\n", e.what());
        ++g_failures;
    }
    fs::remove_all(made);
    std::printf("%d checks, %d failed\n", g_checks, g_failures);
    std::fflush(stdout);
    // The plugin's threads are still running, as in the game.
    _exit(g_failures ? 1 : 0);
}
