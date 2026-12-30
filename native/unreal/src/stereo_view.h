// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <Windows.h>
#include <d3d11.h>
#include <wrl/client.h>

#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

#include <cameraunlock/memory/process_memory.h>
#include <cameraunlock/unreal/ue_call.h>
#include <cameraunlock/unreal/ue_math.h>
#include <cameraunlock/unreal/ue_reflection.h>

#include "decal_pass.h"
#include "discovery.h"
#include "eye_by_eye.h"
#include "particle_lights.h"
#include "eye_copy.h"
#include "vr/headset.h"
#include "headset_effects.h"
#include "headset_math.h"
#include "hud_canvas.h"
#include "level_hold.h"
#include "seen_volume.h"
#include "stereo/stereo_presenter.h"
#include "stereo/stereo_split_d3d11.h"
#include "stereo/stereo_split_d3d12.h"
#include "shared_exposure.h"
#include "stereo_engine.h"
#include "own_scope.h"
#include "scope_capture.h"
#include "user_settings.h"
#include "stereo_rules.h"

// 3D on Unreal Engine 4 and 5: both eyes are drawn as two views of one view family, as the engine
// draws two players, so shadows, particles and the scene are updated once a frame.
//
// UGameViewportClient::Draw is given a stand-in for its FViewport that is twice as wide and answers
// with a render target of ours. Inside it, ULocalPlayer::CalcSceneView runs twice for the one player:
// the left half from where the game's camera is, and the right half from Separation to its right with
// a view state of its own. The canvas Draw was given is left as it is, so the HUD still goes to the
// back buffer, where SplitD3D11 takes it into a layer by itself.
//
// A game whose profile says so has each eye drawn as a frame of its own (eye_by_eye.h). From Unreal 4.13 on the right eye's then
// goes into a render target of its own, with its view at the left edge of that as the left eye's is, and is copied into the
// right half of the picture of both (eye_copy.h).
//
// While a VR headset is on, the same two views are the player's own eyes inside the game (headset.h): of the
// headset's size and not the window's, each from its own place, and with its own edges, which the engine's
// projection is given as ULocalPlayer::GetProjectionData hands it over.
namespace uht::eyes {

namespace cu = ::cameraunlock::unreal;

using DrawFn = void(__fastcall*)(std::uintptr_t client, void* viewport, void* canvas, void* c);

// What the clean aim is on in the frame's drawn view: its place in the picture, 0 to 1 from the top
// left, and how far along the view it is, in cm. Asked with the projection's x and y scale.
struct AimedAt {
    float x = 0, y = 0;
    double distance = 0;
};
using AimFn = std::function<std::optional<AimedAt>(double scaleX, double scaleY)>;

// What a player who stands inside sees, for a view the game has asked for outside the frame's draw: from where and which
// way that view was told to look, and what the eyes see from there. Nothing where it was told none. A game that picks
// nothing to draw by such a view has no SeenFn.
struct Seen {
    cu::FVector at;
    cu::FVector ahead;
    std::array<headset::Plane, 4> planes;
};
using SeenFn = std::function<std::optional<Seen>()>;

enum class Eye { None, Left, Right };

struct StandInViewport;

class Stereo : private EngineSettings {
public:
    // `discovery`, `refl`, `code` and `headset` must outlive it. Throws when the build has none of what it needs
    // that can be told before a frame is drawn. One for the process.
    Stereo(const ue::Discovery& discovery, const cu::Reflection& refl, const cameraunlock::memory::LoadedModule& code, double screenM,
           const std::atomic<HWND>& window, AimFn aim, SeenFn seen, headset::Headset& headset, bool eyeByEye,
           std::vector<std::string> engineLimits, std::vector<std::string> flatUntilPlay);
    Stereo(const Stereo&) = delete;
    Stereo& operator=(const Stereo&) = delete;

