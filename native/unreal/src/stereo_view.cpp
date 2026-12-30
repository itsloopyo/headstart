// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "stereo_view.h"

#include <algorithm>
#include <array>
#include <format>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <vector>

#include <cameraunlock/hooks/vtable_slot.h>
#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/unreal/ue_object_sweep.h>

#include "aim_marker_overlay.h"
#include "com_object.h"
#include "feature_log.h"
#include "paths.h"
#include "stand_in.h"
#include "stereo_detour.h"
#include "ue_engine.h"
#include "view_scene.h"

namespace uht::eyes {

// A copy of the game's FSceneViewport with ours in place of its size and its texture. Its first base,
// FViewportFrame, lies before the FViewport the engine passes around. The frames still being drawn
// each keep one, so they are never freed.
constexpr std::size_t kBefore = 0x10, kCopied = 0x1000;
struct alignas(16) StandInViewport {
    std::uint8_t before[kBefore];
    std::uint8_t bytes[kCopied];
    // The word before a vtable is its class's type information.
    std::array<std::uintptr_t, ue::kMaxVtable + 1> vtable;
    std::uintptr_t held;  // what the eyes' render target holds, which the engine takes by reference
    std::array<const void*, ue::kTextureGetters> answers;  // by slot of the getters in `vtable`
};

namespace {

namespace log = ::cameraunlock::logging;
namespace hooks = ::cameraunlock::hooks;
using Microsoft::WRL::ComPtr;
using view::ReadAt;

// An FSceneView is larger; what is looked for in it lies in its first fields.
constexpr std::size_t kViewSpan = 0x1800;
constexpr std::size_t kViewportSpan = 0x200;
// The words of a UGameViewportClient its viewport is looked for in.
constexpr std::size_t kClientWords = 0x80;
constexpr std::size_t kResourceSpan = 0x200;
// The render thread makes the picture's texture within a few frames.
constexpr int kTextureLooks = 600;
// Views of both eyes looked at for where the engine puts them.
constexpr int kViewChecks = 120;
// Draws between two looks at the engine's settings, which the game's menu may change while 3D is on.
constexpr int kSettingsEvery = 60;
// How often it is said that a setting was set, as the game may set one back for as long as it runs.
constexpr int kSetsSaid = 10;
constexpr int kUnanswered = 600;
constexpr USHORT kStackDepth = 32;

// Trepang2 (4.27) turns r.HZBOcclusion on, and with two views the first one's answers come out wrong: whole
// meshes went missing from the left eye alone as the head leaned. Both eyes are right with the hardware
// queries the engine uses by default.
constexpr HeldSetting kHeldSettings[] = {
    {L"r.HZBOcclusion", 0},
};
// Frames made up out of two of the game's, whose back buffer has only its HUD in it. They are presented on a queue of their
// own, which waits for the engine's while the engine's waits for ours: Subnautica 2 (5.7) turned them on as a level began or
// ended with VR up, and the first one stopped the graphics card for good. So they are looked at before every frame.
constexpr HeldSetting kHeldMade[] = {
    {L"r.Streamline.DLSSG.Enable", 0},
    {L"r.FidelityFX.FI.Enabled", 0},
};
// The headset sets the pace. 0 is no answer to the first: the engine's own frame smoothing then holds a game to about 120
// a second. With vsync on, UE4 waits for the monitor itself in a window on Direct3D 11, where Present is not asked to
// (System Shock, 4.27: less than one picture a second behind another window).
constexpr HeldSetting kHeldPace[] = {{L"t.MaxFPS", 1000}, {L"r.VSync", 0}};
// What the headset's eyes are drawn without. Light shafts are faded out towards the edge of the one picture that has both
// eyes, which each eye has on its other side: Assetto Corsa Rally (5.6) had twice the haze in the left one. Depth of field is
// for the player's own eyes to do, and with its settings at 0 (headset_effects.h) High on Life still blurred all of the picture.
constexpr HeldSetting kHeldInside[] = {{L"r.LightShaftQuality", 0}, {L"r.DepthOfFieldQuality", 0}};
// Eye by eye into one picture, the first frame ends at its middle and the second at its end, and at 0, which the engine
// comes with, it makes what it draws in anew for each. At 2 it keeps the larger one.
constexpr HeldSetting kHeldEyeByEye[] = {{L"r.SceneRenderTargetResizeMethod", 2}};
// How much of what GetProjectionData is handed is looked through for projections. FSceneViewProjectionData has
// one, and Gearbox's engine a second one for the weapon at +0x90.
constexpr std::size_t kLensSpan = 0x200;
// Eyes in a row, about two seconds of them, whose projection did not come through.
constexpr int kLensMisses = 360;
// Places in the game that work out a view for themselves, and are told of in the log.
constexpr std::size_t kSeenSaid = 8;
// Scenes in a row that were drawn with both eyes in one frame where each is to have its own.
constexpr int kTogether = 30;
// A view state's exposure is measured by what it was, and settles from a wrong start over seconds. A cut
// makes it jump to what it measures, so the right eye's is right once a few frames have cut.
constexpr int kFreshFrames = 8;
// An FSceneView with all that is in it, and more.
constexpr std::size_t kWholeView = 0x4000;

// An FString, for a parameter the engine only reads.
struct EngineString {
    const wchar_t* data;
    std::int32_t num, max;
    explicit EngineString(const std::wstring& s)
        : data(s.c_str()), num(static_cast<std::int32_t>(s.size() + 1)), max(static_cast<std::int32_t>(s.size() + 1)) {}
};

Stereo* g_stereo = nullptr;

constexpr const char* kNoTarget = "the engine makes no render target for the two eyes";

std::array<StandInViewport, stereo::PresenterD3D11::kSlots + headset::Headset::kSlots> g_standIns;
// The same for the frames of right eyes that are drawn into a picture of their own.
std::array<StandInViewport, stereo::PresenterD3D11::kSlots + headset::Headset::kSlots> g_rights;

// D3D12Core.dll is a game's own copy or Windows' own.
constexpr const wchar_t* kDirect3D11[] = {L"d3d11.dll"};
constexpr const wchar_t* kDirect3D12[] = {L"D3D12Core.dll", L"d3d12.dll", L"d3d12SDKLayers.dll"};

// The Direct3D 11 texture of `width` x `height` an engine texture at `rhi` holds.
ComPtr<ID3D11Texture2D> TextureIn(const cameraunlock::memory::Memory& mem, std::uintptr_t rhi, int width, int height) {
    for (std::size_t at = 8; at < kResourceSpan; at += 8) {
        const std::uintptr_t p = mem.Ptr(rhi + at);
        if (!com::IsObjectOf(mem, p, kDirect3D11)) continue;
        ComPtr<ID3D11Texture2D> texture;
        if (FAILED(reinterpret_cast<IUnknown*>(p)->QueryInterface(IID_PPV_ARGS(&texture)))) continue;
        D3D11_TEXTURE2D_DESC desc;
        texture->GetDesc(&desc);
        if (desc.Width == static_cast<UINT>(width) && desc.Height == static_cast<UINT>(height) && desc.SampleDesc.Count == 1) return texture;
    }
    return nullptr;
}

// The same for Direct3D 12, where the engine's texture holds an object of its own that holds the resource.
ComPtr<ID3D12Resource> ResourceIn(const cameraunlock::memory::Memory& mem, std::uintptr_t rhi, int width, int height) {
    for (std::size_t outer = 8; outer < kResourceSpan; outer += 8) {
        const std::uintptr_t holder = mem.Ptr(rhi + outer);
        if (!cameraunlock::memory::PlausiblePtr(holder)) continue;
        for (std::size_t at = 8; at < kResourceSpan; at += 8) {
            const std::uintptr_t p = mem.Ptr(holder + at);
            if (!com::IsObjectOf(mem, p, kDirect3D12)) continue;
            ComPtr<ID3D12Resource> resource;
            if (FAILED(reinterpret_cast<IUnknown*>(p)->QueryInterface(IID_PPV_ARGS(&resource)))) continue;
            const D3D12_RESOURCE_DESC desc = resource->GetDesc();
            if (desc.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D && desc.Width == static_cast<UINT64>(width) &&
                desc.Height == static_cast<UINT>(height) && desc.SampleDesc.Count == 1 && desc.Flags & D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET)
                return resource;
        }
    }
    return nullptr;
}

// Where a CanvasRenderTarget2D has its width, its height and its format.
std::array<std::int32_t, 3> CanvasFields(const cu::Reflection& refl, std::uintptr_t canvas) {
    std::array<std::int32_t, 3> at{};
    constexpr std::array<std::pair<const char*, int>, 3> kFields{{{"SizeX", 4}, {"SizeY", 4}, {"OverrideFormat", 1}}};
    for (std::size_t i = 0; i < at.size(); ++i) {
        const auto field = refl.Find(canvas, kFields[i].first);
        if (!field || field->size != kFields[i].second)
            throw std::runtime_error(std::string("CanvasRenderTarget2D has no ") + kFields[i].first + " that can be set");
        at[i] = field->offset;
    }
    return at;
}

HMODULE Self() {
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&g_standIns), &self);
    return self;
}

}  // namespace

