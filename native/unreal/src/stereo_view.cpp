// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "stereo_view.h"

#include <algorithm>
#include <array>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <vector>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/hooks/vtable_slot.h>
#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/unreal/ue_object_sweep.h>

#include "aim_marker_overlay.h"
#include "feature_log.h"
#include "paths.h"
#include "ue_engine.h"
#include "view_scene.h"

namespace uht::eyes {
namespace {

namespace log = ::cameraunlock::logging;
namespace hooks = ::cameraunlock::hooks;
using Microsoft::WRL::ComPtr;
using view::ReadAt;

// An FSceneView is larger; what is looked for in it lies in its first fields.
constexpr std::size_t kViewSpan = 0x1800;
constexpr std::size_t kViewportSpan = 0x200;
constexpr std::size_t kResourceSpan = 0x200;
// The render thread makes the picture's texture within a few frames.
constexpr int kTextureLooks = 600;
// Views of both eyes looked at for where the engine puts them.
constexpr int kViewChecks = 120;
// Draws between two looks at the engine's settings, which the game's menu may change while 3D is on.
constexpr int kSettingsEvery = 60;
constexpr int kUnanswered = 600;
constexpr USHORT kStackDepth = 32;

// Trepang2 (4.27) turns r.HZBOcclusion on, and with two views the first one's answers come out wrong: whole
// meshes went missing from the left eye alone as the head leaned. Both eyes are right with the hardware
// queries the engine uses by default.
constexpr HeldSetting kHeldSettings[] = {
    {L"r.HZBOcclusion", 0},
    // Frames made up out of two of the game's, whose back buffer has only its HUD in it.
    {L"r.Streamline.DLSSG.Enable", 0},
    {L"r.FidelityFX.FI.Enabled", 0},
};
// A view state's exposure is measured by what it was, and settles from a wrong start over seconds. A cut
// makes it jump to what it measures, so the right eye's is right once a few frames have cut.
constexpr int kFreshFrames = 8;

// An FString, for a parameter the engine only reads.
struct EngineString {
    const wchar_t* data;
    std::int32_t num, max;
    explicit EngineString(const std::wstring& s)
        : data(s.c_str()), num(static_cast<std::int32_t>(s.size() + 1)), max(static_cast<std::int32_t>(s.size() + 1)) {}
};

Stereo* g_stereo = nullptr;

constexpr const char* kNoTarget = "the engine makes no render target for the two eyes";

// A copy of the game's FSceneViewport with ours in place of its size and its texture. Its first base,
// FViewportFrame, lies before the FViewport the engine passes around. The frames still being drawn
// each keep one, so they are never freed.
constexpr std::size_t kBefore = 0x10, kCopied = 0x1000;
struct alignas(16) StandInViewport {
    std::uint8_t before[kBefore];
    std::uint8_t bytes[kCopied];
    // The word before a vtable is its class's type information.
    std::array<std::uintptr_t, ue::kMaxVtable + 1> vtable;
    std::uintptr_t texture;  // the FRHITexture*, which the engine takes by reference
};
std::array<StandInViewport, stereo::PresenterD3D11::kSlots> g_standIns;

// D3D12Core.dll is a game's own copy or Windows' own.
constexpr const wchar_t* kDirect3D11[] = {L"d3d11.dll"};
constexpr const wchar_t* kDirect3D12[] = {L"D3D12Core.dll", L"d3d12.dll", L"d3d12SDKLayers.dll"};

template <std::size_t N>
bool In(const wchar_t* const (&modules)[N], std::uintptr_t vtable) {
    MEMORY_BASIC_INFORMATION info{};
    if (!VirtualQuery(reinterpret_cast<const void*>(vtable), &info, sizeof info) || !info.AllocationBase) return false;
    return std::ranges::any_of(modules, [&](const wchar_t* m) { return info.AllocationBase == static_cast<void*>(GetModuleHandleW(m)); });
}

// The Direct3D 11 texture of `width` x `height` an engine texture at `rhi` holds.
ComPtr<ID3D11Texture2D> TextureIn(const cameraunlock::memory::Memory& mem, std::uintptr_t rhi, int width, int height) {
    for (std::size_t at = 8; at < kResourceSpan; at += 8) {
        const std::uintptr_t p = mem.Ptr(rhi + at);
        if (!cameraunlock::memory::PlausiblePtr(p) || !mem.Ptr(p) || !In(kDirect3D11, mem.Ptr(p))) continue;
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
            if (!cameraunlock::memory::PlausiblePtr(p) || !mem.Ptr(p) || !In(kDirect3D12, mem.Ptr(p))) continue;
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

HMODULE Self() {
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&g_standIns), &self);
    return self;
}

}  // namespace

Stereo::Stereo(const ue::Discovery& discovery, const cu::Reflection& refl, const cameraunlock::memory::LoadedModule& code, double screenM,
               const std::atomic<HWND>& window, AimFn aim)
    : d_(discovery), refl_(refl), code_(code), screenCm_(screenM * 100), window_(window), aim_(std::move(aim)),
      // Slate blends the cover it draws into alpha as it does its colours, in the values the screen shows.
      presenter_(stereo::SettingsFile(paths::ForModule(Self())), {false, false}, &view::PresentOurOwn), held_(*this, kHeldSettings) {
    if (g_stereo) throw std::logic_error("a second Stereo");
    std::string why;
    shareAt_ = ue::FindViewportShare(refl, why);
    if (!shareAt_) throw std::runtime_error(why);
    const auto found = d_.objects.FindPaths({"/Script/Engine.LocalPlayer", "/Script/Engine.Default__GameplayStatics",
                                             "/Script/Engine.Default__KismetRenderingLibrary", "/Script/Engine.TextureRenderTarget2D",
                                             "/Script/Engine.PlayerCameraManager", "/Script/Engine.PlayerController"});
    playerClass_ = found[0], statics_ = found[1], rendering_ = found[2];
    if (!statics_) throw std::runtime_error("GameplayStatics is not loaded");
    if (!rendering_ || !found[3]) throw std::runtime_error("this engine version makes no render targets for script");
    const auto client = playerClass_ ? refl.Find(playerClass_, "ViewportClient") : std::nullopt;
    if (!client) throw std::runtime_error("LocalPlayer has no ViewportClient that can be found");
    viewportClient_ = client->offset;
    playerSize_ = static_cast<std::size_t>(refl.StructSize(playerClass_));
    targetSize_ = static_cast<std::size_t>(refl.StructSize(found[3]));
    const auto controller = refl.Find(playerClass_, "PlayerController");
    const auto manager = found[5] ? refl.Find(found[5], "PlayerCameraManager") : std::nullopt;
    const auto cut = found[4] ? refl.Find(found[4], "bGameCameraCutThisFrame") : std::nullopt;
    if (controller && manager && cut && refl.BoolBit(*cut, cutByte_, cutMask_)) {
        controllerAt_ = controller->offset;
        managerAt_ = manager->offset;
    } else {
        cutByte_ = -1;
    }
    try {
        getSetting_ = cu::ScriptFunction(refl, d_.processEvent, "/Script/Engine.KismetSystemLibrary:GetConsoleVariableIntValue");
        getSetting_.Param("VariableName", sizeof(EngineString));
        getSetting_.Param("ReturnValue", 4);
        command_ = cu::ScriptFunction(refl, d_.processEvent, "/Script/Engine.KismetSystemLibrary:ExecuteConsoleCommand");
        for (const char* p : {"WorldContextObject", "SpecificPlayer"}) command_.Param(p, 8);
        command_.Param("Command", sizeof(EngineString));
        system_ = d_.objects.FindPath("/Script/Engine.Default__KismetSystemLibrary");
        readPixel_ = cu::ScriptFunction(refl, d_.processEvent, "/Script/Engine.KismetRenderingLibrary:ReadRenderTargetPixel");
        for (const char* p : {"WorldContextObject", "TextureRenderTarget"}) readPixel_.Param(p, 8);
        for (const char* p : {"X", "Y"}) readPixel_.Param(p, 4);
        readable_ = cu::EnumByte(d_.objects, "/Script/Engine.ETextureRenderTargetFormat", "RTF_RGBA8");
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
    spawn_ = cu::ScriptFunction(refl, d_.processEvent, "/Script/Engine.GameplayStatics:SpawnObject");
    for (const char* p : {"ObjectClass", "Outer", "ReturnValue"}) spawn_.Param(p, 8);
    makeTarget_ = cu::ScriptFunction(refl, d_.processEvent, "/Script/Engine.KismetRenderingLibrary:CreateRenderTarget2D");
    for (const char* p : {"WorldContextObject", "ReturnValue"}) makeTarget_.Param(p, 8);
    for (const char* p : {"Width", "Height"}) makeTarget_.Param(p, 4);
    makeTarget_.Param("Format", 1);
    format_ = cu::EnumByte(d_.objects, "/Script/Engine.ETextureRenderTargetFormat", "RTF_RGB10A2");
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
}

void Stereo::NotNow(const std::string& why) {
    if (!Refused() && waiting_.Tell(GetTickCount64())) log::Line("3d: the game is flat for now: %s", why.c_str());
}

void Stereo::MissedFrame(const std::string& why) {
    if (!Refused() && waiting_.Frame(GetTickCount64())) log::Line("3d: the game is flat for now: %s", why.c_str());
}

template <std::size_t N>
void* __fastcall Stereo::CalcDetour(std::uintptr_t player, void* family, void* location, void* rotation, void* viewport, void* drawer, int pass) {
    return g_stereo->Calc(reinterpret_cast<CalcFn>(g_stereo->calcs_.Of(N)), player, family, location, rotation, viewport, drawer, pass);
}

Stereo::CalcFn Stereo::CalcDetourAt(std::size_t i) {
    static constexpr auto kDetours = []<std::size_t... N>(std::index_sequence<N...>) {
        return std::array<CalcFn, sizeof...(N)>{&CalcDetour<N>...};
    }(std::make_index_sequence<kCalcDetours>());
    return kDetours[i];
}

void Stereo::See(std::uintptr_t player) {
    if (calcEntry_ || !Wanted() || !calcLooks_.Next(true)) return;
    if (calcLooks_.Late()) NotNow("the function that works out the player's view was not found");
    const cameraunlock::memory::Memory& mem = *d_.objects.mem;
    void* frames[kStackDepth];
    const USHORT n = RtlCaptureStackBackTrace(0, kStackDepth, frames, nullptr);
    std::uintptr_t outer = 0;
    for (USHORT i = 0; i < n; ++i) {
        const std::uintptr_t root = code_.RootOf(reinterpret_cast<std::uintptr_t>(frames[i]));
        if (d_.renderFunctions.count(root)) outer = root;
    }
    if (!outer) return;
    const std::uintptr_t vtable = mem.Ptr(player);
    const std::vector<std::uintptr_t> functions = ue::VtableEntries(mem, code_.Map(), vtable);
    for (std::size_t i = 0; i < functions.size(); ++i) {
        if (functions[i] != outer && code_.RootOf(functions[i]) != outer) continue;
        const std::optional<std::size_t> detour = calcs_.DetourFor(functions[i]);
        if (!detour) return NotNow("too many functions were taken for the one that works out the player's view");
        // Found, though it is not taken yet.
        if (!candidates_.Takes(*detour, GetTickCount64())) return calcLooks_.Again();
        try {
            player_ = player;
            playerIndex_ = ReadAt<std::int32_t>(player + cu::kUObjectIndex);
            client_ = ReadAt<std::uintptr_t>(player + viewportClient_);
            clientIndex_ = client_ ? ReadAt<std::int32_t>(client_ + cu::kUObjectIndex) : -1;
            calc_ = *detour;
            calcEntry_ = vtable + i * 8;
            hooks::SwapSlot(reinterpret_cast<void**>(calcEntry_), reinterpret_cast<void*>(CalcDetourAt(calc_)), "LocalPlayer's CalcSceneView");
        } catch (const std::exception& e) {
            if (ReadAt<std::uintptr_t>(calcEntry_) != reinterpret_cast<std::uintptr_t>(CalcDetourAt(calc_))) calcEntry_ = 0;
            return Refuse(e.what());
        }
        calcSlot_ = i * 8;
        frames_.Taken(GetTickCount64());
        return;
    }
}

bool Stereo::PutCalcBack() {
    if (!calcEntry_) return true;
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

std::uintptr_t Stereo::MakeSpare() {
    const cameraunlock::memory::Memory& mem = *d_.objects.mem;
    const std::size_t from = static_cast<std::size_t>(viewportClient_);
    const std::optional<ue::ViewStateSlot> slot = ue::FindViewState(mem, code_.Map(), player_, from, playerSize_);
    if (!slot) throw std::runtime_error("the player's view state was not found in LocalPlayer");
    viewState_ = *slot;
    cu::ScriptFunction::Frame f(spawn_);
    f.Set("ObjectClass", playerClass_);
    f.Set("Outer", d_.objects.Outer(player_));
    f.Call(statics_);
    const std::uintptr_t spare = f.Get<std::uintptr_t>("ReturnValue");
    if (!spare) throw std::runtime_error("the engine made no second LocalPlayer for the right eye's view state");
    fresh_ = kFreshFrames;
    // It has a world through its viewport client, which the engine asks for before it makes a render target.
    *reinterpret_cast<std::uintptr_t*>(spare + viewportClient_) = ReadAt<std::uintptr_t>(player_ + viewportClient_);
    return spare;
}

std::uintptr_t Stereo::NewTarget(std::uintptr_t outer, std::int32_t width, std::int32_t height, std::uint8_t format) {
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
    if (anew) kept_.Made(MakeSpare());
    const std::uintptr_t object = NewTarget(kept_.Player(), width * 2, height, format_);
    if (!kept_.Answered(object, now)) return MissedFrame(kNoTarget);
    // An object with nothing pointing at it goes with the next garbage collection. The engine object lives as
    // long as the game, and this one is the outer of the spare player, which it so keeps too.
    // DebugEditorMaterial is one the editor alone loads and draws with.
    if (!kept_.HasField()) {
        const std::uintptr_t engine = d_.objects.Outer(player_);
        for (const char* name : {"GameSingleton", "DebugEditorMaterial"}) {
            const auto field = refl_.Find(d_.objects.Class(engine), name);
            if (!field || field->size != 8 || ReadAt<std::uintptr_t>(engine + field->offset)) continue;
            kept_.Field(engine + field->offset);
            log::Line("3d: the eyes' picture is kept by the engine's %s, which this game leaves empty", name);
            break;
        }
        if (!kept_.HasField()) throw std::runtime_error("the engine object has no empty field to keep the eyes' picture by");
    }
    kept_.Keep(object);
    given_.Something();
    if (anew) log::Line("3d: the right eye has a view state of its own (LocalPlayer +0x%zx%s)", viewState_.at, viewState_.array ? ", an array" : "");
    target_ = {object, ReadAt<std::int32_t>(object + cu::kUObjectIndex), width, height};
}

void Stereo::LookForTexture() {
    const cameraunlock::memory::Memory& mem = *d_.objects.mem;
    if (++target_.looks > kTextureLooks) throw std::runtime_error("the eyes' render target has no Direct3D texture that can be found");
    for (const std::uintptr_t resource : ue::ObjectsIn(mem, code_.Map(), target_.object, targetSize_)) {
        for (const std::uintptr_t rhi : ue::ObjectsIn(mem, code_.Map(), resource, kResourceSpan)) {
            const std::size_t getter = ue::FindRenderTargetGetter(mem, code_.Map(), resource, kResourceSpan, rhi);
            if (!getter || !WatchTexture(rhi)) continue;
            target_.rhi = rhi;
            target_.getter = getter;
            HoldSettings();
            log::Line("3d: both eyes are drawn into one picture of %d x %d (GetRenderTargetTexture is virtual %zu)", target_.width * 2,
                      target_.height, getter);
            return;
        }
    }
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

std::int32_t Stereo::Get(const wchar_t* name) {
    const std::wstring asking = name;
    const EngineString asked(asking);
    cu::ScriptFunction::Frame f(getSetting_);
    f.SetBytes("VariableName", &asked, sizeof asked);
    f.Call(system_);
    return f.Get<std::int32_t>("ReturnValue");
}

void Stereo::Command(const std::wstring& line) {
    const EngineString command(line);
    cu::ScriptFunction::Frame f(command_);
    f.Set("WorldContextObject", cu::Live(d_.objects, client_, clientIndex_) ? client_ : 0);
    f.SetBytes("Command", &command, sizeof command);
    f.Call(system_);
}

void Stereo::Set(const wchar_t* name, std::int32_t value) {
    Command(std::wstring(name) + L" " + std::to_wstring(value));
    const std::int32_t now = Get(name);
    log::Line("3d: %ls %d%s", name, now, now == value ? "" : ", which the engine did not change as asked");
}

void Stereo::Unset(const wchar_t* name) { Command(std::wstring(L"unsetcvar ") + name); }

// UE 5.8 can be told to order the GPU's work by enhanced barriers. A picture under those has a layout in
// place of the state SplitD3D12 follows. 1 is the older kind, and what the engine comes with.
void Stereo::CheckBarriers() {
    if (!tellsText_) return;
    const std::wstring name = L"r.D3D12.PreferredBarrierImplementation";
    const EngineString asked(name);
    cu::ScriptFunction::Frame f(getText_);
    f.SetBytes("VariableName", &asked, sizeof asked);
    f.Call(system_);
    struct Answer {
        const wchar_t* data;
        std::int32_t num, max;
    };
    const auto now = f.Get<Answer>("ReturnValue");
    if (now.data && now.num > 1 && std::wstring_view(now.data) != L"1")
        throw std::runtime_error("the game uses Direct3D 12's enhanced barriers, which 3D does not follow");
}

// The render thread reads a setting at more than one point of a frame. A change between two of them leaves what
// the first began: the boxes r.HZBOcclusion has tested then outlive the memory they are in, and the game dies
// once it is on again. To read a picture back, the engine first finishes every frame it was handed.
bool Stereo::Finish() {
    const std::uintptr_t context = cu::Live(d_.objects, client_, clientIndex_) ? client_ : 0;
    const std::uintptr_t picture = context ? NewTarget(context, 1, 1, readable_) : 0;
    if (!picture) return false;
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
    if (holds_) held_.Hold();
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
    const cameraunlock::memory::Memory& mem = *d_.objects.mem;
    StandInViewport& s = g_standIns[static_cast<std::size_t>(slot)];
    const auto from = reinterpret_cast<std::uintptr_t>(viewport);
    std::size_t copied = kCopied;
    while (copied >= 0x200 && !mem.Read(from - kBefore, s.before, kBefore + copied)) copied /= 2;
    if (copied < 0x200) throw std::runtime_error("the game's viewport does not read");
    const std::uintptr_t vtable = mem.Ptr(from);
    s.vtable = {};
    if (!mem.Get(vtable - 8, s.vtable[0])) throw std::runtime_error("the game's viewport has no vtable that reads");
    const std::vector<std::uintptr_t> functions = ue::VtableEntries(mem, code_.Map(), vtable);
    std::copy(functions.begin(), functions.end(), s.vtable.begin() + 1);
    if (functions.size() <= target_.getter) throw std::runtime_error("the game's viewport has a vtable that is too short");
    s.vtable[1 + target_.getter] = reinterpret_cast<std::uintptr_t>(&TextureDetour);
    s.texture = target_.rhi;
    *reinterpret_cast<std::uintptr_t*>(s.bytes) = reinterpret_cast<std::uintptr_t>(&s.vtable[1]);
    *reinterpret_cast<std::int32_t*>(s.bytes + *sizeAt_) = target_.width * 2;
    return s.bytes;
}

const void* __fastcall Stereo::TextureDetour(const void* viewport) {
    for (std::size_t i = 0; i < g_standIns.size(); ++i) {
        if (viewport != g_standIns[i].bytes) continue;
        const int slot = static_cast<int>(i);
        g_stereo->shown_.store(slot, std::memory_order_relaxed);
        // The engine asks more than once a frame.
        if (g_stereo->frames_.Asked(i)) g_stereo->split12_.Drew(slot, g_stereo->wipes_[i].load(std::memory_order_relaxed));
        return &g_standIns[i].texture;
    }
    std::abort();  // the vtable is on the stand-ins only
}

bool Stereo::Prepare(void* viewport) {
    if (!Wanted() || !calcEntry_) return false;
    if (!composes_) {
        composes_ = true;
        view::ComposeD3D11Frames(&ComposeFrame);
        view::ComposeD3D12Frames(&ComposeFrame12);
    }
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
    const auto size = ReadAt<std::array<std::int32_t, 2>>(at + *sizeAt_);
    if (size[0] < 16 || size[1] < 16) return false;
    const bool settled = size_.Is(size[0], size[1], GetTickCount64());
    if (target_.object && Outdated({target_.width, target_.height}, {size[0], size[1]}, cu::Live(d_.objects, target_.object, target_.index))) {
        Unwatch();
        target_ = {};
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

void Stereo::LetGo() {
    if (!Holds()) return;
    try {
        if (!held_.GiveBack()) {
            if (++unanswered_ == kUnanswered) log::Line("3d: stays in the game until the engine can be asked to take its settings back");
            return;
        }
    } catch (const std::exception& e) {
        // Everything that calls this is called by the engine.
        if (!std::exchange(saidStuck_, true)) log::Line("3d: the engine's settings are not given back yet: %s", e.what());
        return;
    }
    unanswered_ = 0;
    Unwatch();
    kept_.LetGo();
    target_ = {};
    if (!PutCalcBack()) return;
    checked_ = false;
    checks_ = 0;
    if (given_.Off(Wanted())) log::Line("3d: off, and the engine has its own view and viewport back");
}

void Stereo::Draw(DrawFn draw, std::uintptr_t client, void* viewport, void* canvas, void* c) {
    into_ = viewport;
    try {
        const std::uint64_t now = GetTickCount64();
        switch (frames_.Next(Wanted(), calcEntry_ != 0, calcEntry_ && cu::Live(d_.objects, player_, playerIndex_), now)) {
            case Trust::Step::LetGo:
                LetGo();
                if (frames_.Gone() && !Holds()) log::Line("3d: the game has another local player, and it starts again with that one");
                break;
            case Trust::Step::LookAgain:
                LetGo();
                if (!Holds() && candidates_.ShowedNothing(calc_, now))
                    log::Line("3d: no scene that 3D can draw came through the function at RVA 0x%llx, so another is looked for",
                              static_cast<unsigned long long>(calcs_.Of(calc_) - code_.Map().base));
                break;
            case Trust::Step::Stereo:
                if (Prepare(viewport)) plan_ = presenter_.Begin(screenCm_);
                if (plan_ && frames_.Unseen(static_cast<std::size_t>(plan_->slot), now)) {
                    NotNow("the game draws its scene with a view that does not come through the function that works it out");
                    plan_.reset();
                }
                break;
            case Trust::Step::Flat: break;
        }
        if (plan_) into_ = StandIn(plan_->slot, viewport);
    } catch (const std::exception& e) {
        plan_.reset();
        into_ = viewport;
        Refuse(e.what());
    }
    views_ = FrameViews(calcEntry_ != 0);
    drawing_.store(GetCurrentThreadId(), std::memory_order_relaxed);
    draw(client, into_, canvas, c);
    drawing_.store(0, std::memory_order_relaxed);
    const std::optional<std::size_t> slot = plan_ ? std::optional(static_cast<std::size_t>(plan_->slot)) : std::nullopt;
    plan_.reset();
    into_ = nullptr;
    Judge(slot);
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
                log::Line("3d: LocalPlayer's CalcSceneView at RVA 0x%llx (slot 0x%zx) works out both eyes' views",
                          static_cast<unsigned long long>(calc - code_.Map().base), calcSlot_);
            break;
    }
}

std::optional<std::array<double, 2>> Stereo::PerspectiveOf(const void* view) const {
    if (!view) return std::nullopt;
    return ue::FindProjection(*d_.objects.mem, reinterpret_cast<std::uintptr_t>(view), kViewSpan, d_.layout.realSize);
}

void* Stereo::Calc(CalcFn original, std::uintptr_t player, void* family, void* location, void* rotation, void* viewport, void* drawer, int pass) {
    const bool drawing = GetCurrentThreadId() == drawing_.load(std::memory_order_relaxed);
    if (!views_.Asked(drawing, drawing && player == player_, drawing && viewport == into_))
        return original(player, family, location, rotation, viewport, drawer, pass);
    if (!plan_) {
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
    void* const left = original(player, family, location, rotation, viewport, drawer, pass);
    void* right = nullptr;
    separation_ = 0;
    const auto scale = PerspectiveOf(left);
    if (left) {
        // A view without perspective, as a map may be drawn by, is the same for both eyes.
        if (scale) {
            stereo::Depth depth = plan_->depth;
            if (const std::optional<AimedAt> aim = aim_((*scale)[0], (*scale)[1])) depth = presenter_.AimAt(plan_->slot, aim->x, aim->y, aim->distance);
            separation_ = stereo::Separation(depth, (*scale)[0]);
        }
        SetShare({0.5, 0, 0.5, 1});
        SwapViewStates();
        const std::uint8_t leftWith = cut ? *cut & cutMask_ : 0;
        if (cut) *cut |= fresh_ > 0 ? cutMask_ : wasCut;
        if (fresh_ > 0) --fresh_;
        rightEye_ = true;
        alignas(16) std::array<double, 4> atThere{}, turnedThere{};
        right = original(player, family, atThere.data(), turnedThere.data(), viewport, drawer, pass);
        rightEye_ = false;
        SwapViewStates();
        if (cut) *cut = static_cast<std::uint8_t>((*cut & ~cutMask_) | leftWith);
    }
    SetShare({});
    if (left) views_.WorkedOut(scale.has_value());
    if (scale && right && waiting_.Over()) log::Line("3d: the game is in 3D again");
    if (left && right) CheckViews(reinterpret_cast<std::uintptr_t>(left), reinterpret_cast<std::uintptr_t>(right));
    return left;
}

void Stereo::CheckViews(std::uintptr_t left, std::uintptr_t right) {
    const auto rect = ue::FindEyeRects(*d_.objects.mem, left, right, kViewSpan, target_.width, target_.height);
    // The engine wipes its back buffer where the views leave a gap between them.
    wipes_[static_cast<std::size_t>(plan_->slot)].store(rect && (*rect)[2] - (*rect)[0] < target_.width, std::memory_order_relaxed);
    if (checked_) return;
    if (!rect) {
        if (++checks_ > kViewChecks) Refuse("the engine does not put the two eyes' views side by side");
        return;
    }
    checked_ = true;
    log::Line("3d: the eyes' views are %d,%d to %d,%d of their halves, %.2f cm apart", (*rect)[0], (*rect)[1], (*rect)[2], (*rect)[3], separation_);
}

void Stereo::ToRightEye(cu::FVector& location, const cu::FRotator& rotation) const {
    const cu::FVector right = cu::QuatRotateVec(cu::QuatFromEulerDeg(rotation.Pitch, rotation.Yaw, rotation.Roll), {0, 1, 0});
    location.X += right.X * separation_;
    location.Y += right.Y * separation_;
    location.Z += right.Z * separation_;
}

Stereo::Whole::Whole(Stereo* s) : s_(s && s->plan_ && s->player_ && !(s->ShareNow() == Share{}) ? s : nullptr) {
    if (s_) s_->SetShare({});
}

Stereo::Whole::~Whole() {
    if (s_) s_->SetShare({s_->rightEye_ ? 0.5 : 0.0, 0, 0.5, 1});
}

bool Stereo::ComposeFrame(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* screen, const view::Mark& mark) {
    return g_stereo->PresentFrame(device, context, screen, mark);
}

bool Stereo::PresentFrame(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* screen, const view::Mark& mark) {
    bool whole = false;
    try {
        if (const std::optional<stereo::SplitD3D11::Pictures> frame = split_.Presenting(device, context, screen)) {
            presenter_.TookAll(device, context, frame->eyes, frame->hud, shown_.load(std::memory_order_relaxed));
            whole = true;
        }
    } catch (const std::exception& e) {
        Refuse(e.what());
    }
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
                                               [](ID3D12Resource* next) { g_stereo->split12_.Presented(next); }};
    std::optional<stereo::Pictures12> frame;
    try {
        frame = split12_.Presenting(device, queue, screen);
        view::FollowD3D12(split12_.Watches() ? &kFollow : nullptr);
    } catch (const std::exception& e) {
        Refuse(e.what());
    }
    if (!frame && Refused()) {
        presenter12_.Release();
        return false;
    }
    return presenter12_.Present(device, queue, screen, mark, frame);
}

}  // namespace uht::eyes
