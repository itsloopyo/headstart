// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "vk_bridge.h"

#include <d3d11_4.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <utility>

#include <cameraunlock/logging/file_log.h>

namespace uht::stereo {
namespace {

using Microsoft::WRL::ComPtr;

// One being read, one on its way and one being drawn into.
constexpr std::size_t kFrames = 4;

std::string Hex(HRESULT hr) {
    char text[16];
    std::snprintf(text, sizeof text, "0x%08lx", static_cast<unsigned long>(hr));
    return text;
}

void Direct3D(HRESULT hr, const char* what) {
    if (FAILED(hr)) throw std::runtime_error(std::string("Direct3D's ") + what + " failed (" + Hex(hr) + ")");
}

void Vulkan(vk::Result r, const char* what) {
    if (r != vk::kSuccess) throw std::runtime_error(std::string("Vulkan's ") + what + " failed (" + std::to_string(r) + ")");
}

struct Win32Handle {
    HANDLE handle = nullptr;
    Win32Handle() = default;
    ~Win32Handle() {
        if (handle) CloseHandle(handle);
    }
    Win32Handle(const Win32Handle&) = delete;
    Win32Handle& operator=(const Win32Handle&) = delete;
};

}  // namespace

struct BridgeVk::Parts {
    // A texture of ours that both sides have.
    struct Shared {
        ComPtr<ID3D11Texture2D> texture;
        vk::Object image = 0, memory = 0;
        int width = 0, height = 0;
    };
    struct Fence {
        ComPtr<ID3D11Fence> d3d;
        vk::Object semaphore = 0;
        std::uint64_t last = 0;
    };
    struct Frame {
        Shared eyes, screen, packed, glass;
        bool hasGlass = false;
        vk::Handle take = nullptr, back = nullptr;
        // Both have to be reached before any of it is used again.
        std::uint64_t made = 0, read = 0;
    };

    VkGame game;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11Device5> device5;
    ComPtr<ID3D11DeviceContext4> context4;
    vk::Object pool = 0;
    // Vulkan says with the first that a picture is there, and Direct3D with the second that it is done with it.
    Fence made, read;
    std::array<Frame, kFrames> frames;
    std::size_t at = 0;

    // Lets the game's queue go where Direct3D never comes to what it waits for.
    std::thread guard;
    std::mutex lock;
    std::condition_variable told;
    // The game's queue waits for `value`, which Direct3D gives once the game has come to `after`. `until` is
    // set when the game has.
    struct Wait {
        std::uint64_t value, after;
        std::optional<std::chrono::steady_clock::time_point> until;
    };
    std::deque<Wait> waits;
    bool over = false;
    std::atomic<bool> letGo{false};

    vk::Result(APIENTRY* createImage)(vk::Handle, const vk::ImageCreateInfo*, const void*, vk::Object*);
    void(APIENTRY* destroyImage)(vk::Handle, vk::Object, const void*);
    void(APIENTRY* imageNeeds)(vk::Handle, vk::Object, vk::MemoryRequirements*);
    vk::Result(APIENTRY* allocate)(vk::Handle, const vk::MemoryAllocateInfo*, const void*, vk::Object*);
    void(APIENTRY* freeMemory)(vk::Handle, vk::Object, const void*);
    vk::Result(APIENTRY* bindImage)(vk::Handle, vk::Object, vk::Object, std::uint64_t);
    vk::Result(APIENTRY* createSemaphore)(vk::Handle, const vk::SemaphoreCreateInfo*, const void*, vk::Object*);
    void(APIENTRY* destroySemaphore)(vk::Handle, vk::Object, const void*);
    vk::Result(APIENTRY* reached)(vk::Handle, vk::Object, std::uint64_t*);
    vk::Result(APIENTRY* waitFor)(vk::Handle, const vk::SemaphoreWaitInfo*, std::uint64_t);
    vk::Result(APIENTRY* signal)(vk::Handle, const vk::SemaphoreSignalInfo*);
    vk::Result(APIENTRY* createPool)(vk::Handle, const vk::CommandPoolCreateInfo*, const void*, vk::Object*);
    void(APIENTRY* destroyPool)(vk::Handle, vk::Object, const void*);
    vk::Result(APIENTRY* allocateCommands)(vk::Handle, const vk::CommandBufferAllocateInfo*, vk::Handle*);
    vk::Result(APIENTRY* begin)(vk::Handle, const vk::CommandBufferBeginInfo*);
    vk::Result(APIENTRY* end)(vk::Handle);
    void(APIENTRY* barrier)(vk::Handle, vk::Flags, vk::Flags, vk::Flags, std::uint32_t, const void*, std::uint32_t, const void*, std::uint32_t, const vk::ImageMemoryBarrier*);
    void(APIENTRY* blitImage)(vk::Handle, vk::Object, std::int32_t, vk::Object, std::int32_t, std::uint32_t, const vk::ImageBlit*, std::int32_t);
    vk::Result(APIENTRY* handleTypes)(vk::Handle, vk::Flags, HANDLE, vk::MemoryWin32HandleProperties*);
    vk::Result(APIENTRY* importSemaphore)(vk::Handle, const vk::ImportSemaphoreWin32HandleInfo*);

