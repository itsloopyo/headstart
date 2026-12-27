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

class Eyes {
public:
    // Of RenderView's whatToDraw.
    static constexpr int kDrawHud = 2, kNoMonitors = 4;

    // Throws std::runtime_error where the hook on the engine's vgui does not go in.
    Eyes(const EyesFound& found, double screenUnits, const std::string& notDeep, const std::string& notInside);

    const EyeFields& Fields() const { return found_.fields; }

    // The game thread, as the player's view is about to be drawn: whether 3D or VR is on.
    bool FrameBegins();
    headset::Headset& Lenses() { return headset_; }

    // Whether the frame, whose view is `width` x `height`, can be drawn twice.
    bool Ready(int width, int height);

    // The frame's depth where 3D is on, and after it what the crosshair is on.
    std::optional<stereo::Plan> BeginDeep();
    stereo::Depth AimAt(int slot, float x, float y, double distance) { return presenter_.AimAt(slot, x, y, distance); }

    // After the left eye's RenderView, before the right one's with the slot the frame goes by, and after it.
    void LeftDrawn();
    void RightDraws(int slot, bool inside, double shape);
    void RightDrawn();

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
    void Refuse(const std::string& why);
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
    stereo::PresenterD3D9 presenter_;
    headset::Headset headset_;

    // The game thread only.
    bool started_ = false, checked_ = false;
    bool worldDrawn_ = false;  // since the engine last drew its menus
    std::optional<Step> right_;  // what is to be said once the HUD begins
    static constexpr std::size_t kFunctors = 64;
    std::array<Functor, kFunctors> functors_;
    std::size_t next_ = 0;
    int unpresented_ = 0;

    std::atomic<std::uint64_t> screen_{0};  // width and height of the back buffer
    std::atomic<std::uint32_t> presents_{0};
    std::uint32_t presentsSeen_ = 0;

    // The drawing thread only.
    stereo::TurnsD3D9 turns_;
    IDirect3DDevice9* device_ = nullptr;
    std::optional<Step> frame_;
};

}  // namespace uht::source
