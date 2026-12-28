// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// The hooks of 3D and VR on functions of this program that stand in for the game's, put in and out by MinHook as in a
// game, and what they do there.

#include <Windows.h>

#include <array>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <optional>
#include <regex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include <cameraunlock/hooks/hook_manager.h>

#include "check.h"
#include "connection.h"
#include "eyes.h"
#include "late_hooks.h"
#include "lens_hooks.h"
#include "method.h"
#include "two_eyes_rig.h"
#include "vr/vr_view.h"

namespace uht::source {

struct EyesTests {
    static bool Wanted(Eyes& e) { return e.Wanted(); }
    static bool In(const Eyes& e) { return e.hooks_.In(); }
    static bool HeadsetUp(const Eyes& e) { return e.headset_.Up(); }
    static stereo::PresenterD3D9& Presenter(Eyes& e) { return e.presenter_; }
    // As if the overlay on the game's Present were in already.
    static void Started(Eyes& e) { e.started_ = true; }
};

}  // namespace uht::source

using namespace uht;
using namespace uht::source;
using namespace uht::source::rig;

namespace {

volatile int g_ran = 0;

__declspec(noinline) std::uintptr_t __fastcall GamePaint(UHT_THIS, int mode) {
    g_ran = g_ran + 1;
    (void)self;
#ifndef _WIN64
    (void)edx;
#endif
    return static_cast<std::uintptr_t>(mode) + 40;
}

__declspec(noinline) std::uintptr_t __fastcall GameList(UHT_THIS, std::uintptr_t a, std::uintptr_t b, std::uintptr_t c, std::uintptr_t d, std::uintptr_t e, std::uintptr_t f) {
    g_ran = g_ran + 100;
#ifndef _WIN64
    (void)edx;
#endif
    return a + 10 * b + 100 * c + 1000 * d + 10000 * e + 100000 * f + (self ? 0 : 1);
}

__declspec(noinline) const std::uint8_t* __fastcall GameTop(UHT_THIS) {
#ifndef _WIN64
    (void)edx;
#endif
    return static_cast<const std::uint8_t*>(self);
}

__declspec(noinline) void __cdecl GameBlur(std::uintptr_t a, std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t h) {
    g_ran = g_ran + static_cast<int>(a + h);
}

__declspec(noinline) void __fastcall GameZoomPicture(UHT_THIS) {
#ifndef _WIN64
    (void)edx;
#endif
    g_ran = g_ran + (self ? 1000 : 0);
}

// A renderer whose methods take as many arguments as one branch's or the other's. It keeps what they were handed.
struct Stack {
    Setup lens = View(), pushed;
    std::vector<std::uintptr_t> push, pop;
    int listed = 0;
};
Stack* g_stack = nullptr;

template <class... A>
std::uintptr_t Pushes(A... a) {
    g_stack->push = {a...};
    for (const std::uintptr_t v : g_stack->push)
        if (v > 0x10000) g_stack->pushed.assign(reinterpret_cast<const std::uint8_t*>(v), reinterpret_cast<const std::uint8_t*>(v) + 0x100);
    return 0;
}
#ifdef _WIN64
#define UHT_NO_EDX
#else
#define UHT_NO_EDX (void)edx;
#endif
using U = std::uintptr_t;
U __fastcall Push5(UHT_THIS, U a, U b, U c, U d, U e) { UHT_NO_EDX (void)self; return Pushes(a, b, c, d, e); }
U __fastcall Push6(UHT_THIS, U a, U b, U c, U d, U e, U f) { UHT_NO_EDX (void)self; return Pushes(a, b, c, d, e, f); }
void __fastcall Pop1(UHT_THIS, U a) { UHT_NO_EDX (void)self; g_stack->pop = {a}, g_stack->pushed.clear(); }
void __fastcall Pop2(UHT_THIS, U a, U b) { UHT_NO_EDX (void)self; g_stack->pop = {a, b}, g_stack->pushed.clear(); }
const std::uint8_t* __fastcall StackTop(UHT_THIS) { UHT_NO_EDX (void)self; return g_stack->pushed.empty() ? g_stack->lens.data() : g_stack->pushed.data(); }

template <class F>
Va Of(F f) {
    return reinterpret_cast<Va>(f);
}

// So that the next test can hook them again.
void Unhook(std::initializer_list<Va> targets) {
    for (const Va t : targets) CHECK(cameraunlock::hooks::HookManager::Instance().RemoveHook(reinterpret_cast<void*>(t)) == cameraunlock::hooks::HookStatus::Ok);
}

using Start = std::array<std::uint8_t, 16>;
Start BytesOf(Va at) {
    Start b;
    std::memcpy(b.data(), reinterpret_cast<const void*>(at), b.size());
    return b;
}

// The engine's own memory of a connection.
struct Connection {
    std::uint32_t signon = 0;
    struct Channel {
        const void* vtable;
        std::uint32_t kind;
    };
    int vtable = 0;
    Channel to{&vtable, 1};
    Channel* channel = nullptr;

