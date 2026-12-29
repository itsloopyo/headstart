// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <Windows.h>
#include <d3d11.h>
#include <wrl/client.h>

#include <array>
#include <cstdint>
#include <map>
#include <optional>

#include "creation_code.h"

namespace uht::creation {

// The views a frame may have beside the left eye's: the right eye's, and what a scope magnifies in VR.
inline constexpr std::size_t kMoreViews = 2;

// The pictures temporal anti-aliasing keeps from frame to frame, a set for each view. The engine's own are the left eye's.
// Another view's take their places in the renderer's table for as long as its pass runs, so the engine frees and makes
// anew only its own. The thread that draws only.
class Histories {
public:
    Histories(const code::History& found, std::uintptr_t base) : found_(found), table_(base + found.table) {}

    // Around the pass, which `effect` is, for view 0 (the left eye), 1 or 2. Throws std::runtime_error when Direct3D refuses a picture.
    void Before(void* effect, std::size_t eye, ID3D11Device* device, ID3D11DeviceContext* context);
    void After(void* effect, std::size_t eye);
    // The engine's own back in the table, where After was not reached.
    void PutBack();
    // Whether the pictures are a view's own for all of it, and not only while anti-aliasing is drawn.
    bool OverView() const { return !found_.draw; }
    // The frames are drawn once again.
    void LetGo();
    // View 1 or 2 is not drawn any more. When it is again it starts from the left eye's pictures.
    void LetGo(std::size_t view);

    // What the shaders read the first depth buffer of `width` x `height` by; null where there is none.
    ID3D11ShaderResourceView* Depth(UINT width, UINT height) const;

private:
    // An entry of the renderer's table.
    struct Entry {
        ID3D11Texture2D* texture;
        ID3D11Texture2D* copy;
        ID3D11RenderTargetView* draw;
        ID3D11ShaderResourceView* read;
        ID3D11ShaderResourceView* readCopy;
        ID3D11UnorderedAccessView* write;
    };
    static_assert(sizeof(Entry) == 0x30);
    struct Twin {
        Entry* at = nullptr;  // the engine's entry, for as long as `own` is in it
        Entry of{};  // for the addresses alone
        Entry own{};
        Microsoft::WRL::ComPtr<ID3D11Texture2D> held;  // the engine's, so that no new one of its has the same address
        Microsoft::WRL::ComPtr<ID3D11Texture2D> texture, copy;
        Microsoft::WRL::ComPtr<ID3D11RenderTargetView> draw;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> read, readCopy;
        Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> write;
    };
    // The entry of one of the pictures; null where the engine has not made it.
    Entry* At(std::uint32_t target) const;
    static void Make(Twin& twin, const Entry& of, ID3D11Device* device, ID3D11DeviceContext* context);

    const code::History found_;
    const std::uintptr_t table_;
    std::array<std::map<std::uint32_t, Twin>, kMoreViews> twins_;
    std::array<std::optional<std::map<std::uint32_t, std::uint32_t>>, 1 + kMoreViews> flips_;
    std::optional<std::size_t> swapped_;  // whose pictures are in the table
};

// The grids that volumetric light adds up in from frame to frame, a pair for each view. They lie over the view, so
// one pair would put every shaft of light where the other eye has it. The engine's own are the left eye's. The thread that
// draws only.
class LightGrids {
public:
    LightGrids(const std::array<std::uint32_t, 2>& found, std::uintptr_t base);

    // Around the drawing of view 1 or 2. Throws std::runtime_error when Direct3D refuses a grid.
    void Before(std::size_t view, ID3D11Device* device, ID3D11DeviceContext* context);
    void After();
    void LetGo();
    void LetGo(std::size_t view) { twins_[view - 1] = {}; }

private:
    using Entry = std::array<IUnknown*, 3>;  // the texture, and the views to read and to write it by
    struct Twin {
        Entry of{};  // for the addresses alone
        std::array<Microsoft::WRL::ComPtr<IUnknown>, 3> own;
        Microsoft::WRL::ComPtr<IUnknown> held;  // the engine's texture, so that no new one of its has the same address
    };
    static void Make(Twin& twin, const Entry& of, ID3D11Device* device, ID3D11DeviceContext* context);

    std::array<Entry*, 2> entries_;
    std::array<std::array<Twin, 2>, kMoreViews> twins_;
    std::array<const Entry*, 2> swapped_{};  // the engine's own of each, while another is in its place
};

// A context of its own for each view in the library that Fallout 4's volumetric light is drawn by, which mixes each picture
// with the context's last one. The engine's is the left eye's. The thread that draws only.
class LightShafts {
public:
    LightShafts(const code::LightShafts& found, std::uintptr_t base);

    // Around the drawing of view 1 or 2. Throws std::runtime_error when the library refuses a context.
    void Before(std::size_t view, ID3D11Device* device, ID3D11DeviceContext* context);
    void After();

private:
    using OpenFn = int (*)(unsigned version, void** context, ID3D11Device* device, unsigned flags, void* memory);
    const OpenFn open_;
    const unsigned version_;
    void** const at_;
    // Kept for as long as the game runs: closing a context takes down what the library has for all of them.
    std::array<void*, kMoreViews> own_{};
    void* engines_ = nullptr;
};

}  // namespace uht::creation