Stereo::Stereo(const ue::Discovery& discovery, const cu::Reflection& refl, const cameraunlock::memory::LoadedModule& code, double screenM,
               const std::atomic<HWND>& window, AimFn aim, SeenFn seen, headset::Headset& headset, bool eyeByEye,
               std::vector<std::string> engineLimits, std::vector<std::string> flatUntilPlay)
    : d_(discovery), refl_(refl), code_(code), screenCm_(screenM * 100), window_(window), aim_(std::move(aim)), seenFrom_(std::move(seen)), headset_(headset),
      lights_(*discovery.objects.mem, code), decals_(*discovery.objects.mem, code),
      // Slate blends the cover it draws into alpha as it does its colours, in the values the screen shows.
      presenter_(stereo::SettingsFile(paths::ForModule(Self())), {false, false}, &view::PresentOurOwn), held_(*this, kHeldSettings), pace_(*this, kHeldPace), plain_(*this, kHeldInside), made_(*this, kHeldMade, true),
      grows_(*this, kHeldEyeByEye), apart_(*this, kHeldApart), engineLimits_(std::move(engineLimits)), menus_(std::move(flatUntilPlay)) {
    if (g_stereo) throw std::logic_error("a second Stereo");
    if (eyeByEye) eyeByEye_.emplace(*d_.objects.mem, code_);
    std::string why;
    shareAt_ = ue::FindViewportShare(refl, why);
    if (!shareAt_) throw std::runtime_error(why);
    const auto found = d_.objects.FindPaths({"/Script/Engine.LocalPlayer", "/Script/Engine.Default__GameplayStatics",
                                             "/Script/Engine.Default__KismetRenderingLibrary", "/Script/Engine.TextureRenderTarget2D",
                                             "/Script/Engine.PlayerCameraManager", "/Script/Engine.PlayerController",
                                             "/Script/Engine.CanvasRenderTarget2D"});
    playerClass_ = found[0], statics_ = found[1], rendering_ = found[2];
    if (!statics_) throw std::runtime_error("GameplayStatics is not loaded");
    if (!found[3] || (!rendering_ && !found[6])) throw std::runtime_error("this engine version makes no render targets for script");
    const auto client = playerClass_ ? refl.Find(playerClass_, "ViewportClient") : std::nullopt;
    if (!client) throw std::runtime_error("LocalPlayer has no ViewportClient that can be found");
    viewportClient_ = client->offset;
    playerSize_ = static_cast<std::size_t>(refl.StructSize(playerClass_));
    targetSize_ = static_cast<std::size_t>(refl.StructSize(found[3]));
    const auto controller = refl.Find(playerClass_, "PlayerController");
    const auto manager = found[5] ? refl.Find(found[5], "PlayerCameraManager") : std::nullopt;
    const auto cut = found[4] ? refl.Find(found[4], "bGameCameraCutThisFrame") : std::nullopt;
    if (controller) controllerAt_ = controller->offset;
    else if (!menus_.empty()) throw std::runtime_error("LocalPlayer has no PlayerController, so a level that loads is not told from play");
    if (controller && manager && cut && refl.BoolBit(*cut, cutByte_, cutMask_)) {
        managerAt_ = manager->offset;
    } else {
        cutByte_ = -1;
    }
    try {
        command_ = cu::ScriptFunction(refl, d_.processEvent, "/Script/Engine.KismetSystemLibrary:ExecuteConsoleCommand");
        for (const char* p : {"WorldContextObject", "SpecificPlayer"}) command_.Param(p, 8);
        command_.Param("Command", sizeof(EngineString));
        console_ = d_.objects.FindPath("/Script/Engine.Default__KismetSystemLibrary");
        getSetting_ = cu::ScriptFunction(refl, d_.processEvent, "/Script/Engine.KismetSystemLibrary:GetConsoleVariableFloatValue");
        getSetting_.Param("VariableName", sizeof(EngineString));
        getSetting_.Param("ReturnValue", 4);
        system_ = console_;
        holds_ = system_ != 0;
    } catch (const std::exception& e) {
        log::Line("3d: this engine's settings stay as the game has them, and things may be missing from one eye: %s", e.what());
    }
    try {
        getText_ = cu::ScriptFunction(refl, d_.processEvent, "/Script/Engine.KismetSystemLibrary:GetConsoleVariableStringValue");
        getText_.Param("VariableName", sizeof(EngineString));
        getText_.Param("ReturnValue", sizeof(EngineString));
        tellsText_ = system_ != 0;
    } catch (const std::exception& e) {
        log::Line("3d: which kind of barriers the engine orders the GPU's work by on Direct3D 12 cannot be asked (%s)", e.what());
    }
    try {
        takesHdr_ = cu::ScriptFunction(refl, d_.processEvent, "/Script/Engine.GameUserSettings:SupportsHDRDisplayOutput");
        takesHdr_.Param("ReturnValue", 1);
        userSettings_ = d_.objects.FindPath("/Script/Engine.Default__GameUserSettings");
    } catch (const std::exception& e) {
        log::Line("3d: whether the screen takes HDR cannot be asked, so the game's setting is taken for it (%s)", e.what());
    }
    try {
        settingsInUse_ = cu::ScriptFunction(refl, d_.processEvent, "/Script/Engine.GameUserSettings:GetGameUserSettings");
        settingsInUse_.Param("ReturnValue", 8);
        vsyncIn_ = cu::ScriptFunction(refl, d_.processEvent, "/Script/Engine.GameUserSettings:IsVSyncEnabled");
        vsyncIn_.Param("ReturnValue", 1);
        limitIn_ = cu::ScriptFunction(refl, d_.processEvent, "/Script/Engine.GameUserSettings:GetFrameRateLimit");
        limitIn_.Param("ReturnValue", 4);
        tellsMenu_ = d_.objects.FindPath("/Script/Engine.Default__GameUserSettings");
    } catch (const std::exception& e) {
        try {
            menu_.emplace(refl);
            log::Line("vr: vsync %s, and read out of the game's user settings, as this engine cannot be asked (%s)",
                      menu_->Has(L"t.MaxFPS") ? "and the frame limit are held off" : "is held off, but not a frame limit", e.what());
        } catch (const std::exception& unread) {
            log::Line("vr: what the game's menu has vsync and the frame limit at cannot be asked (%s) or read (%s)", e.what(), unread.what());
        }
    }
    spawns_ = rendering_ || d_.objects.FindPath("/Script/Engine.GameplayStatics:SpawnObject");
    if (spawns_) {
        spawn_ = cu::ScriptFunction(refl, d_.processEvent, "/Script/Engine.GameplayStatics:SpawnObject");
        for (const char* p : {"ObjectClass", "Outer", "ReturnValue"}) spawn_.Param(p, 8);
    } else {
        addPlayer_ = cu::ScriptFunction(refl, d_.processEvent, "/Script/Engine.GameplayStatics:CreatePlayer");
        addPlayer_.Param("WorldContextObject", 8);
        addPlayer_.Param("ControllerId", 4);
        addPlayer_.Param("bSpawnPawn", 1);
        const auto offset = [&](const char* type, const char* name) {
            const std::uintptr_t cls = d_.objects.FindPath(type);
            const auto field = cls ? refl.Find(cls, name) : std::nullopt;
            if (!field) throw std::runtime_error(std::string(type) + " has no " + name + " that can be found");
            return field->offset;
        };
        clientWorld_ = offset("/Script/Engine.GameViewportClient", "World");
        worldGame_ = offset("/Script/Engine.World", "OwningGameInstance");
        gamePlayers_ = offset("/Script/Engine.GameInstance", "LocalPlayers");
        clientSize_ = static_cast<std::size_t>(refl.StructSize(d_.objects.FindPath("/Script/Engine.GameViewportClient")));
        makeCanvas_ = cu::ScriptFunction(refl, d_.processEvent, "/Script/Engine.CanvasRenderTarget2D:CreateCanvasRenderTarget2D");
        for (const char* p : {"WorldContextObject", "CanvasRenderTarget2DClass", "ReturnValue"}) makeCanvas_.Param(p, 8);
        for (const char* p : {"Width", "Height"}) makeCanvas_.Param(p, 4);
        defaultCanvas_ = d_.objects.FindPath("/Script/Engine.Default__CanvasRenderTarget2D");
        if (!defaultCanvas_) throw std::runtime_error("this engine version makes no render targets for script");
    }
    if (rendering_) {
        makeTarget_ = cu::ScriptFunction(refl, d_.processEvent, "/Script/Engine.KismetRenderingLibrary:CreateRenderTarget2D");
        for (const char* p : {"WorldContextObject", "ReturnValue"}) makeTarget_.Param(p, 8);
        for (const char* p : {"Width", "Height"}) makeTarget_.Param(p, 4);
        makeTarget_.Param("Format", 1);
        format_ = cu::EnumByte(d_.objects, "/Script/Engine.ETextureRenderTargetFormat", "RTF_RGB10A2");
        readPixel_ = cu::ScriptFunction(refl, d_.processEvent, "/Script/Engine.KismetRenderingLibrary:ReadRenderTargetPixel");
        for (const char* p : {"WorldContextObject", "TextureRenderTarget"}) readPixel_.Param(p, 8);
        for (const char* p : {"X", "Y"}) readPixel_.Param(p, 4);
        readable_ = cu::EnumByte(d_.objects, "/Script/Engine.ETextureRenderTargetFormat", "RTF_RGBA8");
    } else {
        canvas_ = found[6];
        canvasFields_ = CanvasFields(refl, canvas_);
        updateTarget_ = d_.objects.FindPath("/Script/Engine.CanvasRenderTarget2D:UpdateResource");
        if (!updateTarget_) throw std::runtime_error("this engine version makes no render targets for script");
        format_ = readable_ = cu::EnumByte(d_.objects, "/Script/CoreUObject.EPixelFormat", "PF_A2B10G10R10");
    }
    // An engine may wipe the whole picture for the first view of a frame, and so the left eye for the right one's: Unreal 5
    // does, and an Unreal 4 did (The Outer Worlds: Spacer's Choice). Unreal 4.12 draws beside it, and has no canvas for script.
    if (eyeByEye && rendering_) copy_.emplace(d_, refl, rendering_);
    g_stereo = this;
}

bool Stereo::Refused() {
    const std::lock_guard<std::mutex> hold(lock_);
    return !refused_.empty();
}

bool Stereo::Wanted() { return !Refused() && presenter_.Wanted(); }

void Stereo::Refuse(const std::string& why) {
    const std::lock_guard<std::mutex> hold(lock_);
    if (!refused_.empty()) return;
    refused_ = why;
    feature::Off("stereo", why);
    // Both are drawn by the same two views.
    headset_.CannotBe(why);
}

void Stereo::NotNow(const std::string& why) {
    if (!Refused() && waiting_.Tell(GetTickCount64())) log::Line("3d: the game is flat for now: %s", why.c_str());
}

void Stereo::MissedFrame(const std::string& why) {
    if (!Refused() && waiting_.Frame(GetTickCount64())) log::Line("3d: the game is flat for now: %s", why.c_str());
}

template <std::size_t N>
void* __fastcall Stereo::CalcDetour(std::uintptr_t player, void* family, void* location, void* rotation, void* viewport, void* drawer, int pass) {
    return g_stereo->Calc(reinterpret_cast<CalcFn>(g_stereo->calcs_.Call(N)), _ReturnAddress(), player, family, location, rotation, viewport, drawer, pass);
}

Stereo::CalcFn Stereo::CalcDetourAt(std::size_t i) {
    static constexpr auto kDetours = []<std::size_t... N>(std::index_sequence<N...>) {
        return std::array<CalcFn, sizeof...(N)>{&CalcDetour<N>...};
    }(std::make_index_sequence<kCalcDetours>());
    return kDetours[i];
}

