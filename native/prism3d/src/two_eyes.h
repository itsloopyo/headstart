// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <Windows.h>
#include <d3d11.h>
#include <wrl/client.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>

#include <cameraunlock/hooks/vtable_slot.h>

#include "device.h"
#include "engine.h"
#include "eye_device.h"
#include "stereo/stereo_presenter.h"
#include "turned_lens.h"
#include "vr/headset.h"

// 3D, and the player inside the cab with a VR headset on: the game is given a headset's device to draw for, which is this,
// and draws both eyes of each frame into pictures of ours. The game's own Resize puts it in and takes it out, once the engine
// is done with the frame before. Until 3D or VR is first turned on nothing of the game is written or hooked.
namespace uht::prism3d {

// Why 3D and VR stay off in this game, as its profile's [stereo] off has it, or nothing where they work. `exe` has no extension.
inline const char* HeldBack(std::wstring_view exe) {
    return _wcsicmp(std::wstring(exe).c_str(), L"amtrucks") == 0 ? "3D and VR have not been seen working in American Truck Simulator yet" : nullptr;
}

class TwoEyes final : public EyeDevice {
public:
    explicit TwoEyes(std::wstring settingsFile);
    ~TwoEyes();
    TwoEyes(const TwoEyes&) = delete;
    TwoEyes& operator=(const TwoEyes&) = delete;

    // Starts a thread that looks a few times a second whether 3D or VR is on.
    void Start();

    // The game thread, as a frame begins: where a headset has the head, or nothing while none is being drawn for.
    std::optional<Inputs> Head();

private:
    friend struct TwoEyesRig;
    struct Pictures {
        Microsoft::WRL::ComPtr<ID3D11Texture2D> eyes[2], hud;
        Microsoft::WRL::ComPtr<ID3D11RenderTargetView> hudView;
        Size seen;
    };
    // One frame, from where the game builds it to where it is shown, which can be a frame later.
    struct Frame {
        std::shared_ptr<const Pictures> pictures;
        bool inside = false;
        std::optional<std::array<TurnedLens, 2>> lenses;  // of a headset that has them turned
        std::optional<int> slot;
        std::atomic<bool> world{false};  // drawn for each eye, and not flat as a menu is
    };
    // What the pictures are made for.
    struct Made {
        bool inside = false;
        Size eye, screen, seen;  // seen: what the headset asks for, which a turned lens takes out of a larger picture
        bool operator==(const Made&) const = default;
    };

    void Destroy(unsigned) override {}
    const char* const* Name() override;
    const char* const* Version() override { return Name(); }
    void SetSize(const Size* size) override { size_ = *size; }
    Size* UiSize(Size* out) override;
    void SetEyeScale(float) override {}
    void SetUiMode(int) override {}
    int UiMode() override;
    std::int64_t* Wait(std::int64_t* out) override;
    void Begin() override;
    void Drawn() override;
    void Prepared() override {}
    Turned* Placement(Turned* out) override;
    bool TracksHands() override { return false; }
    void* Hand(std::uint32_t) override { return nullptr; }
    void LetHandsGo() override {}
    bool HandAt(void*, std::uint32_t) override { return false; }
    bool Adapter(void*, void*) override { return false; }
    bool MakePictures() override;
    std::uint16_t* Picture(std::uint16_t* out, int eye) override;
    void Marked() override {}
    void LetPicturesGo() override;
    Size* WindowSize(Size* out) override { return UiSize(out); }
    Size* EyeSize(Size* out) override;
    float Across() override { return field_[0]; }
    float Up() override { return field_[1]; }
    float EdgeLeft(int eye) override { return EdgeNow(eye).left; }
    float EdgeRight(int eye) override { return EdgeNow(eye).right; }
    float EdgeUp(int eye) override { return EdgeNow(eye).up; }
    float EdgeDown(int eye) override;
    float* Aside(float* out, int eye) override;

    static DWORD WINAPI Watching(LPVOID self);
    void Look();
    bool Ready();
    void Refuse(const std::string& why);
    static std::uintptr_t __fastcall OnResize(void* game);
    static std::uintptr_t __fastcall OnAdviser(void* self);
    static inline std::uintptr_t(__fastcall* adviser_)(void*) = nullptr;  // the engine's own
    void PutIn(std::uintptr_t game);
    void TakeOut(std::uintptr_t game);
    void SetDevice(std::uintptr_t game, EyeDevice* device, int eyes);
    Made Wished() const;
    Edge EdgeNow(int eye) const;
    void Cameras();
    void HoldCameras(bool hold);
    void DrawOnAll(bool all);
    void ShapePanel(bool ours);
    void Release();
    void MakePictures(ID3D11Device* device);
    static bool Compose(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* screen, const view::Mark& mark);
    bool Present(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* screen, const view::Mark& mark);
    ID3D11Texture2D* Together(ID3D11Device* device, ID3D11DeviceContext* context, const Frame& frame);

    stereo::PresenterD3D11 presenter_;
    headset::Headset headset_;
    std::atomic<bool> refused_{false}, wanted_{false}, in_{false};
    std::atomic<std::uint64_t> screen_{0};  // width and height of the back buffer

    // Written before the game is touched, and read from then on.
    Engine engine_;

    // The watching thread only.
    bool found_ = false, ready_ = false, started_ = false;
    std::uint64_t waitingSinceMs_ = 0;
    bool saidUnpresented_ = false;
    cameraunlock::hooks::SlotSwaps swaps_;

    // The game thread only.
    int eyesBefore_ = 0;
    bool menusBefore_ = false;
    bool onAll_ = false;  // the world is drawn on the whole of an eye's picture
    Made made_;
    Size size_;
    std::array<std::uint16_t, 3> images_;
    std::array<float, 2> field_{75, 45};
    std::array<Edge, 2> edges_{};
    std::array<std::array<float, 3>, 2> aside_{};
    std::optional<std::array<TurnedLens, 2>> lenses_;
    bool resizing_ = false;
    std::uint32_t uiWidth_ = 0;  // the engine's own, while it has ours
    bool begun_ = false;
    bool ui_ = false;  // the engine is laying the UI on its panel, and is given a picture for it alone
    std::shared_ptr<const Pictures> pictures_;
    std::shared_ptr<Frame> building_;

    std::mutex lock_;  // guards the frames that wait
    std::deque<std::shared_ptr<Frame>> waiting_;

    // The thread that presents, which has been the game's own.
    std::shared_ptr<Frame> drawing_;
    bool shown_ = false;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> together_;
    std::unique_ptr<LensPass> lens_;
};

}  // namespace uht::prism3d
