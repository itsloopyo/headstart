// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "combine/dev_shot_file.h"

#include <Windows.h>

#include <cstdio>
#include <vector>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/os/module_paths.h>

namespace uht::saber::combine::dev {

namespace log = cameraunlock::logging;

void ShotRequests::Start() { dir_ = cameraunlock::os::SelfModuleDirectory(); }

bool ShotRequests::Asked() const { return GetFileAttributesW((dir_ + L"\\Shot.txt").c_str()) != INVALID_FILE_ATTRIBUTES; }

std::optional<std::wstring> ShotRequests::Poll() {
    if (++frames_ % 10 != 0) return std::nullopt;
    FILE* f = _wfopen((dir_ + L"\\Shot.txt").c_str(), L"r");
    if (!f) return std::nullopt;
    long shot = -1;
    const bool read = std::fscanf(f, "%ld", &shot) == 1;
    std::fclose(f);
    if (!read) return std::nullopt;
    if (seen_ < 0) {
        seen_ = shot;
        return std::nullopt;
    }
    if (shot == seen_) return std::nullopt;
    seen_ = shot;
    return dir_ + L"\\Shot-" + std::to_wstring(shot) + L".bmp";
}

bool WriteBmp(const std::wstring& path, const std::uint8_t* pixels, unsigned pitch, unsigned width, unsigned height,
              bool bgr) {
    const unsigned row = (width * 3 + 3) & ~3u;
    std::vector<std::uint8_t> rows(static_cast<std::size_t>(row) * height);
    for (unsigned y = 0; y < height; ++y) {
        const std::uint8_t* s = pixels + static_cast<std::size_t>(y) * pitch;
        std::uint8_t* d = rows.data() + static_cast<std::size_t>(height - 1 - y) * row;
        for (unsigned x = 0; x < width; ++x) {
            d[x * 3 + 0] = s[x * 4 + (bgr ? 0 : 2)];
            d[x * 3 + 1] = s[x * 4 + 1];
            d[x * 3 + 2] = s[x * 4 + (bgr ? 2 : 0)];
        }
    }
    BITMAPFILEHEADER fh{};
    BITMAPINFOHEADER ih{};
    ih.biSize = sizeof ih;
    ih.biWidth = static_cast<LONG>(width);
    ih.biHeight = static_cast<LONG>(height);
    ih.biPlanes = 1;
    ih.biBitCount = 24;
    fh.bfType = 0x4D42;
    fh.bfOffBits = sizeof fh + sizeof ih;
    fh.bfSize = static_cast<DWORD>(fh.bfOffBits + rows.size());
    FILE* f = _wfopen(path.c_str(), L"wb");
    if (!f) {
        log::Line("dev: could not write %ls", path.c_str());
        return false;
    }
    std::fwrite(&fh, sizeof fh, 1, f);
    std::fwrite(&ih, sizeof ih, 1, f);
    std::fwrite(rows.data(), 1, rows.size(), f);
    std::fclose(f);
    return true;
}

bool HookPresent(void* target, void* detour, void** original) {
    auto& hooks = cameraunlock::hooks::HookManager::Instance();
    auto status = hooks.CreateHook(target, detour, original);
    if (status == cameraunlock::hooks::HookStatus::Ok) status = hooks.EnableHook(target);
    if (status != cameraunlock::hooks::HookStatus::Ok) {
        log::Line("dev: could not hook Present: %s", cameraunlock::hooks::HookStatusToString(status));
        return false;
    }
    log::Line("dev: Shot.txt beside the DLL saves the back buffer");
    return true;
}

}  // namespace uht::saber::combine::dev
