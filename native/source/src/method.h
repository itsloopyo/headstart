// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

// A detour of, or a call to, a C++ method written as a free function. The
// 32-bit game's methods are thiscall (`this` in ecx, the rest on the stack),
// which C++ reaches as a __fastcall whose second register argument (edx) goes
// unused; x64 has one convention, `this` first. UHT_THIS opens a detour's
// parameters, UHT_THIS_TYPES a pointer type's, UHT_PASS(self) a call's
// arguments, and UHT_ON(object) a call the backend makes itself.
#ifdef _WIN64
#define UHT_THIS void *self
#define UHT_THIS_TYPES void *
#define UHT_PASS self
#define UHT_ON(object) object
#else
#define UHT_THIS void *self, void *edx
#define UHT_THIS_TYPES void *, void *
#define UHT_PASS self, edx
#define UHT_ON(object) object, nullptr
#endif
