// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <d3d9.h>
#include <wrl/client.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "eyes_discovery.h"
#include "eyes_math.h"
#include "late_hooks.h"
#include "lens_hooks.h"
#include "stereo/stereo_presenter_d3d9.h"
#include "stereo/stereo_turns_d3d9.h"
#include "two_eyes.h"
#include "vr/headset.h"

// 3D, and the player inside the game with a VR headset on: the client's RenderView is called once for each eye, and the
// second call draws the HUD as well. Where a frame's calls end is said to the thread that draws through the material
// system's own queue, as that thread is a frame behind the game's.
namespace uht::source {

struct EyesFound {
    EyeFields fields;
    void* materials = nullptr;  // IMaterialSystem
    ContextGetter context;
    CallQueue queue;
    Va vguiPaint = 0;
    ConnectionFields connection;
    std::optional<ListCalls> lists;  // null where nobody can stand inside the game
    Va blur = 0;                     // or 0
    EdgeBlur edges;                  // or none
    std::vector<Va> drawnThisFrame;  // two, or none
    Va zoomPicture = 0;              // or 0
};

class Eyes final : public TwoEyes::Screen {
public:
    // Hooks nothing yet. `frames` is whose Screen this is.
    Eyes(const EyesFound& found, double screenUnits, const std::string& notDeep, const std::string& notInside, TwoEyes& frames, std::wstring settingsFile);

    ~Eyes() override;

    // Any thread, a few times a second: puts the hooks in once they are wanted, for a menu with no world behind it, in which
    // nothing of the game that was hooked before runs.
    void Look() { hooks_.Look(); }

    const EyeFields& Fields() const override { return found_.fields; }
    bool FrameBegins() override;
    bool HeadsetUp() const override { return headset_.Up(); }
    const vr::View* Lenses() const override { return headset_.Now(); }
    bool KeepsGlass(bool through) override { return headset_.KeepsGlass(through && !noGlass_); }
    int BeginInside(int width, int height, const std::array<vr::Mark, 2>& marks, const std::optional<std::array<vr::Glass, 2>>& glass) override;
    void GlassDraws() override;
    void GlassDrawn() override;

    bool Ready(int width, int height) override;
    void Refuse(const std::string& why) override;

    std::optional<stereo::Plan> BeginDeep() override;
    stereo::Depth AimAt(int slot, float x, float y, double distance) override { return presenter_.AimAt(slot, x, y, distance); }

    void LeftDraws() override;
    void LeftDrawn() override;
    void RightDraws(int slot, bool inside, double shape) override;
    void RightDrawn() override;

    // Round each draw of the game's reticle while the player is inside. False before one that is not to be drawn.
    bool Reticle(bool begins);

private:
    friend struct EyesTests;
    struct Step {
        enum class At { GlassBegins, GlassDone, LeftBegins, LeftDone, RightDone, ReticleBegins, ReticleDone } at = At::LeftDone;
        bool inside = false;
        int slot = 0;
        double shape = 1;  // of what the left lens shows
        UINT width = 0, height = 0;  // for LeftBegins, of one of the headset's pictures, and for GlassDone
    };
    // As the engine's CFunctor.
    struct Functor {
        virtual int AddRef() { return 1; }
        virtual int Release() { return 1; }
        virtual void Destroy(unsigned) {}
        virtual void Call();
        Step step;
    };

    void* Context();
    bool Wanted();
    void Queue(const Step& step);
    void Run(const Step& step);
    void KeepMagnified(UINT size);
    void KeepReticle(bool begins);
    static std::uintptr_t __fastcall OnPaint(void* self,
#ifndef _WIN64
                                             void* edx,
#endif
                                             int mode);
    static bool Present9(IDirect3DDevice9* device, const view::Mark& mark);
    static void BeforeReset(IDirect3DDevice9* device, D3DPRESENT_PARAMETERS* parameters);
    bool PresentFrame(IDirect3DDevice9* device, const view::Mark& mark);
    void LetGo(IDirect3DDevice9* device);
    bool PresentPictures(IDirect3DDevice9* device, IDirect3DSurface9* screen, const view::Mark& mark);

    const EyesFound found_;
    const double screenUnits_;
    const std::string notDeep_;
    TwoEyes& frames_;
    stereo::PresenterD3D9 presenter_;
    headset::Headset headset_;
    LateHooks hooks_;
    std::atomic<bool> refused_{false};
    std::atomic<bool> noGlass_{false};  // what is seen in one could not be kept
    std::atomic<bool> noReticle_{false};

    // The game thread only.
    bool started_ = false, checked_ = false;
    bool worldDrawn_ = false;  // since the engine last drew its menus
    UINT glassSize_ = 0;
    bool worldSeen_ = false;  // a view of the world is drawn in this frame, and another is to come
    std::optional<Step> right_;  // what is to be said once the HUD begins
    static constexpr std::size_t kFunctors = 64;
    std::array<Functor, kFunctors> functors_;
    std::size_t next_ = 0;
    std::uint64_t waitingSinceMs_ = 0;  // for the first Present

    std::atomic<std::uint64_t> screen_{0};  // width and height of the back buffer

    // The drawing thread only.
    stereo::TurnsD3D9 turns_;
    IDirect3DDevice9* device_ = nullptr;
    std::optional<Step> frame_;
    bool let_ = false;  // go of all it had for 3D and VR
};

}  // namespace uht::source
