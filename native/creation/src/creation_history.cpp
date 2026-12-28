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
    Check(device->CreateTexture2D(&desc, nullptr, &made), "CreateTexture2D (the right eye's last picture)");
    context->CopyResource(made.Get(), of);
    return made;
}

}  // namespace

Histories::Entry& Histories::At(std::uint32_t target) const {
    return *reinterpret_cast<Entry*>(table_ + found_.readAt - kReadInEntry + target * sizeof(Entry));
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
        Check(device->CreateShaderResourceView(from, &desc, &out), "CreateShaderResourceView (the right eye's last picture)");
    };
    reads(of.read, twin.read);
    reads(of.readCopy, twin.readCopy);
    D3D11_RENDER_TARGET_VIEW_DESC draw;
    of.draw->GetDesc(&draw);
    Check(device->CreateRenderTargetView(twin.texture.Get(), &draw, &twin.draw), "CreateRenderTargetView (the right eye's last picture)");
    if (of.write) {
        D3D11_UNORDERED_ACCESS_VIEW_DESC write;
        of.write->GetDesc(&write);
        Check(device->CreateUnorderedAccessView(twin.texture.Get(), &write, &twin.write), "CreateUnorderedAccessView (the right eye's last picture)");
    }
    twin.own = {twin.texture.Get(), twin.copy.Get(), twin.draw.Get(), twin.read.Get(), twin.readCopy.Get(), twin.write.Get()};
    twin.of = of;
    twin.held = of.texture;
}

void Histories::Before(void* effect, std::size_t eye, ID3D11Device* device, ID3D11DeviceContext* context) {
    if (eye == 1) {
        for (const std::uint32_t target : found_.targets) {
            // The engine has made its own anew since, at another size.
            if (std::memcmp(&twins_[target].of, &At(target), sizeof(Entry)) != 0) Make(twins_[target], At(target), device, context);
        }
        for (auto& [target, twin] : twins_) At(target) = twin.own;
        swapped_ = true;
        if (flips_[1])
            for (const auto& [at, value] : *flips_[1]) Flip(effect, at) = value;
    }
}

void Histories::After(void* effect, std::size_t eye) {
    flips_[eye].emplace();
    for (const std::uint32_t at : found_.flips) (*flips_[eye])[at] = Flip(effect, at);
    // What the engine counts goes on as the left eye's, which its own pictures are.
    if (eye == 1 && flips_[0])
        for (const auto& [at, value] : *flips_[0]) Flip(effect, at) = value;
    PutBack();
}

void Histories::PutBack() {
    if (std::exchange(swapped_, false))
        for (auto& [target, twin] : twins_) At(target) = twin.of;
}

void Histories::LetGo() {
    twins_.clear();
    flips_ = {};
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
    Check(device->CreateTexture3D(&desc, nullptr, &made), "CreateTexture3D (the right eye's volumetric light)");
    context->CopyResource(made.Get(), from.Get());
    for (std::size_t i = 1; i < of.size(); ++i) {
        ComPtr<ID3D11ShaderResourceView> read;
        ComPtr<ID3D11UnorderedAccessView> write;
        if (!of[i]) continue;
        if (SUCCEEDED(of[i]->QueryInterface(IID_PPV_ARGS(&read)))) {
            D3D11_SHADER_RESOURCE_VIEW_DESC view;
            read->GetDesc(&view);
            read.Reset();
            Check(device->CreateShaderResourceView(made.Get(), &view, &read), "CreateShaderResourceView (the right eye's volumetric light)");
            twin.own[i] = read;
        } else if (SUCCEEDED(of[i]->QueryInterface(IID_PPV_ARGS(&write)))) {
            D3D11_UNORDERED_ACCESS_VIEW_DESC view;
            write->GetDesc(&view);
            write.Reset();
            Check(device->CreateUnorderedAccessView(made.Get(), &view, &write), "CreateUnorderedAccessView (the right eye's volumetric light)");
            twin.own[i] = write;
        } else {
            throw std::runtime_error("the engine's volumetric light is not laid out as expected");
        }
    }
    twin.own[0] = made;
    twin.of = of;
    twin.held = of[0];
}

void LightGrids::Before(ID3D11Device* device, ID3D11DeviceContext* context) {
    for (std::size_t i = 0; i < entries_.size(); ++i) {
        Entry& entry = *entries_[i];
        // There are none while the game's volumetric light is off.
        if (!entry[0]) continue;
        if (twins_[i].of != entry) Make(twins_[i], entry, device, context);
        for (std::size_t k = 0; k < entry.size(); ++k) entry[k] = twins_[i].own[k].Get();
        swapped_[i] = true;
    }
}

void LightGrids::After() {
    for (std::size_t i = 0; i < entries_.size(); ++i)
        if (std::exchange(swapped_[i], false)) *entries_[i] = twins_[i].of;
}

void LightGrids::LetGo() { twins_ = {}; }

LightShafts::LightShafts(const code::LightShafts& found, std::uintptr_t base)
    : open_(*reinterpret_cast<const OpenFn*>(base + found.open)), version_(found.version),
      at_(reinterpret_cast<void**>(base + found.context)) {}

void LightShafts::Before(ID3D11Device* device, ID3D11DeviceContext*) {
    if (!*at_) return;
    if (!own_) {
        void* made = nullptr;
        if (const int status = open_(version_, &made, device, 0, nullptr); status != 0 || !made)
            throw std::runtime_error("GFSDK_GodraysLib gave no second context (" + std::to_string(status) + ")");
        own_ = made;
    }
    engines_ = std::exchange(*at_, own_);
}

void LightShafts::After() {
    if (engines_) *at_ = std::exchange(engines_, nullptr);
}

}  // namespace uht::creation
