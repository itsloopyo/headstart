// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <d3d12.h>
#include <d3d12sdklayers.h>
#include <dxgi1_4.h>

#include <string>

#include "gpu.h"
#include "wine.h"

namespace uht::test {

inline void Must(HRESULT hr, const char* what) {
    if (FAILED(hr)) throw std::runtime_error(std::string(what) + " was refused");
}

// Asked before a Gpu12 is made: Wine answers E_NOTIMPL to the call that finds the software renderer.
inline bool NoGpu12() { return SkippedUnderWine("its DXGI has no EnumWarpAdapter"); }

// A Direct3D 12 game, with Direct3D's own checks on it where Windows has them installed.
struct Gpu12 {
    ComPtr<IDXGIFactory4> factory;
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12InfoQueue> complaints;
    ComPtr<ID3D12Fence> fence;
    UINT64 done = 0;
    ID3D12CommandList* last = nullptr;  // the list submitted last, for its address alone
    // SplitD3D12 knows a list by its address, and is not told of every one that is submitted here.
    std::vector<ComPtr<ID3D12GraphicsCommandList>> kept;

    Gpu12() {
        ComPtr<ID3D12Debug> debug;
        if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)))) debug->EnableDebugLayer();
        ComPtr<IDXGIAdapter> warp;
        Must(CreateDXGIFactory1(IID_PPV_ARGS(&factory)), "CreateDXGIFactory1");
        Must(factory->EnumWarpAdapter(IID_PPV_ARGS(&warp)), "EnumWarpAdapter");
        Must(D3D12CreateDevice(warp.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device)), "D3D12CreateDevice");
        device.As(&complaints);
        if (!complaints) std::printf("   (Windows' Graphics Tools are not installed, so Direct3D 12's own checks are off)\n");
        // They end the process on the worst of what they find, before it is printed.
        else for (const auto severity : {D3D12_MESSAGE_SEVERITY_CORRUPTION, D3D12_MESSAGE_SEVERITY_ERROR}) complaints->SetBreakOnSeverity(severity, FALSE);
        const D3D12_COMMAND_QUEUE_DESC desc{};
        Must(device->CreateCommandQueue(&desc, IID_PPV_ARGS(&queue)), "CreateCommandQueue");
        Must(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)), "CreateFence");
    }
    template <class Record>
    void Run(const Record& record) {
        ComPtr<ID3D12CommandAllocator> allocator;
        ComPtr<ID3D12GraphicsCommandList> list;
        Must(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator)), "CreateCommandAllocator");
        Must(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr, IID_PPV_ARGS(&list)), "CreateCommandList");
        record(list.Get());
        Must(list->Close(), "Close");
        ID3D12CommandList* const lists[1] = {list.Get()};
        queue->ExecuteCommandLists(1, lists);
        last = lists[0];
        kept.push_back(list);
        Finish();
    }
    void Finish() { Finish(queue.Get()); }
    void Finish(ID3D12CommandQueue* on) {
        Must(on->Signal(fence.Get(), ++done), "Signal");
        Must(fence->SetEventOnCompletion(done, nullptr), "SetEventOnCompletion");
    }
    ComPtr<ID3D12Resource> Buffer(UINT64 size, D3D12_HEAP_TYPE type) {
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = type;
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        desc.Width = size;
        desc.Height = desc.DepthOrArraySize = desc.MipLevels = 1;
        desc.SampleDesc.Count = 1;
        desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        ComPtr<ID3D12Resource> buffer;
        Must(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                                             type == D3D12_HEAP_TYPE_UPLOAD ? D3D12_RESOURCE_STATE_GENERIC_READ : D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                             IID_PPV_ARGS(&buffer)),
             "CreateCommittedResource (a buffer)");
        return buffer;
    }
    static void Move(ID3D12GraphicsCommandList* list, ID3D12Resource* r, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
        if (from == to) return;
        D3D12_RESOURCE_BARRIER b{};
        b.Transition = {r, 0, from, to};
        list->ResourceBarrier(1, &b);
    }
    // `format` is of four bytes a pixel, which are the image's as they are.
    D3D12_TEXTURE_COPY_LOCATION Rows(ID3D12Resource* buffer, const Image& i, DXGI_FORMAT format) {
        D3D12_TEXTURE_COPY_LOCATION at{buffer, D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT, {}};
        at.PlacedFootprint.Footprint = {format, static_cast<UINT>(i.w), static_cast<UINT>(i.h), 1, Pitch(i.w)};
        return at;
    }
    static UINT Pitch(int w) { return (static_cast<UINT>(w) * 4 + 255) & ~255u; }
    // Draws `i` into `to` as a game does, from `state` and back to it. Unnamed, no barrier says that it was
    // copied into: Direct3D takes a common one for that by itself.
    void Paint(ID3D12Resource* to, const Image& i, D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_COMMON, bool named = true) {
        const ComPtr<ID3D12Resource> up = Buffer(static_cast<UINT64>(Pitch(i.w)) * static_cast<UINT64>(i.h), D3D12_HEAP_TYPE_UPLOAD);
        char* at = nullptr;
        Must(up->Map(0, nullptr, reinterpret_cast<void**>(&at)), "Map");
        for (int y = 0; y < i.h; ++y) std::memcpy(at + static_cast<std::size_t>(y) * Pitch(i.w), &i.px[static_cast<std::size_t>(y * i.w)], static_cast<std::size_t>(i.w) * 4);
        up->Unmap(0, nullptr);
        Run([&](ID3D12GraphicsCommandList* list) {
            const D3D12_TEXTURE_COPY_LOCATION from = Rows(up.Get(), i, to->GetDesc().Format), dest{to, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, {}};
            if (named) Move(list, to, state, D3D12_RESOURCE_STATE_COPY_DEST);
            list->CopyTextureRegion(&dest, 0, 0, 0, &from, nullptr);
            Move(list, to, D3D12_RESOURCE_STATE_COPY_DEST, state);
        });
    }
    ComPtr<ID3D12Resource> Texture(const Image& i, D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_COMMON, DXGI_FORMAT format = DXGI_FORMAT_R8G8B8A8_UNORM) {
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Width = static_cast<UINT64>(i.w);
        desc.Height = static_cast<UINT>(i.h);
        desc.DepthOrArraySize = desc.MipLevels = 1;
        desc.Format = format;
        desc.SampleDesc.Count = 1;
        desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        ComPtr<ID3D12Resource> t;
        Must(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, state, nullptr, IID_PPV_ARGS(&t)), "CreateCommittedResource (a texture)");
        Paint(t.Get(), i, state);
        return t;
    }
    Image Read(ID3D12Resource* t, D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_COMMON) {
        const D3D12_RESOURCE_DESC desc = t->GetDesc();
        Image i(static_cast<int>(desc.Width), static_cast<int>(desc.Height));
        const ComPtr<ID3D12Resource> back = Buffer(static_cast<UINT64>(Pitch(i.w)) * desc.Height, D3D12_HEAP_TYPE_READBACK);
        Run([&](ID3D12GraphicsCommandList* list) {
            const D3D12_TEXTURE_COPY_LOCATION from{t, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, {}}, to = Rows(back.Get(), i, desc.Format);
            Move(list, t, state, D3D12_RESOURCE_STATE_COPY_SOURCE);
            list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
            Move(list, t, D3D12_RESOURCE_STATE_COPY_SOURCE, state);
        });
        const char* at = nullptr;
        Must(back->Map(0, nullptr, reinterpret_cast<void**>(const_cast<char**>(&at))), "Map");
        for (int y = 0; y < i.h; ++y) std::memcpy(&i.px[static_cast<std::size_t>(y * i.w)], at + static_cast<std::size_t>(y) * Pitch(i.w), static_cast<std::size_t>(i.w) * 4);
        back->Unmap(0, nullptr);
        return i;
    }
    // What Direct3D has found wrong since the last call.
    int Complaints() {
        if (!complaints) return 0;
        int bad = 0;
        for (UINT64 n = 0; n < complaints->GetNumStoredMessages(); ++n) {
            SIZE_T size = 0;
            complaints->GetMessage(n, nullptr, &size);
            std::vector<char> bytes(size);
            auto* const m = reinterpret_cast<D3D12_MESSAGE*>(bytes.data());
            complaints->GetMessage(n, m, &size);
            // Asked by D3D11On12 itself of every texture it wraps that Direct3D 12 made.
            if (m->Severity > D3D12_MESSAGE_SEVERITY_ERROR || std::strstr(m->pDescription, "ReflectSharedProperties")) continue;
            std::printf("   Direct3D 12: %s\n", m->pDescription);
            ++bad;
        }
        complaints->ClearStoredMessages();
        return bad;
    }
};

}  // namespace uht::test
