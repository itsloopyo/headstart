// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "vr_publisher_d3d11.h"

#include <d3d11_4.h>
#include <d3dcompiler.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <utility>

#include <cameraunlock/logging/file_log.h>

#include "stereo/d3d11_state.h"
#include "stereo/stereo_d3d11.h"
#include "vr_math.h"
#include "vr_shader.h"

namespace uht::vr {
namespace log = ::cameraunlock::logging;

namespace {

using Microsoft::WRL::ComPtr;
using stereo::d3d11::Check;

// How far the aim mark's edge is from its middle, one unit ahead of the eye: a third of a degree.
constexpr float kMarkReach = 0.0058f;

ComPtr<ID3DBlob> Compile(const char* entry, const char* target) {
    ComPtr<ID3DBlob> code, errors;
    const HRESULT hr = D3DCompile(kPassShader, std::strlen(kPassShader), nullptr, nullptr, nullptr, entry, target, 0, 0, &code, &errors);
    if (FAILED(hr) && errors) throw std::runtime_error(std::string("VR: ") + static_cast<const char*>(errors->GetBufferPointer()));
    Check(hr, "D3DCompile");
    return code;
}

class Progress11 : public Progress {
public:
    explicit Progress11(ID3D11Device* device) {
        ComPtr<ID3D11Device5> device5;
        ComPtr<ID3D11DeviceContext> context;
        device->GetImmediateContext(&context);
        // Both came with Windows 10 1703.
        Check(device->QueryInterface(IID_PPV_ARGS(&device5)), "ID3D11Device5");
        Check(context.As(&context_), "ID3D11DeviceContext4");
        Check(device5->CreateFence(0, D3D11_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence_)), "CreateFence");
    }
    void After(std::uint64_t ticket, HANDLE event) override {
        Check(context_->Signal(fence_.Get(), ticket), "Signal");
        Check(fence_->SetEventOnCompletion(ticket, event), "SetEventOnCompletion");
        context_->Flush();
    }
    std::uint64_t Reached() const override { return fence_->GetCompletedValue(); }

private:
    ComPtr<ID3D11DeviceContext4> context_;
    ComPtr<ID3D11Fence> fence_;
};

}  // namespace

PublisherD3D11::PublisherD3D11(ID3D11Device* device, const ViewReader& view) : PublisherD3D11(device, view, std::make_unique<Progress11>(device)) {}

PublisherD3D11::PublisherD3D11(ID3D11Device* device, const ViewReader& view, std::unique_ptr<Progress> progress)
    : view_(view), device_(device), progress_(std::move(progress)) {
    device->GetImmediateContext(&context_);
    static const ComPtr<ID3DBlob> vs = Compile("VSMain", "vs_4_0"), ps = Compile("PSMain", "ps_4_0");
    Check(device->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &vs_), "CreateVertexShader");
    Check(device->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &ps_), "CreatePixelShader");
    const CD3D11_BUFFER_DESC constants(sizeof(PassConstants), D3D11_BIND_CONSTANT_BUFFER);
    Check(device->CreateBuffer(&constants, nullptr, &constants_), "CreateBuffer");
    CD3D11_RASTERIZER_DESC raster{CD3D11_DEFAULT{}};
    raster.CullMode = D3D11_CULL_NONE;
    Check(device->CreateRasterizerState(&raster, &raster_), "CreateRasterizerState");
    CD3D11_DEPTH_STENCIL_DESC depth{CD3D11_DEFAULT{}};
    depth.DepthEnable = FALSE;
    Check(device->CreateDepthStencilState(&depth, &depth_), "CreateDepthStencilState");
    const CD3D11_SAMPLER_DESC sampler{CD3D11_DEFAULT{}};
    Check(device->CreateSamplerState(&sampler, &sampler_), "CreateSamplerState");
    // The HUD's colours are times its cover already.
    CD3D11_BLEND_DESC behind{CD3D11_DEFAULT{}};
    behind.RenderTarget[0] = {TRUE, D3D11_BLEND_INV_DEST_ALPHA, D3D11_BLEND_ONE, D3D11_BLEND_OP_ADD, D3D11_BLEND_ONE, D3D11_BLEND_ZERO, D3D11_BLEND_OP_ADD, D3D11_COLOR_WRITE_ENABLE_ALL};
    Check(device->CreateBlendState(&behind, &behind_), "CreateBlendState");
    finished_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!finished_) throw std::runtime_error("VR: CreateEvent failed, Win32 error " + std::to_string(GetLastError()));
    watch_ = std::thread(&PublisherD3D11::Watch, this);
}