    // Whether the player has 3D or VR on and nothing has stopped it. Any thread.
    bool Wanted();
    // Whether the player has VR on. Any thread.
    bool VrOn() { return presenter_.VrOn(); }
    // 3D is off for good, for `why`, which will not change while the game runs. Any thread; said once.
    void Refuse(const std::string& why);
    bool Refused();
    // Game thread: 3D is not drawn for now, for `why`, which has lasted. It comes back by itself, so it is a line in the
    // log and nothing that HeadStart takes for a game without 3D.
    void NotNow(const std::string& why);

    // Game thread, in place of the engine's Draw: calls `draw`, in 3D where that is wanted and ready.
    void Draw(DrawFn draw, std::uintptr_t client, void* viewport, void* canvas, void* c);
    // Game thread, in a render call for `player` inside Draw: finds CalcSceneView under it once.
    void See(std::uintptr_t player);
    // Game thread, outside a view call with depth: whether anything of the engine's is held, and giving it all
    // back. What cannot be given back now is still held after, and the call is to be made again.
    bool Holds() const { return HoldsView() || pace_.Any() || plain_.Any() || made_.Any(); }
    void LetGo();
    // Game thread, once a frame: a setting that VR held is the game's menu's to change again.
    void FollowMenu();

    // Game thread: this render call is the right eye's, and where that is from the left's.
    bool RightEye() const { return eye_ == Eye::Right; }
    void ToRightEye(cu::FVector& location, const cu::FRotator& rotation) const;

    // Game thread: from here on what the game presents comes by here, and with VR up goes to the headset. Draw does it too.
    void Compose();

    // Game thread, once a frame while VR is up: whether the game is in play. What is not is flat, from the next frame on.
    void InPlay(bool plays) { plays_ = plays; }
    // Game thread, once a frame: whether the profile has both eyes of 3D see one picture, from the next frame on.
    void OnePicture(bool one) { onePicture_ = one; }
    // Game thread: whether a level under `controller` is flat, in 3D and in VR, until the player is in play in it, and that
    // the player is now. For a profile that says so.
    bool AwaitsPlay(std::uintptr_t controller) const { return !menus_.empty() && !level_.Began(LevelOf(controller)); }
    void PlayBegan(std::uintptr_t controller) { level_.Begin(LevelOf(controller)); }
    void EnginesDraw(std::uintptr_t root) { enginesDraw_ = root; }
    // Game thread: the player stands inside the frame that is drawn, or between two of them, inside the last.
    bool Inside() const { return inside_; }
    // Game thread: where in the code the player's projection is being asked for, 0 while it is not.
    std::uintptr_t LensAsker() const { return lensAsker_; }
    // Game thread: how many cm to the right of the game's camera the right eye of the last frame in 3D was, 0 once 3D is off.
    double Apart() const { return separation_; }
    // Game thread: the eye whose view is being worked out for a player who stands inside.
    Eye InsideEye() const { return inside_ && !whole_ ? eye_ : Eye::None; }
    // Game thread, in every view call of an eye, as the engine takes one thing from the first and another from the
    // last: `location` is the Location of the MinimalViewInfo handed back, whose place and turn are the eye's by then.
    void ToEye(std::uintptr_t location);
    // Game thread, in the left eye's: where both see what the game is aimed at.
    void MarkAt(const std::array<vr::Mark, 2>& marks) { headset_.MarkAt(HeadsetSlot(), marks); }
    // Game thread, in the left eye's, in a game whose player may look through glass: makes what draws that, `pixels` wide and
    // high, in `pawn`'s world. True once it can be drawn, which takes a few frames.
    bool ReadyScope(std::uintptr_t pawn, int pixels);
    // The same, once that is true: has the engine draw what is seen in the glass, from `from` along `facing`, `fovDeg` wide and
    // high, and both eyes show it in `glass`.
    void Magnify(std::uintptr_t pawn, const cu::FVector& from, const cu::FRotator& facing, float fovDeg, const std::array<vr::Glass, 2>& glass,
                 std::uintptr_t location);
    // Before the first frame, for a game that lays a scope of its own over the whole picture: `material` is left out of what the
    // player sees while they stand inside.
    void LeaveOutScope(const std::string& material);
    // Before the first frame: the game's own LocalPlayer keeps what GetProjectionData answered and gives it to the next that
    // asks, so the engine's function works out each eye's, and every one on the game thread while the player stands inside.
    void TakeEnginesLens();
    // Before the first frame: the engine tells the game that a frame is drawn, for its HUD, only where Draw is given the
    // viewport its client holds.
    void TakeClientViewport() { clientViewport_ = true; }
    // Game thread, in every view call.
    void LookForKeptLens() {
        if (!enginesPlayer_.empty() && eye_ != Eye::None) LookForLens();
    }
    // Game thread, once a frame while VR is up: whose scope that is, in the next frame.
    void ScopeOf(std::uintptr_t pawn);
    // Game thread, inside a frame: it is not to be seen after all.
    void NotSeen() { seen_ = false; }

