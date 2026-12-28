// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <d3d11.h>
#include <d3d12.h>
#include <d3d9.h>

#include <array>
#include <atomic>
#include <memory>
#include <mutex>
#include <optional>
#include <string>

#include "stereo/stereo_d3d12.h"
#include "stereo/stereo_frames.h"
#include "stereo/stereo_split_d3d11.h"
#include "vr/vr_publisher_d3d11.h"
#include "vr/vr_publisher_d3d12.h"
#include "vr/vr_publisher_d3d9.h"
#include "vr/vr_publisher_gl.h"
#include "vr/vr_slow_glass.h"
#include "vr/vr_view.h"

// The player inside the game with a VR headset on: which of HeadStart's Views a frame is drawn from, and what
// was drawn handed back with it. What the engine is made to do for that is each backend's own.
namespace uht::headset {

// The reasons the app reads for a player with a VR headset on (crates/headstart-core/src/status_reasons.toml).
inline constexpr const char* kInside = "the player's head is in the game itself";
inline constexpr const char* kInsideFlat = "the picture in the VR headset is flat";

class Headset final : public stereo::Clears12 {
public:
    // They go round, each for one frame on its way from the thread that builds it to the one that presents it.
    static constexpr int kSlots = 6;

    Headset() = default;
    Headset(const Headset&) = delete;
    Headset& operator=(const Headset&) = delete;

    // Game thread, as a frame begins: waits for the headset's next, and reads where the head is to be in it.
    // Whether VR is up and this game can be drawn for it. While it is not up it is looked for only with VR `on`.
    bool Begin(bool on);
    // The same for a frame that is not built here: it waits for nothing.
    bool Look(bool on);
    // Whether the last Begin or Look found it up. Any thread.
    bool Up() const { return up_.load(std::memory_order_acquire); }
    // Game thread: what the frame is to be drawn from. Null while no pose is known, and its picture is flat.
    const vr::View* Now() const { return view_ && view_->id ? &*view_ : nullptr; }
    // Game thread, once a frame that is drawn from Now(): whether to draw the glass that the player looks `through`, as
    // vr::SlowGlass has it.
    bool KeepsGlass(bool through);
    // Game thread: whose panel the frame's HUD is laid out for. That is the frame before's, as a game may put marks on
    // it before the frame begins; the first frame has its own.
    const vr::View* OfHud() const { return before_ ? &*before_ : Now(); }

    // Any thread: the player cannot be inside this game, for `why`. Said once VR is up, and 3D goes on without.
    void CannotBe(const std::string& why);
    // Any thread: what was said, or what has failed for good. Empty while neither is so.
    std::string Cannot();

    // Game thread: a frame is drawn from Now(). Answers the slot its picture comes with.
    int Draw();
    // The same, with pictures that end at other angles than Now()'s.
    int Draw(const std::array<vr::Fov, 2>& fov);
    // The same as the first, for a frame whose HUD is laid out for Now()'s panel and not OfHud()'s.
    int DrawWithHud();
    // Before the engine has the frame's views: where its eyes see what the game is aimed at.
    void MarkAt(int slot, const std::array<vr::Mark, 2>& marks);
    // The HUD of that frame was laid out for the panel of the View `id`, where that is known only once it is drawn.
    void HudAt(int slot, std::uint64_t id);
    // The same: the player looks through glass in it, which is `glass` in each eye, and what is seen in it is handed to Show
    // with the frame.
    void GlassAt(int slot, const std::array<vr::Glass, 2>& glass);
    // The presenting thread: whether that was said of the frame. What is seen in the glass is needed in no other.
    bool ThroughGlass(int slot);
    // Where on the game's screen its own picture lies in that frame, as vr::Drawn::inside.
    void InsideAt(int slot, const std::array<int, 4>& inside);
    // The frame in `slot` is not fit to be seen. The last picture stays.
    void Drop(int slot);

