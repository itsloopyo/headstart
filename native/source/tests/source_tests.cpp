// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <Windows.h>

#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

#include "check.h"
#include "discovery.h"
#include "hud_panel.h"
#include "image.h"
#include "netvars.h"
#include "profile.h"
#include "view_setup.h"
#include "../../common/tests/profile_dirs.h"

#ifdef _WIN64
// tests/discovery_x64_tests.cpp
void TestX64Discovery();
#endif
void EyesTests();
void TwoEyesTests();
void LateHooksTests();
namespace uht::source {
void TestMissingTextures();
}

using namespace uht;
using namespace uht::source;
using test::Near;
using test::Throws;

namespace {
#ifndef _WIN64

// Hand-assembled functions, placed in this executable's code so the walk reads
// them out of a real mapped image.
#pragma section(".text$uht", read, execute)
// clang-cl marks constant data read-only whatever the pragma says, and
// lld-link puts it in a second .text that is not executable. This makes every
// .text executable, as MSVC's link already leaves the one it merges these into.
#pragma comment(linker, "/SECTION:.text,ER")
__declspec(allocate(".text$uht")) const std::uint8_t kThisInRegister[] = {
    0x56,              // push esi
    0x8B, 0xF1,        // mov esi, ecx
    0x8B, 0x06,        // mov eax, [esi]
    0x6A, 0x00,        // push 0
    0x8B, 0xCE,        // mov ecx, esi
    0xFF, 0x50, 0x18,  // call [eax+0x18]
    0x5E,              // pop esi
    0xC2, 0x04, 0x00,  // ret 4
};
__declspec(allocate(".text$uht")) const std::uint8_t kThisSpilled[] = {
    0x55,              // push ebp
    0x8B, 0xEC,        // mov ebp, esp
    0x57,              // push edi
    0x8B, 0xF9,        // mov edi, ecx
    0x89, 0x7D, 0xF4,  // mov [ebp-0xc], edi
    0x8B, 0xF8,        // mov edi, eax
    0x8B, 0x4D, 0xF4,  // mov ecx, [ebp-0xc]
    0x8B, 0x11,        // mov edx, [ecx]
    0x8B, 0x52, 0x18,  // mov edx, [edx+0x18]
    0x6A, 0x00,        // push 0
    0xFF, 0xD2,        // call edx
    0x5F,              // pop edi
    0x5D,              // pop ebp
    0xC3,              // ret
};
__declspec(allocate(".text$uht")) const std::uint8_t kOtherObject[] = {
    0xA1, 0x78, 0x56, 0x34, 0x12,  // mov eax, [0x12345678]
    0x8B, 0xC8,                    // mov ecx, eax
    0x8B, 0x11,                    // mov edx, [ecx]
    0xFF, 0x52, 0x1C,              // call [edx+0x1c]
    0xC3,                          // ret
};
__declspec(allocate(".text$uht")) const std::uint8_t kClobberedByCall[] = {
    0x8B, 0x01,                    // mov eax, [ecx]
    0xE8, 0x00, 0x00, 0x00, 0x00,  // call the next instruction
    0xFF, 0x50, 0x08,              // call [eax+8]
    0xC3,                          // ret
};

// GetAllClasses candidates, compiled as `mov eax, [imm32]; ret`: a load from
// writable data and one from read-only data. Checked against their bytes in
// TestGetAllClasses.
void* volatile g_classHead = nullptr;
extern const volatile std::uint32_t kConstantHead;
const volatile std::uint32_t kConstantHead = 0x1234;
__declspec(noinline) void* LoadsWritable() { return g_classHead; }
__declspec(noinline) std::uint32_t LoadsConstant() { return kConstantHead; }
__declspec(allocate(".text$uht")) const std::uint8_t kReturnsZero[] = {
    0x33, 0xC0,  // xor eax, eax
    0xC3,        // ret
};

// A C_BaseEntity as the RTTI search sees it: IClientUnknown first, then an
// IClientNetworkable whose GetClientClass returns a static ClientClass, in
// slot 1 as in Left 4 Dead 2.
int g_entityClientClass = 0;
struct UnknownBase {
    virtual ~UnknownBase() = default;
    virtual int Ref() { return ref + 7; }
    int ref = 0;
};
struct NetworkableBase {
    virtual void* GetIClientUnknown() { return this; }
    virtual const void* GetClientClass() { return &g_entityClientClass; }
    virtual void NotifyShouldTransmit(int state) { transmit = state; }
    int transmit = 0;
};
}  // namespace
class C_BaseEntity : public UnknownBase, public NetworkableBase {};

// The engine's split-screen manager as ISplitScreen lays it out: slots 5 to
// 11 pop 0, 4, 4, 0, 4, 0 and 4 bytes.
class CSplitScreen {
public:
    virtual bool Slot0() { return ready = true; }
    virtual void Slot1() { ready = false; }
    virtual bool Slot2(int slot, int player) { return Set(slot, player); }
    virtual bool Slot3(int slot, int player) { return Set(slot, player + 100); }
    virtual bool Slot4(int slot, int player) { return Set(slot, -player); }
    virtual int GetActive() { return active; }
    virtual int Slot6(int slot) {
        const int was = active;
        active = slot;
        return was;
    }
    virtual bool IsValid(int slot) { return slot >= 0 && slot < 4 && players[slot] > 0; }
    virtual int Slot8() { return players[0] > 0 ? 0 : -1; }
    virtual int Slot9(int previous) { return previous + 1 < 4 && players[previous + 1] > 0 ? previous + 1 : -1; }
    virtual int Slot10() { return count; }
    virtual int PlayerEntity(int slot) { return slot >= 0 && slot < 4 ? players[slot] : -1; }
    bool Set(int slot, int player) {
        if (slot < 0 || slot >= 4) return false;
        players[slot] = player;
        ++count;
        return true;
    }
    bool ready = false;
    int active = 0, count = 0;
    int players[4] = {};
};

namespace {
// The IsCursorVisible shape FindCursorVisible looks for: a byte of `this`
// compared with 0 and a dword with 1 before the first plain ret, and no call. The offsets are made up.
__declspec(allocate(".text$uht")) const std::uint8_t kCursorVisible[] = {
    0x83, 0xB9, 0x40, 0x01, 0x00, 0x00, 0x01,  // cmp dword ptr [ecx+0x140], 1
    0x80, 0xB9, 0x44, 0x01, 0x00, 0x00, 0x00,  // cmp byte ptr [ecx+0x144], 0
    0xC3,                                      // ret
    0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC,  // int3 padding
};
// The same compares in a method that takes an argument.
__declspec(allocate(".text$uht")) const std::uint8_t kCursorLikeWithArgument[] = {
    0x80, 0x79, 0x10, 0x00,  // cmp byte ptr [ecx+0x10], 0
    0x75, 0x0B,              // jne
    0x83, 0x79, 0x14, 0x01,  // cmp dword ptr [ecx+0x14], 1
    0x75, 0x05,              // jne
    0x32, 0xC0,              // xor al, al
    0xC2, 0x04, 0x00,        // ret 4
    0xB0, 0x01,              // mov al, 1
    0xC2, 0x04, 0x00,        // ret 4
    0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC,  // int3 padding
};
// A `return false` stub laid out right before IsCursorVisible's shape: the
// compares 16 bytes on are the next function's, not the stub's.
#pragma pack(push, 1)
struct StubThenCursor {
    std::uint8_t stub[16];
    std::uint8_t cursor[15];
    std::uint8_t pad[8];
};
#pragma pack(pop)
__declspec(allocate(".text$uht")) __declspec(align(16)) const StubThenCursor kStubThenCursor = {
    {0x32, 0xC0,  // xor al, al
     0xC3,        // ret
     0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC},  // int3 padding
    {0x83, 0xB9, 0x40, 0x01, 0x00, 0x00, 0x01,  // cmp dword ptr [ecx+0x140], 1
     0x80, 0xB9, 0x44, 0x01, 0x00, 0x00, 0x00,  // cmp byte ptr [ecx+0x144], 0
     0xC3},                                     // ret
    {0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC},  // int3 padding
};
// A 16-bit argument stored into a 16-bit field.
__declspec(allocate(".text$uht")) const std::uint8_t kStoresShortArgument[] = {
    0x55,                    // push ebp
    0x8B, 0xEC,              // mov ebp, esp
    0x56,                    // push esi
    0x8B, 0xF1,              // mov esi, ecx
    0x66, 0x8B, 0x45, 0x08,  // mov ax, [ebp+8]
    0x66, 0x89, 0x46, 0x08,  // mov [esi+8], ax
    0x5E,                    // pop esi
    0x5D,                    // pop ebp
    0xC2, 0x04, 0x00,        // ret 4
    0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC,  // int3 padding
};
// The argument stored through a register that is not `this`.
__declspec(allocate(".text$uht")) const std::uint8_t kStoresArgumentElsewhereObject[] = {
    0x55,                                // push ebp
    0x8B, 0xEC,                          // mov ebp, esp
    0x56,                                // push esi
    0x8B, 0x35, 0x78, 0x56, 0x34, 0x12,  // mov esi, [0x12345678]
    0x8B, 0x45, 0x08,                    // mov eax, [ebp+8]
    0x89, 0x46, 0x08,                    // mov [esi+8], eax
    0x5E,                                // pop esi
    0x5D,                                // pop ebp
    0xC2, 0x04, 0x00,                    // ret 4
    0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC,  // int3 padding
};
// A constructor storing its argument at +8, the shape StoredArgumentField reads. The values are the test's own.
__declspec(allocate(".text$uht")) const std::uint8_t kStoresArgument[] = {
    0x55,                                // push ebp
    0x8B, 0xEC,                          // mov ebp, esp
    0x56,                                // push esi
    0x8B, 0xF1,                          // mov esi, ecx
    0xC7, 0x06, 0x78, 0x56, 0x34, 0x12,  // mov dword ptr [esi], vtable
    0xB8, 0xFF, 0xFF, 0x00, 0x00,        // mov eax, 0xffff
    0x66, 0x89, 0x46, 0x0C,              // mov [esi+0xc], ax
    0x8B, 0x45, 0x08,                    // mov eax, [ebp+8]
    0x89, 0x46, 0x08,                    // mov [esi+8], eax
    0x5E,                                // pop esi
    0x5D,                                // pop ebp
    0xC2, 0x04, 0x00,                    // ret 4
    0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC,  // int3 padding
};
// The argument loaded, then the register used for something else before a store.
__declspec(allocate(".text$uht")) const std::uint8_t kLoadsArgumentElsewhere[] = {
    0x55,                          // push ebp
    0x8B, 0xEC,                    // mov ebp, esp
    0x56,                          // push esi
    0x8B, 0xF1,                    // mov esi, ecx
    0x8B, 0x45, 0x08,              // mov eax, [ebp+8]
    0xB8, 0x01, 0x00, 0x00, 0x00,  // mov eax, 1
    0x89, 0x46, 0x08,              // mov [esi+8], eax
    0x5E,                          // pop esi
    0x5D,                          // pop ebp
    0xC2, 0x04, 0x00,              // ret 4
    0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC,  // int3 padding
};

CSplitScreen g_splitScreen;
CSplitScreen* volatile g_splitScreenHolder = &g_splitScreen;
CSplitScreen* volatile g_otherHolder = &g_splitScreen;

// A forwarder of the shape FindSplitScreen looks for: the object a global holds,
// called through its slot 5.
__declspec(naked) void ForwardsToActive() {
    __asm {
        mov ecx, dword ptr [g_splitScreenHolder]
        mov eax, dword ptr [ecx]
        mov edx, dword ptr [eax + 0x14]
        jmp edx
    }
}
// Another engine client method forwarding to another slot of an object a global holds.
__declspec(naked) void ForwardsToSlot6() {
    __asm {
        mov ecx, dword ptr [g_otherHolder]
        mov eax, dword ptr [ecx]
        mov edx, dword ptr [eax + 0x18]
        jmp edx
    }
}
__declspec(naked) void OtherForwardsToActive() {
    __asm {
        mov ecx, dword ptr [g_otherHolder]
        mov eax, dword ptr [ecx]
        mov edx, dword ptr [eax + 0x14]
        jmp edx
    }
}

// An incremental link's thunk table: jumps 5 bytes apart. TestThrough checks
// the assembler wrote them as jmp rel32.
__declspec(naked) void IltThunks() {
    __asm {
        jmp ForwardsToActive
        jmp ForwardsToSlot6
        jmp OtherForwardsToActive
        int 3
        int 3
        int 3
        int 3
    }
}
// Two tail jumps side by side, as two short functions can be laid out.
__declspec(naked) void TwoJumps() {
    __asm {
        int 3
        int 3
        int 3
        int 3
        int 3
        jmp ForwardsToActive
        jmp ForwardsToSlot6
        int 3
        int 3
        int 3
        int 3
        int 3
    }
}
// A jump with no other beside it, as a function's tail call ends.
__declspec(naked) void LoneJump() {
    __asm {
        jmp ForwardsToActive
        int 3
        int 3
        int 3
        int 3
        int 3
    }
}

// MSVC's prologue for a frame aligned to 16 bytes: esp is anded before ebp is
// set from it, and `this` is spilled to the frame and loaded back.
__declspec(allocate(".text$uht")) const std::uint8_t kAlignedFrame[] = {
    0x53,                    // push ebx
    0x8B, 0xDC,              // mov ebx, esp
    0x83, 0xEC, 0x08,        // sub esp, 8
    0x83, 0xE4, 0xF0,        // and esp, -16
    0x83, 0xC4, 0x04,        // add esp, 4
    0x55,                    // push ebp
    0x8B, 0x6B, 0x04,        // mov ebp, [ebx+4]
    0x89, 0x6C, 0x24, 0x04,  // mov [esp+4], ebp
    0x8B, 0xEC,              // mov ebp, esp
    0x83, 0xEC, 0x20,        // sub esp, 0x20
    0x89, 0x4D, 0xF8,        // mov [ebp-8], ecx
    0x33, 0xC9,              // xor ecx, ecx
    0x8B, 0x4D, 0xF8,        // mov ecx, [ebp-8]
    0x8B, 0x01,              // mov eax, [ecx]
    0xFF, 0x50, 0x1C,        // call [eax+0x1c]
    0x8B, 0xE5,              // mov esp, ebp
    0x5D,                    // pop ebp
    0x8B, 0xE3,              // mov esp, ebx
    0x5B,                    // pop ebx
    0xC3,                    // ret
};
// A frame pointer set below the frame's top, `this` spilled above it.
__declspec(allocate(".text$uht")) const std::uint8_t kFrameBelowTop[] = {
    0x55,                    // push ebp
    0x8D, 0x6C, 0x24, 0xF0,  // lea ebp, [esp-0x10]
    0x83, 0xEC, 0x20,        // sub esp, 0x20
    0x89, 0x4D, 0x04,        // mov [ebp+4], ecx
    0x33, 0xC9,              // xor ecx, ecx
    0x8B, 0x4D, 0x04,        // mov ecx, [ebp+4]
    0x8B, 0x11,              // mov edx, [ecx]
    0xFF, 0x52, 0x20,        // call [edx+0x20]
    0x83, 0xC4, 0x20,        // add esp, 0x20
    0x5D,                    // pop ebp
    0xC3,                    // ret
};

// `this` kept in ebp.
__declspec(allocate(".text$uht")) const std::uint8_t kThisInEbp[] = {
    0x55,              // push ebp
    0x8B, 0xE9,        // mov ebp, ecx
    0x8B, 0x45, 0x00,  // mov eax, [ebp+0]
    0x6A, 0x00,        // push 0
    0x8B, 0xCD,        // mov ecx, ebp
    0xFF, 0x50, 0x18,  // call [eax+0x18]
    0x5D,              // pop ebp
    0xC2, 0x04, 0x00,  // ret 4
};

// The 2004 branch's IsCursorVisible: `return currentCursor != dc_none;`
// with the field loaded into a register (Bloodlines' vguimatsurface slot 55;
// the offset is made up).
__declspec(allocate(".text$uht")) const std::uint8_t kCursorLoaded[] = {
    0x8B, 0x91, 0x5C, 0x01, 0x00, 0x00,  // mov edx, dword ptr [ecx+0x15c]
    0x83, 0xFA, 0x01,                    // cmp edx, 1
    0x0F, 0x95, 0xC0,                    // setne al
    0xC3,                                // ret
    0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC,  // int3 padding
};
// The same load and compare answering the opposite question.
__declspec(allocate(".text$uht")) const std::uint8_t kCursorLoadedSetEqual[] = {
    0x8B, 0x91, 0x5C, 0x01, 0x00, 0x00,  // mov edx, dword ptr [ecx+0x15c]
    0x83, 0xFA, 0x01,                    // cmp edx, 1
    0x0F, 0x94, 0xC0,                    // sete al
    0xC3,                                // ret
    0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC,  // int3 padding
};

// IVEngineClient methods in the 2004 branch's shapes.
volatile int g_signon2004 = 0, g_localIndex2004 = 0, g_maxClients2004 = 1, g_otherCount2004 = 0;
__declspec(naked) void IsInGame2004() {
    __asm {
        cmp dword ptr [g_signon2004], 4
        sete al
        ret
    }
}
__declspec(naked) void OtherIsInGame2004() {
    __asm {
        cmp dword ptr [g_otherCount2004], 4
        sete al
        ret
    }
}
__declspec(naked) void GetLocalPlayer2004() {
    __asm {
        mov eax, dword ptr [g_localIndex2004]
        inc eax
        ret
    }
}
__declspec(naked) void GetMaxClients2004() {
    __asm {
        mov eax, dword ptr [g_maxClients2004]
        ret
    }
}
__declspec(naked) void GetOtherCount2004() {
    __asm {
        mov eax, dword ptr [g_otherCount2004]
        ret
    }
}
// A player index checked against the slot count.
__declspec(naked) void ChecksPlayerIndex2004() {
    __asm {
        mov ecx, dword ptr [esp + 4]
        cmp ecx, dword ptr [g_maxClients2004]
        setl al
        ret 4
    }
}


// Later branches' getters reach the client state through a call.
std::uint8_t g_clientState[0x200] = {};
__declspec(naked) void BaseLocalClient() {
    __asm {
        mov eax, offset g_clientState
        ret
    }
}
__declspec(naked) void LocalClientOf() {
    __asm {
        mov eax, offset g_clientState
        add eax, 0
        ret
    }
}
__declspec(naked) void GetMaxClientsByCall() {
    __asm {
        call BaseLocalClient
        mov eax, dword ptr [eax + 0x158]
        ret
    }
}
__declspec(naked) void GetSignonByCall() {
    __asm {
        call BaseLocalClient
        mov eax, dword ptr [eax + 0x68]
        ret
    }
}
__declspec(naked) void GetLocalPlayerByCall() {
    __asm {
        push -1
        call LocalClientOf
        mov eax, dword ptr [eax + 0xd8]
        add esp, 4
        inc eax
        ret
    }
}
__declspec(naked) void GetOtherPlusOne() {
    __asm {
        mov eax, dword ptr [g_otherCount2004]
        inc eax
        ret
    }
}
__declspec(naked) void ChecksPlayerIndexByCall() {
    __asm {
        push esi
        mov esi, dword ptr [esp + 8]
        dec esi
        call BaseLocalClient
        cmp esi, dword ptr [eax + 0x158]
        setl al
        pop esi
        ret 4
    }
}

// CStaticPropMgr::IsStaticProp(IHandleEntity*) in three shapes:
// GetRefEHandle called through the vtable or a register, the handle masked
// and compared, or one bit tested.
__declspec(naked) void IsStaticPropMasked() {
    __asm {
        mov ecx, dword ptr [esp + 4]
        mov eax, dword ptr [ecx]
        call dword ptr [eax + 8]
        mov eax, dword ptr [eax]
        and eax, 0xFFFFF000
        cmp eax, 0x40000000
        sete al
        ret 4
    }
}
__declspec(naked) void IsStaticPropThroughRegister() {
    __asm {
        push esi
        mov esi, dword ptr [esp + 8]
        mov eax, dword ptr [esi]
        mov edx, dword ptr [eax + 8]
        mov ecx, esi
        call edx
        mov eax, dword ptr [eax]
        and eax, 0xFFFF0000
        cmp eax, 0x40000000
        sete al
        pop esi
        ret 4
    }
}
__declspec(naked) void IsStaticPropBit() {
    __asm {
        mov ecx, dword ptr [esp + 4]
        mov eax, dword ptr [ecx]
        call dword ptr [eax + 4]
        test dword ptr [eax], 0x40000000
        setne al
        ret 4
    }
}
// A call at a negative displacement names no slot.
__declspec(naked) void IsStaticPropNegative() {
    __asm {
        mov ecx, dword ptr [esp + 4]
        mov eax, dword ptr [ecx]
        call dword ptr [eax - 4]
        test eax, 0x40000000
        setne al
        ret 4
    }
}
__declspec(naked) void CallsTwice() {
    __asm {
        mov ecx, dword ptr [esp + 4]
        mov eax, dword ptr [ecx]
        call dword ptr [eax + 8]
        mov ecx, dword ptr [esp + 4]
        mov eax, dword ptr [ecx]
        call dword ptr [eax + 4]
        and eax, 0xFFFFF000
        cmp eax, 0x40000000
        sete al
        ret 4
    }
}

// IClientEntityList's lookups, one of the FromHandle ones calling through a
// register, and NumberOfEntities(bool) beside them.
__declspec(naked) void ListNetworkable() {
    __asm {
        push ebp
        mov ebp, esp
        mov eax, dword ptr [ebp + 8]
        mov eax, dword ptr [ecx + eax * 8 + 0x28]
        pop ebp
        ret 4
    }
}
__declspec(naked) void ListNetworkableFromHandle() {
    __asm {
        push ebp
        mov ebp, esp
        mov eax, dword ptr [ebp + 8]
        push ecx
        mov edx, esp
        mov dword ptr [edx], eax
        mov eax, dword ptr [ecx]
        call dword ptr [eax + 8]
        mov ecx, eax
        test ecx, ecx
        je none
        mov eax, dword ptr [ecx]
        call dword ptr [eax + 0x10]
        pop ebp
        ret 4
    none:
        xor eax, eax
        pop ebp
        ret 4
    }
}
__declspec(naked) void ListUnknownFromHandle() {
    __asm {
        mov eax, dword ptr [esp + 4]
        and eax, 0xFFF
        mov eax, dword ptr [ecx + eax * 8]
        ret 4
    }
}
__declspec(naked) void ListEntity() {
    __asm {
        push ebp
        mov ebp, esp
        mov eax, dword ptr [ebp + 8]
        mov ecx, dword ptr [ecx + eax * 8]
        test ecx, ecx
        je none
        mov eax, dword ptr [ecx]
        call dword ptr [eax + 0x18]
        pop ebp
        ret 4
    none:
        xor eax, eax
        pop ebp
        ret 4
    }
}
__declspec(naked) void ListEntityFromHandle() {
    __asm {
        push ebp
        mov ebp, esp
        mov edx, dword ptr [ebp + 8]
        push ecx
        mov eax, esp
        mov dword ptr [eax], edx
        mov eax, dword ptr [ecx]
        mov edx, dword ptr [eax + 8]
        call edx
        test eax, eax
        je none
        mov edx, dword ptr [eax]
        mov ecx, eax
        mov eax, dword ptr [edx + 0x18]
        call eax
        pop ebp
        ret 4
    none:
        xor eax, eax
        pop ebp
        ret 4
    }
}
__declspec(naked) void ListNumberOfEntities() {
    __asm {
        cmp byte ptr [esp + 4], 1
        mov eax, dword ptr [ecx + 0x18]
        ret 4
    }
}
// GetClientEntity testing the entry for null before it calls through it.
__declspec(naked) void ListEntityNullFirst() {
    __asm {
        mov eax, dword ptr [esp + 4]
        mov eax, dword ptr [ecx + eax * 8]
        test eax, eax
        jne has
        ret 4
    has:
        mov edx, dword ptr [eax]
        mov ecx, eax
        call dword ptr [edx + 0x18]
        ret 4
    }
}

// IEngineTrace::TraceRay(ray, mask, filter, trace) reading its trace_t:
// startsolid and allsolid as bytes, fraction and the end after it as floats,
// once through a register and once through a local it was stored in.
__declspec(naked) void TraceRayReads() {
    __asm {
        push ebp
        mov ebp, esp
        push esi
        mov esi, dword ptr [ebp + 0x14]
        cmp byte ptr [esi + 0x36], 0
        mov al, byte ptr [esi + 0x37]
        test al, al
        jne solid
        fld dword ptr [esi + 0x2c]
        fstp st(0)
    solid:
        movss xmm0, dword ptr [esi + 0x38]
        pop esi
        pop ebp
        ret 0x10
    }
}
__declspec(naked) void TraceRayThroughLocal() {
    __asm {
        push ebp
        mov ebp, esp
        sub esp, 8
        mov eax, dword ptr [ebp + 0x14]
        mov dword ptr [ebp - 4], eax
        call BaseLocalClient
        mov ecx, dword ptr [ebp - 4]
        movzx edx, byte ptr [ecx + 0x37]
        movss xmm0, dword ptr [ecx + 0x2c]
        mov esp, ebp
        pop ebp
        ret 0x10
    }
}
// The stack realigned with the arguments reached through ebx, the trace kept
// in esi across a test of al with an immediate (a one-time guard), which
// writes no register.
__declspec(naked) void TraceRayAligned() {
    __asm {
        push ebx
        mov ebx, esp
        sub esp, 8
        and esp, 0xfffffff0
        add esp, 4
        push ebp
        mov ebp, esp
        push esi
        mov esi, dword ptr [ebx + 0x14]
        mov eax, dword ptr [ebx + 8]
        test al, 1
        jne guarded
        test eax, 0x100
    guarded:
        cmp byte ptr [esi + 0x37], 0
        movss xmm0, dword ptr [esi + 0x2c]
        pop esi
        mov esp, ebp
        pop ebp
        mov esp, ebx
        pop ebx
        ret 0x10
    }
}
// The 2004 branch's shape: no frame pointer, a call on the filter whose
// code is not known, and the trace handed to a method of `this`'s own
// vtable that reads it.
__declspec(naked) void OwnClip() {
    __asm {
        mov eax, dword ptr [esp + 8]
        fld dword ptr [eax + 0x2c]
        fstp st(0)
        mov cl, byte ptr [eax + 0x37]
        mov cl, byte ptr [eax + 0x36]
        ret 8
    }
}
__declspec(naked) void TraceRayOwnClip() {
    __asm {
        sub esp, 0x20
        push ebx
        push ebp
        mov ebp, ecx
        mov ecx, dword ptr [esp + 0x34]
        mov eax, dword ptr [ecx]
        call dword ptr [eax + 4]
        mov ebx, dword ptr [esp + 0x38]
        push ebx
        push 0
        mov edx, dword ptr [ebp]
        mov ecx, ebp
        call dword ptr [edx + 4]
        pop ebp
        pop ebx
        add esp, 0x20
        ret 0x10
    }
}
__declspec(naked) void TraceRayNoFloat() {
    __asm {
        mov eax, dword ptr [esp + 0x10]
        mov al, byte ptr [eax + 0x37]
        ret 0x10
    }
}
// startsolid only written (setne into the trace), allsolid read before it.
__declspec(naked) void TraceRayStartSolidWritten() {
    __asm {
        mov eax, dword ptr [esp + 0x10]
        cmp byte ptr [eax + 0x36], 0
        setne byte ptr [eax + 0x37]
        fld dword ptr [eax + 0x2c]
        fstp st(0)
        ret 0x10
    }
}
// fraction copied as an integer, so the highest float read below startsolid
// is the end position's.
__declspec(naked) void TraceRayFractionCopied() {
    __asm {
        mov eax, dword ptr [esp + 0x10]
        mov edx, dword ptr [eax + 0x2c]
        mov cl, byte ptr [eax + 0x37]
        fld dword ptr [eax + 0x14]
        fstp st(0)
        ret 0x10
    }
}

// The screen's width and height side by side, and their getters, as
// Bloodlines' CTargeted::Paint reads them.
volatile int g_screenSize[2] = {1920, 1080};
volatile int g_paintedAt[2] = {};
__declspec(noinline) int ScreenWide() { return g_screenSize[0]; }
__declspec(noinline) int ScreenTall() { return g_screenSize[1]; }
}  // namespace