// The functions on the stack that may be CalcSceneView, likeliest first.
std::vector<Stereo::Place> Stereo::CalcPlaces(std::span<void* const> frames) {
    std::vector<std::uintptr_t> roots;
    for (void* const f : frames) roots.push_back(code_.RootOf(reinterpret_cast<std::uintptr_t>(f)));
    std::size_t outer = roots.size();
    for (std::size_t i = 0; i < roots.size(); ++i)
        if (d_.renderFunctions.count(roots[i])) outer = i;
    if (outer == roots.size()) return {};
    std::vector<Place> places;
    const auto add = [&](std::optional<std::size_t> slot, std::uintptr_t function) {
        const std::optional<std::size_t> detour = calcs_.DetourFor(function);
        if (detour) places.push_back({*detour, slot, function});
        else NotNow("too many functions were taken for the one that works out the player's view");
    };
    const auto slotOf = [&](std::uintptr_t function) -> std::optional<std::size_t> {
        for (std::size_t slot = 0; slot < playerFunctions_.size(); ++slot)
            if (playerFunctions_[slot] == function || code_.RootOf(playerFunctions_[slot]) == function) return slot;
        return std::nullopt;
    };
    if (const auto slot = slotOf(roots[outer])) add(slot, playerFunctions_[*slot]);
    // Edith Finch (4.12): none of the player's view functions is virtual.
    for (const std::uintptr_t function : UnderDraw(std::span(roots).subspan(outer), enginesDraw_))
        if (!slotOf(function)) add(std::nullopt, function);
    return places;
}

void Stereo::See(std::uintptr_t player) {
    if (calcEntry_ || !Wanted() || !calcLooks_.Next(true)) return;
    if (calcLooks_.Late()) NotNow("the function that works out the player's view was not found");
    const cameraunlock::memory::Memory& mem = *d_.objects.mem;
    void* frames[kStackDepth];
    const USHORT n = RtlCaptureStackBackTrace(0, kStackDepth, frames, nullptr);
    const std::uintptr_t vtable = mem.Ptr(player);
    playerFunctions_ = ue::VtableEntries(mem, code_.Map(), vtable);
    const std::vector<Place> places = CalcPlaces({frames, n});
    const auto takes = std::ranges::find_if(places, [&](const Place& p) { return candidates_.Takes(p.detour, GetTickCount64()); });
    if (takes == places.end()) {
        // Found, though none is taken yet.
        if (!places.empty()) calcLooks_.Again();
        return;
    }
    constexpr const char* kName = "LocalPlayer's CalcSceneView";
    void* const detour = reinterpret_cast<void*>(CalcDetourAt(takes->detour));
    player_ = player;
    if (menu_) menu_->Of(d_.objects.Outer(player));
    playerIndex_ = ReadAt<std::int32_t>(player + cu::kUObjectIndex);
    client_ = ReadAt<std::uintptr_t>(player + viewportClient_);
    clientIndex_ = client_ ? ReadAt<std::int32_t>(client_ + cu::kUObjectIndex) : -1;
    calc_ = takes->detour;
    calcSlot_ = takes->slot;
    try {
        if (calcSlot_) {
            calcEntry_ = vtable + *calcSlot_ * 8;
            hooks::SwapSlot(reinterpret_cast<void**>(calcEntry_), detour, kName);
        } else {
            calcs_.SetRound(calc_, DetourInPlace(takes->function, detour, calcs_.Round(calc_), kName));
            if (const std::string why = SwitchInPlace(takes->function, true, kName); !why.empty()) throw std::runtime_error(why);
            calcEntry_ = takes->function;
        }
    } catch (const std::exception& e) {
        if (!calcSlot_ || ReadAt<std::uintptr_t>(calcEntry_) != reinterpret_cast<std::uintptr_t>(detour)) calcEntry_ = 0;
        return Refuse(e.what());
    }
    frames_.Taken(GetTickCount64());
}

bool Stereo::PutCalcBack() {
    if (!calcEntry_) return true;
    if (!calcSlot_) {
        if (const std::string why = SwitchInPlace(calcEntry_, false, "LocalPlayer's CalcSceneView"); !why.empty()) {
            if (!std::exchange(saidStuck_, true)) log::Line("3d: %s", why.c_str());
            return false;
        }
        calcEntry_ = 0;
        calcLooks_.Again();
        return true;
    }
    const std::vector<std::uintptr_t> left =
        PutEntriesBack({calcEntry_}, reinterpret_cast<std::uintptr_t>(CalcDetourAt(calc_)), calcs_.Of(calc_), "LocalPlayer's CalcSceneView",
                       [&](const std::string& why) {
                           if (!std::exchange(saidStuck_, true)) log::Line("3d: %s", why.c_str());
                       });
    if (!left.empty()) return false;
    calcEntry_ = 0;
    calcLooks_.Again();
    return true;
}

template <std::size_t N>
std::uintptr_t __fastcall Stereo::LensDetour(std::uintptr_t player, std::uintptr_t b, std::uintptr_t c, std::uintptr_t d, std::uintptr_t e,
                                             std::uintptr_t f, std::uintptr_t g, std::uintptr_t h) {
    const DWORD thread = GetCurrentThreadId();
    const bool game = thread == g_stereo->drew_.load(std::memory_order_relaxed);
    const bool engines = g_stereo->enginesLens_ && AsksEngine(thread == g_stereo->drawing_.load(std::memory_order_relaxed) && g_stereo->eye_ != Eye::None,
                                                              game && g_stereo->Inside());
    const std::uintptr_t before = g_stereo->lensAsker_;
    if (game) g_stereo->lensAsker_ = reinterpret_cast<std::uintptr_t>(_ReturnAddress());
    const std::uintptr_t answer = reinterpret_cast<LensFn>(engines ? g_stereo->enginesLens_ : g_stereo->lenses_.Call(N))(player, b, c, d, e, f, g, h);
    if (game) g_stereo->lensAsker_ = before;
    g_stereo->SetLens({b, c, d});
    return answer;
}

Stereo::LensFn Stereo::LensDetourAt(std::size_t i) {
    static constexpr auto kDetours = []<std::size_t... N>(std::index_sequence<N...>) {
        return std::array<LensFn, sizeof...(N)>{&LensDetour<N>...};
    }(std::make_index_sequence<kLensDetours>());
    return kDetours[i];
}

// GetProjectionData is the outermost of the player's own functions between CalcSceneView and the view point it asks
// for. It is taken from this eye's next frame on.
void Stereo::LookForLens() {
    if (lensEntry_) return;
    const cameraunlock::memory::Memory& mem = *d_.objects.mem;
    const std::uintptr_t calc = calcs_.Of(calc_), calcRoot = code_.RootOf(calc);
    const std::vector<std::uintptr_t>& functions = playerFunctions_;
    void* frames[kStackDepth];
    const USHORT n = RtlCaptureStackBackTrace(0, kStackDepth, frames, nullptr);
    std::optional<std::size_t> found, inner;
    std::uintptr_t plain = 0;
    for (USHORT i = 0; i < n; ++i) {
        const std::uintptr_t root = code_.RootOf(reinterpret_cast<std::uintptr_t>(frames[i]));
        if (!root) continue;
        if (root == calc || root == calcRoot) break;
        if (!notLens_.contains(root)) plain = root;
        for (std::size_t slot = 0; slot < functions.size(); ++slot)
            if (slot != calcSlot_ && !notLens_.contains(functions[slot]) && (functions[slot] == root || code_.RootOf(functions[slot]) == root)) {
                if (!inner) inner = slot;
                if (enginesPlayer_.empty() || Overridden(functions, enginesPlayer_, slot)) found = slot;
                break;
            }
    }
    // CalcSceneView asks for the view point by itself too, through a function that a game may have its own of as well.
    if (!enginesPlayer_.empty() && found == inner) return;
    // Where CalcSceneView is not virtual, this is not either.
    lensInPlace_ = !found && !calcSlot_;
    if (!found && !(lensInPlace_ && plain)) return;
    const std::uintptr_t function = found ? functions[*found] : plain;
    const std::optional<std::size_t> detour = lenses_.DetourFor(function);
    if (!detour) return headset_.CannotBe("too many functions were taken for the one that works out the player's projection");
    constexpr const char* kName = "LocalPlayer's GetProjectionData";
    void* const ours = reinterpret_cast<void*>(LensDetourAt(*detour));
    lens_ = *detour;
    lensRight_ = false;
    try {
        if (found) {
            lensEntry_ = mem.Ptr(player_) + *found * 8;
            enginesLens_ = Overridden(functions, enginesPlayer_, *found);
            hooks::SwapSlot(reinterpret_cast<void**>(lensEntry_), ours, kName);
            if (enginesLens_ && !std::exchange(saidKept_, true))
                log::Line("3d: each eye's projection, and in VR every one, is asked of the engine at RVA 0x%llx, and not of the game's own LocalPlayer at 0x%llx, which keeps the first eye's",
                          static_cast<unsigned long long>(enginesLens_ - code_.Map().base), static_cast<unsigned long long>(function - code_.Map().base));
        } else {
            lenses_.SetRound(lens_, DetourInPlace(function, ours, lenses_.Round(lens_), kName));
            if (const std::string why = SwitchInPlace(function, true, kName); !why.empty()) throw std::runtime_error(why);
            lensEntry_ = function;
        }
    } catch (const std::exception& e) {
        if (lensInPlace_ || ReadAt<std::uintptr_t>(lensEntry_) != reinterpret_cast<std::uintptr_t>(ours)) lensEntry_ = 0;
        headset_.CannotBe(e.what());
    }
}

bool Stereo::PutLensBack() {
    if (!lensEntry_) return true;
    if (lensInPlace_) {
        if (const std::string why = SwitchInPlace(lensEntry_, false, "LocalPlayer's GetProjectionData"); !why.empty()) {
            if (!std::exchange(saidStuck_, true)) log::Line("3d: %s", why.c_str());
            return false;
        }
        lensEntry_ = 0;
        return true;
    }
    const std::vector<std::uintptr_t> left =
        PutEntriesBack({lensEntry_}, reinterpret_cast<std::uintptr_t>(LensDetourAt(lens_)), lenses_.Of(lens_), "LocalPlayer's GetProjectionData",
                       [&](const std::string& why) {
                           if (!std::exchange(saidStuck_, true)) log::Line("3d: %s", why.c_str());
                       });
    if (!left.empty()) return false;
    lensEntry_ = 0;
    return true;
}

void Stereo::SetLens(const std::array<std::uintptr_t, 3>& handed) {
    // What the game projects by itself meanwhile, on this thread or another, is for the HUD.
    if (GetCurrentThreadId() != drawing_.load(std::memory_order_relaxed) || InsideEye() == Eye::None) return;
    const cameraunlock::memory::Memory& mem = *d_.objects.mem;
    const foreground::Lens lens = headset::LensOf(headset_.Now()->eyes[eye_ == Eye::Right].fov);
    for (const std::uintptr_t at : handed) {
        std::array<std::uint8_t, kLensSpan> reads;
        if (!cameraunlock::memory::PlausiblePtr(at) || !mem.Read(at, reads.data(), reads.size())) continue;
        const std::span<std::uint8_t> bytes(reinterpret_cast<std::uint8_t*>(at), kLensSpan);
        lensesSet_ += d_.layout.realSize == 8 ? headset::SetLens<double>(bytes, lens) : headset::SetLens<float>(bytes, lens);
    }
}

