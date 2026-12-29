// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "eye_pictures.h"

#include <algorithm>
#include <regex>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <cameraunlock/logging/file_log.h>

#include "stereo/stereo_d3d12.h"

namespace uht::saber::gs::eyes {
namespace {

constexpr int kKeptPresents = 8;
constexpr std::size_t kCloudPictures = 4;
// Each takes as much memory as the game's own.
constexpr std::size_t kMostAdded = 4;
std::vector<std::pair<int, int>> g_added;  // their sizes

using RowsFn = void(__fastcall*)(std::uint8_t* pictures, int width, int height);
using TransitionFn = void(__fastcall*)(std::uint8_t* picture, void* context, unsigned state, int, int, int, bool, bool);
using GivePictureFn = void(__fastcall*)(std::uint8_t* pictures, void* picture);
using CommandsFn = std::uint8_t*(__fastcall*)(void* context, int queue);

// What Commands answers: a list for each of two uses, which of them it is, and whether something was recorded.
constexpr unsigned kList = 0x20, kOtherList = 0x28, kUse = 0x8, kRecorded = 0xc;

void Check(HRESULT hr, const char* what) {
    if (FAILED(hr)) throw std::runtime_error(std::string(what) + " failed (" + std::to_string(static_cast<unsigned long>(hr)) + ")");
}

}  // namespace

std::string NameForEye(std::string_view name, int eye) {
    static const std::regex kOfASize(R"(.* \d+x\d+ \d+( NoUAV)?)");
    std::string own(name);
    if (std::regex_match(own, kOfASize)) own += eye == 0 ? " left" : " right";
    return own;
}

int FindRow(const EyesCode& code, std::uintptr_t base, int width, int height, int which) {
    const auto* const pictures = Read<std::uint8_t*>(reinterpret_cast<const void*>(base + code.pictures));
    const auto* row = Read<std::uint8_t*>(pictures, code.rows);
    for (int k = 1, seen = 0; k < Read<int>(pictures, code.rowCount); ++k) {
        row += code.rowSize;
        if (Read<int>(row) == width && Read<int>(row, 4) == height && seen++ == which) return k;
    }
    return -1;
}

int RowFor(const EyesCode& code, std::uintptr_t base, int width, int height, int which) {
    auto* const pictures = Read<std::uint8_t*>(reinterpret_cast<const void*>(base + code.pictures));
    const auto row = [&](int k) { return Read<std::uint8_t*>(pictures, code.rows) + static_cast<std::size_t>(k) * code.rowSize; };
    const auto is = [&](int k) { return Read<int>(row(k)) == width && Read<int>(row(k), 4) == height; };
    const auto count = [&] { return Read<int>(pictures, code.rowCount); };
    for (;;) {
        if (const int k = FindRow(code, base, width, height, which); k > 0) return k;
        if (g_added.size() == kMostAdded) throw std::runtime_error("the eyes would need more sets of pictures than there is to be memory for");
        // The engine adds none for a size that it has.
        std::vector<int> hidden;
        for (int k = 0; k < count(); ++k)
            if (is(k)) hidden.push_back(k), Write(row(k), 0, -1);
        const int had = count();
        reinterpret_cast<RowsFn>(base + code.addRow)(pictures, width, height);
        for (const int k : hidden) Write(row(k), 0, width);
        if (count() != had + 1) throw std::runtime_error("the engine made no pictures for the other eye");
        g_added.emplace_back(width, height);
        cameraunlock::logging::Line("3d: a set of %d x %d pictures was added for an eye, and the game has %d now", width, height, count());
    }
}

void DropRows(const EyesCode& code, std::uintptr_t base, int width, int height) {
    auto* const pictures = Read<std::uint8_t*>(reinterpret_cast<const void*>(base + code.pictures));
    const auto row = [&](int k) { return Read<std::uint8_t*>(pictures, code.rows) + static_cast<std::size_t>(k) * code.rowSize; };
    const auto count = [&] { return Read<int>(pictures, code.rowCount); };
    std::vector<std::pair<int, int>> stay;
    for (const auto& [w, h] : g_added) {
        if (w == width && h == height) {
            stay.emplace_back(w, h);
            continue;
        }
        int k = count() - 1;
        while (k > 0 && !(Read<int>(row(k)) == w && Read<int>(row(k), 4) == h)) --k;
        if (k <= 0) continue;
        // It takes the first of a size, which is to be this one.
        constexpr int kNone = -1000;
        Write(row(k), 0, kNone);
        const int had = count();
        reinterpret_cast<RowsFn>(base + code.removeRow)(pictures, kNone, h);
        if (count() != had - 1) {
            Write(row(k), 0, w);
            throw std::runtime_error("the engine did not take an eye's pictures away");
        }
        cameraunlock::logging::Line("3d: a set of %d x %d pictures was taken away, and the game has %d now", w, h, count());
    }
    g_added = std::move(stay);
}

void SwapRows(const EyesCode& code, std::uintptr_t base, int row) {
    std::uint8_t* const games = Read<std::uint8_t*>(Read<std::uint8_t*>(reinterpret_cast<const void*>(base + code.pictures)), code.rows);
    std::swap_ranges(games, games + code.rowSize, games + static_cast<std::size_t>(row) * code.rowSize);
}

bool RowsGone(const EyesCode& code, std::uintptr_t base) {
    for (const auto& [w, h] : g_added) {
        const auto alike = static_cast<int>(std::count(g_added.begin(), g_added.end(), std::pair(w, h)));
        if (FindRow(code, base, w, h, alike - 1) > 0) continue;
        g_added.clear();
        return true;
    }
    return false;
}

void Kept::SwapClouds() { std::swap_ranges(clouds_.begin(), clouds_.end(), reinterpret_cast<std::uint8_t*>(base_ + code_.clouds + code_.cloudsFrom)); }

// While an eye is drawn, view_ has what the game's own view is to find again.
void Kept::Before(std::uint8_t* renderer) {
    SwapClouds();
    std::swap_ranges(view_.begin(), view_.end(), reinterpret_cast<void**>(renderer + code_.last));
}

void Kept::After(std::uint8_t* renderer) {
    SwapClouds();
    std::swap_ranges(view_.begin(), view_.end(), reinterpret_cast<void**>(renderer + code_.next));
    std::vector<void*> kept = view_;
    for (std::size_t k = 0; k < kCloudPictures; ++k) kept.push_back(Read<void*>(clouds_.data(), sizeof(void*) * k));
    held_ = Taken(kept);
}

std::vector<void*> Kept::Taken(const std::vector<void*>& of) const {
    std::vector<void*> taken;
    if (std::all_of(of.begin(), of.end(), [](void* picture) { return !picture; })) return taken;
    const auto* const pictures = Read<std::uint8_t*>(reinterpret_cast<const void*>(base_ + code_.pictures));
    const std::uint8_t* entry = Read<std::uint8_t*>(pictures, code_.table);
    for (int k = Read<int>(pictures, code_.table + sizeof(void*)); k-- > 0; entry += code_.entrySize) {
        if (!Read<bool>(entry)) continue;
        for (std::size_t at = code_.held; at + sizeof(void*) <= code_.entrySize; at += sizeof(void*)) {
            void* const picture = Read<void*>(entry, at);
            if (picture && std::find(of.begin(), of.end(), picture) != of.end() && std::find(taken.begin(), taken.end(), picture) == taken.end()) taken.push_back(picture);
        }
    }
    return taken;
}

void Kept::LetGo(int row) {
    if (row >= 0) {
        auto* const pictures = Read<std::uint8_t*>(reinterpret_cast<const void*>(base_ + code_.pictures));
        const auto give = [&](void* picture) {
            if (!Taken({picture}).empty()) reinterpret_cast<GivePictureFn>(base_ + code_.givePicture)(pictures, picture);
        };
        const int was = Read<int>(pictures, code_.row);
        Write(pictures, code_.row, row);
        for (std::size_t k = 0; k < kCloudPictures; ++k) give(Read<void*>(clouds_.data(), sizeof(void*) * k));
        for (void* const picture : view_) give(picture);
        Write(pictures, code_.row, was);
    }
    std::fill(clouds_.begin(), clouds_.end(), std::uint8_t{0});
    std::fill(view_.begin(), view_.end(), nullptr);
    held_.clear();
}

std::uint8_t* EyePictures::BackBuffer() const {
    auto* const device = Read<std::uint8_t*>(reinterpret_cast<const void*>(base_ + code_.device));
    return Read<std::uint8_t*>(device, code_.backBuffers + sizeof(void*) * static_cast<std::size_t>(Read<int>(device, code_.backBuffer)));
}

ID3D12GraphicsCommandList* EyePictures::Record(std::uint8_t* picture, D3D12_RESOURCE_STATES state) const {
    auto* const context = Read<std::uint8_t*>(reinterpret_cast<const void*>(base_ + code_.context));
    const int depth = Read<int>(context, code_.queueDepth);
    const int queue = depth > 0 ? Read<int>(Read<std::uint8_t*>(context, code_.queues), sizeof(int) * static_cast<std::size_t>(depth - 1)) : -1;
    if (queue != 0) throw std::runtime_error("the engine does not finish its picture on its main queue");
    reinterpret_cast<TransitionFn>(base_ + code_.transition)(picture, context, static_cast<unsigned>(state), -1, -1, -1, true, true);
    const auto commands = [&](void* of) {
        std::uint8_t* const held = reinterpret_cast<CommandsFn>(base_ + code_.commands)(of, queue);
        auto* const list = Read<ID3D12GraphicsCommandList*>(held, Read<int>(held, kUse) == 2 ? kOtherList : kList);
        Write(held, kRecorded, 2);
        return list;
    };
    std::uint8_t* const pending = context + code_.barriers;
    if (const int count = Read<int>(pending, sizeof(void*))) {
        commands(Read<void*>(context, code_.barrierContext))->ResourceBarrier(static_cast<UINT>(count), Read<const D3D12_RESOURCE_BARRIER*>(pending));
        Write(pending, sizeof(void*), 0);
    }
    return commands(context);
}

bool EyePictures::Take(std::uint8_t* picture, int eye) {
    ID3D12Resource* const from = Resource(picture);
    if (!from) throw std::runtime_error("the engine's picture has no resource");
    const D3D12_RESOURCE_DESC desc = from->GetDesc();
    if (desc.SampleDesc.Count != 1) throw std::runtime_error("the engine's picture is antialiased, which 3D cannot take apart");
    const std::lock_guard<std::mutex> hold(lock_);
    if (eye == 0) took_ = 0;
    if (!device_) Check(from->GetDevice(IID_PPV_ARGS(&device_)), "GetDevice");
    const D3D12_RESOURCE_DESC have = eyes_ ? eyes_->GetDesc() : D3D12_RESOURCE_DESC{};
    if (!eyes_ || have.Width != desc.Width * 2 || have.Height != desc.Height || have.Format != desc.Format) {
        if (eye != 0) return false;
        if (eyes_) spent_.emplace_back(std::exchange(eyes_, nullptr), presents_ + kKeptPresents);
        // Render targets, as they are cleared once the headset has them.
        eyes_ = stereo::MakeTexture12(device_.Get(), desc.Width * 2, desc.Height, desc.Format,
                                      D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS | D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, "CreateCommittedResource (the eyes)");
    }
    ID3D12GraphicsCommandList* const list = Record(picture, D3D12_RESOURCE_STATE_COPY_SOURCE);
    const auto turn = [&](D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) {
        D3D12_RESOURCE_BARRIER b{};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition = {eyes_.Get(), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, before, after};
        list->ResourceBarrier(1, &b);
    };
    turn(D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST);
    D3D12_TEXTURE_COPY_LOCATION to{}, source{};
    to.pResource = eyes_.Get(), source.pResource = from;
    to.Type = source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    list->CopyTextureRegion(&to, eye == 0 ? 0 : static_cast<UINT>(desc.Width), 0, 0, &source, nullptr);
    turn(D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COMMON);
    took_ |= 1 << eye;
    return took_ == 3;
}

void EyePictures::Wipe() {
    std::uint8_t* const screen = BackBuffer();
    const std::lock_guard<std::mutex> hold(lock_);
    if (!targets_) {
        const D3D12_DESCRIPTOR_HEAP_DESC desc{D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
        Check(device_->CreateDescriptorHeap(&desc, IID_PPV_ARGS(&targets_)), "CreateDescriptorHeap");
    }
    const D3D12_CPU_DESCRIPTOR_HANDLE target = targets_->GetCPUDescriptorHandleForHeapStart();
    device_->CreateRenderTargetView(Resource(screen), nullptr, target);
    constexpr float kNothing[4] = {};
    Record(screen, D3D12_RESOURCE_STATE_RENDER_TARGET)->ClearRenderTargetView(target, kNothing, 0, nullptr);
}

void EyePictures::LetGo() {
    const std::lock_guard<std::mutex> hold(lock_);
    if (eyes_) spent_.emplace_back(std::exchange(eyes_, nullptr), presents_ + kKeptPresents);
}

Microsoft::WRL::ComPtr<ID3D12Resource> EyePictures::Presenting() {
    const std::lock_guard<std::mutex> hold(lock_);
    ++presents_;
    while (!spent_.empty() && spent_.front().second <= presents_) spent_.pop_front();
    return eyes_;
}

}  // namespace uht::saber::gs::eyes