class CTargeted {
public:
    virtual ~CTargeted() = default;
    virtual void Paint() {
        g_paintedAt[0] = ScreenWide() / 2;
        g_paintedAt[1] = ScreenTall() / 2;
    }
    virtual void PaintHalf() { g_paintedAt[0] = ScreenWide() / 4; }
};

// Portal's and Portal 2's HUD as FindQuickInfo and FindPaintedCrosshair read
// it: CHudCrosshair's Paint asks GetDrawPosition (Portal), traces with
// MASK_SHOT itself and centres on the width and height getters (Portal 2), and
// CHUDQuickInfo's and CHudPortalCrosshair's, in the same slot, centre on those
// getters, which both call GetScreenSize.
namespace {
volatile int g_hudPainted[4] = {};
volatile std::uint32_t g_hudMask = 0;
__declspec(noinline) int HudScreenSize(int axis) { return g_screenSize[axis]; }
__declspec(noinline) int HudWide() { return HudScreenSize(0); }
__declspec(noinline) int HudTall() { return HudScreenSize(1); }
__declspec(noinline) void HudDrawPosition(volatile int* x) { *x = g_screenSize[0] / 2; }
}  // namespace

class HudPanel {
public:
    virtual ~HudPanel() = default;
    virtual void Paint() {}
};
class CHudCrosshair : public HudPanel {
public:
    void Paint() override {
        HudDrawPosition(&g_hudPainted[0]);
        g_hudMask = 0x46004003;
        g_hudPainted[3] = HudWide() + HudTall();
    }
};
class CHUDQuickInfo : public HudPanel {
public:
    void Paint() override { g_hudPainted[1] = HudWide() / 2 + HudTall() / 2; }
};
class CHudPortalCrosshair : public HudPanel {
public:
    void Paint() override { g_hudPainted[2] = HudWide() / 2 - HudTall() / 2; }
};

namespace {

#endif

Va At(const void* p) { return reinterpret_cast<Va>(p); }

#ifndef _WIN64

// Whether `f` throws with `says` in its message.
bool ThrowsSaying(const std::function<void()>& f, const char* says) {
    try {
        f();
    } catch (const std::exception& e) {
        return std::string(e.what()).find(says) != std::string::npos;
    }
    return false;
}

// vgui::Panel's field getters as FieldGetters reads them: GetVPanel in
// Portal's client.dll is `mov eax, [ecx+0x50]; ret`.
__declspec(allocate(".text$uht")) const std::uint8_t kGetterNear[] = {0x8B, 0x41, 0x50, 0xC3, 0xCC, 0xCC, 0xCC, 0xCC};
__declspec(allocate(".text$uht")) const std::uint8_t kGetterFar[] = {0x8B, 0x81, 0x58, 0x01, 0x00, 0x00, 0xC3, 0xCC};
// Loads the field and goes on (inc eax): no plain getter.
__declspec(allocate(".text$uht")) const std::uint8_t kGetterAndMore[] = {0x8B, 0x41, 0x2C, 0x40, 0xC3, 0xCC, 0xCC, 0xCC};
// Reads through edx, not `this`.
__declspec(allocate(".text$uht")) const std::uint8_t kGetterOfOther[] = {0x8B, 0x42, 0x2C, 0xC3, 0xCC, 0xCC, 0xCC, 0xCC};

void TestFieldGetters() {
    std::printf("-- field getters\n");
    const Image self(reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr)));
    CHECK((FieldGetters(self, {At(kGetterAndMore), At(kGetterNear), At(kGetterOfOther), At(kGetterFar), At(kGetterNear)}) ==
           std::vector<std::int32_t>{0x50, 0x158}));
    CHECK(FieldGetters(self, {At(kGetterAndMore), At(kGetterOfOther)}).empty());
}

void TestShapes() {
    std::printf("-- IsCursorVisible and the stored argument, by shape\n");
    const Image self(reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr)));
    CHECK(FindCursorVisible(self, {At(kCursorLikeWithArgument), At(kCursorVisible)}) == 1);
    CHECK(FindCursorVisible(self, {At(kCursorVisible), At(kCursorVisible)}) == -1);
    CHECK(FindCursorVisible(self, {At(kCursorLikeWithArgument), At(kStoresArgument)}) == -1);
    CHECK(StoredArgumentField(self, At(kStoresArgument)) == 8);
    CHECK(StoredArgumentField(self, At(kLoadsArgumentElsewhere)) == 0);
    CHECK(StoredArgumentField(self, At(kCursorVisible)) == 0);
    CHECK(StoredArgumentField(self, At(kStoresShortArgument)) == 0);
    CHECK(StoredArgumentField(self, At(kStoresArgumentElsewhereObject)) == 0);
    CHECK(FindCursorVisible(self, {At(kStubThenCursor.stub), At(kStubThenCursor.cursor)}) == 1);
    // The 2004 branch's shape, taken only where no method has the later one.
    CHECK(FindCursorVisible(self, {At(kCursorLikeWithArgument), At(kCursorLoaded)}) == 1);
    CHECK(FindCursorVisible(self, {At(kCursorLoaded), At(kCursorVisible)}) == 1);
    CHECK(FindCursorVisible(self, {At(kCursorLoaded), At(kCursorLoaded)}) == -1);
    CHECK(FindCursorVisible(self, {At(kCursorLoadedSetEqual), At(kReturnsZero)}) == -1);
}

void TestEngineClient2004() {
    std::printf("-- the 2004 branch's engine client methods, by shape\n");
    const Image self(reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr)));
    const auto at = [](void (*f)()) { return At(reinterpret_cast<const void*>(f)); };
    std::vector<Va> methods(kEngineClientSlots, At(kReturnsZero));
    methods[13] = at(&GetLocalPlayer2004);
    methods[20] = at(&GetOtherCount2004);
    methods[30] = at(&GetMaxClients2004);
    methods[40] = at(&ChecksPlayerIndex2004);
    methods[57] = at(&IsInGame2004);
    const EngineClientMethods m = FindEngineClientMethods(self, methods, kEngineClient2004);
    CHECK(m.inGameSlot == 57);
    CHECK(m.isInGame == at(&IsInGame2004));
    CHECK(m.getMaxClients == at(&GetMaxClients2004));
    CHECK(m.getLocalPlayer == at(&GetLocalPlayer2004));
    // Past the slots a signon test is looked for in, still found.
    methods[57] = At(kReturnsZero), methods[100] = at(&IsInGame2004);
    CHECK(FindEngineClientMethods(self, methods, kEngineClient2004).inGameSlot == 100);
    // Two IsInGame shapes cannot be told apart.
    methods[101] = at(&OtherIsInGame2004);
    CHECK(ThrowsSaying([&] { FindEngineClientMethods(self, methods, kEngineClient2004); }, "2 methods are shaped like the 2004 branch's IsInGame"));
    methods[101] = At(kReturnsZero);
    // Only the 2004 interface is read so.
    CHECK(ThrowsSaying([&] { FindEngineClientMethods(self, methods, "VEngineClient015"); }, "VEngineClient015 has no single method"));
    // With no player index checked against it, no getter is GetMaxClients.
    methods[40] = At(kReturnsZero);
    CHECK(ThrowsSaying([&] { FindEngineClientMethods(self, methods, kEngineClient2004); }, "0 methods return a global or a field of what a call returns that another method compares"));
}

void TestEngineClientGetters() {
    std::printf("-- IVEngineClient's GetLocalPlayer and GetMaxClients, by shape\n");
    const Image self(reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr)));
    const auto at = [](void (*f)()) { return At(reinterpret_cast<const void*>(f)); };
    std::vector<Va> methods(40, At(kReturnsZero));
    methods[3] = at(&ChecksPlayerIndexByCall);
    methods[12] = at(&GetLocalPlayerByCall);
    methods[14] = at(&GetSignonByCall);
    methods[20] = at(&GetMaxClientsByCall);
    methods[21] = at(&GetOtherCount2004);
    std::string why;
    EngineClientGetters g = FindEngineClientGetters(self, methods, why);
    CHECK(g.getMaxClients == at(&GetMaxClientsByCall));
    CHECK(g.getLocalPlayer == at(&GetLocalPlayerByCall));
    // Slots play no part.
    std::swap(methods[12], methods[33]);
    std::swap(methods[20], methods[7]);
    g = FindEngineClientGetters(self, methods, why);
    CHECK(g.getMaxClients == at(&GetMaxClientsByCall) && g.getLocalPlayer == at(&GetLocalPlayerByCall));
    // The global form sits beside the call form; only the compared source is GetMaxClients.
    methods[30] = at(&GetMaxClients2004);
    g = FindEngineClientGetters(self, methods, why);
    CHECK(g.getMaxClients == at(&GetMaxClientsByCall));
    methods[31] = at(&ChecksPlayerIndex2004);
    CHECK(!FindEngineClientGetters(self, methods, why).getMaxClients);
    CHECK(why.find("2 methods return a global or a field") != std::string::npos);
    methods[30] = methods[31] = At(kReturnsZero);
    // Two plus-one getters cannot be told apart.
    methods[35] = at(&GetOtherPlusOne);
    CHECK(!FindEngineClientGetters(self, methods, why).getLocalPlayer);
    CHECK(why.find("2 methods load a global or a field of what a call returns and return one more") != std::string::npos);
    methods[35] = At(kReturnsZero);
    // Nothing compares a player index with it: no GetMaxClients.
    methods[3] = At(kReturnsZero);
    CHECK(!FindEngineClientGetters(self, methods, why).getMaxClients);
    CHECK(why.find("0 methods return") != std::string::npos);
}