void Stereo::ToEye(std::uintptr_t location) {
    effects_->Plant(location);
    LookForLens();
}

bool Stereo::ReadyScope(std::uintptr_t pawn, int pixels) {
    if (scopeOff_) return false;
    try {
        if (!scope_) scope_.emplace(d_, refl_);
        if (!scope_->Stands() || glass_.width != pixels) {
            if (scopeRests_ > 0 && scopeRests_--) return false;
            scopeRests_ = 100;
            const std::uintptr_t object = pawn ? NewTarget(client_, pixels, pixels, format_) : 0;
            if (!object || !scope_->Make(pawn, object, d_.objects.Outer(player_))) return false;
            scopeRests_ = 0;
            glass_ = {object, ReadAt<std::int32_t>(object + cu::kUObjectIndex), pixels, pixels};
        }
        return glass_.Ready() || FindScopeTexture();
    } catch (const std::exception& e) {
        scopeOff_ = true;
        log::Line("vr: a scope magnifies nothing in the headset: %s", e.what());
        return false;
    }
}

void Stereo::TakeEnginesLens() {
    const std::uintptr_t engines = d_.objects.FindPath("/Script/Engine.Default__LocalPlayer");
    if (engines) enginesPlayer_ = ue::VtableEntries(*d_.objects.mem, code_.Map(), d_.objects.mem->Ptr(engines));
    if (enginesPlayer_.empty()) Refuse("the functions of the engine's own LocalPlayer were not found");
}

void Stereo::LeaveOutScope(const std::string& material) {
    try {
        ownScope_.emplace(refl_, material);
    } catch (const std::exception& e) {
        log::Line("vr: the game's own scope lies over the headset's view: %s", e.what());
    }
}

void Stereo::ScopeOf(std::uintptr_t pawn) {
    if (!ownScope_) return;
    scopesPawn_ = pawn;
    scopesPawnIndex_ = pawn ? ReadAt<std::int32_t>(pawn + cu::kUObjectIndex) : -1;
}

void Stereo::LetGoOfScope() {
    if (!glass_.object) return;
    scope_->LetGo();
    glass_ = {};
    const std::lock_guard<std::mutex> hold(lock_);
    split12_.WatchAlso(nullptr);
    magnified_.Reset();
    magnified12_.Reset();
}

bool Stereo::FindScopeTexture() {
    if (++glass_.looks > kTextureLooks) throw std::runtime_error("its render target has no Direct3D texture that can be found");
    const cameraunlock::memory::Memory& mem = *d_.objects.mem;
    return Holds(glass_, [&](std::uintptr_t rhi) {
        ComPtr<ID3D11Texture2D> on11;
        ComPtr<ID3D12Resource> on12;
        if (direct3D12_) on12 = ResourceIn(mem, rhi, glass_.width, glass_.height);
        else on11 = TextureIn(mem, rhi, glass_.width, glass_.height);
        if (!on11 && !on12) return false;
        const std::lock_guard<std::mutex> hold(lock_);
        split12_.WatchAlso(on12.Get());
        magnified_ = on11;
        magnified12_ = on12;
        return true;
    });
}

void Stereo::Magnify(std::uintptr_t pawn, const cu::FVector& from, const cu::FRotator& facing, float fovDeg, const std::array<vr::Glass, 2>& glass,
                     std::uintptr_t location) {
    magnifies_ = true;
    scope_->Draw(pawn, from, facing, fovDeg, !magnifiedBefore_, effects_->Look(location));
    headset_.GlassAt(HeadsetSlot(), glass);
    if (!std::exchange(saidScope_, true)) log::Line("vr: the game's zoom is seen in a round glass before the aim, %d pixels wide and %.1f degrees at first", glass_.width, fovDeg);
}

std::uintptr_t Stereo::MakeSpare() {
    const cameraunlock::memory::Memory& mem = *d_.objects.mem;
    const std::size_t from = static_cast<std::size_t>(viewportClient_);
    const std::optional<ue::ViewStateSlot> slot = ue::FindViewState(mem, code_.Map(), player_, from, playerSize_);
    if (!slot) throw std::runtime_error("the player's view state was not found in LocalPlayer");
    viewState_ = *slot;
    const std::uintptr_t spare = spawns_ ? Spawn(playerClass_, d_.objects.Outer(player_)) : AddPlayer();
    if (!spare) throw std::runtime_error("the engine made no second LocalPlayer for the right eye's view state");
    fresh_ = kFreshFrames;
    // It has a world through its viewport client, which the engine asks for before it makes a render target.
    *reinterpret_cast<std::uintptr_t*>(spare + viewportClient_) = ReadAt<std::uintptr_t>(player_ + viewportClient_);
    return spare;
}

// The engine makes a player with no controller and lays the screen out for two. The player is taken out of the game and
// the layout put back before anything else runs.
std::uintptr_t Stereo::AddPlayer() {
    const std::uintptr_t world = ReadAt<std::uintptr_t>(client_ + clientWorld_);
    const std::uintptr_t game = world ? ReadAt<std::uintptr_t>(world + worldGame_) : 0;
    if (!game) return 0;
    const std::uintptr_t players = game + gamePlayers_;
    const std::int32_t before = ReadAt<std::int32_t>(players + 8);
    AsItWas player(player_, playerSize_), client(client_, clientSize_);
    cu::ScriptFunction::Frame f(addPlayer_);
    f.Set("WorldContextObject", client_);
    f.Set("ControllerId", std::int32_t{-1});  // the first that is free
    f.Call(statics_);
    const std::uintptr_t added = TakeAdded(players, before);
    std::string said;
    const auto say = [&](const char* what, const std::vector<std::size_t>& changed) {
        for (const std::size_t at : changed) said += std::format("{}{} +0x{:x}", said.empty() ? "" : ", ", what, at);
    };
    say("LocalPlayer", player.PutBack());
    say("GameViewportClient", client.PutBack());
    log::Line("3d: the right eye's player was added to the game and taken out of it again; put back: %s", said.empty() ? "nothing" : said.c_str());
    return added;
}

std::uintptr_t Stereo::Spawn(std::uintptr_t cls, std::uintptr_t outer) {
    cu::ScriptFunction::Frame f(spawn_);
    f.Set("ObjectClass", cls);
    f.Set("Outer", outer);
    f.Call(statics_);
    return f.Get<std::uintptr_t>("ReturnValue");
}

std::uintptr_t Stereo::MakeCanvas(std::int32_t width, std::int32_t height) {
    cu::ScriptFunction::Frame f(makeCanvas_);
    f.Set("WorldContextObject", client_);
    f.Set("CanvasRenderTarget2DClass", canvas_);
    f.Set("Width", width);
    f.Set("Height", height);
    f.Call(defaultCanvas_);
    return f.Get<std::uintptr_t>("ReturnValue");
}

// The engine's texture for a CanvasRenderTarget2D of the size and format it has by now.
void Stereo::MakeResource(std::uintptr_t canvasTarget) {
    using ProcessEvent = void(__fastcall*)(std::uintptr_t, std::uintptr_t, void*);
    reinterpret_cast<ProcessEvent>(d_.processEvent)(canvasTarget, updateTarget_, nullptr);
}

std::uintptr_t Stereo::NewTarget(std::uintptr_t outer, std::int32_t width, std::int32_t height, std::uint8_t format) {
    if (canvas_) {
        const std::uintptr_t target = spawns_ ? Spawn(canvas_, outer) : MakeCanvas(width, height);
        if (!target) return 0;
        *reinterpret_cast<std::int32_t*>(target + canvasFields_[0]) = width;
        *reinterpret_cast<std::int32_t*>(target + canvasFields_[1]) = height;
        *reinterpret_cast<std::uint8_t*>(target + canvasFields_[2]) = format;
        MakeResource(target);
        return target;
    }
    cu::ScriptFunction::Frame f(makeTarget_);
    f.Set("WorldContextObject", outer);
    f.Set("Width", width);
    f.Set("Height", height);
    f.Set("Format", format);
    f.Call(rendering_);
    return f.Get<std::uintptr_t>("ReturnValue");
}

void Stereo::MakeTarget(int width, int height) {
    const std::uint64_t now = GetTickCount64();
    if (!kept_.Asks(now)) return MissedFrame(kNoTarget);
    const bool anew = !kept_.Alive();
    // An object with nothing pointing at it goes with the next garbage collection. The engine object lives as
    // long as the game, and the spare player is the outer of the picture, which so keeps it too, where the picture
    // was spawned with one.
    const auto emptyField = [&](std::uintptr_t but) {
        const std::uintptr_t engine = d_.objects.Outer(player_);
        std::uintptr_t at = 0;
        const char* const name = EmptyEngineField([&](const char* asked) -> std::optional<std::uintptr_t> {
            const auto field = refl_.Find(d_.objects.Class(engine), asked);
            if (!field || field->size != 8 || engine + field->offset == but) return std::nullopt;
            at = engine + field->offset;
            return ReadAt<std::uintptr_t>(at);
        });
        if (!name) throw std::runtime_error("the engine object has no empty field to keep what 3D has it make by");
        return std::pair(name, at);
    };
    std::pair<const char*, std::uintptr_t> field{}, own{};
    if (anew) field = emptyField(0);
    if (anew && !spawns_) own = emptyField(field.second);
    const std::uintptr_t player = anew ? MakeSpare() : kept_.Player();
    // The right eye's own, where it has one, is the other's outer, which keeps it.
    const std::uintptr_t rights = copy_ ? NewTarget(player, width, height, format_) : 0;
    const std::uintptr_t object = copy_ && !rights ? 0 : NewTarget(copy_ ? rights : player, width * 2, height, format_);
    if (!object) {
        kept_.Refused(now);
        return MissedFrame(kNoTarget);
    }
    if (anew) {
        kept_.Keep(player, field.second, object, own.second);
        log::Line("3d: the eyes' picture is kept by the engine's %s, which this game leaves empty", field.first);
        if (own.first) log::Line("3d: and the right eye's player by its %s", own.first);
        log::Line("3d: the right eye has a view state of its own (LocalPlayer +0x%zx%s)", viewState_.at, viewState_.array ? ", an array" : "");
    } else {
        kept_.Keep(object);
    }
    given_.Something();
    target_ = {object, ReadAt<std::int32_t>(object + cu::kUObjectIndex), width, height};
    right_ = {};
    if (!copy_) return;
    copy_->Made(object);
    right_ = {rights, ReadAt<std::int32_t>(rights + cu::kUObjectIndex), width, height};
}

