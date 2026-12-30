// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "cry_eye_sites.h"

#include <cstring>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace uht::cry::eye_sites {
namespace {

int Digit(char c) { return c >= '0' && c <= '9' ? c - '0' : c - 'A' + 10; }

[[noreturn]] void Fail(const std::string& why) { throw std::runtime_error(why); }

// What the four bytes at `at`, the last of an instruction but for `after` more, name.
std::uintptr_t Named(const Module& m, std::uintptr_t at, int after = 0) {
    const std::uint8_t* p = At(m.code, at, 4);
    if (!p) Fail("a place in the renderer's code cannot be read");
    return at + 4 + static_cast<std::uintptr_t>(after) + static_cast<std::intptr_t>(I32(p));
}

std::uintptr_t Entry(const Module& m, std::uintptr_t vtable, std::uint32_t slot) {
    std::uintptr_t to = 0;
    if (!m.mem.Read(vtable + slot, &to, sizeof to)) Fail("a function table of the engine cannot be read");
    return to;
}

std::uint32_t SlotOf(const Module& m, std::uintptr_t vtable, std::uintptr_t function, const char* what) {
    const std::vector<std::uintptr_t> all = VtableEntries(m.mem, m.module, vtable);
    std::optional<std::uint32_t> slot;
    for (std::size_t i = 0; i < all.size(); ++i) {
        if (all[i] != function) continue;
        if (slot) Fail(std::string("the renderer has more than one ") + what);
        slot = static_cast<std::uint32_t>(i * 8);
    }
    if (!slot) Fail(std::string("the renderer has no ") + what);
    return *slot;
}

std::uintptr_t Vtable(const Module& m, const char* name) {
    std::string why;
    const std::uintptr_t at = RttiVtable(m.mem, m.module, name, why);
    if (!at) Fail(std::string("the engine's ") + name + " was not found: " + why);
    return at;
}

}  // namespace

std::uintptr_t Only(const Module& m, const char* shape, const char* what) {
    std::vector<int> bytes;
    for (const char* c = shape; *c; ++c) {
        if (*c == ' ') continue;
        if (*c == '?') bytes.push_back(-1);
        else bytes.push_back(Digit(c[0]) * 16 + Digit(c[1])), ++c;
    }
    // Looked for by the first byte that is not among the commonest of x64 code, or the search takes most of a second.
    constexpr std::string_view kCommon("\x00\x0F\x24\x41\x44\x48\x4C\x89\x8B\xE8\xFF", 11);
    std::size_t rare = 0;
    for (std::size_t i = 0; i < bytes.size(); ++i)
        if (bytes[i] >= 0 && kCommon.find(static_cast<char>(bytes[i])) == std::string_view::npos) {
            rare = i;
            break;
        }
    std::uintptr_t found = 0;
    for (const Code& code : m.code) {
        const std::uint8_t* const begin = code.bytes.data();
        const std::uint8_t* const end = begin + (code.range.end - code.range.begin);
        for (const std::uint8_t* at = begin; static_cast<std::size_t>(end - at) >= bytes.size(); ++at) {
            at = static_cast<const std::uint8_t*>(std::memchr(at + rare, bytes[rare], static_cast<std::size_t>(end - at) - bytes.size() + 1));
            if (!at) break;
            at -= rare;
            std::size_t i = 0;
            while (i < bytes.size() && (bytes[i] < 0 || at[i] == bytes[i])) ++i;
            if (i < bytes.size()) continue;
            if (found) Fail(std::string("more than one place looks like ") + what);
            found = code.range.begin + static_cast<std::uintptr_t>(at - begin);
        }
    }
    if (!found) Fail(std::string("nothing in the game looks like ") + what);
    return found;
}