    // While one lives, the player has the whole viewport again: for what is projected inside a view call.
    class Whole {
    public:
        explicit Whole(Stereo* s);
        ~Whole();
        Whole(const Whole&) = delete;
        Whole& operator=(const Whole&) = delete;

    private:
        Stereo* const s_;
    };

private:
    struct Share {
        double x = 0, y = 0, w = 1, h = 1;
        bool operator==(const Share&) const = default;
    };
    // The picture both eyes are drawn into, made by the engine so that its renderer can use it.
    struct Target {
        std::uintptr_t object = 0;
        std::int32_t index = -1;
        int width = 0, height = 0;  // of one eye
        ue::HeldTexture texture;
        int looks = 0;
        bool Ready() const { return texture.held != 0; }
    };

    using CalcFn = void*(__fastcall*)(std::uintptr_t, void*, void*, void*, void*, void*, int);
    // GetProjectionData takes fewer: the last of these are its caller's own stack, read and handed on.
    using LensFn = std::uintptr_t(__fastcall*)(std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t,
                                               std::uintptr_t, std::uintptr_t);

    // A frame's slot is the presenter's own in 3D, and one of the headset's after those.
    static constexpr int kDepthSlots = stereo::PresenterD3D11::kSlots;
    static constexpr int kSlots = kDepthSlots + headset::Headset::kSlots;
    int HeadsetSlot() const { return static_cast<int>(*slot_) - kDepthSlots; }