void Stereo::LookForTexture() {
    if (++target_.looks > kTextureLooks) throw std::runtime_error("the eyes' render target has no Direct3D texture that can be found");
    const cameraunlock::memory::Memory& mem = *d_.objects.mem;
    const auto rights = [&](std::uintptr_t rhi) {
        return direct3D12_ ? ResourceIn(mem, rhi, right_.width, right_.height) != nullptr : TextureIn(mem, rhi, right_.width, right_.height) != nullptr;
    };
    if (copy_ && !right_.Ready() && !Holds(right_, rights)) return;
    if (!Holds(target_, [&](std::uintptr_t rhi) { return WatchTexture(rhi); })) return;
    HoldSettings();
    const ue::HeldTexture& held = target_.texture;
    log::Line("3d: both eyes are drawn into one picture of %d x %d (GetRenderTargetTexture is virtual %zu%s)%s", target_.width * 2, target_.height,
              held.getters.front().slot, held.held == held.texture ? "" : ", from the pooled target it is in",
              copy_ ? ", the right one by way of a picture of its own" : "");
}

bool Stereo::Holds(Target& target, const std::function<bool(std::uintptr_t)>& is) {
    const cameraunlock::memory::Memory& mem = *d_.objects.mem;
    for (const std::uintptr_t resource : ue::ObjectsIn(mem, code_.Map(), target.object, targetSize_))
        if (const auto held = ue::FindHeldTexture(mem, code_.Map(), resource, kResourceSpan, is)) {
            target.texture = *held;
            return true;
        }
    return false;
}

bool Stereo::WatchTexture(std::uintptr_t rhi) {
    const cameraunlock::memory::Memory& mem = *d_.objects.mem;
    if (direct3D12_) {
        const ComPtr<ID3D12Resource> eyes = ResourceIn(mem, rhi, target_.width * 2, target_.height);
        if (eyes) split12_.Watch(eyes.Get());
        return eyes;
    }
    const ComPtr<ID3D11Texture2D> eyes = TextureIn(mem, rhi, target_.width * 2, target_.height);
    if (eyes) split_.Watch(eyes.Get());
    return eyes;
}

void Stereo::Unwatch() {
    if (direct3D12_) split12_.Unwatch();
    else split_.Unwatch();
}

float Stereo::Get(const wchar_t* name) {
    if (!holds_) return told_.At(name, Menu(name));
    const std::wstring asking = name;
    const EngineString asked(asking);
    cu::ScriptFunction::Frame f(getSetting_);
    f.SetBytes("VariableName", &asked, sizeof asked);
    f.Call(system_);
    return f.Get<float>("ReturnValue");
}

std::wstring Stereo::Text(const wchar_t* name) {
    const std::wstring asking = name;
    const EngineString asked(asking);
    cu::ScriptFunction::Frame f(getText_);
    f.SetBytes("VariableName", &asked, sizeof asked);
    f.Call(system_);
    struct Answer {
        const wchar_t* data;
        std::int32_t num, max;
    };
    const auto now = f.Get<Answer>("ReturnValue");
    return now.data && now.num > 1 ? std::wstring(now.data, static_cast<std::size_t>(now.num) - 1) : std::wstring{};
}

// The engine writes a warning to its log each time it is asked for one that it does not have.
bool Stereo::Has(const wchar_t* name) {
    if (!holds_ && menu_ && !menu_->Has(name)) return false;
    if (!tellsText_) return true;
    const auto [at, asked] = has_.try_emplace(name);
    if (asked) at->second = !Text(name).empty();
    return at->second;
}

void Stereo::Command(const std::wstring& line) {
    const EngineString command(line);
    cu::ScriptFunction::Frame f(command_);
    f.Set("WorldContextObject", cu::Live(d_.objects, client_, clientIndex_) ? client_ : 0);
    f.SetBytes("Command", &command, sizeof command);
    f.Call(console_);
}

void Stereo::Set(const wchar_t* name, float value) {
    // Nine digits bring any float back as it was, and a whole number comes out without a point.
    Command(std::format(L"{} {:.9g}", name, value));
    if (!holds_) told_.Told(name, value);
    const float now = Get(name);
    if (++sets_[std::wstring(name) + (now == value ? L"" : L" stayed")] > kSetsSaid) return;
    log::Line("3d: %ls %g%s", name, now, now == value ? "" : ", which the engine did not change as asked");
}

void Stereo::Unset(const wchar_t* name) { Command(std::wstring(L"unsetcvar ") + name); }

std::optional<float> Stereo::Menu(const wchar_t* name) {
    if (menu_) return menu_->At(name);
    if (!tellsMenu_) return std::nullopt;
    const bool vsync = std::wstring_view(name) == L"r.VSync";
    if (!vsync && std::wstring_view(name) != L"t.MaxFPS") return std::nullopt;
    cu::ScriptFunction::Frame in(settingsInUse_);
    in.Call(tellsMenu_);
    const auto settings = in.Get<std::uintptr_t>("ReturnValue");
    if (!settings) return std::nullopt;
    cu::ScriptFunction::Frame f(vsync ? vsyncIn_ : limitIn_);
    f.Call(settings);
    return vsync ? (f.Get<bool>("ReturnValue") ? 1.f : 0.f) : f.Get<float>("ReturnValue");
}

void Stereo::FitCanvas() {
    if (canvasStays_ || !controllerAt_) return;
    try {
        if (!hudCanvas_) hudCanvas_.emplace(d_, refl_);
        hudCanvas_->Follow(ReadAt<std::uintptr_t>(player_ + controllerAt_), {target_.width, target_.height}, windowSize_);
    } catch (const std::exception& e) {
        canvasStays_ = true;
        log::Line("vr: a HUD that draws on the engine's canvas may be cut off or out of place: %s", e.what());
    }
}

// UE 5.8 can be told to order the GPU's work by enhanced barriers. A picture under those has a layout in
// place of the state SplitD3D12 follows. 1 is the older kind, and what the engine comes with.
void Stereo::CheckBarriers() {
    if (!tellsText_) return;
    const std::wstring now = Text(L"r.D3D12.PreferredBarrierImplementation");
    if (!now.empty() && now != L"1")
        throw std::runtime_error("the game uses Direct3D 12's enhanced barriers, which 3D does not follow");
}

// The render thread reads a setting at more than one point of a frame. A change between two of them leaves what
// the first began: the boxes r.HZBOcclusion has tested then outlive the memory they are in, and the game dies
// once it is on again. To read a picture back, the engine first finishes every frame it was handed.
bool Stereo::Finish() {
    const std::uintptr_t context = cu::Live(d_.objects, client_, clientIndex_) ? client_ : 0;
    const std::uintptr_t picture = context ? NewTarget(context, 1, 1, readable_) : 0;
    if (!picture) return false;
    if (canvas_) {
        // The engine does the same before it frees a texture's resource, which it does here to make it anew.
        MakeResource(picture);
        return true;
    }
    cu::ScriptFunction::Frame f(readPixel_);
    f.Set("WorldContextObject", context);
    f.Set("TextureRenderTarget", picture);
    f.Set("X", std::int32_t{0});
    f.Set("Y", std::int32_t{0});
    f.Call(rendering_);
    return true;
}

// Its setting stays on from a screen that takes HDR to one that does not, where it does nothing.
bool Stereo::DrawsHdr() {
    if (!system_ || !Get(L"r.HDR.EnableHDROutput")) return false;
    if (!userSettings_) return true;
    cu::ScriptFunction::Frame f(takesHdr_);
    f.Call(userSettings_);
    return f.Get<bool>("ReturnValue");
}

void Stereo::HoldSettings() {
    // The engine lays its interface over the scene itself then, in a back buffer of brightnesses and not of colours.
    if (DrawsHdr())
        throw std::runtime_error("the game's HDR output is on, which 3D does not draw; turn HDR off in the game's settings and start the game again");
    if (console_ && !engineLimits_.empty() && Finish()) {
        for (const std::string& limit : engineLimits_) {
            Command(std::wstring(limit.begin(), limit.end()));
            log::Line("3d: the engine is told %s, for as long as the game runs", limit.c_str());
        }
        engineLimits_.clear();
    }
    if (holds_) held_.Hold();
    if (!eyeByEye_) return;
    if (copy_) {
        // An engine that has this one says what its settings are at.
        if (holds_) apart_.Hold();
        return;
    }
    if (holds_) {
        grows_.Hold();
        return;
    }
    // An engine that does not say what a setting is at has this one as it came.
    if (console_ && !grew_ && Finish()) {
        Command(std::format(L"{} {}", kHeldEyeByEye[0].name, kHeldEyeByEye[0].value));
        grew_ = true;
    }
}

bool Stereo::GiveEyeByEyeBack() {
    if (!grows_.GiveBack() || !apart_.GiveBack()) return false;
    if (!grew_) return true;
    if (!Finish()) return false;
    Command(std::format(L"{} 0", kHeldEyeByEye[0].name));
    grew_ = false;
    return true;
}

Stereo::Share Stereo::ShareNow() const {
    const std::uintptr_t at = player_ + shareAt_;
    if (d_.layout.realSize == 8) {
        const auto s = ReadAt<std::array<double, 4>>(at);
        return {s[0], s[1], s[2], s[3]};
    }
    const auto s = ReadAt<std::array<float, 4>>(at);
    return {s[0], s[1], s[2], s[3]};
}

void Stereo::SetShare(const Share& s) {
    const std::uintptr_t at = player_ + shareAt_;
    if (d_.layout.realSize == 8) *reinterpret_cast<std::array<double, 4>*>(at) = {s.x, s.y, s.w, s.h};
    else
        *reinterpret_cast<std::array<float, 4>*>(at) = {static_cast<float>(s.x), static_cast<float>(s.y), static_cast<float>(s.w), static_cast<float>(s.h)};
}

void Stereo::SwapViewStates() {
    auto* const a = reinterpret_cast<std::uint8_t*>(player_ + viewState_.SwapAt());
    std::swap_ranges(a, a + viewState_.SwapSize(), reinterpret_cast<std::uint8_t*>(kept_.Player() + viewState_.SwapAt()));
}

void* Stereo::StandIn(int slot, void* viewport) {
    const auto i = static_cast<std::size_t>(slot);
    if (copy_) Stand(g_rights[i], viewport, right_.texture, {right_.width, right_.height});
    Stand(g_standIns[i], viewport, target_.texture, {target_.width * 2, target_.height});
    return g_standIns[i].bytes;
}

