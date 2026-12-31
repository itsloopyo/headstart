// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// Taking both eyes out of an engine's own Direct3D 12 commands, on Windows' software renderer, with a stand-in for the parts
// of RoadCraft's that it goes through.

#include "gs/eye_pictures.h"

#include "../../common/tests/gpu12.h"
#include "stereo/d3d12_bridge.h"
#include "test_support.h"

#include <cstdint>
#include <algorithm>
#include <utility>
#include <vector>

using namespace uht::saber;
using namespace uht::test;
using saber_test::Check;

namespace {

constexpr Px kNothing{0, 0, 0, 0}, kRed{255, 0, 0, 255}, kGreen{0, 255, 0, 255}, kBlue{0, 0, 255, 255};

struct Picture {
    std::uint8_t other[0x40];
    ID3D12Resource* resource;
    D3D12_RESOURCE_STATES state;
};
struct Held {
    std::uint8_t other[8];
    int use, recorded;
    std::uint8_t more[0x10];
    ID3D12GraphicsCommandList* lists[2];
};
static_assert(offsetof(Held, lists) == 0x20);
struct Context {
    int* queues;
    int depth;
    const D3D12_RESOURCE_BARRIER* pending;
    int count;
    Context* own;
    std::vector<D3D12_RESOURCE_BARRIER> barriers;
    Held held;
};
struct Device {
    Picture* backBuffers[3];
    int which;
};
struct Row {
    int width, height, tag;
    std::uint8_t enlarges;
    int large[2];
};
struct Entry {
    bool taken;
    void* held[3];
};
struct Pictures {
    Row* rows;
    int count, row;
    Entry* table;
    int entries;
    std::vector<Row> all;
};

Context g_context;
Context* g_contextAt = &g_context;
Device g_device;
Device* g_deviceAt = &g_device;
Pictures g_pictures;
Pictures* g_picturesAt = &g_pictures;
bool g_addsNone = false;

void __fastcall Transition(std::uint8_t* at, void* context, unsigned state, int, int, int, bool, bool) {
    auto& p = *reinterpret_cast<Picture*>(at);
    auto& c = *static_cast<Context*>(context);
    if (p.state == static_cast<D3D12_RESOURCE_STATES>(state)) return;
    if (!c.count) c.barriers.clear();
    D3D12_RESOURCE_BARRIER b{};
    b.Transition = {p.resource, 0, p.state, static_cast<D3D12_RESOURCE_STATES>(state)};
    c.barriers.push_back(b);
    c.pending = c.barriers.data(), c.count = static_cast<int>(c.barriers.size());
    p.state = b.Transition.StateAfter;
}
std::uint8_t* __fastcall Commands(void* context, int) { return reinterpret_cast<std::uint8_t*>(&static_cast<Context*>(context)->held); }
void __fastcall AddRow(std::uint8_t* pictures, int width, int height) {
    auto& p = *reinterpret_cast<Pictures*>(pictures);
    if (g_addsNone) return;
    for (int k = 0; k < p.count; ++k)
        if (p.rows[k].width == width && p.rows[k].height == height) return;
    p.all.push_back({width, height, 0, 0, {0, 0}});
    p.rows = p.all.data(), ++p.count;
}
void __fastcall RemoveRow(std::uint8_t* pictures, int width, int height) {
    auto& p = *reinterpret_cast<Pictures*>(pictures);
    for (int k = 1; k < p.count; ++k) {
        if (p.rows[k].width != width || p.rows[k].height != height) continue;
        p.rows[k] = p.rows[p.count - 1], --p.count, p.all.pop_back();
        return;
    }
}

std::uintptr_t Base() { return reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr)); }
template <class T>
unsigned Rva(T* of) { return static_cast<unsigned>(reinterpret_cast<std::uintptr_t>(of) - Base()); }