void TestStaticPropTest() {
    std::printf("-- CStaticPropMgr::IsStaticProp's handle test, by shape\n");
    const Image self(reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr)));
    const auto at = [](void (*f)()) { return At(reinterpret_cast<const void*>(f)); };
    std::optional<StaticPropTest> t = ReadStaticPropTest(self, at(&IsStaticPropMasked));
    CHECK(t && t->refHandleSlot == 2 && t->mask == 0xFFFFF000 && t->value == 0x40000000);
    t = ReadStaticPropTest(self, at(&IsStaticPropThroughRegister));
    CHECK(t && t->refHandleSlot == 2 && t->mask == 0xFFFF0000 && t->value == 0x40000000);
    t = ReadStaticPropTest(self, at(&IsStaticPropBit));
    CHECK(t && t->refHandleSlot == 1 && t->mask == 0x40000000 && t->value == 0x40000000);
    CHECK(!ReadStaticPropTest(self, at(&CallsTwice)));
    CHECK(!ReadStaticPropTest(self, at(&IsStaticPropNegative)));
    CHECK(!ReadStaticPropTest(self, at(&GetMaxClientsByCall)));
    CHECK(!ReadStaticPropTest(self, At(kReturnsZero)));
}

void TestEntityList() {
    std::printf("-- IClientEntityList's lookups, by shape\n");
    const Image self(reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr)));
    const auto at = [](void (*f)()) { return At(reinterpret_cast<const void*>(f)); };
    std::vector<Va> list = {at(&ListNetworkable),      at(&ListNetworkableFromHandle), at(&ListUnknownFromHandle),
                            at(&ListEntity),           at(&ListEntityFromHandle),      at(&ListNumberOfEntities),
                            At(kReturnsZero),          at(&ListNumberOfEntities),      At(kReturnsZero)};
    std::string why;
    EntityListMethods m = FindEntityListMethods(self, list, why);
    CHECK(m.networkable == 0 && m.networkableFromHandle == 1 && m.unknownFromHandle == 2 && m.entity == 3 && m.entityFromHandle == 4);
    // In another order, UnknownFromHandle where the FromHandle lookups call it.
    std::vector<Va> moved = {at(&ListEntityFromHandle), at(&ListEntity), at(&ListUnknownFromHandle), at(&ListNetworkableFromHandle),
                             at(&ListNetworkable)};
    m = FindEntityListMethods(self, moved, why);
    CHECK(m.networkable == 4 && m.networkableFromHandle == 3 && m.unknownFromHandle == 2 && m.entity == 1 && m.entityFromHandle == 0);
    // The FromHandle lookups call slot 2, which must be UnknownFromHandle's shape.
    std::swap(moved[2], moved[1]);
    CHECK(FindEntityListMethods(self, moved, why).entity < 0);
    CHECK(why.find("not a method taking one argument that makes no call") != std::string::npos);
    // Without GetClientEntity the entity lookup by handle cannot be told from the networkable one.
    list[3] = At(kReturnsZero);
    CHECK(FindEntityListMethods(self, list, why).entity < 0);
    CHECK(why.find("0 methods taking one argument make one call") != std::string::npos);
    // GetClientEntity that tests the entry for null first is still the one that calls through it.
    list[3] = at(&ListEntityNullFirst);
    m = FindEntityListMethods(self, list, why);
    CHECK(m.networkable == 0 && m.entity == 3 && m.entityFromHandle == 4);
}

void TestTraceLayout() {
    std::printf("-- trace_t's fraction and startsolid, from what TraceRay reads\n");
    const Image self(reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr)));
    const auto at = [](void (*f)()) { return At(reinterpret_cast<const void*>(f)); };
    const ArgumentReads reads = ReadArguments(self, at(&TraceRayReads), 4, {});
    CHECK(reads.bytes.count(kTraceRayTrace) && reads.bytes.at(kTraceRayTrace) == std::set<std::int32_t>({0x36, 0x37}));
    CHECK(reads.floats.count(kTraceRayTrace) && reads.floats.at(kTraceRayTrace) == std::set<std::int32_t>({0x2C, 0x38}));
    CHECK(!reads.bytes.count(kTraceRayRay));
    std::string why;
    std::optional<TraceLayout> layout = TraceLayoutOf(reads, why);
    CHECK(layout && layout->fraction == 0x2C && layout->startSolid == 0x37);
    layout = TraceLayoutOf(ReadArguments(self, at(&TraceRayThroughLocal), 4, {}), why);
    CHECK(layout && layout->fraction == 0x2C && layout->startSolid == 0x37);
    CHECK(!TraceLayoutOf(ReadArguments(self, at(&TraceRayNoFloat), 4, {}), why));
    CHECK(why.find("touches no float of its trace_t below") != std::string::npos);
    layout = TraceLayoutOf(ReadArguments(self, at(&TraceRayAligned), 4, {}), why);
    CHECK(layout && layout->fraction == 0x2C && layout->startSolid == 0x37);
    // Read in a method of its own vtable, which only that vtable finds.
    const std::vector<Va> own = {At(kReturnsZero), at(&OwnClip)};
    layout = TraceLayoutOf(ReadArguments(self, at(&TraceRayOwnClip), 4, own), why);
    CHECK(layout && layout->fraction == 0x2C && layout->startSolid == 0x37);
    CHECK(!TraceLayoutOf(ReadArguments(self, at(&TraceRayOwnClip), 4, {}), why));
    // startsolid only written is still startsolid.
    layout = TraceLayoutOf(ReadArguments(self, at(&TraceRayStartSolidWritten), 4, {}), why);
    CHECK(layout && layout->fraction == 0x2C && layout->startSolid == 0x37);
    // fraction copied as an integer leaves an earlier float, 0x23 short of startsolid: refused.
    CHECK(!TraceLayoutOf(ReadArguments(self, at(&TraceRayFractionCopied), 4, {}), why));
    CHECK(why.find("not an aligned float and the byte 11 past it") != std::string::npos);
    // A layout not found is a reason, not a throw, so only the traces go off.
    why.clear();
    CHECK(!FindTraceLayout(self, at(&TraceRayFractionCopied), {}, why));
    CHECK(why.find("TraceRay at ") == 0);
    layout = FindTraceLayout(self, at(&TraceRayStartSolidWritten), {}, why);
    CHECK(layout && layout->fraction == 0x2C && layout->startSolid == 0x37);
}

void TestTargetedCrosshair() {
    std::printf("-- CTargeted::Paint and the screen size getters\n");
    // Used through a pointer so its vtable is kept.
    static CTargeted targeted;
    CTargeted* volatile panel = &targeted;
    panel->Paint();
    CHECK(g_paintedAt[0] == 960 && g_paintedAt[1] == 540);
    const Image self(reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr)));
    std::string why;
    const TargetedCrosshair found = FindTargetedCrosshair(self, why);
    CHECK(why.empty());
    const std::vector<Va> tables = self.Vtables(".?AVCTargeted@@");
    CHECK(tables.size() == 1);
    if (tables.size() != 1) return;
    const std::vector<Va> methods = self.Methods(tables[0], 8);
    CHECK(methods.size() >= 3);
    if (methods.size() < 3) return;
    CHECK(found.paint == methods[1]);
    CHECK(found.sizeGetters[0] == At(reinterpret_cast<const void*>(&ScreenWide)));
    CHECK(found.sizeGetters[1] == At(reinterpret_cast<const void*>(&ScreenTall)));
}

void TestPortalCrosshair() {
    std::printf("-- CHUDQuickInfo's and CHudPortalCrosshair's Paints beside GetDrawPosition\n");
    // Used through pointers so their vtables are kept.
    static CHudCrosshair crosshair;
    static CHUDQuickInfo quick;
    static CHudPortalCrosshair portal;
    HudPanel* volatile panels[] = {&crosshair, &quick, &portal};
    for (HudPanel* panel : panels) panel->Paint();
    CHECK(g_hudPainted[0] == 960 && g_hudPainted[1] == 1500 && g_hudPainted[2] == 420 && g_hudPainted[3] == 3000 && g_hudMask == kShotMask);
    const Image self(reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr)));
    const auto paintOf = [&](const char* rtti) -> Va {
        const std::vector<Va> tables = self.Vtables(rtti);
        CHECK(tables.size() == 1);
        if (tables.size() != 1) return 0;
        const std::vector<Va> methods = self.Methods(tables[0], 4);
        CHECK(methods.size() >= 2);
        return methods.size() >= 2 ? methods[1] : 0;
    };
    std::string why;
    const PaintedCrosshair found = FindQuickInfo(self, At(reinterpret_cast<const void*>(&HudDrawPosition)), why);
    CHECK(why.empty());
    CHECK(found.getScreenSize == At(reinterpret_cast<const void*>(&HudScreenSize)));
    CHECK(found.paints.size() == 2);
    if (found.paints.size() != 2) return;
    CHECK(found.paints[0].what == "CHUDQuickInfo::Paint" && found.paints[0].method == paintOf(".?AVCHUDQuickInfo@@"));
    CHECK(found.paints[1].what == "CHudPortalCrosshair::Paint" && found.paints[1].method == paintOf(".?AVCHudPortalCrosshair@@"));
    CHECK(found.missed.empty() && found.panel.method == paintOf(".?AVCHudCrosshair@@"));

    const PaintedCrosshair painted = FindPaintedCrosshair(self, why);
    CHECK(why.empty() && painted.missed.empty());
    CHECK(painted.getScreenSize == found.getScreenSize);
    CHECK(painted.paints.size() == 3);
    if (painted.paints.size() != 3) return;
    CHECK(painted.panel.method == painted.paints[0].method && painted.panel.vtable == painted.paints[0].vtable);
    CHECK(painted.paints[0].what == "CHudCrosshair::Paint" && painted.paints[0].method == paintOf(".?AVCHudCrosshair@@"));
    CHECK(painted.paints[1].method == found.paints[0].method && painted.paints[2].method == found.paints[1].method);
}

void TestThrough() {
    std::printf("-- through an incremental link's thunks\n");
    const Image self(reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr)));
    const auto* t = reinterpret_cast<const std::uint8_t*>(&IltThunks);
    const auto* lone = reinterpret_cast<const std::uint8_t*>(&LoneJump);
    // As the assembler wrote them: jmp rel32, and no jump 5 bytes either side of the lone one.
    const auto* two = reinterpret_cast<const std::uint8_t*>(&TwoJumps) + 5;
    CHECK(t[0] == 0xE9 && t[5] == 0xE9 && t[10] == 0xE9);
    CHECK(two[0] == 0xE9 && two[5] == 0xE9 && two[-5] == 0xCC && two[10] == 0xCC);
    CHECK(lone[0] == 0xE9 && lone[5] != 0xE9 && lone[-5] != 0xE9);
    const Va active = At(reinterpret_cast<const void*>(&ForwardsToActive));
    CHECK(self.Through(At(t)) == active);
    CHECK(self.Through(At(t + 5)) == At(reinterpret_cast<const void*>(&ForwardsToSlot6)));
    CHECK(self.Through(At(t + 10)) == At(reinterpret_cast<const void*>(&OtherForwardsToActive)));
    CHECK(self.Through(At(two)) == At(two));
    CHECK(self.Through(At(two + 5)) == At(two + 5));
    CHECK(self.Through(At(lone)) == At(lone));
    CHECK(self.Through(At(kReturnsZero)) == At(kReturnsZero));
    // A walk starts at the thunk's target: a window too short to reach it from
    // the thunk still reads the target's first load.
    CHECK(WalkFunction(self, At(t), 8).immediates.count(At(const_cast<CSplitScreen**>(&g_splitScreenHolder))));
}

void TestWalk() {
    std::printf("-- walk\n");
    const Image self(reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr)));
    const Walk a = WalkFunction(self, At(kThisInRegister), sizeof(kThisInRegister));
    CHECK(a.thisCalls == std::set<std::uint32_t>{0x18});
    CHECK(a.returns == std::set<std::uint16_t>{4});
    const Walk b = WalkFunction(self, At(kThisSpilled), sizeof(kThisSpilled));
    CHECK(b.thisCalls == std::set<std::uint32_t>{0x18});
    CHECK(b.returns == std::set<std::uint16_t>{0});
    CHECK(WalkFunction(self, At(kOtherObject), sizeof(kOtherObject)).thisCalls.empty());
    const Walk d = WalkFunction(self, At(kClobberedByCall), sizeof(kClobberedByCall));
    CHECK(d.thisCalls.empty());
    CHECK(d.calls == std::set<std::uint32_t>{At(kClobberedByCall) + 7});
    const Walk e = WalkFunction(self, At(kThisInEbp), sizeof(kThisInEbp));
    CHECK(e.thisCalls == std::set<std::uint32_t>{0x18});
    CHECK(e.returns == std::set<std::uint16_t>{4});
    const Walk f = WalkFunction(self, At(kAlignedFrame), sizeof(kAlignedFrame));
    CHECK(f.thisCalls == std::set<std::uint32_t>{0x1C});
    CHECK(f.returns == std::set<std::uint16_t>{0});
    CHECK(WalkFunction(self, At(kFrameBelowTop), sizeof(kFrameBelowTop)).thisCalls == std::set<std::uint32_t>{0x20});
}

#endif

// Portal's HUDQuickInfo is 640 by 480 in its hudlayout.res, 4/3 of the screen
// height wide at 0, 0 on a proportional HUD, and its Paint centres the
// portal brackets on half of what GetScreenSize answers. `kHalf` stands for
// how far the brackets reach either side of their centre.
void TestQuickInfoPlacement() {
    std::printf("-- quick info placement and its panel's clip\n");
    constexpr int kHalf = 40;
    const auto inside = [](const PanelRect& r, int x, int y) {
        return x - kHalf >= r.x && x + kHalf <= r.x + r.wide && y - kHalf >= r.y && y + kHalf <= r.y + r.tall;
    };
    for (const int wide : {1920, 2560, 3840}) {  // 16:9, 21:9 and 32:9
        const int tall = 1080;
        const PanelRect game{0, 0, tall * 640 / 480, tall};
        const std::optional<PanelRect> grown = GrownToScreen(game, wide, tall);
        CHECK(grown && grown->x == 0 && grown->y == 0 && grown->wide == wide && grown->tall == tall);
        CHECK(!GrownToScreen(*grown, wide, tall));
        CHECK(ShiftTo(wide / 2.0, tall / 2.0, wide, tall).dx == 0 && ShiftTo(wide / 2.0, tall / 2.0, wide, tall).dy == 0);
        bool cutBefore = false, wholeAfter = true;
        for (int x = kHalf; x <= wide - kHalf; x += 7) {
            for (const int y : {kHalf, tall / 3, tall / 2, tall - kHalf}) {
                const PaintShift s = ShiftTo(x + 0.3, y - 0.3, wide, tall);
                // Where the Paint puts the centre, on half the size GetScreenSize answers.
                const int cx = (wide + 2 * s.dx) / 2, cy = (tall + 2 * s.dy) / 2;
                CHECK(std::abs(cx - x) <= 1 && std::abs(cy - y) <= 1);
                cutBefore = cutBefore || !inside(game, cx, cy);
                wholeAfter = wholeAfter && inside(*grown, cx, cy);
            }
        }
        // The game's panel cuts off brackets moved right of its edge; the grown one none on the screen.
        CHECK(cutBefore && wholeAfter);
        // 32:9: the game's panel stops short of the screen's centre.
        if (wide == 3840) CHECK(!inside(game, wide / 2, tall / 2));
    }
    // A panel already the screen's size (CHudCrosshair, which sizes itself so) stays.
    CHECK(!GrownToScreen({0, 0, 1920, 1080}, 1920, 1080));
    // A panel placed in from the corner reaches the right and bottom edges from where it is.
    const std::optional<PanelRect> inset = GrownToScreen({100, 50, 400, 300}, 1920, 1080);
    CHECK(inset && inset->x == 100 && inset->y == 50 && inset->wide == 1820 && inset->tall == 1030);
    // Only the short side grows.
    const std::optional<PanelRect> wideOnly = GrownToScreen({0, 0, 1440, 1080}, 1920, 1080);
    CHECK(wideOnly && wideOnly->wide == 1920 && wideOnly->tall == 1080);
    // A panel bigger than the screen is left as it is.
    CHECK(!GrownToScreen({0, 0, 2000, 1200}, 1920, 1080));
}

// vgui::Panel's VPANEL, found by the VPanel holding the panel back.
void TestVPanelOf() {
    std::printf("-- the panel's VPanel\n");
    constexpr Va kVPanelVtable = 0x1007EBA0;
    struct FakeVPanel {
        Va vtable = 0;
        Va fields[kVPanelFieldsSearched] = {};
    };
    alignas(16) static std::uint8_t panel[0x200] = {};
    static FakeVPanel own, other, notVPanel;
    const auto hold = [](int field, const void* what) {
        const Va v = reinterpret_cast<Va>(what);
        std::memcpy(panel + field, &v, sizeof(v));
    };
    own.vtable = other.vtable = kVPanelVtable;
    notVPanel.vtable = kVPanelVtable + 8;
    own.fields[7] = reinterpret_cast<Va>(panel);
    notVPanel.fields[3] = reinterpret_cast<Va>(panel);
    other.fields[3] = reinterpret_cast<Va>(&other);
    hold(0x28, &notVPanel);
    hold(0x40, &other);
    hold(0x50, &own);
    hold(0x58, reinterpret_cast<const void*>(0x10));  // unreadable
    std::string why;
    const std::vector<std::int32_t> fields{0x28, 0x40, 0x50, 0x58, 0x98};
    const HeldVPanel held = VPanelOf(panel, fields, {kVPanelVtable}, why);
    CHECK(held.vpanel == reinterpret_cast<Va>(&own) && held.field == 0x50);
    // Without the field that holds it, nothing.
    CHECK(VPanelOf(panel, {0x28, 0x40, 0x58}, {kVPanelVtable}, why).vpanel == 0 && why.find("none") != std::string::npos);
    // Two VPanels holding the panel back: not one.
    other.fields[5] = reinterpret_cast<Va>(panel);
    CHECK(VPanelOf(panel, fields, {kVPanelVtable}, why).vpanel == 0 && why.find("not one") != std::string::npos);
    other.fields[5] = 0;
    // A different vtable is no VPanel.
    CHECK(VPanelOf(panel, fields, {kVPanelVtable + 16}, why).vpanel == 0);
}

// A CViewSetup-sized buffer with the run at `at`, in the game's own units.
std::vector<std::uint8_t> Setup(std::size_t at) {
    std::vector<std::uint8_t> b(kViewScan, 0);
    const float run[10] = {75, 54, 120.5f, -3020, 64, 12.5f, 170, 0, 7, 28400};
    std::memcpy(b.data() + at, run, sizeof(run));
    // Width and height, as every branch keeps them.
    const int size[2] = {2560, 1440};
    std::memcpy(b.data() + 0x10, &size[0], 4);
    std::memcpy(b.data() + 0x18, &size[1], 4);
    return b;
}