    // Presenting thread, while Up: hands over a frame. `slot` is that of `drawn`; with nothing drawn the
    // picture is all of `screen`.
    void Show(ID3D11Device* device, ID3D11Texture2D* screen, const std::optional<stereo::SplitD3D11::Pictures>& drawn, int slot,
              ID3D11Texture2D* magnified = nullptr);
    // Before the first Show on Direct3D 11: how the game's HUD was drawn, where that is not as most have it.
    void HudWrites(stereo::HudLayer hud) { hudLayer_ = hud; }
    // The same on Direct3D 12, with `screen` the back buffer, in the PRESENT state. With no `slot` the picture is all
    // of `screen`. The eyes are known for taken after.
    void Show(ID3D12Device* device, ID3D12CommandQueue* queue, ID3D12Resource* screen, const std::optional<stereo::Pictures12>& drawn, std::optional<int> slot,
              ID3D12Resource* magnified = nullptr, D3D12_RESOURCE_STATES magnifiedState = D3D12_RESOURCE_STATE_COMMON);
    // The same on Direct3D 9, with both eyes in one picture. With no `eyes` the frame is flat, and `screen` all of it.
    void Show(IDirect3DDevice9* device, IDirect3DSurface9* screen, IDirect3DSurface9* eyes, int slot, IDirect3DSurface9* magnified = nullptr,
              IDirect3DSurface9* reticle = nullptr);
    // The same on OpenGL, where the presenting thread is the one with the game's context current. The game takes vsync
    // off itself. With no `slot` the frame is flat. False when it was left out, as every picture is still on its way or its
    // frame was dropped, or after something failed for good. Throws stereo::NoGlPicture for pictures that cannot be read.
    bool Show(const vr::GlPictures& pictures, std::optional<int> slot, bool alphaSquared);
    // Before the first Show: its Direct3D 9 pictures are shared where the game's device can.
    void Share9() { way9_ = stereo::BridgeD3D9::Way::Shared; }
    // Presenting thread, before the game resets its Direct3D 9 device.
    void LetGo9() { publisher9_.reset(); }
    // Presenting thread, after a Show on Direct3D 12.
    bool Clear(ID3D12Resource* next, ID3D12CommandQueue* queue) override;
    void ClearEyes(ID3D12Resource* eyes, D3D12_RESOURCE_STATES state, ID3D12CommandQueue* drawnOn) override;
    // Presenting thread, for each frame while Up: whether VR still is. One that was not `begun`, as in a film that has
    // the engine draw no world, is held to the headset's time here, as nothing else does it.
    bool KeepsTime(bool begun);
    // Presenting thread: whether Show was called and Down has not been since.
    bool Shows() const { return shows_; }
    // Presenting thread, while not Up: takes back what was handed over.
    void Down();

private:
    int Queue(const std::array<vr::Fov, 2>& fov, std::uint64_t hudId);
    struct Frame {
        std::uint64_t id = 0;  // 0 for one that is not to be seen
        std::uint64_t hudId = 0;
        vr::Fov fov[2]{};
        std::array<vr::Mark, 2> marks{};
        std::array<vr::Glass, 2> glass{};
        std::array<int, 4> inside{};
    };
    void Fail(const std::string& why);
    // What was drawn in `slot`, or nothing where it is not to be seen.
    std::optional<Frame> Drawn(int slot);

    vr::ViewReader reader_;
    std::atomic<bool> up_{false};

    std::mutex lock_;  // guards the three below
    std::string cannot_;
    bool said_ = false;
    std::array<Frame, kSlots> frames_{};

    // The game thread only.
    std::optional<vr::View> view_, before_;
    vr::SlowGlass slowGlass_;
    int next_ = 0;

    // The presenting thread only.
    bool shows_ = false;
    stereo::HudLayer hudLayer_;
    vr::ViewReader watch_;
    bool watched_ = false;  // the last KeepsTime found it up
    std::unique_ptr<vr::PublisherD3D11> publisher_;
    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    std::unique_ptr<vr::PublisherD3D12> publisher12_;
    std::unique_ptr<vr::PublisherD3D9> publisher9_;
    stereo::BridgeD3D9::Way way9_ = stereo::BridgeD3D9::Way::Memory;
    std::unique_ptr<vr::PublisherGl> publisherGl_;
};

}  // namespace uht::headset
