// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "ue3_stereo.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#ifdef UHT_DEV_INPUT
#include <filesystem>
#endif
#include <stdexcept>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "aim_marker_overlay.h"
#include "d3d9_reset.h"
#ifdef UHT_DEV_INPUT
#include "dev_frame9.h"
#endif
#include "paths.h"
#include "stereo/d3d9_check.h"
#include "stereo/stereo_d3d9.h"
#include "stereo/stereo_settings.h"
#include "stereo/view_quad_d3d9.h"

namespace uht::ue3 {
namespace {

namespace log = ::cameraunlock::logging;
using cameraunlock::memory::Memory;
using Microsoft::WRL::ComPtr;

constexpr std::size_t kPtr = sizeof(std::uintptr_t);
// How far into an FSceneViewFamily, a texture's resource, and what that points to, something is looked for.
constexpr std::size_t kFamilySpan = 0x40, kResourceSpan = 0x200;
constexpr std::size_t kMostClassSize = 0x400;
// The engine's renderer has the picture within a few frames of its making.
constexpr int kMostWaited = 1200, kMostMissed = 300;
// In coming_, the slots of the headset's come after the presenter's.
constexpr int kDepthSlots = stereo::FramePlans::kSlots;
constexpr int kFewUnbegun = 3;
constexpr int kMostLostViews = 60, kMostUndrawn = 60, kMostUnseen = 120;

Stereo* g_stereo = nullptr;
// FRenderTarget's own, which takes nothing but the object.
using SurfaceFn = const void*(__fastcall*)(void*);
SurfaceFn g_windowSurface = nullptr;
// The canvas and the frame.
using FrameDrawFn = void(__cdecl*)(void*, std::uintptr_t);
FrameDrawFn g_frameDraw = nullptr;

HMODULE Self() {
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(&g_stereo), &self);
    return self;
}

template <class T>
T& At(std::uintptr_t object, std::int32_t offset) {
    return *reinterpret_cast<T*>(object + static_cast<std::uintptr_t>(offset));
}

// Of a player's part of the screen. The engine cuts off what is left of a pixel.
float Share(int pixels, int of) { return (static_cast<float>(pixels) + 0.25f) / static_cast<float>(of); }

std::int32_t Require(const Reflection& refl, std::uintptr_t type, const char* name, const char* kind) {
    const auto p = refl.FindProperty(type, name);
    if (!p) throw std::runtime_error(refl.Name(type) + " has no " + name);
    if (kind && p->type != kind) throw std::runtime_error(refl.Name(type) + "'s " + name + " is a " + p->type);
    return p->offset;
}

}  // namespace

Stereo::Stereo(const Reflection& refl, const cameraunlock::memory::ModuleMap& module, std::uintptr_t engine, double screenAt, bool eyeByEye, Call call,
               ScaleOf scaleOf, AimOf aimOf, Game game)
    : refl_(refl), module_(module), engine_(engine), screenAt_(screenAt), eyeByEye_(eyeByEye), call_(std::move(call)), scaleOf_(std::move(scaleOf)),
      aimOf_(std::move(aimOf)), game_(std::move(game)),
      presenter_(stereo::SettingsFile(paths::ForModule(Self())), {false, false}, &view::PresentOurOwn) {
    if (g_stereo) throw std::logic_error("a second Stereo");
    if (!engine_) throw std::runtime_error("no Engine object is loaded");
    playersAt_ = Require(refl_, refl_.Class(engine_), "GamePlayers", "ArrayProperty");
    flagsAt_ = Require(refl_, refl_.Class(engine_), "ObjectFlags", nullptr);
    if (!(At<std::uint64_t>(engine_, flagsAt_) & kRootSet)) throw std::runtime_error("the engine's object is not marked as one to keep where its flags are said to be");
    for (std::int32_t i = 0; i < refl_.ObjectCount(); ++i) {
        const std::uintptr_t o = refl_.Object(i);
        if (!o) continue;
        const std::string name = refl_.Name(o);
        if (name == "TextureRenderTarget2D" && refl_.ClassName(o) == "Class") targetClass_ = o;
        else if (name == "Default__TextureRenderTarget2D") targetMaker_ = o;
        if (targetClass_ && targetMaker_) break;
    }
    if (!targetClass_ || !targetMaker_) throw std::runtime_error("TextureRenderTarget2D is not loaded");
    std::string why;
    create_ = refl_.FindCallable(targetClass_, "Create", why);
    if (!create_) throw std::runtime_error(why);
    resourceAt_ = Require(refl_, targetClass_, "Resource", nullptr);
    pace_.Of(SmoothedRates(refl_, engine_));
    g_stereo = this;
}

void Stereo::Refuse(const std::string& why) {
    log::Line("3d: %s", why.c_str());
    presenter_.Fail("3D: " + why);
    headset_.CannotBe(why);
    split_.Unwatch();
}

bool Stereo::OnePlayer(std::uintptr_t player) const {
    const std::uintptr_t players = At<std::uintptr_t>(engine_, playersAt_);
    return At<std::int32_t>(engine_, playersAt_ + static_cast<std::int32_t>(kPtr)) == 1 && refl_.Mem().Ptr(players) == player;
}

void Stereo::KeepAlive(std::uintptr_t object) const { At<std::uint64_t>(object, flagsAt_) |= kRootSet; }

