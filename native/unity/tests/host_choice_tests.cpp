// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <cwchar>

#include "check.h"
#include "host_choice.h"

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
    return uht::test::Tally();
}