void TestViewRun() {
    std::printf("-- CViewSetup run\n");
    for (std::size_t at : {0x38u, 0x68u, 0xB4u}) {
        const std::vector<std::uint8_t> b = Setup(at);
        const auto found = FindViewRun(b.data(), b.size());
        CHECK(found && *found == at);
        const SourceView v = ReadView(b.data(), ViewFields{static_cast<std::uint32_t>(at)});
        CHECK(Near(v.fov, 75) && Near(v.origin.x, 120.5) && Near(v.origin.y, -3020) && Near(v.angles.pitch, 12.5) &&
              Near(v.angles.yaw, 170));
    }
    std::vector<std::uint8_t> twice = Setup(0x38);
    std::memcpy(twice.data() + 0xB4, twice.data() + 0x38, 40);
    CHECK(!FindViewRun(twice.data(), twice.size()));
    std::vector<std::uint8_t> zFarShort = Setup(0x38);
    const float near7 = 7;
    std::memcpy(zFarShort.data() + 0x38 + 36, &near7, 4);
    CHECK(!FindViewRun(zFarShort.data(), zFarShort.size()));
    CHECK(!FindViewRun(std::vector<std::uint8_t>(kViewScan, 0).data(), kViewScan));

    std::vector<std::uint8_t> w = Setup(0x68);
    WriteView(w.data(), ViewFields{0x68}, {1, 2, 3}, {4, 5, 6});
    const SourceView after = ReadView(w.data(), ViewFields{0x68});
    CHECK(Near(after.origin.z, 3) && Near(after.angles.roll, 6) && Near(after.fov, 75));
}

void TestViewRect() {
    std::printf("-- CViewSetup rect\n");
    CHECK(FindViewRect(Setup(0x68).data()) == std::make_pair(0x10u, 0x18u));
    // INFRA keeps no unscaled copies: x, y, width, height packed.
    std::vector<std::uint8_t> packed(kViewScan, 0);
    const int size[2] = {960, 540};
    std::memcpy(packed.data() + 0x8, &size[0], 4);
    std::memcpy(packed.data() + 0xC, &size[1], 4);
    CHECK(FindViewRect(packed.data()) == std::make_pair(0x8u, 0xCu));
    // Both, or neither, read as a screen size: no rect.
    std::vector<std::uint8_t> both = Setup(0x68);
    std::memcpy(both.data() + 0x8, &size[0], 4);
    std::memcpy(both.data() + 0xC, &size[1], 4);
    CHECK(!FindViewRect(both.data()));
    // Player two's half of a split screen: y = 540 with its unscaled copy, spaced.
    std::vector<std::uint8_t> lower = Setup(0x68);
    const int y = 540, x = 0;
    std::memcpy(lower.data() + 0x0, &x, 4);
    std::memcpy(lower.data() + 0x4, &x, 4);
    std::memcpy(lower.data() + 0x8, &y, 4);
    std::memcpy(lower.data() + 0xC, &y, 4);
    std::memcpy(lower.data() + 0x14, lower.data() + 0x10, 4);
    CHECK(FindViewRect(lower.data()) == std::make_pair(0x10u, 0x18u));
    CHECK(!FindViewRect(std::vector<std::uint8_t>(kViewScan, 0).data()));
}

void TestCalibration() {
    std::printf("-- calibration\n");
    const std::vector<std::uint8_t> b = Setup(0x68);
    const std::vector<std::uint8_t> other = Setup(0x38);
    ViewCalibration c;
    for (int i = 0; i < ViewCalibration::kFrames - 1; ++i) CHECK(!c.Feed(b.data(), b.size()));
    // A frame with the run elsewhere starts the streak again.
    CHECK(!c.Feed(other.data(), other.size()));
    for (int i = 0; i < ViewCalibration::kFrames - 1; ++i) CHECK(!c.Feed(b.data(), b.size()));
    const auto settled = c.Feed(b.data(), b.size());
    CHECK(settled && settled->fov == 0x68 && settled->width == 0x10 && settled->height == 0x18);
    CHECK(c.Feed(other.data(), other.size())->fov == 0x68);

    ViewCalibration never;
    const std::vector<std::uint8_t> empty(kViewScan, 0);
    for (int i = 0; i < ViewCalibration::kGiveUp; ++i) never.Feed(empty.data(), empty.size());
    CHECK(Throws([&] { never.Feed(empty.data(), empty.size()); }));
}

void TestFrames() {
    std::printf("-- Source and neutral frames\n");
    // One unit forward and one to the left in Source is 2.54 cm forward and 2.54 cm left (negative right).
    const Vec3 n = ToNeutral(Vec3{1, 1, 1});
    CHECK(Near(n.x, 2.54) && Near(n.y, -2.54) && Near(n.z, 2.54));
    // Looking down and to the left in Source is pitch down and yaw left in the neutral frame.
    const Rot r = ToNeutral(Rot{10, 20, 5});
    CHECK(Near(r.pitch, -10) && Near(r.yaw, -20) && Near(r.roll, 5));
    const Vec3 back = ToSource(n);
    const Rot backR = ToSource(r);
    CHECK(Near(back.x, 1) && Near(back.y, 1) && Near(back.z, 1));
    CHECK(Near(backR.pitch, 10) && Near(backR.yaw, 20) && Near(backR.roll, 5));
    // The lean's way out is a unit vector in either frame; only left turns round.
    const Vec3 way = ToSourceDirection(Vec3{0.6, 0.8, 0});
    CHECK(Near(way.x, 0.6) && Near(way.y, -0.8) && Near(way.z, 0));
}

void TestModOfClient() {
    std::printf("-- the mod a client.dll belongs to\n");
    CHECK(ModOfClient(L"C:\\Steam\\steamapps\\common\\Half-Life 2\\hl2\\bin\\client.dll") == "hl2");
    CHECK(ModOfClient(L"C:/Steam/steamapps/common/Portal 2/portal2/bin/client.dll") == "portal2");
    // Garry's Mod's 64-bit build keeps it one folder further down.
    CHECK(ModOfClient(L"D:\\SteamLibrary\\steamapps\\common\\GarrysMod\\garrysmod\\bin\\win64\\client.dll") == "garrysmod");
    CHECK(ModOfClient(L"C:\\Games\\Mod\\BIN\\Win64\\client.dll") == "Mod");
    CHECK(ModOfClient(L"mod\\bin\\client.dll") == "mod");
    CHECK(Throws([] { ModOfClient(L"C:\\Steam\\steamapps\\common\\Half-Life 2\\hl2\\client.dll"); }));
    CHECK(Throws([] { ModOfClient(L"bin\\client.dll"); }));
    CHECK(Throws([] { ModOfClient(L"client.dll"); }));
    // A win64 folder that is not under bin is the mod's own name.
    CHECK(ModOfClient(L"C:\\game\\win64\\bin\\client.dll") == "win64");
    CHECK(Throws([] { ModOfClient(L"C:\\game\\win64\\client.dll"); }));
    // Vampire: The Masquerade - Bloodlines keeps it in cl_dlls, with no win64 below.
    CHECK(ModOfClient(L"D:\\SteamLibrary\\steamapps\\common\\Vampire The Masquerade - Bloodlines\\Vampire\\cl_dlls\\client.dll") == "Vampire");
    CHECK(ModOfClient(L"Vampire/CL_DLLS/client.dll") == "Vampire");
    CHECK(Throws([] { ModOfClient(L"C:\\game\\cl_dlls\\win64\\client.dll"); }));
    CHECK(Throws([] { ModOfClient(L"cl_dlls\\client.dll"); }));
    CHECK(Throws([] { ModOfClient(L"C:\\cl_dlls\\client.dll"); }));
    CHECK(Throws([] { ModOfClient(L"C:\\bin\\client.dll"); }));
}

void TestFovs() {
    std::printf("-- widened and weapon FOVs\n");
    // A 4:3 view keeps the setting; 16:9 widens 90 to about 106.26 and 75 to about 91.31.
    CHECK(Near(WidenedFov(90, 1024, 768), 90));
    CHECK(Near(WidenedFov(90, 1920, 1080), 106.2602047, 1e-6));
    CHECK(Near(WidenedFov(75, 1280, 720), 91.3085, 1e-2));
    // Ultrawide: 32:9 (5120x1440) widens 90 to about 138.89, 21:9 (3440x1440) to about 121.66.
    CHECK(Near(WidenedFov(90, 5120, 1440), 138.8879096, 1e-6));
    CHECK(Near(WidenedFov(90, 3440, 1440), 121.6647732, 1e-6));
    CHECK(Near(WidenedFov(75, 5120, 1440), 127.9096002, 1e-6));
    CHECK(Near(FovTanRatio(90, 90), 1));
    CHECK(Near(FovTanRatio(90, 54), 1.0 / std::tan(27 * 3.14159265358979323846 / 180.0)));
    CHECK(Near(FovTanRatio(106.3, 84.0), std::tan(106.3 * 3.14159265358979323846 / 360.0) / std::tan(84.0 * 3.14159265358979323846 / 360.0), 1e-12));
}

void TestMessages() {
    std::printf("-- addresses in messages\n");
    CHECK(Hex(0) == "0x0" && Hex(0x1a2b) == "0x1a2b" && Hex(0xFFFFFFFFu) == "0xffffffff");
    Walk w;
    CHECK(!Pops(w, 0));
    w.returns = {0};
    CHECK(Pops(w, 0) && !Pops(w, 4));
    w.returns = {0, 4};
    CHECK(!Pops(w, 0) && !Pops(w, 4));
}

void TestProjection() {
    std::printf("-- projection\n");
    double x = 0, y = 0;
    // Straight ahead lands in the middle.
    CHECK(Project({100, 0, 0}, {0, 0, 0}, {0, 0, 0}, 90, 1280, 720, x, y) && Near(x, 640) && Near(y, 360));
    // Source's +Y is to the left, so a point there lands left of the middle; at
    // a 90 degree FOV a point 45 degrees off lands on the edge.
    CHECK(Project({100, 100, 0}, {0, 0, 0}, {0, 0, 0}, 90, 1280, 720, x, y) && Near(x, 0) && Near(y, 360));
    CHECK(Project({100, 0, 50}, {0, 0, 0}, {0, 0, 0}, 90, 1280, 720, x, y) && Near(x, 640) && Near(y, 360 - 320));
    // Turned 90 degrees left (yaw +90), the view looks down +Y.
    CHECK(Project({0, 100, 0}, {0, 0, 0}, {0, 90, 0}, 90, 1280, 720, x, y) && Near(x, 640) && Near(y, 360));
    // Pitch is positive looking down.
    CHECK(Project({100, 0, -100}, {0, 0, 0}, {45, 0, 0}, 90, 1280, 720, x, y) && Near(x, 640) && Near(y, 360));
    CHECK(!Project({-100, 0, 0}, {0, 0, 0}, {0, 0, 0}, 90, 1280, 720, x, y));
    const Vec3 f = Forward({0, 90, 0});
    CHECK(Near(f.x, 0) && Near(f.y, 1) && Near(f.z, 0));
}

void TestWeaponPassAngles() {
    std::printf("-- weapon pass angles\n");
    constexpr double kHalf = 3.14159265358979323846 / 360.0;
    const double world = 106.3, weapon = 84.0;
    const double ratio = std::tan(world * kHalf) / std::tan(weapon * kHalf);
    const Rot clean{5, 30, 0};
    const Vec3 f = Forward(clean);
    const Vec3 aim{f.x * 1000, f.y * 1000, f.z * 1000};
    // The aim lands on the same pixel in the weapon's pass as in the world's.
    for (const Rot& posed : {Rot{5, 55, 0}, Rot{-10, 10, 8}, Rot{20, 42, -6}}) {
        const Rot w = WeaponPassAngles(clean, posed, ratio);
        double xw = 0, yw = 0, xv = 0, yv = 0;
        CHECK(Project(aim, {0, 0, 0}, posed, world, 1920, 1080, xw, yw) && Project(aim, {0, 0, 0}, w, weapon, 1920, 1080, xv, yv));
        CHECK(std::fabs(xw - xv) < 0.01 && std::fabs(yw - yv) < 0.01);
        CHECK(std::fabs(xv - 960) > 1);  // off the middle: the head is turned
    }
    // No head turn, or the same FOV: the posed view as it is.
    const Rot same = WeaponPassAngles(clean, clean, ratio);
    CHECK(Near(same.pitch, 5) && Near(same.yaw, 30) && Near(same.roll, 0));
    const Rot one = WeaponPassAngles(clean, Rot{5, 55, 3}, 1.0);
    CHECK(Near(one.pitch, 5) && Near(one.yaw, 55) && Near(one.roll, 3));
}

void TestCarryPose() {
    std::printf("-- the view model carried onto the drawn view\n");
    constexpr double kHalf = 3.14159265358979323846 / 360.0;
    const double world = 106.3, weapon = 84.0;
    const double ratio = std::tan(world * kHalf) / std::tan(weapon * kHalf);
    const Vec3 eye{120, -40, 64};
    const Rot clean{5, 30, 0};
    for (const Rot& posed : {Rot{5, 55, 0}, Rot{-10, 10, 8}, Rot{20, 42, -6}}) {
        const Rot pass = WeaponPassAngles(clean, posed, ratio);
        // A weapon 20 units ahead, down and to the right of the eye, pointing along the clean aim.
        const Vec3 f = Forward(clean);
        Vec3 origin{eye.x + f.x * 20 + 6, eye.y + f.y * 20 - 5, eye.z + f.z * 20 - 8};
        Rot angles = clean;
        const Vec3 tip0{origin.x + f.x * 15, origin.y + f.y * 15, origin.z + f.z * 15};
        double xp = 0, yp = 0, xt = 0, yt = 0;
        CHECK(Project(origin, eye, pass, weapon, 1920, 1080, xp, yp) && Project(tip0, eye, pass, weapon, 1920, 1080, xt, yt));
        CarryPose(eye, pass, eye, posed, origin, angles);
        // Drawn from the posed view, the carried weapon and its muzzle land where the pass drew them.
        const Vec3 g = Forward(angles);
        const Vec3 tip{origin.x + g.x * 15, origin.y + g.y * 15, origin.z + g.z * 15};
        double x = 0, y = 0;
        CHECK(Project(origin, eye, posed, weapon, 1920, 1080, x, y) && std::fabs(x - xp) < 0.01 && std::fabs(y - yp) < 0.01);
        CHECK(Project(tip, eye, posed, weapon, 1920, 1080, x, y) && std::fabs(x - xt) < 0.01 && std::fabs(y - yt) < 0.01);
    }
    // The same camera on both sides: nothing moves.
    Vec3 origin{1, 2, 3};
    Rot angles{10, 20, 30};
    CarryPose(eye, clean, eye, clean, origin, angles);
    CHECK(Near(origin.x, 1) && Near(origin.y, 2) && Near(origin.z, 3) && Near(angles.pitch, 10) && Near(angles.yaw, 20) &&
          Near(angles.roll, 30));
    // A camera turned 25 degrees left turns a rolled thing about the camera by as much, keeping its pitch and roll.
    origin = {eye.x + 10, eye.y, eye.z};
    angles = {0, 0, 12};
    CarryPose(eye, Rot{0, 0, 0}, eye, Rot{0, 25, 0}, origin, angles);
    CHECK(Near(origin.x, eye.x + 10 * std::cos(25 * 2 * kHalf)) && Near(origin.y, eye.y + 10 * std::sin(25 * 2 * kHalf)) &&
          Near(origin.z, eye.z) && Near(angles.pitch, 0) && Near(angles.yaw, 25) && Near(angles.roll, 12));
    origin = {1, 2, 3};
    angles = {10, 20, 30};
    // A camera moved without turning moves the thing with it.
    CarryPose(eye, clean, {eye.x + 5, eye.y, eye.z - 2}, clean, origin, angles);
    CHECK(Near(origin.x, 6) && Near(origin.y, 2) && Near(origin.z, 1) && Near(angles.yaw, 20));
}

void TestCarryViewModel() {
    std::printf("-- the view model carried with the last frame's head pose\n");
    FrameViews last{};
    last.cleanOrigin = {300, 50, 64};
    last.cleanAngles = {4, -20, 0};
    last.posedOrigin = {303, 48, 66};  // leaned and raised
    last.posedAngles = {-6, 5, 7};
    last.fov = 106.3f;
    last.fovViewmodel = 68.4f;
    last.width = 1920;
    last.height = 1080;
    // This frame's eye has walked and turned since.
    const Vec3 eye{340, 10, 70};
    const Rot eyeAngles{10, 15, 0};
    Vec3 posedOrigin = last.posedOrigin;
    Rot posedAngles = last.posedAngles;
    CarryPose(last.cleanOrigin, last.cleanAngles, eye, eyeAngles, posedOrigin, posedAngles);
    // The head stands to this eye as it stood to the last one.
    Vec3 back = posedOrigin;
    Rot backAngles = posedAngles;
    CarryPose(eye, eyeAngles, last.cleanOrigin, last.cleanAngles, back, backAngles);
    CHECK(Near(back.x, 303) && Near(back.y, 48) && Near(back.z, 66) && Near(backAngles.pitch, -6) && Near(backAngles.yaw, 5) &&
          Near(backAngles.roll, 7));
    constexpr double kHalf = 3.14159265358979323846 / 360.0;
    const Rot pass = WeaponPassAngles(eyeAngles, posedAngles, std::tan(last.fov * kHalf) / std::tan(last.fovViewmodel * kHalf));
    const Vec3 f = Forward(eyeAngles);
    Vec3 origin{eye.x + f.x * 18 + 4, eye.y + f.y * 18 - 6, eye.z + f.z * 18 - 9};
    Rot angles = eyeAngles;
    const Vec3 tip0{origin.x + f.x * 15, origin.y + f.y * 15, origin.z + f.z * 15};
    double xp = 0, yp = 0, xt = 0, yt = 0;
    CHECK(Project(origin, posedOrigin, pass, last.fovViewmodel, 1920, 1080, xp, yp) &&
          Project(tip0, posedOrigin, pass, last.fovViewmodel, 1920, 1080, xt, yt));
    CarryViewModel(last, eye, eyeAngles, origin, angles);
    // Drawn from the posed view at the weapon's FOV, it lands where the turned pass drew it.
    const Vec3 g = Forward(angles);
    const Vec3 tip{origin.x + g.x * 15, origin.y + g.y * 15, origin.z + g.z * 15};
    double x = 0, y = 0;
    CHECK(Project(origin, posedOrigin, posedAngles, last.fovViewmodel, 1920, 1080, x, y) && std::fabs(x - xp) < 0.01 &&
          std::fabs(y - yp) < 0.01);
    CHECK(Project(tip, posedOrigin, posedAngles, last.fovViewmodel, 1920, 1080, x, y) && std::fabs(x - xt) < 0.01 &&
          std::fabs(y - yt) < 0.01);
    // No head pose: nothing moves.
    last.posedOrigin = last.cleanOrigin;
    last.posedAngles = last.cleanAngles;
    origin = {1, 2, 3};
    angles = {10, 20, 30};
    CarryViewModel(last, eye, eyeAngles, origin, angles);
    CHECK(Near(origin.x, 1) && Near(origin.y, 2) && Near(origin.z, 3) && Near(angles.pitch, 10) && Near(angles.yaw, 20) &&
          Near(angles.roll, 30));
}