    void MissedFrame(const std::string& why);
    void Judge(std::optional<std::size_t> slot);
    void Together();
    // A function to take: by its entry in the player's vtable, or, where it is not virtual, in its own code.
    struct Place {
        std::size_t detour;
        std::optional<std::size_t> slot;
        std::uintptr_t function;
    };
    std::vector<Place> CalcPlaces(std::span<void* const> frames);
    bool PutCalcBack();
    bool PutLensBack();
    bool HoldsView() const { return calcEntry_ || kept_.Any(); }
    void HoldPace(bool headset);
    // Whether none of what the game presents will be a frame that is made up, so that both eyes may be drawn.
    bool HoldMade();
    LevelHold::Controller LevelOf(std::uintptr_t controller) const;
    bool HoldLevel();
    bool PrepareInside(void* viewport);
    bool InStep();
    // `eye` is the size of one eye's picture, or nothing for the window's own.
    bool Prepare(void* viewport, std::optional<std::array<int, 2>> eye);
    std::uintptr_t Spawn(std::uintptr_t cls, std::uintptr_t outer);
    std::uintptr_t MakeSpare();
    std::uintptr_t AddPlayer();
    std::uintptr_t MakeCanvas(std::int32_t width, std::int32_t height);
    void MakeResource(std::uintptr_t canvasTarget);
    std::uintptr_t NewTarget(std::uintptr_t outer, std::int32_t width, std::int32_t height, std::uint8_t format);
    void MakeTarget(int width, int height);
    void LookForTexture();
    // Whether the engine has made the texture of `target`, the one that `is` it, which is then in it.
    bool Holds(Target& target, const std::function<bool(std::uintptr_t)>& is);
    bool WatchTexture(std::uintptr_t rhi);
    void Unwatch();
    bool Splits();
    bool FindScopeTexture();
    void LetGoOfScope();
    void* StandIn(int slot, void* viewport);
    // The client holds into_ in place of `viewport`, until lent_ returns it.
    void LendClientViewport(std::uintptr_t client, void* viewport);
    void Stand(StandInViewport& s, void* viewport, const ue::HeldTexture& texture, std::array<std::int32_t, 2> size);
    // Where the right eye's view begins, as a share of the width of the picture it is worked out for.
    double RightAt() const { return copy_ ? 0 : 0.5; }
    EyeByEye::Apart RightApart();
    std::optional<std::array<double, 2>> PerspectiveOf(const void* view) const;
    void* Calc(CalcFn original, const void* caller, std::uintptr_t player, void* family, void* location, void* rotation, void* viewport, void* drawer, int pass);
    void* CalcFrame(CalcFn original, std::uintptr_t player, void* family, void* location, void* rotation, void* viewport, void* drawer, int pass);
    void ShowSeen(void* view, const void* caller);
    void* CalcEye(Eye eye, const std::function<void*()>& calc);
    void LookForLens();
    void SetLens(const std::array<std::uintptr_t, 3>& handed);
    void CheckViews(std::uintptr_t left, std::uintptr_t right);
    void ShareExposure(std::uintptr_t left, std::uintptr_t right);
    void CheckBarriers();
    void FitCanvas();
    float Get(const wchar_t* name) override;
    bool Has(const wchar_t* name) override;
    // Where tellsText_.
    std::wstring Text(const wchar_t* name);
    void Set(const wchar_t* name, float value) override;
    void Unset(const wchar_t* name) override;
    std::optional<float> Menu(const wchar_t* name) override;
    bool Finish() override;
    void Command(const std::wstring& line);
    bool DrawsHdr();
    void HoldSettings();
    bool GiveEyeByEyeBack();
    Share ShareNow() const;
    void SetShare(const Share& s);
    void SwapViewStates();
    bool PresentFrame(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* screen, const view::Mark& mark);
    bool PresentFrame12(ID3D12Device* device, ID3D12CommandQueue* queue, ID3D12Resource* screen, const view::Mark& mark);

    static constexpr std::size_t kCalcDetours = 8;
    template <std::size_t N>
    static void* __fastcall CalcDetour(std::uintptr_t player, void* family, void* location, void* rotation, void* viewport, void* drawer, int pass);
    static CalcFn CalcDetourAt(std::size_t i);
    static constexpr std::size_t kLensDetours = 4;
    template <std::size_t N>
    static std::uintptr_t __fastcall LensDetour(std::uintptr_t player, std::uintptr_t b, std::uintptr_t c, std::uintptr_t d, std::uintptr_t e,
                                                std::uintptr_t f, std::uintptr_t g, std::uintptr_t h);
    static LensFn LensDetourAt(std::size_t i);
    using TextureFn = const void*(__fastcall*)(const void*);
    template <std::size_t Slot>
    static const void* __fastcall TextureDetour(const void* viewport);
    static TextureFn TextureDetourAt(std::size_t slot);
    static const void* AnswerTexture(const void* viewport, std::size_t getter);
    static bool ComposeFrame(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* screen, const view::Mark& mark);
    static bool ComposeFrame12(ID3D12Device* device, ID3D12CommandQueue* queue, ID3D12Resource* screen, const view::Mark& mark);

    const ue::Discovery& d_;
    const cu::Reflection& refl_;
    const cameraunlock::memory::LoadedModule& code_;
    const double screenCm_;
    const std::atomic<HWND>& window_;
    const AimFn aim_;
    const SeenFn seenFrom_;
    headset::Headset& headset_;

