// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "stereo_share.h"

#include <atomic>
#include <cstring>
#include <stdexcept>
#include <string>

namespace uht::stereo {

PictureShare::PictureShare() {
    const std::wstring name = L"Local\\HeadStart.Stereo." + std::to_wstring(GetCurrentProcessId());
    mapping_ = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(SharedPicture), name.c_str());
    if (mapping_) to_ = static_cast<SharedPicture*>(MapViewOfFile(mapping_, FILE_MAP_WRITE, 0, 0, sizeof(SharedPicture)));
    if (!to_) {
        const DWORD error = GetLastError();
        if (mapping_) CloseHandle(mapping_);
        throw std::runtime_error("3D: the picture could not be shared with HeadStart, Win32 error " + std::to_string(error));
    }
    to_->version = SharedPicture::kVersion;
    std::atomic_ref<std::uint32_t>(to_->magic).store(SharedPicture::kMagic, std::memory_order_release);
}

PictureShare::~PictureShare() {
    None();
    UnmapViewOfFile(to_);
    CloseHandle(mapping_);
}

void PictureShare::Shown(HANDLE handle, std::uint32_t width, std::uint32_t height) {
    Write(SharedPicture::kVersion, reinterpret_cast<std::uintptr_t>(handle), width, height, to_->frames + 1, {});
}

void PictureShare::Shown(HANDLE handle, std::uint32_t width, std::uint32_t height, const Inside& inside) {
    Write(SharedPicture::kInsideVersion, reinterpret_cast<std::uintptr_t>(handle), width, height, to_->frames + 1, inside);
    std::atomic_thread_fence(std::memory_order_seq_cst);
}

void PictureShare::None() {
    if (to_->handle) Write(SharedPicture::kVersion, 0, 0, 0, to_->frames, {});
}

void PictureShare::Write(std::uint32_t version, std::uint64_t handle, std::uint32_t width, std::uint32_t height, std::uint64_t frames,
                         const Inside& inside) {
    std::atomic_ref<std::uint32_t> sequence(to_->sequence);
    sequence.fetch_add(1, std::memory_order_acq_rel);
    std::atomic_thread_fence(std::memory_order_release);
    to_->version = version;
    to_->handle = handle;
    to_->width = width;
    to_->height = height;
    to_->frames = frames;
    to_->id = inside.id;
    std::memcpy(to_->fov, inside.fov, sizeof to_->fov);
    to_->hud = reinterpret_cast<std::uintptr_t>(inside.hud);
    to_->hudWidth = inside.hudWidth;
    to_->hudHeight = inside.hudHeight;
    sequence.fetch_add(1, std::memory_order_release);
}

}  // namespace uht::stereo