void Stereo::LendClientViewport(std::uintptr_t client, void* viewport) {
    if (!clientViewportAt_) {
        std::array<std::uintptr_t, kClientWords> words{};
        for (std::size_t i = 0; i < words.size() && d_.objects.mem->Get(client + i * 8, words[i]); ++i) {}
        const std::optional<std::size_t> at = OnlyAt(words, reinterpret_cast<std::uintptr_t>(viewport));
        if (!at) throw std::runtime_error("where the game's viewport client holds its viewport was not found");
        clientViewportAt_ = *at * 8;
        log::Line("3d: the game's viewport client holds its viewport at 0x%zx, and the eyes' as a frame begins, for the game's HUD", *clientViewportAt_);
    }
    lent_.Lend(reinterpret_cast<void**>(client + *clientViewportAt_), viewport, into_);
}

void Stereo::Stand(StandInViewport& s, void* viewport, const ue::HeldTexture& texture, std::array<std::int32_t, 2> size) {
    const cameraunlock::memory::Memory& mem = *d_.objects.mem;
    const auto from = reinterpret_cast<std::uintptr_t>(viewport);
    if (!CopyAround(mem, from, s.before, s.bytes, 0x200)) throw std::runtime_error("the game's viewport does not read");
    const std::uintptr_t vtable = mem.Ptr(from);
    s.vtable = {};
    if (!mem.Get(vtable - 8, s.vtable[0])) throw std::runtime_error("the game's viewport has no vtable that reads");
    const std::vector<std::uintptr_t> functions = ue::VtableEntries(mem, code_.Map(), vtable);
    std::copy(functions.begin(), functions.end(), s.vtable.begin() + 1);
    if (functions.size() < ue::kTextureGetters) throw std::runtime_error("the game's viewport has a vtable that is too short");
    s.held = texture.held;
    for (const ue::TextureGetter& g : texture.getters) {
        s.vtable[1 + g.slot] = reinterpret_cast<std::uintptr_t>(TextureDetourAt(g.slot));
        s.answers[g.slot] = g.into ? reinterpret_cast<const void*>(s.held + *g.into) : &s.held;
    }
    *reinterpret_cast<std::uintptr_t*>(s.bytes) = reinterpret_cast<std::uintptr_t>(&s.vtable[1]);
    *reinterpret_cast<std::array<std::int32_t, 2>*>(s.bytes + *sizeAt_) = size;
}

template <std::size_t Slot>
const void* __fastcall Stereo::TextureDetour(const void* viewport) {
    return AnswerTexture(viewport, Slot);
}

Stereo::TextureFn Stereo::TextureDetourAt(std::size_t slot) {
    static constexpr auto kDetours = []<std::size_t... N>(std::index_sequence<N...>) {
        return std::array<TextureFn, sizeof...(N)>{&TextureDetour<N>...};
    }(std::make_index_sequence<ue::kTextureGetters>());
    return kDetours[slot];
}

const void* Stereo::AnswerTexture(const void* viewport, std::size_t getter) {
    for (const StandInViewport& right : g_rights)
        if (viewport == right.bytes) return right.answers[getter];
    for (std::size_t i = 0; i < g_standIns.size(); ++i) {
        if (viewport != g_standIns[i].bytes) continue;
        const int slot = static_cast<int>(i);
        if (GetCurrentThreadId() != g_stereo->drawing_.load(std::memory_order_relaxed)) g_stereo->shared_.Share(*g_stereo->d_.objects.mem, g_stereo->code_.Map());
        g_stereo->shown_.store(slot, std::memory_order_relaxed);
        g_stereo->together_.Asked(i);
        // The engine asks more than once a frame.
        if (g_stereo->frames_.Asked(i)) {
            g_stereo->coming_.Asked(slot, GetCurrentThreadId());
            g_stereo->split12_.Drew(slot, g_stereo->wipes_[i].load(std::memory_order_relaxed));
        }
        return g_standIns[i].answers[getter];
    }
    std::abort();  // the vtable is on the stand-ins only
}

void Stereo::Compose() {
    if (std::exchange(composes_, true)) return;
    view::ComposeD3D11Frames(&ComposeFrame);
    view::ComposeD3D12Frames(&ComposeFrame12);
}

bool Stereo::Prepare(void* viewport, std::optional<std::array<int, 2>> eye) {
    if (!Wanted() || !calcEntry_) return false;
    Compose();
    if (view::AimMarkerSettled() && !view::AimMarkerDraws()) throw std::runtime_error("the overlay that shows it did not install");
    const std::optional<view::Renderer> renderer = view::OverlayRenderer();
    if (!renderer) return false;
    if (*renderer != view::Renderer::D3D11 && *renderer != view::Renderer::D3D12)
        throw std::runtime_error("the game draws with something other than Direct3D 11 or 12");
    if (*renderer == view::Renderer::D3D12 && !direct3D12_) {
        CheckBarriers();
        direct3D12_ = true;
    }
    // Split screen has each player in a part of the screen, and there is no room for two eyes each.
    if (!(ShareNow() == Share{})) return false;
    const cameraunlock::memory::Memory& mem = *d_.objects.mem;
    const auto at = reinterpret_cast<std::uintptr_t>(viewport);
    if (!sizeAt_) {
        RECT rc{};
        if (!GetClientRect(window_.load(), &rc) || rc.right <= 0 || rc.bottom <= 0) return false;
        sizeAt_ = ue::FindSize(mem, at, kViewportSpan, rc.right, rc.bottom);
        // The window may be on its way to another size.
        if (!sizeAt_) {
            MissedFrame("the size of the game's viewport was not found in it");
            return false;
        }
    }
    const std::array<std::int32_t, 2> size = eye ? *eye : ReadAt<std::array<std::int32_t, 2>>(at + *sizeAt_);
    if (size[0] < 16 || size[1] < 16) return false;
    const bool settled = size_.Is(size[0], size[1], GetTickCount64());
    const bool live = target_.object && cu::Live(d_.objects, target_.object, target_.index);
    if (target_.object && Outdated({target_.width, target_.height}, {size[0], size[1]}, live)) {
        Unwatch();
        target_ = right_ = {};
        if (AgainAtOnce(eye.has_value(), live)) MakeTarget(size[0], size[1]);
    }
    if (!target_.object) {
        if (settled) MakeTarget(size[0], size[1]);
        else MissedFrame("the game's picture does not keep one size");
        return false;
    }
    if (!target_.Ready()) LookForTexture();
    else if (++sinceSettings_ % kSettingsEvery == 0) HoldSettings();
    return target_.Ready() && Splits();
}

bool Stereo::Splits() {
    if (!direct3D12_) return split_.Ready();
    if (const char* const why = split12_.Lost()) NotNow(why);
    return split12_.Ready();
}

// The frame limit, the light shafts and the depth of field are the player's own again as soon as VR is down, though 3D may go on.
void Stereo::HoldPace(bool headset) {
    // The first Draw comes before the player, by whom the engine is known.
    if (!holds_ && !tellsMenu_ && !(menu_ && menu_->Known())) return;
    if (!headset) {
        if (pace_.GiveBack() && plain_.GiveBack()) sincePace_ = 0;
    } else if (sincePace_++ % kSettingsEvery == 0) {
        try {
            pace_.Hold();
            if (holds_) plain_.Hold();
        } catch (const std::exception& e) {
            if (!std::exchange(saidPace_, true)) log::Line("vr: vsync or the frame limit cannot be held off, and may slow the headset down: %s", e.what());
        }
    }
}

bool Stereo::HoldMade() {
    if (!holds_) return true;
    // An engine that cannot say whether it has them is asked less often, until NVIDIA's part of it is there or one was on.
    const bool may = tellsText_ || made_.Any() || GetModuleHandleW(L"sl.interposer.dll");
    if (!may && sinceMade_++ % kSettingsEvery) return true;
    if (made_.Hold()) return true;
    sinceMade_ = 0;
    NotNow("the game's frame generation is on");
    return false;
}

LevelHold::Controller Stereo::LevelOf(std::uintptr_t controller) const {
    if (!controller) return {};
    return {controller, ReadAt<std::int32_t>(controller + cu::kUObjectIndex), d_.objects.Outer(controller)};
}

// Asked before the frame: the first one of a level is already flat.
bool Stereo::HoldLevel() {
    if (menus_.empty()) return false;
    const auto controller = ReadAt<std::uintptr_t>(player_ + controllerAt_);
    const LevelHold::Controller level = LevelOf(controller);
    // Nothing is played under the main menu's.
    const bool menu = !level_.Began(level) && controller && cu::ClassMatches(d_.objects, refl_, d_.objects.Class(controller), menus_);
    const bool holds = !menu && level_.Holds(level, GetTickCount64());
    if (std::exchange(levelHeld_, holds) != holds)
        log::Line(holds ? "stereo: flat from here until play has begun in the level that loads" : "stereo: no longer kept flat for a level that loads");
    return holds;
}

void Stereo::FollowMenu() {
    if (!pace_.Follows() || ++sinceMenu_ % kSettingsEvery) return;
    try {
        pace_.Follow();
    } catch (const std::exception& e) {
        if (!std::exchange(saidMenu_, true)) log::Line("vr: vsync and the frame limit do not follow the game's menu: %s", e.what());
    }
}

// What the frame needs to be drawn for a player who stands inside. Without all of it, it is flat.
bool Stereo::PrepareInside(void* viewport) {
    const vr::View* const v = headset_.Now();
    if (!plays_ || !v || !Prepare(viewport, std::array{static_cast<int>(v->width), static_cast<int>(v->height)})) return false;
    if (!effects_) effects_.emplace(refl_, *d_.objects.mem);
    return true;
}

// Whether the next frame's picture will be told from those before it.
bool Stereo::InStep() {
    if (coming_.InStep()) return true;
    if (!Finish()) return false;
    coming_.StartAgain();
    return true;
}

void Stereo::LetGo() {
    inside_ = false;
    separation_ = 0;
    if (!Holds()) return;
    try {
        if ((!headset_.Up() && !(pace_.GiveBack() && plain_.GiveBack() && made_.GiveBack())) || !held_.GiveBack() || !GiveEyeByEyeBack()) {
            if (++unanswered_ == kUnanswered) log::Line("3d: stays in the game until the engine can be asked to take its settings back");
            return;
        }
    } catch (const std::exception& e) {
        // Everything that calls this is called by the engine.
        if (!std::exchange(saidStuck_, true)) log::Line("3d: the engine's settings are not given back yet: %s", e.what());
        return;
    }
    unanswered_ = 0;
    if (!made_.Any()) sinceMade_ = 0;
    // Before the view's own function, by which it is known that something is still held.
    if (const std::string why = eyeByEye_ ? eyeByEye_->LetGo() : std::string{}; !why.empty()) {
        if (!std::exchange(saidStuck_, true)) log::Line("3d: %s", why.c_str());
        return;
    }
    Unwatch();
    shared_.Off();
    kept_.LetGo();
    target_ = right_ = {};
    LetGoOfScope();
    if (!PutLensBack() || !PutCalcBack()) return;
    checked_ = {};
    exposure_ = {};
    if (given_.Off(Wanted())) log::Line("3d: off, and the engine has its own view and viewport back");
}

