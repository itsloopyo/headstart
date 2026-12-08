// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "game.h"

#include <algorithm>
#include <cstring>
#include <stdexcept>

#include <cameraunlock/memory/safe_memory.h>

#include "decode.h"

namespace uht::maxfx::game {
namespace {

// How far into a function its offset is looked for.
constexpr std::size_t kCodeBytes = 0x40;
// setFrontPlane stores the new value 0x3B in, in Max Payne 2.
constexpr std::size_t kFrontPlaneCodeBytes = 0x60;
// validate stores the height's tangent 0x3F in, and setViewport the largest y
// it takes 0xA9 in, in Max Payne.
constexpr std::size_t kValidateCodeBytes = 0x60;
constexpr std::size_t kViewportCodeBytes = 0xc0;

std::string Narrow(const wchar_t* w) {
    std::string s;
    for (; *w; ++w) s.push_back(static_cast<char>(*w));
    return s;
}

const std::uint8_t* Code(void* fn) { return static_cast<const std::uint8_t*>(fn); }

// Microsoft's x86 RTTI: the complete object locator a vtable's slot -1 points
// at (signature 0, the vtable's offset at +4, the type descriptor at +12, the
// class hierarchy at +16), the hierarchy's base count at +8 and its array at
// +12, each base's type descriptor at +0, and a type descriptor's decorated
// name at +8.
// The name is copied up to the end of each page it is on, since one page is
// all readable or none of it.
std::string TypeName(std::uintptr_t descriptor) {
    constexpr std::uintptr_t kPage = 0x1000;
    char name[160];
    for (std::size_t i = 0; i < sizeof name;) {
        const std::uintptr_t at = descriptor + 8 + i;
        const std::size_t chunk = (std::min)(sizeof name - i, static_cast<std::size_t>(kPage - at % kPage));
        if (!cameraunlock::memory::RangeReadable(at, chunk) || !cameraunlock::memory::SafeCopy(&name[i], at, chunk)) return {};
        for (const std::size_t end = i + chunk; i < end; ++i)
            if (name[i] == 0) return name;
    }
    return {};
}

}  // namespace

std::optional<std::uint32_t> ReadU32(std::uintptr_t address) {
    std::uint32_t v;
    if (!cameraunlock::memory::RangeReadable(address, 4) || !cameraunlock::memory::SafeCopy(&v, address, 4)) return std::nullopt;
    return v;
}

std::vector<std::string> Classes(std::uintptr_t object, std::uint32_t* offset) {
    const auto vtable = ReadU32(object);
    if (!vtable || *vtable < 0x10000) return {};
    const auto locator = ReadU32(*vtable - 4);
    if (!locator || ReadU32(*locator) != 0u) return {};
    const auto at = ReadU32(*locator + 4), hierarchy = ReadU32(*locator + 16);
    if (!at || !hierarchy) return {};
    const auto count = ReadU32(*hierarchy + 8), array = ReadU32(*hierarchy + 12);
    if (!count || !array || *count == 0 || *count > 64) return {};
    std::vector<std::string> out;
    for (std::uint32_t i = 0; i < *count; ++i) {
        const auto base = ReadU32(*array + 4 * i);
        const auto descriptor = base ? ReadU32(*base) : std::nullopt;
        if (!descriptor) return {};
        std::string name = decode::ClassName(TypeName(*descriptor));
        if (name.empty()) return {};
        out.push_back(std::move(name));
    }
    if (offset) *offset = *at;
    return out;
}

void* Export(const wchar_t* module, const char* symbol) {
    const HMODULE m = GetModuleHandleW(module);
    if (!m) throw std::runtime_error(Narrow(module) + " is not loaded");
    void* fn = reinterpret_cast<void*>(GetProcAddress(m, symbol));
    if (!fn) throw std::runtime_error(Narrow(module) + " does not export " + symbol);
    return fn;
}

Engine Find() {
    Engine e;
    e.e2mfc = GetModuleHandleW(L"e2mfc.dll");
    if (!e.e2mfc) throw std::runtime_error("e2mfc.dll, the MAX-FX engine, is not loaded");
    const auto fn = [](const char* symbol) { return Export(L"e2mfc.dll", symbol); };
    const auto need = [](std::optional<std::uint32_t> v, const char* what) {
        if (!v) throw std::runtime_error(std::string("the code of ") + what + " is not the shape the backend reads its offset from");
        return *v;
    };
    e.position = need(decode::Position(Code(fn("?getPosition@P_BaseObject@@UBEABV?$M_Vector3Template@M@@XZ")), kCodeBytes),
                      "P_BaseObject::getPosition");
    const std::uint8_t* toWorld = Code(fn("?calculateObjectToWorldMatrix@P_BaseObject@@IAEXXZ"));
    e.parent = need(decode::Parent(toWorld, kCodeBytes), "P_BaseObject::calculateObjectToWorldMatrix");
    e.rows = need(decode::Rows(toWorld, kCodeBytes, e.position), "P_BaseObject::calculateObjectToWorldMatrix (the matrix holding the position)");
    e.fov = need(decode::Fov(Code(fn("?setFOV@P_Camera@@QAEXM@Z")), kCodeBytes), "P_Camera::setFOV");
    e.frontPlane = need(decode::FrontPlane(Code(fn("?setFrontPlane@P_Camera@@QAEXM@Z")), kFrontPlaneCodeBytes), "P_Camera::setFrontPlane");
    e.invalidateMatrices = fn("?invalidateMatrices@P_BaseObject@@IAEXXZ");
    e.cameraDestructor = fn("??1P_Camera@@UAE@XZ");
    e.sceneRender = fn("?render@P_Scene@@QAEXPAVP_Camera@@@Z");
    e.beginScene = fn("?beginScene@P_Driver@@QAEXXZ");
    e.endScene = fn("?endScene@P_Driver@@QAEXXZ");
    e.swapScreen = fn("?swapScreen@P_Driver@@QAEXABUtagRECT@@@Z");
    return e;
}

Widen FindWiden() {
    const auto fn = [](const char* symbol) { return Export(L"e2mfc.dll", symbol); };
    const auto need = [](auto v, const char* what) {
        if (!v) throw std::runtime_error(std::string("the code of ") + what + " is not the shape the backend reads it from");
        return *v;
    };
    Widen w;
    const std::uint8_t* validate = decode::FirstCall(Code(fn("?prepare@P_Camera@@QAEXXZ")), kCodeBytes);
    if (!validate) throw std::runtime_error("P_Camera::prepare calls nothing in its first bytes, where it calls P_Camera::validate");
    w.validate = const_cast<std::uint8_t*>(validate);
    w.tangents = need(decode::HalfTangents(validate, kValidateCodeBytes), "P_Camera::validate (the tangents after its fptan)");
    w.recalculate = need(decode::RecalculateFlag(Code(fn("?setFOV@P_Camera@@QAEXM@Z")), kCodeBytes), "P_Camera::setFOV (the flag it sets)");
    w.screen = need(decode::ViewportScreen(Code(fn("?setViewport@P_Camera@@QAEXMMMM@Z")), kViewportCodeBytes),
                    "P_Camera::setViewport (the screen it clamps to)");
    w.driver = fn("?m_initializedDriver@P_Driver@@0PAV1@A");
    w.getWidth = fn("?getWidth@P_Driver@@QBEIXZ");
    w.getHeight = fn("?getHeight@P_Driver@@QBEIXZ");
    return w;
}

std::optional<LevelCamera> FindLevelCamera() {
    if (!GetModuleHandleW(L"X_GameObjectsMFC.dll")) return std::nullopt;
    const auto objects = [](const char* symbol) { return Export(L"X_GameObjectsMFC.dll", symbol); };
    const auto runtime = [](const char* symbol) { return Export(L"X_LevelRuntimeMFC.dll", symbol); };
    const auto need = [](std::optional<std::uint32_t> v, const char* what) {
        if (!v) throw std::runtime_error(std::string("the code of ") + what + " is not the shape the backend reads its offset from");
        return *v;
    };
    LevelCamera c;
    c.camera = need(decode::CameraMember(Code(objects("?getCamera@X_LevelRuntimeCamera@@QAEPAVP_Camera@@XZ")), kCodeBytes),
                    "X_LevelRuntimeCamera::getCamera");
    c.position = need(decode::Position(Code(runtime("?getPosition@X_LevelRuntimeObjectBase@@QBEABV?$M_Vector3Template@M@@XZ")), kCodeBytes),
                      "X_LevelRuntimeObjectBase::getPosition");
    c.rotation = need(decode::Position(Code(runtime("?getRotation@X_LevelRuntimeObjectBase@@QBEABV?$M_Matrix3Template@M@@XZ")), kCodeBytes),
                      "X_LevelRuntimeObjectBase::getRotation");
    c.isConstructed = objects("?isConstructed@X_LevelRuntimeCamera@@QBE_NXZ");
    c.updateVisibility = objects("?updateVisibility@X_LevelRuntimeCamera@@QAEXXZ");
    return c;
}

}  // namespace uht::maxfx::game
