// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "frame_rate_scan.h"

#include <Windows.h>

#include <algorithm>
#include <cstring>
#include <set>
#include <stdexcept>
#include <vector>

namespace uht::gamebryo::frame_rate {
namespace {

struct Section {
    std::uint32_t start = 0, end = 0;  // RVAs
    std::uint32_t flags = 0;
};

class Image {
public:
    Image(const std::uint8_t* image, std::size_t size, std::uint32_t base) : p_(image), size_(size), base_(base) {
        IMAGE_DOS_HEADER dos{};
        Read(0, &dos, sizeof dos);
        IMAGE_NT_HEADERS32 nt{};
        Read(static_cast<std::uint32_t>(dos.e_lfanew), &nt, sizeof nt);
        if (dos.e_magic != IMAGE_DOS_SIGNATURE || nt.Signature != IMAGE_NT_SIGNATURE ||
            nt.OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR32_MAGIC)
            throw std::runtime_error("the image is not a 32-bit PE");
        const std::uint32_t first = static_cast<std::uint32_t>(dos.e_lfanew) + offsetof(IMAGE_NT_HEADERS32, OptionalHeader) +
                                    nt.FileHeader.SizeOfOptionalHeader;
        for (unsigned i = 0; i < nt.FileHeader.NumberOfSections; ++i) {
            IMAGE_SECTION_HEADER s{};
            Read(first + i * static_cast<std::uint32_t>(sizeof s), &s, sizeof s);
            const std::uint32_t length = std::max(s.Misc.VirtualSize, s.SizeOfRawData);
            sections_.push_back({s.VirtualAddress, static_cast<std::uint32_t>(std::min<std::size_t>(s.VirtualAddress + length, size_)),
                                 s.Characteristics});
        }
        imports_ = nt.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    }

    std::uint32_t Base() const { return base_; }
    std::size_t Size() const { return size_; }
    const std::uint8_t* At(std::uint32_t rva) const { return p_ + rva; }

    void Read(std::uint32_t rva, void* out, std::size_t n) const {
        if (rva > size_ || n > size_ - rva) throw std::runtime_error("a read ran past the image");
        std::memcpy(out, p_ + rva, n);
    }
    std::uint32_t U32(std::uint32_t rva) const {
        std::uint32_t v = 0;
        Read(rva, &v, sizeof v);
        return v;
    }
    float F32(std::uint32_t rva) const {
        float v = 0;
        Read(rva, &v, sizeof v);
        return v;
    }
    bool Holds(std::uint32_t va) const { return va >= base_ && va - base_ < size_; }

    std::vector<Section> Code() const { return Matching(IMAGE_SCN_MEM_EXECUTE); }
    bool Writable(std::uint32_t va) const {
        if (!Holds(va)) return false;
        const std::uint32_t rva = va - base_;
        return std::any_of(sections_.begin(), sections_.end(), [rva](const Section& s) {
            return rva >= s.start && rva < s.end && (s.flags & IMAGE_SCN_MEM_WRITE);
        });
    }
    std::vector<Section> Data() const {
        std::vector<Section> out;
        for (const Section& s : sections_)
            if (!(s.flags & IMAGE_SCN_MEM_EXECUTE)) out.push_back(s);
        return out;
    }

    // The import address table slot of `dll`!`function`, as an absolute address; 0 when not imported by name.
    std::uint32_t ImportSlot(const char* dll, const char* function) const {
        for (std::uint32_t d = imports_.VirtualAddress; imports_.VirtualAddress && d + sizeof(IMAGE_IMPORT_DESCRIPTOR) <= size_;
             d += sizeof(IMAGE_IMPORT_DESCRIPTOR)) {
            IMAGE_IMPORT_DESCRIPTOR desc{};
            Read(d, &desc, sizeof desc);
            if (!desc.Name) break;
            if (_stricmp(String(desc.Name).c_str(), dll) != 0) continue;
            if (!desc.OriginalFirstThunk)
                throw std::runtime_error("the game's imports from " + std::string(dll) + " have no name table");
            const std::uint32_t names = desc.OriginalFirstThunk;
            for (std::uint32_t i = 0;; ++i) {
                const std::uint32_t entry = U32(names + 4 * i);
                if (!entry) break;
                if (!(entry & IMAGE_ORDINAL_FLAG32) && String(entry + 2) == function) return base_ + desc.FirstThunk + 4 * i;
            }
        }
        return 0;
    }

