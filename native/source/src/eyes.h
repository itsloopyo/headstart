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

#include "eyes_discovery.h"
#include "eyes_math.h"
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
};

class Eyes final : public TwoEyes::Screen {
public:
    // `between` runs as the engine draws its menus, when no frame of the player's is being drawn. Throws std::runtime_error
    // where the hook on the engine's vgui does not go in.
    Eyes(const EyesFound& found, double screenUnits, const std::string& notDeep, const std::string& notInside, void (*between)());

    const EyeFields& Fields() const override { return found_.fields; }
    bool FrameBegins() override;
    bool HeadsetUp() const override { return headset_.Up(); }
    const vr::View* Lenses() const override { return headset_.Now(); }
    int BeginInside(int width, int height, const std::array<vr::Mark, 2>& marks) override;

    bool Ready(int width, int height) override;
    void Refuse(const std::string& why) override;

    std::optional<stereo::Plan> BeginDeep() override;
    stereo::Depth AimAt(int slot, float x, float y, double distance) override { return presenter_.AimAt(slot, x, y, distance); }

    void LeftDrawn() override;
    void RightDraws(int slot, bool inside, double shape) override;
    void RightDrawn() override;

private:
    struct Step {
        bool right = false, inside = false;
        int slot = 0;
        double shape = 1;  // of what the left lens shows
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
    void Queue(const Step& step);
    void Run(const Step& step);
    static std::uintptr_t __fastcall OnPaint(void* self,
#ifndef _WIN64
                                             void* edx,
#endif
                                             int mode);
    static bool Present9(IDirect3DDevice9* device, const view::Mark& mark);
    static void BeforeReset(IDirect3DDevice9* device, D3DPRESENT_PARAMETERS* parameters);
    bool PresentFrame(IDirect3DDevice9* device, const view::Mark& mark);
    bool PresentPictures(IDirect3DDevice9* device, IDirect3DSurface9* screen, const view::Mark& mark);

    const EyesFound found_;
    const double screenUnits_;
    const std::string notDeep_;
    void (*const between_)();
    stereo::PresenterD3D9 presenter_;
    headset::Headset headset_;

    // The game thread only.
    bool started_ = false, checked_ = false, refused_ = false;
    bool worldDrawn_ = false;  // since the engine last drew its menus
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
};

}  // namespace uht::source
