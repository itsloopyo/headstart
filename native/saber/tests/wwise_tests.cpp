// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "gs/wwise.h"
#include "test_support.h"

using saber_test::Check;
using uht::saber::gs::WwiseShortId;

int main() {
    Check(WwiseShortId("") == 2166136261u, "an empty name is the FNV-1 offset basis");
    // FNV-1 (multiply, then xor) of RoadCraft's [menu_sound] names, worked out apart from this code.
    Check(WwiseShortId("ui_menu_toggle") == 0x6F1815B6u, "ui_menu_toggle hashes as FNV-1 of its bytes");
    Check(WwiseShortId("menu_off") == 0xB5031356u, "menu_off hashes as FNV-1 of its bytes");
    Check(WwiseShortId("UI_Menu_Toggle") == WwiseShortId("ui_menu_toggle"), "a name hashes the same in any case");
    return saber_test::Summary("wwise");
}
