// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "check.h"

void RunProfileTests();
void RunPathTests();
void RunMathTests();
void RunHookTests();
void RunScopeTests();
void RunMethodInfoTests();
void RunStereoTests();
void RunVrTests();

int main() {
    uht::test::Run("RunProfileTests", [] { RunProfileTests(); });
    uht::test::Run("RunPathTests", [] { RunPathTests(); });
    uht::test::Run("RunMathTests", [] { RunMathTests(); });
    uht::test::Run("RunHookTests", [] { RunHookTests(); });
    uht::test::Run("RunScopeTests", [] { RunScopeTests(); });
    uht::test::Run("RunMethodInfoTests", [] { RunMethodInfoTests(); });
    uht::test::Run("RunStereoTests", [] { RunStereoTests(); });
    uht::test::Run("RunVrTests", [] { RunVrTests(); });
    return uht::test::Tally();
}
