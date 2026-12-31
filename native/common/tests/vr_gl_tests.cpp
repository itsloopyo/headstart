// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// An OpenGL game's pictures on their way to the headset: drawn by this PC's own OpenGL, on a window nobody sees, and
// read back from the Direct3D 11 textures that HeadStart's app opens.

#include <Windows.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "check.h"
#include "gl.h"
#include "wine.h"
#include "gpu.h"
#include "stereo/gl_bridge.h"
#include "vr/vr_publisher_gl.h"
#include "vr/vr_view.h"
#include "vr_blocks.h"

using namespace uht::vr;
using namespace uht::test;
using uht::stereo::BridgeGl;
using uht::stereo::GlPicture;
using uht::stereo::NoGlPicture;

namespace {

const Px kRed{200, 0, 0}, kBlue{0, 0, 200}, kGreen{0, 220, 0}, kGrey{100, 100, 100}, kNothing{0, 0, 0, 0};
constexpr int kW = 80, kH = 60;

// Every pixel is another, so that nothing can move and look right.
Image Pattern(int w, int h, int blue, int alpha = 255) {
    Image i(w, h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) i.Set(x, y, {x % 256, y % 256, blue, alpha});
    return i;
}

// How many pixels of `got`, from `left` on, are not those of `want`.
int Off(const Image& got, const Image& want, int left = 0) {
    int off = 0;
    for (int y = 0; y < want.h; ++y)
        for (int x = 0; x < want.w; ++x) {
            const Px a = got.At(x + left, y), b = want.At(x, y);
            off += !Same(a, b) || std::abs(a.a - b.a) > 1;
        }
    return off;
}

GlPicture Of(GLuint name, const Image& i) { return {name, i.w, i.h}; }

std::string Refusal(const std::function<void()>& f) {
    try {
        f();
    } catch (const NoGlPicture& e) {
        return e.what();
    }
    return {};
}

// All that a copy could leave changed.
std::vector<GLint> State() {
    std::vector<GLint> state;
    for (const GLenum one : {gl::kReadBinding, gl::kDrawBinding, gl::kActiveTexture, gl::kPixelPackBinding, gl::kProgram, gl::kVertexArrayBinding, static_cast<GLenum>(GL_TEXTURE_BINDING_2D)}) {
        GLint v = 0;
        glGetIntegerv(one, &v);
        state.push_back(v);
    }
    for (const GLenum param : {GL_PACK_ALIGNMENT, GL_PACK_ROW_LENGTH, GL_PACK_SKIP_PIXELS, GL_PACK_SKIP_ROWS}) {
        GLint value = 0;
        glGetIntegerv(param, &value);
        state.push_back(value);
    }
    for (const GLenum four : {GL_VIEWPORT, GL_SCISSOR_BOX, GL_COLOR_WRITEMASK}) {
        GLint v[4]{};
        glGetIntegerv(four, v);
        state.insert(state.end(), std::begin(v), std::end(v));
    }
    for (const GLenum on : {static_cast<GLenum>(GL_SCISSOR_TEST), gl::kFramebufferSrgb, static_cast<GLenum>(GL_BLEND), static_cast<GLenum>(GL_DEPTH_TEST), gl::kRasterizerDiscard})
        state.push_back(glIsEnabled(on));
    return state;
}

void TestPictures(GlContext::Kind kind) {
    std::printf("-- a game's pictures, %s\n", kind == GlContext::Kind::Core ? "core profile" : "compatibility profile");
    const bool readback = UnderWine() && !NoSharedGl().empty();
    const GlContext game(kind);
    BridgeGl bridge;
    CHECK(bridge.Here());
    // On the bridge's own device, which is where the publisher reads them.
    Gpu gpu;
    gpu.device = bridge.Device();
    gpu.device->GetImmediateContext(&gpu.context);
    const Image left = Pattern(kW, kH, 10), right = Pattern(kW, kH, 90), hud = Pattern(200, 100, 40, 128);

    // Everything that could spoil a copy, as a game may have left it.
    GLuint own[2], buffer;
    game.genFramebuffers(2, own);
    game.bindFramebuffer(gl::kReadFramebuffer, own[0]);
    game.bindFramebuffer(gl::kDrawFramebuffer, own[1]);
    glPixelStorei(GL_PACK_ALIGNMENT, 8);
    glPixelStorei(GL_PACK_ROW_LENGTH, 400);
    glPixelStorei(GL_PACK_SKIP_PIXELS, 6);
    glPixelStorei(GL_PACK_SKIP_ROWS, 3);
    glViewport(3, 4, 50, 60);
    glScissor(1, 2, 5, 6);
    glEnable(GL_SCISSOR_TEST);
    glEnable(gl::kFramebufferSrgb);
    glEnable(GL_BLEND);
    glEnable(gl::kRasterizerDiscard);
    glColorMask(GL_FALSE, GL_TRUE, GL_FALSE, GL_FALSE);
    game.genBuffers(1, &buffer);
    const GLuint bound = GlContext::Texture(Image(4, 4));
    game.activeTexture(gl::kTexture0 + 3);
    int size = 64;
    for (const GLint format : {GL_RGBA8, static_cast<int>(gl::kSrgb8Alpha8), static_cast<int>(gl::kRgba16F)}) {
        const Image scoped = Pattern(size, size, 150);
        size += 64;
        // GL's own conversion of what is uploaded has no part in it, so it says what is stored.
        const GLuint l = GlContext::Texture(left, format), r = GlContext::Texture(right, format), h = GlContext::Texture(hud, format), g = GlContext::Texture(scoped, format);
        game.bindBuffer(gl::kPixelPackBuffer, buffer);
        glBindTexture(GL_TEXTURE_2D, bound);
        CHECK(glGetError() == GL_NO_ERROR);
        const std::vector<GLint> before = State();
        const GlPicture eyes[2]{Of(l, left), Of(r, right)};
        const GlPicture glass = Of(g, scoped);
        for (int frame = 0; frame < 3; ++frame) {
            if (frame == 1 && readback) glEnable(0xffffffffu);
            bridge.Carry(eyes, Of(h, hud), &glass);
        }
        CHECK(State() == before);
        CHECK(glGetError() == GL_NO_ERROR);
        // The game may delete them at once.
        for (const GLuint t : {l, r, h, g}) glDeleteTextures(1, &t);
        const Image both = gpu.Read(bridge.Eyes()), screen = gpu.Read(bridge.Screen()), magnified = gpu.Read(bridge.Magnified());
        CHECK(both.w == kW * 2 && both.h == kH && screen.w == 200 && screen.h == 100 && magnified.w == scoped.w && magnified.h == scoped.h);
        const int off[4] = {Off(both, left), Off(both, right, kW), Off(screen, hud), Off(magnified, scoped)};
        CHECK(off[0] == 0 && off[1] == 0 && off[2] == 0 && off[3] == 0);
        if (off[0] + off[1] + off[2] + off[3]) std::printf("format 0x%x: %d, %d, %d and %d pixels are off\n", format, off[0], off[1], off[2], off[3]);
        game.bindBuffer(gl::kPixelPackBuffer, 0);
    }
}

void TestRefused() {
    std::printf("-- what is no picture\n");
    const GlContext game;
    BridgeGl bridge;
    const Image i = Pattern(kW, kH, 10);
    const GLuint good = GlContext::Texture(i);
    GLuint many;
    glGenTextures(1, &many);
    glBindTexture(gl::kTexture2DMultisample, many);
    game.texImage2DMultisample(gl::kTexture2DMultisample, 4, GL_RGBA8, kW, kH, GL_TRUE);
    glBindTexture(gl::kTexture2DMultisample, 0);
    const auto refused = [&](const GlPicture& left, const GlPicture& right, const GlPicture& screen, const GlPicture* magnified = nullptr) {
        const GlPicture eyes[2]{left, right};
        const std::vector<GLint> before = State();
        const std::string why = Refusal([&] { bridge.Carry(eyes, screen, magnified); });
        CHECK(State() == before);
        CHECK(glGetError() == GL_NO_ERROR);
        // The next one is shown all the same.
        const GlPicture right2[2]{Of(good, i), Of(good, i)};
        const GlPicture whole = Of(good, i);
        bridge.Carry(right2, whole, magnified ? &whole : nullptr);
        CHECK(glGetError() == GL_NO_ERROR);
        return why;
    };
    const GlPicture ok = Of(good, i);
    CHECK(refused({0, kW, kH}, ok, ok).starts_with("the left eye's picture (texture 0"));
    CHECK(refused(ok, {good, kW, 0}, ok).find("not of one size") != std::string::npos);
    CHECK(refused(ok, ok, {good, 40000, 5}).starts_with("the screen's picture"));
    CHECK(refused(ok, ok, {good + 500, kW, kH}).find("no 2D colour texture") != std::string::npos);
    CHECK(refused(ok, {many, kW, kH}, ok).starts_with("the right eye's picture"));
    // With one of its size bound, which would be measured in its place.
    glBindTexture(GL_TEXTURE_2D, good);
    CHECK(refused(ok, {many, kW, kH}, ok).find("no 2D colour texture") != std::string::npos);
    glBindTexture(GL_TEXTURE_2D, 0);
    // Deleted after a frame it was in: the left eye's picture is not to pass for it.
    const GLuint gone = GlContext::Texture(i);
    const GlPicture eyes[2]{ok, Of(gone, i)};
    bridge.Carry(eyes, ok);
    glDeleteTextures(1, &gone);
    CHECK(refused(ok, {gone, kW, kH}, ok).starts_with("the right eye's picture"));
    GLuint whole;
    glGenTextures(1, &whole);
    glBindTexture(GL_TEXTURE_2D, whole);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, gl::kRgba8Ui, kW, kH, 0, gl::kRgbaInteger, GL_UNSIGNED_BYTE, nullptr);
    glBindTexture(GL_TEXTURE_2D, 0);
    CHECK(glGetError() == GL_NO_ERROR);
    CHECK(refused(ok, ok, {whole, kW, kH}).ends_with("is of an integer format"));
    CHECK(refused(ok, ok, {good, kW, kH - 1}).ends_with("is 80 x 60"));
    const GlPicture glass{good + 500, kW, kH};
    CHECK(refused(ok, ok, ok, &glass).starts_with("the picture seen through glass"));
}