gs::EyesCode Found() {
    gs::EyesCode c;
    c.context = Rva(&g_contextAt), c.transition = Rva(&Transition), c.commands = Rva(&Commands);
    c.queues = offsetof(Context, queues), c.queueDepth = offsetof(Context, depth);
    c.barriers = offsetof(Context, pending), c.barrierContext = offsetof(Context, own);
    c.native = offsetof(Picture, resource), c.device = Rva(&g_deviceAt), c.backBuffers = 0, c.backBuffer = offsetof(Device, which);
    c.pictures = Rva(&g_picturesAt), c.rows = 0, c.rowCount = offsetof(Pictures, count), c.row = offsetof(Pictures, row);
    c.rowSize = sizeof(Row), c.enlarges = offsetof(Row, enlarges), c.addRow = Rva(&AddRow), c.removeRow = Rva(&RemoveRow);
    return c;
}

struct Engine {
    Gpu12 gpu;
    int queues[2] = {1, 0};

    Engine() {
        g_context = {};
        g_context.queues = queues, g_context.depth = 2, g_context.own = &g_context;
    }
    // A list of the engine's, which has either of two that it records on.
    template <class F>
    void Frame(int use, const F& draw) {
        gpu.Run([&](ID3D12GraphicsCommandList* list) {
            g_context.held.use = use, g_context.held.lists[use == 2 ? 1 : 0] = list, g_context.held.lists[use == 2 ? 0 : 1] = nullptr;
            draw();
            if (g_context.count) list->ResourceBarrier(static_cast<UINT>(g_context.count), g_context.pending);
            g_context.count = 0, g_context.barriers.clear();
        });
    }
    Picture Make(int w, int h, Px colour, D3D12_RESOURCE_STATES state) {
        const Image i(w, h, colour);
        Picture p{};
        made.push_back(gpu.Texture(i, state));
        p.resource = made.back().Get(), p.state = state;
        return p;
    }
    bool All(ID3D12Resource* of, D3D12_RESOURCE_STATES state, int from, int to, Px colour) {
        const Image i = gpu.Read(of, state);
        for (int y = 0; y < i.h; ++y)
            for (int x = from; x < to; ++x)
                if (i.px[static_cast<std::size_t>(y * i.w + x)] != Image::Bytes(colour)) return false;
        return true;
    }
    bool Quiet() { return gpu.Complaints() == 0; }
    std::vector<ComPtr<ID3D12Resource>> made;
};
std::uint8_t* At(Picture& p) { return reinterpret_cast<std::uint8_t*>(&p); }

void Takes(int use) {
    if (NoGpu12()) return;
    Engine e;
    gs::eyes::EyePictures pictures(Found(), Base());
    Picture left = e.Make(16, 8, kRed, D3D12_RESOURCE_STATE_RENDER_TARGET), right = e.Make(16, 8, kGreen, D3D12_RESOURCE_STATE_RENDER_TARGET);
    Picture screen = e.Make(32, 8, kBlue, D3D12_RESOURCE_STATE_RENDER_TARGET);
    g_device = {{nullptr, &screen, nullptr}, 1};
    bool half = true, whole = false;
    e.Frame(use, [&] {
        half = pictures.Take(At(left), 0);
        whole = pictures.Take(At(right), 1);
        pictures.Wipe();
    });
    Check(!half && whole, "a frame is whole once both eyes have come");
    Check(g_context.held.recorded == 2, "the engine is told that its list was used");
    const ComPtr<ID3D12Resource> eyes = pictures.Presenting();
    Check(eyes && eyes->GetDesc().Width == 32 && eyes->GetDesc().Height == 8, "they are handed over next to each other");
    Check(e.All(eyes.Get(), D3D12_RESOURCE_STATE_COMMON, 0, 16, kRed) && e.All(eyes.Get(), D3D12_RESOURCE_STATE_COMMON, 16, 32, kGreen), "the left one on the left");
    uht::stereo::Bridge12 headset("the headset");
    headset.Make(e.gpu.device.Get(), e.gpu.queue.Get());
    uht::stereo::Bridge12::Submission& clears = headset.Open();
    headset.Fill(eyes.Get(), D3D12_RESOURCE_STATE_COMMON, {0, 0, 0, 0});
    headset.Submit(clears, e.gpu.queue.Get());
    Check(e.All(eyes.Get(), D3D12_RESOURCE_STATE_COMMON, 0, 32, kNothing), "and can be cleared once the headset has them");
    Check(screen.state == D3D12_RESOURCE_STATE_RENDER_TARGET && e.All(screen.resource, screen.state, 0, 32, kNothing), "the HUD starts on nothing");
    Check(e.Quiet(), "and Direct3D has nothing against any of it");
}