void TestLightOnViewAxis() {
    std::printf("-- the flashlight set back along the drawn view\n");
    const Vec3 eye{100, 200, 64};
    const Vec3 view = Forward(Rot{0, 30, 0});
    const Vec3 beam = Forward(Rot{0, 45, 0});
    // Set back 60 units along its own beam: it comes to sit 60 units back along the view.
    const Vec3 game{eye.x - beam.x * 60, eye.y - beam.y * 60, eye.z - beam.z * 60};
    const Vec3 moved = LightOnViewAxis(game, beam, eye, view);
    CHECK(Near(moved.x, eye.x - view.x * 60) && Near(moved.y, eye.y - view.y * 60) && Near(moved.z, eye.z));
    // An offset across the beam (the game lowers the light below the eye) is kept.
    const Vec3 lowered{game.x, game.y, game.z - 5};
    const Vec3 movedLow = LightOnViewAxis(lowered, beam, eye, view);
    CHECK(Near(movedLow.x, moved.x) && Near(movedLow.y, moved.y) && Near(movedLow.z, eye.z - 5));
    // Not set back, or a light that is not turned: where the game put it.
    const Vec3 ahead{eye.x + beam.x * 10, eye.y + beam.y * 10, eye.z};
    const Vec3 same = LightOnViewAxis(ahead, beam, eye, view);
    CHECK(Near(same.x, ahead.x) && Near(same.y, ahead.y));
    // Pitched beam and view, the light lowered along the beam's own up: still on the view's axis, still lowered.
    const Vec3 pitchedView = Forward(Rot{10, 30, 0});
    const Vec3 pitchedBeam = Forward(Rot{20, 45, 0});
    const Vec3 beamUp = Forward(Rot{20 - 90, 45, 0});
    const Vec3 pitched{eye.x - beamUp.x * 5 - pitchedBeam.x * 60, eye.y - beamUp.y * 5 - pitchedBeam.y * 60,
                       eye.z - beamUp.z * 5 - pitchedBeam.z * 60};
    const Vec3 movedPitched = LightOnViewAxis(pitched, pitchedBeam, eye, pitchedView);
    CHECK(Near(movedPitched.x, eye.x - beamUp.x * 5 - pitchedView.x * 60) && Near(movedPitched.y, eye.y - beamUp.y * 5 - pitchedView.y * 60) &&
          Near(movedPitched.z, eye.z - beamUp.z * 5 - pitchedView.z * 60));
    const Vec3 straight{eye.x - view.x * 60, eye.y - view.y * 60, eye.z};
    const Vec3 still = LightOnViewAxis(straight, view, eye, view);
    CHECK(Near(still.x, straight.x) && Near(still.y, straight.y) && Near(still.z, straight.z));
}

// An entity as the trace filter reads it: GetRefEHandle in slot 2, then the
// fields DT_BaseEntity puts m_hOwnerEntity and m_CollisionGroup in.
struct FakeEntity {
    virtual ~FakeEntity() = default;
    virtual int Slot1() { return 1; }
    virtual const std::uint32_t* GetRefEHandle() { return &handle; }
    std::uint32_t handle = 0;
    std::uint32_t owner = 0xFFFFFFFF;
    std::int32_t group = 0;
};

void TestTraceFilter() {
    std::printf("-- which entities a trace stops at\n");
    const StaticPropTest props{2, 0xFFFFF000, 0x40000000};
    FakeEntity player, npc, grenade, debris, blocker, staticProp;
    player.handle = 0x10001;
    npc.handle = 0x20002;
    grenade.handle = 0x30003;
    grenade.owner = player.handle;
    debris.handle = 0x40004;
    debris.group = kGroupDebris;
    blocker.handle = 0x50005;
    blocker.group = kGroupDoorBlocker;
    staticProp.handle = 0x40000007;
    const auto offset = [&](const void* field) {
        return static_cast<std::uint32_t>(static_cast<const std::uint8_t*>(field) - reinterpret_cast<const std::uint8_t*>(&npc));
    };
    const EntityFields fields{offset(&npc.owner), offset(&npc.group)};
    const EntityPass pass{&player, player.handle};
    const unsigned solid = 0x0200400B;
    CHECK(HitsEntity(nullptr, solid, props, fields, pass));
    CHECK(HitsEntity(&staticProp, solid, props, fields, pass));
    CHECK(HitsEntity(&npc, solid, props, fields, pass));
    CHECK(!HitsEntity(&player, solid, props, fields, pass));
    CHECK(!HitsEntity(&grenade, kShotMask, props, fields, pass));
    CHECK(!HitsEntity(&debris, solid, props, fields, pass) && HitsEntity(&debris, kShotMask, props, fields, pass));
    CHECK(!HitsEntity(&blocker, kShotMask, props, fields, pass));
    // With no player, the world and static props only.
    CHECK(HitsEntity(nullptr, solid, props, fields, {}) && HitsEntity(&staticProp, solid, props, fields, {}));
    CHECK(!HitsEntity(&npc, solid, props, fields, {}));
    // With no static prop test, nothing but the world.
    CHECK(!HitsEntity(&npc, solid, {}, fields, pass) && HitsEntity(nullptr, solid, {}, fields, pass));
}

void TestQuaternionAxes() {
    std::printf("-- quaternion axes\n");
    Vec3 f, r, u;
    const double identity[4] = {0, 0, 0, 1};
    QuaternionAxes(identity, f, r, u);
    CHECK(Near(f.x, 1) && Near(r.y, -1) && Near(u.z, 1));
    // A quarter turn about up looks down +Y, Source's left.
    const double s = std::sqrt(0.5);
    const double left[4] = {0, 0, s, s};
    QuaternionAxes(left, f, r, u);
    CHECK(Near(f.x, 0) && Near(f.y, 1) && Near(r.x, 1) && Near(u.z, 1));
    // Axes and back give the same rotation (q or -q).
    const double n = std::sqrt(0.1 * 0.1 + 0.7 * 0.7 + 0.3 * 0.3 + 0.6 * 0.6);
    const double q[4] = {0.1 / n, -0.7 / n, 0.3 / n, 0.6 / n};
    QuaternionAxes(q, f, r, u);
    double back[4];
    AxesQuaternion(f, r, u, back);
    const double sign = back[3] * q[3] < 0 ? -1 : 1;
    for (int i = 0; i < 4; ++i) CHECK(Near(back[i] * sign, q[i]));
    // Half turns (w = 0) about each axis take the other branches.
    for (int axis = 0; axis < 3; ++axis) {
        double half[4] = {0, 0, 0, 0};
        half[axis] = 1;
        QuaternionAxes(half, f, r, u);
        AxesQuaternion(f, r, u, back);
        CHECK(Near(std::fabs(back[axis]), 1) && Near(back[3], 0));
    }
}

void TestFlashlightFollow() {
    std::printf("-- flashlight follow\n");
    // The game aims the light along the clean view; a 20 degree head turn left
    // turns it 30 degrees at 1.5.
    const Rot clean{0, 170, 0};
    Vec3 dir = Forward(clean), right{0, 0, 0}, up{0, 0, 1};
    FollowHead(clean, {0, -170, 0}, 1.5, dir, right, up);
    const Vec3 want = Forward({0, 170 + 30, 0});
    CHECK(Near(dir.x, want.x) && Near(dir.y, want.y) && Near(dir.z, want.z));
    CHECK(Near(up.z, 1));
    // No head turn leaves the light as the game aimed it, offsets and all.
    Vec3 d{0.6, 0.8, 0}, r{0.8, -0.6, 0}, u{0, 0, 1};
    FollowHead({10, 45, 0}, {10, 45, 0}, 1.5, d, r, u);
    CHECK(Near(d.x, 0.6) && Near(d.y, 0.8) && Near(r.x, 0.8) && Near(u.z, 1));
    // Pitch follows too: looking 10 down with the head 10 further down aims the light 25 down.
    Vec3 p = Forward({10, 0, 0}), pr{0, -1, 0}, pu{0, 0, 1};
    FollowHead({10, 0, 0}, {20, 0, 0}, 1.5, p, pr, pu);
    const Vec3 pw = Forward({25, 0, 0});
    CHECK(Near(p.x, pw.x) && Near(p.z, pw.z));
}

void TestProfile() {
    std::printf("-- Source profile\n");
    const Profile p = Parse(R"(
schema = 1
[game]
name = "Portal 2"
engine = "source"
mod = "portal2"
also_mod = ["portal2_dlc1"]
[gates]
game_ui = false
[position]
basis = "view"
)", "test.toml");
    CHECK(p.mods == std::vector<std::string>({"portal2", "portal2_dlc1"}));
    CHECK(!p.gameUiGate && !p.position.horizon && p.name == "Portal 2");
    CHECK(!Throws([] { Parse("schema = 1\n[gates]\ngame_ui = true\n", "t"); }));
    CHECK(!p.cursorGate && Parse("schema = 1\n[gates]\ncursor = true\n", "t").cursorGate);
    CHECK(Throws([] { Parse("schema = 1\n[gates]\ncursor = 1\n", "t"); }));
    CHECK(Throws([] { Parse("schema = 1\n[gates]\nparsued = true\n", "t"); }));
    CHECK(Throws([] { Parse("schema = 1\n[game]\nengine = \"unreal\"\n", "t"); }));
    CHECK(Throws([] { Parse("schema = 1\n[[gate]]\nkind = \"while_true\"\npath = \"pawn.m_lifeState\"\n", "t"); }));
    const Profile g = Parse("schema = 1\n[[gate]]\nkind = \"while_above\"\npath = \"local.m_lifeState\"\nvalue = 0\n", "t");
    CHECK(g.gates.size() == 1 && g.gates[0].path.root == "local" && g.gates[0].path.props == std::vector<std::string>{"m_lifeState"});
    CHECK(Parse("schema = 1\n[flashlight]\nmultiplier = 2\n", "t").lightMultiplier == 2.0);
    CHECK(!Parse("schema = 1\n", "t").lightMultiplier);
    CHECK(Throws([] { Parse("schema = 1\n[flashlight]\nmultiplier = 6\n", "t"); }));
    CHECK(Parse("schema = 1\n[reticle]\nmarker = true\n", "t").marker);
    CHECK(!Parse("schema = 1\n[reticle]\ndistance_m = 50\n", "t").marker);
    CHECK(Throws([] { Parse("schema = 1\n[reticle]\nmarker = 1\n", "t"); }));
    const Profile leanEntities = Parse("schema = 1\n[collision]\nentities = true\nradius_cm = 12\n", "t");
    CHECK(leanEntities.leanHitsEntities && leanEntities.collision.enabled && leanEntities.collision.radiusCm == 12);
    CHECK(!Parse("schema = 1\n[collision]\nradius_cm = 12\n", "t").leanHitsEntities && !p.leanHitsEntities);
    CHECK(Throws([] { Parse("schema = 1\n[collision]\nentities = 1\n", "t"); }));
    const Profile deep = Parse("schema = 1\n[stereo]\nscreen_m = 2.5\n[vr]\nscale = 1.2\noff = \"a reason\"\n", "t");
    CHECK(deep.stereo.screenM == 2.5 && deep.stereo.off.empty() && deep.vr.scale == 1.2 && deep.vr.off == "a reason");
    CHECK(p.stereo.screenM == 1 && p.vr.scale == 1 && p.stereo.off.empty() && p.vr.off.empty());
    const Profile scoped = Parse("schema = 1\n[vr]\nglass = [\"local.m_iFOV\", \"weapon.m_bZoomed\"]\nglass_cross = false\n", "t");
    CHECK(scoped.vr.glass.size() == 2 && !scoped.vr.glassCross && deep.vr.glass.empty());
    for (const bool zoomed : {false, true})
        CHECK(AllTruthy(scoped.vr.glass, [&](const Path& path) { return Reading{path.root == "local" || zoomed ? 1.0 : 0.0}; }) == zoomed);
    CHECK(!AllTruthy({}, [](const Path&) { return Reading{1.0}; }) && !AllTruthy(scoped.vr.glass, [](const Path&) { return Reading{}; }));
    const std::string glass = "schema = 1\n[vr]\nglass = [\"local.m_bZooming\"]\n";
    const Profile own = Parse(glass + "own_scope = \"weapon.m_bScope\"\n", "t");
    for (const char* up : {"", "m_bZooming", "m_bScope"})
        CHECK(LooksThrough(own.vr, [&](const Path& path) { return Reading{path.props[0] == up ? 1.0 : 0.0}; }) == (*up != 0));
    // What a patch of the game renames takes its own part of the glass along, and nothing else.
    Profile::Vr left = own.vr;
    CHECK(DropUnknownGlass(left, [](const std::string&) { return true; }).empty() && left.glass.size() == 1 && left.ownScope);
    CHECK(DropUnknownGlass(left, [](const std::string& name) { return name != "m_bZooming"; }) == std::vector<std::string>{"local.m_bZooming"});
    CHECK(left.glass.empty() && left.ownScope);
    CHECK(DropUnknownGlass(left, [](const std::string&) { return false; }) == std::vector<std::string>{"weapon.m_bScope"} && !left.ownScope);
    CHECK(own.vr.ownScope && own.vr.ownScope->root == "weapon" && !scoped.vr.ownScope);
    CHECK(Throws([] { Parse("schema = 1\n[vr]\nown_scope = \"weapon.m_bScope\"\n", "t"); }));
    CHECK(Throws([&] { Parse(glass + "own_scope = \"engine.max_clients\"\n", "t"); }));
    CHECK(Throws([] { Parse("schema = 1\n[stereo]\nscreen_m = 0\n", "t"); }));
    CHECK(Throws([] { Parse("schema = 1\n[vr]\nscale = -1\n", "t"); }));
    CHECK(Throws([] { Parse("schema = 1\n[vr]\nscale = inf\n", "t"); }));
    CHECK(Throws([] { Parse("schema = 1\n[stereo]\noff = \" \"\n", "t"); }));
    CHECK(Throws([] { Parse("schema = 1\n[vr]\nof = \"x\"\n", "t"); }));
    CHECK(Throws([] { ParsePath("local"); }));
    CHECK(Throws([] { ParsePath("local..m_x"); }));
}

// A VAC secured game's profile: the slot count gates it, and as the game crouches
// on Ctrl, every chord is Shift+Alt.
void CheckVacSecured(const Profile& p) {
    CHECK(p.anticheat == std::optional<std::vector<std::string>>(std::vector<std::string>{"vac"}));
    CHECK(!p.gates.empty() && p.gates[0].path.text == "engine.max_clients" && p.gates[0].pvp);
    for (std::size_t i = 1; i < p.gates.size(); ++i) CHECK(!p.gates[i].pvp);
    CHECK(p.zoom.base && p.zoom.base->text == "local.m_iDefaultFOV");
    for (const std::string* key : {&p.hotkeys.toggle, &p.hotkeys.cycleTrackingMode, &p.hotkeys.yawMode})
        CHECK(key->find(", Shift+Alt+") != std::string::npos);
}

void TestShippedProfiles() {
    std::printf("-- shipped profiles\n");
    const std::wstring dir = L"" UHT_PROFILES_DIR;
    int read = 0;
    for (const std::filesystem::path& folder : ShippedProfileDirs(dir))
    for (const std::wstring& file : profile::detail::ProfileFiles(folder.wstring())) {
        const std::string name = profile::Narrow(file);
        const bool ok = !Throws([&] { Parse(profile::detail::ReadFile(file), name); });
        if (!ok) std::printf("  %s does not parse\n", name.c_str());
        CHECK(ok);
        ++read;
    }
    CHECK(read > 0);
    // A Source mod with online play nobody has read is gated online, and each
    // single player campaign holds the pose off on the death camera.
    CHECK(Load(dir, "hl2").gates.size() == 2 && Load(dir, "episodic").gates.size() == 2);
    CHECK(Load(dir, "portal").gates.size() == 2);
    CHECK(Load(dir, "portal2").gates.size() == 1);
    // Left 4 Dead 2 has VAC, so its versus gates (the mode, and playing the
    // infected) hold; co-op is not gated online.
    const Profile l4d2 = Load(dir, "left4dead2");
    CHECK(l4d2.anticheat == std::optional<std::vector<std::string>>(std::vector<std::string>{"vac"}));
    CHECK(l4d2.gates.size() == 5 && l4d2.gates[0].path.text == "rules.player_controlled_zombies" && l4d2.gates[0].pvp);
    CHECK(l4d2.gates[1].path.text == "local.m_iTeamNum" && l4d2.gates[1].value == 3 && l4d2.gates[1].pvp);
    for (std::size_t i = 2; i < l4d2.gates.size(); ++i) CHECK(!l4d2.gates[i].pvp);
    CHECK(l4d2.pvpGatesLifted == 0);
    // Its client draws at cl_fov, which split screen sets apart from m_iDefaultFOV, so zoom
    // measures against the FOV drawn at longest.
    CHECK(!l4d2.zoom.base && l4d2.zoom.enabled);
    // Black Mesa's deathmatch and a server Portal with RTX or The Stanley Parable is made to join are VAC secured.
    for (const char* mod : {"bms", "portal_rtx", "thestanleyparable"}) CheckVacSecured(Load(dir, mod));
    // Black Mesa's sights are up while the held weapon's m_bIronSights is set,
    // and its aim mode key is moved off Ctrl+Shift with the rest.
    const Profile bms = Load(dir, "bms");
    CHECK(bms.ads && bms.ads->aiming.size() == 1 && bms.ads->aiming[0].root == "weapon" &&
          bms.ads->aiming[0].props == std::vector<std::string>{"m_bIronSights"});
    CHECK(bms.hotkeys.aimMode == "Insert, Shift+Alt+T");
    CHECK(!bms.marker);
    // Black Mesa's lean stops at doors, NPCs and props, as its mod's did; no other game's mod traced the lean.
    CHECK(bms.leanHitsEntities);
    CHECK(bms.vr.ownScope && bms.vr.ownScope->text == "weapon.m_bIronSightsScopePostprocess" && !Load(dir, "hl2").vr.ownScope);
    for (const char* mod : {"hl2", "portal", "portal_rtx", "portal2", "left4dead2", "garrysmod"}) CHECK(!Load(dir, mod).leanHitsEntities);
    const Profile unknown = Load(dir, "hl2mp");
    CHECK(unknown.gates.size() == 1 && unknown.gates[0].path.text == "engine.max_clients");

    // Two profiles for one mod are told apart by product and files, as Headstart does.
    // Emptied first: a run that died here leaves its profiles for the next process given its id.
    const std::filesystem::path twoDir =
        std::filesystem::temp_directory_path() / ("uht_source_pick_" + std::to_string(GetCurrentProcessId()));
    std::filesystem::remove_all(twoDir);
    std::filesystem::create_directory(twoDir);
    const std::wstring two = twoDir.wstring();
    const auto write = [&](const wchar_t* name, const std::string& text) {
        std::ofstream(two + L"\\" + name, std::ios::binary) << text;
    };
    write(L"a.toml", "schema = 1\n[game]\nname = \"A\"\nmod = \"shared\"\nproduct = \"Game A\"\n");
    write(L"b.toml", "schema = 1\n[game]\nname = \"B\"\nmod = \"shared\"\nproduct = \"Game B\"\n");
    const auto facts = [&](const char* product) {
        return [&two, product] { return profile::ExeFacts{two, product}; };
    };
    CHECK(Load(two, "SHARED", facts("game b")).name == "B");
    CHECK(Load(two, "shared", facts("Game A")).name == "A");
    CHECK(Load(two, "shared", facts("Game C")).source.rfind("engine defaults", 0) == 0);
    write(L"c.toml", "schema = 1\n[game]\nname = \"C\"\nmod = \"shared\"\n");
    CHECK(Throws([&] { Load(two, "shared", facts("Game A")); }));
    // A profile naming eac or battleye is read, but chosen for its mod it stops the backend loading.
    write(L"eac.toml", "schema = 1\n[game]\nname = \"E\"\nmod = \"eacmod\"\nanticheat = [\"eac\"]\n");
    write(L"bemod.toml", "schema = 1\n[game]\nname = \"B\"\nanticheat = [\"battleye\"]\n");
    write(L"vac.toml", "schema = 1\n[game]\nname = \"V\"\nmod = \"vacmod\"\nanticheat = [\"vac\"]\n");
    CHECK(Load(two, "vacmod", facts("Game V")).name == "V");
    const auto refused = [&](const char* mod, const char* says) {
        try {
            Load(two, mod, facts("Game"));
        } catch (const std::exception& e) {
            return std::string(e.what()).find(says) != std::string::npos;
        }
        return false;
    };
    CHECK(refused("eacmod", "has Easy Anti-Cheat"));
    CHECK(refused("bemod", "has BattlEye"));
    std::filesystem::remove_all(twoDir);
}