struct Published {
    CardGpu gpu;
    ViewReader view{NoProcess(2)};
    std::unique_ptr<PublisherGl> publisher = std::make_unique<PublisherGl>(view);
    Shown block;
    std::uint64_t frames = U64(block.at, 32);

    bool Show(const Drawn& d, const GlPictures& p) {
        // The graphics card may be busy with something else.
        for (int i = 0; !publisher->Show(d, p); ++i) {
            if (i == 400) return false;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        CHECK(block.After(frames));
        ++frames;
        return true;
    }
    Image Open(std::size_t at) { return gpu.Open(reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(U64(block.at, at)))); }
};

Drawn World() {
    Drawn d;
    d.id = 42;
    d.hudId = 42;
    for (Fov& f : d.fov) f = {-0.8f, 0.7f, 0.6f, -0.7f};
    return d;
}

void TestPublisher() {
    std::printf("-- the pictures the app gets\n");
    auto game = std::make_unique<GlContext>();
    auto player = std::make_unique<Published>();
    Image left(kW, kH, kRed), right(kW, kH, kBlue), hud(kW, kH, kNothing);
    left.Set(3, 5, kGreen);
    right.Set(3, 5, kGrey);
    hud.Set(9, 7, {200, 100, 0, 255});
    const auto pictures = [&] { return GlPictures{{Of(GlContext::Texture(left), left), Of(GlContext::Texture(right), right)}, Of(GlContext::Texture(hud), hud)}; };

    CHECK(player->Show(World(), pictures()));
    CHECK(U32(player->block.at, 4) == 3 && U64(player->block.at, 48) == 42 && U64(player->block.at, 40) == 42);
    Image both = player->Open(24);
    CHECK(both.w == kW * 2 && both.h == kH && Same(both.At(3, 5), kGreen) && Same(both.At(3, kH - 6), kRed) && Same(both.At(kW + 3, 5), kGrey) && Same(both.At(kW, 5), kBlue));
    CHECK(Same(player->Open(88).At(9, 7), {200, 100, 0}) && player->Open(88).At(9, 7).a == 255 && player->Open(88).At(9, 6).a == 0);

    // What is seen through glass goes out with its own frame and no other: green over blue, as the eyes have it.
    Drawn through = World();
    for (Glass& glass : through.glass) glass = GlassAt({}, {0, 0, -1}, {1, 0, 0}, {0, 1, 0});
    Image scene(64, 64, kBlue);
    for (int y = 0; y < 32; ++y)
        for (int x = 0; x < 64; ++x) scene.Set(x, y, kGreen);
    GlPictures scoped = pictures();
    scoped.magnified = Of(GlContext::Texture(scene), scene);
    CHECK(player->Show(through, scoped));
    both = player->Open(24);
    // The lens' middle, where the edges are -0.8 and 0.7 across and 0.6 and -0.7 down.
    const Edges lens = EdgesOf(-0.8f, 0.7f, 0.6f, -0.7f);
    const int cx = static_cast<int>(-lens.left / (lens.right - lens.left) * kW), cy = static_cast<int>(lens.up / (lens.up - lens.down) * kH);
    for (const int from : {0, kW}) CHECK(Same(both.At(from + cx + 4, cy - 5), kGreen, 3) && Same(both.At(from + cx + 4, cy + 5), kBlue, 3));
    CHECK(player->Show(through, pictures()));
    both = player->Open(24);
    CHECK(Same(both.At(cx + 4, cy - 5), kRed) && Same(both.At(kW + cx + 4, cy + 5), kBlue));

    // A menu, whose alpha says nothing.
    CHECK(player->Show({}, pictures()));
    CHECK(U64(player->block.at, 48) == 0);
    both = player->Open(24);
    CHECK(both.w == kW * 2 && Same(both.At(9, 7), {200, 100, 0}) && Same(both.At(kW + 9, 7), {200, 100, 0}) && both.At(9, 6).a == 255);

    // Another size, smaller and larger, with the names OpenGL gives out again.
    for (const int size : {40, 300}) {
        left = Pattern(size, size + 6, 20);
        right = Pattern(size, size + 6, 70);
        CHECK(player->Show(World(), pictures()));
        both = player->Open(24);
        CHECK(both.w == size * 2 && both.h == size + 6 && Off(both, left) == 0 && Off(both, right, size) == 0);
    }

    // Many in a row: some are left out while all are on their way, and none waits for another.
    const GlPictures same = pictures();
    int taken = 0;
    for (int i = 0; i < 200; ++i) taken += player->publisher->Show(World(), same);
    CHECK(taken > 0);
    CHECK(glGetError() == GL_NO_ERROR);

    // The game makes its context anew, as for another display mode.
    game.reset();
    CHECK(!player->publisher->Here());
    game = std::make_unique<GlContext>();
    // It has framebuffers by the names ours had.
    GLuint own[8];
    game->genFramebuffers(8, own);
    for (const GLuint f : own) game->bindFramebuffer(gl::kFramebuffer, f);
    game->bindFramebuffer(gl::kFramebuffer, 0);
    CHECK(!player->publisher->Here() && glGetError() == GL_NO_ERROR);
    player->publisher.reset();
    CHECK(U32(player->block.at, 4) == 1 && U64(player->block.at, 24) == 0);
    player->publisher = std::make_unique<PublisherGl>(player->view);
    player->frames = U64(player->block.at, 32);
    CHECK(player->Show(World(), pictures()));
    CHECK(Off(player->Open(24), left) == 0);
    player.reset();
    CHECK(glGetError() == GL_NO_ERROR);

    // VR is turned off and on again.
    const GlPictures fresh = pictures();
    for (int i = 0; i < 20; ++i) {
        BridgeGl bridge;
        bridge.Carry(fresh.eyes, fresh.screen);
    }
    CHECK(glGetError() == GL_NO_ERROR);
}

