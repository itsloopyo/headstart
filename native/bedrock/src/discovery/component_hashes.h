// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

// EnTT's hashes of the component type names: FNV-1a of the name, which is how
// EnTT derives them, so they are properties of the classes rather than of the
// build.
namespace uht::bedrock::discovery {

constexpr std::uint32_t kActorRotationComponentHash = 0x75DF36B7;
constexpr std::uint32_t kActorHeadRotationComponentHash = 0xBABE7211;
constexpr std::uint32_t kActorOwnerComponentHash = 0x85B93800;
// MinecraftCamera::CameraComponent, which the camera code is found by.
constexpr std::uint32_t kCameraComponentHash = 0x4F6047C7;
// MinecraftCamera::RenderCameraComponent, the tag on the entity whose camera
// the renderer draws with.
constexpr std::uint32_t kRenderCameraComponentHash = 0x119E772B;
// "BlockSourceComponent": {weak_ptr<BlockSource>}, the BlockSource pointer
// first.
constexpr std::uint32_t kBlockSourceComponentHash = 0xA2E26A5A;

}  // namespace uht::bedrock::discovery