Sites Find(const Module& m) {
    Sites s;
    // The system makes a pass and hands it to the 3D engine with this name: call; lea r8, [name]; mov rdx, rax; mov rcx, rdi;
    // call rbx, with rbx from the engine's table at +0x18. It does so twice, for two engines.
    constexpr std::uint32_t kDrawWorldSlot = 0x18;
    // The linker fills the space between strings with 0xFB, so what is before it says nothing.
    using namespace std::string_view_literals;
    const std::vector<std::vector<std::uintptr_t>> names = cry::Find(m.mem, m.module.readonly, {"CSystem::Render\0"sv});
    for (const std::uintptr_t name : names[0])
        for (const std::uintptr_t lea : LeasOf(m.code, name)) {
            const std::uint8_t* p = At(m.code, lea - 5, 20);
            constexpr std::uint8_t kAfter[] = {0x48, 0x8B, 0xD0, 0x48, 0x8B, 0xCF, 0xFF, 0xD3};
            if (!p || p[0] != 0xE8 || std::memcmp(p + 12, kAfter, sizeof kAfter)) Fail("the system does not draw the world the way that is known");
            const std::uintptr_t makes = Named(m, lea - 4);
            if (s.makePass && s.makePass != makes) Fail("the system makes its passes in two ways");
            s.makePass = makes;
        }
    if (!s.makePass) Fail("nothing draws the world by its name");
    // A pass's flags at +0x4, its camera at +0x18 and its view at +0x20.
    if (const std::uintptr_t at = Only(m, "89 73 04 45 33 C0 48 8B CB E8", "where a pass is given its flags"); at < s.makePass || at - s.makePass > 0x100) Fail("a pass is not given its flags where it is made");
    Only(m, "48 89 47 18 33 C0 88 47 03 66 89 47 2B", "where a pass is given its camera");
    Only(m, "48 8D 4F 20 E8 ? ? ? ? 48 8B 57 20 4C 8B C6 48 8B CF", "where a pass is given its view");
    // A view has several cameras in a row, each of 0x310 bytes.
    Only(m, "48 69 C8 10 03 00 00 48 81 C1 E8 8E 00 00", "how large a camera is");
    const std::uintptr_t engine = Vtable(m, "C3DEngine");
    s.drawWorld = Entry(m, engine, kDrawWorldSlot);

    // Whether a part of the world is handed to the threads that cull it by what stands before it, or drawn at once: the engine's
    // own answer at +0x968, for a pass that is of none of the three kinds at +0x1, +0x2D and +0x2.
    Only(m, "FF 90 68 09 00 00 84 C0 74 ? 41 80 7E 01 00 75 ? 41 80 7E 2D 00 75 ? 41 80 7E 02 00 75 ? 40 B6 01", "where the world's parts are handed on to be culled");
    s.culls = Entry(m, engine, 0x968);
    // The scene's drawing asks once more, and what it calls for a yes waits for the jobs that draw characters.
    const std::uintptr_t asks = Only(m, "49 8B 06 49 8B CE FF 90 68 09 00 00 84 C0 74 0B 45 33 C0 48 8B D6 E8", "where the scene's drawing waits for its jobs");
    s.askedToWait = asks + 12;
    const std::uintptr_t collects = Named(m, asks + 23), passes = Only(m, "41 8A D7 49 8D 8E 90 06 00 00 E8", "what the scene's drawing waits by");
    const std::uintptr_t waits = Only(m, "48 8B 0D ? ? ? ? 41 B0 01 48 8B 15 ? ? ? ? 48 8B 01 84 DB 75 09 48 81 C2 C0 0A 00 00 EB 07 48 81 C2 C8 0A 00 00 FF 50 18", "the wait for the jobs that draw characters");
    if (passes < collects || passes - collects > 0x100 || waits < Named(m, passes + 11) || waits - Named(m, passes + 11) > 0x40) Fail("the scene's drawing does not wait for its jobs the way that is known");
    Only(m, "48 8D 83 C0 0A 00 00 48 89 84 24 C8 00 00 00 48 8D 94 24 C8 00 00 00 48 8B 00", "where a job that draws a character is started");
    s.jobs = Named(m, waits + 3);
    s.objects = Named(m, waits + 13);
    // What was drawn keeps the number at the pass's +0xC, at +0 or +4 of its own data, and is left out of a pass of the same number.
    Only(m, "8B 56 0C 4C 8D 66 01 45 33 D2 44 38 56 02 74 ? 89 57 08 EB ? 45 38 14 24 B9 04 00 00 00 49 0F 46 CA 8B 04 39 89 14 39 3B C2 0F 84",
         "how a thing is drawn once in a pass");

    // cmp [view+0x8D78], 0 at its start: the view's output. Without one it is given the screen's.
    s.drawView = Only(m, "48 89 5C 24 18 55 56 57 41 56 41 57 48 83 EC 40 48 83 BA 78 8D 00 00 00", "the drawing of a view");
    const std::uintptr_t gives = Only(m, "E8 ? ? ? ? 48 8D 4C 24 30 48 8D 90 98 00 00 00 E8 ? ? ? ? 48 8D 54 24 30 48 8B CE E8 ? ? ? ? 48 8B CE E8",
                                      "how a view is given the screen");
    if (gives < s.drawView || gives - s.drawView > 0x80) Fail("a view is not given the screen where it is drawn");
    s.copyShared = Named(m, gives + 18);
    s.giveOutput = Named(m, gives + 31);
    // The screen that call answers with: renderer + 0x2E50, or + 0x2E70 where that is null.
    s.screenOf = Only(m, "48 8B 81 50 2E 00 00 48 85 C0 74 01 C3 48 8B 81 70 2E 00 00 C3", "how the renderer answers for its screen");
    if (Named(m, gives + 1) != s.screenOf)
        Fail("a view is given another screen than the renderer's");
    s.renderer = Named(m, Only(m, "48 8B 0D ? ? ? ? 48 8B 01 FF 90 48 0A 00 00 84 C0 74 08 48 8B CF E8", "where a view's drawing asks the renderer") + 3);
    // mov rbx, [view+0x8D60]: its pipeline.
    Only(m, "48 8B 9E 60 8D 00 00 4C 8B 15", "where a view's drawing takes its pipeline");

    s.lookAtOutput = Only(m, "48 8B C4 48 89 58 08 48 89 68 10 48 89 70 18 48 89 78 20 41 56 48 83 EC 40 48 8B A9 78 8D 00 00", "how a view is sized by its output");
    if (Only(m, "0F 10 55 74 44 8B 45 7C", "where an output's edges are read") - s.lookAtOutput > 0x40) Fail("a view's size does not come from its output's edges");
    const std::uintptr_t sizes = Only(m, "44 8B C3 8B D7 49 8B CE E8 ? ? ? ? 48 8D 54 24 20 48 C7 44 24 20 00 00 00 00 49 8B CE 89 7C 24 28 89 5C 24 2C C7 44 24 30 00 00 00 00 C7 44 24 34 00 00 80 3F E8",
                                      "where a view takes its output's size");
    s.sizeView = Named(m, sizes + 9);
    s.viewport = Named(m, sizes + 55);

    // The output's screen, at +0x38, may draw smaller than it is, and ours has none: the byte at its +0x88 says so and the shares are at +0x80.
    Only(m, "80 BD 88 00 00 00 00 74 ? 66 41 0F 6E C0 0F 5B C0 F3 0F 59 85 80 00 00 00 E8 ? ? ? ? F3 0F 2C F8 66 0F 6E C6 0F 5B C0 F3 0F 59 85 84 00 00 00",
         "how much smaller a view is drawn than its screen");
    // The renderer adds the camera's +0x80, +0x7C, +0x74 and +0x78 to the four edges of the projection (cry_eye_lens.h).
    Only(m, "F3 0F 58 A3 80 00 00 00 F3 0F 58 5B 7C 0F 28 D1 0F 57 0D ? ? ? ? F3 0F 58 4B 74 F3 0F 58 53 78", "how a camera's lens is moved to the side");

    // inc [renderer+0x24C].
    s.step = Only(m, "48 89 5C 24 08 57 48 83 EC 20 FF 81 4C 02 00 00", "the renderer's step to the next frame");
    // mov edx, [pass+0xC]; lea rcx, [engine+?]; call: it goes on whenever that number is another than its own +0x70.
    s.keepDrawn = Named(m, Only(m, "41 8B 56 0C 48 8D 8E ? ? ? ? E8 ? ? ? ? 49 8B D6 48 8B CE E8", "where the 3D engine lets go of old draw data") + 12);
    const std::uint8_t* const goes = At(m.code, s.keepDrawn + 34, 3);
    if (!goes || std::memcmp(goes, "\x39\x51\x70", 3)) Fail("the 3D engine does not let go of old draw data by the number of a frame");
    s.askScreen = Named(m, Only(m, "48 8B CB E8 ? ? ? ? 48 8B 53 20 48 8B CB E8 ? ? ? ? B9 70 04 00 00", "the stage that asks for the screen") + 16);
    // mov rax, [stage+0x8]; mov rcx, [pipeline+0x1978]: a stage's pipeline and that one's view.
    if (Only(m, "49 8B 47 08 48 8B 88 78 19 00 00 48 85 C9 74", "where that stage takes its view") - s.askScreen > 0x400) Fail("the stage that asks for the screen has another view");
    s.makeEffects = Only(m, "48 89 5C 24 08 57 48 83 EC 20 48 8B F9 48 8B 0D ? ? ? ? 48 8B 81 90 02 00 00 48 8D 5F 38 48 89 47 30 48 89 58 10 48 8B 57 30 48 8B 47 08 48 89 42 18",
                         "how a pipeline adds its post effects");
    s.effectsOwner = Named(m, s.makeEffects + 16);
    // The first effect that is added: lea rbx, [manager+0x68], the list it is put in; mov [rsp+0x30], rax.
    const std::uint8_t* const adds = At(m.code, Named(m, s.makeEffects + 78) + 40, 9);
    if (!adds || std::memcmp(adds, "\x48\x8D\x5F\x68\x48\x89\x44\x24\x30", 9)) Fail("the list of post effects is not where it is known to be");
    // mov ecx, [owner+0x29C0]; cmp [done], ecx; je; mov [done], ecx.
    const std::uintptr_t light = Only(m, "8B 88 C0 29 00 00 39 0D ? ? ? ? 0F 84 ? ? ? ? 89 0D ? ? ? ? 48 8B 4F 28", "where the bounced light is worked out once a frame");
    const std::uintptr_t size = Only(m,
                                     "39 0D ? ? ? ? 8B FA 8B D9 75 13 39 15 ? ? ? ? 75 0B 48 8B 5C 24 30 48 83 C4 20 5F C3 80 3D ? ? ? ? 00 0F 85 ? ? ? ? 3B FB 89 1D ? ? ? ? 8B C7 89 3D ? ? ? ? "
                                     "0F 4D C3 0F AF DF 89 05 ? ? ? ? 89 1D ? ? ? ?",
                                     "where the engine keeps how large the world is drawn");
    s.drawnWidth = Named(m, size + 2);
    s.drawnHeight = Named(m, size + 14);
    if (Named(m, size + 48) != s.drawnWidth || Named(m, size + 56) != s.drawnHeight) Fail("how large the world is drawn is not kept where it is compared");
    const struct { const char* shape; std::uintptr_t across, down; } reads[] = {
        {"8B 3D ? ? ? ? 41 BB 01 00 00 00 44 8B 81 C4 16 00 00 41 8B C7 44 8B 91 CC 16 00 00 99 44 8B 25 ? ? ? ?", 2, 33},
        {"8B 3D ? ? ? ? 44 8B 35 ? ? ? ? 4A 8B 1C E0 41 BC 18 00 00 00 41 8B 04 1C 39 05", 2, 9},
        {"8B 3D ? ? ? ? 8B 35 ? ? ? ? ? ? ? C8 41 8B C6 8B 04 18 39 05", 2, 8}};
    for (std::size_t i = 0; i < s.lightReads.size(); ++i) {
        const std::uintptr_t at = Only(m, reads[i].shape, "where the bounced light takes how large the world is drawn");
        s.lightReads[i] = {at + reads[i].across, at + reads[i].down};
        if (Named(m, s.lightReads[i][0]) != s.drawnWidth || Named(m, s.lightReads[i][1]) != s.drawnHeight) Fail("the bounced light goes by another size than the world's");
    }
    s.lightDone = Named(m, light + 8);
    if (Named(m, light + 20) != s.lightDone) Fail("the frame of the bounced light is not kept where it is read");

    // The world's last camera, at 3D engine + 0x850, is copied and then given the pass's.
    const std::uintptr_t last = Only(m, "4C 8D A6 50 08 00 00 49 8B D4 48 8D 8D 70 02 00 00 E8 ? ? ? ? 48 8D 54 24 60 49 8B CC E8 ? ? ? ?", "where the world's last camera is kept");
    s.copyCamera = Named(m, last + 18);
    s.assignCamera = Named(m, last + 31);

    // The view's list of what fog there is on a thing: at +0x8BD0, with how many it was given at +0x8C28.
    s.addFog = Entry(m, Vtable(m, "CRenderView"), 0x148);
    const std::uint8_t* const kept = At(m.code, s.addFog + 0x25, 8);
    if (!kept || std::memcmp(kept, "\xF0\x0F\xC1\x81\x28\x8C\x00\x00", 8)) Fail("a view does not keep the fog on things the way that is known");
    s.fogOf = Only(m, "48 83 EC 28 4D 8B C8 66 85 D2 0F 84 ? ? ? ? 0F B7 D2 48 81 C1 D0 8B 00 00 FF CA E8", "where the fog on a thing is read");

    s.makeTexture = Only(m, "48 8B C4 48 89 58 08 48 89 68 10 48 89 70 18 57 41 56 41 57 48 83 EC 40 40 8A BC 24 90 00 00 00", "what makes a texture to draw into");
    // mov rdx, [texture+0x80]; mov rax, [rdx+0x8]; mov rax, [rax+0x70]: the Direct3D picture.
    Only(m, "48 8B 90 80 00 00 00 48 8B 42 08 48 8B 40 70", "where a texture has its Direct3D picture");
    s.makeOutput = Only(m, "48 89 5C 24 08 48 89 74 24 10 48 89 7C 24 18 4C 89 74 24 20 41 57 48 83 EC 40 48 8B F9 49 8B F1 B9 E0 02 00 00", "what makes an output");

    const std::uintptr_t table = Vtable(m, "CD3D9Renderer");
    s.newPipeline = SlotOf(m, table, Only(m, "4C 8B DC 53 48 83 EC 40 C7 02 FF FF FF FF", "what makes a pipeline"), "way to make a pipeline");
    // The kind of the game's own pipeline, 1, and its flags.
    Only(m, "C7 44 24 38 01 00 00 00 C7 44 24 3C A5 03 03 00 4C 8D 44 24 38", "how the game's own pipeline is made");
    s.sizePipeline = SlotOf(m, table, Only(m, "48 89 5C 24 08 48 89 74 24 10 57 48 83 EC 30 41 8B F9 41 8B F0 48 8B D9", "what sizes a pipeline"), "way to size a pipeline");
    s.resize = Only(m, "48 89 5C 24 10 48 89 6C 24 18 56 57 41 54 41 56 41 57 48 83 EC 20 4C 8B B1 58 01 00 00", "what sizes a pipeline's stages");
    // It sizes what comes after the upscaler by the screen's +0x8C and +0x90.
    if (Named(m, Only(m, "E8 ? ? ? ? 48 8B 16 48 8B CE 44 8B 80 90 00 00 00 4C 8B 4A 10 8B 90 8C 00 00 00 41 FF D1", "where the stages after the upscaler take the screen's size") + 1) != s.screenOf)
        Fail("the stages after the upscaler do not go by the screen");
    s.upscales = Only(m, "48 89 5C 24 10 48 89 74 24 18 48 89 7C 24 20 41 56 48 83 EC 30 B8 00 00 80 3F", "what sizes an upscaler");
    s.beginPipeline = Only(m, "48 89 5C 24 10 48 89 74 24 18 55 57 41 56 48 8B EC 48 83 EC 70 48 8D 99 ? ? ? ? 0F 29 74 24 60 48 8B F1 4D 8B F0", "what a frame begins with");
    // It has the pipeline take the settings that changed, by its table's +0x10, into its own at +0x1488. The snow, at +0x3AC of them, it puts at 0 itself.
    const std::uintptr_t takes = Only(m, "48 8B 08 48 8B 51 10 48 8B C8 FF D2 48 8B D3 48 8D BB 88 14 00 00 48 8B CE E8", "where a pipeline takes the settings that changed");
    const std::uintptr_t snow = Only(m, "8B 87 AC 03 00 00 85 C0 7F 02 33 C0 48 8B CF 89 87 AC 03 00 00", "where a frame begins without snow");
    if (takes < s.beginPipeline || snow < takes || snow - s.beginPipeline > 0x180) Fail("a pipeline does not take its settings where a frame begins");
    s.pipelineOf = SlotOf(m, table, Only(m, "48 89 5C 24 08 57 48 83 EC 20 83 3A FF 48 8B FA 48 8B D9", "what answers for a pipeline"), "way to ask for a pipeline");
    return s;
}

