// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// The truck simulators' plugin without a game: what each input holds, and the DLL itself loaded
// and asked for input the way the game does it, with a tracker sending to its port.

#include <winsock2.h>
#include <Windows.h>
#include <ws2tcpip.h>

#include <array>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "check.h"
#include "device.h"
#include "eyes_tests.h"
#include "scssdk_input.h"

namespace {

using uht::prism3d::Inputs;
using uht::prism3d::kInputNames;
using uht::prism3d::kInputs;
using uht::prism3d::ToGame;
using uht::test::Near;

void EachAxisGoesTheWayTheGameTurnsIt() {
    const auto axis = [](uht::pose::HeadPose p, std::size_t at, double value) {
        const Inputs in = ToGame(p);
        CHECK(in.on);
        for (std::size_t i = 0; i < in.axes.size(); ++i) CHECK(Near(in.axes[i], i == at ? value : 0.0));
    };
    uht::pose::HeadPose p;
    p.yaw = 90, axis(p, 0, -0.5), p = {};    // to the right; the game's yaw is positive to the left
    p.pitch = 45, axis(p, 1, 0.25), p = {};  // up
    p.roll = 18, axis(p, 2, 0.1), p = {};    // to the left
    p.x = -0.2f, axis(p, 3, 0.2), p = {};    // a lean to the right
    p.y = 0.1f, axis(p, 4, 0.1), p = {};     // up
    p.z = -0.3f, axis(p, 5, -0.3);           // forward
}

// The game's side of the SDK.
struct Game {
    scs_input_device_t device{};
    std::string name;
    std::vector<std::string> inputs;
    std::vector<scs_value_type_t> types;
    int registered = 0;
} g_game;

SCSAPI_VOID LogLine(const scs_log_type_t, const scs_string_t line) { std::printf("game log: %s\n", line); }

SCSAPI_RESULT Register(const scs_input_device_t* const device) {
    ++g_game.registered;
    g_game.device = *device;
    g_game.name = device->name;
    g_game.inputs.clear(), g_game.types.clear();
    for (scs_u32_t i = 0; i < device->input_count; ++i) {
        g_game.inputs.emplace_back(device->inputs[i].name);
        g_game.types.push_back(device->inputs[i].value_type);
    }
    return SCS_RESULT_ok;
}

// One frame of the game's polling, as Euro Truck Simulator 2 1.62 does it: an input whose value
// changed starts the reading over, and the frame ends only when a reading runs to its end.
Inputs Frame() {
    static Inputs in;
    scs_u32_t flags = SCS_INPUT_EVENT_CALLBACK_FLAG_first_in_frame;
    std::size_t events = 0;
    for (int calls = 0;; ++calls) {
        if (calls > 200) throw std::runtime_error("the plugin never let the game's frame end");
        if (flags) events = 0;
        scs_input_event_t e{};
        const scs_result_t r = g_game.device.input_event_callback(&e, flags, g_game.device.callback_context);
        flags = 0;
        if (r == SCS_RESULT_not_found) break;
        if (r != SCS_RESULT_ok || events >= kInputs) throw std::runtime_error("the plugin gave event " + std::to_string(events) + " with result " + std::to_string(r));
        ++events;
        bool changed;
        if (e.input_index == 0) {
            changed = in.on != (e.value_bool.value != 0);
            in.on = e.value_bool.value != 0;
        } else {
            float& axis = in.axes.at(e.input_index - 1);
            changed = axis != e.value_float.value;
            axis = e.value_float.value;
        }
        if (changed) flags = SCS_INPUT_EVENT_CALLBACK_FLAG_first_in_frame;
    }
    CHECK(events == kInputs);
    return in;
}

class Tracker {
public:
    explicit Tracker(int port) {
        WSADATA wsa;
        if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) throw std::runtime_error("WSAStartup failed");
        socket_ = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        to_.sin_family = AF_INET;
        to_.sin_port = htons(static_cast<u_short>(port));
        inet_pton(AF_INET, "127.0.0.1", &to_.sin_addr);
    }
    ~Tracker() { closesocket(socket_), WSACleanup(); }
    // OpenTrack's order and units: x, y, z in centimetres, yaw, pitch, roll in degrees.
    void Send(const std::array<double, 6>& pose) {
        sendto(socket_, reinterpret_cast<const char*>(pose.data()), sizeof pose, 0, reinterpret_cast<const sockaddr*>(&to_), sizeof to_);
    }

private:
    SOCKET socket_;
    sockaddr_in to_{};
};