// Windows' own OpenGL, which a PC without a graphics driver has.
void TestOldOpenGl() {
    std::printf("-- an OpenGL that cannot share\n");
    const auto why = [] {
        try {
            BridgeGl bridge;
        } catch (const std::runtime_error& e) {
            return std::string(e.what());
        }
        return std::string();
    };
    CHECK(Refusal([] { BridgeGl bridge; }) == "no OpenGL context is current on this thread");
    CHECK(NoSharedGl(GlContext::Kind::Generic).find("OpenGL 1.1.0") != std::string::npos);
    const GlContext generic(GlContext::Kind::Generic, GlContext::Use::Probe);
    CHECK(why() == "the game draws with OpenGL 1.1.0, and VR needs 3.0 or later");
}

}  // namespace

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    LoadLibraryW(L"opengl32.dll");
    if (!UnderWine()) Run("TestOldOpenGl", TestOldOpenGl);
    if (const std::string why = UnderWine() ? std::string() : NoSharedGl(); !why.empty()) {
        std::printf("skipped the pictures: this PC's OpenGL (%s) shares nothing with Direct3D 11\n", why.c_str());
        const int failed = Tally();
        return failed ? failed : kSkipped;
    }
    Run("TestPictures", [] { TestPictures(GlContext::Kind::Card); });
    Run("TestPictures (core)", [] { TestPictures(GlContext::Kind::Core); });
    Run("TestRefused", TestRefused);
    if (!GetModuleHandleW(L"wined3d.dll") || !SkippedUnderWine("WineD3D has no Direct3D 11 fences")) Run("TestPublisher", TestPublisher);
    return Tally();
}