    template <class F>
    void OfInstance(F& f, const char* name) const {
        f = reinterpret_cast<F>(game.find(game.instance, name));
        if (!f) throw std::runtime_error(std::string("the game's Vulkan has no ") + name);
    }

    explicit Parts(const VkGame& g) : game(g) {}

    // Apart from the constructor, so that what was made before something failed is let go of.
    void Open() {
        FindFunctions();
        MakeDevice();
        MakeFence(made);
        MakeFence(read);
        vk::CommandPoolCreateInfo ask;
        ask.family = game.family;
        Vulkan(createPool(game.device, &ask, nullptr, &pool), "vkCreateCommandPool");
        for (Frame& f : frames)
            for (vk::Handle* commands : {&f.take, &f.back}) {
                vk::CommandBufferAllocateInfo want;
                want.pool = pool;
                Vulkan(allocateCommands(game.device, &want, commands), "vkAllocateCommandBuffers");
            }
        guard = std::thread([this] { Guard(); });
    }

    ~Parts() {
        if (guard.joinable()) {
            {
                const std::lock_guard<std::mutex> hold(lock);
                over = true;
            }
            told.notify_one();
            guard.join();
            // A wait that nobody watches any more must not be left to the game.
            for (const auto& wait : waits)
                if (!Within(read, wait.value)) LetGo(wait.value);
        }
        if (made.semaphore && read.semaphore) {
            context->Flush();
            for (const Frame& f : frames)
                if (!Within(made, f.made) || !Within(read, f.read)) {
                    cameraunlock::logging::Line("vulkan: the graphics card did not finish with the shared pictures; they stay until the game ends");
                    return;
                }
        }
        for (Frame& f : frames)
            for (Shared* s : {&f.eyes, &f.screen, &f.packed, &f.glass}) Free(*s);
        if (pool) destroyPool(game.device, pool, nullptr);
        for (Fence* f : {&made, &read})
            if (f->semaphore) destroySemaphore(game.device, f->semaphore, nullptr);
    }

    bool Within(const Fence& fence, std::uint64_t value) const {
        vk::SemaphoreWaitInfo wait;
        wait.semaphores = &fence.semaphore;
        wait.values = &value;
        return waitFor(game.device, &wait, static_cast<std::uint64_t>(kMostMs) * 1000000) == vk::kSuccess;
    }

    void FindFunctions() {
        vk::Proc(APIENTRY* ofDevice)(vk::Handle, const char*);
        OfInstance(ofDevice, "vkGetDeviceProcAddr");
        const auto find = [&](auto& f, const char* name) {
            f = reinterpret_cast<std::remove_reference_t<decltype(f)>>(ofDevice(game.device, name));
            if (!f) throw std::runtime_error(std::string("the game's Vulkan device has no ") + name);
        };
        find(createImage, "vkCreateImage");
        find(destroyImage, "vkDestroyImage");
        find(imageNeeds, "vkGetImageMemoryRequirements");
        find(allocate, "vkAllocateMemory");
        find(freeMemory, "vkFreeMemory");
        find(bindImage, "vkBindImageMemory");
        find(createSemaphore, "vkCreateSemaphore");
        find(destroySemaphore, "vkDestroySemaphore");
        find(reached, "vkGetSemaphoreCounterValue");
        find(waitFor, "vkWaitSemaphores");
        find(signal, "vkSignalSemaphore");
        find(createPool, "vkCreateCommandPool");
        find(destroyPool, "vkDestroyCommandPool");
        find(allocateCommands, "vkAllocateCommandBuffers");
        find(begin, "vkBeginCommandBuffer");
        find(end, "vkEndCommandBuffer");
        find(barrier, "vkCmdPipelineBarrier");
        find(blitImage, "vkCmdBlitImage");
        find(handleTypes, "vkGetMemoryWin32HandlePropertiesKHR");
        find(importSemaphore, "vkImportSemaphoreWin32HandleKHR");
    }