PublisherD3D11::~PublisherD3D11() {
    {
        const std::lock_guard<std::mutex> hold(lock_);
        stop_ = true;
    }
    SetEvent(finished_);
    watch_.join();
    CloseHandle(finished_);
}

void PublisherD3D11::Watch() {
    for (;;) {
        WaitForSingleObject(finished_, INFINITE);
        const std::lock_guard<std::mutex> hold(lock_);
        const std::uint64_t done = progress_->Reached();
        // What a lost device answers. The game does not outlive it.
        if (stop_ || done == UINT64_MAX) return;
        const std::optional<int> slot = ring_.Finished(done);
        if (!slot) continue;
        const Slot& s = slots_[*slot];
        view_.Finished(s.inside.id);
        if (s.plain) share_.Shown(s.shown->handle, s.shown->width, s.shown->height);
        else share_.Shown(s.shown->handle, s.shown->width, s.shown->height, s.inside);
    }
}

void PublisherD3D11::Fit(Target& target, UINT width, UINT height) {
    if (target.texture && target.width == width && target.height == height) return;
    target = {};
    CD3D11_TEXTURE2D_DESC desc(DXGI_FORMAT_R8G8B8A8_UNORM, width, height, 1, 1, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET);
    desc.MiscFlags = D3D11_RESOURCE_MISC_SHARED;
    Check(device_->CreateTexture2D(&desc, nullptr, &target.texture), "CreateTexture2D (a picture for the headset)");
    Check(device_->CreateRenderTargetView(target.texture.Get(), nullptr, &target.view), "CreateRenderTargetView (a picture for the headset)");
    ComPtr<IDXGIResource> resource;
    Check(target.texture.As(&resource), "IDXGIResource");
    Check(resource->GetSharedHandle(&target.handle), "GetSharedHandle");
    target.width = width;
    target.height = height;
}

// Its stored values, whatever the game reads them as.
PublisherD3D11::Source PublisherD3D11::Readable(ID3D11Texture2D* texture, Source& copy, bool snapshot) {
    D3D11_TEXTURE2D_DESC desc;
    texture->GetDesc(&desc);
    const DXGI_FORMAT raw = stereo::RawFormat(desc.Format), typeless = stereo::Typeless(desc.Format);
    const CD3D11_SHADER_RESOURCE_VIEW_DESC view(D3D11_SRV_DIMENSION_TEXTURE2D, raw);
    const bool as = desc.SampleDesc.Count == 1 && desc.BindFlags & D3D11_BIND_SHADER_RESOURCE && (desc.Format == raw || desc.Format == typeless);
    if (as && !snapshot) {
        Source source{texture, nullptr, desc.Width, desc.Height};
        Check(device_->CreateShaderResourceView(texture, &view, &source.view), "CreateShaderResourceView (what the game drew)");
        return source;
    }
    D3D11_TEXTURE2D_DESC had{};
    if (copy.texture) copy.texture->GetDesc(&had);
    if (had.Width != desc.Width || had.Height != desc.Height || had.Format != typeless) {
        copy = {};
        const CD3D11_TEXTURE2D_DESC to(typeless, desc.Width, desc.Height, 1, 1, D3D11_BIND_SHADER_RESOURCE);
        Check(device_->CreateTexture2D(&to, nullptr, &copy.texture), "CreateTexture2D (a copy of the screen)");
        Check(device_->CreateShaderResourceView(copy.texture.Get(), &view, &copy.view), "CreateShaderResourceView (a copy of the screen)");
        copy.width = desc.Width;
        copy.height = desc.Height;
    }
    if (desc.SampleDesc.Count > 1) context_->ResolveSubresource(copy.texture.Get(), 0, texture, 0, desc.Format == typeless ? raw : desc.Format);
    else context_->CopySubresourceRegion(copy.texture.Get(), 0, 0, 0, 0, texture, 0, nullptr);
    return copy;
}

