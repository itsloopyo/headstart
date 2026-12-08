// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <Windows.h>
#include <hde32.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <deque>
#include <iterator>
#include <map>
#include <set>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "gamebryo_discovery.h"

// Discovery's tools, shared by its steps (discovery_steps.h): a mapped image
// and its x86 code decoded with HDE32, what the code does with its registers,
// and the engine's anchors found in the image (native console commands,
// settings, MSVC and NetImmerse RTTI). Each throws std::runtime_error with
// what was looked for when it is missing, not the only candidate, or of
// another shape.

namespace uht::gamebryo::discovery {

inline void Require(bool condition, const std::string& reason) {
    if (!condition) throw std::runtime_error(reason);
}

template<class T>
T Unique(std::vector<T> values, const std::string& what) {
    std::sort(values.begin(), values.end());
    values.erase(std::unique(values.begin(), values.end()), values.end());
    Require(values.size() == 1, what + ": expected one candidate, found " + std::to_string(values.size()));
    return values.front();
}

struct Instruction {
    uint32_t address;
    hde32s decoded{};

    uint8_t Op() const { return decoded.opcode; }
    uint32_t End() const { return address + decoded.len; }
    bool Call() const { return Op() == 0xE8; }
    uint32_t Target() const {
        const int64_t displacement = decoded.flags & F_IMM8 ?
            static_cast<int8_t>(decoded.imm.imm8) : static_cast<int32_t>(decoded.imm.imm32);
        const int64_t target = static_cast<int64_t>(End()) + displacement;
        Require(target >= 0 && target <= UINT32_MAX, "relative branch overflows image address");
        return static_cast<uint32_t>(target);
    }
    bool Ret() const { return Op() == 0xC3 || Op() == 0xC2; }
    int Base() const {
        if (!(decoded.flags & F_MODRM) || decoded.modrm_mod == 3) return -1;
        if (decoded.flags & F_SIB) {
            return decoded.modrm_mod == 0 && decoded.sib_base == 5 ? -1 : decoded.sib_base;
        }
        return decoded.modrm_mod == 0 && decoded.modrm_rm == 5 ? -1 : decoded.modrm_rm;
    }
    int Index() const {
        return decoded.flags & F_SIB && decoded.sib_index != 4 ? decoded.sib_index : -1;
    }
    int32_t Disp() const {
        return decoded.flags & F_DISP8 ? static_cast<int8_t>(decoded.disp.disp8) :
            decoded.flags & F_DISP32 ? static_cast<int32_t>(decoded.disp.disp32) : 0;
    }
    uint32_t Absolute() const {
        if (decoded.p_seg) return 0;
        if (Op() >= 0xA0 && Op() <= 0xA3) return decoded.imm.imm32;
        if ((decoded.flags & F_MODRM) && decoded.modrm_mod != 3 && Base() == -1 && Index() == -1)
            return decoded.disp.disp32;
        return 0;
    }
    bool MovReg(int destination, int source) const {
        return decoded.modrm_mod == 3 &&
            ((Op() == 0x8B && decoded.modrm_reg == destination && decoded.modrm_rm == source) ||
             (Op() == 0x89 && decoded.modrm_rm == destination && decoded.modrm_reg == source));
    }
    bool Load(int destination, int base, int32_t offset) const {
        return Op() == 0x8B && decoded.modrm_mod != 3 && decoded.modrm_reg == destination &&
            Base() == base && Index() == -1 && Disp() == offset;
    }
};

using Code = std::vector<Instruction>;

class Image {
public:
    Image(const uint8_t* bytes, size_t size, uint32_t base) : bytes_(bytes), size_(size), base_(base) {
        Require(bytes && size >= sizeof(IMAGE_DOS_HEADER), "truncated DOS header");
        const auto dos = ReadRaw<IMAGE_DOS_HEADER>(0);
        Require(dos.e_magic == IMAGE_DOS_SIGNATURE && dos.e_lfanew >= sizeof(dos), "invalid DOS header");
        const auto nt = ReadRaw<IMAGE_NT_HEADERS32>(static_cast<uint32_t>(dos.e_lfanew));
        Require(nt.Signature == IMAGE_NT_SIGNATURE && nt.FileHeader.Machine == IMAGE_FILE_MACHINE_I386 &&
                nt.OptionalHeader.Magic == IMAGE_NT_OPTIONAL_HDR32_MAGIC, "expected PE32 x86 image");
        Require(nt.OptionalHeader.SizeOfImage == size && static_cast<uint64_t>(base) + size <= UINT32_MAX,
                "invalid mapped image extent");
        Require(nt.FileHeader.NumberOfSections > 0 && nt.FileHeader.NumberOfSections <= 96 &&
                nt.FileHeader.SizeOfOptionalHeader >= sizeof(IMAGE_OPTIONAL_HEADER32), "invalid section table");
        const uint64_t sectionOffset = static_cast<uint64_t>(dos.e_lfanew) + 24 + nt.FileHeader.SizeOfOptionalHeader;
        for (uint32_t i = 0; i < nt.FileHeader.NumberOfSections; ++i) {
            const auto section = ReadRaw<IMAGE_SECTION_HEADER>(sectionOffset + i * sizeof(IMAGE_SECTION_HEADER));
            Require(section.VirtualAddress < size && section.Misc.VirtualSize <= size - section.VirtualAddress,
                    "section outside image");
            const Range range{base + section.VirtualAddress, section.Misc.VirtualSize, section.Characteristics};
            for (const auto& other : ranges_)
                Require(static_cast<uint64_t>(range.start) + range.size <= other.start ||
                        static_cast<uint64_t>(other.start) + other.size <= range.start, "overlapping sections");
            ranges_.push_back(range);
        }
        fingerprint = {nt.FileHeader.TimeDateStamp, nt.OptionalHeader.SizeOfImage, nt.OptionalHeader.CheckSum};
        std::size_t dwords = 0;
        for (const auto& range : ranges_)
            if (range.flags & IMAGE_SCN_MEM_READ && !(range.flags & IMAGE_SCN_MEM_EXECUTE)) dwords += range.size / 4;
        std::vector<std::pair<uint32_t, uint32_t>> pointers;
        pointers.reserve(dwords);
        for (const auto& range : ranges_) {
            if (!(range.flags & IMAGE_SCN_MEM_READ) || range.flags & IMAGE_SCN_MEM_EXECUTE) continue;
            const uint8_t* start = bytes_ + (range.start - base_);
            for (uint32_t i = 0; i + 4 <= range.size; i += 4) {
                uint32_t value;
                std::memcpy(&value, start + i, sizeof(value));
                pointers.emplace_back(value, range.start + i);
            }
        }
        Index(pointers, pointerValues_, pointerSites_);
    }

