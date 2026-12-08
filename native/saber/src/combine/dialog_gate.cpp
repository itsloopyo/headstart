// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "dialog_gate.h"

#include <Windows.h>

#include <algorithm>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <cameraunlock/logging/file_log.h>

#include "game_memory.h"

namespace uht::saber::combine::dialogs {
namespace {

namespace log = cameraunlock::logging;

struct State {
    std::uintptr_t base = 0;
    unsigned guiSystemSlot = 0;
    int guiSystemBase = 0;
    unsigned guiDialog = 0;
    bool menu = true;
    std::vector<std::string> pass;
};
State g;

// What one class of live object is, read from its RTTI: its short name and
// whether it is a combine::GUI_DIALOG.
struct ClassInfo {
    bool dialog = false;
    std::string name;
};
std::map<std::uintptr_t, ClassInfo> g_classes;  // by vtable

const ClassInfo& ClassOf(std::uintptr_t object) {
    static const ClassInfo kUnread;
    std::uintptr_t vtable = 0, locator = 0;
    if (!ReadGameValue(object, vtable)) return kUnread;
    if (const auto known = g_classes.find(vtable); known != g_classes.end()) return known->second;
    if (!ReadGameValue(vtable - 8, locator)) return kUnread;
    ClassInfo info;
    std::uint32_t signature = 0, self = 0, descriptor = 0, hierarchy = 0;
    if (g_classes.size() < 256 && ReadGameValue(locator, signature) && signature == 1 &&
        ReadGameValue(locator + 20, self) && g.base + self == locator && ReadGameValue(locator + 12, descriptor) &&
        ReadGameValue(locator + 16, hierarchy)) {
        char decorated[96]{};
        for (std::size_t k = 0; k + 1 < sizeof decorated; ++k)
            if (!ReadGameValue(g.base + descriptor + 16 + k, decorated[k]) || !decorated[k]) break;
        std::string name = decorated;  // .?AVDIALOG_GAME_CHAT@combine@@
        if (name.rfind(".?AV", 0) == 0) name = name.substr(4, name.find('@') - 4);
        std::uint32_t count = 0, array = 0;
        if (ReadGameValue(g.base + hierarchy + 8, count) && ReadGameValue(g.base + hierarchy + 12, array) && count <= 64) {
            for (std::uint32_t k = 0; k < count; ++k) {
                std::uint32_t baseDescriptor = 0, type = 0;
                if (ReadGameValue(g.base + array + 4 * k, baseDescriptor) && ReadGameValue(g.base + baseDescriptor, type) &&
                    type == g.guiDialog)
                    info.dialog = true;
            }
            info.name = std::move(name);
        }
    }
    return g_classes[vtable] = std::move(info);
}

// The open dialogs: a pointer vector in GUI_SYSTEM whose every entry is a
// GUI_DIALOG. Its place in GUI_SYSTEM is found the first time the vector
// holds one, and checked on every read after.
std::optional<unsigned> g_dialogList;

bool ReadDialogs(std::uintptr_t gui, unsigned offset, std::vector<std::uintptr_t>& out) {
    std::uintptr_t begin = 0, end = 0;
    if (!ReadGameValue(gui + offset, begin) || !ReadGameValue(gui + offset + 8, end)) return false;
    if (!begin || end < begin || (end - begin) % 8 || (end - begin) / 8 > 256) return false;
    out.assign((end - begin) / 8, 0);
    for (std::size_t k = 0; k < out.size(); ++k)
        if (!ReadGameValue(begin + 8 * k, out[k]) || !out[k] || !ClassOf(out[k]).dialog) return false;
    return true;
}

// Empty when no dialog but the profile's own holds the pose off, else why it is held.
std::string DialogHeld() {
    std::uintptr_t slotValue = 0;
    if (!ReadGameValue(g.base + g.guiSystemSlot, slotValue)) return "GUI_SYSTEM unreadable";
    if (!slotValue) return "no GUI_SYSTEM";
    const std::uintptr_t gui = slotValue - static_cast<std::uintptr_t>(g.guiSystemBase);
    std::vector<std::uintptr_t> dialogs;
    if (!g_dialogList) {
        std::vector<unsigned> found;
        for (unsigned offset = 8; offset <= 0x400; offset += 8)
            if (ReadDialogs(gui, offset, dialogs) && !dialogs.empty()) found.push_back(offset);
        if (found.size() != 1) return "the open dialog list is not found yet";
        g_dialogList = found.front();
        log::Line("gates: GUI_SYSTEM keeps its open dialogs at +0x%x", *g_dialogList);
    }
    if (!ReadDialogs(gui, *g_dialogList, dialogs)) return "the open dialog list does not read as dialogs";
#ifdef UHT_DEV_INPUT
    // Which dialogs are up in play and which in menus is what [dialogs] pass is written from.
    static std::string logged = "-";
    std::string names;
    for (std::uintptr_t d : dialogs) names += (names.empty() ? "" : ", ") + ClassOf(d).name;
    if (names != logged) log::Line("dev: open dialogs: %s", names.empty() ? "none" : names.c_str());
    logged = names;
#endif
    for (std::uintptr_t d : dialogs) {
        const std::string& name = ClassOf(d).name;
        if (std::find(g.pass.begin(), g.pass.end(), name) == g.pass.end()) return name + " open";
    }
    return {};
}

}  // namespace

void Configure(const Discovery& found, std::uintptr_t moduleBase, const profile::Profile& profile) {
    g.base = moduleBase;
    g.guiSystemSlot = found.guiSystemSlot;
    g.guiSystemBase = found.guiSystemBase;
    g.guiDialog = found.guiDialog;
    g.menu = profile.gates.menu;
    g.pass = profile.dialogsPass;
}

std::string HeldBy() {
    if (!g.menu) return {};
    // The list changes only when the player opens or closes something, so a
    // tenth of a second between walks is enough and keeps the reads off every frame.
    static ULONGLONG last = 0;
    static std::string held;
    const ULONGLONG now = GetTickCount64();
    if (now - last >= 100) {
        last = now;
        held = DialogHeld();
    }
    return held;
}

}  // namespace uht::saber::combine::dialogs
