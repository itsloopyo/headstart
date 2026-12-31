// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <Windows.h>

#include <cmath>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

#include "../../common/tests/check.h"
#include "ansi_path.h"
#include "gates.h"
#include "host_keys.h"
#include "jvm_path.h"
#include "minecraft_frame.h"
#include "order.h"
#include "pose.h"
#include "profile.h"
#include "wine_host.h"
#include "../../common/tests/wine.h"

namespace {

using namespace uht::java;
namespace ansi = uht::ansi;
using uht::test::Near;
using uht::test::Throws;

const char* kModule = R"toml(
[java]
main = "a.Main"
probe = "a.Game"
roots = { game = "a.Game.get()" }

[[module]]
name = "java.minecraft"
camera = "a.Camera"
camera_basis = ["forwards", "up"]
)toml";

// The order headstart-core writes (its package::order test writes this same file).
void Orders() {
    std::ifstream in(UHT_ORDER_FIXTURE, std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    CHECK(!text.empty());
    const order::Order o = order::Parse(text, "order.toml");
    CHECK(o.id == "zomboid" && o.version == "0.3.0");
    CHECK(o.processStarted == 134070912000000000ULL);
    CHECK(o.package == LR"(C:\Users\p\pkg\zomboid\0.3.0)");
    CHECK(o.jar == LR"(C:\Users\p\pkg\zomboid\0.3.0\Mod.jar)");
    CHECK(o.properties.size() == 2);
    CHECK(o.properties[0].first == L"cameraunlock.zomboid.gameDirectory" && o.properties[0].second == LR"(C:\Users\p\games\PZ)");
    CHECK(o.properties[1].first == L"z.empty" && o.properties[1].second.empty());

    const std::string agent = "\n[java_agent]\njar = 'C:/x/Mod.jar'\n";
    const std::string head = "id = \"a\"\nversion = \"1\"\nprocess_started = 5\npackage = 'C:/x'\n";
    CHECK(!Throws([&] { order::Parse(head + agent, "ok"); }));
    CHECK(Throws([&] { order::Parse(head, "no agent"); }));
    CHECK(Throws([&] { order::Parse(head + "extra = 1\n" + agent, "unknown key"); }));
    CHECK(Throws([&] { order::Parse(head + agent + "args = \"x\"\n", "unknown agent key"); }));
    CHECK(Throws([&] { order::Parse(head + "\n[java_agent]\njar = 'C:/a=b/Mod.jar'\n", "equals"); }));
    CHECK(Throws([&] { order::Parse("version = \"1\"\npackage = 'C:/x'\n" + agent, "no id"); }));
    CHECK(Throws([&] { order::Parse(head + agent + "[java_agent.properties]\nk = 1\n", "number property"); }));
    CHECK(Throws([&] { order::Parse("id = \"a\"\nversion = \"1\"\npackage = 'C:/x'\n" + agent, "no start time"); }));
    CHECK(Throws([&] { order::Parse("id = \"a\"\nversion = \"1\"\nprocess_started = \"5\"\npackage = 'C:/x'\n" + agent, "start time as text"); }));
    // A property outside the Basic Multilingual Plane, which JNI's NewStringUTF would mangle.
    const order::Order wide = order::Parse(head + agent + "[java_agent.properties]\n\"k\" = \"a\\u00fc\\U0001F600\"\n", "non-BMP");
    CHECK(wide.properties[0].second == L"a\u00fc\U0001F600");
}

void OrderProcess() {
    const auto pid = uht::wine_host::FilePid();
    if (uht::wine_host::HostSystem() != "Linux") {
        CHECK(pid == GetCurrentProcessId());
        return;
    }
    if (!pid) {
        CHECK(uht::test::SkippedUnderWine("no ProcessWineUnixPid"));
        return;
    }
    // Wine can launch the test through start.exe, so check the executable in /proc directly.
    const std::string dir = "/proc/" + std::to_string(*pid);
    std::ifstream command(uht::wine_host::DataDirLine(dir + "/cmdline"), std::ios::binary);
    std::string exe;
    std::getline(command, exe, '\0');
    CHECK(exe.find("uht_java_tests.exe") != std::string::npos);

    std::ifstream stat(uht::wine_host::DataDirLine(dir + "/stat"));
    std::string line;
    std::getline(stat, line);
    std::istringstream fields(line.substr(line.rfind(')') + 1));
    std::string field;
    for (int i = 3; i <= 22; ++i) fields >> field;
    std::ifstream system(uht::wine_host::DataDirLine("/proc/stat"));
    while (std::getline(system, line) && line.rfind("btime ", 0) != 0) {}
    CHECK(uht::wine_host::Started(*pid) == 116444736000000000ULL + std::stoull(line.substr(6)) * 10000000 + std::stoull(field) * 100000);
}

void ShippedProfile() {
    const profile::Profile p = profile::Load(L"" UHT_JAVA_PROFILES, "net.minecraft.client.main.Main");
    CHECK(p.name == "Minecraft: Java Edition");
    CHECK(p.probe == "net.minecraft.client.Minecraft");
    CHECK(p.module == "java.minecraft");
    CHECK(p.gates.size() == 6);
    CHECK(p.roots.size() == 1 && p.roots[0].first == "minecraft");
    CHECK(Near(p.reticle.distanceCm, 3200));
    bool basis = false, args = false;
    for (const auto& [k, v] : p.moduleKeys) {
        basis = basis || (k == "camera_basis" && v == "forwards,up,left");
        args = args || (k == "camera_set_rotation" && v == "setRotation(float,float)");
    }
    CHECK(basis);
    CHECK(args);
    CHECK(Throws([] { profile::Load(L"" UHT_JAVA_PROFILES, "some.other.Main"); }));
}

// A profile naming eac or battleye is read, but chosen for the game it stops the backend loading.
void RefusedAntiCheat() {
    const std::filesystem::path dir =
        std::filesystem::temp_directory_path() / ("uht_java_anticheat_" + std::to_string(GetCurrentProcessId()));
    std::filesystem::remove_all(dir);
    std::filesystem::create_directory(dir);
    const auto write = [&](const char* name, const std::string& anticheat, const char* main) {
        std::string text = std::string("schema = 1\n[game]\nanticheat = ") + anticheat + "\n" + kModule;
        text.replace(text.find("\"a.Main\""), 8, std::string("\"") + main + "\"");
        std::ofstream(dir / name, std::ios::binary) << text;
    };
    write("eac.toml", "[\"eac\"]", "e.Main");
    write("be.toml", "[\"vac\", \"battleye\"]", "b.Main");
    write("none.toml", "[]", "n.Main");
    CHECK(profile::Load(dir.wstring(), "n.Main").anticheat->empty());
    const auto refused = [&](const char* main, const char* says) {
        try {
            profile::Load(dir.wstring(), main);
        } catch (const std::exception& e) {
            return std::string(e.what()).find(says) != std::string::npos;
        }
        return false;
    };
    CHECK(refused("e.Main", "has Easy Anti-Cheat"));
    CHECK(refused("b.Main", "has BattlEye"));
    std::filesystem::remove_all(dir);
}

void Refusals() {
    const std::string head = "schema = 1\n";
    CHECK(!Throws([&] { profile::Parse(head + kModule, "ok"); }));
    // A whole number reaches the module digit for digit, however long.
    {
        const profile::Profile p = profile::Parse(head + kModule + "range = 1234567\nseed = 9007199254740993\nturn = 0.5\n", "numbers");
        const auto key = [&](const char* name) {
            for (const auto& [k, v] : p.moduleKeys)
                if (k == name) return v;
            return std::string("missing");
        };
        CHECK(key("range") == "1234567");
        CHECK(key("seed") == "9007199254740993");
        CHECK(key("turn") == "0.5");
    }
    CHECK(Throws([&] { profile::Parse(head + "[game]\nengine = \"unreal\"\n" + kModule, "engine"); }));
    CHECK(Throws([&] { profile::Parse(head + "[game]\nproduct = \"Java\"\n" + kModule, "product"); }));
    CHECK(Throws([&] { profile::Parse(head + "[game]\nfiles = [\"java.dll\"]\n" + kModule, "files"); }));
    CHECK(Throws([&] { profile::Parse(head + "[java]\nprobe = \"a\"\n[[module]]\nname = \"x\"\n", "no main"); }));
    CHECK(Throws([&] { profile::Parse(head + kModule + "[collision]\nradius = 3\n", "misspelt key"); }));
    CHECK(Throws([&] { profile::Parse(head + kModule + "[[follow]]\ncomponent = \"game.torch\"\n", "follow"); }));
    CHECK(Throws([&] { profile::Parse(head + kModule + "[ads]\naiming = \"game.aiming\"\n", "ads"); }));
    CHECK(Throws([&] { profile::Parse(head + kModule + "[[gate]]\nkind = \"class\"\npath = \"game\"\nforbid = [\"X\"]\n", "class gate"); }));
    CHECK(Throws([&] { profile::Parse(head + kModule + "[[gate]]\nkind = \"while_true\"\npath = \"game\"\n", "root alone"); }));
    CHECK(Throws([&] { profile::Parse(head + kModule + "[[gate]]\nkind = \"while_true\"\npath = \"game.a-b\"\n", "bad name"); }));
    CHECK(Throws([&] { profile::Parse(head + kModule + "[[gate]]\nkind = \"while_true\"\npath = \"game.a | game.b-c\"\n", "bad second path"); }));
    CHECK(profile::ParsePath("game.a | game.b()") == "game.a | game.b()");
    CHECK(Throws([&] { profile::Parse(head + kModule + "[[module]]\nname = \"java.other\"\n", "two modules"); }));
    CHECK(Throws([&] {
        profile::Parse(head + "[java]\nmain = \"a\"\nprobe = \"b\"\n[[module]]\nname = \"m\"\nl = [\"a,b\"]\n", "comma in a list");
    }));
    CHECK(profile::ParsePath("game.level.players()") == "game.level.players()");
}

void HostKeys() {
    CHECK((host_keys::Flatten({{"a", "b"}, {"c", "d"}}) == std::vector<std::string>{"a", "b", "c", "d"}));
    CHECK(host_keys::Flatten({}).empty());

    const profile::Profile p = profile::Load(L"" UHT_JAVA_PROFILES, "net.minecraft.client.main.Main");
    const std::vector<std::string> keys = host_keys::ForModule(p);
    CHECK(keys.size() == 2 * (p.moduleKeys.size() + 6));
    CHECK(keys[0] == p.moduleKeys[0].first && keys[1] == p.moduleKeys[0].second);
    const auto tail = static_cast<std::ptrdiff_t>(2 * p.moduleKeys.size());
    const std::vector<std::string> extras(keys.begin() + tail, keys.end());
    CHECK((extras == std::vector<std::string>{"reticle_distance_m", "32", "head_enabled", "true", "head_multiplier", "1",
                                              "head_yaw_limit_deg", "80", "head_up_limit_deg", "50", "head_down_limit_deg",
                                              "45"}));

    // Every digit, so the host's Double.parseDouble reads the profile's own value back.
    const profile::Profile q =
        profile::Parse(std::string("schema = 1\n") + kModule + "[head]\nenabled = false\nmultiplier = 0.1\n", "head");
    const std::vector<std::string> qk = host_keys::ForModule(q);
    CHECK(qk[qk.size() - 9] == "false");
    CHECK(qk[qk.size() - 7] == "0.10000000000000001");
}

void AgentJarPaths() {
    CHECK(ansi::Spell(LR"(C:\x\Mod.jar)") == std::string(R"(C:\x\Mod.jar)"));
    CHECK(!ansi::Spell(L""));
    // A lone surrogate is spelt in no code page.
    CHECK(!ansi::Spell(std::wstring(1, static_cast<wchar_t>(0xD800))));
    if (GetACP() == CP_UTF8) {
        CHECK(ansi::Spell(L"\U0001F600") == std::string("\xF0\x9F\x98\x80"));
    } else {
        CHECK(!ansi::Spell(L"\U0001F600"));
        // A file that is not there has no short name either.
        CHECK(Throws([] { ansi::Path(L"C:\\no such folder \U0001F600\\Mod.jar"); }));
    }
    CHECK(ansi::Path(LR"(C:\plain\Mod.jar)") == R"(C:\plain\Mod.jar)");
}

// Which refusal a profile with several faults gets: the first in reading order.
void RefusalOrder() {
    const auto says = [](const std::string& text, const char* what) {
        try {
            profile::Parse(text, "order");
        } catch (const std::exception& e) {
            return std::string(e.what()).find(what) != std::string::npos;
        }
        return false;
    };
    const std::string head = "schema = 1\n";
    const std::string java = head + "[java]\nmain = \"a\"\nprobe = \"b\"\n";
    CHECK(says(head + kModule + "[ads]\naiming = \"game.aiming\"\n[head]\nmultiplier = 0\n", "[ads] is not driven"));
    CHECK(says(head + "[[module]]\nname = \"m\"\n[head]\nmultiplier = 0\n", "needs [java] main"));
    CHECK(says(head + kModule + "[head]\nmultiplier = 0\n", "[head] multiplier must be above 0"));
    CHECK(says(head + kModule + "[head]\nup_limit_deg = -1\n", "[head] limits must be 0 or more"));
    CHECK(says(head + "[java]\nmain = \"a\"\n[[module]]\nname = \"m\"\n", "[java] probe must name"));
    CHECK(says(java + "roots = 3\n[[module]]\nname = \"m\"\n", "roots must be a table"));
    CHECK(says(java + "roots = { \"a-b\" = \"x.y\" }\n[[module]]\nname = \"m\"\n", "is not a name"));
    CHECK(says(java, "exactly one [[module]]"));
    CHECK(says(java + "[[module]]\nk = 1\n", "[[module]] needs a name"));
    CHECK(says(java + "[[module]]\nname = \"m\"\nk = { a = 1 }\n", "[[module]] k must be a string"));
    CHECK(says(java + "[head]\nmultiplier = 0\n", "[head] multiplier"));
}

void Gates() {
    const std::string text = std::string("schema = 1\n") + kModule + R"toml(
[[gate]]
kind = "while_false"
path = "game.level"
reason = "no level"
[[gate]]
kind = "while_above"
path = "game.level.players()"
value = 1
reason = "others"
unless = ["game.alone"]
[[gate]]
kind = "while_true"
path = "game.paused"
unreadable = "pass"
reason = "paused"
)toml";
    const profile::Profile p = profile::Parse(text, "gates");
    const gates::Set s = gates::Bind(p.gates);
    CHECK(s.paths.size() == 4);
    const double nan = std::numeric_limits<double>::quiet_NaN();
    // level, players, alone, paused
    double clear[] = {1, 1, 0, 0};
    CHECK(gates::HeldBy(s, clear).empty());
    double noLevel[] = {0, nan, 0, 0};
    CHECK(gates::HeldBy(s, noLevel) == "no level");
    double crowd[] = {1, 3, 0, 0};
    CHECK(gates::HeldBy(s, crowd) == "others");
    double crowdAlone[] = {1, 3, 1, 0};
    CHECK(gates::HeldBy(s, crowdAlone).empty());
    double brokenLink[] = {1, nan, 0, 0};
    CHECK(gates::HeldBy(s, brokenLink).find("null link") != std::string::npos);
    double pausePasses[] = {1, 1, 0, nan};
    CHECK(gates::HeldBy(s, pausePasses).empty());
    double paused[] = {1, 1, 0, 1};
    CHECK(gates::HeldBy(s, paused) == "paused");
}