void AnotherSize() {
    if (NoGpu12()) return;
    Engine e;
    gs::eyes::EyePictures pictures(Found(), Base());
    Picture little = e.Make(16, 8, kRed, D3D12_RESOURCE_STATE_COMMON), big = e.Make(24, 8, kGreen, D3D12_RESOURCE_STATE_COMMON);
    bool torn = true, whole = false;
    e.Frame(0, [&] { pictures.Take(At(little), 0), torn = pictures.Take(At(big), 1); });
    Check(!torn, "two eyes of different sizes are no frame");
    ID3D12Resource* const before = pictures.Presenting().Get();
    e.Frame(0, [&] { pictures.Take(At(big), 0), whole = pictures.Take(At(big), 1); });
    Check(whole && pictures.Presenting().Get() != before && e.All(pictures.Presenting().Get(), D3D12_RESOURCE_STATE_COMMON, 0, 48, kGreen), "the next is of the new size");
    e.Frame(0, [&] { whole = pictures.Take(At(big), 1); });
    e.Frame(0, [&] { whole = pictures.Take(At(big), 0); });
    Check(!whole, "a left eye begins a frame, whatever came before");
    Check(e.Quiet(), "and Direct3D has nothing against any of it");
}

void OtherQueue() {
    if (NoGpu12()) return;
    Engine e;
    e.queues[1] = 1;
    gs::eyes::EyePictures pictures(Found(), Base());
    Picture p = e.Make(16, 8, kRed, D3D12_RESOURCE_STATE_COMMON);
    bool refused = false;
    e.Frame(0, [&] {
        try {
            pictures.Take(At(p), 0);
        } catch (const std::exception&) {
            refused = true;
        }
    });
    Check(refused, "what is recorded for the compute queue is refused");
}

void Rows() {
    const gs::EyesCode c = Found();
    g_pictures.all = {{1920, 1080, 1, 1, {2880, 1620}}, {480, 240, 2, 0, {0, 0}}};
    g_pictures.rows = g_pictures.all.data(), g_pictures.count = 2;
    Check(gs::eyes::RowFor(c, Base(), 1920, 1080, 0) == 2, "the other eye has a set of the game's own size");
    Check(g_pictures.rows[0].width == 1920 && g_pictures.rows[0].tag == 1, "and the game keeps its own");
    Check(gs::eyes::RowFor(c, Base(), 1920, 1080, 0) == 2 && g_pictures.count == 3, "it is made once");
    Check(gs::eyes::RowFor(c, Base(), 2000, 2040, 1) == 4 && gs::eyes::RowFor(c, Base(), 2000, 2040, 0) == 3 && g_pictures.count == 5, "each eye has one of a headset's size");
    Check(!g_pictures.rows[2].enlarges && !g_pictures.rows[3].enlarges && !g_pictures.rows[4].enlarges, "and none has pictures of another size");
    gs::eyes::SwapRows(c, Base(), 3);
    Check(g_pictures.rows[0].width == 2000 && !g_pictures.rows[0].enlarges && g_pictures.rows[3].tag == 1, "an eye's takes the place of the game's own");
    gs::eyes::SwapRows(c, Base(), 3);
    Check(g_pictures.rows[0].width == 1920 && g_pictures.rows[0].tag == 1 && g_pictures.rows[0].large[0] == 2880 && g_pictures.rows[3].width == 2000, "and gives it back");
    g_pictures.rows[1] = g_pictures.rows[4], --g_pictures.count, g_pictures.all.pop_back();
    Check(gs::eyes::RowFor(c, Base(), 2000, 2040, 0) == 1 && gs::eyes::RowFor(c, Base(), 2000, 2040, 1) == 3, "they are found where the engine moves them to");
    gs::eyes::DropRows(c, Base(), 2000, 2040);
    Check(g_pictures.count == 3 && g_pictures.rows[0].tag == 1, "the set of a size that is not drawn at any more goes");
    Check(gs::eyes::RowFor(c, Base(), 2000, 2040, 0) > 0 && gs::eyes::RowFor(c, Base(), 2000, 2040, 1) > 0 && g_pictures.count == 3, "and those in use stay");
    gs::eyes::RowFor(c, Base(), 1920, 1080, 0);
    gs::eyes::DropRows(c, Base(), 0, 0);
    Check(g_pictures.count == 1 && g_pictures.rows[0].width == 1920 && g_pictures.rows[0].tag == 1, "they all go in the end, and the game's own of the same size stays");
    for (const int size : {800, 900, 1000, 1100}) gs::eyes::RowFor(c, Base(), size, size, 0);
    bool full = false;
    try {
        gs::eyes::RowFor(c, Base(), 1920, 1080, 0);
    } catch (const std::exception&) {
        full = true;
    }
    Check(full && g_pictures.rows[0].width == 1920, "with too many the game still has its own");
    gs::eyes::DropRows(c, Base(), 0, 0);
    g_addsNone = true;
    bool refused = false;
    try {
        gs::eyes::RowFor(c, Base(), 800, 600, 0);
    } catch (const std::exception&) {
        refused = true;
    }
    g_addsNone = false;
    Check(refused, "an engine that adds none is refused");
}