    void MakeDevice() {
        void(APIENTRY* properties)(vk::Handle, vk::PhysicalDeviceProperties2*);
        OfInstance(properties, "vkGetPhysicalDeviceProperties2");
        void(APIENTRY* semaphores)(vk::Handle, const vk::PhysicalDeviceExternalSemaphoreInfo*, vk::ExternalSemaphoreProperties*);
        OfInstance(semaphores, "vkGetPhysicalDeviceExternalSemaphoreProperties");
        vk::SemaphoreTypeCreateInfo timeline;
        vk::PhysicalDeviceExternalSemaphoreInfo fence;
        fence.h.next = &timeline;
        vk::ExternalSemaphoreProperties can;
        semaphores(game.card, &fence, &can);
        if (!(can.features & vk::kFenceImportable)) throw std::runtime_error("this graphics driver's Vulkan cannot open a fence of Direct3D's");

        vk::PhysicalDeviceIdProperties id;
        vk::PhysicalDeviceProperties2 all;
        all.h.next = &id;
        properties(game.card, &all);
        if (!id.luidValid) throw std::runtime_error("this graphics driver's Vulkan does not say which graphics card it is on");
        LUID luid;
        std::memcpy(&luid, id.luid, sizeof luid);

        ComPtr<IDXGIFactory1> factory;
        Direct3D(CreateDXGIFactory1(IID_PPV_ARGS(&factory)), "CreateDXGIFactory1");
        ComPtr<IDXGIAdapter1> card;
        for (UINT i = 0;; ++i) {
            if (factory->EnumAdapters1(i, card.ReleaseAndGetAddressOf()) != S_OK) throw std::runtime_error("the graphics card the game draws on is not one Direct3D has");
            DXGI_ADAPTER_DESC1 desc;
            if (SUCCEEDED(card->GetDesc1(&desc)) && std::memcmp(&desc.AdapterLuid, &luid, sizeof luid) == 0) break;
        }
        Direct3D(D3D11CreateDevice(card.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context),
                 "D3D11CreateDevice");
        if (FAILED(device.As(&device5)) || FAILED(context.As(&context4))) throw std::runtime_error("this Windows' Direct3D 11 has no fences");
    }

    void MakeFence(Fence& fence) {
        Direct3D(device5->CreateFence(0, D3D11_FENCE_FLAG_SHARED, IID_PPV_ARGS(&fence.d3d)), "CreateFence");
        Win32Handle shared;
        Direct3D(fence.d3d->CreateSharedHandle(nullptr, GENERIC_ALL, nullptr, &shared.handle), "CreateSharedHandle (a fence)");
        vk::SemaphoreTypeCreateInfo timeline;
        vk::SemaphoreCreateInfo ask;
        ask.h.next = &timeline;
        Vulkan(createSemaphore(game.device, &ask, nullptr, &fence.semaphore), "vkCreateSemaphore");
        vk::ImportSemaphoreWin32HandleInfo import;
        import.semaphore = fence.semaphore;
        import.handle = shared.handle;
        Vulkan(importSemaphore(game.device, &import), "vkImportSemaphoreWin32HandleKHR");
    }

    void Free(Shared& s) const {
        if (s.image) destroyImage(game.device, s.image, nullptr);
        if (s.memory) freeMemory(game.device, s.memory, nullptr);
        s = {};
    }