void Frame() {
    using namespace minecraft;
    // Facing south (+Z, yaw 0) is the shared +X; facing west (yaw 90) is +Y.
    uht::Vec3 loc;
    uht::Rot rot;
    ToShared(View{0, 0, 1, 2, 3}, loc, rot);
    CHECK(Near(loc.x, 300) && Near(loc.y, -100) && Near(loc.z, 200));
    double roll = 0;
    View back = FromShared(loc, rot, roll);
    CHECK(Near(back.x, 1) && Near(back.y, 2) && Near(back.z, 3));

    // A lean to the shared right while facing south moves the eye west.
    const uht::Vec3 right = ToShared(0, 0, 0);
    double x, y, z;
    FromShared(uht::Vec3{right.x, right.y + 100, right.z}, x, y, z);
    CHECK(Near(x, -1) && Near(y, 0) && Near(z, 0));

    // Head turns go where the fleet mod put them: yaw adds, pitch up lowers
    // xRot, and the quaternion rolls by the tracker's roll.
    ToShared(View{30, 10, 0, 0, 0}, loc, rot);
    uht::pose::HeadPose head;
    head.yaw = 20, head.pitch = 15, head.roll = 5;
    const uht::Rot tracked = uht::pose::ApplyRotation(rot, head, true);
    back = FromShared(loc, tracked, roll);
    CHECK(Near(back.yaw, 50));
    CHECK(Near(back.pitch, -5));
    CHECK(Near(roll, 5));
}