// The engine keeps pictures of the last view's clouds, with which they are, and of each view's last frame.
struct EngineClouds {
    int before = 7;
    void* pictures[4]{};
    int frame = 0, which = 0;
    int after = 8;
};
EngineClouds g_clouds;
struct Renderer {
    int before = 7;
    void* last[3]{};
    void* next[3]{};
    int after = 8;
};
std::vector<std::pair<int, void*>> g_given;  // on which row, and what
void __fastcall GivePicture(std::uint8_t* pictures, void* picture) {
    auto& p = *reinterpret_cast<Pictures*>(pictures);
    g_given.emplace_back(p.row, picture);
    for (int k = 0; k < p.entries; ++k)
        if (std::count(std::begin(p.table[k].held), std::end(p.table[k].held), picture)) p.table[k].taken = false;
}

void Keeps() {
    gs::EyesCode c = Found();
    c.clouds = Rva(&g_clouds), c.cloudsFrom = offsetof(EngineClouds, pictures), c.cloudsTo = offsetof(EngineClouds, after), c.givePicture = Rva(&GivePicture);
    c.last = offsetof(Renderer, last), c.next = offsetof(Renderer, next);
    c.table = offsetof(Pictures, table), c.entrySize = sizeof(Entry), c.held = offsetof(Entry, held);
    int games = 0, gamesView = 0, clouds[2]{}, view[2]{}, rights = 0;
    int another = 0;
    Entry table[] = {{true, {&games}}, {false, {&clouds[0], &view[0]}}, {true, {&another, &clouds[1]}}, {true, {nullptr, nullptr, &view[1]}}, {true, {&rights}}};
    g_pictures.row = 5, g_pictures.table = table, g_pictures.entries = 5;
    g_clouds = {}, g_clouds.pictures[0] = &games, g_clouds.frame = 41;
    Renderer renderer;
    auto* const at = reinterpret_cast<std::uint8_t*>(&renderer);
    gs::eyes::Kept left(c, Base()), right(c, Base());
    // A view the way the engine goes about one: it has what was kept in its place in the list, and what is left goes back there.
    void* place[2][3] = {{&gamesView, nullptr, nullptr}, {}};
    const auto draw = [&](gs::eyes::Kept& eye, int index, void* cloud, void* next, void*& hadCloud, void*& had) {
        std::copy_n(place[index], 3, renderer.last), std::fill_n(renderer.next, 3, nullptr);
        eye.Before(at);
        hadCloud = g_clouds.pictures[1], had = renderer.last[2];
        const bool fresh = !g_clouds.pictures[0] && !renderer.last[0];
        g_clouds.pictures[1] = cloud, g_clouds.frame = 42, renderer.next[2] = next;
        eye.After(at);
        std::copy_n(renderer.next, 3, place[index]);
        return fresh;
    };
    void *cloud = nullptr, *had = nullptr;
    Check(draw(left, 0, &clouds[0], &view[0], cloud, had) && !cloud && !had, "an eye's first view has nothing from before");
    Check(draw(right, 1, &rights, &rights, cloud, had) && !cloud && !had, "and nothing of the other eye's");
    Check(g_clouds.pictures[0] == &games && !g_clouds.pictures[1] && g_clouds.frame == 41 && place[0][0] == &gamesView && !place[0][2] && !place[1][2], "the game keeps what it had");
    draw(left, 0, &clouds[1], &view[1], cloud, had);
    Check(cloud == &clouds[0] && had == &view[0], "an eye's next view goes on from its last");
    Check(g_clouds.before == 7 && g_clouds.after == 8 && renderer.before == 7 && renderer.after == 8, "and nothing next to it is touched");
    left.LetGo(3);
    Check(g_given == std::vector<std::pair<int, void*>>{{3, &clouds[1]}, {3, &view[1]}} && g_pictures.row == 5, "the engine has its pictures back on the row they are of");
    Check(draw(left, 0, nullptr, nullptr, cloud, had) && !cloud && !had, "and no view comes back to them");
    table[2].taken = table[3].taken = true;
    draw(left, 0, &clouds[0], &view[1], cloud, had);
    g_clouds.pictures[0] = &games;
    left.LetGo(3);
    Check(g_given.size() == 3 && g_given.back() == std::pair<int, void*>(3, &view[1]), "one that the engine has back already is not given again, which it would not come out of");
    draw(left, 0, &clouds[1], &clouds[1], cloud, had);
    left.LetGo(3);
    Check(g_given.size() == 4 && g_given.back().second == &clouds[1], "nor one that is kept twice");
    draw(right, 1, &rights, &rights, cloud, had);
    right.LetGo(-1);
    Check(g_given.size() == 4 && table[4].taken && draw(right, 1, nullptr, nullptr, cloud, had) && !cloud && !had, "a row that is gone took its pictures with it");

    // The engine makes its pictures anew where they were: no set goes, but none of them is handed out any more.
    table[2].taken = table[4].taken = true;
    draw(left, 0, &clouds[1], &view[0], cloud, had), draw(right, 1, &rights, &rights, cloud, had);
    Check(!left.MadeAnew() && !right.MadeAnew(), "from one frame to the next an eye's pictures stay handed out");
    table[2].taken = false;
    Check(left.MadeAnew() && !right.MadeAnew(), "once they are made anew they are not");
    left.LetGo(-1);
    Check(g_given.size() == 4 && !left.MadeAnew() && draw(left, 0, nullptr, nullptr, cloud, had) && !cloud && !had, "and the eye starts afresh");
}