void Stereo::Make(Extent eye, int glass) {
    if (picture_) At<std::uint64_t>(picture_->object, flagsAt_) &= ~kRootSet;
    picture_.reset();
    split_.Unwatch();
    std::vector<std::uint8_t> params(static_cast<std::size_t>(refl_.PropertiesSize(create_)) + 64);
    const auto at = [&](const char* name) {
        const std::int32_t offset = Require(refl_, create_, name, nullptr);
        if (offset < 0 || static_cast<std::size_t>(offset) + 8 > params.size()) throw std::runtime_error(std::string("Create's ") + name + " lies outside its parameters");
        return params.data() + offset;
    };
    const auto format = refl_.FindProperty(create_, "InFormat");
    std::string why;
    const auto argb = format ? refl_.EnumValue(*format, "PF_A8R8G8B8", why) : std::nullopt;
    if (!argb) throw std::runtime_error("Create's format cannot be said: " + why);
    const Extent whole = ue3glass::PictureFor(eye, glass);
    const std::int32_t w = whole.width, h = whole.height;
    std::memcpy(at("InSizeX"), &w, 4);
    std::memcpy(at("InSizeY"), &h, 4);
    *at("InFormat") = *argb;
    call_(targetMaker_, create_, params.data());
    Picture p;
    std::memcpy(&p.object, at("ReturnValue"), kPtr);
    if (!p.object) throw std::runtime_error("the engine makes no render target for the two eyes");
    KeepAlive(p.object);
    p.size = eye;
    p.glass = glass;
    p.made = {At<std::int32_t>(p.object, Require(refl_, targetClass_, "SizeX", nullptr)), At<std::int32_t>(p.object, Require(refl_, targetClass_, "SizeY", nullptr))};
    if (p.made.width < w || p.made.height < h)
        throw std::runtime_error("the engine makes a render target no larger than " + std::to_string(p.made.width) + " x " + std::to_string(p.made.height));
    picture_ = p;
    const auto gamma = refl_.FindProperty(targetClass_, "TargetGamma");
    const auto client = refl_.FindProperty(refl_.Class(engine_), "Client");
    const std::uintptr_t clientObject = client ? refl_.Mem().Ptr(engine_ + static_cast<std::uintptr_t>(client->offset)) : 0;
    const auto display = clientObject ? refl_.FindProperty(refl_.Class(clientObject), "DisplayGamma") : std::nullopt;
    if (gamma) gammaAt_ = gamma->offset;
    if (display) {
        display_ = &At<float>(clientObject, display->offset);
        MatchBrightness();
    } else {
        log::Line("3d: this engine does not say what its screen's gamma is, so the eyes have its default");
    }
    log::Line("3d: the engine draws both eyes into %d x %d of %d x %d, with a gamma of %.2f", w, h, p.made.width, p.made.height, display_ ? *display_ : 0.f);
}

// The engine's last step is drawn with the gamma of what it is drawn into, which for the screen is the player's own.
void Stereo::MatchBrightness() {
    if (display_ && gammaAt_ >= 0) At<float>(picture_->object, gammaAt_) = *display_;
}

bool Stereo::FindTarget(std::uintptr_t viewport) {
    Picture& p = *picture_;
    if (p.target) return true;
    p.resource = At<std::uintptr_t>(p.object, resourceAt_);
    if (!p.resource) return false;
    const Memory& mem = refl_.Mem();
    if (!part_) {
        part_ = FindRenderTargetPart(mem, module_, p.resource, kResourceSpan, p.made.width, p.made.height);
        if (!part_) throw std::runtime_error("the engine's render target does not say how large it is");
        const auto screen = ExtentOf(mem, viewport, part_->widthSlot);
        if (!screen) throw std::runtime_error("the engine's viewport does not say how large it is as a render target does");
        log::Line("3d: a render target is at +0x%zx of its resource and says its width with function %zu; the game's viewport is %d x %d", part_->at,
                  part_->widthSlot, screen->width, screen->height);
    }
    const std::uintptr_t target = p.resource + part_->at;
    if (ExtentOf(mem, target, part_->widthSlot) != p.made) return false;
    // Mirror's Edge makes the picture a power of two each way, with a gamma of 1.
    // An eye that is drawn by itself is all there is to its scene.
    const Extent both = eyeByEye_ ? p.size : ue3glass::PictureFor(p.size, p.glass);
    const bool plain = display_ && gammaAt_ < 0 && HasPlainGamma(mem, target, part_->widthSlot);
    if (p.made != both || plain || eyeByEye_)
        At<std::uintptr_t>(target, 0) =
            answers_.emplace_back(mem, target, part_->widthSlot, both, plain ? display_ : nullptr, eyeByEye_ ? &Stereo::OnPictureAsked : nullptr).Table();
    p.target = target;
    return true;
}

// Unreal Engine 3 keeps the back buffer its scene ends in by itself from some version on, and asks the window for it only to
// draw the HUD. That question is what tells the two apart.
void Stereo::ListenToWindow(std::uintptr_t viewport) {
    if (std::exchange(listening_, true)) return;
    const Memory& mem = refl_.Mem();
    const std::uintptr_t slot = mem.Ptr(viewport) + (part_->widthSlot - 1) * kPtr;
    if (!FieldPointedTo(mem, mem.Ptr(slot))) {
        log::Line("3d: the engine's window does not answer the surface it has, so a scene that ends in the back buffer is not told from its HUD");
        return;
    }
    g_windowSurface = reinterpret_cast<SurfaceFn>(mem.Ptr(slot));
    windowSlot_.Swap(reinterpret_cast<void**>(slot), reinterpret_cast<void*>(&OnWindowSurface), "the window's GetRenderTargetSurface");
}

// The renderer asks how large what it draws into is as each of its scenes begins.
void Stereo::OnPictureAsked() { g_stereo->split_.SceneBegins(); }