    void Fit(Shared& s, int width, int height) const {
        if (s.width == width && s.height == height) return;
        Free(s);
        try {
            Make(s, width, height);
        } catch (...) {
            Free(s);
            throw;
        }
    }

    void Make(Shared& s, int width, int height) const {
        CD3D11_TEXTURE2D_DESC desc(DXGI_FORMAT_R8G8B8A8_UNORM, static_cast<UINT>(width), static_cast<UINT>(height), 1, 1, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE);
        desc.MiscFlags = D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_SHARED_NTHANDLE;
        Direct3D(device->CreateTexture2D(&desc, nullptr, &s.texture), "CreateTexture2D (shared with Vulkan)");
        ComPtr<IDXGIResource1> resource;
        Direct3D(s.texture.As(&resource), "IDXGIResource1");
        Win32Handle shared;
        Direct3D(resource->CreateSharedHandle(nullptr, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE, nullptr, &shared.handle), "CreateSharedHandle (a texture)");

        const vk::ExternalMemoryImageCreateInfo external;
        vk::ImageCreateInfo ask;
        ask.h.next = &external;
        ask.extent = {static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height), 1};
        ask.usage = vk::kCopyFrom | vk::kCopyTo | vk::kSampled | vk::kColourTarget;
        Vulkan(createImage(game.device, &ask, nullptr, &s.image), "vkCreateImage");
        vk::MemoryRequirements needs{};
        imageNeeds(game.device, s.image, &needs);
        vk::MemoryWin32HandleProperties fits;
        Vulkan(handleTypes(game.device, vk::kD3D11Texture, shared.handle, &fits), "vkGetMemoryWin32HandlePropertiesKHR");
        const std::uint32_t types = needs.types & fits.types;
        unsigned long type = 0;
        if (!_BitScanForward(&type, types)) throw std::runtime_error("Vulkan has no memory for a picture of Direct3D's");
        vk::MemoryDedicatedAllocateInfo whole;
        whole.image = s.image;
        vk::ImportMemoryWin32HandleInfo import;
        import.h.next = &whole;
        import.handle = shared.handle;
        vk::MemoryAllocateInfo want;
        want.h.next = &import;
        want.size = needs.size;
        want.type = type;
        Vulkan(allocate(game.device, &want, nullptr, &s.memory), "vkAllocateMemory (a picture of Direct3D's)");
        Vulkan(bindImage(game.device, s.image, s.memory, 0), "vkBindImageMemory");
        s.width = width;
        s.height = height;
    }

    static void Good(const VkPicture& p, const char* which) {
        if (!p.image || p.width <= 0 || p.height <= 0) throw NoVkPicture(std::string(which) + " is no picture");
        if (p.format != vk::kRgba8) throw NoVkPicture(std::string(which) + " is in Vulkan's format " + std::to_string(p.format) + ", not in " + std::to_string(vk::kRgba8));
    }

    bool Free(const Frame& f) const { return made.d3d->GetCompletedValue() >= f.made && read.d3d->GetCompletedValue() >= f.read; }

    void Turn(vk::Handle commands, vk::Object image, vk::Flags from, vk::Flags to, std::int32_t was, std::uint32_t fromFamily, std::uint32_t toFamily) const {
        vk::ImageMemoryBarrier b;
        b.from = from;
        b.to = to;
        b.oldLayout = was;
        b.fromFamily = fromFamily;
        b.toFamily = toFamily;
        b.image = image;
        barrier(commands, vk::kAllCommands, vk::kAllCommands, 0, 0, nullptr, 0, nullptr, 1, &b);
    }

    void TurnOver(vk::Handle commands, vk::Object from, vk::Object to, int width, int height, int x) const {
        constexpr std::int32_t kEachPixel = 0;
        vk::ImageBlit part;
        part.fromAt[1] = {width, height, 1};
        part.toAt[0] = {x, height, 0};
        part.toAt[1] = {x + width, 0, 1};
        blitImage(commands, from, vk::kGeneral, to, vk::kGeneral, 1, &part, kEachPixel);
    }