void Stereo::Draw(DrawFn draw, std::uintptr_t client, void* viewport, void* canvas, void* c) {
    into_ = viewport;
    magnifiedBefore_ = std::exchange(magnifies_, false);
    bool headset = headset_.Begin(VrOn());
    inside_ = false;
    try {
        const std::uint64_t now = GetTickCount64();
        if (headset) {
            Compose();
            if (const std::string why = presenter_.Failure(); !why.empty()) headset_.CannotBe(why);
            headset = headset_.Look(true);
        }
        HoldPace(headset);
        const bool noneMade = !headset || HoldMade();
        switch (frames_.Next(Wanted(), calcEntry_ != 0, calcEntry_ && cu::Live(d_.objects, player_, playerIndex_), now)) {
            case Trust::Step::LetGo:
                LetGo();
                if (frames_.Gone() && !HoldsView()) log::Line("3d: the game has another local player, and it starts again with that one");
                break;
            case Trust::Step::LookAgain:
                LetGo();
                if (!HoldsView() && candidates_.ShowedNothing(calc_, now))
                    log::Line("3d: no scene that 3D can draw came through the function at RVA 0x%llx, so another is looked for",
                              static_cast<unsigned long long>(calcs_.Of(calc_) - code_.Map().base));
                break;
            case Trust::Step::Stereo:
                if (HoldLevel()) break;
                if (headset) {
                    if (noneMade && PrepareInside(viewport) && InStep()) slot_ = static_cast<std::size_t>(kDepthSlots + headset_.Draw());
                } else if (Prepare(viewport, std::nullopt) && !onePicture_ && HoldMade()) {
                    plan_ = presenter_.Begin(screenCm_);
                    if (plan_) slot_ = static_cast<std::size_t>(plan_->slot);
                }
                if (slot_ && frames_.Unseen(*slot_, now)) {
                    NotNow("the game draws its scene with a view that does not come through the function that works it out");
                    slot_.reset();
                }
                break;
            case Trust::Step::Flat: break;
        }
        if (slot_ && together_.Reuse(*slot_) && ++togethers_ == kTogether) Together();
        if (slot_) {
            into_ = StandIn(static_cast<int>(*slot_), viewport);
            if (clientViewport_) LendClientViewport(client, viewport);
        }
    } catch (const std::exception& e) {
        slot_.reset();
        into_ = viewport;
        // 3D may do without what failed here for the headset.
        if (headset) headset_.CannotBe(e.what());
        else Refuse(e.what());
    }
    if (!slot_) plan_.reset();
    inside_ = slot_ && !plan_;
    seen_ = inside_;
    if (inside_) windowSize_ = ReadAt<hud_canvas::Size>(reinterpret_cast<std::uintptr_t>(viewport) + *sizeAt_);
    views_ = FrameViews(calcEntry_ != 0);
    if (composes_) coming_.Built(slot_ ? std::optional(static_cast<int>(*slot_)) : std::nullopt);
    drew_.store(GetCurrentThreadId(), std::memory_order_relaxed);
    drawing_.store(GetCurrentThreadId(), std::memory_order_relaxed);
    {
        std::optional<HeldMaterials> without;
        if (inside_ && ownScope_) without.emplace(ownScope_->Hold(scopesPawn_, scopesPawnIndex_));
        draw(client, into_, canvas, c);
    }
    lent_.Return();
    if (hudCanvas_) hudCanvas_->Done();
    drawing_.store(0, std::memory_order_relaxed);
    if (eyeByEye_ && slot_) {
        const bool apart = eyeByEye_->Over();
        together_.Drawn(*slot_, !apart);
        if (apart) togethers_ = 0;
    }
    // The engine has handed it to its renderer, and its interface, after which it is presented, is still to come.
    const bool right = views_.Result() == Scene::Right;
    if (inside_ && !(seen_ && right)) headset_.Drop(HeadsetSlot());
    inside_ = inside_ && right;
    const std::optional<std::size_t> slot = std::exchange(slot_, std::nullopt);
    plan_.reset();
    into_ = nullptr;
    Judge(slot);
}

// Where each eye has a picture of its own, both are in the left one's place then.
void Stereo::Together() {
    const std::string why = std::format("{} scenes with two eyes have not come to the engine's renderer through RVA 0x{:x}", kTogether, eyeByEye_->FunctionRva());
    if (copy_) Refuse(why);
    else log::Line("stereo: %s, so the right eye may lack what the engine draws once", why.c_str());
}

// The frame that was just drawn: in 3D as `slot`, or flat.
void Stereo::Judge(std::optional<std::size_t> slot) {
    using After = decltype(frames_)::After;
    const char* const why = views_.Elsewhere() ? "the game works out its view without the viewport it draws into"
                                               : "the view the engine works out has no perspective that can be found in it";
    switch (frames_.Drawn(views_, slot, GetTickCount64())) {
        case After::Nothing: break;
        case After::Stops: NotNow(why); break;
        case After::Missed: MissedFrame(why); break;
        case After::Right:
            candidates_.Showed(calc_);
            if (const std::uintptr_t calc = calcs_.Of(calc_); std::exchange(calcSaid_, calc) != calc)
                log::Line("3d: LocalPlayer's CalcSceneView at RVA 0x%llx (%s) works out both eyes' views",
                          static_cast<unsigned long long>(calc - code_.Map().base),
                          calcSlot_ ? std::format("slot 0x{:x}", *calcSlot_ * 8).c_str() : "not virtual");
            break;
    }
}

std::optional<std::array<double, 2>> Stereo::PerspectiveOf(const void* view) const {
    if (!view) return std::nullopt;
    return ue::FindProjection(*d_.objects.mem, reinterpret_cast<std::uintptr_t>(view), kViewSpan, d_.layout.realSize);
}

void* Stereo::Calc(CalcFn original, const void* caller, std::uintptr_t player, void* family, void* location, void* rotation, void* viewport, void* drawer, int pass) {
    const DWORD thread = GetCurrentThreadId();
    const bool drawing = thread == drawing_.load(std::memory_order_relaxed), game = thread == drew_.load(std::memory_order_relaxed);
    return headset::WorkOut(
        views_, {drawing, (drawing || game) && player == player_, drawing && viewport == into_, game && inside_},
        [&] { return original(player, family, location, rotation, viewport, drawer, pass); }, [&](void* view) { ShowSeen(view, caller); },
        [&] { return CalcFrame(original, player, family, location, rotation, viewport, drawer, pass); });
}

void* Stereo::CalcFrame(CalcFn original, std::uintptr_t player, void* family, void* location, void* rotation, void* viewport, void* drawer, int pass) {
    // Draw has asked by now whose viewport it is. What reads the client's from here on is to find the window's.
    lent_.Return();
    if (!slot_) {
        void* const view = original(player, family, location, rotation, viewport, drawer, pass);
        if (view && !frames_.Draws()) views_.WorkedOut(PerspectiveOf(view).has_value());
        return view;
    }
    // The engine puts the flag out as it makes a view of it, and both eyes have cut.
    std::uint8_t* cut = nullptr;
    if (cutByte_ >= 0)
        if (const auto controller = ReadAt<std::uintptr_t>(player + controllerAt_))
            if (const auto manager = ReadAt<std::uintptr_t>(controller + managerAt_)) cut = reinterpret_cast<std::uint8_t*>(manager + cutByte_);
    const std::uint8_t wasCut = cut ? *cut & cutMask_ : 0;
    SetShare({0, 0, 0.5, 1});
    void* const left = CalcEye(Eye::Left, [&] { return original(player, family, location, rotation, viewport, drawer, pass); });
    void* right = nullptr;
    separation_ = 0;
    const auto scale = PerspectiveOf(left);
    if (left) {
        // A view without perspective, as a map may be drawn by, is the same for both eyes.
        if (scale && plan_) {
            stereo::Depth depth = plan_->depth;
            if (const std::optional<AimedAt> aim = aim_((*scale)[0], (*scale)[1])) depth = presenter_.AimAt(plan_->slot, aim->x, aim->y, aim->distance);
            separation_ = stereo::Separation(depth, (*scale)[0]);
        }
        SetShare({RightAt(), 0, 0.5, 1});
        SwapViewStates();
        const std::uint8_t leftWith = cut ? *cut & cutMask_ : 0;
        if (cut) *cut |= fresh_ > 0 ? cutMask_ : wasCut;
        if (fresh_ > 0) --fresh_;
        alignas(16) std::array<double, 4> atThere{}, turnedThere{};
        right = CalcEye(Eye::Right, [&] { return original(player, family, atThere.data(), turnedThere.data(), viewport, drawer, pass); });
        SwapViewStates();
        if (cut) *cut = static_cast<std::uint8_t>((*cut & ~cutMask_) | leftWith);
    }
    SetShare({});
    if (inside_ && !(left && right)) seen_ = false;
    if (left) views_.WorkedOut(scale.has_value());
    if (scale && right && waiting_.Over()) log::Line(plan_ ? "3d: the game is in 3D again" : "3d: the player is inside the game again");
    if (inside_ && left) FitCanvas();
    if (left && right) {
        const auto l = reinterpret_cast<std::uintptr_t>(left), r = reinterpret_cast<std::uintptr_t>(right);
        CheckViews(l, r);
        ShareExposure(l, r);
        lights_.Hold();
        decals_.Hold();
        try {
            if (eyeByEye_) eyeByEye_->Next(reinterpret_cast<std::uintptr_t>(family), l, r, RightApart());
        } catch (const std::exception& e) {
            Refuse(e.what());
        }
    }
    return left;
}