    stereo::PresenterD3D11 presenter_;
    stereo::SplitD3D11 split_;
    stereo::PresenterD3D12 presenter12_{presenter_};
    stereo::SplitD3D12 split12_{presenter12_};
    std::mutex lock_;  // guards the three below
    std::string refused_;
    // What the engine draws the inside of a scope into.
    Microsoft::WRL::ComPtr<ID3D11Texture2D> magnified_;
    Microsoft::WRL::ComPtr<ID3D12Resource> magnified12_;
    std::atomic<int> shown_{0};  // the slot whose picture the renderer last asked for
    static_assert(headset::Headset::kSlots == SlotsComing::kSlots);
    SlotsComing coming_;         // and those of the frames it is ahead by
    std::array<std::atomic<bool>, kSlots> wipes_{};  // by slot: the engine wipes the back buffer before that frame's HUD
    Frames<kSlots> frames_;
    UnseenScenes<kSlots> together_;  // eye by eye, those with a scene whose eyes did not come one by one
    int togethers_ = 0;              // how many in a row
    Originals<kCalcDetours> calcs_;
    Originals<kLensDetours> lenses_;
    Candidates<kCalcDetours> candidates_;  // game thread only
    std::atomic<DWORD> drawing_{0};  // the thread that is in the engine's Draw
    std::atomic<DWORD> drew_{0};     // and the one that was last
    std::unordered_set<const void*> saidSeen_;  // the places in the game that worked out a view for themselves

    // Read off the build when it is made.
    std::int32_t shareAt_ = 0;
    std::int32_t viewportClient_ = 0;
    std::size_t playerSize_ = 0, targetSize_ = 0;
    std::int32_t cutByte_ = -1;
    std::uint8_t cutMask_ = 0;
    std::int32_t controllerAt_ = 0, managerAt_ = 0;
    std::uint8_t format_ = 0;
    std::uint8_t readable_ = 0;
    cu::ScriptFunction spawn_, addPlayer_, makeCanvas_, makeTarget_, readPixel_, getSetting_, getText_, command_, takesHdr_, settingsInUse_, vsyncIn_, limitIn_;
    // CanvasRenderTarget2D, where the engine has no KismetRenderingLibrary (before 4.13), and 0 where it has one.
    std::uintptr_t canvas_ = 0, updateTarget_ = 0;
    std::array<std::int32_t, 3> canvasFields_{};
    // For an engine with no GameplayStatics.SpawnObject (Ethan Carter's), where a player is made by adding one to the
    // game: the game instance's list of them, from the viewport client.
    bool spawns_ = false;
    std::int32_t clientWorld_ = 0, worldGame_ = 0, gamePlayers_ = 0;
    std::size_t clientSize_ = 0;
    std::uintptr_t defaultCanvas_ = 0;
    std::uintptr_t statics_ = 0, rendering_ = 0, playerClass_ = 0;
    std::uintptr_t enginesDraw_ = 0;
    std::uintptr_t userSettings_ = 0;  // 0 where the engine does not say whether the screen takes HDR
    std::uintptr_t console_ = 0;  // 0 where the engine takes no console commands
    std::uintptr_t system_ = 0;  // 0 where it does not say what its settings are
    bool holds_ = false;         // they can be held
    bool tellsText_ = false;     // and those that are words