bool PublisherD3D11::Show(const Drawn& drawn, const std::optional<stereo::PointerNow>& pointer) {
    std::optional<int> free;
    {
        const std::lock_guard<std::mutex> hold(lock_);
        free = ring_.Take(view_.Holds());
    }
    if (!free && !drawn.eyeBehind) return false;
    {
        const stereo::d3d11::Saved saved(context_.Get());
        ID3D11DeviceContext* const c = context_.Get();
        c->SetPredication(nullptr, FALSE);
        c->IASetInputLayout(nullptr);
        c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        c->VSSetShader(vs_.Get(), nullptr, 0);
        c->HSSetShader(nullptr, nullptr, 0);
        c->DSSetShader(nullptr, nullptr, 0);
        c->GSSetShader(nullptr, nullptr, 0);
        c->PSSetShader(ps_.Get(), nullptr, 0);
        c->PSSetConstantBuffers(0, 1, constants_.GetAddressOf());
        c->RSSetState(raster_.Get());
        c->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
        c->OMSetDepthStencilState(depth_.Get(), 0);
        if (free && drawn.id) DrawEyes(drawn, slots_[*free]);
        c->OMSetRenderTargets(0, nullptr, nullptr);
        // Unity can store squared coverage or blend in linear light. Both need the original
        // HUD in the shader, even on frames when the headset has no free slot.
        const bool snapshot = drawn.eyeBehind && (drawn.linearBlend || drawn.alphaSquared);
        if (free || snapshot) {
            const Source screen = Readable(drawn.screen, snapshot ? hudCopy_ : copy_, snapshot);
            if (free) DrawPanel(drawn, screen, slots_[*free], pointer);
        }
        if (drawn.eyeBehind) PutBehind(drawn);
        // Its view comes off here, as what the state is put back to may not name every place.
        ID3D11ShaderResourceView* const none = nullptr;
        c->PSSetShaderResources(0, 1, &none);
        c->PSSetShaderResources(3, 1, &none);
        c->PSSetShaderResources(4, 1, &none);
    }
    if (!free) return false;
    Slot& slot = slots_[*free];
    const Target& shown = drawn.id ? slot.world : slot.flat;
    stereo::Inside inside;
    if (drawn.id) {
        inside.id = drawn.id;
        inside.hudId = drawn.hudId;
        for (int eye = 0; eye < 2; ++eye) {
            const Fov& f = drawn.fov[eye];
            const float angles[4] = {f.left, f.right, f.up, f.down};
            std::copy(std::begin(angles), std::end(angles), inside.fov[eye]);
        }
        inside.hud = slot.hud.handle;
        inside.hudWidth = slot.hud.width;
        inside.hudHeight = slot.hud.height;
    }
    ++ticket_;
    {
        const std::lock_guard<std::mutex> hold(lock_);
        slot.shown = &shown;
        slot.inside = inside;
        slot.plain = drawn.plain;
        ring_.Drew(*free, reinterpret_cast<std::uintptr_t>(shown.handle), ticket_);
    }
    progress_->After(ticket_, finished_);
    return true;
}

