// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <initializer_list>
#include <set>

#include "discovery.h"
#include "hud_panel.h"
#include "image.h"

// The engine interfaces the backend calls, taken from the modules' own
// CreateInterface exports and checked against the code each slot holds
// before anything calls it.
namespace uht::source {

// `module`'s interface `name`; throws when the module or the interface is missing.
void* Interface(const wchar_t* module, const char* name);

// The first of `names` that `module` has, its name in `found`; throws when it has none.
void* Interface(const wchar_t* module, std::initializer_list<const char*> names, const char*& found);

// vgui's ISurface from vguimatsurface.dll (VGUI_Surface031 or 030), its name
// in `found`; throws when the module has neither.
void* VguiSurface(const char*& found);

// IEngineVGui: slot 1 is GetPanel(type) and slot 2 IsGameUIVisible(), in
// every branch's VEngineVGui001.
class EngineVGui {
public:
    explicit EngineVGui(const Image& engine);
    bool IsGameUIVisible() const;

private:
    void* self_ = nullptr;
    bool(__thiscall* isGameUIVisible_)(void*) = nullptr;
};

// ISurface from vguimatsurface.dll (VGUI_Surface030 or 031): IsCursorVisible
// found by its shape (FindCursorVisible).
class Surface {
public:
    Surface();
    const char* Interface() const { return name_; }
    int CursorVisibleSlot() const { return slot_; }
    bool IsCursorVisible() const;

private:
    void* self_ = nullptr;
    const char* name_ = nullptr;
    int slot_ = 0;
    bool(__thiscall* isCursorVisible_)(void*) = nullptr;
};

// vgui's IPanel from vgui2.dll (VGUI_Panel009). Its slots follow its
// destructor as the interface declares them: 1 Init(VPANEL, IClientPanel*),
// 2 SetPos, 3 GetPos, 4 SetSize and 5 GetSize(VPANEL, int, int), each a
// forwarder to the VPanel, checked by the arguments it takes. Read off
// Portal's and Portal 2's vgui2.dll (VPanelWrapper's vtable).
class VguiPanels {
public:
    // Throws when vgui2.dll has no VGUI_Panel009, no VPanel class or slots
    // not shaped as above, and in the x64 build, whose vgui2.dll has not
    // been read.
    VguiPanels();
    const std::set<Va>& VPanelVtables() const { return vpanelVtables_; }
    PanelRect Bounds(Va vpanel) const;
    void SetSize(Va vpanel, int wide, int tall) const;

private:
    void* self_ = nullptr;
    std::set<Va> vpanelVtables_;
    void(__thiscall* getPos_)(void*, Va, int*, int*) = nullptr;
    void(__thiscall* setSize_)(void*, Va, int, int) = nullptr;
    void(__thiscall* getSize_)(void*, Va, int*, int*) = nullptr;
};

// IVEngineClient, VEngineClient014 (Half-Life 2, Portal), 015 (Portal 2,
// Black Mesa) or 013 (Left 4 Dead 2), whose slots differ past the first few.
// The methods are found as FindEngineClientMethods says.
class EngineClient {
public:
    explicit EngineClient(const Image& engine);
    const char* Interface() const { return name_; }
    int IsInGameSlot() const { return inGameSlot_; }
    Va IsInGameAt() const { return reinterpret_cast<Va>(isInGame_); }
    Va Vtable() const { return *static_cast<const Va*>(self_); }
    Va GetMaxClientsAt() const { return reinterpret_cast<Va>(getMaxClients_); }
    Va GetLocalPlayerAt() const { return reinterpret_cast<Va>(getLocalPlayer_); }

    bool IsInGame() const;
    int GetMaxClients() const;
    int GetLocalPlayer() const;

private:
    void* self_ = nullptr;
    const char* name_ = nullptr;
    int inGameSlot_ = 0;
    bool(__thiscall* isInGame_)(void*) = nullptr;
    int(__thiscall* getMaxClients_)(void*) = nullptr;
    int(__thiscall* getLocalPlayer_)(void*) = nullptr;
};

// The engine's split-screen manager (FindSplitScreen), for a branch that has
// one. Slots run from 0, player one's; a slot's player entity is its index in
// the entity list.
class SplitScreen {
public:
    // Throws when the global FindSplitScreen found holds no object, or one
    // whose vtable is not CSplitScreen's.
    SplitScreen(const Image& engine, const SplitScreenMethods& found);

    // The slot whose view or HUD the client is drawing now; the game thread's.
    int Active() const;
    bool IsValid(int slot) const;
    // -1 for a slot not in use.
    int PlayerEntity(int slot) const;

private:
    void* self_ = nullptr;
    int(__thiscall* getActive_)(void*) = nullptr;
    bool(__thiscall* isValid_)(void*, int) = nullptr;
    int(__thiscall* playerEntity_)(void*, int) = nullptr;
};

}  // namespace uht::source
