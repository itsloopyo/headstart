// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "interfaces.h"

#include <Windows.h>

#include <stdexcept>
#include <string>
#include <vector>

#include "discovery.h"

namespace uht::source {
namespace {

std::string Narrow(const wchar_t* w) {
    std::string out;
    for (; *w; ++w) out.push_back(static_cast<char>(*w));
    return out;
}

}  // namespace

void* Interface(const wchar_t* module, std::initializer_list<const char*> names, const char*& found) {
    const HMODULE m = GetModuleHandleW(module);
    if (!m) throw std::runtime_error(Narrow(module) + " is not loaded");
    using CreateInterfaceFn = void*(__cdecl*)(const char*, int*);
    const auto create = reinterpret_cast<CreateInterfaceFn>(GetProcAddress(m, "CreateInterface"));
    if (!create) throw std::runtime_error(Narrow(module) + " exports no CreateInterface");
    std::string tried;
    for (const char* name : names) {
        if (void* object = create(name, nullptr)) {
            found = name;
            return object;
        }
        tried += std::string(tried.empty() ? "" : " or ") + name;
    }
    throw std::runtime_error(Narrow(module) + " has no " + tried);
}

void* Interface(const wchar_t* module, const char* name) {
    const char* found = nullptr;
    return Interface(module, {name}, found);
}

void* VguiSurface(const char*& found) { return Interface(L"vguimatsurface.dll", {"VGUI_Surface031", "VGUI_Surface030", "VGUI_Surface015"}, found); }

EngineVGui::EngineVGui(const Image& engine) {
    self_ = Interface(L"engine.dll", "VEngineVGui001");
    const auto vtable = *static_cast<const Va*>(self_);
    const std::vector<Va> methods = engine.Methods(vtable, 3);
    if (methods.size() < 3) throw std::runtime_error("VEngineVGui001's vtable at " + Hex(vtable) + " has fewer than 3 methods in engine.dll");
    // GetPanel takes the panel type; IsGameUIVisible takes nothing.
    if (MethodArguments(engine, methods[1], 0x100) != 1 || MethodArguments(engine, methods[2], 0x100) != 0 ||
        WalkFunction(engine, methods[2], 0x100).end - methods[2] > 0x40)
        throw std::runtime_error("VEngineVGui001 slots 1 and 2 at " + Hex(methods[1]) + " and " + Hex(methods[2]) +
                                 " are not shaped like GetPanel(type) and IsGameUIVisible()");
    isGameUIVisible_ = reinterpret_cast<bool(__thiscall*)(void*)>(methods[2]);
}

bool EngineVGui::IsGameUIVisible() const { return isGameUIVisible_(self_); }

Surface::Surface() {
    self_ = VguiSurface(name_);
    const Image image(reinterpret_cast<std::uintptr_t>(GetModuleHandleW(L"vguimatsurface.dll")));
    const auto vtable = *static_cast<const Va*>(self_);
    const std::vector<Va> methods = image.Methods(vtable, 256);
    slot_ = FindCursorVisible(image, methods);
    if (slot_ < 0)
        throw std::runtime_error(std::string(name_) + "'s vtable at " + Hex(vtable) +
                                 " has no single method shaped like IsCursorVisible() (a byte field against 0 and a dword field against 1, or a dword field "
                                 "loaded and set against 1)");
    isCursorVisible_ = reinterpret_cast<bool(__thiscall*)(void*)>(methods[static_cast<std::size_t>(slot_)]);
}

bool Surface::IsCursorVisible() const { return isCursorVisible_(self_); }

VguiPanels::VguiPanels() {
#ifdef _WIN64
    throw std::runtime_error("IPanel's slots are checked against the x86 vgui2.dll only (Portal's and Portal 2's VPanelWrapper)");
#else
    self_ = Interface(L"vgui2.dll", "VGUI_Panel009");
    const Image image(reinterpret_cast<std::uintptr_t>(GetModuleHandleW(L"vgui2.dll")));
    for (const Va v : image.Vtables(".?AVVPanel@vgui@@")) vpanelVtables_.insert(v);
    if (vpanelVtables_.empty()) throw std::runtime_error("vgui2.dll has no vtable of vgui::VPanel");
    const auto vtable = *static_cast<const Va*>(self_);
    const std::vector<Va> methods = image.Methods(vtable, 6);
    if (methods.size() < 6) throw std::runtime_error("VGUI_Panel009's vtable at " + Hex(vtable) + " has fewer than 6 methods in vgui2.dll");
    std::string taken;
    for (std::size_t i = 1; i < 6; ++i) taken += (i > 1 ? ", " : "") + std::to_string(MethodArguments(image, methods[i], 0x100));
    if (taken != "2, 3, 3, 3, 3")
        throw std::runtime_error("VGUI_Panel009 slots 1 to 5 take " + taken +
                                 " arguments, not 2 (Init) and then 3 each (SetPos, GetPos, SetSize, GetSize)");
    getPos_ = reinterpret_cast<decltype(getPos_)>(methods[3]);
    setSize_ = reinterpret_cast<decltype(setSize_)>(methods[4]);
    getSize_ = reinterpret_cast<decltype(getSize_)>(methods[5]);
#endif
}

PanelRect VguiPanels::Bounds(Va vpanel) const {
    PanelRect r;
    getPos_(self_, vpanel, &r.x, &r.y);
    getSize_(self_, vpanel, &r.wide, &r.tall);
    return r;
}

void VguiPanels::SetSize(Va vpanel, int wide, int tall) const { setSize_(self_, vpanel, wide, tall); }

EngineClient::EngineClient(const Image& engine) {
    self_ = source::Interface(L"engine.dll", {"VEngineClient015", "VEngineClient014", "VEngineClient013", kEngineClient2004}, name_);
    const auto vtable = *static_cast<const Va*>(self_);
    const EngineClientMethods m = FindEngineClientMethods(engine, engine.Methods(vtable, kEngineClientSlots), name_);
    inGameSlot_ = m.inGameSlot;
    isInGame_ = reinterpret_cast<bool(__thiscall*)(void*)>(m.isInGame);
    getMaxClients_ = reinterpret_cast<int(__thiscall*)(void*)>(m.getMaxClients);
    getLocalPlayer_ = reinterpret_cast<int(__thiscall*)(void*)>(m.getLocalPlayer);
}

bool EngineClient::IsInGame() const { return isInGame_(self_); }
int EngineClient::GetMaxClients() const { return getMaxClients_(self_); }
int EngineClient::GetLocalPlayer() const { return getLocalPlayer_(self_); }

SplitScreen::SplitScreen(const Image& engine, const SplitScreenMethods& found) {
    self_ = *static_cast<void* const*>(engine.Ptr(found.holder));
    if (!self_) throw std::runtime_error("the split-screen manager's global at " + Hex(found.holder) + " holds nothing");
    const auto vtable = *static_cast<const Va*>(self_);
    if (vtable != found.vtable)
        throw std::runtime_error("the object the global at " + Hex(found.holder) + " holds has the vtable " + Hex(vtable) +
                                 ", not CSplitScreen's " + Hex(found.vtable));
    getActive_ = reinterpret_cast<int(__thiscall*)(void*)>(found.getActive);
    isValid_ = reinterpret_cast<bool(__thiscall*)(void*, int)>(found.isValid);
    playerEntity_ = reinterpret_cast<int(__thiscall*)(void*, int)>(found.playerEntity);
}

int SplitScreen::Active() const { return getActive_(self_); }
bool SplitScreen::IsValid(int slot) const { return isValid_(self_, slot); }
int SplitScreen::PlayerEntity(int slot) const { return playerEntity_(self_, slot); }

}  // namespace uht::source