// Of each kind a set has two pictures, a frame's and the one before's, and one mark for whether it is handed out.
void OnTheGamesOwn() {
    gs::EyesCode c = Found();
    c.clouds = Rva(&g_clouds), c.cloudsFrom = offsetof(EngineClouds, pictures), c.cloudsTo = offsetof(EngineClouds, after), c.givePicture = Rva(&GivePicture);
    c.last = offsetof(Renderer, last), c.next = offsetof(Renderer, next);
    c.table = offsetof(Pictures, table), c.entrySize = sizeof(Entry), c.held = offsetof(Entry, held);
    int kinds[2][2][1]{};
    g_clouds = {}, g_given.clear();
    Renderer renderer;
    auto* const at = reinterpret_cast<std::uint8_t*>(&renderer);
    void* place = nullptr;
    // Two kinds take turns, so that a frame's outlasts it: the last is given back once the next is drawn.
    const auto play = [&](bool sized) {
        Entry table[] = {{false, {kinds[0][0]}}, {false, {kinds[1][0]}}};
        g_pictures.table = table, g_pictures.entries = 2, place = nullptr;
        bool twice = false;
        gs::eyes::Kept left(c, Base());
        const auto frame = [&](int number, bool eye) {
            renderer.last[0] = place, renderer.next[0] = nullptr;
            if (eye && gs::eyes::HasOwnRow(0, sized)) left.Before(at);
            table[number % 2].taken = true, renderer.next[0] = kinds[number % 2][0];
            if (renderer.last[0]) {
                Entry& had = table[renderer.last[0] == kinds[0][0] ? 0 : 1];
                twice |= !had.taken, had.taken = false;
            }
            if (eye && gs::eyes::HasOwnRow(0, sized)) left.After(at);
            place = renderer.next[0];
        };
        for (int k = 0; k < 4; ++k) frame(k, false);
        for (int k = 4; k < 9; ++k) frame(k, true);
        for (int k = 9; k < 13; ++k) frame(k, false);
        return !twice;
    };
    Check(play(false), "an eye on the game's own pictures leaves none for the game to give back twice");
    Check(!gs::eyes::HasOwnRow(0, false) && gs::eyes::HasOwnRow(1, false) && gs::eyes::HasOwnRow(0, true) && gs::eyes::HasOwnRow(1, true), "only the left one, at the game's size, is on them");
}