// Frames with `pose` sent before each, for `ms`; the last one. The yaw trembles, as a head does:
// a pose that never changes is taken for a tracker that lost the face.
Inputs Play(Tracker& tracker, std::array<double, 6> pose, int ms) {
    Inputs in;
    double tremble = 0.01;
    for (const ULONGLONG until = GetTickCount64() + ms; GetTickCount64() < until; Sleep(5)) {
        pose[3] += tremble, tremble = -tremble;
        tracker.Send(pose);
        in = Frame();
    }
    return in;
}

int FreePort() {
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) throw std::runtime_error("WSAStartup failed");
    const SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    sockaddr_in at{};
    at.sin_family = AF_INET;
    int size = sizeof at;
    const bool ok = bind(s, reinterpret_cast<sockaddr*>(&at), sizeof at) == 0 && getsockname(s, reinterpret_cast<sockaddr*>(&at), &size) == 0;
    closesocket(s);
    WSACleanup();
    if (!ok) throw std::runtime_error("no free UDP port");
    return ntohs(at.sin_port);
}

// The plugin in a folder of its own, its settings and log beside it.
std::filesystem::path Deploy(int port) {
    namespace fs = std::filesystem;
    const fs::path from = UHT_PRISM3D_PLUGIN;
    const fs::path dir = from.parent_path() / "plugin-test";
    fs::create_directories(dir);
    // Once started it stays in the process, and its file cannot be written.
    if (!GetModuleHandleW(from.filename().c_str())) fs::copy_file(from, dir / from.filename(), fs::copy_options::overwrite_existing);
    std::ofstream(dir / "UniversalHeadTracking.data-dir", std::ios::binary) << dir.string();
    std::ofstream(dir / "UniversalHeadTracking.uht_prism3d_tests.ini") << "[Network]\nUdpPort=" << port << "\n";
    return dir / from.filename();
}

using InitFn = scs_result_t(SCSAPIFUNC*)(scs_u32_t, const scs_input_init_params_t*);
using ShutdownFn = void(SCSAPIFUNC*)();

scs_input_init_params_v100_t Params() {
    scs_input_init_params_v100_t params{};
    params.common.game_name = "Euro Truck Simulator 2", params.common.game_id = "eut2";
    params.common.log = LogLine;
    params.register_device = Register;
    return params;
}

HMODULE LoadTruckersMp() {
    const auto module = std::filesystem::path(UHT_PRISM3D_PLUGIN).parent_path() / "plugin-test" / "core_ets2mp.dll";
    std::filesystem::copy_file(L"C:\\Windows\\System32\\version.dll", module, std::filesystem::copy_options::overwrite_existing);
    return LoadLibraryW(module.c_str());
}