    ConnectionFields Fields() const { return {0, Of(&signon), Of(&channel), Of(&vtable), offsetof(Channel, kind)}; }
    void On(std::uint32_t state, std::uint32_t kind) { signon = state, to.kind = kind, channel = &to; }
};

void TestServerOf() {
    std::printf("-- whose server the game is on\n");
    Connection c;
    const ConnectionFields at = c.Fields();
    CHECK(ServerOf(at) == Server::None);
    // A game of the player's own: the campaign, a local campaign with bots and a server others join on this machine all talk to
    // themselves through memory. How many can play on it does not come into it.
    for (const std::uint32_t state : {2u, 4u, 6u, 7u}) {
        c.On(state, 1);
        CHECK(ServerOf(at) == Server::Own);
    }
    // By the network, this machine's own address too: what is behind that can be a way to any other.
    for (const std::uint32_t kind : {0u, 2u, 3u, 4u, 5u, 0xFFFFFFFFu}) {
        c.On(6, kind);
        CHECK(ServerOf(at) == Server::Others);
    }
    // On the way to one, and signed on with nothing to tell by.
    c.On(1, 3);
    CHECK(ServerOf(at) == Server::Others);
    c.channel = nullptr;
    CHECK(ServerOf(at) == Server::Unsettled);
    c.signon = 6;
    CHECK(ServerOf(at) == Server::Others);
    CHECK(Allows(Server::None) && Allows(Server::Own) && !Allows(Server::Unsettled) && !Allows(Server::Others));

    // What cannot be read, or is not what was found.
    c.On(6, 1);
    c.to.vtable = &c;
    CHECK(ServerOf(at) == Server::Others);
    c.to.vtable = &c.vtable, c.signon = 8;
    CHECK(ServerOf(at) == Server::Others);
    c.On(6, 1), c.channel = reinterpret_cast<Connection::Channel*>(0x10);
    CHECK(ServerOf(at) == Server::Others);
    CHECK(ServerOf({}) == Server::Others);
    ConnectionFields nowhere = at;
    nowhere.signon = 0x10;
    CHECK(ServerOf(nowhere) == Server::Others);

    // Behind a pointer.
    c.On(6, 1);
    const std::uint8_t* const state = reinterpret_cast<const std::uint8_t*>(&c);
    ConnectionFields behind{Of(&state), offsetof(Connection, signon), offsetof(Connection, channel), Of(&c.vtable), at.address};
    CHECK(ServerOf(behind) == Server::Own);
    const std::uint8_t* const none = nullptr;
    behind.holder = Of(&none);
    CHECK(ServerOf(behind) == Server::Others);
}

std::vector<int> g_followed;
int(__cdecl* g_deviceOriginal)(int) = nullptr;
__declspec(noinline) int __cdecl Device(int a) { return g_ran = g_ran + a; }
int __cdecl DeviceDetour(int a) {
    g_followed.push_back(a);
    return g_deviceOriginal(a);
}

int(__cdecl* g_firstOriginal)(int) = nullptr;
__declspec(noinline) int __cdecl First(int a) { return g_ran = a * 3; }
int __cdecl FirstDetour(int a) { return g_firstOriginal(a) + 1; }

void TestLate() {
    std::printf("-- when the hooks go in and out\n");
    cameraunlock::hooks::InitializeHooksOrThrow();
    bool wanted = false;
    Server on = Server::None;
    int asked = 0, looked = 0;
    std::vector<bool> held;
    std::vector<std::string> without;
    LateHooks hooks([&] { return ++looked, wanted; }, [&] { return ++asked, on; }, [&](bool h) { held.push_back(h); });
    hooks.Add({Of(&First), reinterpret_cast<void*>(&FirstDetour), reinterpret_cast<void**>(&g_firstOriginal), "the first", [&](const std::string& why) { without.push_back(why); }});
    // One that cannot go in leaves the others.
    void* never = nullptr;
    hooks.Add({Of(&never), reinterpret_cast<void*>(&FirstDetour), &never, "no function", [&](const std::string& why) { without.push_back(why); }});
    int(__cdecl* volatile first)(int) = &First;
    const Start asMain = BytesOf(Of(&First));
    const auto off = [&] { return !hooks.In() && BytesOf(Of(&First)) == asMain && first(5) == 15; };
    const auto in = [&] { return hooks.In() && BytesOf(Of(&First)) != asMain && first(5) == 16; };

    hooks.Look();
    CHECK(!hooks.Check() && off() && !g_firstOriginal);
    on = Server::Others;
    hooks.Look();
    CHECK(!hooks.Check() && held.empty() && asked == 0);
    // The game's thread looks at no setting while none is in.
    looked = 0;
    CHECK(!hooks.Check() && looked == 0);
    on = Server::None;
    // On in a menu, and off again: the thread that is not the game's puts them in and leaves them.
    wanted = true, hooks.Look();
    CHECK(in() && without.size() == 1 && without[0].find("no function") != std::string::npos);
    wanted = false, hooks.Look();
    CHECK(in());
    CHECK(!hooks.Check() && off());
    wanted = true, hooks.Look();
    CHECK(hooks.Check() && in() && without.size() == 1);

    // On the way to a server they are out before it is known whose it is, and nobody is told until it is another's.
    on = Server::Unsettled;
    CHECK(!hooks.Check() && off() && held.empty());
    hooks.Look();
    CHECK(off());
    on = Server::Own, hooks.Look();
    CHECK(in() && held.empty());
    on = Server::Unsettled, hooks.Check();
    on = Server::Others, hooks.Look();
    CHECK(!hooks.Check() && off() && held == std::vector<bool>{true});
    hooks.Look();
    CHECK(!hooks.Check() && off() && held.size() == 1);
    on = Server::None, hooks.Look();
    CHECK(hooks.Check() && in() && (held == std::vector<bool>{true, false}));

    // Hooks of other hands go out behind them, and in again with them.
    int(__cdecl* volatile device)(int) = &Device;
    cameraunlock::hooks::InstallHookOrThrow(&Device, &DeviceDetour, &g_deviceOriginal, "the device");
    hooks.AlsoOut({reinterpret_cast<void*>(&Device)});
    device(1);
    CHECK(g_followed == std::vector<int>{1});
    wanted = false, hooks.Check();
    hooks.AlsoOut({reinterpret_cast<void*>(&Device), reinterpret_cast<void*>(&GameTop), nullptr});
    device(2);
    CHECK(g_followed == std::vector<int>{1});
    wanted = true, hooks.Look();
    device(3);
    CHECK((g_followed == std::vector<int>{1, 3}));
    wanted = false;
    CHECK(!hooks.Check() && off());

    // Never on another's server: nothing was ever put in.
    LateHooks away([] { return true; }, [] { return Server::Others; }, [&](bool h) { held.push_back(h); });
    void* original = nullptr;
    const Start blur = BytesOf(Of(&GameBlur));
    away.Add({Of(&GameBlur), reinterpret_cast<void*>(&DeviceDetour), &original, "", [](const std::string&) {}});
    away.Look();
    CHECK(!away.Check() && !original && BytesOf(Of(&GameBlur)) == blur && held.size() == 3 && held[2]);
}

// The settings as HeadStart writes them, and time for them to be looked at again.
struct SettingsAt {
    std::filesystem::path file = std::filesystem::temp_directory_path() / ("uht-source-" + std::to_string(GetCurrentProcessId()) + ".settings");
    ~SettingsAt() {
        std::error_code ignored;
        std::filesystem::remove(file, ignored);
    }
    void Set(bool deep, bool headset) {
        std::ofstream(file, std::ios::binary | std::ios::trunc) << "[Stereo]\nEnabled=" << (deep ? "true" : "false") << "\nHeadset=" << (headset ? "true" : "false") << "\n";
        Sleep(300);
    }
};

// HeadStart with VR up, as this process finds it.
struct App {
    HANDLE mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(vr::ViewBlock),
                                        (L"Local\\HeadStart.View." + std::to_wstring(GetCurrentProcessId())).c_str());
    vr::ViewBlock* block = static_cast<vr::ViewBlock*>(MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, 0));
    App() {
        block->head.turn[3] = 1, block->panel[3] = 1, block->width = block->height = 2000;
        for (vr::Eye& eye : block->eyes) eye.fromHead.turn[3] = 1, eye.fov = {-0.8f, 0.8f, 0.8f, -0.8f};
        block->version = vr::ViewBlock::kVersion, block->flags = vr::ViewBlock::kUp, block->magic = vr::ViewBlock::kMagic;
    }
    ~App() {
        UnmapViewOfFile(block);
        CloseHandle(mapping);
    }
    App(const App&) = delete;
    App& operator=(const App&) = delete;
    void Write() { ++block->id, block->sequence += 2; }
};