    // Game thread only.
    std::uintptr_t player_ = 0;
    std::int32_t playerIndex_ = -1;
    std::uintptr_t client_ = 0;   // its viewport client, which outlives it, for the world the engine's commands ask for
    std::int32_t clientIndex_ = -1;
    std::size_t calc_ = 0;          // the one of calcs_ that is in calcEntry_
    std::uintptr_t calcEntry_ = 0;  // the vtable entry that points at our detour, or the function that has it, or 0
    std::optional<std::size_t> calcSlot_;  // where in the vtable that is, or nothing for a function with a detour in its own code
    // The vtable as it was before that: a look through it ends at the first entry that is not the module's.
    std::vector<std::uintptr_t> playerFunctions_;
    std::uintptr_t calcSaid_ = 0;
    Looks calcLooks_;
    std::optional<std::size_t> sizeAt_;
    SettledSize size_;
    Waiting waiting_;
    unsigned sinceSettings_ = 0;
    int unanswered_ = 0;     // calls to LetGo in a row with no world to ask the engine from
    bool saidStuck_ = false, saidCanvas_ = false, saidKept_ = false;
    ue::ViewStateSlot viewState_;
    KeptObjects kept_;
    Given given_;
    Target target_;
    Target right_;  // the right eye's own picture, where copy_ brings it to the other
    HeldSettings held_;
    HeldSettings pace_, plain_;
    HeldSettings made_;
    unsigned sinceMade_ = 0;
    std::map<std::wstring, bool> has_;
    std::map<std::wstring, int> sets_;  // how often each was said to be set, and to have stayed as it was
    std::optional<EyeByEye> eyeByEye_;
    ParticleLights lights_;
    DecalsOfBoth decals_;
    std::optional<EyeCopy> copy_;
    HeldSettings grows_, apart_;
    std::vector<std::string> engineLimits_;  // those that the engine is still to be told
    bool grew_ = false;  // the same, of an engine that does not say what its settings are
    unsigned sincePace_ = 0;
    unsigned sinceMenu_ = 0;
    bool saidMenu_ = false, saidPace_ = false;
    // The game's user settings say what its menu has vsync and the frame limit at.
    std::uintptr_t tellsMenu_ = 0;
    std::optional<ue::UserSettings> menu_;  // the same, where the engine has no functions to ask them by
    // What an engine that does not say what its settings are has been told.
    ToldSettings told_;
    bool composes_ = false;
    bool direct3D12_ = false;
    // Whether the two views were seen side by side, and how often they were not: in 3D, and inside.
    struct Checked {
        bool seen = false;
        int misses = 0;
    };
    std::array<Checked, 2> checked_{};
    SamePlace exposure_;  // where a view says whose exposure it has
    SharedExposure shared_;    // where none says so
    int fresh_ = 0;            // frames for which the right eye's view state is still new
    // The frame being drawn.
    std::optional<std::size_t> slot_;   // nothing for a flat one
    std::optional<stereo::Plan> plan_;  // in 3D
    void* into_ = nullptr;  // the viewport the engine's Draw was given: the stand-in, or its own
    bool clientViewport_ = false;
    std::optional<std::size_t> clientViewportAt_;  // in bytes, from the client that Draw is called on
    Lent lent_;                                    // the client's viewport
    FrameViews views_;
    Eye eye_ = Eye::None;
    bool whole_ = false;  // a Whole lives
    double separation_ = 0;

    // The player inside the game. Game thread only.
    std::optional<headset::Effects> effects_;
    bool plays_ = false;
    bool onePicture_ = false;
    std::vector<std::string> menus_;  // [stereo] flat_until_play
    LevelHold level_;
    bool levelHeld_ = false;
    bool inside_ = false;
    bool seen_ = false;    // the frame is fit to be
    std::optional<hud_canvas::HudCanvas> hudCanvas_;
    bool canvasStays_ = false;  // the HUD's canvas cannot be given the window's size
    hud_canvas::Size windowSize_{};
    int lensesSet_ = 0;    // projections that were given this eye's edges
    int lensMisses_ = 0;   // eyes in a row whose projection was not seen
    std::size_t lens_ = 0;           // the one of lenses_ that is in lensEntry_
    std::uintptr_t lensEntry_ = 0;   // the vtable entry that points at our detour, or 0
    std::vector<std::uintptr_t> enginesPlayer_;  // the functions of the engine's own LocalPlayer, where the lens is asked of it
    std::uintptr_t enginesLens_ = 0;             // the one of them that has lensEntry_'s place
    std::uintptr_t lensAsker_ = 0;   // game thread: LensAsker
    bool lensInPlace_ = false;       // the function itself has it
    bool lensRight_ = false;         // a projection has come through it
    std::unordered_set<std::uintptr_t> notLens_;
    std::optional<OwnScope> ownScope_;
    std::uintptr_t scopesPawn_ = 0;
    std::int32_t scopesPawnIndex_ = -1;
    std::optional<ScopeCapture> scope_;
    Target glass_;  // its picture
    bool scopeOff_ = false, saidScope_ = false;
    int scopeRests_ = 0;  // frames before it is asked for again
    bool magnifies_ = false, magnifiedBefore_ = false;  // in this frame, and in the last
};

}  // namespace uht::eyes