// A plugin that cannot start tells the game so at once, and stays in the process however often the
// game unloads it.
void APluginThatCannotStartSaysSo() {
    const std::filesystem::path plugin = Deploy(FreePort());
    const auto refuses = [&] {
        const HMODULE loaded = LoadLibraryW(plugin.c_str());
        if (!loaded) throw std::runtime_error("the plugin did not load, error " + std::to_string(GetLastError()));
        const auto params = Params();
        CHECK(reinterpret_cast<InitFn>(GetProcAddress(loaded, "scs_input_init"))(SCS_INPUT_VERSION_1_00, &params) == SCS_RESULT_generic_error);
        CHECK(g_game.registered == 0);
        FreeLibrary(loaded);
        CHECK(GetModuleHandleW(L"UniversalHeadTracking.Prism3D.dll") == loaded);
    };

    // Another program holds the log, so it cannot be opened.
    const auto log = plugin.parent_path() / "UniversalHeadTracking.uht_prism3d_tests.log";
    const HANDLE held = CreateFileW(log.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    CHECK(held != INVALID_HANDLE_VALUE);
    refuses();
    CloseHandle(held);

    const HMODULE truckersmp = LoadTruckersMp();
    CHECK(truckersmp != nullptr);
    refuses();
    FreeLibrary(truckersmp);
}

void TheGameReadsTheHeadPoseFromThePlugin() {
    const int port = FreePort();
    const HMODULE plugin = LoadLibraryW(Deploy(port).c_str());
    if (!plugin) throw std::runtime_error("the plugin did not load, error " + std::to_string(GetLastError()));
    const auto init = reinterpret_cast<InitFn>(GetProcAddress(plugin, "scs_input_init"));
    const auto shutdown = reinterpret_cast<ShutdownFn>(GetProcAddress(plugin, "scs_input_shutdown"));
    CHECK(init && shutdown);
    if (!init || !shutdown) return;

    const auto params = Params();
    CHECK(init(SCS_MAKE_VERSION(9, 0), &params) == SCS_RESULT_unsupported);
    CHECK(g_game.registered == 0);
    CHECK(init(SCS_INPUT_VERSION_1_00, &params) == SCS_RESULT_ok);
    CHECK(g_game.registered == 1 && g_game.name == "headstart");
    CHECK(g_game.device.type == SCS_INPUT_DEVICE_TYPE_semantical);
    CHECK(g_game.inputs == std::vector<std::string>(kInputNames.begin(), kInputNames.end()));
    for (std::size_t i = 0; i < g_game.types.size(); ++i) CHECK(g_game.types[i] == (i == 0 ? SCS_VALUE_TYPE_bool : SCS_VALUE_TYPE_float));

    // With no tracker the game's own head tracking stays off.
    CHECK(!Frame().on);

    Tracker tracker(port);
    // A lean of 10 cm right, 5 up and 20 forward with the head 36 degrees left, 18 up and 9 of roll.
    Play(tracker, {0, 0, 0, 0, 0, 0}, 300);
    const Inputs in = Play(tracker, {10, 5, -20, -36, 18, 9}, 1500);
    CHECK(in.on);
    std::printf("plugin: %.3f %.3f %.3f %.3f %.3f %.3f\n", in.axes[0], in.axes[1], in.axes[2], in.axes[3], in.axes[4], in.axes[5]);
    CHECK(Near(in.axes[0], 0.2, 0.005) && Near(in.axes[1], 0.1, 0.005) && Near(std::fabs(in.axes[2]), 0.05, 0.005));
    CHECK(Near(std::fabs(in.axes[3]), 0.10, 0.01) && Near(in.axes[4], 0.05, 0.01) && Near(in.axes[5], -0.20, 0.01));

    // `sdk reinit` in the game's console: shut down, unloaded and started again, and still on.
    shutdown();
    FreeLibrary(plugin);
    CHECK(GetModuleHandleW(L"UniversalHeadTracking.Prism3D.dll") == plugin);
    CHECK(init(SCS_INPUT_VERSION_1_00, &params) == SCS_RESULT_ok && g_game.registered == 2);
    CHECK(Play(tracker, {0, 0, 0, -36, 0, 0}, 600).on);

    // TruckersMP bans for tools: from the first frame with one of its modules in the game, nothing
    // is sent, and it stays so.
    CHECK(Play(tracker, {0, 0, 0, -36, 0, 0}, 600).on);
    const HMODULE truckersmp = LoadTruckersMp();
    CHECK(truckersmp != nullptr);
    const Inputs refused = Frame();
    CHECK(!refused.on);
    for (const float axis : refused.axes) CHECK(axis == 0.0f);
    FreeLibrary(truckersmp);
    CHECK(!Play(tracker, {0, 0, 0, -36, 0, 0}, 600).on);
}

}  // namespace

int main() {
    uht::test::Run("each axis", EachAxisGoesTheWayTheGameTurnsIt);
    uht::test::Run("a failed start", APluginThatCannotStartSaysSo);
    uht::test::Run("the plugin", TheGameReadsTheHeadPoseFromThePlugin);
    RunEyesTests();
    RunTwoEyesTests();
    return uht::test::Tally();
}