bool Stereo::HookFrameDraw(std::string& why) {
    if (g_frameDraw) return true;
    const std::uintptr_t draw = FindFrameDraw(refl_.Mem(), module_, viewsReturn_, furtherParameters_, why);
    if (!draw) return false;
    log::Line("3d: the engine hands a frame to its renderer by RVA 0x%llx", static_cast<unsigned long long>(draw - module_.base));
    cameraunlock::hooks::InstallHookOrThrow(draw, reinterpret_cast<void*>(&OnFrameDraw), reinterpret_cast<void**>(&g_frameDraw), "the call that draws a frame");
    return true;
}

void __cdecl Stereo::OnFrameDraw(void* canvas, std::uintptr_t family) {
    std::optional<Turns>& turns = g_stereo->turns_;
    const auto draw = [&] { g_frameDraw(canvas, family); };
    if (turns && turns->family == family && DrawInTurns(*turns, g_stereo->ListIn(family), draw)) turns.reset();
    else draw();
}

// Whatever a frame starts with, what it is drawn into comes right after its list of views (Dishonored has four bytes first).
Views& Stereo::ListIn(std::uintptr_t family) const { return *reinterpret_cast<Views*>(family + *familyTargetAt_ - sizeof(Views)); }

const void* __fastcall Stereo::OnWindowSurface(void* window) {
    g_stereo->split_.ScreenAsked();
    return g_windowSurface(window);
}

// The engine's renderer makes the Direct3D picture on its own thread, and makes it anew once the device was reset. What the
// resource points to is the renderer's own, which a build that packs its fields puts on any multiple of 4 as well.
bool Stereo::FindSurface() {
    Picture& p = *picture_;
    if (resetsSeen_ == resets_.load() && p.direct3D && surfacePlaces_.Held(refl_.Mem(), p.resource) == p.direct3D) return true;
    resetsSeen_ = resets_.load();
    p.direct3D = 0;
    split_.Unwatch();
    const std::array<std::uintptr_t, 2> tables{surfaces_[0].load(), surfaces_[1].load()};
    if (!tables[0] || !tables[1]) return false;
    const Memory& mem = refl_.Mem();
    const bool known = surfacePlaces_.Used().has_value();
    p.direct3D = surfacePlaces_.Find(mem, p.resource, kResourceSpan, [&](std::uintptr_t object) {
        // Direct3D has objects without COM's functions, so none is called before it is known for a surface.
        const std::uintptr_t table = cameraunlock::memory::PlausiblePtr(object) ? mem.Ptr(object) : 0;
        return table && std::ranges::find(tables, table) != tables.end() && stereo::HoldsEyes(reinterpret_cast<IDirect3DSurface9*>(object), p.made.width, p.made.height);
    });
    if (!p.direct3D) return false;
    split_.Watch(reinterpret_cast<IDirect3DSurface9*>(p.direct3D), static_cast<UINT>(ue3glass::PictureFor(p.size, p.glass).width), static_cast<UINT>(p.size.height),
                 static_cast<UINT>(p.glass));
    if (known) return true;
    const SurfacePlaces::Place at = *surfacePlaces_.Used();
    if (at.inner) log::Line("3d: the picture's surface is %td bytes from what its resource points to at +0x%zx", *at.inner, at.outer);
    else log::Line("3d: the picture's surface is at +0x%zx of its resource", at.outer);
    return true;
}

// Each view needs a state of its own, by which the engine knows what the last frame hid and where things were. It is made
// by the constructor of the player it belongs to, so one of those is run on memory of ours, and no object of the engine's
// comes of it.
std::uintptr_t Stereo::MakeViewState(std::uintptr_t player, std::vector<std::uint8_t>& with) {
    const Memory& mem = refl_.Mem();
    const std::uintptr_t cls = refl_.Class(player);
    originAt_ = Require(refl_, cls, "Origin", "StructProperty");
    sizeAt_ = Require(refl_, cls, "Size", "StructProperty");
    viewStateAt_ = Require(refl_, cls, "ViewState", nullptr);
    const std::size_t classSize = std::clamp<std::size_t>(static_cast<std::size_t>(refl_.PropertiesSize(refl_.Class(cls))), 0x100, kMostClassSize);
    std::string why;
    const std::uintptr_t constructor = FindClassConstructor(mem, module_, cls, kPtr, classSize, mem.Ptr(player), why);
    if (!constructor) throw std::runtime_error("the engine makes no more views of a player: " + why);
    const std::uintptr_t own = At<std::uintptr_t>(player, viewStateAt_);
    if (!own) throw std::runtime_error("the player has no view state");
    // The header names the class, and marks no default object, which would get none.
    std::size_t header = kPtr;
    for (const std::int32_t at : {refl_.Offsets().objectIndex + 4, refl_.Offsets().outer + static_cast<std::int32_t>(kPtr), refl_.Offsets().name + 8,
                                  refl_.Offsets().cls + static_cast<std::int32_t>(kPtr), flagsAt_ + 8})
        header = std::max(header, static_cast<std::size_t>(at));
    // One of the engine's own to compare with: a player goes once nothing refers to it.
    if (At<std::uint64_t>(player, flagsAt_) & kRootSet) throw std::runtime_error("a player is marked as an object to keep, so that mark is another one's in this engine");
    with.assign(static_cast<std::size_t>(refl_.PropertiesSize(cls)) + 0x100, 0);
    std::memcpy(with.data(), reinterpret_cast<const void*>(player), header);
    log::Line("3d: another view gets its state from the constructor at RVA 0x%llx", static_cast<unsigned long long>(constructor - module_.base));
#if defined(_WIN64)
    reinterpret_cast<void(__fastcall*)(void*)>(constructor)(with.data());
#else
    reinterpret_cast<void(__cdecl*)(void*)>(constructor)(with.data());
#endif
    const std::uintptr_t made = At<std::uintptr_t>(reinterpret_cast<std::uintptr_t>(with.data()), viewStateAt_);
    if (!made || made == own || mem.Ptr(made) != mem.Ptr(own)) throw std::runtime_error("the engine made no second view state");
    return made;
}

