// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "session_access.h"

#include <algorithm>
#include <cstring>
#include <initializer_list>

#include "cameraunlock/logging/file_log.h"
#include "code_bytes.h"
#include "code_contract.h"

namespace uht::bedrock::discovery {
namespace {

// Only relocations and member offsets are masked. The called entity helpers
// have their own contracts; masking a call target alone is not enough. Where a
// later compiler emits the same function in another shape, both shapes are
// listed, each with its own offsets. The k...At constants after a contract are
// where in the matched code a masked field is read back out.
//
// The client's level getter. Masked: the owner and the reference it is reached
// through, both disp32, then the held flag, the live pointer and the level,
// each disp8.
const CodeContract kLevel{47, 0x8cb392a01f575b4eULL, {{3, 4}, {10, 4}, {21, 1}, {28, 1}, {42, 1}}};
constexpr std::size_t kLevelOwnerAt = 3;
constexpr std::size_t kLevelReferenceAt = 10;
constexpr std::size_t kLevelHeldAt = 21;
constexpr std::size_t kLevelLiveAt = 28;
constexpr std::size_t kLevelAt = 42;
// The stack cookie compared straight against memory, then (from 1.26) loaded
// into a register first.
const CodeContract kLocalPlayer{87, 0xa66e3607c2d23fd2ULL,
    {{7, 4}, {22, 4}, {32, 4}, {51, 4}, {70, 4}, {82, 4}}};
const CodeContract kLocalPlayerCookieInRegister{97, 0xa221ed6b73aeea74ULL,
    {{7, 4}, {22, 4}, {32, 4}, {51, 4}, {70, 4}, {93, 4}}};
// The same in both shapes: the local player reference, then the calls into
// the weak entity and player entity helpers, by their displacements.
constexpr std::size_t kLocalPlayerReferenceAt = 22;
constexpr std::size_t kWeakEntityCallAt = 32;
constexpr std::size_t kPlayerEntityCallAt = 51;
const CodeContract kWeakEntity{256, 0xfe4db127b5ef943eULL, {{220, 4}, {242, 4}}};
// The weak entity helper's reads of the reference it is handed in rdx before
// rdx is reused: where each read's disp8 is, and how wide the read is. The
// read of [rdx] itself has no displacement and is covered by the others.
struct ReferenceRead {
    std::size_t DispAt;
    std::uint32_t Bytes;
};
constexpr ReferenceRead kWeakEntityReferenceReads[] = {{0x10, 8}, {0x21, 4}, {0x4A, 8}, {0x52, 4}};
// The masked dword is the entity's removed flag, which moves between builds.
const CodeContract kPlayerEntity{376, 0x38ccf90f7dc17119ULL, {{363, 4}}};
const CodeContract kRemote{92, 0x53c760045ca93042ULL,
    {{14, 4}, {20, 4}, {34, 4}, {43, 4}, {58, 4}, {65, 1}, {69, 1}, {73, 1}, {76, 4}}};
// The in-game and primary getters' slots, the game member, and the server
// interface (read twice, which must agree) and its local server slot.
constexpr std::size_t kRemoteInGameSlotAt = 14;
constexpr std::size_t kRemotePrimarySlotAt = 34;
constexpr std::size_t kRemoteGameAt = 58;
constexpr std::size_t kRemoteServerInterfaceAt = 65;
constexpr std::size_t kRemoteServerInterfaceAgainAt = 69;
constexpr std::size_t kRemoteServerSlotAt = 73;
const CodeContract kInGame{86, 0x8889bdcf1f3399deULL,
    {{14, 4}, {20, 4}, {42, 4}, {51, 4}, {61, 4}, {68, 4}}};
constexpr std::size_t kInGameLevelSlotAt = 42;
constexpr std::size_t kInGameMultiplayerSlotAt = 61;
const CodeContract kPrimary{11, 0x4a17aedd2de72a2cULL, {{2, 4}}};
constexpr std::size_t kPrimaryFlagAt = 2;
// The level data getter checks its reference is set before returning the data
// member: through the assert handler, and (from 1.26) with the asserts compiled
// down to a trap. Reference is where the reference member is read, Data the
// data member, and ReferenceAgain where the reference is read a second time,
// which must be the same member.
struct LevelDataShape {
    CodeContract Contract;
    std::size_t Reference;
    std::size_t ReferenceAgain;
    std::size_t Data;
};
const LevelDataShape kLevelDataAsserted{{161, 0xab584ecc93ba3da1ULL,
    {{11, 4}, {21, 4}, {33, 4}, {40, 4}, {47, 4}, {53, 4}, {58, 4}, {80, 4},
     {92, 4}, {104, 4}, {111, 4}, {118, 4}, {124, 4}, {129, 4}, {151, 4}}}, 11, 80, 151};
const LevelDataShape kLevelDataTrapped{{52, 0x1e0fa899948ebeabULL, {{3, 4}, {20, 4}}}, 3, 3, 20};
// A level getter returning the address of a member of the level data.
const CodeContract kDataMember{31, 0xfcca29f592a56fc6ULL, {{10, 4}, {16, 4}, {22, 4}}};
constexpr std::size_t kDataMemberDataSlotAt = 10;
constexpr std::size_t kDataMemberAt = 22;
const CodeContract kMultiplayer{32, 0x98f9a84821db8f08ULL, {{10, 4}, {16, 4}, {23, 4}}};
constexpr std::size_t kMultiplayerDataSlotAt = 10;
constexpr std::size_t kMultiplayerFlagAt = 23;
// The bucket index scaled in a scratch register, then (from 1.26) in place.
const CodeContract kRoster{131, 0x3e11f9cff4d6f4edULL, {{3, 4}, {122, 4}}};
const CodeContract kRosterScaledInPlace{115, 0x6fb04b69a3fe9cc8ULL, {{3, 4}, {106, 4}}};
constexpr std::size_t kRosterPlayerListAt = 3;
const CodeContract kLocalServer{12, 0xcce9eb1b49a58148ULL, {{3, 4}}};
constexpr std::size_t kLocalServerAt = 3;

// How far into a vtable its slots are searched.
constexpr std::uint32_t kVtableSearchBytes = 0x1000;
// How far past a vtable load the call through it may start: the moves that
// set up its arguments.
constexpr std::size_t kCountCallWindow = 12;

bool InRange(std::uintptr_t address, std::size_t bytes, std::uintptr_t start,
             std::size_t size) {
    return address >= start && bytes <= size && address - start <= size - bytes;
}

bool IsCode(const ModuleImage& image, const unsigned char* code, const CodeContract& contract) {
    return InRange(reinterpret_cast<std::uintptr_t>(code), contract.Size,
                   reinterpret_cast<std::uintptr_t>(image.Base) + image.TextRva, image.TextSize)
        && MatchesContract(code, contract.Size, contract);
}

bool IsCode(const ModuleImage& image, const unsigned char* code, const CodeContract& first,
            const CodeContract& second) {
    return IsCode(image, code, first) || IsCode(image, code, second);
}

const unsigned char* Virtual(const ModuleImage& image, const void* vtable, std::uint32_t slot) {
    const auto address = reinterpret_cast<std::uintptr_t>(vtable) + slot;
    if (slot % sizeof(void*) != 0 ||
        !InRange(address, sizeof(void*), reinterpret_cast<std::uintptr_t>(image.Base) +
                 image.RdataRva, image.RdataSize)) {
        return nullptr;
    }
    // A vtable holds addresses for where the image was loaded, which need not
    // be where it is read.
    std::uintptr_t target;
    std::memcpy(&target, reinterpret_cast<const void*>(address), sizeof(target));
    return image.Base + (target - image.Loaded);
}

const unsigned char* FindVirtual(const ModuleImage& image, const void* vtable,
                                  const CodeContract& first, const CodeContract& second) {
    const unsigned char* found = nullptr;
    for (std::uint32_t slot = 0; slot < kVtableSearchBytes; slot += sizeof(void*)) {
        const unsigned char* code = Virtual(image, vtable, slot);
        if (!IsCode(image, code, first, second)) {
            continue;
        }
        if (found != nullptr && found != code) {
            return nullptr;
        }
        found = code;
    }
    return found;
}

const unsigned char* FindVirtual(const ModuleImage& image, const void* vtable,
                                  const CodeContract& contract) {
    return FindVirtual(image, vtable, contract, contract);
}

const unsigned char* CallTarget(const unsigned char* code, std::size_t displacement) {
    std::int32_t value;
    std::memcpy(&value, code + displacement, sizeof(value));
    return reinterpret_cast<const unsigned char*>(
        reinterpret_cast<std::uintptr_t>(code) + displacement + sizeof(value) + value);
}

bool ResolveData(const ModuleImage& image, const void* vtable, std::uint32_t slot,
                  std::uint32_t& reference, std::uint32_t& data) {
    const unsigned char* getter = Virtual(image, vtable, slot);
    for (const LevelDataShape* shape : {&kLevelDataAsserted, &kLevelDataTrapped}) {
        if (!IsCode(image, getter, shape->Contract) ||
            Read32(getter + shape->Reference) != Read32(getter + shape->ReferenceAgain)) {
            continue;
        }
        reference = Read32(getter + shape->Reference);
        data = Read32(getter + shape->Data);
        return true;
    }
    return false;
}

// A getter of a pointer member: mov rax, [rcx + member]; ret. The level
// hands out its player list so, and its pick as a pair: the hit result at the
// member's pointer and the liquid hit result one HitResult on,
//   mov eax, sizeof(HitResult); add rax, [rcx + member]; ret
constexpr unsigned char kMemberGetter[] = {0x48, 0x8B, 0x81, 0, 0, 0, 0, 0xC3};
constexpr std::size_t kMemberGetterMember = 3;
constexpr unsigned char kLiquidHitGetter[] = {0xB8, 0, 0, 0, 0, 0x48, 0x03, 0x81, 0, 0, 0, 0, 0xC3};
constexpr std::size_t kLiquidHitGetterSize = 1;
constexpr std::size_t kLiquidHitGetterMember = 8;

// Whether `code` is `shape` everywhere outside the four-byte fields at `fields`.
template <std::size_t N>
bool MatchesExcept(const ModuleImage& image, const unsigned char* code, const unsigned char (&shape)[N],
                   std::initializer_list<std::size_t> fields) {
    if (!InRange(reinterpret_cast<std::uintptr_t>(code), N,
                 reinterpret_cast<std::uintptr_t>(image.Base) + image.TextRva, image.TextSize)) {
        return false;
    }
    for (std::size_t i = 0; i < N; ++i) {
        bool masked = false;
        for (const std::size_t field : fields) masked = masked || (i >= field && i < field + 4);
        if (!masked && code[i] != shape[i]) {
            return false;
        }
    }
    return true;
}

// Where in the level data the object the level's vtable `slot` hands out
// sits: 0 for the level data getter, the member for a getter of a member of
// it. False for any other slot.
bool LevelDataMember(const ModuleImage& image, const void* vtable, std::uint32_t slot, const LevelAccess& level,
                     std::uint32_t& member) {
    std::uint32_t reference, data;
    if (ResolveData(image, vtable, slot, reference, data)) {
        member = 0;
        return reference == level.DataReference && data == level.Data;
    }
    const auto code = Virtual(image, vtable, slot);
    if (!IsCode(image, code, kDataMember) ||
        !ResolveData(image, vtable, Read32(code + kDataMemberDataSlotAt), reference, data) ||
        reference != level.DataReference || data != level.Data) {
        return false;
    }
    member = Read32(code + kDataMemberAt);
    return true;
}

}  // namespace

bool ResolveClientAccess(const ModuleImage& image, const void* vtable, ClientAccess& out) {
    const auto level = FindVirtual(image, vtable, kLevel);
    const auto local = FindVirtual(image, vtable, kLocalPlayer, kLocalPlayerCookieInRegister);
    const auto remote = FindVirtual(image, vtable, kRemote);
    const auto weakEntity = local ? CallTarget(local, kWeakEntityCallAt) : nullptr;
    if (!level || !local || !remote || !IsCode(image, weakEntity, kWeakEntity) ||
        !IsCode(image, CallTarget(local, kPlayerEntityCallAt), kPlayerEntity)) {
        return false;
    }
    std::uint32_t referenceBytes = 0;
    for (const ReferenceRead& read : kWeakEntityReferenceReads) {
        referenceBytes = std::max(referenceBytes, weakEntity[read.DispAt] + read.Bytes);
    }
    const auto inGame = Virtual(image, vtable, Read32(remote + kRemoteInGameSlotAt));
    const auto primary = Virtual(image, vtable, Read32(remote + kRemotePrimarySlotAt));
    if (!IsCode(image, inGame, kInGame) || !IsCode(image, primary, kPrimary) ||
        Virtual(image, vtable, Read32(inGame + kInGameLevelSlotAt)) != level ||
        remote[kRemoteServerInterfaceAt] != remote[kRemoteServerInterfaceAgainAt]) {
        return false;
    }
    out.LevelOwner = Read32(level + kLevelOwnerAt);
    out.LevelReference = Read32(level + kLevelReferenceAt);
    out.LevelHeld = level[kLevelHeldAt];
    out.LevelLive = level[kLevelLiveAt];
    out.Level = level[kLevelAt];
    out.LocalPlayerGetter = static_cast<std::uint32_t>(local - image.Base);
    out.LocalPlayerReference = Read32(local + kLocalPlayerReferenceAt);
    out.LocalPlayerReferenceBytes = referenceBytes;
    out.MultiplayerSlot = Read32(inGame + kInGameMultiplayerSlotAt);
    out.PrimaryFlag = Read32(primary + kPrimaryFlagAt);
    out.Game = Read32(remote + kRemoteGameAt);
    out.ServerInterface = remote[kRemoteServerInterfaceAt];
    out.ServerSlot = remote[kRemoteServerSlotAt];
    return true;
}

bool ResolveLevelAccess(const ModuleImage& image, const void* vtable, const ClientAccess& client,
                        const std::vector<RulesGetter>& rules, const std::vector<CountRead>& counts,
                        LevelAccess& out) {
    const auto multiplayer = Virtual(image, vtable, client.MultiplayerSlot);
    const auto roster = FindVirtual(image, vtable, kRoster, kRosterScaledInPlace);
    if (!IsCode(image, multiplayer, kMultiplayer) || !roster ||
        !ResolveData(image, vtable, Read32(multiplayer + kMultiplayerDataSlotAt), out.DataReference, out.Data)) {
        cameraunlock::logging::Line("  the level's data getter or its player list getter is not the shape this reads.");
        return false;
    }
    bool found = false;
    for (const RulesGetter& getter : rules) {
        std::uint32_t member;
        if (!LevelDataMember(image, vtable, getter.Slot, out, member)) {
            continue;
        }
        RuleLayout layout = getter.Layout;
        layout.Vector += member;
        if (found && !(layout == out.Rules)) {
            cameraunlock::logging::Line(
                "  the level's game rule getters disagree: rules at level data +0x%X, %u bytes each, and at +0x%X, "
                "%u bytes each, behind slot 0x%X; not guessing.",
                out.Rules.Vector, out.Rules.Stride, layout.Vector, layout.Stride, getter.Slot);
            return false;
        }
        found = true;
        out.Rules = layout;
    }
    if (!found) {
        cameraunlock::logging::Line(
            "  none of the %zu vtable slots the game reads rules through is a level data getter on this level.",
            rules.size());
        return false;
    }
    out.MultiplayerFlag = Read32(multiplayer + kMultiplayerFlagAt);
    out.PlayerList = Read32(roster + kRosterPlayerListAt);

    std::optional<std::uint32_t> countAt;
    std::size_t reads = 0;
    for (std::uint32_t slot = 0; slot < kVtableSearchBytes; slot += sizeof(void*)) {
        const auto getter = Virtual(image, vtable, slot);
        if (!getter || !MatchesExcept(image, getter, kMemberGetter, {kMemberGetterMember}) ||
            Read32(getter + kMemberGetterMember) != out.PlayerList) {
            continue;
        }
        for (const CountRead& read : counts) {
            if (read.Slot != slot) continue;
            if (countAt && *countAt != read.Field) {
                cameraunlock::logging::Line(
                    "  callers of the level's player list getter (slot 0x%X) read its count at +0x%X and +0x%X; "
                    "not guessing.",
                    slot, *countAt, read.Field);
                return false;
            }
            countAt = read.Field;
            ++reads;
        }
    }
    if (!countAt) {
        cameraunlock::logging::Line(
            "  no caller of a getter of the level's player list (level +0x%X) reads the list's count.",
            out.PlayerList);
        return false;
    }
    out.PlayerCountAt = *countAt;
    cameraunlock::logging::Line("  the player list's count at +0x%X, as %zu callers of its getter read it.",
                                out.PlayerCountAt, reads);
    return true;
}

std::optional<CountRead> DecodeCountRead(const unsigned char* code, std::size_t available, std::size_t at) {
    // mov rax, [object]: REX.W, 8B, ModRM mod 00 reg rax, no SIB or rip.
    if (at < 3 || (code[at - 3] & 0xFE) != 0x48 || code[at - 2] != 0x8B || (code[at - 1] & 0xF8) != 0 ||
        (code[at - 1] & 7) == 4 || (code[at - 1] & 7) == 5) {
        return std::nullopt;
    }
    // mov rax, [rax + slot], disp32 or disp8.
    if (at + 4 > available || code[at] != 0x48 || code[at + 1] != 0x8B) return std::nullopt;
    CountRead read;
    std::size_t p;
    if (code[at + 2] == 0x80 && at + 7 <= available) {
        read.Slot = Read32(code + at + 3);
        p = at + 7;
    } else if (code[at + 2] == 0x40 && code[at + 3] < 0x80) {
        read.Slot = code[at + 3];
        p = at + 4;
    } else {
        return std::nullopt;
    }
    std::size_t call = p;
    while (call < p + kCountCallWindow && call + 6 <= available && !(code[call] == 0xFF && code[call + 1] == 0x15)) {
        ++call;
    }
    if (call >= p + kCountCallWindow || call + 6 > available) return std::nullopt;
    std::size_t q = call + 6;
    if (q < available && code[q] == 0x90) ++q;

    // cmp qword [rax + field], 0
    if (q + 5 <= available && code[q] == 0x48 && code[q + 1] == 0x83 && code[q + 2] == 0x78 && code[q + 3] < 0x80 &&
        code[q + 4] == 0) {
        read.Field = code[q + 3];
        return read;
    }
    // mov r32, [rax + field]: no REX.W, and no REX.B, which would make the
    // base r8.
    if (q < available && (code[q] & 0xF0) == 0x40) {
        if ((code[q] & 0x9) != 0) return std::nullopt;
        ++q;
    }
    if (q + 3 <= available && code[q] == 0x8B && (code[q + 1] & 0xC7) == 0x40 && code[q + 2] < 0x80) {
        read.Field = code[q + 2];
        return read;
    }
    return std::nullopt;
}

std::vector<CountRead> ResolveCountReads(const ModuleImage& image) {
    const unsigned char* const text = image.Base + image.TextRva;
    std::vector<CountRead> out;
    ForEachByte(text, 0, image.TextSize, 4, 0x48, [&](std::size_t at) {
        if (text[at + 1] != 0x8B) return;
        const auto read = DecodeCountRead(text, image.TextSize, at);
        if (read) out.push_back(*read);
    });
    return out;
}

bool ResolveHitResult(const ModuleImage& image, const void* vtable, const HitEvidence& evidence,
                      HitResultAccess& out) {
    HitResultAccess found;
    std::uint32_t foundSlot = 0;
    for (std::uint32_t slot = 0; slot + sizeof(void*) < kVtableSearchBytes; slot += sizeof(void*)) {
        const auto hit = Virtual(image, vtable, slot);
        const auto liquid = Virtual(image, vtable, slot + sizeof(void*));
        if (!hit || !liquid || !MatchesExcept(image, hit, kMemberGetter, {kMemberGetterMember}) ||
            !MatchesExcept(image, liquid, kLiquidHitGetter, {kLiquidHitGetterSize, kLiquidHitGetterMember}) ||
            Read32(hit + kMemberGetterMember) != Read32(liquid + kLiquidHitGetterMember)) {
            continue;
        }
        if (found.Member != 0) {
            cameraunlock::logging::Line("  the level carries two hit result getter pairs; not guessing.");
            return false;
        }
        found.Member = Read32(hit + kMemberGetterMember);
        found.Bytes = Read32(liquid + kLiquidHitGetterSize);
        foundSlot = slot;
    }
    if (found.Member == 0) {
        cameraunlock::logging::Line("  the level carries no hit result getter pair.");
        return false;
    }
    if (!ConfirmHitLayout(evidence, foundSlot, found.Layout)) {
        return false;
    }
    if (found.Layout.Bytes() > found.Bytes) {
        cameraunlock::logging::Line("  the hit result's fields run to +0x%zX of a %u-byte HitResult; not guessing.",
                                    found.Layout.Bytes(), found.Bytes);
        return false;
    }
    out = found;
    return true;
}

bool ResolveServerAccess(const ModuleImage& image, const void* vtable,
                         std::uint32_t slot, std::uint32_t& member) {
    const auto getter = Virtual(image, vtable, slot);
    if (!IsCode(image, getter, kLocalServer)) {
        return false;
    }
    member = Read32(getter + kLocalServerAt);
    return true;
}

}  // namespace uht::bedrock::discovery
