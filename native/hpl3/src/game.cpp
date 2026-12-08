// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "game.h"

#include <cmath>
#include <cstring>
#include <map>
#include <stdexcept>

#include "text.h"

namespace uht::hpl3 {
namespace {

template <class T>
T At(std::uintptr_t object, std::uint32_t offset) {
    T v;
    std::memcpy(&v, reinterpret_cast<const void*>(object + offset), sizeof(T));
    return v;
}

template <class T>
void Put(std::uintptr_t object, std::uint32_t offset, const T& v) {
    std::memcpy(reinterpret_cast<void*>(object + offset), &v, sizeof(T));
}

template <class R>
R CallGlobal(std::uintptr_t fn) {
    return reinterpret_cast<R(__fastcall*)()>(fn)();
}

template <class R>
R CallMethod(std::uintptr_t fn, std::uintptr_t object) {
    return reinterpret_cast<R(__fastcall*)(std::uintptr_t)>(fn)(object);
}

}  // namespace

std::uintptr_t Game::Player() const { return CallGlobal<std::uintptr_t>(d_.getPlayer); }
bool Game::PlayerActive(std::uintptr_t player) const { return CallMethod<bool>(d_.playerIsActive, player); }
bool Game::Paused() const { return CallGlobal<bool>(d_.getGamePaused); }
std::uintptr_t Game::Viewport() const { return CallGlobal<std::uintptr_t>(d_.getViewport); }
std::uintptr_t Game::CurrentMap() const { return CallGlobal<std::uintptr_t>(d_.getCurrentMap); }
std::uintptr_t Game::PlayerCamera(std::uintptr_t player) const { return At<std::uintptr_t>(player, d_.playerCamera); }
std::uintptr_t Game::ViewportCamera(std::uintptr_t viewport) const {
    return At<std::uintptr_t>(viewport, d_.viewportCamera);
}

bool Game::DrawsThroughMatrix(std::uintptr_t camera) const {
    return At<std::int32_t>(camera, d_.camera.rotateMode) == d_.camera.rotateModeMatrix;
}

double Game::FovRadians(std::uintptr_t camera) const { return At<float>(camera, d_.camera.fov); }

void Game::WriteFov(std::uintptr_t camera, double radians) const {
    Put(camera, d_.camera.fov, static_cast<float>(radians));
    for (const std::uint32_t b : d_.camera.fovDirty) Put<std::uint8_t>(camera, b, 1);
}

double Game::Aspect(std::uintptr_t camera) const { return At<float>(camera, d_.camera.aspect); }

CameraPose Game::ReadPose(std::uintptr_t camera) const {
    const CameraLayout& l = d_.camera;
    CameraPose p;
    if (DrawsThroughMatrix(camera)) {
        float m[16];
        std::memcpy(m, reinterpret_cast<const void*>(camera + l.rotationMatrix), sizeof(m));
        Decompose(FromCameraMatrix(m), p.yaw, p.pitch, p.roll);
    } else {
        p.pitch = At<float>(camera, l.pitch);
        p.yaw = At<float>(camera, l.yaw);
        p.roll = At<float>(camera, l.roll);
    }
    for (int i = 0; i < 3; ++i) p.pos[i] = At<float>(camera, l.position + 4 * i);
    return p;
}

void Game::WritePose(std::uintptr_t camera, const CameraPose& p) const {
    const CameraLayout& l = d_.camera;
    if (DrawsThroughMatrix(camera)) {
        float m[16];
        ToCameraMatrix(Compose(p.yaw, p.pitch, p.roll), m);
        std::memcpy(reinterpret_cast<void*>(camera + l.rotationMatrix), m, sizeof(m));
        for (const std::uint32_t b : l.matrixDirty) Put<std::uint8_t>(camera, b, 1);
    } else {
        Put(camera, l.pitch, static_cast<float>(p.pitch));
        Put(camera, l.yaw, static_cast<float>(p.yaw));
        Put(camera, l.roll, static_cast<float>(p.roll));
    }
    for (int i = 0; i < 3; ++i) Put(camera, l.position + 4 * i, static_cast<float>(p.pos[i]));
    for (const std::uint32_t b : l.poseDirty) Put<std::uint8_t>(camera, b, 1);
}

std::optional<Game::Hit> Game::ClosestBody(const double start[3], const double dir[3], double length) const {
    using Fn = void*(__fastcall*)(const float* start, const float* dir, float length, float* distance, float* normal);
    const float s[3] = {static_cast<float>(start[0]), static_cast<float>(start[1]), static_cast<float>(start[2])};
    const float d[3] = {static_cast<float>(dir[0]), static_cast<float>(dir[1]), static_cast<float>(dir[2])};
    Hit hit{};
    float distance = 0;
    if (!reinterpret_cast<Fn>(d_.closestBody)(s, d, static_cast<float>(length), &distance, hit.normal)) return std::nullopt;
    if (!(distance >= 0) || distance > length) return std::nullopt;
    hit.distance = distance;
    return hit;
}

// The characters sit in the object while the capacity is under sixteen and
// behind a pointer from there on.
std::string_view TStringView(const void* s) {
    const char* bytes = static_cast<const char*>(s);
    std::size_t size = 0, capacity = 0;
    std::memcpy(&size, bytes + 16, sizeof size);
    std::memcpy(&capacity, bytes + 24, sizeof capacity);
    const char* chars = bytes;
    if (capacity >= 16) std::memcpy(&chars, bytes, sizeof chars);
    return {chars, size};
}

TStringArg::TStringArg(const std::string& text) {
    // Up to fifteen characters sit in the object, longer ones behind a pointer;
    // then the size, then the capacity.
    std::memset(bytes_, 0, sizeof bytes_);
    const std::size_t size = text.size();
    const std::size_t capacity = size < 16 ? 15 : size;
    if (size < 16) {
        std::memcpy(bytes_, text.data(), size);
    } else {
        const char* chars = text.c_str();
        std::memcpy(bytes_, &chars, sizeof chars);
    }
    std::memcpy(bytes_ + 16, &size, sizeof size);
    std::memcpy(bytes_ + 24, &capacity, sizeof capacity);
}

namespace {

struct Rtti {
    std::uintptr_t image, locator;
};

std::uint32_t U32(std::uintptr_t a) { return *reinterpret_cast<const std::uint32_t*>(a); }

// x64 locators hold image-relative offsets, and their own at +20 gives the image base.
Rtti RttiOf(std::uintptr_t object) {
    const auto vtable = *reinterpret_cast<const std::uintptr_t*>(object);
    const auto locator = *reinterpret_cast<const std::uintptr_t*>(vtable - 8);
    return {locator - U32(locator + 20), locator};
}

std::string TypeName(const Rtti& r, std::uint32_t descriptor) {
    return reinterpret_cast<const char*>(r.image + descriptor + 16);
}

}  // namespace

std::string RttiClassName(std::uintptr_t object) {
    const Rtti r = RttiOf(object);
    return TypeName(r, U32(r.locator + 12));
}

std::optional<std::uint32_t> RttiBaseOffset(std::uintptr_t object, const std::string& mangled) {
    const Rtti r = RttiOf(object);
    const std::uintptr_t hierarchy = r.image + U32(r.locator + 16);
    const std::uintptr_t bases = r.image + U32(hierarchy + 12);
    for (std::uint32_t i = 0, n = U32(hierarchy + 8); i < n; ++i) {
        const std::uintptr_t base = r.image + U32(bases + 4 * i);
        if (TypeName(r, U32(base)) == mangled) return U32(base + 8);
    }
    return std::nullopt;
}

Getter::Getter(const Registry& registry, const Path& path) : path_(path) {
    const auto fail = [&](const std::string& what) { throw std::runtime_error("path '" + path.text + "': " + what); };
    if (path.root == Path::Root::Light) fail("a light is not a value");
    std::string why;
    const Registration* reg = registry.Find(path.owner, path.name, why);
    if (!reg) fail(why);
    const std::string& decl = reg->decl;
    if (path.root == Path::Root::Config) {
        // cConfigFile::GetFloat(level, name, default), a member function the
        // way the engine registers it, on the config cLux_GetUserConfig gives.
        if (decl.find("float GetFloat(const tString") == std::string::npos)
            fail("the game registers cConfigFile::GetFloat as '" + decl + "'");
        const Registration* config = registry.Find("cLux", "GetUserConfig", why);
        if (!config) fail(why);
        if (config->decl.find("cConfigFile@ GetUserConfig(") == std::string::npos)
            fail("the game registers cLux_GetUserConfig as '" + config->decl + "'");
        userConfig_ = config->function;
        fn_ = reg->function;
        returns_ = Returns::Float;
        method_ = false;
        return;
    }
    const std::size_t open = decl.find('(');
    const std::size_t close = decl.find(')', open);
    if (Trim(decl.substr(open + 1, close - open - 1)) != "")
        fail("the game registers it as '" + decl + "', which takes arguments");
    std::string type = Trim(decl.substr(0, decl.rfind(reg->name, open)));
    if (type.rfind("const ", 0) == 0) type = Trim(type.substr(6));
    static const std::map<std::string, Returns> kTypes = {
        {"bool", Returns::Bool},     {"int", Returns::Int32},    {"uint", Returns::UInt32},
        {"int8", Returns::Int8},     {"uint8", Returns::UInt8},  {"int16", Returns::Int16},
        {"uint16", Returns::UInt16}, {"int64", Returns::Int64},  {"uint64", Returns::UInt64},
        {"float", Returns::Float},   {"double", Returns::Double},
    };
    const auto t = kTypes.find(type);
    if (t == kTypes.end()) fail("the game registers it as '" + decl + "', which returns no number or bool");
    returns_ = t->second;
    fn_ = reg->function;
    method_ = path.root != Path::Root::Global;
}

std::optional<double> Getter::Read(std::uintptr_t object) const {
    const std::optional<double> v = Value(object);
    if (!v || !path_.equals) return v;
    return *v == *path_.equals ? 1.0 : 0.0;
}

std::optional<double> Getter::Value(std::uintptr_t object) const {
    if (userConfig_) {
        const auto config = CallGlobal<std::uintptr_t>(userConfig_);
        if (!config) return std::nullopt;
        using GetFloat = float(__fastcall*)(std::uintptr_t, const void*, const void*, float);
        const TStringArg level(path_.level), key(path_.key);
        // A setting the file does not hold gives the default back, which no
        // setting is.
        const float v = reinterpret_cast<GetFloat>(fn_)(config, level.Get(), key.Get(), std::nanf(""));
        if (std::isnan(v)) return std::nullopt;
        return static_cast<double>(v);
    }
    if (method_ && !object) return std::nullopt;
    // A zero-argument registered method takes its object first, as a member
    // function or as a wrapper with the object as its only argument.
    const auto call = [&]<class R>() -> double {
        return static_cast<double>(method_ ? CallMethod<R>(fn_, object) : CallGlobal<R>(fn_));
    };
    switch (returns_) {
        case Returns::Bool: return call.operator()<bool>();
        case Returns::Int32: return call.operator()<std::int32_t>();
        case Returns::UInt32: return call.operator()<std::uint32_t>();
        case Returns::Int8: return call.operator()<std::int8_t>();
        case Returns::UInt8: return call.operator()<std::uint8_t>();
        case Returns::Int16: return call.operator()<std::int16_t>();
        case Returns::UInt16: return call.operator()<std::uint16_t>();
        case Returns::Int64: return call.operator()<std::int64_t>();
        case Returns::UInt64: return call.operator()<std::uint64_t>();
        case Returns::Float: return call.operator()<float>();
        case Returns::Double: return call.operator()<double>();
    }
    return std::nullopt;
}

}  // namespace uht::hpl3