Reading Value(double v) { return {v}; }

void TestGates() {
    std::printf("-- gates\n");
    CHECK(ParsePath("engine.max_clients").root == "engine");
    CHECK(Throws([] { ParsePath("engine.m_iHealth"); }));
    CHECK(Throws([] { ParsePath("engine.max_clients.x"); }));
    CHECK(ParsePath("weapon.m_iClip1").root == "weapon");
    CHECK(ParsePath("rules.player_controlled_zombies").root == "rules");
    CHECK(Throws([] { ParsePath("rules.m_bInIntro"); }));
    CHECK(Throws([] { ParsePath("rules.player_controlled_zombies.x"); }));
    CHECK(OnEntity(ParsePath("local.m_lifeState")) && OnEntity(ParsePath("weapon.m_iClip1")));
    CHECK(!OnEntity(ParsePath("engine.max_clients")) && !OnEntity(ParsePath("rules.player_controlled_zombies")));
    // Versus holds the pose off; co-op does not.
    const Profile versus = Parse(R"(
schema = 1
[[gate]]
kind = "while_true"
path = "rules.player_controlled_zombies"
reason = "versus"
pvp = true
)", "t");
    CHECK(HeldBy(versus, true, [](const Path&) { return Value(1); }) == "versus (rules.player_controlled_zombies 1)");
    CHECK(HeldBy(versus, true, [](const Path&) { return Value(0); }).empty());
    const Profile gated = Parse("schema = 1\n[[gate]]\nkind = \"while_above\"\npath = \"engine.max_clients\"\nvalue = 1\nreason = \"online\"\n", "t");
    const Profile open = Parse("schema = 1\n", "t");
    const auto slots = [](int n) { return [n](const Path&) { return Value(n); }; };
    // Rows: in a game or not, one slot or many, gated profile or not.
    CHECK(HeldBy(gated, false, slots(1)) == "not in a game");
    CHECK(HeldBy(open, false, slots(4)) == "not in a game");
    CHECK(HeldBy(gated, true, slots(1)).empty());
    CHECK(HeldBy(gated, true, slots(2)) == "online (engine.max_clients 2)");
    CHECK(HeldBy(open, true, slots(2)).empty());
    const Profile below = Parse("schema = 1\n[[gate]]\nkind = \"while_below\"\npath = \"engine.max_clients\"\nvalue = 2\n", "t");
    CHECK(HeldBy(below, true, slots(1)) == "engine.max_clients (engine.max_clients 1)");
    CHECK(HeldBy(below, true, slots(2)).empty());

    // Entity paths: dead unless in a vehicle; unreadable ones as the gate says.
    const Profile dead = Parse(R"(
schema = 1
[[gate]]
kind = "while_above"
path = "local.m_lifeState"
value = 0
reason = "dead"
unless = ["local.m_hVehicle"]
[[gate]]
kind = "while_true"
path = "weapon.m_bInReload"
reason = "reloading"
unreadable = "pass_if_missing"
)", "t");
    std::map<std::string, Reading> world;
    const auto read = [&](const Path& p) { return world.at(p.text); };
    world["local.m_lifeState"] = Value(0);
    world["local.m_hVehicle"] = Value(0);
    world["weapon.m_bInReload"] = Value(0);
    CHECK(HeldBy(dead, true, read).empty());
    world["local.m_lifeState"] = Value(2);
    CHECK(HeldBy(dead, true, read) == "dead (local.m_lifeState 2)");
    world["local.m_hVehicle"] = Value(1);
    CHECK(HeldBy(dead, true, read).empty());
    world["local.m_lifeState"] = Value(0);
    world["weapon.m_bInReload"] = {std::nullopt, true, "m_bInReload is not in DT_WeaponPhysCannon"};
    CHECK(HeldBy(dead, true, read).empty());
    world["weapon.m_bInReload"] = {std::nullopt, false, "the local player holds no weapon"};
    CHECK(HeldBy(dead, true, read) == "reloading (weapon.m_bInReload unreadable: the local player holds no weapon)");
    world["weapon.m_bInReload"] = Value(1);
    CHECK(HeldBy(dead, true, read) == "reloading (weapon.m_bInReload 1)");

    CHECK(AnyTruthy({ParsePath("local.a"), ParsePath("local.b")}, [](const Path& p) { return p.text == "local.b" ? Value(1) : Value(0); }));
    CHECK(!AnyTruthy({ParsePath("local.a")}, [](const Path&) { return Reading{std::nullopt, true, "x"}; }));

    const Profile ads = Parse("schema = 1\n[ads]\naiming = \"weapon.m_bInZoom\"\n[zoom]\nbase = \"local.m_iDefaultFOV\"\n", "t");
    CHECK(ads.ads && ads.ads->aiming.size() == 1 && ads.zoom.base && ads.zoom.base->props[0] == "m_iDefaultFOV");
    CHECK(Throws([] { Parse("schema = 1\n[[follow]]\ncomponent = \"local.m_hFlashlight\"\n", "t"); }));
    CHECK(Throws([] { Parse("schema = 1\n[[gate]]\nkind = \"class\"\npath = \"local\"\nforbid = [\"CPropVehicle\"]\n", "t"); }));
    CHECK(Throws([] { Parse("schema = 1\n[[gate]]\nkind = \"view_near\"\npath = \"local.m_vecOrigin\"\n", "t"); }));
}

RecvProp P(const char* name, int type, int offset, const RecvTable* table = nullptr) {
    RecvProp p{};
    p.name = name;
    p.type = type;
    p.offset = offset;
    p.dataTable = table;
    return p;
}

// RecvTables laid out as client.dll's are: DT_Player with a baseclass table,
// a nested m_Local and two arrays.
void TestFindProp() {
    std::printf("-- RecvTable search\n");
    static const RecvProp entityProps[] = {P("m_iHealth", kInt, 0x90), P("m_vecOrigin", 2, 0x100)};
    static const RecvTable entity{entityProps, 2, nullptr, "DT_BaseEntity"};
    static const RecvProp ammoProps[] = {P("000", kInt, 0), P("001", kInt, 4)};
    static const RecvTable ammo{ammoProps, 2, nullptr, "m_iAmmo"};
    static const RecvProp clipProps[] = {P("000", kInt, 0)};
    static const RecvTable clip{clipProps, 1, nullptr, "m_iClip"};
    static const RecvProp localProps[] = {P("m_iHideHUD", kInt, 0x8), P("m_bDucked", kInt, 0x10)};
    static const RecvTable local{localProps, 2, nullptr, "DT_Local"};
    static const RecvProp playerProps[] = {P("baseclass", kDataTable, 0, &entity), P("m_Local", kDataTable, 0x400, &local),
                                           P("m_iAmmo", kDataTable, 0x600, &ammo), P("m_iClip", kDataTable, 0x700, &clip),
                                           P("m_iHealth", kInt, 0x90)};
    static const RecvTable player{playerProps, 5, nullptr, "DT_Player"};

    const auto health = FindProp(player, "m_iHealth");
    CHECK(health && health->offset == 0x90);
    const auto ducked = FindProp(player, "m_bDucked");
    CHECK(ducked && ducked->offset == 0x410);
    const auto m_local = FindProp(player, "m_Local");
    CHECK(m_local && m_local->prop->dataTable == &local && m_local->offset == 0x400);
    const auto hud = FindProp(*m_local->prop->dataTable, "m_iHideHUD");
    CHECK(hud && hud->offset == 0x8);
    CHECK(!FindProp(player, "m_iArmor"));
    // "000" is in two arrays at different places: the path has to name the array.
    CHECK(Throws([&] { FindProp(player, "000"); }));
    const auto second = FindProp(ammo, "001");
    CHECK(second && second->offset == 4);
    int count = 0;
    EachProp(player, [&](const RecvProp&) { ++count; });
    CHECK(count == 5 + 2 + 2 + 2 + 1);
}

// ClientClass nodes in this executable's data, as client.dll keeps its own.
const RecvProp kWorldProps[] = {P("m_iHealth", kInt, 0x90)};
const RecvTable kWorldTable{kWorldProps, 1, nullptr, "DT_World"};
const RecvTable kBadTable{kWorldProps, 1, nullptr, "World"};
const ClientClass kWorld{nullptr, nullptr, "CWorld", &kWorldTable, nullptr, 1};
const ClientClass kPlayer{nullptr, nullptr, "CHL2_Player", &kWorldTable, &kWorld, 2};
const ClientClass kBad{nullptr, nullptr, "CBad", &kBadTable, nullptr, 3};

void TestClasses() {
    std::printf("-- ClientClass list\n");
    const Image self(reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr)));
    const auto list = Classes(self, At(&kPlayer));
    CHECK(list.size() == 2 && list[0] == &kPlayer && list[1] == &kWorld);
    CHECK(Throws([&] { Classes(self, At(&kBad)); }));
    CHECK(Throws([&] { Classes(self, 0); }));
    CHECK(Throws([&] { Classes(self, 0x10); }));
}

#ifndef _WIN64
// Receive proxies by what StoreWidth reads of them: (const CRecvProxyData* data, void* struct, void* out).
__declspec(allocate(".text$uht")) const std::uint8_t kInt8Proxy[] = {
    0x8B, 0x44, 0x24, 0x04,  // mov eax, [esp+4]
    0x8B, 0x4C, 0x24, 0x0C,  // mov ecx, [esp+0xc]
    0x8A, 0x40, 0x08,        // mov al, [eax+8]
    0x88, 0x01,              // mov [ecx], al
    0xC3,                    // ret
};
__declspec(allocate(".text$uht")) const std::uint8_t kInt16Proxy[] = {
    0x8B, 0x44, 0x24, 0x04,  // mov eax, [esp+4]
    0x8B, 0x4C, 0x24, 0x0C,  // mov ecx, [esp+0xc]
    0x66, 0x8B, 0x40, 0x08,  // mov ax, [eax+8]
    0x66, 0x89, 0x01,        // mov [ecx], ax
    0xC3,                    // ret
};
// The same proxy reached through an incremental link's thunks.
__declspec(naked) void Int16ProxyCode() {
    __asm {
        mov eax, dword ptr [esp + 4]
        mov ecx, dword ptr [esp + 0xC]
        mov ax, word ptr [eax + 8]
        mov word ptr [ecx], ax
        ret
    }
}
__declspec(naked) void ThunksToInt16Proxy() {
    __asm {
        jmp Int16ProxyCode
        jmp Int16ProxyCode
        jmp Int16ProxyCode
        int 3
    }
}
__declspec(allocate(".text$uht")) const std::uint8_t kHandleProxy[] = {
    0x8B, 0x44, 0x24, 0x04,              // mov eax, [esp+4]
    0x8B, 0x4C, 0x24, 0x0C,              // mov ecx, [esp+0xc]
    0x8B, 0x40, 0x08,                    // mov eax, [eax+8]
    0x3D, 0xFF, 0xFF, 0x1F, 0x00,        // cmp eax, 0x1fffff
    0x75, 0x07,                          // jne +7
    0xC7, 0x01, 0xFF, 0xFF, 0xFF, 0xFF,  // mov dword [ecx], -1
    0xC3,                                // ret
    0x89, 0x01,                          // mov [ecx], eax
    0xC3,                                // ret
};
__declspec(allocate(".text$uht")) const std::uint8_t kSpillingProxy[] = {
    0x8B, 0x44, 0x24, 0x04,  // mov eax, [esp+4]
    0x89, 0x44, 0x24, 0x08,  // mov [esp+8], eax
    0x8B, 0x4C, 0x24, 0x0C,  // mov ecx, [esp+0xc]
    0x88, 0x01,              // mov [ecx], al
    0xC3,                    // ret
};
// A proxy of the forwarding shape StoreWidth follows: its three arguments handed to
// another proxy (here a 16-bit one right after it), then work of its own.
__declspec(allocate(".text$uht")) const std::uint8_t kForwardingProxy[] = {
    0x55,                          // push ebp
    0x8B, 0xEC,                    // mov ebp, esp
    0x8B, 0x45, 0x10,              // mov eax, [ebp+0x10]
    0x8B, 0x4D, 0x08,              // mov ecx, [ebp+8]
    0x56,                          // push esi
    0x8B, 0x75, 0x0C,              // mov esi, [ebp+0xc]
    0x50,                          // push eax
    0x56,                          // push esi
    0x51,                          // push ecx
    0xE8, 0x08, 0x00, 0x00, 0x00,  // call the proxy below
    0x83, 0xC4, 0x0C,              // add esp, 0xc
    0x88, 0x06,                    // mov [esi], al
    0x5E,                          // pop esi
    0x5D,                          // pop ebp
    0xC3,                          // ret
    0x8B, 0x44, 0x24, 0x04,        // mov eax, [esp+4]
    0x8B, 0x4C, 0x24, 0x0C,        // mov ecx, [esp+0xc]
    0x66, 0x89, 0x01,              // mov [ecx], ax
    0xC3,                          // ret
};
// The same with pStruct and pOut swapped: not a forward.
__declspec(allocate(".text$uht")) const std::uint8_t kMisforwardingProxy[] = {
    0x55,                          // push ebp
    0x8B, 0xEC,                    // mov ebp, esp
    0x8B, 0x45, 0x10,              // mov eax, [ebp+0x10]
    0x8B, 0x4D, 0x08,              // mov ecx, [ebp+8]
    0x56,                          // push esi
    0x8B, 0x75, 0x0C,              // mov esi, [ebp+0xc]
    0x56,                          // push esi
    0x50,                          // push eax
    0x51,                          // push ecx
    0xE8, 0x08, 0x00, 0x00, 0x00,  // call the proxy below
    0x83, 0xC4, 0x0C,              // add esp, 0xc
    0x88, 0x06,                    // mov [esi], al
    0x5E,                          // pop esi
    0x5D,                          // pop ebp
    0xC3,                          // ret
    0x8B, 0x44, 0x24, 0x04,        // mov eax, [esp+4]
    0x8B, 0x4C, 0x24, 0x0C,        // mov ecx, [esp+0xc]
    0x66, 0x89, 0x01,              // mov [ecx], ax
    0xC3,                          // ret
};
// A forward, then a byte stored through pOut, reloaded from the frame: the
// field's width is not the callee's alone.
__declspec(allocate(".text$uht")) const std::uint8_t kForwardThenStoreProxy[] = {
    0x55,                          // push ebp
    0x8B, 0xEC,                    // mov ebp, esp
    0x8B, 0x45, 0x10,              // mov eax, [ebp+0x10]
    0x8B, 0x4D, 0x08,              // mov ecx, [ebp+8]
    0x56,                          // push esi
    0x8B, 0x75, 0x0C,              // mov esi, [ebp+0xc]
    0x50,                          // push eax
    0x56,                          // push esi
    0x51,                          // push ecx
    0xE8, 0x0B, 0x00, 0x00, 0x00,  // call the proxy below
    0x83, 0xC4, 0x0C,              // add esp, 0xc
    0x8B, 0x55, 0x10,              // mov edx, [ebp+0x10]
    0x88, 0x02,                    // mov [edx], al
    0x5E,                          // pop esi
    0x5D,                          // pop ebp
    0xC3,                          // ret
    0x8B, 0x44, 0x24, 0x04,        // mov eax, [esp+4]
    0x8B, 0x4C, 0x24, 0x0C,        // mov ecx, [esp+0xc]
    0x66, 0x89, 0x01,              // mov [ecx], ax
    0xC3,                          // ret
};
__declspec(allocate(".text$uht")) const std::uint8_t kCallingProxy[] = {
    0x8B, 0x4C, 0x24, 0x0C,        // mov ecx, [esp+0xc]
    0xE8, 0x00, 0x00, 0x00, 0x00,  // call the next instruction
    0x89, 0x01,                    // mov [ecx], eax
    0xC3,                          // ret
};

// A proxy that stores the field and tail-jumps through a vtable to say it
// changed, by what PlainStoreWidth reads of one: the two branches to the
// plain return, the store and the jump. The offsets are made up.
__declspec(allocate(".text$uht")) const std::uint8_t kTailJumpingProxy[] = {
    0x74, 0x09,        // je to the plain return
    0x89, 0x42, 0x30,  // mov [edx+0x30], eax
    0x90,              // nop
    0x74, 0x03,        // je to the plain return
    0xFF, 0x60, 0x1C,  // jmp [eax+0x1c]
    0xC3,              // ret
    0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC,  // int3 padding
};

// A switch: the stores are in the cases, which a jump through a table reaches.
__declspec(allocate(".text$uht")) const std::uint8_t kSwitchingProxy[] = {
    0x8B, 0x4C, 0x24, 0x0C,                    // mov ecx, [esp+0xc]
    0xFF, 0x24, 0x85, 0x78, 0x56, 0x34, 0x12,  // jmp [eax*4+0x12345678]
    0xC3,                                      // ret
    0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC,  // int3 padding
};

// The surface's vtable as FindSurfaceDraws reads it: DrawSetColor(Color) in
// slot 1 calling DrawSetColor(int r, int g, int b, int a) in slot 2 on its
// own this, then the coordinate draws by what they pop.
__declspec(allocate(".text$uht")) const std::uint8_t kSurfaceNothing[] = {0xC3};  // ret
__declspec(allocate(".text$uht")) const std::uint8_t kSurfaceSetColorByColor[] = {
    0x8B, 0x01,        // mov eax, [ecx]
    0x6A, 0x00,        // push 0
    0x6A, 0x00,        // push 0
    0x6A, 0x00,        // push 0
    0x6A, 0x00,        // push 0
    0xFF, 0x50, 0x08,  // call [eax+8]
    0xC2, 0x04, 0x00,              // ret 4
};
__declspec(allocate(".text$uht")) const std::uint8_t kSurfacePopMakeCurrent[] = {
    0x8B, 0x01,        // mov eax, [ecx]
    0xFF, 0x50, 0x30,  // call [eax+0x30]
    0xC2, 0x04, 0x00,  // ret 4
};
__declspec(allocate(".text$uht")) const std::uint8_t kSurfaceSetColor[] = {
    0x8A, 0x44, 0x24, 0x04,  // mov al, [esp+4]
    0x88, 0x41, 0x20,        // mov [ecx+0x20], al
    0xC2, 0x10, 0x00,        // ret 16
};
__declspec(allocate(".text$uht")) const std::uint8_t kSurfacePops16[] = {0xC2, 0x10, 0x00};
__declspec(allocate(".text$uht")) const std::uint8_t kSurfacePops12[] = {0xC2, 0x0C, 0x00};
__declspec(allocate(".text$uht")) const std::uint8_t kSurfacePops8[] = {0xC2, 0x08, 0x00};
__declspec(allocate(".text$uht")) const std::uint8_t kSurfaceCircle[] = {
    0xD9, 0xFE,        // fsin
    0xD9, 0xFF,        // fcos
    0xC2, 0x10, 0x00,  // ret 16
};
__declspec(allocate(".text$uht")) const std::uint8_t kSurfaceCircleSinCos[] = {
    0xD9, 0xFB,        // fsincos
    0xC2, 0x10, 0x00,  // ret 16
};

