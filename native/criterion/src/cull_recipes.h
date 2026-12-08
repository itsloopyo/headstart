// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <string_view>
#include <vector>

#include "image_scan.h"

// The two functions the profile's [cull] hooks, found in the game's code by
// its shape from names the game gives (cull.h); no address is pinned.
namespace uht::criterion::cull_recipes {

// Strings, references and code are counted only in the image's sections the
// game cannot write (scan::Run).

// The function that hands a view's frustum to the game's frustum test job,
// found from the job's name (`jobName`, a string the game names once):
// - the function naming the job (bounded by the ret and int3 padding before
//   it and its own ret) launches it per view, testing a byte per view,
//   cmp byte [base + index + disp32], 0, and clearing it,
//   mov byte [base + index + disp32], 0; exactly one disp32 is both;
// - exactly one store of a register into that byte, in the form
//   mov byte [base + index + disp32], r8 (88 with a SIB byte and disp32), is
//   in the image;
// - the function holding that store starts with push ebp; mov ebp, esp after
//   int3, returns with ret 12, and holds movaps xmm0, [edi] and
//   movaps xmm0, [ecx] before the store: the hook calls it with the matrix
//   in EDI and the planes in ECX. Nothing checks that EDI and ECX are not
//   written before they are read.
// Returns that function's start. Throws std::runtime_error naming the step
// that found none or more than one.
std::uintptr_t FrustumRecordFunction(const std::vector<scan::Run>& runs, std::string_view jobName);

// The render list's camera constants function, found by the shape of the
// game's code from the name of one of its constant slots (`slotName`, a
// string in the image once):
// - the slot table registers the name with push id; mov edi, name; call;
// - a slot is filled by push id; call reserve; movaps [eax], xmm0 (the first
//   16 bytes of the room the reserve function returns for the slot), so the
//   fills of the named slot give the reserve function, and every fill must
//   call the same one;
// - of those fills, exactly one lies in a function that returns with ret 0x1C
//   (seven stack arguments), starts with push ebp; mov ebp, esp after int3
//   padding, and copies its second argument by value (mov eax, [ebp+0Ch];
//   movaps xmm0, [eax]).
// Returns that function's start. Throws std::runtime_error naming the step
// that found none or more than one.
std::uintptr_t RenderViewFunction(const std::vector<scan::Run>& runs, std::string_view slotName);

}  // namespace uht::criterion::cull_recipes