void JvmPaths() {
    CHECK(ForJvm(LR"(\\?\C:\Data\headstart\backend\java)") == LR"(C:\Data\headstart\backend\java)");
    CHECK(ForJvm(LR"(\\?\UNC\server\share\java)") == LR"(\\server\share\java)");
    CHECK(ForJvm(LR"(C:\Data\java)") == LR"(C:\Data\java)");
    CHECK(ForJvm(LR"(\\server\share\java)") == LR"(\\server\share\java)");
    CHECK(ForJvm(LR"(\\?\Volume{0}\java)") == LR"(\\?\Volume{0}\java)");
    CHECK(ForJvm(LR"(\\?\c:\data\java)") == LR"(c:\data\java)");
    CHECK(ForJvm(LR"(\\?\C:)") == LR"(C:)");
    CHECK(ForJvm(LR"(\\?\1:\java)") == LR"(\\?\1:\java)");
    CHECK(ForJvm(LR"(\\?\)") == LR"(\\?\)");
}

}  // namespace

int main() {
    const auto run = [](const char* name, void (*f)()) {
        try {
            f();
        } catch (const std::exception& e) {
            ++uht::test::g_checks;
            ++uht::test::g_failures;
            std::printf("FAIL %s threw: %s\n", name, e.what());
        }
    };
    run("Orders", Orders);
    run("OrderProcess", OrderProcess);
    run("ShippedProfile", ShippedProfile);
    run("Refusals", Refusals);
    run("RefusedAntiCheat", RefusedAntiCheat);
    run("Gates", Gates);
    run("Frame", Frame);
    run("JvmPaths", JvmPaths);
    run("HostKeys", HostKeys);
    run("AgentJarPaths", AgentJarPaths);
    run("RefusalOrder", RefusalOrder);
    return uht::test::Tally();
}