void TestEyes() {
    std::printf("-- what of the game is hooked for 3D and VR\n");
    Rig r;
    Connection c;
    SettingsAt settings;
    settings.Set(false, false);
    EyesFound found;
    found.fields = r.screen.eye, found.vguiPaint = Of(&GamePaint), found.connection = c.Fields(), found.blur = Of(&GameBlur);
    ListCalls calls;
    calls.lists.build = Of(&GameList), calls.lists.current = Of(&GameTop), calls.lists.viewSize = 0x100, calls.lists.pushArguments = 5, calls.lists.popArguments = 1;
    found.lists = calls;
    const std::array<Va, 3> targets{Of(&GamePaint), Of(&GameList), Of(&GameBlur)};
    const std::array<Start, 3> asMain{BytesOf(targets[0]), BytesOf(targets[1]), BytesOf(targets[2])};
    const auto patched = [&] {
        int n = 0;
        for (std::size_t i = 0; i < targets.size(); ++i) n += BytesOf(targets[i]) != asMain[i];
        return n;
    };
    Eyes eyes(found, 100, "", "", r.eyes, settings.file.wstring());
    EyesTests::Started(eyes);
    r.eyes.Show(&eyes);
    const auto frame = [&] { return r.Next().size(); };

    // With both off, a game has main's hooks and no more, whatever it does.
    eyes.Look();
    CHECK(patched() == 0 && frame() == 1 && patched() == 0);
    c.On(6, 1);
    eyes.Look();
    CHECK(frame() == 1 && patched() == 0 && !EyesTests::Wanted(eyes));

    // In 3D, in a menu and in play.
    settings.Set(true, false);
    eyes.Look();
    CHECK(patched() == 3 && EyesTests::In(eyes));
    CHECK(eyes.FrameBegins());
    settings.Set(false, false);
    CHECK(frame() == 1 && patched() == 0);

    // In VR, onto another's server and home again. The frame there is flat, and drawn once.
    settings.Set(false, true);
    eyes.Look();
    CHECK(eyes.FrameBegins() && patched() == 3);
    c.On(1, 3), c.channel = nullptr;
    std::uintptr_t(__fastcall* volatile paint)(UHT_THIS_TYPES, int) = &GamePaint;
    CHECK(paint(UHT_ON(&r), 1) == 41 && patched() == 0);
    c.On(6, 3);
    eyes.Look();
    CHECK(frame() == 1 && !eyes.FrameBegins() && patched() == 0 && r.game.stood == 0);
    CHECK(paint(UHT_ON(&r), 2) == 42);
    c.signon = 0, c.channel = nullptr;
    eyes.Look();
    CHECK(patched() == 3);
    settings.Set(false, false);
    CHECK(paint(UHT_ON(&r), 1) == 41 && patched() == 0);

    // What fails of the picture in 3D turns 3D off, and the player with a headset on goes on.
    settings.Set(true, false);
    eyes.Look();
    CHECK(eyes.FrameBegins());
    EyesTests::Presenter(eyes).Fail("a step of 3D threw");
    CHECK(!EyesTests::Wanted(eyes) && !eyes.FrameBegins() && patched() == 0);
    settings.Set(true, true);
    App app;
    for (int i = 0; i < 4 && !EyesTests::HeadsetUp(eyes); ++i) {
        app.Write();
        eyes.Look();
        eyes.FrameBegins();
        Sleep(260);
    }
    app.Write();
    CHECK(EyesTests::Wanted(eyes) && eyes.FrameBegins() && EyesTests::HeadsetUp(eyes) && patched() == 3);
    r.eyes.Show(nullptr);
    Unhook({targets[0], targets[1], targets[2]});
}

