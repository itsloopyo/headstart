// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <cwchar>

#include "check.h"
#include "host_choice.h"
#include "renderer.h"

namespace {

bool Is(const wchar_t* folder, const wchar_t* expected) { return std::wcscmp(folder, expected) == 0; }

}  // namespace

int main() {
    using uht::unity::HostFolder;
    // MonoBleedingEdge is Unity 2017.1 and later: the .NET 4.x host, whatever else is said.
    CHECK(Is(HostFolder(true, true, std::nullopt), L"net472"));
    CHECK(Is(HostFolder(true, false, false), L"net472"));
    // The legacy runtime with UnityEngine.CoreModule.dll is Unity 2017.2 to 2018: Camera has onPreCull.
    CHECK(Is(HostFolder(false, true, std::nullopt), L"net35"));
    // The legacy runtime with everything in UnityEngine.dll: Unity 5 has onPreCull, Unity 4 does not.
    CHECK(Is(HostFolder(false, false, true), L"net35"));
    CHECK(Is(HostFolder(false, false, false), L"legacy"));
    // No Camera in UnityEngine.dll: nothing to tell the version by, so no host is guessed.
    CHECK(uht::test::Throws([] { HostFolder(false, false, std::nullopt); }));

    // The marker went on the Direct3D 9 overlay in every Direct3D 11 game while the host kept numbers of its own for these.
    using uht::unity::RendererNamed;
    using uht::view::Renderer;
    CHECK(RendererNamed("Direct3D9") == Renderer::D3D9);
    CHECK(RendererNamed("Direct3D11") == Renderer::D3D11);
    CHECK(RendererNamed("Direct3D12") == Renderer::D3D12);
    for (const char* other : {"Direct3D9Ex", "OpenGLCore", "Vulkan", ""}) CHECK(RendererNamed(other) == Renderer::Other);
    return uht::test::Tally();
}