// Every frame, those that are shown flat as well: a player changes the resolution in a menu.
void Stereo::TellScreen(std::uintptr_t viewport) {
    if (!part_) return;
    const auto own = ExtentOf(refl_.Mem(), viewport, part_->widthSlot);
    if (own && own->width > 0 && own->height > 0) split_.ScreenIs(static_cast<UINT>(own->width), static_cast<UINT>(own->height));
}

// Has the picture two eyes of the size `eye`, or of the screen's, go into.
bool Stereo::Prepare(std::uintptr_t player, std::uintptr_t family, std::uintptr_t viewport, std::optional<Extent> eye, int glass) {
    const std::uint64_t screen = screen_.load();
    Extent size{static_cast<int>(screen >> 32), static_cast<int>(screen & 0xffffffff)};
    if (part_)
        if (const auto own = ExtentOf(refl_.Mem(), viewport, part_->widthSlot)) size = *own;
    if (size.width <= 0 || size.height <= 0) return false;
    if (eye) size = *eye;
    if (!picture_ || picture_->size != size || picture_->glass != glass) Make(size, glass);
    MatchBrightness();
    if (!FindTarget(viewport)) return false;
    ListenToWindow(viewport);
    if (!FindSurface()) return false;
    if (!familyTargetAt_) {
        familyTargetAt_ = FindPointer(refl_.Mem(), family, kFamilySpan, viewport);
        if (!familyTargetAt_) throw std::runtime_error("the engine's frame does not say what it is drawn into");
        log::Line("3d: a frame says what it is drawn into at +0x%zx", *familyTargetAt_);
    }
    if (!viewState_) viewState_ = MakeViewState(player, player_);
    if (glass && !glassState_) glassState_ = MakeViewState(player, glassPlayer_);
    if (std::string why; eyeByEye_ && !HookFrameDraw(why)) throw std::runtime_error("the engine cannot be made to draw one eye after the other: " + why);
    return split_.Ready();
}

// `ready`, or the reason it has not come for a long time. A game that lost its device presents nothing until it is back.
bool Stereo::Late(bool ready) {
    const std::uint32_t presents = presents_.load();
    if (ready) waited_ = 0;
    else if (presents != presentsSeen_ || !presents) ++waited_;
    presentsSeen_ = presents;
    if (waited_ < kMostWaited) return ready;
    if (view::AimMarkerSettled() && !view::AimMarkerDraws()) throw std::runtime_error("the overlay that shows it did not install");
    if (!presents) throw std::runtime_error("none of the game's frames is seen on its way to the screen");
    throw std::runtime_error(picture_ && picture_->target ? "the Direct3D 9 surface of the engine's render target is not found" : "the engine makes no picture for its render target");
}

bool Stereo::Begin(std::uintptr_t player, std::uintptr_t family, std::uintptr_t viewport) {
    if (!presenter_.Wanted()) {
        if (std::exchange(on_, false)) {
            split_.Unwatch();
            if (picture_) picture_->direct3D = 0;
        }
        waited_ = 0;
        return false;
    }
    on_ = true;
    StartOverlay();
    try {
        if (!OnePlayer(player) || !Late(Prepare(player, family, viewport))) return false;
    } catch (const std::exception& e) {
        Refuse(e.what());
        return false;
    }
    if (!WholeScreen(player)) return false;
    plan_ = presenter_.Begin(screenAt_);
    return plan_.has_value();
}

void Stereo::StartOverlay() {
    if (std::exchange(shown_, true)) return;
    view::StartAimMarker(view::Renderer::D3D9, "Direct3D 9");
    view::ComposeD3D9Frames(&Stereo::Present9);
}

bool Stereo::WholeScreen(std::uintptr_t player) const {
    return At<std::array<float, 2>>(player, originAt_) == std::array<float, 2>{0, 0} && At<std::array<float, 2>>(player, sizeAt_) == std::array<float, 2>{1, 1};
}

void Stereo::ViewsLie(const Seen& left, const Seen& right) {
    const auto at = [](double v) { return static_cast<LONG>(std::lround(v)); };
    split_.ViewsAt({at(right.x), at(right.y), at(right.x + right.width), at(right.y + right.height)}, {at(left.x), at(left.y)});
}

// Whether what came out of asking for a picture of `asked` can be gone on with: the next is asked for in the shape this one has.
bool Stereo::KeepsShape(const Seen& seen, Extent asked) {
    constexpr int kTries = 30;
    const double drawn = seen.width / seen.height;
    if (std::fabs(drawn * asked.height / asked.width - 1) < 0.01) {
        misshapen_ = 0;
        return true;
    }
    if (!std::exchange(across_, drawn)) log::Line("vr: the game draws %.3f times as wide as high whatever it is asked for, and an eye's picture is as wide as that takes", drawn);
    return ++misshapen_ < kTries;
}

void Stereo::NoGlass(const std::string& why) {
    if (!noGlass_.exchange(true)) log::Line("vr: the game's zoom magnifies nothing in the headset: %s", why.c_str());
}