// ConVar static initialisers: the name pushed, a default pushed, the object
// moved into ecx, then the constructor called.
#pragma pack(push, 1)
struct ConVarInit {
    std::uint8_t pushName;
    const char* name;
    std::uint8_t pushDefault;
    const char* byDefault;
    std::uint8_t movEcx;
    const int* object;
    std::uint8_t ret;
};
#pragma pack(pop)
const char kConVarName[] = "uht_fixture_convar";
const char kConVarTwiceName[] = "uht_fixture_convar_twice";
const char kConVarDefault[] = "0";
int g_convar[16] = {}, g_convarAgain[16] = {};
__declspec(allocate(".text$uht")) const ConVarInit kConVarInit = {0x68, kConVarName, 0x68, kConVarDefault, 0xB9, g_convar, 0xC3};
__declspec(allocate(".text$uht")) const ConVarInit kConVarTwice[2] = {
    {0x68, kConVarTwiceName, 0x68, kConVarDefault, 0xB9, g_convar, 0xC3},
    {0x68, kConVarTwiceName, 0x68, kConVarDefault, 0xB9, g_convarAgain, 0xC3},
};

// A function naming a string, as discovery finds one no vtable leads to: on a
// 16-byte boundary after int3 padding, entered by a direct call, with an E8
// byte further on that points into its middle.
#pragma pack(push, 1)
struct Naming {
    std::uint8_t pad[16];
    std::uint8_t enter[4];  // push ebp; mov ebp, esp; push imm32
    const char* marker;
    std::uint8_t leave[2];  // pop ebp; ret
    std::uint8_t pad2[6];
    std::uint8_t call;  // call the function (offset 32)
    std::int32_t rel;
    std::uint8_t ret;
    std::uint8_t stray;  // an E8 into the push (offset 38)
    std::int32_t strayRel;
    std::uint8_t ret2;
};
#pragma pack(pop)
static_assert(sizeof(Naming) == 44);
const char kNamingMarker[] = "uht fixture: the string a function names";
__declspec(allocate(".text$uht")) __declspec(align(16)) const Naming kNaming = {
    {0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC},  // int3 padding
    {0x55, 0x8B, 0xEC, 0x68},
    kNamingMarker,
    {0x5D, 0xC3},
    {0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC},  // int3 padding
    0xE8,
    16 - (32 + 5),
    0xC3,
    0xE8,
    (16 + 3) - (38 + 5),
    0xC3,
};

void TestSurfaceDraws() {
    std::printf("-- surface draws\n");
    const Image self(reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr)));
    const std::vector<std::uint32_t> surface = {
        At(kSurfaceNothing), At(kSurfaceSetColorByColor), At(kSurfaceSetColor), At(kSurfacePops16), At(kSurfacePops8),
        At(kSurfacePops16),  At(kSurfacePops16),          At(kSurfacePops12),   At(kSurfaceNothing), At(kSurfaceCircle),
    };
    std::string why;
    const SurfaceDraws d = FindSurfaceDraws(self, surface, why);
    CHECK(d.filledRect == 3 && d.outlinedRect == 5 && d.line == 6 && d.polyLine == 7 && d.outlinedCircle == 9);
    // What the backend's own mark draws with: DrawSetColor(int r, int g, int b, int a) and DrawFilledRect.
    const SurfaceFill fill = FindSurfaceFill(self, surface, why);
    CHECK(fill.setColor == 2 && fill.filledRect == 3);
    CHECK(FindTextFlush(self, surface, why) < 0);
    // Letters: PopMakeCurrent in slot 0 calls DrawFlushText in slot 12.
    std::vector<std::uint32_t> letters = surface;
    letters[0] = At(kSurfacePopMakeCurrent);
    letters.insert(letters.end(), {At(kSurfacePops12), At(kSurfacePops8), At(kSurfaceNothing), At(kSurfaceNothing)});
    CHECK(FindTextFlush(self, letters, why) == 12);
    letters[11] = At(kSurfacePops16);
    CHECK(FindTextFlush(self, letters, why) < 0 && why.find("DrawFlushText") != std::string::npos);
    // DrawPolyLine popping what DrawLine pops is not the layout.
    std::vector<std::uint32_t> wrong = surface;
    wrong[7] = At(kSurfacePops16);
    CHECK(FindSurfaceDraws(self, wrong, why).filledRect < 0 && why.find("DrawPolyLine") != std::string::npos);
    // No method uses fsin and fcos: no DrawOutlinedCircle.
    wrong = surface;
    wrong[9] = At(kSurfacePops16);
    CHECK(FindSurfaceDraws(self, wrong, why).filledRect < 0 && why.find("fsin") != std::string::npos);
    // The mark needs no circle (INFRA's surface has none shaped like it).
    CHECK(FindSurfaceFill(self, wrong, why).filledRect == 3);
    // A DrawFilledRect slot popping other than 16 is no fill.
    wrong = surface;
    wrong[3] = At(kSurfacePops8);
    CHECK(FindSurfaceFill(self, wrong, why).filledRect < 0 && why.find("DrawFilledRect") != std::string::npos);
    // A circle drawn with fsincos is found too.
    wrong = surface;
    wrong[9] = At(kSurfaceCircleSinCos);
    CHECK(FindSurfaceDraws(self, wrong, why).outlinedCircle == 9);
    // The slot DrawSetColor(Color) calls pops nothing, so it is no DrawSetColor(int): no pair.
    wrong = surface;
    wrong[2] = At(kSurfaceNothing);
    CHECK(FindSurfaceDraws(self, wrong, why).filledRect < 0);
    CHECK(FindSurfaceFill(self, wrong, why).filledRect < 0);
}

// IVRenderView methods as FindPush3DView reads them: the renderer loaded from
// a global, the method's own stack arguments pushed in order and a call
// through one renderer vtable slot.
std::uint32_t g_renderer = 0, g_otherRenderer = 0;
#pragma pack(push, 1)
struct RenderViewMethod {
    std::uint8_t enter[3];  // push ebp; mov ebp, esp
    std::uint8_t movEcx[2];
    const std::uint32_t* holder;
    std::uint8_t body[29];
};
#pragma pack(pop)
// Black Mesa's shape: push [ebp+n] for each argument, a 0 first, call [eax+0x5c], ret 20.
__declspec(allocate(".text$uht")) const RenderViewMethod kForwardFive = {
    {0x55, 0x8B, 0xEC}, {0x8B, 0x0D}, &g_renderer,  // mov ecx, [g_renderer]
    {0x6A, 0x00,        // push 0
     0xFF, 0x75, 0x18,  // push [ebp+0x18]
     0xFF, 0x75, 0x14,  // push [ebp+0x14]
     0x8B, 0x01,        // mov eax, [ecx]
     0xFF, 0x75, 0x10,  // push [ebp+0x10]
     0xFF, 0x75, 0x0C,  // push [ebp+0xc]
     0xFF, 0x75, 0x08,  // push [ebp+8]
     0xFF, 0x50, 0x5C,  // call [eax+0x5c]
     0x5D,              // pop ebp
     0xC2, 0x14, 0x00,  // ret 20
     0xCC, 0xCC, 0xCC}};  // int3 padding
// Portal 2's shape: each argument through edx, the slot loaded into eax, call eax.
__declspec(allocate(".text$uht")) const RenderViewMethod kForwardByRegister = {
    {0x55, 0x8B, 0xEC}, {0x8B, 0x0D}, &g_renderer,  // mov ecx, [g_renderer]
    {0x8B, 0x01,        // mov eax, [ecx]
     0x8B, 0x40, 0x58,  // mov eax, [eax+0x58]
     0x8B, 0x55, 0x14,  // mov edx, [ebp+0x14]
     0x52,              // push edx
     0x8B, 0x55, 0x10,  // mov edx, [ebp+0x10]
     0x52,              // push edx
     0x8B, 0x55, 0x0C,  // mov edx, [ebp+0xc]
     0x52,              // push edx
     0x8B, 0x55, 0x08,  // mov edx, [ebp+8]
     0x52,              // push edx
     0xFF, 0xD0,        // call eax
     0x5D,              // pop ebp
     0xC2, 0x10, 0x00,  // ret 16
     0xCC, 0xCC}};  // int3 padding
// Three arguments forwarded: not Push3DView.
__declspec(allocate(".text$uht")) const RenderViewMethod kForwardThree = {
    {0x55, 0x8B, 0xEC}, {0x8B, 0x0D}, &g_otherRenderer,  // mov ecx, [g_otherRenderer]
    {0x8B, 0x01,        // mov eax, [ecx]
     0xFF, 0x75, 0x10,  // push [ebp+0x10]
     0xFF, 0x75, 0x0C,  // push [ebp+0xc]
     0xFF, 0x75, 0x08,  // push [ebp+8]
     0xFF, 0x50, 0x20,  // call [eax+0x20]
     0x5D,              // pop ebp
     0xC2, 0x0C, 0x00,  // ret 12
     0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC}};  // int3 padding
// A pure thunk jumping to the same slot: no arguments of its own pushed.
__declspec(allocate(".text$uht")) const RenderViewMethod kThunk = {
    {0x55, 0x8B, 0xEC}, {0x8B, 0x0D}, &g_renderer,  // mov ecx, [g_renderer]
    {0x8B, 0x01,        // mov eax, [ecx]
     0x5D,              // pop ebp
     0xFF, 0x60, 0x5C,  // jmp [eax+0x5c]
     0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC,  // int3 padding
     0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC}};  // int3 padding

void TestPush3DView() {
    std::printf("-- Push3DView\n");
    const Image self(reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr)));
    std::string why;
    RendererPush p = FindPush3DView(self, {At(&kThunk), At(&kForwardThree), At(&kForwardFive)}, why);
    CHECK(p.holder == At(&g_renderer) && p.offset == 0x5C && p.arguments == 5);
    p = FindPush3DView(self, {At(&kForwardThree), At(&kForwardByRegister), At(&kThunk)}, why);
    CHECK(p.holder == At(&g_renderer) && p.offset == 0x58 && p.arguments == 4);
    // Two slots forwarded to: not one.
    p = FindPush3DView(self, {At(&kForwardFive), At(&kForwardByRegister)}, why);
    CHECK(!p.holder && why.find("2 IVRenderView") != std::string::npos);
    p = FindPush3DView(self, {At(&kThunk), At(&kForwardThree)}, why);
    CHECK(!p.holder && why.find("0 IVRenderView") != std::string::npos);
}

// The renderer's own Push3DView up to the call that copies the view, by what
// FindPushedView reads of it: which of its arguments is pushed to the first
// call that takes one. The three shapes are the variants FindPushedView tells
// apart, written here with the test's own values; every call goes to the
// instruction after it.
// Half-Life 2: push [ebp+8] after a call with nothing pushed.
__declspec(allocate(".text$uht")) const std::uint8_t kRendererPushHl2[] = {
    0x55,                          // push ebp
    0x8B, 0xEC,                    // mov ebp, esp
    0xE8, 0x00, 0x00, 0x00, 0x00,  // call
    0x90,                          // nop
    0xFF, 0x75, 0x08,              // push [ebp+8]
    0xE8, 0x00, 0x00, 0x00, 0x00,  // call: the view's copy
    0xC3,                          // ret
};
// Left 4 Dead 2: push 1 and push ecx to earlier calls, then mov edx, [ebp+8] ... push edx.
__declspec(allocate(".text$uht")) const std::uint8_t kRendererPushL4d2[] = {
    0x55,                          // push ebp
    0x8B, 0xEC,                    // mov ebp, esp
    0x6A, 0x01,                    // push 1
    0xE8, 0x00, 0x00, 0x00, 0x00,  // call
    0x51,                          // push ecx
    0xE8, 0x00, 0x00, 0x00, 0x00,  // call
    0x8B, 0x55, 0x08,              // mov edx, [ebp+8]
    0xBB, 0x05, 0x00, 0x00, 0x00,  // mov ebx, 5
    0x52,                          // push edx
    0xE8, 0x00, 0x00, 0x00, 0x00,  // call: the view's copy
    0xC3,                          // ret
};
// Portal 2: the same, but the view is [ebp+0xC]; [ebp+8] is a render context,
// which is stored here and pushed to nothing.
__declspec(allocate(".text$uht")) const std::uint8_t kRendererPushP2[] = {
    0x55,                          // push ebp
    0x8B, 0xEC,                    // mov ebp, esp
    0x8B, 0x45, 0x08,              // mov eax, [ebp+8]
    0x89, 0x41, 0x20,              // mov [ecx+0x20], eax
    0x6A, 0x01,                    // push 1
    0xE8, 0x00, 0x00, 0x00, 0x00,  // call
    0x51,                          // push ecx
    0xE8, 0x00, 0x00, 0x00, 0x00,  // call
    0x8B, 0x55, 0x0C,              // mov edx, [ebp+0xc]
    0xBB, 0x05, 0x00, 0x00, 0x00,  // mov ebx, 5
    0x52,                          // push edx
    0xE8, 0x00, 0x00, 0x00, 0x00,  // call: the view's copy
    0xC3,                          // ret
};
// The register loaded from [ebp+0xC] is overwritten before it is pushed: no argument is pushed.
__declspec(allocate(".text$uht")) const std::uint8_t kRendererPushClobbered[] = {
    0x55,                          // push ebp
    0x8B, 0xEC,                    // mov ebp, esp
    0x8B, 0x55, 0x0C,              // mov edx, [ebp+0xc]
    0x8B, 0x16,                    // mov edx, [esi]
    0x52,                          // push edx
    0xE8, 0x00, 0x00, 0x00, 0x00,  // call
    0x5D,                          // pop ebp
    0xC2, 0x10, 0x00,              // ret 16
};
// The register loaded from [ebp+0xC] is overwritten by mov eax, [global] (no ModRM byte) before it is pushed.
__declspec(allocate(".text$uht")) const std::uint8_t kRendererPushGlobal[] = {
    0x55,                          // push ebp
    0x8B, 0xEC,                    // mov ebp, esp
    0x8B, 0x45, 0x0C,              // mov eax, [ebp+0xc]
    0xA1, 0x00, 0x10, 0x00, 0x10,  // mov eax, [0x10001000]
    0x50,                          // push eax
    0xE8, 0x00, 0x00, 0x00, 0x00,  // call
    0x5D,                          // pop ebp
    0xC2, 0x10, 0x00,              // ret 16
};
// Two of its arguments pushed to the first call: not the view's copy.
__declspec(allocate(".text$uht")) const std::uint8_t kRendererPushTwo[] = {
    0x55,                          // push ebp
    0x8B, 0xEC,                    // mov ebp, esp
    0xFF, 0x75, 0x0C,              // push [ebp+0xc]
    0xFF, 0x75, 0x08,              // push [ebp+8]
    0xE8, 0x00, 0x00, 0x00, 0x00,  // call
    0x5D,                          // pop ebp
    0xC2, 0x10, 0x00,              // ret 16
};

void TestPushedView() {
    std::printf("-- the view among the renderer's Push3DView arguments\n");
    const Image self(reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr)));
    CHECK(FindPushedView(self, At(kRendererPushHl2)) == 0);
    CHECK(FindPushedView(self, At(kRendererPushL4d2)) == 0);
    CHECK(FindPushedView(self, At(kRendererPushP2)) == 1);
    CHECK(Throws([&] { FindPushedView(self, At(kRendererPushClobbered)); }));
    CHECK(Throws([&] { FindPushedView(self, At(kRendererPushTwo)); }));
    CHECK(Throws([&] { FindPushedView(self, At(kRendererPushGlobal)); }));
}

// C_BaseViewModel::CalcViewModelView handing the pose to SetLocalOrigin and
// SetLocalAngles, which both call InvalidatePhysicsRecursive. The setters hold
// what ReadLocalSetter reads of one: the first and last of a vector field's
// three offsets in `this`, one direct call with 1 (origin) or 2 (angles)
// pushed last, and ret 4. The fields 0x28c and 0x2c8 are the test's own.
#pragma pack(push, 1)
struct ViewModelCalls {
    std::uint8_t calc[32];
    std::uint8_t setOrigin[32];
    std::uint8_t setAngles[32];
    std::uint8_t invalidatePhysics[16];
};
#pragma pack(pop)
__declspec(allocate(".text$uht")) __declspec(align(16)) const ViewModelCalls kViewModelCalls = {
    {0x55,                                // push ebp
     0x8B, 0xEC,                          // mov ebp, esp
     0x57,                                // push edi
     0x8B, 0xF9,                          // mov edi, ecx
     0xFF, 0x75, 0x0C,                    // push dword ptr [ebp+0xc]
     0x8B, 0xCF,                          // mov ecx, edi
     0xE8, 0x10, 0x00, 0x00, 0x00,        // call setOrigin
     0xFF, 0x75, 0x10,                    // push dword ptr [ebp+0x10]
     0x8B, 0xCF,                          // mov ecx, edi
     0xE8, 0x26, 0x00, 0x00, 0x00,        // call setAngles
     0x5F,                                // pop edi
     0x5D,                                // pop ebp
     0xC2, 0x0C, 0x00,                    // ret 0xc
     0xCC},                               // int3 padding
    {0x89, 0x81, 0x8C, 0x02, 0x00, 0x00,  // mov [ecx+0x28c], eax
     0x89, 0x91, 0x94, 0x02, 0x00, 0x00,  // mov [ecx+0x294], edx
     0x6A, 0x01,                          // push 1
     0xE8, 0x2D, 0x00, 0x00, 0x00,        // call invalidatePhysics
     0xC2, 0x04, 0x00,                    // ret 4
     0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC},  // int3 padding
    {0x89, 0x81, 0xC8, 0x02, 0x00, 0x00,  // mov [ecx+0x2c8], eax
     0x89, 0x91, 0xD0, 0x02, 0x00, 0x00,  // mov [ecx+0x2d0], edx
     0x6A, 0x02,                          // push 2
     0xE8, 0x0D, 0x00, 0x00, 0x00,        // call invalidatePhysics
     0xC2, 0x04, 0x00,                    // ret 4
     0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC},  // int3 padding
    {0xC2, 0x04, 0x00,                                                               // ret 4
     0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC},  // int3 padding
};