// Of a view the game has worked out for itself between two frames, to pick what to draw by.
void Stereo::ShowSeen(void* view, const void* caller) {
    const auto rva = static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(caller) - code_.Map().base);
    const bool says = saidSeen_.size() < kSeenSaid && saidSeen_.insert(caller).second;
    if (!seenFrom_) {
        if (says) log::Line("vr: the game works out a view for itself, from RVA 0x%llx, and it is its own camera's", rva);
        return;
    }
    const std::optional<Seen> seen = seenFrom_();
    if (!seen) return;
    const auto put = [&]<class T>(T) {
        const auto read = [&](std::uintptr_t from, void* to, std::size_t bytes) { return d_.objects.mem->Read(from, to, bytes); };
        return headset::PutSeenAt<T>(reinterpret_cast<std::uintptr_t>(view), kViewSpan, read, seen->at, seen->ahead, seen->planes);
    };
    const auto at = d_.layout.realSize == sizeof(double) ? put(double{}) : put(float{});
    if (!says) return;
    if (at) log::Line("vr: a view the game works out for itself, from RVA 0x%llx, has the frustum of what the eyes see (at +0x%zx of it)", rva, *at);
    else log::Line("vr: a view the game works out for itself has no frustum that can be found in it, so what the game picks by it is what its own camera sees");
}

EyeByEye::Apart Stereo::RightApart() {
    if (!copy_) return {};
    const bool unreal5 = d_.layout.realSize == sizeof(double);
    return {reinterpret_cast<std::uintptr_t>(into_), reinterpret_cast<std::uintptr_t>(g_rights[*slot_].bytes), unreal5,
            [this] {
                if (!copy_->Copy(client_, right_.object, target_.object, target_.width, target_.height) && !std::exchange(saidCanvas_, true))
                    log::Line("3d: the engine gives no canvas on the eyes' picture, and the right eye has nothing new in it");
            }};
}

// One eye's view, by `calc`. Of a player who stands inside, it has the eye's own edges and none of the effects that are
// drawn over a picture, or the frame is not seen.
void* Stereo::CalcEye(Eye eye, const std::function<void*()>& calc) {
    const bool watched = lensEntry_ != 0;
    lensesSet_ = 0;
    eye_ = eye;
    void* const view = calc();
    eye_ = Eye::None;
    if (!inside_) return view;
    const bool planted = effects_->Quiet(reinterpret_cast<std::uintptr_t>(view));
    if (!view) return view;
    if (lensesSet_ > 0) {
        lensMisses_ = 0;
        if (!std::exchange(lensRight_, true))
            log::Line("vr: LocalPlayer's GetProjectionData at RVA 0x%llx is given each eye's own edges",
                      static_cast<unsigned long long>(lenses_.Of(lens_) - code_.Map().base));
    } else {
        if (++lensMisses_ == kLensMisses) headset_.CannotBe("the function that works out the player's projection was not found");
        if (watched && !lensRight_ && !enginesLens_) {
            notLens_.insert(lenses_.Of(lens_));
            PutLensBack();
        }
    }
    if (!lensesSet_ || planted) seen_ = false;
    return view;
}

void Stereo::CheckViews(std::uintptr_t left, std::uintptr_t right) {
    const auto rect = ue::FindEyeRects(*d_.objects.mem, left, right, kViewSpan, target_.width, target_.height, copy_ ? 0 : target_.width);
    // The engine wipes its back buffer where the views leave a part of its picture free: a gap between them, or the right half
    // where both are at the left.
    wipes_[*slot_].store(copy_ || (rect && (*rect)[2] - (*rect)[0] < target_.width), std::memory_order_relaxed);
    Checked& checked = checked_[inside_];
    if (checked.seen) return;
    if (!rect) {
        if (++checked.misses <= kViewChecks) return;
        const char* const kWhy = copy_ ? "the engine does not give each eye's view the whole of its picture" : "the engine does not put the two eyes' views side by side";
        if (inside_) headset_.CannotBe(kWhy);
        else Refuse(kWhy);
        return;
    }
    checked.seen = true;
    if (inside_) {
        log::Line("vr: the eyes' views are %d,%d to %d,%d of their halves", (*rect)[0], (*rect)[1], (*rect)[2], (*rect)[3]);
        return;
    }
    log::Line("3d: the eyes' views are %d,%d to %d,%d of their halves, %.2f cm apart", (*rect)[0], (*rect)[1], (*rect)[2], (*rect)[3], separation_);
}

// Each view state adapts to the light by itself, and what one eye alone sees at its side made it up to half a stop darker or
// brighter than the other. The engine gives the second eye of a headset the first one's exposure here.
void Stereo::ShareExposure(std::uintptr_t left, std::uintptr_t right) {
    const cameraunlock::memory::Memory& mem = *d_.objects.mem;
    const std::uintptr_t first = viewState_.Of(mem, player_), second = viewState_.Of(mem, kept_.Player());
    if (!first || !second) return;
    if (exposure_.Looks()) {
        const std::size_t apart = left < right ? right - left : left - right;
        switch (exposure_.Look(ue::FindExposure(mem, left, first, right, second, std::min(apart, kWholeView)))) {
            case SamePlace::Now::Found:
                shared_.Off();
                log::Line("3d: both eyes have the left one's exposure (at +0x%zx of a view)", *exposure_.At());
                break;
            case SamePlace::Now::GivenUp:
            case SamePlace::Now::Looking: break;
        }
    }
    if (exposure_.Late()) shared_.States(first, second);
    // None where the engine draws no post processing.
    if (const auto at = exposure_.At(); at && mem.Ptr(right + *at) == second) *reinterpret_cast<std::uintptr_t*>(right + *at) = first;
}

void Stereo::ToRightEye(cu::FVector& location, const cu::FRotator& rotation) const {
    const cu::FVector right = cu::QuatRotateVec(cu::QuatFromEulerDeg(rotation.Pitch, rotation.Yaw, rotation.Roll), {0, 1, 0});
    location.X += right.X * separation_;
    location.Y += right.Y * separation_;
    location.Z += right.Z * separation_;
}

Stereo::Whole::Whole(Stereo* s) : s_(s && s->slot_ && s->player_ && !(s->ShareNow() == Share{}) ? s : nullptr) {
    if (!s_) return;
    s_->SetShare({});
    s_->whole_ = true;
}

Stereo::Whole::~Whole() {
    if (!s_) return;
    s_->whole_ = false;
    s_->SetShare({s_->RightEye() ? s_->RightAt() : 0.0, 0, 0.5, 1});
}

bool Stereo::ComposeFrame(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* screen, const view::Mark& mark) {
    return g_stereo->PresentFrame(device, context, screen, mark);
}

bool Stereo::PresentFrame(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* screen, const view::Mark& mark) {
    std::optional<stereo::SplitD3D11::Pictures> frame;
    bool whole = false;
    const int slot = shown_.load(std::memory_order_relaxed);
    const bool depth = slot < kDepthSlots;
    // The game thread may change it meanwhile.
    const bool up = headset_.Up();
    try {
        frame = split_.Presenting(device, context, screen, up);
        if (frame && depth && !up) {
            presenter_.TookAll(device, context, frame->eyes, frame->hud, slot);
            whole = true;
        }
    } catch (const std::exception& e) {
        Refuse(e.what());
    }
    const std::optional<int> came = coming_.Presents(frame.has_value(), GetCurrentThreadId()).slot;
    if (up) {
        // Both hand their pictures to HeadStart by the same name.
        if (!headset_.Shows()) presenter_.LetGo();
        // One that was still drawn in 3D as VR came up goes by, and the headset keeps what it has.
        if (!frame) headset_.Show(device, screen, frame, 0);
        else if (came && *came >= kDepthSlots) {
            const auto magnified = [&] {
                const std::lock_guard<std::mutex> hold(lock_);
                return headset_.ThroughGlass(*came - kDepthSlots) ? magnified_ : nullptr;
            }();
            headset_.Show(device, screen, frame, *came - kDepthSlots, magnified.Get());
        }
        split_.Presented();
        return true;
    }
    headset_.Down();
    // Refused for good, the game's picture is its own, once what was drawn in 3D has been shown.
    const bool over = !whole && Refused();
    if (over) presenter_.LetGo();
    const bool drawn = !over && presenter_.Present(device, context, screen, mark);
    split_.Presented();
    return drawn;
}

bool Stereo::ComposeFrame12(ID3D12Device* device, ID3D12CommandQueue* queue, ID3D12Resource* screen, const view::Mark& mark) {
    return g_stereo->PresentFrame12(device, queue, screen, mark);
}

bool Stereo::PresentFrame12(ID3D12Device* device, ID3D12CommandQueue* queue, ID3D12Resource* screen, const view::Mark& mark) {
    static constexpr view::Follow12 kFollow = {[](ID3D12CommandQueue* queue, UINT count, ID3D12CommandList* const* lists) { g_stereo->split12_.Submitted(queue, count, lists); },
                                               [](ID3D12Resource* next, ID3D12CommandQueue* queue) { g_stereo->split12_.Presented(next, queue); }};
    std::optional<stereo::Pictures12> frame;
    // The game thread may change it meanwhile.
    const bool up = headset_.Up();
    // Both hand their pictures to HeadStart by the same name.
    if (up && !headset_.Shows()) {
        presenter12_.Release();
        split12_.ShownBy(headset_);
    }
    try {
        frame = split12_.Presenting(device, queue, screen);
        view::FollowD3D12(split12_.Watches() ? &kFollow : nullptr);
    } catch (const std::exception& e) {
        Refuse(e.what());
    }
    // A frame that may have no picture: only the game thread knows it for a flat one.
    const SlotsComing::Came came = coming_.Presents(false, GetCurrentThreadId());
    const bool depth = came.slot && *came.slot < kDepthSlots;
    if (up) {
        if (depth || (frame && !came.known)) {
            // One that was still drawn in 3D as VR came up goes by, and the headset keeps what it has.
            if (frame) headset_.ClearEyes(frame->eyes, frame->eyesState, frame->drawnOn);
        } else {
            const std::optional<int> slot = came.slot ? std::optional(*came.slot - kDepthSlots) : std::nullopt;
            const auto magnified = [&] {
                const std::lock_guard<std::mutex> hold(lock_);
                return slot && headset_.ThroughGlass(*slot) ? magnified12_ : nullptr;
            }();
            const std::optional<D3D12_RESOURCE_STATES> state = magnified ? split12_.StateOfAlso() : std::nullopt;
            headset_.Show(device, queue, screen, frame, slot, state ? magnified.Get() : nullptr,
                          state.value_or(D3D12_RESOURCE_STATE_COMMON));
        }
        return true;
    }
    if (frame && frame->slot >= kDepthSlots) {
        // Drawn for the headset as VR went down, so the presenter has no plan for it.
        headset_.ClearEyes(frame->eyes, frame->eyesState, frame->drawnOn);
        return true;
    }
    if (headset_.Shows()) {
        split12_.ShownBy(presenter12_);
        headset_.Down();
    }
    if (!frame && Refused()) {
        presenter12_.Release();
        return false;
    }
    return presenter12_.Present(device, queue, screen, mark, frame);
}

}  // namespace uht::eyes