// The view of the engine's that is seen through glass, and what of the picture the glass shows. Nothing for a frame in which
// it came out narrower than it was asked to be.
std::optional<ue3glass::Square> Stereo::DrawGlass(std::uintptr_t player, const Calc& calc, const Game::Glass& through, Extent screen, void*& view, float*& place) {
    auto& origin = At<std::array<float, 2>>(player, originAt_);
    auto& size = At<std::array<float, 2>>(player, sizeAt_);
    auto& state = At<std::uintptr_t>(player, viewStateAt_);
    alignas(16) std::array<float, 4> at{};
    alignas(16) std::array<std::int32_t, 4> turned{};
    origin = {Share(picture_->size.width * 2, screen.width), 0};
    size = {Share(picture_->glass, screen.width), Share(picture_->size.height, screen.height)};
    const std::uintptr_t own = std::exchange(state, glassState_);
    inside_ = View::Glass;
    view = game_.eye(player, calc, at.data(), turned.data(), through.lens);
    glassState_ = std::exchange(state, own);
    const std::optional<Seen> seen = view ? game_.seen(view) : std::nullopt;
    if (!seen) return std::nullopt;
    place = seen->place;
    return ue3glass::PartOf(seen->x, seen->y, seen->width, seen->height, seen->tanH, seen->tanV, through.lens);
}

// The game's own frame is held to the headset's pace. While it is flat the whole of it is what the headset shows.
void* Stereo::DrawInside(std::uintptr_t player, std::uintptr_t family, std::uintptr_t viewport, float* location, std::int32_t* rotation, const Calc& calc) {
    const auto flat = [&] { return calc(location, rotation); };
    on_ = true;
    StartOverlay();
    // The last frame said whether the game is being played.
    if (!plays_ || !headset_.Now()) {
        waited_ = 0;
        return flat();
    }
    const ue3inside::Shape shape = ue3inside::ShapeFor(HeadsetView(), across_);
    // The view for the glass would leave a part of the picture bare.
    if (game_.glass && across_ && !noGlass_) NoGlass("the game draws in a shape of its own");
    const int wide = ue3glass::WidthFor(HeadsetView(), game_.glass && !eyeByEye_ && !noGlass_);
    std::optional<Extent> screen;
    try {
        if (!OnePlayer(player) || !Late(Prepare(player, family, viewport, shape.size, wide)) || !WholeScreen(player)) return flat();
        screen = ExtentOf(refl_.Mem(), viewport, part_->widthSlot);
        if (!screen || screen->width <= 0 || screen->height <= 0) throw std::runtime_error("the engine's viewport no longer says how large it is");
    } catch (const std::exception& e) {
        // The next frame is tried without the room for a glass.
        if (wide) NoGlass(e.what());
        else Refuse(e.what());
        return flat();
    }
    Views& views = ListIn(family);
    const auto stop = [&](const std::string& why) {
        headset_.CannotBe(why);
        inside_ = View::None;
    };
    auto& target = *reinterpret_cast<std::uintptr_t*>(family + *familyTargetAt_);
    auto& origin = At<std::array<float, 2>>(player, originAt_);
    auto& size = At<std::array<float, 2>>(player, sizeAt_);
    auto& state = At<std::uintptr_t>(player, viewStateAt_);
    const std::int32_t before = views.count;
    alignas(16) std::array<float, 4> at{};
    alignas(16) std::array<std::int32_t, 4> turned{};
    size = {Share(shape.size.width, screen->width), Share(shape.size.height, screen->height)};
    target = picture_->target;
    inside_ = View::Left;
    void* const left = game_.eye(player, calc, at.data(), turned.data(), shape.tanH);
    void* right = nullptr;
    if (left) {
        const std::uintptr_t own = state;
        if (!eyeByEye_) origin = {Share(shape.size.width, screen->width), 0};
        state = viewState_;
        inside_ = View::Right;
        right = game_.eye(player, calc, at.data(), turned.data(), shape.tanH);
        // The engine may have made it another one meanwhile.
        viewState_ = state;
        state = own;
    }
    const std::optional<Game::Glass> through = wide && left && right ? game_.glass() : std::nullopt;
    void* magnified = nullptr;
    float* magnifiedAt = nullptr;
    const std::optional<ue3glass::Square> inGlass = through ? DrawGlass(player, calc, *through, *screen, magnified, magnifiedAt) : std::nullopt;
    if (through && glassMisses_.GivesUp(inGlass.has_value())) NoGlass("the engine works out no view for it that is as wide as it is asked for");
    origin = {0, 0};
    size = {1, 1};
    if (!left || !right) {
        if (left) stop("the engine worked out no view for the right eye");
        inside_ = View::None;
        views.count = before;
        target = viewport;
        return flat();
    }
    const std::optional<Seen> seen = game_.seen(left), other = game_.seen(right);
    inside_ = View::Hud;
    void* const hud = calc(location, rotation);
    // The engine works its settings out anew with each view, and its renderer takes them from here when it gets the frame.
    quiet_.Hold(HeadsetEffects(refl_, player));
    std::array<vr::Mark, 2> marks{};
    if (hud) marks = game_.finish(hud);
    inside_ = View::None;
    std::vector<const void*> listed{left, right};
    if (magnified) listed.push_back(magnified);
    listed.push_back(hud);
    if (!hud || !ue3glass::Lists(views, before, listed)) {
        constexpr const char* kWhy = "the engine's frame does not list its views where it is looked for";
        if (magnified) NoGlass(kWhy);
        else stop(kWhy);
        target = viewport;
        return hud;
    }
    const std::optional<Seen> all = game_.seen(hud);
    if (eyeByEye_) {
        turns_ = Turns{family, before, {reinterpret_cast<std::uintptr_t>(left), reinterpret_cast<std::uintptr_t>(right)}, true};
    } else {
        --views.count;
        takenOut_ = TakenOut{&views, views, reinterpret_cast<std::uintptr_t>(hud)};
        // The lenses' pictures lie apart in ours, and Mirror's Edge paints the screen black where a frame's views do. In an
        // engine whose call is not found the HUD's picture would show it.
        if (std::string why; !std::exchange(triedFrameDraw_, true) && !HookFrameDraw(why)) log::Line("vr: the call that draws a frame is not found: %s", why.c_str());
        if (g_frameDraw) turns_ = Turns{family, before, {reinterpret_cast<std::uintptr_t>(left), reinterpret_cast<std::uintptr_t>(right)}, false};
    }
    if (turns_ && seen && other && all) turns_->counted = all->place, turns_->others = {seen->place, other->place};
    if (turns_ && turns_->counted && magnifiedAt) turns_->others.push_back(magnifiedAt);
    if (!seen || !other || !all) {
        // As in the first frames of a level.
        if (plays_ && ++unseen_ >= kMostUnseen) stop("a view does not say what it is seen through");
        return hud;
    }
    unseen_ = 0;
    if (!KeepsShape(*seen, shape.size)) {
        stop("the game draws in a shape of its own that keeps changing");
        return hud;
    }
    ViewsLie(*seen, *other);
    ue3inside::Cuts cuts = ue3inside::CutsFor(HeadsetView(), {seen->tanH, seen->tanV, {static_cast<int>(seen->width), static_cast<int>(seen->height)}});
    for (auto& from : cuts.from) from.x += static_cast<int>(seen->x), from.y += static_cast<int>(seen->y);
    const int slot = headset_.Draw(cuts.fov);
    // A row of pixels that the picture ends within may be the bar's.
    const auto from = [](double at) { return static_cast<int>(std::ceil(at)); };
    const auto to = [](double at) { return static_cast<int>(std::floor(at)); };
    headset_.InsideAt(slot, {from(all->x), from(all->y), to(all->x + all->width), to(all->y + all->height)});
    if (inGlass) headset_.GlassAt(slot, through->glass);
    if (plays_) headset_.MarkAt(slot, marks);
    else headset_.Drop(slot);
    const std::lock_guard<std::mutex> hold(lock_);
    cuts_[static_cast<std::size_t>(slot)] = cuts;
    glassAt_[static_cast<std::size_t>(slot)] = inGlass ? GlassPart{*inGlass, wide} : GlassPart{};
    coming_.Add({kDepthSlots + slot, shape.size, wide});
    return hud;
}