void PublisherD3D11::DrawEyes(const Drawn& drawn, Slot& slot) {
    const std::optional<Source> magnified = drawn.magnified ? std::optional(Readable(drawn.magnified, glassCopy_)) : std::nullopt;
    if (const bool glass = magnified && (drawn.glass[0].shown || drawn.glass[1].shown); glass != glassShown_) {
        glassShown_ = glass;
        if (glass) log::Line("vr: the scope's picture, %u x %u, goes into the eyes", magnified->width, magnified->height);
    }
    const std::optional<Source> reticle = drawn.reticle ? std::optional(Readable(drawn.reticle, reticleCopy_)) : std::nullopt;
    for (int eye = 0; eye < 2; ++eye) {
        const Source source = Readable(drawn.eyes[drawn.together ? 0 : eye], copy_);
        const UINT width = drawn.together ? source.width / 2 : source.width;
        Fit(slot.world, width * 2, source.height);
        PassConstants k;
        k.kind = static_cast<int>(Pass::Eye);
        k.upsideDown = drawn.upsideDown;
        k.origin = static_cast<float>(width * static_cast<UINT>(eye));
        k.from = drawn.together ? static_cast<int>(width) * eye : 0;
        k.size[0] = static_cast<float>(width);
        k.size[1] = static_cast<float>(source.height);
        const Fov& f = drawn.fov[eye];
        const Edges e = EdgesOf(f.left, f.right, f.up, f.down);
        const float lens[4] = {e.left, e.right, e.up, e.down};
        std::ranges::copy(lens, k.lens);
        if (const Glass& glass = drawn.glass[eye]; magnified && glass.shown) {
            std::ranges::copy(glass.middle, k.glassMiddle);
            std::ranges::copy(glass.right, k.glassRight);
            std::ranges::copy(glass.up, k.glassUp);
            k.glassUp[3] = glass.cross;
            const auto length = [](const Vec& v) { return std::hypot(v[0], v[1], v[2]); };
            k.glassMiddle[3] = length(glass.right) / length(glass.middle) * k.size[0] / (e.right - e.left);
        }
        if (const Mark& mark = drawn.marks[eye]; mark.shown) {
            const float across = k.size[0] / (e.right - e.left), tall = k.size[1] / (e.up - e.down);
            k.mark[0] = (mark.right - e.left) * across;
            k.mark[1] = (e.up - mark.up) * tall;
            k.mark[2] = kMarkReach * across;
            k.mark[3] = kMarkReach * tall;
            k.markOpacity = mark.opacity;
            k.markRing = mark.ring / kMarkReach;
            if (reticle && mark.reticle.shown) {
                std::ranges::copy(mark.reticle.middle, k.reticleMiddle);
                std::ranges::copy(mark.reticle.right, k.reticleRight);
                std::ranges::copy(mark.reticle.up, k.reticleUp);
                k.reticleMiddle[3] = 1;
            }
        }
        ID3D11DeviceContext* const c = context_.Get();
        c->UpdateSubresource(constants_.Get(), 0, nullptr, &k, 0, 0);
        c->OMSetRenderTargets(1, slot.world.view.GetAddressOf(), nullptr);
        c->PSSetShaderResources(0, 1, source.view.GetAddressOf());
        if (magnified) c->PSSetShaderResources(3, 1, magnified->view.GetAddressOf());
        if (reticle) c->PSSetShaderResources(4, 1, reticle->view.GetAddressOf());
        c->PSSetSamplers(0, 1, sampler_.GetAddressOf());
        const CD3D11_VIEWPORT half(k.origin, 0.0f, k.size[0], k.size[1]);
        c->RSSetViewports(1, &half);
        c->Draw(3, 0);
    }
}

