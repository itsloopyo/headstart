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

// The pictures temporal anti-aliasing keeps from frame to frame, a set for each eye. The engine's own are the left eye's.
// The right eye's take their places in the renderer's table for as long as its pass runs, so the engine frees and makes
// anew only its own. The thread that draws only.
class Histories {
public:
    Histories(const code::History& found, std::uintptr_t base) : found_(found), table_(base + found.table) {}

    // Around the pass, which `effect` is, for eye 0 or 1. Throws std::runtime_error when Direct3D refuses a picture.
    void Before(void* effect, std::size_t eye, ID3D11Device* device, ID3D11DeviceContext* context);
    void After(void* effect, std::size_t eye);
    // Whether the pictures are the right eye's own for all of its view, and not only while anti-aliasing is drawn.
    bool OverView() const { return !found_.draw; }
    // The frames are drawn once again.
    void LetGo();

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
        Entry of{};  // for the addresses alone
        Entry own{};
        Microsoft::WRL::ComPtr<ID3D11Texture2D> held;  // the engine's, so that no new one of its has the same address
        Microsoft::WRL::ComPtr<ID3D11Texture2D> texture, copy;
        Microsoft::WRL::ComPtr<ID3D11RenderTargetView> draw;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> read, readCopy;
        Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> write;
    };
    Entry& At(std::uint32_t target) const;
    static void Make(Twin& twin, const Entry& of, ID3D11Device* device, ID3D11DeviceContext* context);

    const code::History found_;
    const std::uintptr_t table_;
    std::map<std::uint32_t, Twin> twins_;
    std::array<std::optional<std::map<std::uint32_t, std::uint32_t>>, 2> flips_;
    bool swapped_ = false;
};

}  // namespace uht::creation