    std::string String(std::uint32_t rva) const {
        std::string s;
        while (rva < size_ && p_[rva]) s.push_back(static_cast<char>(p_[rva++]));
        return s;
    }

private:
    std::vector<Section> Matching(std::uint32_t flag) const {
        std::vector<Section> out;
        for (const Section& s : sections_)
            if (s.flags & flag) out.push_back(s);
        return out;
    }

    const std::uint8_t* p_;
    std::size_t size_;
    std::uint32_t base_;
    std::vector<Section> sections_;
    IMAGE_DATA_DIRECTORY imports_{};
};

bool At(const Image& image, std::uint32_t rva, std::initializer_list<int> bytes) {
    if (rva > image.Size() || bytes.size() > image.Size() - rva) return false;
    const std::uint8_t* p = image.At(rva);
    for (int b : bytes) {
        if (b >= 0 && *p != static_cast<std::uint8_t>(b)) return false;
        ++p;
    }
    return true;
}

// A Gamebryo setting is {vtable, value, name}: the one whose name pointer
// points at `name`.
std::uint32_t Setting(const Image& image, const std::string& name) {
    std::vector<std::uint32_t> strings;
    for (const Section& s : image.Data()) {
        const std::uint8_t* from = image.At(s.start);
        const std::uint8_t* to = image.At(s.end);
        for (const std::uint8_t* p = from; (p = std::search(p, to, name.begin(), name.end())) != to; ++p) {
            const std::uint32_t rva = static_cast<std::uint32_t>(p - image.At(0));
            if (rva + name.size() < image.Size() && image.At(rva)[name.size()] == 0 && (rva == 0 || image.At(rva)[-1] == 0))
                strings.push_back(image.Base() + rva);
        }
    }
    std::vector<std::uint32_t> settings;
    for (std::uint32_t string : strings)
        for (const Section& s : image.Data())
            for (std::uint32_t rva = (s.start + 3) & ~3u; rva + 4 <= s.end; rva += 4)
                if (image.U32(rva) == string && rva >= 8 && image.Holds(image.U32(rva - 8)) && image.Writable(image.Base() + rva - 4))
                    settings.push_back(image.Base() + rva - 8);
    if (settings.size() != 1)
        throw std::runtime_error("the setting " + name + " was found " + std::to_string(settings.size()) + " times, not once");
    return settings[0];
}

// Every code position whose 4 bytes hold `va`, as RVAs of those 4 bytes.
std::vector<std::uint32_t> Mentions(const Image& image, std::uint32_t va) {
    std::vector<std::uint32_t> out;
    std::uint8_t needle[4];
    std::memcpy(needle, &va, 4);
    for (const Section& s : image.Code()) {
        const std::uint8_t* from = image.At(s.start);
        const std::uint8_t* to = image.At(s.end);
        for (const std::uint8_t* p = from; (p = std::search(p, to, needle, needle + 4)) != to; ++p)
            out.push_back(static_cast<std::uint32_t>(p - image.At(0)));
    }
    return out;
}

// The mention at `at` is the disp32 of a 32-bit load into a register:
// mov eax, [va] / mov r32, [va] / movss xmm, [va] / divss xmm, [va].
bool Loads(const Image& image, std::uint32_t at) {
    if (at >= 1 && image.At(at)[-1] == 0xA1) return true;
    if (at < 2) return false;
    const std::uint8_t modrm = image.At(at)[-1];
    if ((modrm & 0xC7) != 0x05) return false;
    if (image.At(at)[-2] == 0x8B) return true;
    return at >= 4 && image.At(at)[-4] == 0xF3 && image.At(at)[-3] == 0x0F && (image.At(at)[-2] == 0x10 || image.At(at)[-2] == 0x5E);
}

// The address the reader of the clamp setting's value (at `value`) stores the clamped frame length into,
// and 0 into when the clamp is 0: `movss [t], xmm` and `mov dword [t], 0` within 0x60 bytes of the load.
std::uint32_t ClampField(const Image& image, std::uint32_t value) {
    std::set<std::uint32_t> fields;
    for (std::uint32_t load : Mentions(image, value)) {
        if (!Loads(image, load)) continue;
        std::set<std::uint32_t> stored, zeroed;
        for (std::uint32_t i = load + 4; i + 10 < image.Size() && i < load + 0x60; ++i) {
            if (At(image, i, {0xF3, 0x0F, 0x11}) && (image.At(i)[3] & 0xC7) == 0x05) stored.insert(image.U32(i + 4));
            if (At(image, i, {0xC7, 0x05}) && image.U32(i + 6) == 0) zeroed.insert(image.U32(i + 2));
        }
        for (std::uint32_t t : stored)
            if (zeroed.count(t) && image.Writable(t)) fields.insert(t);
    }
    if (fields.size() != 1)
        throw std::runtime_error("the clamp setting's readers store into " + std::to_string(fields.size()) +
                                 " timer fields, not one");
    return *fields.begin();
}

// Functions called with ecx = `object`: `mov ecx, object` then a call within 16 bytes.
std::set<std::uint32_t> MethodsCalledOn(const Image& image, std::uint32_t object) {
    std::set<std::uint32_t> out;
    for (std::uint32_t m : Mentions(image, object)) {
        if (m < 1 || image.At(m)[-1] != 0xB9) continue;
        for (std::uint32_t i = m + 4; i + 5 <= image.Size() && i < m + 20; ++i) {
            if (image.At(i)[0] != 0xE8) continue;
            const std::uint32_t target = image.Base() + i + 5 + image.U32(i + 1);
            if (image.Holds(target)) out.insert(target);
            break;
        }
    }
    return out;
}

// The body of the function at `va`: up to the int3 padding after it.
std::pair<std::uint32_t, std::uint32_t> Body(const Image& image, std::uint32_t va) {
    const std::uint32_t start = va - image.Base();
    std::uint32_t end = start;
    while (end + 1 < image.Size() && end < start + 0x200 && !(image.At(end)[0] == 0xCC && image.At(end)[1] == 0xCC)) ++end;
    return {start, end};
}

std::vector<std::uint32_t> Occurrences(const Image& image, std::uint32_t from, std::uint32_t to, std::initializer_list<int> bytes) {
    std::vector<std::uint32_t> out;
    for (std::uint32_t i = from; i + bytes.size() <= to; ++i)
        if (At(image, i, bytes)) out.push_back(i);
    return out;
}

// The New Vegas timer: the clamp setting object at `setting` is passed to an accessor, the value it
// returns is pushed, and a method of the timer that stores a float into the clamp field takes it:
// mov ecx, setting; call; mov eax, [eax]; push eax; mov ecx, timer; call.
std::uint32_t TimerHandedClamp(const Image& image, std::uint32_t setting) {
    std::set<std::uint32_t> timers;
    for (std::uint32_t m : Mentions(image, setting)) {
        if (!At(image, m - 1, {0xB9, -1, -1, -1, -1, 0xE8, -1, -1, -1, -1, 0x8B, 0x00, 0x50, 0xB9, -1, -1, -1, -1, 0xE8, -1, -1, -1, -1}))
            continue;
        const std::uint32_t timer = image.U32(m + 13), setter = image.Base() + m + 22 + image.U32(m + 18);
        if (!image.Writable(timer) || !image.Holds(setter)) continue;
        const auto [start, end] = Body(image, setter);
        if (!Occurrences(image, start, end, {0xD9, 0x59, kNewVegasFields.clamp}).empty()) timers.insert(timer);  // fstp [ecx+clamp]
    }
    if (timers.size() != 1)
        throw std::runtime_error("the clamp setting is handed to " + std::to_string(timers.size()) + " timers, not one");
    return *timers.begin();
}

// The functions the short function at `va` calls, for a method that only fetches the tick and passes it on.
std::set<std::uint32_t> CalledFrom(const Image& image, std::uint32_t va) {
    std::set<std::uint32_t> out;
    const auto [start, end] = Body(image, va);
    if (end - start > 0x30) return out;
    for (std::uint32_t i : Occurrences(image, start, end, {0xE8, -1, -1, -1, -1})) {
        const std::uint32_t target = image.Base() + i + 5 + image.U32(i + 1);
        if (image.Holds(target)) out.insert(target);
    }
    return out;
}

// Whether the function at `va` is the timer's update, of the shape the header
// describes. Fills floor, cap and multiplier when it is.
bool IsUpdate(const Image& image, std::uint32_t va, std::uint32_t sleepSlot, Timer& t) {
    constexpr Fields f = kFallout3Fields;
    const auto [start, end] = Body(image, va);
    // push ecx; push esi; mov esi, ecx; push edi; mov edi, [esp+0x10] (the tick);
    // sub edi, [esi+0x14]; cmp byte [esi], 0
    if (!At(image, start, {0x51, 0x56, 0x8B, 0xF1, 0x57, 0x8B, 0x7C, 0x24, 0x10, 0x2B, 0x7E, f.startTick, 0x80, 0x3E, kDisabled}))
        return false;
    const auto has = [&](std::initializer_list<int> bytes) { return !Occurrences(image, start, end, bytes).empty(); };
    if (!has({0xF3, 0x0F, 0x10, 0x46, f.clamp}) || !has({0xC6, 0x46, f.noTimePassed, 0x01}) ||
        !has({0xF3, 0x0F, 0x11, 0x46, f.step}) || !has({0x89, 0x7E, f.elapsedMs}) || !has({0xC2, 0x04, 0x00}))
        return false;
    std::uint8_t slot[4];
    std::memcpy(slot, &sleepSlot, 4);
    if (!has({0xFF, 0x15, slot[0], slot[1], slot[2], slot[3]})) return false;
    // cmp ecx, cap ... cmp ecx, floor (imm8)
    const auto caps = Occurrences(image, start, end, {0x81, 0xF9});
    const auto floors = Occurrences(image, start, end, {0x83, 0xF9});
    if (caps.size() != 1 || floors.size() != 1 || floors[0] < caps[0]) return false;
    t.capMs = image.U32(caps[0] + 2);
    t.floorMs = image.At(floors[0])[2];
    // The step is scaled by 0.001 (a constant) and then by the multiplier, which the game writes.
    std::vector<std::uint32_t> multipliers;
    for (std::uint32_t i : Occurrences(image, start, end, {0xF3, 0x0F, 0x59, 0x05}))
        if (image.Writable(image.U32(i + 4))) multipliers.push_back(image.U32(i + 4));
    if (multipliers.size() != 1 || t.floorMs == 0 || t.capMs <= t.floorMs) return false;
    t.multiplier = multipliers[0];
    return true;
}

// The same for New Vegas's update, compiled without optimisation: `this` and the
// locals sit in the stack frame, and the arithmetic is x87.
bool IsNewVegasUpdate(const Image& image, std::uint32_t va, std::uint32_t sleepSlot, Timer& t) {
    constexpr Fields f = kNewVegasFields;
    const auto [start, end] = Body(image, va);
    // push ebp; mov ebp, esp; sub esp, n; mov [this], ecx; mov eax, [this]; mov ecx, [ebp+8] (the tick);
    // sub ecx, [eax+startTick]; mov [now], ecx; mov edx, [this]; movzx eax, byte [edx]
    if (!At(image, start, {0x55, 0x8B, 0xEC, 0x83, 0xEC, -1, 0x89, 0x4D, -1, 0x8B, 0x45, -1, 0x8B, 0x4D, 0x08, 0x2B, 0x48, f.startTick,
                           0x89, 0x4D, -1, 0x8B, 0x55, -1, 0x0F, 0xB6, 0x02}))
        return false;
    std::uint8_t slot[4];
    std::memcpy(slot, &sleepSlot, 4);
    std::uint32_t from = start;
    // Each piece once, and after the one before it.
    const auto next = [&](std::initializer_list<int> bytes) {
        const auto found = Occurrences(image, start, end, bytes);
        if (found.size() != 1 || found[0] < from) return false;
        from = found[0];
        return true;
    };
    if (!next({0xD9, 0x42, f.clamp, 0xDC, 0x1D}) ||             // fld [edx+clamp]; fcomp 0.0
        !next({0x2B, 0x48, f.elapsedMs, 0x89, 0x4D}) ||         // sub ecx, [eax+elapsedMs]: the frame's milliseconds
        !next({0xC6, 0x42, f.noTimePassed, 0x01}) || !next({0xC6, 0x40, f.noTimePassed, 0x00}) ||
        !next({0x81, 0x7D, -1, -1, -1, -1, -1, 0x76}))          // cmp [ms], cap; jbe
        return false;
    t.capMs = image.U32(from + 3);
    if (!next({0x83, 0x7D, -1, -1, 0x73})) return false;        // cmp [ms], floor; jae
    t.floorMs = image.At(from)[3];
    if (!next({0xFF, 0x15, slot[0], slot[1], slot[2], slot[3]}) ||
        !next({0x89, 0x42, f.elapsedMs}) ||                     // mov [edx+elapsedMs], eax
        !next({0xD9, 0x42, f.step, 0xD9, 0x59, f.realStep}) ||  // the step, kept before the multiplier
        !next({0xD9, 0x40, f.step, 0xD8, 0x0D, -1, -1, -1, -1, -1, -1, -1, 0xD9, 0x59, f.step}))
        return false;
    t.multiplier = image.U32(from + 5);
    return next({0xC2, 0x04, 0x00}) && image.Writable(t.multiplier) && t.floorMs != 0 && t.capMs > t.floorMs;
}

// The float at `va` is read by x87 code: fld [va] or fdiv [va].
bool LoadsX87(const Image& image, std::uint32_t at) {
    return at >= 2 && (At(image, at - 2, {0xD9, 0x05}) || At(image, at - 2, {0xD8, 0x35}));
}

bool OpensWithJump(const Image& image, std::uint32_t va) {
    return At(image, va - image.Base(), {0xE9}) || At(image, va - image.Base(), {0xFF, 0x25});
}

}  // namespace

bool Find(const std::uint8_t* mapped, std::size_t size, std::uint32_t base, const std::string& clampSetting,
          const std::string& stepSetting, std::uint32_t settingValue, Timer& out, std::string& why) {
    out = {};
    try {
        const Image image(mapped, size, base);
        const std::uint32_t sleepSlot = image.ImportSlot("KERNEL32.dll", "Sleep");
        if (!sleepSlot) throw std::runtime_error("the game does not import Sleep from KERNEL32.dll");
        Timer t;
        const std::uint32_t clamp = Setting(image, clampSetting);
        const auto clampReads = Mentions(image, clamp + settingValue);
        const bool newVegas = std::none_of(clampReads.begin(), clampReads.end(), [&](std::uint32_t at) { return Loads(image, at); }) &&
                              !Mentions(image, clamp).empty();
        t.fields = newVegas ? kNewVegasFields : kFallout3Fields;
        t.othersEachFrame = t.easesEachFrame = newVegas;
        t.timer = newVegas ? TimerHandedClamp(image, clamp) : ClampField(image, clamp + settingValue) - t.fields.clamp;
        std::set<std::uint32_t> methods = MethodsCalledOn(image, t.timer);
        if (newVegas) {
            std::set<std::uint32_t> through;
            for (std::uint32_t method : methods)
                if (!OpensWithJump(image, method)) through.merge(CalledFrom(image, method));
            methods.merge(through);
        }
        std::vector<std::uint32_t> updates;
        unsigned jumps = 0;
        for (std::uint32_t method : methods) {
            if (OpensWithJump(image, method)) ++jumps;
            Timer candidate = t;
            if (newVegas ? IsNewVegasUpdate(image, method, sleepSlot, candidate) : IsUpdate(image, method, sleepSlot, candidate)) {
                updates.push_back(method);
                t = candidate;
            }
        }
        if (updates.empty() && jumps)
            throw std::runtime_error("the timer's update is not of its shape, and " + std::to_string(jumps) +
                                     " of the methods called on the timer open with a jump that is not the game's: another "
                                     "mod has already patched the frame timer");
        if (updates.size() != 1)
            throw std::runtime_error("the timer has " + std::to_string(updates.size()) +
                                     " methods of its update's shape (a floor it sleeps up to and a cap), not one");
        t.update = updates[0];
        t.physicsStep = Setting(image, stepSetting) + settingValue;
        const auto reads = Mentions(image, t.physicsStep);
        if (std::none_of(reads.begin(), reads.end(), [&](std::uint32_t at) { return Loads(image, at) || LoadsX87(image, at); }))
            throw std::runtime_error("no code reads the setting " + stepSetting);
        out = t;
        return true;
    } catch (const std::exception& e) {
        why = e.what();
        return false;
    }
}

}  // namespace uht::gamebryo::frame_rate