void MadeAnew() {
    const gs::EyesCode c = Found();
    const auto anew = [&] { g_pictures.all = {{1920, 1080, 1, 0, {0, 0}}}, g_pictures.rows = g_pictures.all.data(), g_pictures.count = 1; };
    anew();
    Check(!gs::eyes::RowsGone(c, Base()), "with none added none are gone");
    for (int time = 0; time < 4; ++time) {
        gs::eyes::RowFor(c, Base(), 2000, 2040, 0), gs::eyes::RowFor(c, Base(), 2000, 2040, 1);
        if (!time) Check(!gs::eyes::RowsGone(c, Base()), "nor while the engine has them");
        anew();
        if (!time) Check(gs::eyes::RowsGone(c, Base()), "it is noticed that the engine made all its pictures anew");
        else gs::eyes::RowsGone(c, Base());
    }
    g_pictures.all.push_back({2000, 2040, 9, 0, {0, 0}}), g_pictures.rows = g_pictures.all.data(), g_pictures.count = 2;
    gs::eyes::DropRows(c, Base(), 0, 0);
    Check(g_pictures.count == 2, "as often as it does, and what is of an eye's size by then is not taken for one of ours");
}

}  // namespace

int main() {
    saber_test::Run("names", [] {
        using gs::eyes::NameForEye;
        const std::string left = NameForEye("TAA_HISTORY_0 1920x1080 0", 0), right = NameForEye("TAA_HISTORY_0 1920x1080 0", 1);
        Check(left != right && left != "TAA_HISTORY_0 1920x1080 0" && right != "TAA_HISTORY_0 1920x1080 0", "each eye's picture of a size has a name that no other has");
        Check(NameForEye("DEPTH 2064x2208 1 NoUAV", 0) != NameForEye("DEPTH 2064x2208 1 NoUAV", 1), "and so has the second of a pair");
        Check(NameForEye("CLOUD_NOISE", 1) == "CLOUD_NOISE" && NameForEye("CLOUD_NOISE NoUAV", 1) == "CLOUD_NOISE NoUAV" && NameForEye("SMALL 3", 0) == "SMALL 3", "one that is not of a set's size keeps its name");
    });
    saber_test::Run("taken", [] { Takes(0); });
    saber_test::Run("taken on the other list", [] { Takes(2); });
    saber_test::Run("another size", AnotherSize);
    saber_test::Run("another queue", OtherQueue);
    saber_test::Run("sets of pictures", Rows);
    saber_test::Run("kept for the next frame", Keeps);
    saber_test::Run("on the game's own", OnTheGamesOwn);
    saber_test::Run("made anew", MadeAnew);
    return saber_test::Summary("gs_eye_pictures");
}