// What the hooks do in the middle of a frame that is drawn for each eye.
void TestInTheFrame() {
    std::printf("-- the hooks of 3D and VR while a frame is drawn twice\n");
    struct Layout {
        int push, view, pop;
    };
    for (const Layout& at : {Layout{5, 0, 1}, Layout{6, 1, 2}}) {
        Rig r;
        Connection c;
        SettingsAt settings;
        settings.Set(false, true);
        Stack stack;
        g_stack = &stack;
        PutPart(stack.lens.data(), r.screen.eye, {}, 1.2f);
        EyesFound found;
        found.fields = r.screen.eye, found.vguiPaint = Of(&GamePaint), found.connection = c.Fields(), found.blur = Of(&GameBlur);
        ListCalls calls;
        calls.lists.build = Of(&GameList), calls.lists.current = Of(&StackTop), calls.lists.viewSize = 0x100;
        calls.lists.pushArguments = at.push, calls.lists.popArguments = at.pop, calls.pushedView = at.view;
        calls.push3d = at.push == 5 ? Of(&Push5) : Of(&Push6), calls.lists.pop = at.pop == 1 ? Of(&Pop1) : Of(&Pop2);
        found.lists = calls, found.zoomPicture = Of(&GameZoomPicture);
        Eyes eyes(found, 100, "", "", r.eyes, settings.file.wstring());
        EyesTests::Started(eyes);
        eyes.Look();
        CHECK(EyesTests::In(eyes));

        std::uintptr_t(__fastcall* volatile list)(UHT_THIS_TYPES, U, U, U, U, U, U) = &GameList;
        void(__cdecl* volatile blur)(U, U, U, U, U, U, U, U) = &GameBlur;
        std::uintptr_t(__fastcall* volatile paint)(UHT_THIS_TYPES, int) = &GamePaint;
        void(__fastcall* volatile zoom)(UHT_THIS_TYPES) = &GameZoomPicture;
        const auto ran = [&](const std::function<void()>& does) {
            const int had = g_ran;
            does();
            return g_ran - had;
        };
        CHECK(ran([&] { blur(3, 0, 0, 0, 0, 0, 0, 4); }) == 7);

        // The game's picture stands in for the headset's, so that a frame for its lenses is drawn with no headset there.
        r.screen.headset = true;
        int drawn = 0;
        r.meanwhile = [&](int) {
            ++drawn;
            CHECK(ran([&] { zoom(UHT_ON(&r)); }) == 0);
            CHECK(ran([&] { blur(3, 0, 0, 0, 0, 0, 0, 4); }) == 0);
            stack.push.clear(), stack.pop.clear();
            CHECK(ran([&] { CHECK(list(UHT_ON(&r), 1, 2, 3, 4, 5, 6) == 654321); }) == 100);
            const auto view = static_cast<std::size_t>(at.view);
            CHECK(stack.push.size() == static_cast<std::size_t>(at.push) && stack.push[view] > 0x10000 && stack.push[view + 1] == kNoDraw);
            for (std::size_t i = 0; i < stack.push.size(); ++i) CHECK(i == view || i == view + 1 || !stack.push[i]);
            CHECK(stack.pop.size() == static_cast<std::size_t>(at.pop) && stack.pop.back() > 0x10000 && (at.pop == 1 || !stack.pop.front()));
        };
        r.Frame();
        CHECK(drawn == 2 && ran([&] { zoom(UHT_ON(&r)); }) == 1000);
        CHECK(ran([&] { blur(3, 0, 0, 0, 0, 0, 0, 4); }) == 7);

        // A frame the engine jumped out of is let go of as it draws its menus, and not as it draws the HUD in one.
        r.screen.headset = false, r.screen.deep = true;
        r.meanwhile = [&](int n) {
            if (n % 2) return;
            paint(UHT_ON(&r), 2);
            CHECK(r.eyes.Twice() && r.eyes.Eye());
            // In 3D the whole screen is magnified, and has its picture.
            CHECK(ran([&] { zoom(UHT_ON(&r)); }) == 1000);
            paint(UHT_ON(&r), 1);
            CHECK(!r.eyes.Twice() && !r.eyes.Eye());
        };
        r.drawn.clear();
        r.Frame();
        CHECK(r.drawn.size() == 2);
        settings.Set(false, false);
        CHECK(!eyes.FrameBegins() && !EyesTests::In(eyes));
        Unhook({Of(&GamePaint), Of(&GameList), Of(&GameBlur), Of(&GameZoomPicture)});
        g_stack = nullptr;
    }
}

