// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "imports.h"

#include <Windows.h>

#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>

namespace uht::red::imports {
namespace {

void** Slot(const char* dll, const char* function) {
    auto* base = reinterpret_cast<std::uint8_t*>(GetModuleHandleW(nullptr));
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
    const DWORD at = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress;
    for (auto* from = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(base + at); at && from->Name; ++from) {
        if (_stricmp(reinterpret_cast<const char*>(base + from->Name), dll) != 0 || !from->OriginalFirstThunk) continue;
        const auto* name = reinterpret_cast<const IMAGE_THUNK_DATA*>(base + from->OriginalFirstThunk);
        auto* slot = reinterpret_cast<IMAGE_THUNK_DATA*>(base + from->FirstThunk);
        for (; name->u1.AddressOfData; ++name, ++slot) {
            if (IMAGE_SNAP_BY_ORDINAL(name->u1.Ordinal)) continue;
            if (std::strcmp(reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(base + name->u1.AddressOfData)->Name, function) == 0)
                return reinterpret_cast<void**>(&slot->u1.Function);
        }
    }
    throw std::runtime_error(std::string("the game does not call ") + function + " of " + dll);
}

}  // namespace

void* Replace(const char* dll, const char* function, void* with) {
    void** const slot = Slot(dll, function);
    DWORD was = 0;
    if (!VirtualProtect(slot, sizeof *slot, PAGE_READWRITE, &was))
        throw std::runtime_error(std::string("what the game calls for ") + function + " could not be changed: " + std::to_string(GetLastError()));
    void* const before = InterlockedExchangePointer(slot, with);
    VirtualProtect(slot, sizeof *slot, was, &was);
    return before;
}

}  // namespace uht::red::imports