    template<class T> T ReadRaw(uint64_t offset) const {
        Require(offset <= size_ && sizeof(T) <= size_ - offset, "truncated image read");
        T value;
        std::memcpy(&value, bytes_ + offset, sizeof(value));
        return value;
    }
    template<class T> T Read(uint32_t address) const {
        Require(Readable(address, sizeof(T)), "read outside readable image section");
        return ReadRaw<T>(address - base_);
    }
    bool Readable(uint32_t address, size_t length = 1) const { return Contains(address, length, IMAGE_SCN_MEM_READ); }
    bool Exec(uint32_t address, size_t length = 1) const { return Contains(address, length, IMAGE_SCN_MEM_EXECUTE); }
    bool Data(uint32_t address, size_t length = 4) const { return Readable(address, length) && !Exec(address); }
    std::vector<uint32_t> Strings(const std::string& text) const {
        std::vector<uint32_t> found;
        for (const auto& range : ranges_) {
            if (!(range.flags & IMAGE_SCN_MEM_READ) || range.flags & IMAGE_SCN_MEM_EXECUTE) continue;
            if (range.size < text.size() + 1) continue;
            const uint8_t* start = bytes_ + (range.start - base_);
            const uint8_t* end = start + range.size - text.size();
            const auto first = static_cast<uint8_t>(text[0]);
            for (const uint8_t* p = start; (p = static_cast<const uint8_t*>(std::memchr(p, first, end - p))) != nullptr; ++p)
                if (std::memcmp(p, text.c_str(), text.size() + 1) == 0) found.push_back(range.start + static_cast<uint32_t>(p - start));
        }
        return found;
    }
    // Every data dword that holds `value`, in image order.
    std::span<const uint32_t> References(uint32_t value) const { return Lookup(pointerValues_, pointerSites_, value); }
    std::vector<uint32_t> CodeReferences(uint32_t value) const {
        std::vector<uint32_t> result;
        const auto first = static_cast<uint8_t>(value);
        for (const auto& range : ranges_) {
            if (!(range.flags & IMAGE_SCN_MEM_EXECUTE) || range.size < 4) continue;
            const uint8_t* start = bytes_ + (range.start - base_);
            const uint8_t* end = start + range.size - 3;
            for (const uint8_t* p = start; (p = static_cast<const uint8_t*>(std::memchr(p, first, end - p))) != nullptr; ++p) {
                uint32_t word;
                std::memcpy(&word, p, sizeof(word));
                if (word == value) result.push_back(range.start + static_cast<uint32_t>(p - start));
            }
        }
        return result;
    }
    // Every E8 rel32 in executable sections whose target is in the image,
    // indexed on first use: discovery asks for the callers of dozens of
    // functions, and a pass over the code per question took most of its time.
    std::span<const uint32_t> CallSites(uint32_t target) {
        if (!callsIndexed_) {
            callsIndexed_ = true;
            std::vector<std::pair<uint32_t, uint32_t>> calls;
            for (const auto& range : ranges_) {
                if (!(range.flags & IMAGE_SCN_MEM_EXECUTE) || range.size < 5) continue;
                const uint8_t* start = bytes_ + (range.start - base_);
                const uint8_t* end = start + range.size - 4;
                for (const uint8_t* p = start; (p = static_cast<const uint8_t*>(std::memchr(p, 0xE8, end - p))) != nullptr; ++p) {
                    int32_t rel;
                    std::memcpy(&rel, p + 1, sizeof(rel));
                    const uint32_t address = range.start + static_cast<uint32_t>(p - start);
                    const int64_t resolved = static_cast<int64_t>(address) + 5 + rel;
                    if (resolved >= base_ && resolved < static_cast<int64_t>(base_) + static_cast<int64_t>(size_))
                        calls.emplace_back(static_cast<uint32_t>(resolved), address);
                }
            }
            Index(calls, callTargets_, callSites_);
        }
        return Lookup(callTargets_, callSites_, target);
    }
    std::vector<uint32_t> Enclosing(uint32_t address, uint32_t limit = 0x2000) {
        std::vector<uint32_t> functions;
        const uint32_t minimum = address > limit ? address - limit : 0;
        for (uint32_t entry = address & ~15u; entry >= minimum && entry >= 16; entry -= 16) {
            if (!Exec(entry) || !Readable(entry - 1) || Read<uint8_t>(entry - 1) != 0xCC) continue;
            try {
                const auto& function = Function(entry);
                if (std::any_of(function.begin(), function.end(), [address](const Instruction& i) { return i.address == address; }))
                    functions.push_back(entry);
            } catch (const std::runtime_error&) {
                // Padding is only an entry candidate; a valid control-flow decode establishes its boundary.
            }
        }
        return functions;
    }
    Instruction Decode(uint32_t address) const {
        Require(Exec(address) && Readable(address), "instruction outside executable image");
        uint8_t buffer[32]{};
        size_t available = 0;
        while (available < 16 && Exec(address + static_cast<uint32_t>(available)) &&
               Readable(address + static_cast<uint32_t>(available))) ++available;
        std::memcpy(buffer, bytes_ + address - base_, available);
        Instruction instruction{address};
        hde32_disasm(buffer, &instruction.decoded);
        Require(!(instruction.decoded.flags & F_ERROR) && instruction.decoded.len &&
                instruction.decoded.len <= available, "invalid or truncated x86 instruction");
        Require(!instruction.decoded.p_67, "unsupported x86 address-size override");
        return instruction;
    }
    const Code& Function(uint32_t entry) {
        const auto existing = functions_.find(entry);
        if (existing != functions_.end()) return existing->second;
        std::map<uint32_t, Instruction> instructions;
        std::deque<uint32_t> pending{entry};
        while (!pending.empty()) {
            uint32_t address = pending.front(); pending.pop_front();
            while (!instructions.count(address)) {
                Require(address >= entry && address - entry < 0x20000 && instructions.size() < 20000,
                        "function exceeds bounded decode window");
                const auto inst = Decode(address);
                Require(inst.Op() != 0xCC, "function runs into padding");
                const auto next = instructions.lower_bound(address);
                Require(next == instructions.end() || inst.End() <= next->first, "overlapping x86 instructions");
                Require(next == instructions.begin() || std::prev(next)->second.End() <= address,
                        "branch into an instruction");
                instructions.emplace(address, inst);
                const bool conditional = (inst.Op() >= 0x70 && inst.Op() <= 0x7F) ||
                    (inst.Op() == 0x0F && inst.decoded.opcode2 >= 0x80 && inst.decoded.opcode2 <= 0x8F);
                const bool jump = inst.Op() == 0xE9 || inst.Op() == 0xEB;
                if (conditional || jump) {
                    const uint32_t target = inst.Target();
                    Require(Exec(target), "branch target outside executable image");
                    if (conditional || (target >= entry && target - entry < 0x2000)) pending.push_back(target);
                }
                if (inst.Ret() || jump || (inst.Op() == 0xFF && inst.decoded.modrm_reg == 4)) break;
                address = inst.End();
            }
        }
        Code code;
        for (const auto& pair : instructions) code.push_back(pair.second);
        return functions_.emplace(entry, std::move(code)).first->second;
    }
    std::vector<uint32_t> Calls(uint32_t entry) {
        std::vector<uint32_t> result;
        for (const auto& i : Function(entry)) if (i.Call()) {
            Require(Exec(i.Target()), "direct call outside executable image");
            result.push_back(i.Target());
        }
        return result;
    }
    std::array<uint32_t, 3> fingerprint{};
    uint32_t Base() const { return base_; }

private:
    struct Range { uint32_t start, size, flags; };
    // An index of (key, address) pairs as two arrays sorted by key, each key's
    // addresses kept in the order they were found: one allocation each, where a
    // hash map of vectors made one per distinct dword of the image's data.
    static void Index(std::vector<std::pair<uint32_t, uint32_t>>& pairs, std::vector<uint32_t>& keys,
                      std::vector<uint32_t>& addresses) {
        std::stable_sort(pairs.begin(), pairs.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        keys.reserve(pairs.size());
        addresses.reserve(pairs.size());
        for (const auto& [key, address] : pairs) {
            keys.push_back(key);
            addresses.push_back(address);
        }
    }
    static std::span<const uint32_t> Lookup(const std::vector<uint32_t>& keys, const std::vector<uint32_t>& addresses,
                                            uint32_t key) {
        const auto [first, last] = std::equal_range(keys.begin(), keys.end(), key);
        return {addresses.data() + (first - keys.begin()), static_cast<std::size_t>(last - first)};
    }
    bool Contains(uint32_t address, size_t length, uint32_t flag) const {
        for (const auto& range : ranges_)
            if ((range.flags & flag) && address >= range.start && address - range.start <= range.size &&
                length <= range.size - (address - range.start)) return true;
        return false;
    }
    const uint8_t* bytes_;
    size_t size_;
    uint32_t base_;
    std::vector<Range> ranges_;
    std::vector<uint32_t> pointerValues_, pointerSites_;
    bool callsIndexed_ = false;
    std::vector<uint32_t> callTargets_, callSites_;
    std::map<uint32_t, Code> functions_;
};

// ---- x86 code ------------------------------------------------------------------

// A float load from memory: x87 fld dword (D9 /0) or SSE movss (F3 0F 10).
bool FloatLoad(const Instruction& i);

bool SseStore(const Instruction& i);

// The general registers an instruction writes, as a mask (bit 0 eax .. bit 7
// edi). Known opcodes are modelled exactly; an unknown one-byte opcode counts
// as writing every register, so tracking across it misses rather than credits
// a stale value. Two-byte opcodes not listed write only xmm or flags (SSE
// arithmetic, moves into xmm), which is what the recompile is full of.
uint8_t WrittenRegisters(const Instruction& i);

bool Writes(const Instruction& i, int reg);

bool Unconditional(const Instruction& i);

// The instruction that last set ecx before code[n], walking back through the
// decoded body: null when a call, a jump or return (past which the code laid
// out before is another path), or nothing within sixteen instructions, comes
// first. Fallout 3's recompile schedules other work between a receiver's load
// and the call that takes it, where New Vegas's loads it just before.
const Instruction* EcxSource(const Code& code, size_t n);

size_t IndexOf(const Code& code, uint32_t address);

// Every return of the function pops `bytes` of arguments.
bool ReturnsPopping(Image& image, uint32_t function, uint32_t bytes);

uint32_t FieldGetter(Image& image, uint32_t function, bool byte);

// Where a thiscall function's receiver is held, before each instruction: in
// ecx, in registers it was copied to (mov esi,ecx), and in the frame slots it
// was spilled to and read back from. New Vegas spills ecx straight to the
// frame; Fallout 3's recompile copies it to esi or edi first, or spills that
// copy. Followed in address order, which is how these short paths are laid out.
struct ThisTrack {
    std::vector<uint8_t> regs;
    std::vector<std::set<int32_t>> slots;
    bool Reg(size_t n, int reg) const { return reg >= 0 && reg < 8 && (regs[n] >> reg & 1); }
    bool Slot(size_t n, int32_t slot) const { return slots[n].count(slot) != 0; }
    bool Based(size_t n, const Instruction& i) const { return i.Index() == -1 && Reg(n, i.Base()); }
};

ThisTrack TrackThis(const Code& code);

int32_t ReceiverSpill(const Code& code);

// Whether the receiver of `method`'s calls reaches back to the singleton in
// `global` within `depth` callers: each call site's ecx is the global's load,
// or the caller's own receiver (in ecx, a copy, or a spilled slot).
bool GlobalReceiver(Image& image, uint32_t method, uint32_t global, unsigned depth);

uint32_t AddedReceiverMember(Image& image, uint32_t target, int reg);

// ---- the engine's anchors --------------------------------------------------------

uint32_t Command(Image& image, const char* name, bool evaluate = false);

// The data global a function loads into register `reg`, or into any 32-bit
// register when `reg` is -1. New Vegas's exe loads its singletons into the
// register the next call takes; Fallout 3's recompile loads them where the
// inlined code wants them.
uint32_t GlobalLoad(Image& image, uint32_t function, int reg);

uint32_t Setting(Image& image, const char* name);

// The import address table slot of `dll`!`function`, as an absolute
// address; 0 when the image does not import it by name.
uint32_t ImportSlot(Image& image, const char* dll, const char* function);

// A Setting's value member: the INI reader stores GetPrivateProfileIntA's
// answer straight into it (call [GetPrivateProfileIntA]; mov [setting+V],
// al or eax), in both games.
uint32_t SettingValue(Image& image);

// NiObjectNET's name member: its viewer strings push it just before
// "m_kName" (push [this+N], or mov r,[this+N]; push r).
uint32_t ObjectName(Image& image);

uint32_t ClassVtable(Image& image, const std::string& name);

std::vector<uint32_t> Methods(Image& image, uint32_t table);

std::vector<uint32_t> DerivedVtables(Image& image, const char* baseName);

// A NetImmerse NiRTTI object, by its class name: built at startup as
// push parent; push "Name"; mov ecx,rtti; call constructor.
uint32_t NetRtti(Image& image, const char* name);

// The class's GetRTTI: mov eax,rtti; ret.
std::vector<uint32_t> RttiGetters(Image& image, uint32_t rtti);

// GetRTTI's slot in every NiObject vtable, read off NiCamera, which has both
// MSVC RTTI (its table's start) and a NiRTTI.
uint32_t RttiSlot(Image& image);

// The vtable of a NetImmerse class that has no MSVC RTTI: the table holding
// its GetRTTI at the GetRTTI slot. Walking back over code pointers to find the
// start overshoots where one table follows another directly.
uint32_t NetVtable(Image& image, const char* name);

}  // namespace uht::gamebryo::discovery
