// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>
#include <map>

namespace uht::red {

// The kinds of type the backend tells apart, as the game numbers them, and the
// vtable slot of a type's kind getter.
struct TypeKinds {
    std::uint32_t slot = 0;
    std::uint8_t fundamental = 0, cls = 0, enm = 0, handle = 0, weakHandle = 0;
};

}  // namespace uht::red

// rtti::IType::GetERTTITypeString, read as code: it asks the type for its kind
// through its vtable (mov rax, [rcx]; call [rax + slot]), widens the byte and
// picks a name per kind, by a chain of cmp, sub and test with conditional
// jumps or by a jump table, and hands it in rdx to the call that builds the
// string. Running the code once per kind, following only the kind, says which
// kind number each name is, and the call says which vtable slot answers a
// type's kind.
namespace uht::red::kind_switch {

struct KindSwitch {
    std::uint32_t slot = 0;
    // Each kind the chain was walked for, to the RVA of the name it picks.
    std::map<std::uint8_t, std::uint32_t> names;
};

// `code` holds the function's bytes, the first at `rva`, and any jump table it
// reads. Throws, naming what it met, on anything outside that shape.
KindSwitch Read(const std::uint8_t* code, std::size_t size, std::uint32_t rva);

}  // namespace uht::red::kind_switch