    void Stretch(vk::Handle commands, const VkPicture& from, const VkWindow& window) const {
        constexpr std::int32_t kSmooth = 1;
        vk::ImageBlit part;
        part.fromAt[0] = {window.part[0], from.height - window.part[3], 0};
        part.fromAt[1] = {window.part[2], from.height - window.part[1], 1};
        part.toAt[1] = {window.to.width, window.to.height, 1};
        Settle(commands, from.image, true, false);
        Settle(commands, window.to.image, true, true);
        blitImage(commands, from.image, vk::kGeneral, window.to.image, vk::kGeneral, 1, &part, kSmooth);
        Settle(commands, window.to.image, false, true);
        Settle(commands, from.image, false, false);
    }

    // The game's pictures stay in their layout, so this is about the order alone.
    void Settle(vk::Handle commands, vk::Object image, bool before, bool written) const {
        const vk::Flags ours = written ? vk::kCopyWrites : vk::kCopyReads, theirs = vk::kReads | vk::kWrites;
        Turn(commands, image, before ? theirs : ours, before ? ours : theirs, vk::kGeneral, vk::kSameFamily, vk::kSameFamily);
    }

    void Begin(vk::Handle commands) const {
        const vk::CommandBufferBeginInfo once;
        Vulkan(begin(commands, &once), "vkBeginCommandBuffer");
    }

    // A device that is gone answers with the highest value there is, and has come to nothing.
    bool ReadTo(std::uint64_t value) const {
        const std::uint64_t completed = read.d3d->GetCompletedValue();
        return completed >= value && completed != UINT64_MAX;
    }

    void LetGo(std::uint64_t value) {
        if (ReadTo(value)) return;
        letGo = true;
        vk::SemaphoreSignalInfo go;
        go.semaphore = read.semaphore;
        go.value = value;
        signal(game.device, &go);
    }

    void Guard() {
        std::unique_lock<std::mutex> hold(lock);
        while (!over) {
            if (waits.empty()) {
                told.wait(hold);
                continue;
            }
            Wait& first = waits.front();
            const auto now = std::chrono::steady_clock::now();
            if (ReadTo(first.value)) {
                waits.pop_front();
                continue;
            }
            // The game's own drawing comes first, and Direct3D is not late as long as that is still going on.
            if (!first.until && made.d3d->GetCompletedValue() >= first.after) first.until = now + std::chrono::milliseconds(kMostMs);
            if (!first.until || now < *first.until) {
                told.wait_for(hold, std::chrono::milliseconds(20));
                continue;
            }
            const std::uint64_t value = first.value;
            waits.pop_front();
            LetGo(value);
        }
    }
};

BridgeVk::BridgeVk(const VkGame& game) : parts_(std::make_unique<Parts>(game)) { parts_->Open(); }
BridgeVk::~BridgeVk() = default;

bool BridgeVk::On(vk::Handle device) const { return parts_->game.device == device; }
ID3D11Device* BridgeVk::Device() const { return parts_->device.Get(); }
ID3D11DeviceContext* BridgeVk::Context() const { return parts_->context.Get(); }