void PublisherD3D11::PutBehind(const Drawn& drawn) {
    ID3D11DeviceContext* const c = context_.Get();
    // The game may still have the eyes as its target, and then no shader reads them.
    c->OMSetRenderTargets(0, nullptr, nullptr);
    const Source source = Readable(drawn.eyes[0], copy_);
    // In place of the screen, which cannot be read and drawn into at once.
    c->PSSetShaderResources(0, 1, source.view.GetAddressOf());
    D3D11_TEXTURE2D_DESC desc;
    drawn.screen->GetDesc(&desc);
    const bool srgb = stereo::IsSrgb(desc.Format);
    const CD3D11_RENDER_TARGET_VIEW_DESC stored(desc.SampleDesc.Count > 1 ? D3D11_RTV_DIMENSION_TEXTURE2DMS : D3D11_RTV_DIMENSION_TEXTURE2D,
                                              srgb ? desc.Format : stereo::RawFormat(desc.Format));
    ComPtr<ID3D11RenderTargetView> view;
    Check(device_->CreateRenderTargetView(drawn.screen, &stored, &view), "CreateRenderTargetView (the screen)");
    PassConstants k;
    k.kind = static_cast<int>(Pass::Behind);
    k.encode = srgb;
    k.linearBlend = drawn.linearBlend;
    k.alphaSquared = drawn.alphaSquared;
    k.upsideDown = drawn.upsideDown;
    k.size[0] = static_cast<float>(drawn.together ? source.width / 2 : source.width);
    k.size[1] = static_cast<float>(source.height);
    k.to[0] = static_cast<int>(desc.Width);
    k.to[1] = static_cast<int>(desc.Height);
    c->UpdateSubresource(constants_.Get(), 0, nullptr, &k, 0, 0);
    c->PSSetSamplers(0, 1, sampler_.GetAddressOf());
    if (drawn.linearBlend || drawn.alphaSquared) c->PSSetShaderResources(2, 1, hudCopy_.view.GetAddressOf());
    else c->OMSetBlendState(behind_.Get(), nullptr, 0xFFFFFFFF);
    c->OMSetRenderTargets(1, view.GetAddressOf(), nullptr);
    const CD3D11_VIEWPORT all(0.0f, 0.0f, static_cast<float>(desc.Width), static_cast<float>(desc.Height));
    c->RSSetViewports(1, &all);
    c->Draw(3, 0);
}

void PublisherD3D11::DrawPanel(const Drawn& drawn, const Source& source, Slot& slot, const std::optional<stereo::PointerNow>& pointer) {
    ID3D11DeviceContext* const c = context_.Get();
    const bool world = drawn.id != 0;
    const UINT shrink = (std::max(source.width, source.height) + kPanel - 1) / kPanel;
    const UINT width = std::max(source.width / shrink, 1u), height = std::max(source.height / shrink, 1u);
    Target& to = world ? slot.hud : slot.flat;
    Fit(to, world ? width : width * 2, height);
    PassConstants k;
    k.kind = static_cast<int>(world ? Pass::Hud : Pass::Screen);
    if (world) std::ranges::copy(drawn.inside, k.inside);
    k.noBlack = world && drawn.magnified && (drawn.glass[0].shown || drawn.glass[1].shown);
    k.shrink = static_cast<int>(shrink);
    k.linearBlend = drawn.linearBlend;
    k.alphaSquared = drawn.alphaSquared;
    k.to[0] = static_cast<int>(width);
    k.to[1] = static_cast<int>(height);
    pointer_.Place(k.pointer, pointer, [&](const stereo::PointerImage& image) {
        const CD3D11_TEXTURE2D_DESC desc(DXGI_FORMAT_B8G8R8A8_UNORM, static_cast<UINT>(image.width), static_cast<UINT>(image.height), 1, 1,
                                         D3D11_BIND_SHADER_RESOURCE, D3D11_USAGE_IMMUTABLE);
        const D3D11_SUBRESOURCE_DATA data{image.bgra.data(), desc.Width * 4, 0};
        ComPtr<ID3D11Texture2D> texture;
        Check(device_->CreateTexture2D(&desc, &data, &texture), "CreateTexture2D (VR cursor)");
        Check(device_->CreateShaderResourceView(texture.Get(), nullptr, &cursor_), "CreateShaderResourceView (VR cursor)");
    });
    c->PSSetShaderResources(1, 1, cursor_.GetAddressOf());
    c->PSSetSamplers(0, 1, sampler_.GetAddressOf());
    k.size[0] = static_cast<float>(source.width);
    k.size[1] = static_cast<float>(source.height);
    c->OMSetRenderTargets(1, to.view.GetAddressOf(), nullptr);
    c->PSSetShaderResources(0, 1, source.view.GetAddressOf());
    for (int eye = 0; eye < (world ? 1 : 2); ++eye) {
        k.origin = static_cast<float>(width * static_cast<UINT>(eye));
        c->UpdateSubresource(constants_.Get(), 0, nullptr, &k, 0, 0);
        const CD3D11_VIEWPORT part(k.origin, 0.0f, static_cast<float>(width), static_cast<float>(height));
        c->RSSetViewports(1, &part);
        c->Draw(3, 0);
    }
}

}  // namespace uht::vr