__declspec(noinline) bool __fastcall SurvivorDrawn(UHT_THIS) {
    g_ran = g_ran + 1;
#ifndef _WIN64
    (void)edx;
#endif
    return *static_cast<const bool*>(self);
}

__declspec(noinline) bool __fastcall InfectedDrawn(UHT_THIS) {
    g_ran = g_ran + 10;
#ifndef _WIN64
    (void)edx;
#endif
    return *static_cast<const bool*>(self);
}

// Left 4 Dead 2's glow leaves out whoever was drawn this frame, which for the right eye would be the left one's.
void* __fastcall Itself(UHT_THIS) {
#ifndef _WIN64
    (void)edx;
#endif
    return self;
}
void* __fastcall NoQueue(UHT_THIS) {
    (void)self;
#ifndef _WIN64
    (void)edx;
#endif
    return nullptr;
}

void TestGlowMarks() {
    std::printf("-- the glow of both eyes\n");
    Rig r;
    Connection c;
    SettingsAt settings;
    settings.Set(true, false);
    EyesFound found;
    found.fields = r.screen.eye, found.vguiPaint = Of(&GamePaint), found.connection = c.Fields();
    // A material system that is its own context and draws at once.
    const std::array<Va, 2> methods{Of(&Itself), Of(&NoQueue)};
    Va materials = reinterpret_cast<Va>(methods.data());
    found.materials = &materials, found.context.slot = 0, found.queue.slot = 1, found.queue.contexts = {materials};
    found.drawnThisFrame = {Of(&SurvivorDrawn), Of(&InfectedDrawn)};
    Eyes eyes(found, 100, "", "", r.eyes, settings.file.wstring());
    EyesTests::Started(eyes);
    eyes.Look();
    CHECK(EyesTests::In(eyes));
    bool(__fastcall* volatile survivor)(UHT_THIS_TYPES) = &SurvivorDrawn;
    bool(__fastcall* volatile infected)(UHT_THIS_TYPES) = &InfectedDrawn;
    std::uintptr_t(__fastcall* volatile paint)(UHT_THIS_TYPES, int) = &GamePaint;
    bool yes = true, no = false;
    const auto asGame = [&] {
        const int had = g_ran;
        const bool same = survivor(UHT_ON(&yes)) && infected(UHT_ON(&yes)) && !survivor(UHT_ON(&no)) && !infected(UHT_ON(&no));
        return same && g_ran - had == 22;
    };
    CHECK(asGame());
    const auto anew = [&] { return !survivor(UHT_ON(&yes)) && !infected(UHT_ON(&yes)) && !survivor(UHT_ON(&no)); };
    for (const bool glass : {false, true})
        for (const bool inside : {false, true}) {
            // The first view of the world in a frame is drawn as the game does it, whichever it is.
            if (glass) {
                CHECK(asGame());
                eyes.GlassDrawn();
                CHECK(anew());
            } else {
                CHECK(asGame());
            }
            eyes.LeftDrawn();
            CHECK(anew());
            eyes.RightDraws(0, inside, 1);
            CHECK(anew());
            eyes.RightDrawn();
            CHECK(asGame());
        }
    // A frame that is left half way.
    eyes.LeftDrawn();
    paint(UHT_ON(&r), 1);
    CHECK(asGame());
    eyes.LeftDrawn();
    eyes.FrameBegins();
    CHECK(asGame());
    settings.Set(false, false);
    CHECK(!eyes.FrameBegins() && !EyesTests::In(eyes) && asGame());
    Unhook({Of(&GamePaint), Of(&SurvivorDrawn), Of(&InfectedDrawn)});
}

