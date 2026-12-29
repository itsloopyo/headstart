// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "creation_history.h"

#include <cstring>
#include <stdexcept>
#include <string>
#include <utility>

namespace uht::creation {

namespace {

using Microsoft::WRL::ComPtr;

// Where the view to read is in an entry.
constexpr std::uint64_t kReadInEntry = 0x18;

void Check(HRESULT hr, const char* what) {
    if (FAILED(hr)) throw std::runtime_error(std::string("3D: ") + what + " failed (" + std::to_string(static_cast<unsigned long>(hr)) + ")");
}

std::uint32_t& Flip(void* effect, std::uint32_t at) { return *reinterpret_cast<std::uint32_t*>(static_cast<std::uint8_t*>(effect) + at); }

template <class View>
bool IsOf(View* view, ID3D11Texture2D* texture) {
    ComPtr<ID3D11Resource> of;
    view->GetResource(&of);
    return of.Get() == static_cast<ID3D11Resource*>(texture);
}

ComPtr<ID3D11Texture2D> Like(ID3D11Texture2D* of, ID3D11Device* device, ID3D11DeviceContext* context) {
    if (!of) return nullptr;
    D3D11_TEXTURE2D_DESC desc;
    of->GetDesc(&desc);
    ComPtr<ID3D11Texture2D> made;
    Check(device->CreateTexture2D(&desc, nullptr, &made), "CreateTexture2D (another view's last picture)");
    context->CopyResource(made.Get(), of);
    return made;
}

}  // namespace

Histories::Entry* Histories::At(std::uint32_t target) const {
    if (found_.places) {
        const std::int32_t place = reinterpret_cast<const std::int32_t*>(table_ - found_.table + found_.places)[target];
        if (place < 0) return nullptr;
        target = static_cast<std::uint32_t>(place);
    }
    return reinterpret_cast<Entry*>(table_ + found_.readAt - kReadInEntry + target * sizeof(Entry));
}

void Histories::Make(Twin& twin, const Entry& of, ID3D11Device* device, ID3D11DeviceContext* context) {
    twin = {};
    if (!of.texture || !of.draw || !of.read || !IsOf(of.draw, of.texture) || !IsOf(of.read, of.texture))
        throw std::runtime_error("the engine's pictures are not laid out as expected");
    twin.texture = Like(of.texture, device, context);
    twin.copy = Like(of.copy, device, context);
    const auto reads = [&](ID3D11ShaderResourceView* view, ComPtr<ID3D11ShaderResourceView>& out) {
        if (!view) return;
        D3D11_SHADER_RESOURCE_VIEW_DESC desc;
        view->GetDesc(&desc);
        ID3D11Texture2D* const from = IsOf(view, of.texture) ? twin.texture.Get() : twin.copy.Get();
        Check(device->CreateShaderResourceView(from, &desc, &out), "CreateShaderResourceView (another view's last picture)");
    };
    reads(of.read, twin.read);
    reads(of.readCopy, twin.readCopy);
    D3D11_RENDER_TARGET_VIEW_DESC draw;
    of.draw->GetDesc(&draw);
    Check(device->CreateRenderTargetView(twin.texture.Get(), &draw, &twin.draw), "CreateRenderTargetView (another view's last picture)");
    if (of.write) {
        D3D11_UNORDERED_ACCESS_VIEW_DESC write;
        of.write->GetDesc(&write);
        Check(device->CreateUnorderedAccessView(twin.texture.Get(), &write, &twin.write), "CreateUnorderedAccessView (another view's last picture)");
    }
    twin.own = {twin.texture.Get(), twin.copy.Get(), twin.draw.Get(), twin.read.Get(), twin.readCopy.Get(), twin.write.Get()};
    twin.of = of;
    twin.held = of.texture;
}

void Histories::Before(void* effect, std::size_t eye, ID3D11Device* device, ID3D11DeviceContext* context) {
    if (eye > 0) {
        auto& twins = twins_[eye - 1];
        for (const std::uint32_t target : found_.targets) {
            Entry* const engines = At(target);
            if (!engines) {
                twins.erase(target);
                continue;
            }
            // The engine has made its own anew since, at another size.
            if (std::memcmp(&twins[target].of, engines, sizeof(Entry)) != 0) Make(twins[target], *engines, device, context);
            twins[target].at = engines;
        }
        for (auto& [target, twin] : twins) *twin.at = twin.own;
        swapped_ = eye - 1;
        if (flips_[eye])
            for (const auto& [at, value] : *flips_[eye]) Flip(effect, at) = value;
    }
}

void Histories::After(void* effect, std::size_t eye) {
    flips_[eye].emplace();
    for (const std::uint32_t at : found_.flips) (*flips_[eye])[at] = Flip(effect, at);
    // What the engine counts goes on as the left eye's, which its own pictures are.
    if (eye > 0 && flips_[0])
        for (const auto& [at, value] : *flips_[0]) Flip(effect, at) = value;
    PutBack();
}

void Histories::PutBack() {
    if (const auto whose = std::exchange(swapped_, std::nullopt))
        for (auto& [target, twin] : twins_[*whose]) *twin.at = twin.of;
}

void Histories::LetGo() {
    twins_ = {};
    flips_ = {};
}

void Histories::LetGo(std::size_t view) {
    twins_[view - 1].clear();
    flips_[view].reset();
}

ID3D11ShaderResourceView* Histories::Depth(UINT width, UINT height) const {
    if (!found_.depthBytes) return nullptr;
    constexpr int kBuffers = 12;
    for (int i = 0; i < kBuffers; ++i) {
        auto* const view = *reinterpret_cast<ID3D11ShaderResourceView**>(table_ + found_.depthAt + i * found_.depthBytes);
        if (!view) continue;
        ComPtr<ID3D11Resource> of;
        view->GetResource(&of);
        ComPtr<ID3D11Texture2D> texture;
        D3D11_TEXTURE2D_DESC desc{};
        if (SUCCEEDED(of.As(&texture))) texture->GetDesc(&desc);
        if (desc.Width == width && desc.Height == height && desc.SampleDesc.Count == 1) return view;
    }
    return nullptr;
}

LightGrids::LightGrids(const std::array<std::uint32_t, 2>& found, std::uintptr_t base)
    : entries_{reinterpret_cast<Entry*>(base + found[0]), reinterpret_cast<Entry*>(base + found[1])} {}

void LightGrids::Make(Twin& twin, const Entry& of, ID3D11Device* device, ID3D11DeviceContext* context) {
    twin = {};
    ComPtr<ID3D11Texture3D> from, made;
    if (FAILED(of[0]->QueryInterface(IID_PPV_ARGS(&from)))) throw std::runtime_error("the engine's volumetric light is not laid out as expected");
    D3D11_TEXTURE3D_DESC desc;
    from->GetDesc(&desc);
    Check(device->CreateTexture3D(&desc, nullptr, &made), "CreateTexture3D (another view's volumetric light)");
    context->CopyResource(made.Get(), from.Get());
    for (std::size_t i = 1; i < of.size(); ++i) {
        ComPtr<ID3D11ShaderResourceView> read;
        ComPtr<ID3D11UnorderedAccessView> write;
        if (!of[i]) continue;
        if (SUCCEEDED(of[i]->QueryInterface(IID_PPV_ARGS(&read)))) {
            D3D11_SHADER_RESOURCE_VIEW_DESC view;
            read->GetDesc(&view);
            read.Reset();
            Check(device->CreateShaderResourceView(made.Get(), &view, &read), "CreateShaderResourceView (another view's volumetric light)");
            twin.own[i] = read;
        } else if (SUCCEEDED(of[i]->QueryInterface(IID_PPV_ARGS(&write)))) {
            D3D11_UNORDERED_ACCESS_VIEW_DESC view;
            write->GetDesc(&view);
            write.Reset();
            Check(device->CreateUnorderedAccessView(made.Get(), &view, &write), "CreateUnorderedAccessView (another view's volumetric light)");
            twin.own[i] = write;
        } else {
            throw std::runtime_error("the engine's volumetric light is not laid out as expected");
        }
    }
    twin.own[0] = made;
    twin.of = of;
    twin.held = of[0];
}

void LightGrids::Before(std::size_t view, ID3D11Device* device, ID3D11DeviceContext* context) {
    for (std::size_t i = 0; i < entries_.size(); ++i) {
        Entry& entry = *entries_[i];
        // There are none while the game's volumetric light is off.
        if (!entry[0]) continue;
        Twin& twin = twins_[view - 1][i];
        if (twin.of != entry) Make(twin, entry, device, context);
        for (std::size_t k = 0; k < entry.size(); ++k) entry[k] = twin.own[k].Get();
        swapped_[i] = &twin.of;
    }
}

void LightGrids::After() {
    for (std::size_t i = 0; i < entries_.size(); ++i)
        if (const Entry* const engines = std::exchange(swapped_[i], nullptr)) *entries_[i] = *engines;
}

void LightGrids::LetGo() { twins_ = {}; }

LightShafts::LightShafts(const code::LightShafts& found, std::uintptr_t base)
    : open_(*reinterpret_cast<const OpenFn*>(base + found.open)), version_(found.version),
      at_(reinterpret_cast<void**>(base + found.context)) {}

void LightShafts::Before(std::size_t view, ID3D11Device* device, ID3D11DeviceContext*) {
    if (!*at_) return;
    void*& own = own_[view - 1];
    if (!own) {
        void* made = nullptr;
        if (const int status = open_(version_, &made, device, 0, nullptr); status != 0 || !made)
            throw std::runtime_error("GFSDK_GodraysLib gave no other context (" + std::to_string(status) + ")");
        own = made;
    }
    engines_ = std::exchange(*at_, own);
}

void LightShafts::After() {
    if (engines_) *at_ = std::exchange(engines_, nullptr);
}

}  // namespace uht::creation