std::optional<BridgeVk::Work> BridgeVk::Take(const VkPicture* eyes, const VkPicture& screen, const VkWindow* window, const VkPicture* glass) {
    Parts& p = *parts_;
    Parts::Good(screen, "the screen");
    if (eyes) {
        Parts::Good(eyes[0], "the left eye");
        Parts::Good(eyes[1], "the right eye");
        if (eyes[0].width != eyes[1].width || eyes[0].height != eyes[1].height) throw NoVkPicture("the eyes are not of one size");
        if (window) {
            Parts::Good(window->to, "the window");
            const auto& [left, top, right, bottom] = window->part;
            if (left < 0 || top < 0 || right <= left || bottom <= top || right > eyes[0].width || bottom > eyes[0].height)
                throw NoVkPicture("the window is to show what is not in the left eye");
        }
        if (glass) Parts::Good(*glass, "the glass");
    }
    const std::size_t next = (p.at + 1) % kFrames;
    Parts::Frame& f = p.frames[next];
    if (!p.Free(f)) return std::nullopt;
    p.at = next;
    if (eyes) p.Fit(f.eyes, eyes[0].width * 2, eyes[0].height);
    p.Fit(f.screen, screen.width, screen.height);
    f.hasGlass = eyes && glass;
    if (f.hasGlass) p.Fit(f.glass, glass->width, glass->height);

    p.Begin(f.take);
    const auto carry = [&](const VkPicture& from, const Parts::Shared& to, int x) {
        p.Settle(f.take, from.image, true, false);
        p.TurnOver(f.take, from.image, to.image, from.width, from.height, x);
        p.Settle(f.take, from.image, false, false);
    };
    const auto open = [&](const Parts::Shared& to) { p.Turn(f.take, to.image, 0, vk::kCopyWrites, vk::kUndefined, vk::kSameFamily, vk::kSameFamily); };
    const auto handOver = [&](const Parts::Shared& to) { p.Turn(f.take, to.image, vk::kCopyWrites, 0, vk::kGeneral, p.game.family, vk::kExternalFamily); };
    if (eyes) {
        open(f.eyes);
        carry(eyes[0], f.eyes, 0);
        // Both are written into one image.
        p.Turn(f.take, f.eyes.image, vk::kCopyWrites, vk::kCopyWrites, vk::kGeneral, vk::kSameFamily, vk::kSameFamily);
        carry(eyes[1], f.eyes, eyes[0].width);
        handOver(f.eyes);
        if (window) p.Stretch(f.take, eyes[0], *window);
        if (f.hasGlass) {
            open(f.glass);
            carry(*glass, f.glass, 0);
            handOver(f.glass);
        }
    }
    open(f.screen);
    carry(screen, f.screen, 0);
    handOver(f.screen);
    Vulkan(p.end(f.take), "vkEndCommandBuffer");
    return Work{f.take, 0, 0, p.made.semaphore, ++p.made.last};
}

void BridgeVk::Taken() {
    Parts& p = *parts_;
    p.frames[p.at].made = p.made.last;
    Direct3D(p.context4->Wait(p.made.d3d.Get(), p.made.last), "Wait");
}

ID3D11Texture2D* BridgeVk::Eyes() const { return parts_->frames[parts_->at].eyes.texture.Get(); }
ID3D11Texture2D* BridgeVk::Screen() const { return parts_->frames[parts_->at].screen.texture.Get(); }

ID3D11Texture2D* BridgeVk::Glass() const {
    const Parts::Frame& f = parts_->frames[parts_->at];
    return f.hasGlass ? f.glass.texture.Get() : nullptr;
}

ID3D11Texture2D* BridgeVk::Packed() {
    Parts& p = *parts_;
    Parts::Frame& f = p.frames[p.at];
    p.Fit(f.packed, f.screen.width, f.screen.height);
    return f.packed.texture.Get();
}

void BridgeVk::Done() {
    Parts& p = *parts_;
    p.frames[p.at].read = ++p.read.last;
    Direct3D(p.context4->Signal(p.read.d3d.Get(), p.read.last), "Signal");
    p.context->Flush();
}

BridgeVk::Work BridgeVk::Back(const VkPicture& to) {
    Parts& p = *parts_;
    Parts::Good(to, "the screen");
    Parts::Frame& f = p.frames[p.at];
    if (f.packed.width != to.width || f.packed.height != to.height) throw NoVkPicture("the screen changed its size within a frame");
    p.Begin(f.back);
    p.Turn(f.back, f.packed.image, 0, vk::kCopyReads, vk::kGeneral, vk::kExternalFamily, p.game.family);
    p.Settle(f.back, to.image, true, true);
    p.TurnOver(f.back, f.packed.image, to.image, to.width, to.height, 0);
    p.Settle(f.back, to.image, false, true);
    p.Turn(f.back, f.packed.image, 0, 0, vk::kGeneral, p.game.family, vk::kExternalFamily);
    Vulkan(p.end(f.back), "vkEndCommandBuffer");
    const std::uint64_t taken = std::exchange(f.made, ++p.made.last);
    {
        const std::lock_guard<std::mutex> hold(p.lock);
        p.waits.push_back({f.read, taken, std::nullopt});
    }
    p.told.notify_one();
    return {f.back, p.read.semaphore, f.read, p.made.semaphore, f.made};
}

void BridgeVk::Check() const {
    if (parts_->letGo) throw std::runtime_error("Direct3D took too long over a frame, and the game went on without it");
}

}  // namespace uht::stereo