void Stereo::LoudAgain() {
    quiet_.Release(refl_);
}

void Stereo::HudDraws() {
    LoudAgain();
    const std::optional<TakenOut> out = std::exchange(takenOut_, std::nullopt);
    if (!out) return;
    // It lay on the stack of a frame that is over by now, where that one's HUD was not heard.
    Views& now = *out->list;
    if (now.of != out->as.of || now.count != out->as.count || refl_.Mem().Ptr(reinterpret_cast<std::uintptr_t>(out->as.of + out->as.count)) != out->view) return;
    ++now.count;
    lostViews_ = 0;
}

void* Stereo::Draw(std::uintptr_t player, std::uintptr_t family, std::uintptr_t viewport, float* location, std::int32_t* rotation, const Calc& calc) {
    // Where the last frame's HUD was not heard.
    LoudAgain();
    begun_.fetch_add(1);
    TellScreen(viewport);
    // A film that hides the world has the engine draw none, and then no picture comes either.
    if (const std::uint32_t came = came_.load(); std::exchange(turns_, std::nullopt).has_value() && came != std::exchange(cameSeen_, came)) {
        if (++undrawn_ == kMostUndrawn) Refuse("the engine draws its frames by another call than the one that was found");
    } else {
        undrawn_ = 0;
    }
    // Without a HUD drawn since, what the engine let go of with the last frame's list was one view short.
    if (std::exchange(takenOut_, std::nullopt) && ++lostViews_ == kMostLostViews)
        headset_.CannotBe("the game draws its HUD unseen, and the views it is laid out by would pile up");
    const bool up = headset_.Begin(presenter_.VrOn());
    if (up) pace_.Hold();
    else pace_.Release();
    if (up) return DrawInside(player, family, viewport, location, rotation, calc);
    if (!Begin(player, family, viewport)) return calc(location, rotation);
    auto& target = *reinterpret_cast<std::uintptr_t*>(family + *familyTargetAt_);
    target = picture_->target;
    const Views& views = ListIn(family);
    const std::int32_t before = views.count;
    void* const left = calc(location, rotation);
    if (!left) {
        target = viewport;
        return left;
    }
    const std::optional<double> scale = scaleOf_(left);
    // A view without perspective is the same for both eyes.
    separation_ = 0;
    if (scale) {
        stereo::Depth depth = plan_->depth;
        if (const std::optional<AimedAt> aim = aimOf_()) depth = presenter_.AimAt(plan_->slot, aim->x, aim->y, aim->ahead);
        separation_ = stereo::Separation(depth, *scale);
    }
    auto& originX = At<float>(player, originAt_);
    auto& state = At<std::uintptr_t>(player, viewStateAt_);
    const std::uintptr_t own = state;
    if (!eyeByEye_) originX = 1;
    state = viewState_;
    right_ = true;
    alignas(16) std::array<float, 4> atThere{};
    alignas(16) std::array<std::int32_t, 4> turnedThere{};
    void* const right = calc(atThere.data(), turnedThere.data());
    right_ = false;
    // The engine may have made it another one meanwhile.
    viewState_ = state;
    state = own;
    originX = 0;
    if (!right) Refuse("the engine worked out no view for the right eye");
    if (right && eyeByEye_) {
        turns_ = Turns{family, before, {reinterpret_cast<std::uintptr_t>(left), reinterpret_cast<std::uintptr_t>(right)}, true};
        if (views.count != before + 2) Refuse("the engine's frame does not list its views where it is looked for");
    }
    if (const std::optional<Seen> l = game_.seen(left), r = right ? game_.seen(right) : std::nullopt; l && r) {
        ViewsLie(*l, *r);
        if (turns_) turns_->counted = l->place, turns_->others = {r->place};
    }
    const std::lock_guard<std::mutex> hold(lock_);
    coming_.Add({plan_->slot, picture_->size});
    return left;
}

