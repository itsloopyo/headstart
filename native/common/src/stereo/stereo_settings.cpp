// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "stereo_settings.h"

#include <charconv>
#include <stdexcept>
#include <string_view>

#include <cameraunlock/logging/file_log.h>

namespace uht::stereo {
namespace {

namespace log = ::cameraunlock::logging;

constexpr ULONGLONG kLookMs = 250;
constexpr wchar_t kFile[] = L"stereo.settings";

std::string_view Trimmed(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.remove_suffix(1);
    return s;
}

[[noreturn]] void Fail(int line, const std::string& what) {
    throw std::runtime_error("stereo.settings line " + std::to_string(line) + ": " + what);
}

bool Bool(int line, std::string_view v) {
    if (v == "true") return true;
    if (v == "false") return false;
    Fail(line, "'" + std::string(v) + "' is not true or false");
}

double Number(int line, std::string_view v, double min, double max) {
    double n = 0;
    const auto [end, error] = std::from_chars(v.data(), v.data() + v.size(), n);
    if (error != std::errc{} || end != v.data() + v.size()) Fail(line, "'" + std::string(v) + "' is not a number");
    if (!(n >= min && n <= max)) Fail(line, "'" + std::string(v) + "' is not from " + std::to_string(min) + " to " + std::to_string(max));
    return n;
}

void Take(Settings& s, int line, std::string_view key, std::string_view value) {
    if (key == "Enabled") s.enabled = Bool(line, value);
    else if (key == "Output") {
        const std::optional<Output> output = OutputNamed(value);
        if (!output) Fail(line, "'" + std::string(value) + "' is no 3D output");
        s.output = *output;
    } else if (key == "Headset") s.headset = Bool(line, value);
    else if (key == "Depth") s.depth = Number(line, value, kMinDepth, kMaxDepth);
    else if (key == "PopOut") s.popOut = Number(line, value, kMinPopOut, kMaxPopOut);
    else if (key == "HudDepth") s.hudDepth = Number(line, value, kMinHudDepth, kMaxHudDepth);
    else if (key == "SwapEyes") s.swapEyes = Bool(line, value);
    else Fail(line, "'" + std::string(key) + "' is no 3D setting");
}

}  // namespace

Settings Parse(const std::string& text) {
    Settings s;
    std::string_view rest = text;
    for (int line = 1; !rest.empty(); ++line) {
        const std::size_t end = rest.find('\n');
        const std::string_view row = Trimmed(rest.substr(0, end));
        rest = end == std::string_view::npos ? std::string_view{} : rest.substr(end + 1);
        if (row.empty() || row.front() == ';' || row == "[Stereo]") continue;
        const std::size_t equals = row.find('=');
        if (equals == std::string_view::npos) Fail(line, "'" + std::string(row) + "' is not key=value");
        Take(s, line, Trimmed(row.substr(0, equals)), Trimmed(row.substr(equals + 1)));
    }
    return s;
}

std::wstring SettingsFile(const paths::Place& place) {
    if (place.dataDir) return place.folder + (place.folder.back() == L'\\' ? L"" : L"\\") + kFile;
    return place.known.roaming + L"\\" + paths::kBundleId + L"\\games\\" + kFile;
}

SettingsWatch::Stamp SettingsWatch::Look() const {
    WIN32_FILE_ATTRIBUTE_DATA d{};
    if (!GetFileAttributesExW(file_.c_str(), GetFileExInfoStandard, &d)) return {};
    return {true, static_cast<unsigned long long>(d.ftLastWriteTime.dwHighDateTime) << 32 | d.ftLastWriteTime.dwLowDateTime,
            static_cast<unsigned long long>(d.nFileSizeHigh) << 32 | d.nFileSizeLow};
}

void SettingsWatch::Read() {
    // Shared for deletion, which the rename Headstart puts a new file in place with needs.
    HANDLE f = CreateFileW(file_.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) throw std::runtime_error("stereo.settings did not open, Win32 error " + std::to_string(GetLastError()));
    std::string text(4096, '\0');
    DWORD read = 0;
    const BOOL ok = ReadFile(f, text.data(), static_cast<DWORD>(text.size()), &read, nullptr);
    const DWORD error = GetLastError();
    CloseHandle(f);
    if (!ok) throw std::runtime_error("stereo.settings was not read, Win32 error " + std::to_string(error));
    if (read == text.size()) throw std::runtime_error("stereo.settings is longer than the 4 KB Headstart writes");
    text.resize(read);
    settings_ = Parse(text);
}

Settings SettingsWatch::Now() {
    const std::lock_guard<std::mutex> hold(lock_);
    const ULONGLONG now = GetTickCount64();
    if (seen_ && now - lookedAt_ < kLookMs) return settings_;
    lookedAt_ = now;
    const Stamp stamp = Look();
    if (seen_ == stamp) return settings_;
    const Settings before = settings_;
    try {
        if (stamp.present) Read();
        else settings_ = {};
        seen_ = stamp;
        said_.clear();
    } catch (const std::exception& e) {
        // Not marked seen, so a file caught while it was being replaced is read at the next look.
        if (said_ != e.what()) {
            said_ = e.what();
            log::Line("3d: %s; the 3D settings stay as they were", e.what());
        }
        if (!seen_) seen_ = Stamp{};
        return settings_;
    }
    if (!(settings_ == before)) {
        if (settings_.On())
            log::Line("3d: on, %s%s, depth %.1f%% of the width, pop-out %.2f, HUD %.1f%%%s", settings_.enabled ? OutputName(settings_.output) : "",
                      !settings_.headset ? "" : settings_.enabled ? " and a headset" : "for a headset", settings_.depth, settings_.popOut,
                      settings_.hudDepth, settings_.enabled && settings_.swapEyes ? ", eyes swapped" : "");
        else if (before.On()) log::Line("3d: off");
    }
    return settings_;
}

}  // namespace uht::stereo