MovieSites FindMovies(const Module& m) {
    MovieSites s;
    s.draw = Only(m, "48 89 5C 24 10 48 89 6C 24 18 48 89 74 24 20 57 48 83 EC 40 48 8B B9 F0 00 00 00 48 8B D9 48 8B CF 8B EA E8", "the drawing of a Flash movie");
    // mov rax, [player+0xE8]; mov rax, [rax]; ret.
    const std::uint8_t* const path = At(m.code, Entry(m, Vtable(m, "CFlashPlayer"), MovieSites::kPathSlot), 11);
    if (!path || std::memcmp(path, "\x48\x8B\x81\xE8\x00\x00\x00\x48\x8B\x00\xC3", 11)) Fail("a Flash movie does not say what file it is of");
    // lea rsi, [playback+0x418], and further on cmp [rsi], 0; jne: the screen is taken only where there is no output yet.
    s.begin = Entry(m, Vtable(m, "CScaleformPlayback"), 0x28);
    const std::uint8_t* const begins = At(m.code, s.begin, 0x80);
    if (!begins || std::memcmp(begins + 0x28, "\x48\x8D\xB1\x18\x04\x00\x00", 7) || std::memcmp(begins + 0x79, "\x4C\x39\x36\x75", 4))
        Fail("a Flash movie does not take its output the way that is known");
    return s;
}