void Stereo::AtLeftEye(const float* location, const std::int32_t* rotation) {
    std::copy_n(location, 3, leftAt_.begin());
    std::copy_n(rotation, 3, leftTurned_.begin());
}

void Stereo::ToRightEye(float* location, std::int32_t* rotation) const {
    constexpr double kRadians = 3.14159265358979323846 / 32768;
    const double pitch = leftTurned_[0] * kRadians, yaw = leftTurned_[1] * kRadians, roll = leftTurned_[2] * kRadians;
    // The engine's own turn, with roll to the right.
    const double right[3] = {std::sin(roll) * std::sin(pitch) * std::cos(yaw) - std::cos(roll) * std::sin(yaw),
                             std::sin(roll) * std::sin(pitch) * std::sin(yaw) + std::cos(roll) * std::cos(yaw), -std::sin(roll) * std::cos(pitch)};
    for (int i = 0; i < 3; ++i) location[i] = static_cast<float>(leftAt_[static_cast<std::size_t>(i)] + right[i] * separation_);
    std::copy_n(leftTurned_.begin(), 3, rotation);
}

void Stereo::KeepSpeedBlur(SpeedBlur* kept) {
    speedBlur_.emplace(kept);
    split_.Between([this] { speedBlur_->LeftDone(); }, [this] { speedBlur_->FrameDone(); });
}

bool Stereo::Present9(IDirect3DDevice9* device, const view::Mark& mark) { return g_stereo->PresentFrame(device, mark); }

void Stereo::BeforeReset(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*) {
    g_stereo->split_.LetGo();
    g_stereo->headset_.LetGo9();
    g_stereo->forLenses_.Reset();
    g_stereo->forWindow_.Reset();
    g_stereo->forGlass_.Reset();
    ++g_stereo->resets_;
}

bool Stereo::PresentFrame(IDirect3DDevice9* device, const view::Mark& mark) {
    ComPtr<IDirect3DSurface9> screen;
    D3DSURFACE_DESC desc;
    if (FAILED(device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &screen)) || FAILED(screen->GetDesc(&desc))) return false;
    // What a lost device refuses comes right with the reset that follows.
    const auto guarded = [&](const auto& step) {
        try {
            step();
        } catch (const std::exception& e) {
            if (stereo::d3d9::Lost(device)) return;
            presenter_.Fail(e.what());
            headset_.CannotBe(e.what());
            split_.Unwatch();
            // The game thread looks for the picture anew, should it be wanted again.
            ++resets_;
        }
    };
    bool drawn = false;
    guarded([&] {
        d3d9_reset::Listen(device, &BeforeReset);
        if (!surfaces_[0].load()) {
            const std::array<std::uintptr_t, 2> tables = stereo::SurfaceTables(device);
            stereo::DrawQuadsByTheirViews(device);
            for (std::size_t i = 0; i < tables.size(); ++i) surfaces_[i].store(tables[i]);
        }
        const std::uint64_t size = static_cast<std::uint64_t>(desc.Width) << 32 | desc.Height;
        // The engine may draw no world for a while that would tell how much of the new one is its screen.
        if (screen_.exchange(size) != size) split_.ScreenIs(0, 0);
        presents_.fetch_add(1);
        drawn = PresentPictures(device, screen.Get(), mark);
    });
#ifdef UHT_DEV_INPUT
    wchar_t dll[MAX_PATH];
    if (GetModuleFileNameW(Self(), dll, MAX_PATH)) dev::SaveFrameIfAsked(device, std::filesystem::path(dll).parent_path().wstring());
#endif
    guarded([&] { split_.Presented(); });
    return drawn;
}

// The left eye's picture, `width` x `height` at the top left of `eyes`, cut to the shape of the game's own window, which is
// the `window` at the top left of its back buffer.
static void ToWindow(IDirect3DDevice9* device, IDirect3DSurface9* eyes, LONG width, LONG height, IDirect3DSurface9* screen, SIZE window) {
    const RECT seen = stereo::CutToShape(width, height, static_cast<UINT>(window.cx), static_cast<UINT>(window.cy)), there{0, 0, window.cx, window.cy};
    stereo::d3d9::Check(device->StretchRect(eyes, &seen, screen, &there, D3DTEXF_LINEAR), "StretchRect (the game's window)");
}