struct Proxy {
    void* vtable = nullptr;
    struct Variable {
        const Va* vtable;
        int is = 0;
        float strength = 0;
    }* enable = nullptr;
    Variable* edge = nullptr;
};

float g_atEdges = -1;

__declspec(noinline) void __fastcall GameBind(UHT_THIS, std::uintptr_t to) {
    g_ran = g_ran + 1;
#ifndef _WIN64
    (void)edx;
#endif
    if (Proxy::Variable* const v = static_cast<Proxy*>(self)->enable) v->is = static_cast<int>(to);
    if (Proxy::Variable* const v = static_cast<Proxy*>(self)->edge) v->strength = g_atEdges;
}

void __fastcall SetWhole(UHT_THIS, int to) {
#ifndef _WIN64
    (void)edx;
#endif
    static_cast<Proxy::Variable*>(self)->is = to;
}

void __fastcall SetStrength(UHT_THIS, float to) {
#ifndef _WIN64
    (void)edx;
#endif
    static_cast<Proxy::Variable*>(self)->strength = to;
}

void TestSharpEdges() {
    std::printf("-- blurred edges, with a headset and without\n");
    Rig r;
    Connection c;
    SettingsAt settings;
    settings.Set(true, false);
    EyesFound found;
    found.fields = r.screen.eye, found.vguiPaint = Of(&GamePaint), found.connection = c.Fields();
    const float middle = 1.5f;
    found.edges = {Of(&GameBind), offsetof(Proxy, enable), 1, offsetof(Proxy, edge), 2, Of(&g_atEdges), Of(&middle)};
    Eyes eyes(found, 100, "", "", r.eyes, settings.file.wstring());
    EyesTests::Started(eyes);
    eyes.Look();
    CHECK(EyesTests::In(eyes));
    void(__fastcall* volatile bind)(UHT_THIS_TYPES, std::uintptr_t) = &GameBind;
    const std::array<Va, 3> methods{0, Of(&SetWhole), Of(&SetStrength)};
    Proxy::Variable enable{methods.data()}, edge{methods.data()};
    Proxy proxy{nullptr, &enable, &edge}, without;
    const auto after = [&] {
        const int had = g_ran;
        bind(UHT_ON(&without), 1);
        bind(UHT_ON(&proxy), 1);
        return g_ran - had == 2 ? std::pair(enable.is, edge.strength) : std::pair(-1, 0.f);
    };
    const std::pair games(1, -1.f), even(0, middle);
    CHECK(after() == games);
    for (const bool headset : {false, true}) {
        r.screen.headset = headset, r.screen.deep = !headset;
        int drawn = 0;
        r.meanwhile = [&](int) {
            ++drawn;
            std::thread([&] { CHECK(after() == games); }).join();
            CHECK(after() == (headset ? even : games));
        };
        r.Frame();
        CHECK(drawn == 2 && after() == games);
    }
    // Edges that are not blurred stay the game's own.
    for (const float own : {0.f, 0.3f}) {
        g_atEdges = own;
        r.meanwhile = [&](int) { CHECK(after() == std::pair(0, own)); };
        r.Frame();
    }
    g_atEdges = -1;
    settings.Set(false, false);
    CHECK(!eyes.FrameBegins() && !EyesTests::In(eyes) && after() == games);
    Unhook({Of(&GamePaint), Of(&GameBind)});
}