std::vector<std::string> Describe(const Sites& s, std::uintptr_t base) {
    const std::pair<const char*, std::uintptr_t> all[] = {
        {"drawWorld", s.drawWorld}, {"makePass", s.makePass}, {"renderer", s.renderer}, {"giveOutput", s.giveOutput}, {"copyShared", s.copyShared},
        {"lookAtOutput", s.lookAtOutput}, {"sizeView", s.sizeView}, {"viewport", s.viewport}, {"drawView", s.drawView}, {"step", s.step},
        {"keepDrawn", s.keepDrawn}, {"askScreen", s.askScreen}, {"makeEffects", s.makeEffects}, {"effectsOwner", s.effectsOwner}, {"culls", s.culls}, {"askedToWait", s.askedToWait}, {"jobs", s.jobs}, {"objects", s.objects}, {"addFog", s.addFog}, {"fogOf", s.fogOf}, {"screenOf", s.screenOf}, {"resize", s.resize}, {"upscales", s.upscales}, {"beginPipeline", s.beginPipeline}, {"lightDone", s.lightDone}, {"drawnWidth", s.drawnWidth}, {"drawnHeight", s.drawnHeight},
        {"copyCamera", s.copyCamera}, {"assignCamera", s.assignCamera}, {"makeTexture", s.makeTexture}, {"makeOutput", s.makeOutput}};
    std::vector<std::string> lines;
    for (const auto& [name, at] : all) lines.push_back(std::string("two eyes: ") + name + " at RVA " + Hex(at - base));
    lines.push_back("two eyes: the renderer's slots " + Hex(s.newPipeline) + ", " + Hex(s.sizePipeline) + ", " + Hex(s.pipelineOf));
    return lines;
}

}  // namespace uht::cry::eye_sites
