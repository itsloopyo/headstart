// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// A function of kernel32 declared without dllimport, as a DLL declares a
// virtual function another DLL exports: the linker reaches it through a
// `jmp [rip+slot]` thunk of its own (`jmp [slot]` on x86), the slot the import's. Kept apart from
// the tests, which see the dllimport declaration in Windows.h.

extern "C" unsigned long __stdcall GetCurrentProcessorNumber(void);

void* ThunkedImport() { return reinterpret_cast<void*>(&GetCurrentProcessorNumber); }