// What is hooked in a game with 3D and VR off is what was before they were: each call that hooks, in the backend's own code.
void TestHooksOfOld() {
    std::printf("-- the hooks that go in as the backend starts\n");
    const std::multiset<std::string> old{
        "flashlight.cpp targets[0]", "flashlight.cpp targets[1]", "flashlight.cpp light.updateLights[0]", "flashlight.cpp light.updateLights[0]",
        "flashlight.cpp light.updateLights[i]", "flashlight.cpp update", "flashlight.cpp updateFlashlight", "reticle.cpp getDrawPosition",
        "reticle.cpp found.getScreenSize", "reticle.cpp p.method", "reticle.cpp found.sizeGetters[0]", "reticle.cpp found.sizeGetters[1]",
        "reticle.cpp found.paint", "reticle.cpp at", "reticle.cpp paint", "view_hook.cpp boundary.renderView", "view_hook.cpp carry.calcViewModelView",
        "view_hook.cpp target",
    };
    std::multiset<std::string> now;
    int late = 0;
    const std::regex call(R"((?:InstallHookOrThrow|CreateHookOrThrow|MH_CreateHook\w*|CreateHook|ScopedHook|d3d9_reset::Listen|StartAimMarker|ComposeD3D9Frames)\(\s*([^,;)]+))");
    for (const auto& entry : std::filesystem::directory_iterator(UHT_SOURCE_DIR)) {
        std::ifstream in(entry.path(), std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        const std::string name = entry.path().filename().string();
        for (std::sregex_iterator m(text.begin(), text.end(), call), end; m != end; ++m) {
            // eyes.cpp's are those on Direct3D, which wait for FrameBegins to find the late ones in.
            if (name == "late_hooks.cpp" || name == "eyes.cpp") ++late;
            // Only compiled for tests in the running game (UHT_DEV_INPUT), and off there until it is asked for.
            else if (name == "dev_shots.cpp") continue;
            else now.insert(name + " " + (*m)[1].str());
        }
    }
    CHECK(now == old);
    CHECK(late == 4);
    if (now != old)
        for (const std::string& n : now)
            if (!old.contains(n)) std::printf("     new: %s\n", n.c_str());
}

}  // namespace

void LateHooksTests() {
    uht::test::Run("TestServerOf", [] { TestServerOf(); });
    uht::test::Run("TestLate", [] { TestLate(); });
    uht::test::Run("TestEyes", [] { TestEyes(); });
    uht::test::Run("TestInTheFrame", [] { TestInTheFrame(); });
    uht::test::Run("TestGlowMarks", [] { TestGlowMarks(); });
    uht::test::Run("TestSharpEdges", [] { TestSharpEdges(); });
    uht::test::Run("TestHooksOfOld", [] { TestHooksOfOld(); });
}
