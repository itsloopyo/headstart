// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <d3d11on12.h>
#include <d3d12.h>
#include <wrl/client.h>

#include <initializer_list>
#include <stdexcept>
#include <string>

namespace uht::stereo {

// Direct3D 11 on a Direct3D 12 game's own device and queue (D3D11On12), and textures that both sides see. What the
// game owns is only ever copied from and to, by command lists of ours: Direct3D 11 would hold on to a back buffer,
// and the game could not resize its swap chain. One thread's, but for Records.
class Bridge12 {
public:
    template <class T>
    using Com = Microsoft::WRL::ComPtr<T>;
    // A texture of ours that both sides see, in the COMMON state between them.
    struct Shared {
        Com<ID3D12Resource> texture;
        Com<ID3D11Texture2D> wrapped;
        D3D12_RESOURCE_DESC desc{};
    };
    // One submission's allocator, and what the GPU still reads until it is done.
    struct Submission {
        Com<ID3D12CommandAllocator> allocator;
        Com<ID3D12Resource> holds[4];
        UINT64 done = 0;
    };

    // What is thrown (std::runtime_error) starts with `who`.
    explicit Bridge12(const char* who) : who_(who) {}
    ~Bridge12();
    Bridge12(const Bridge12&) = delete;
    Bridge12& operator=(const Bridge12&) = delete;

    bool Is(ID3D12Device* device, ID3D12CommandQueue* queue) const { return device_.Get() == device && queue_.Get() == queue; }
    bool Made() const { return device_ != nullptr; }
    // For the queue the swap chain presents on.
    void Make(ID3D12Device* device, ID3D12CommandQueue* queue);
    // Waits for the GPU to come to the end of what it was handed and lets go of everything, `shared` with it. Where
    // it does not come there, all of it is left to the process.
    void LetGo(std::initializer_list<Shared*> shared);

    ID3D11Device* Device11() const { return d3d11_.Get(); }
    ID3D11DeviceContext* Context11() const { return context_.Get(); }
    ID3D11On12Device* On12() const { return on12_.Get(); }
    ID3D12CommandQueue* Queue() const { return queue_.Get(); }

    static bool Fits(const Shared& s, ID3D12Resource* other);
    // Makes `s` a texture to copy `from` into, of its size and format. One that is `read` is for Direct3D 11's
    // shaders, which may take its stored values for what they like.
    void Match(Shared& s, ID3D12Resource* from, bool read = false);

    // The next submission, with its command list open.
    Submission& Open();
    void Copy(ID3D12Resource* from, D3D12_RESOURCE_STATES fromState, ID3D12Resource* to, D3D12_RESOURCE_STATES toState);
    void Fill(ID3D12Resource* r, D3D12_RESOURCE_STATES state, const float (&colour)[4]);
    void Submit(Submission& s, ID3D12CommandQueue* on);
    // What `on` is handed from here on waits for all that the queue used last was handed.
    void Follow(ID3D12CommandQueue* on);

    // While one lives, the thread it is on records command lists of ours.
    class Recording {
    public:
        Recording();
        ~Recording();
        Recording(const Recording&) = delete;
        Recording& operator=(const Recording&) = delete;
    };
    // Any thread: whether what it is recording is ours. A list cannot be told by its address, which another
    // layer over Direct3D (Streamline, the debug layer) may have wrapped.
    static bool Records();

private:
    void Check(HRESULT hr, const char* what) const;
    [[noreturn]] void StoodStill() const;
    HRESULT TryFollow(ID3D12CommandQueue* on);
    bool Reached(UINT64 value);

    const std::string who_;
    Com<ID3D12Device> device_;
    Com<ID3D12CommandQueue> queue_;
    Com<ID3D11Device> d3d11_;
    Com<ID3D11DeviceContext> context_;
    Com<ID3D11On12Device> on12_;
    Com<ID3D12GraphicsCommandList> list_;
    Com<ID3D12DescriptorHeap> targets_;  // one, written anew for each clear
    Com<ID3D12Fence> fence_;
    HANDLE passed_ = nullptr;
    UINT64 signalled_ = 0;
    Com<ID3D12CommandQueue> last_;  // the queue that comes to signalled_
    bool stuck_ = false;  // the GPU was waited for in vain
    // Five to a frame at most, so three frames may be on their way.
    static constexpr int kSubmissions = 15;
    Submission submissions_[kSubmissions];
    int next_ = 0;
};

// A texture in the COMMON state. Throws std::runtime_error naming `what` when Direct3D refuses it.
Microsoft::WRL::ComPtr<ID3D12Resource> MakeTexture12(ID3D12Device* device, UINT64 width, UINT height, DXGI_FORMAT format, D3D12_RESOURCE_FLAGS flags,
                                                     const char* what);

}  // namespace uht::stereo
