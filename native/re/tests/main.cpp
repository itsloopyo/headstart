// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "check.h"

void RunProfileTests();
void RunFrameTests();
void RunLayoutTests();
void RunHiddenMeshTests();
void RunLookTests();

int main() {
    uht::test::Run("RunProfileTests", [] { RunProfileTests(); });
    uht::test::Run("RunFrameTests", [] { RunFrameTests(); });
    uht::test::Run("RunLayoutTests", [] { RunLayoutTests(); });
    uht::test::Run("RunHiddenMeshTests", [] { RunHiddenMeshTests(); });
    uht::test::Run("RunLookTests", [] { RunLookTests(); });
    return uht::test::Tally();
}
