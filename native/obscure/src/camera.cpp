// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "camera.h"

#include <cstring>

#include "discover.h"

namespace uht::obscure::camera {
namespace {

// __thiscall members: `this` in ECX, the arguments on the stack. A __fastcall
// call puts `this` in ECX, and the unused EDX rides along.
using BuildFn = void(__fastcall*)(void* camera);
using DisplayPushFn = void(__fastcall*)(void* display, void* edx, void* camera, int unused);

using code::U32;

const found::Core& C() { return found::Get().core; }
const found::Camera& Cam() { return found::Get().core.camera; }

float* Floats(std::uintptr_t at) { return reinterpret_cast<float*>(at); }

// The eye and the axes, in that order.
std::uintptr_t Axis(int i) {
    const found::Camera& c = Cam();
    const std::uintptr_t at[] = {c.eye, c.right, c.up, c.forward};
    return at[i];
}

}  // namespace

float& Field(std::uintptr_t camera, std::uintptr_t offset) { return *Floats(camera + offset); }

CameraAxes Read(std::uintptr_t camera) {
    return {Load(Floats(camera + Axis(0))), Load(Floats(camera + Axis(1))), Load(Floats(camera + Axis(2))),
            Load(Floats(camera + Axis(3)))};
}

void Write(std::uintptr_t camera, const CameraAxes& c) {
    Store(c.eye, Floats(camera + Axis(0)));
    Store(c.right, Floats(camera + Axis(1)));
    Store(c.up, Floats(camera + Axis(2)));
    Store(c.forward, Floats(camera + Axis(3)));
}

void TakeAxes(std::uintptr_t camera, float (&out)[4][3]) {
    for (int i = 0; i < 4; ++i) std::memcpy(out[i], Floats(camera + Axis(i)), sizeof(out[i]));
}

void PutAxes(std::uintptr_t camera, const float (&in)[4][3]) {
    for (int i = 0; i < 4; ++i) std::memcpy(Floats(camera + Axis(i)), in[i], sizeof(in[i]));
}

Fields Take(std::uintptr_t camera) {
    Fields f;
    f.fovX = Field(camera, Cam().fovX);
    f.fovY = Field(camera, Cam().fovY);
    f.nearPlane = Field(camera, Cam().nearPlane);
    TakeAxes(camera, f.axes);
    return f;
}

void Put(std::uintptr_t camera, const Fields& f) {
    Field(camera, Cam().fovX) = f.fovX;
    Field(camera, Cam().fovY) = f.fovY;
    Field(camera, Cam().nearPlane) = f.nearPlane;
    PutAxes(camera, f.axes);
}

void Build(std::uintptr_t camera, std::uintptr_t build) { reinterpret_cast<BuildFn>(build)(reinterpret_cast<void*>(camera)); }

void Rebuild(std::uintptr_t camera) {
    Build(camera, C().buildProjection);
    Build(camera, C().buildView);
    Build(camera, C().buildPlanes);
}

void Push(std::uintptr_t render, std::uintptr_t camera, std::uintptr_t slot) {
    const std::uintptr_t display = U32(render + C().renderDisplay);
    const auto push = reinterpret_cast<DisplayPushFn>(U32(U32(display) + slot));
    push(reinterpret_cast<void*>(display), nullptr, reinterpret_cast<void*>(camera), 0);
}

std::uintptr_t LevelWorld() { return U32(found::Game() + C().levelWorld); }

}  // namespace uht::obscure::camera