bool Stereo::PresentPictures(IDirect3DDevice9* device, IDirect3DSurface9* screen, const view::Mark& mark) {
    // The renderer is a frame behind the game thread at most.
    if (const std::uint32_t begun = begun_.load(); std::exchange(begunSeen_, begun) != begun) unbegun_ = 0;
    else if (unbegun_ < kFewUnbegun) ++unbegun_;
    // The game thread may change it meanwhile, and does not while the engine draws no world.
    const bool was = headset_.Up(), up = was && headset_.KeepsTime(unbegun_ < kFewUnbegun);
    if (was && !up) pace_.Release();
    D3DSURFACE_DESC all;
    stereo::d3d9::Check(screen->GetDesc(&all), "GetDesc (the screen)");
    const SIZE window = split_.ScreenIn(all);
    const auto frame = split_.Presenting(device, screen);
    std::optional<int> slot;
    D3DSURFACE_DESC eyes{};
    if (frame) {
        stereo::d3d9::Check(frame->eyes->GetDesc(&eyes), "GetDesc (the two eyes)");
        const std::lock_guard<std::mutex> hold(lock_);
        if (const auto of = coming_.Came({static_cast<int>(eyes.Width / 2), static_cast<int>(eyes.Height)})) {
            if (!resizing_.Is(ue3glass::PictureFor(of->eye, of->beside))) slot = of->slot;
            arrived_[of->slot >= kDepthSlots] = true;
        }
        missed_ = 0;
        came_.fetch_add(1);
    } else {
        const std::lock_guard<std::mutex> hold(lock_);
        if (const auto gone = coming_.Missed()) {
            if (++missed_ >= kMostMissed) {
                if (!arrived_[gone->slot >= kDepthSlots]) throw std::runtime_error("the engine draws the two eyes somewhere else than into the picture it was given");
                // A menu or a film that hides the world has the engine draw none, and the world comes back after it.
                if (!std::exchange(saidMissed_, true)) log::Line("3d: %d frames in a row have come without the world in them, and are shown flat", missed_);
            }
        }
    }
    const bool inside = slot && *slot >= kDepthSlots;
    if (slot && !inside && !up && presenter_.Failure().empty()) presenter_.TookAll(device, frame->eyes, frame->hud, *slot, frame->leftOnly);
    // One that was still drawn the other way as the headset took over or let go, or as 3D failed, or is the first of its size,
    // is shown flat, without its HUD.
    else if (frame && !(inside && up)) ToWindow(device, frame->eyes, static_cast<LONG>(eyes.Width / 2), static_cast<LONG>(eyes.Height), screen, window);
    if (up) {
        // Both hand their pictures to HeadStart by the same name.
        if (!headset_.Shows()) presenter_.LetGo();
        if (inside) {
            try {
                ShowInside(device, screen, window, *frame, *slot - kDepthSlots);
            } catch (const std::exception& e) {
                // 3D goes on without it.
                if (!stereo::d3d9::Lost(device)) headset_.CannotBe(e.what());
            }
        }
        else if (!frame && !stereo::d3d9::Lost(device)) headset_.Show(device, stereo::TopLeft(device, screen, window, forWindow_), nullptr, 0);
    } else {
        headset_.Down();
        forLenses_.Reset();
        forWindow_.Reset();
        forGlass_.Reset();
    }
    return up || (frame && (!slot || inside)) || presenter_.Present(device, mark, window);
}

// What is seen through glass, by itself, or null where the engine has not drawn it.
IDirect3DSurface9* Stereo::InGlass(IDirect3DDevice9* device, IDirect3DSurface9* all, const GlassPart& part) {
    if (!all) {
        NoGlass("the engine ends its scene in the window's own picture");
        return nullptr;
    }
    D3DSURFACE_DESC from, had{};
    stereo::d3d9::Check(all->GetDesc(&from), "GetDesc (what is seen through glass)");
    if (forGlass_) stereo::d3d9::Check(forGlass_->GetDesc(&had), "GetDesc (the glass)");
    const auto side = static_cast<UINT>(part.pixels);
    if (had.Width != side || had.Format != from.Format) {
        forGlass_.Reset();
        stereo::d3d9::Check(device->CreateRenderTarget(side, side, from.Format, D3DMULTISAMPLE_NONE, 0, FALSE, &forGlass_, nullptr), "CreateRenderTarget (the glass)");
    }
    const ue3glass::Square& at = part.from;
    const RECT square{at.x, at.y, at.x + at.side, at.y + at.side};
    stereo::d3d9::Check(device->StretchRect(all, &square, forGlass_.Get(), nullptr, at.side == part.pixels ? D3DTEXF_NONE : D3DTEXF_LINEAR), "StretchRect (the glass)");
    return forGlass_.Get();
}

void Stereo::ShowInside(IDirect3DDevice9* device, IDirect3DSurface9* screen, SIZE window, const stereo::SplitD3D9::Pictures& frame, int slot) {
    ue3inside::Cuts cuts;
    GlassPart glass;
    {
        const std::lock_guard<std::mutex> hold(lock_);
        cuts = cuts_[static_cast<std::size_t>(slot)];
        glass = glassAt_[static_cast<std::size_t>(slot)];
    }
    D3DSURFACE_DESC eyes, had{};
    stereo::d3d9::Check(frame.eyes->GetDesc(&eyes), "GetDesc (the two eyes)");
    if (forLenses_) stereo::d3d9::Check(forLenses_->GetDesc(&had), "GetDesc (what the lenses show)");
    const UINT width = static_cast<UINT>(cuts.size.width) * 2, height = static_cast<UINT>(cuts.size.height);
    if (had.Width != width || had.Height != height) {
        forLenses_.Reset();
        stereo::d3d9::Check(device->CreateRenderTarget(width, height, eyes.Format, D3DMULTISAMPLE_NONE, 0, FALSE, &forLenses_, nullptr),
                            "CreateRenderTarget (what the lenses show)");
    }
    for (std::size_t eye = 0; eye < 2; ++eye) {
        const LONG x = cuts.from[eye].x + (eye && !frame.leftOnly ? static_cast<LONG>(eyes.Width / 2) : 0), y = cuts.from[eye].y, to = eye ? cuts.size.width : 0;
        const RECT part{x, y, x + cuts.size.width, y + cuts.size.height}, there{to, 0, to + cuts.size.width, cuts.size.height};
        stereo::d3d9::Check(device->StretchRect(frame.eyes, &part, forLenses_.Get(), &there, D3DTEXF_NONE), "StretchRect (what the lenses show)");
    }
    IDirect3DSurface9* magnified = nullptr;
    try {
        if (glass.pixels) magnified = InGlass(device, frame.all, glass);
    } catch (const std::exception& e) {
        if (stereo::d3d9::Lost(device)) throw;
        NoGlass(e.what());
    }
    headset_.Show(device, frame.hud, forLenses_.Get(), slot, magnified);
    ToWindow(device, forLenses_.Get(), cuts.size.width, cuts.size.height, screen, window);
}

}  // namespace uht::ue3