void TestViewModelCarry() {
    std::printf("-- the view model's pose and its setters\n");
    const Image self(reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr)));
    const ViewModelCalls& c = kViewModelCalls;
    const LocalSetter o = ReadLocalSetter(self, At(c.setOrigin));
    CHECK(o.flag == 1 && o.field == 0x28C && o.invalidate == At(c.invalidatePhysics));
    const LocalSetter a = ReadLocalSetter(self, At(c.setAngles));
    CHECK(a.flag == 2 && a.field == 0x2C8 && a.invalidate == At(c.invalidatePhysics));
    CHECK(ReadLocalSetter(self, At(c.invalidatePhysics)).flag == 0);
    CHECK(ReadLocalSetter(self, At(c.calc)).flag == 0);
    std::string why;
    ViewModelCarry carry = FindCalcViewModelView(self, {At(c.setOrigin), At(c.calc), At(c.calc)}, why);
    CHECK(carry.calcViewModelView == At(c.calc) && carry.calcSlot == 1 && carry.setLocalOrigin == At(c.setOrigin) &&
          carry.setLocalAngles == At(c.setAngles) && carry.originField == 0x28C && carry.anglesField == 0x2C8);
    // A setter alone pops 4: no CalcViewModelView.
    carry = FindCalcViewModelView(self, {At(c.setOrigin), At(c.setAngles)}, why);
    CHECK(!carry.calcViewModelView && why.find("0 C_BaseViewModel") != std::string::npos);
}

// A flashlight update handing a local light state to the shadow manager a
// global holds: CreateFlashlight(&state) at +0x4c, UpdateFlashlightState(handle, &state) at +0x50.
std::uint32_t g_testShadowManager = 1;
std::uint32_t g_testOtherManager = 1;
#pragma pack(push, 1)
struct ShadowCalls {
    std::uint8_t enter[8];
    const std::uint32_t* first;
    std::uint8_t create[11];
    const std::uint32_t* second;
    std::uint8_t update[26];
};
#pragma pack(pop)
__declspec(allocate(".text$uht")) __declspec(align(16)) const ShadowCalls kShadowCalls = {
    {0x55,              // push ebp
     0x8B, 0xEC,        // mov ebp, esp
     0x83, 0xEC, 0x40,  // sub esp, 0x40
     0x8B, 0x0D},       // mov ecx, [g]: opcode and ModRM, the address follows
    &g_testShadowManager,
    {0x8B, 0x01,        // mov eax, [ecx]
     0x8D, 0x55, 0xC0,  // lea edx, [ebp-0x40]
     0x52,              // push edx
     0xFF, 0x50, 0x4C,  // call [eax+0x4c]
     0x8B, 0x0D},       // mov ecx, [g]: opcode and ModRM, the address follows
    &g_testShadowManager,
    {0x8B, 0x01,                                       // mov eax, [ecx]
     0x8D, 0x55, 0xC0,                                 // lea edx, [ebp-0x40]
     0x52,                                             // push edx
     0xFF, 0x75, 0x08,                                 // push dword ptr [ebp+8]
     0xFF, 0x50, 0x50,                                 // call [eax+0x50]
     0x8B, 0xE5,                                       // mov esp, ebp
     0x5D,                                             // pop ebp
     0xC2, 0x04, 0x00,                                 // ret 4
     0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC},  // int3 padding
};
// The update goes to an object a second global holds: no one manager.
__declspec(allocate(".text$uht")) __declspec(align(16)) const ShadowCalls kShadowCallsTwoManagers = {
    {0x55,              // push ebp
     0x8B, 0xEC,        // mov ebp, esp
     0x83, 0xEC, 0x40,  // sub esp, 0x40
     0x8B, 0x0D},       // mov ecx, [g]: opcode and ModRM, the address follows
    &g_testShadowManager,
    {0x8B, 0x01,        // mov eax, [ecx]
     0x8D, 0x55, 0xC0,  // lea edx, [ebp-0x40]
     0x52,              // push edx
     0xFF, 0x50, 0x4C,  // call [eax+0x4c]
     0x8B, 0x0D},       // mov ecx, [g]: opcode and ModRM, the address follows
    &g_testOtherManager,
    {0x8B, 0x01,                                       // mov eax, [ecx]
     0x8D, 0x55, 0xC0,                                 // lea edx, [ebp-0x40]
     0x52,                                             // push edx
     0xFF, 0x75, 0x08,                                 // push dword ptr [ebp+8]
     0xFF, 0x50, 0x50,                                 // call [eax+0x50]
     0x8B, 0xE5,                                       // mov esp, ebp
     0x5D,                                             // pop ebp
     0xC2, 0x04, 0x00,                                 // ret 4
     0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC},  // int3 padding
};

void TestFlashlightShadow() {
    std::printf("-- the shadow manager the flashlight hands its light to\n");
    const Image self(reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr)));
    std::string why;
    const FlashlightShadow s = FindFlashlightShadow(self, {At(&kShadowCalls)}, why);
    CHECK(s.holder == At(&g_testShadowManager) && s.create == 0x4C && s.update == 0x50);
    CHECK(FindFlashlightShadow(self, {At(&kShadowCallsTwoManagers)}, why).holder == 0 && !why.empty());
}

void TestConVarNamed() {
    std::printf("-- ConVar by name\n");
    const Image self(reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr)));
    // Put together here, so this function's own code holds no address of the names.
    const std::string name = std::string("uht_fixture_") + "convar";
    // Read through volatile pointers, so the compiler cannot fold the reads
    // and drop the initialisers (clang-cl did), and the linker keeps them.
    const ConVarInit* volatile init = &kConVarInit;
    const ConVarInit* volatile twice = kConVarTwice;
    CHECK(init->movEcx == 0xB9 && twice[1].object == g_convarAgain);
    std::string why;
    CHECK(ConVarNamed(self, name.c_str(), why) == At(g_convar));
    CHECK(ConVarNamed(self, (name + "_twice").c_str(), why) == 0);  // two objects under one name
    CHECK(why.find("2 objects") != std::string::npos);
    CHECK(ConVarNamed(self, (name + "_none").c_str(), why) == 0);
    CHECK(why.find("no \"") != std::string::npos);
}

void TestFunctionsNaming() {
    std::printf("-- functions naming a string\n");
    const Image self(reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr)));
    const std::uint32_t at = At(&kNaming);
    const std::vector<std::uint32_t> targets = self.CallTargets(at, at + sizeof(Naming));
    CHECK(targets == std::vector<std::uint32_t>({at + 16, at + 19}));
    // Put together here, so this function's own code holds no address of the marker.
    const std::string marker = std::string("uht fixture: the string ") + "a function names";
    CHECK(FunctionsNaming(self, marker.c_str(), 0x80) == std::vector<std::uint32_t>{at + 16});
    CHECK(FunctionsNaming(self, (marker + " twice").c_str(), 0x80).empty());
    // Out of reach of its entry, the reference is not the function's; the E8 into its middle is no start.
    CHECK(FunctionsNaming(self, marker.c_str(), 2).empty());
}

// As the games' compiler writes mov ebp, esp. clang-cl would write 89 E5.
#define UHT_MOV_EBP_ESP __asm _emit 0x8B __asm _emit 0xEC
// Portal's proxy for m_nModelIndex, which asks the engine for a demo's protocol when the number is below -1.
int g_protocol = 0;
__declspec(naked) void AskingProxy() {
    __asm {
        push ebp
        UHT_MOV_EBP_ESP
        mov eax, [ebp + 8]
        push esi
        mov esi, [eax + 4]
        cmp esi, -1
        jge asItIs
        mov ecx, g_protocol
        mov eax, [ecx]
        call dword ptr [eax + 0x210]
        cmp eax, 0x14
        mov eax, [ebp + 0x10]
        ja store
        lea ecx, [esi * 2 + 2]
        mov word ptr [eax], cx
        pop esi
        pop ebp
        ret
    asItIs:
        mov eax, [ebp + 0x10]
    store:
        mov word ptr [eax], si
        pop esi
        pop ebp
        ret
    }
}
// Hands pOut on, stores two widths, and stores somewhere else.
__declspec(naked) void HandsOutOn() {
    __asm {
        push ebp
        UHT_MOV_EBP_ESP
        mov eax, [ebp + 0x10]
        push eax
        call dword ptr [eax + 4]
        mov eax, [ebp + 0x10]
        mov word ptr [eax], cx
        pop ebp
        ret
    }
}
__declspec(naked) void StoresTwoWidths() {
    __asm {
        push ebp
        UHT_MOV_EBP_ESP
        mov eax, [ebp + 0x10]
        jge other
        mov word ptr [eax], cx
        pop ebp
        ret
    other:
        mov dword ptr [eax], ecx
        pop ebp
        ret
    }
}
__declspec(naked) void StoresElsewhere() {
    __asm {
        push ebp
        UHT_MOV_EBP_ESP
        mov eax, [ebp + 0x10]
        mov edx, [ebp + 0xC]
        mov word ptr [edx], cx
        mov word ptr [eax], cx
        pop ebp
        ret
    }
}

void TestStoreWidth() {
    std::printf("-- receive proxy widths\n");
    const Image self(reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr)));
    const auto past = [&](void (*proxy)()) { return StoreWidthPastCalls(self, At(reinterpret_cast<const std::uint8_t*>(proxy))); };
    CHECK(StoreWidth(self, At(reinterpret_cast<const std::uint8_t*>(&AskingProxy))) == 0 && past(&AskingProxy) == 2);
    CHECK(past(&HandsOutOn) == 0 && past(&StoresTwoWidths) == 0 && past(&StoresElsewhere) == 0);
    CHECK(StoreWidth(self, At(kInt8Proxy)) == 1);
    CHECK(StoreWidth(self, At(kInt16Proxy)) == 2);
    const auto* thunks = reinterpret_cast<const std::uint8_t*>(&ThunksToInt16Proxy);
    CHECK(thunks[0] == 0xE9 && thunks[5] == 0xE9 && thunks[10] == 0xE9);
    CHECK(StoreWidth(self, At(thunks + 5)) == 2);
    CHECK(StoreWidth(self, At(kHandleProxy)) == 4);
    CHECK(StoreWidth(self, At(kSpillingProxy)) == 1);
    CHECK(StoreWidth(self, At(kCallingProxy)) == 0);
    CHECK(StoreWidth(self, At(kForwardingProxy)) == 2);
    CHECK(StoreWidth(self, At(kMisforwardingProxy)) == 0);
    CHECK(StoreWidth(self, At(kForwardThenStoreProxy)) == 0);
    CHECK(StoreWidth(self, At(kTailJumpingProxy)) == 4);
    CHECK(StoreWidth(self, At(kSwitchingProxy)) == 0);
}

void TestGetAllClasses() {
    std::printf("-- GetAllClasses by its shape\n");
    const std::uint32_t zero = At(kReturnsZero), head = At(reinterpret_cast<const void*>(&LoadsWritable)),
                        constant = At(reinterpret_cast<const void*>(&LoadsConstant));
    const auto* h = reinterpret_cast<const std::uint8_t*>(&LoadsWritable);
    const auto* c = reinterpret_cast<const std::uint8_t*>(&LoadsConstant);
    CHECK(h[0] == 0xA1 && h[5] == 0xC3);  // as the compiler built them
    CHECK(c[0] == 0xA1 && c[5] == 0xC3);
    const Image self(reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr)));
    // Slot 8 as in Half-Life 2 and slot 7 as in Left 4 Dead 2.
    std::vector<std::uint32_t> methods(16, zero);
    methods[8] = head;
    CHECK(FindGetAllClasses(self, methods) == 8);
    methods[8] = zero, methods[7] = head;
    CHECK(FindGetAllClasses(self, methods) == 7);
    // A load from read-only data is not the class list head.
    methods[3] = constant;
    CHECK(FindGetAllClasses(self, methods) == 7);
    // Two such slots cannot be told apart.
    methods[9] = head;
    CHECK(FindGetAllClasses(self, methods) == -1);
    // Past the first 16 slots it is not looked for.
    methods.assign(17, zero);
    methods[16] = head;
    CHECK(FindGetAllClasses(self, methods) == -1);
}

void TestGetClientClass() {
    std::printf("-- GetClientClass by its shape\n");
    // Used through a pointer so its vtables are kept.
    static C_BaseEntity entity;
    NetworkableBase* volatile networkable = &entity;
    CHECK(networkable->GetClientClass() == &g_entityClientClass);
    const Image self(reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr)));
    const GetClientClassMethod found = FindGetClientClass(self);
    CHECK(found.slot == 1);
    CHECK(found.clientClass == At(&g_entityClientClass));
}

void TestSplitScreen() {
    std::printf("-- the engine's split-screen manager\n");
    // Used through a pointer so its vtable is kept.
    CSplitScreen* volatile manager = g_splitScreenHolder;
    CHECK(manager->Slot0());
    const Image self(reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr)));
    const std::vector<std::uint32_t> tables = self.Vtables(".?AVCSplitScreen@@");
    CHECK(tables.size() == 1);
    if (tables.size() != 1) return;
    const std::vector<std::uint32_t> methods = self.Methods(tables[0], 32);
    const std::uint32_t zero = At(kReturnsZero), active = At(reinterpret_cast<const void*>(&ForwardsToActive)),
                        slot6 = At(reinterpret_cast<const void*>(&ForwardsToSlot6)),
                        otherActive = At(reinterpret_cast<const void*>(&OtherForwardsToActive));
    std::string why;
    // GetActiveSplitScreenPlayerSlot among the engine client's methods names the holder.
    std::vector<std::uint32_t> engineClient(140, zero);
    engineClient[126] = active;
    engineClient[127] = slot6;
    SplitScreenMethods found = FindSplitScreen(self, engineClient, why);
    CHECK(found.vtable == tables[0]);
    CHECK(found.holder == At(const_cast<CSplitScreen**>(&g_splitScreenHolder)));
    CHECK(methods.size() >= 12);
    if (methods.size() < 12) return;
    CHECK(found.getActive == methods[5]);
    CHECK(found.isValid == methods[7]);
    CHECK(found.playerEntity == methods[11]);
    // A forward to another slot names no holder.
    engineClient[126] = zero;
    found = FindSplitScreen(self, engineClient, why);
    CHECK(found.vtable == 0);
    CHECK(found.engineHasOne);
    CHECK(why.find("0 engine client methods") != std::string::npos);
    // Two globals forwarding to slot 5 cannot be told apart.
    engineClient[126] = active;
    engineClient[130] = otherActive;
    found = FindSplitScreen(self, engineClient, why);
    CHECK(found.vtable == 0);
    CHECK(why.find("2 engine client methods") != std::string::npos);
    // The same global forwarding twice is one holder.
    engineClient[130] = active;
    CHECK(FindSplitScreen(self, engineClient, why).holder == At(const_cast<CSplitScreen**>(&g_splitScreenHolder)));
}

#endif

}  // namespace

#ifdef UHT_PRERELEASE_PROFILES_DIR
#include "source_tests.prerelease.inc"
#endif

int main() {
    uht::test::Run("EyesTests", [] { EyesTests(); });
    uht::test::Run("TwoEyesTests", [] { TwoEyesTests(); });
    uht::test::Run("LateHooksTests", [] { LateHooksTests(); });
#ifdef _WIN64
    uht::test::Run("TestX64Discovery", [] { TestX64Discovery(); });
#else
    uht::test::Run("TestWalk", [] { TestWalk(); });
#endif
    uht::test::Run("TestViewRun", [] { TestViewRun(); });
    uht::test::Run("TestCalibration", [] { TestCalibration(); });
    uht::test::Run("TestFrames", [] { TestFrames(); });
    uht::test::Run("TestModOfClient", [] { TestModOfClient(); });
    uht::test::Run("TestFovs", [] { TestFovs(); });
    uht::test::Run("TestMessages", [] { TestMessages(); });
    uht::test::Run("TestProjection", [] { TestProjection(); });
    uht::test::Run("TestQuickInfoPlacement", [] { TestQuickInfoPlacement(); });
    uht::test::Run("TestVPanelOf", [] { TestVPanelOf(); });
    uht::test::Run("TestFlashlightFollow", [] { TestFlashlightFollow(); });
    uht::test::Run("TestProfile", [] { TestProfile(); });
    uht::test::Run("TestShippedProfiles", [] { TestShippedProfiles(); });
    uht::test::Run("TestGates", [] { TestGates(); });
    uht::test::Run("TestFindProp", [] { TestFindProp(); });
    uht::test::Run("TestClasses", [] { TestClasses(); });
#ifndef _WIN64
    uht::test::Run("TestStoreWidth", [] { TestStoreWidth(); });
    uht::test::Run("TestFunctionsNaming", [] { TestFunctionsNaming(); });
    uht::test::Run("TestMissingTextures", [] { TestMissingTextures(); });
    uht::test::Run("TestSurfaceDraws", [] { TestSurfaceDraws(); });
    uht::test::Run("TestConVarNamed", [] { TestConVarNamed(); });
#endif
    uht::test::Run("TestViewRect", [] { TestViewRect(); });
#ifndef _WIN64
    uht::test::Run("TestPush3DView", [] { TestPush3DView(); });
    uht::test::Run("TestPushedView", [] { TestPushedView(); });
    uht::test::Run("TestFlashlightShadow", [] { TestFlashlightShadow(); });
#endif
    uht::test::Run("TestWeaponPassAngles", [] { TestWeaponPassAngles(); });
    uht::test::Run("TestCarryPose", [] { TestCarryPose(); });
    uht::test::Run("TestCarryViewModel", [] { TestCarryViewModel(); });
    uht::test::Run("TestLightOnViewAxis", [] { TestLightOnViewAxis(); });
    uht::test::Run("TestQuaternionAxes", [] { TestQuaternionAxes(); });
    uht::test::Run("TestTraceFilter", [] { TestTraceFilter(); });
#ifndef _WIN64
    uht::test::Run("TestGetAllClasses", [] { TestGetAllClasses(); });
    uht::test::Run("TestGetClientClass", [] { TestGetClientClass(); });
    uht::test::Run("TestShapes", [] { TestShapes(); });
    uht::test::Run("TestFieldGetters", [] { TestFieldGetters(); });
    uht::test::Run("TestThrough", [] { TestThrough(); });
    uht::test::Run("TestEngineClient2004", [] { TestEngineClient2004(); });
    uht::test::Run("TestEngineClientGetters", [] { TestEngineClientGetters(); });
    uht::test::Run("TestStaticPropTest", [] { TestStaticPropTest(); });
    uht::test::Run("TestEntityList", [] { TestEntityList(); });
    uht::test::Run("TestTraceLayout", [] { TestTraceLayout(); });
    uht::test::Run("TestTargetedCrosshair", [] { TestTargetedCrosshair(); });
    uht::test::Run("TestPortalCrosshair", [] { TestPortalCrosshair(); });
    uht::test::Run("TestSplitScreen", [] { TestSplitScreen(); });
    uht::test::Run("TestViewModelCarry", [] { TestViewModelCarry(); });
#endif
#ifdef UHT_PRERELEASE_PROFILES_DIR
    uht::test::Run("PrereleaseTests", [] { PrereleaseTests(); });
#endif
    return test::Tally();
}
