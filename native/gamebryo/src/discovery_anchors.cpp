// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "discovery_core.h"

namespace uht::gamebryo::discovery {

uint32_t Command(Image& image, const char* name, bool evaluate) {
    std::vector<uint32_t> candidates;
    for (uint32_t text : image.Strings(name)) for (uint32_t reference : image.References(text))
    for (uint32_t descriptor : {reference, reference - 4}) {
        if (!image.Data(descriptor, 40)) continue;
        const auto opcode = image.Read<uint32_t>(descriptor + 8);
        const auto params = image.Read<uint16_t>(descriptor + 18);
        if (opcode > 0xFFFF || params > 16) continue;
        const auto execute = image.Read<uint32_t>(descriptor + 24);
        const auto parse = image.Read<uint32_t>(descriptor + 28);
        const auto eval = image.Read<uint32_t>(descriptor + 32);
        if (!image.Exec(execute) || !image.Exec(parse) || (evaluate && !image.Exec(eval))) continue;
        candidates.push_back(evaluate ? eval : execute);
    }
    return Unique(candidates, std::string("native command ") + name);
}

uint32_t GlobalLoad(Image& image, uint32_t function, int reg) {
    std::vector<uint32_t> values;
    for (const auto& i : image.Function(function)) {
        if (i.Op() == 0xA1 && (reg == 0 || reg < 0) && !i.decoded.p_66 && image.Data(i.Absolute())) values.push_back(i.Absolute());
        if (i.Op() == 0x8B && (reg < 0 || i.decoded.modrm_reg == reg) && !i.decoded.p_66 && image.Data(i.Absolute()))
            values.push_back(i.Absolute());
    }
    return Unique(values, "global load");
}

uint32_t Setting(Image& image, const char* name) {
    std::vector<uint32_t> settings;
    for (uint32_t text : image.Strings(name)) for (uint32_t reference : image.References(text))
        if (reference >= 8 && image.Data(reference - 8, 12) && image.Data(image.Read<uint32_t>(reference - 8)))
            settings.push_back(reference - 8);
    return Unique(settings, std::string("named setting ") + name);
}

uint32_t ImportSlot(Image& image, const char* dll, const char* function) {
    const auto dos = image.ReadRaw<IMAGE_DOS_HEADER>(0);
    const auto nt = image.ReadRaw<IMAGE_NT_HEADERS32>(static_cast<uint32_t>(dos.e_lfanew));
    const IMAGE_DATA_DIRECTORY imports = nt.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    const auto text = [&image](uint32_t rva) {
        std::string s;
        for (char c; (c = image.ReadRaw<char>(rva)) != 0; ++rva) s.push_back(c);
        return s;
    };
    if (!imports.VirtualAddress) return 0;
    for (uint32_t d = imports.VirtualAddress;; d += sizeof(IMAGE_IMPORT_DESCRIPTOR)) {
        const auto desc = image.ReadRaw<IMAGE_IMPORT_DESCRIPTOR>(d);
        if (!desc.Name) break;
        if (_stricmp(text(desc.Name).c_str(), dll) != 0) continue;
        Require(desc.OriginalFirstThunk != 0, std::string("the game's imports from ") + dll + " have no name table");
        for (uint32_t i = 0;; ++i) {
            const auto entry = image.ReadRaw<uint32_t>(desc.OriginalFirstThunk + 4 * i);
            if (!entry) break;
            if (!(entry & IMAGE_ORDINAL_FLAG32) && text(entry + 2) == function) return image.Base() + desc.FirstThunk + 4 * i;
        }
    }
    return 0;
}

uint32_t SettingValue(Image& image) {
    const uint32_t slot = ImportSlot(image, "KERNEL32.dll", "GetPrivateProfileIntA");
    Require(slot != 0, "the game imports no GetPrivateProfileIntA");
    std::vector<uint32_t> values;
    for (uint32_t at : image.CodeReferences(slot)) {
        if (at < 2 || image.Read<uint8_t>(at - 2) != 0xFF || image.Read<uint8_t>(at - 1) != 0x15) continue;
        uint32_t next = at + 4;
        // New Vegas reloads its setting pointer off the frame between the call and the store.
        for (int k = 0; k < 2; ++k) {
            const Instruction i = image.Decode(next);
            if ((i.Op() == 0x88 || i.Op() == 0x89) && i.decoded.modrm_reg == 0 && i.decoded.modrm_mod != 3 && i.Base() >= 0 &&
                i.Base() != 4 && i.Base() != 5 && i.Index() == -1 && i.Disp() > 0) {
                values.push_back(static_cast<uint32_t>(i.Disp()));
                break;
            }
            if (Writes(i, 0) || i.Call() || Unconditional(i) || !(i.decoded.flags & F_MODRM)) break;
            next = i.End();
        }
    }
    return Unique(values, "INI reader's store of GetPrivateProfileIntA's answer into a setting's value");
}

uint32_t ObjectName(Image& image) {
    std::vector<uint32_t> names;
    for (uint32_t text : image.Strings("m_kName"))
        for (uint32_t reference : image.CodeReferences(text)) {
            if (reference < 1 || image.Read<uint8_t>(reference - 1) != 0x68) continue;
            const uint32_t push = reference - 1;
            for (uint32_t entry : image.Enclosing(push)) {
                const Code& code = image.Function(entry);
                const size_t n = IndexOf(code, push);
                if (n == 0) continue;
                const auto& before = code[n - 1];
                const auto member = [](const Instruction& i) {
                    return i.decoded.modrm_mod != 3 && i.Base() >= 0 && i.Base() != 4 && i.Base() != 5 && i.Index() == -1 && i.Disp() > 0;
                };
                if (before.Op() == 0xFF && before.decoded.modrm_reg == 6 && member(before))
                    names.push_back(static_cast<uint32_t>(before.Disp()));
                else if (before.Op() >= 0x50 && before.Op() <= 0x57 && n >= 2 && code[n - 2].Op() == 0x8B &&
                         code[n - 2].decoded.modrm_reg == before.Op() - 0x50 && member(code[n - 2]))
                    names.push_back(static_cast<uint32_t>(code[n - 2].Disp()));
            }
        }
    return Unique(names, "NiObjectNET name pushed for its m_kName viewer string");
}

uint32_t ClassVtable(Image& image, const std::string& name) {
    std::vector<uint32_t> tables;
    for (uint32_t text : image.Strings(".?AV" + name + "@@")) {
        const uint32_t descriptor = text - 8;
        for (uint32_t reference : image.References(descriptor)) {
            if (reference < 12 || !image.Data(reference - 12, 20)) continue;
            const uint32_t locator = reference - 12;
            if (image.Read<uint32_t>(locator) || image.Read<uint32_t>(locator + 4) || image.Read<uint32_t>(locator + 8)) continue;
            const uint32_t hierarchy = image.Read<uint32_t>(locator + 16);
            if (!image.Data(hierarchy, 16)) continue;
            const uint32_t count = image.Read<uint32_t>(hierarchy + 8);
            const uint32_t bases = image.Read<uint32_t>(hierarchy + 12);
            if (!count || count > 128 || !image.Data(bases, count * 4)) continue;
            const uint32_t first = image.Read<uint32_t>(bases);
            if (!image.Data(first, 24) || image.Read<uint32_t>(first) != descriptor) continue;
            for (uint32_t pointer : image.References(locator)) {
                const uint32_t table = pointer + 4;
                if (image.Data(table, 8) && image.Exec(image.Read<uint32_t>(table)) &&
                    image.Exec(image.Read<uint32_t>(table + 4))) tables.push_back(table);
            }
        }
    }
    return Unique(tables, name + " primary RTTI vtable");
}

std::vector<uint32_t> Methods(Image& image, uint32_t table) {
    std::vector<uint32_t> result;
    for (uint32_t slot = 0; slot < 1024 && image.Data(table + 4 * slot); ++slot) {
        const uint32_t entry = image.Read<uint32_t>(table + 4 * slot);
        if (!image.Exec(entry)) break;
        result.push_back(entry);
    }
    Require(!result.empty() && result.size() < 1024, "unterminated vtable");
    return result;
}

std::vector<uint32_t> DerivedVtables(Image& image, const char* baseName) {
    const auto name = Unique(image.Strings(std::string(".?AV") + baseName + "@@"), "RTTI base type");
    const uint32_t descriptor = name - 8;
    std::set<uint32_t> tables;
    for (uint32_t base : image.References(descriptor)) {
        if (!image.Data(base,24) || image.Read<int32_t>(base+8) != 0 || image.Read<int32_t>(base+12) != -1) continue;
        for (uint32_t element : image.References(base)) for (uint32_t index = 0; index < 128; ++index) {
            if (element < 4*index) break;
            const uint32_t array = element - 4*index;
            for (uint32_t arrayReference : image.References(array)) {
                if (arrayReference < 12 || !image.Data(arrayReference - 12,16)) continue;
                const uint32_t hierarchy = arrayReference - 12;
                const uint32_t count = image.Read<uint32_t>(hierarchy + 8);
                if (count <= index || count > 128 || !image.Data(array,count*4)) continue;
                const uint32_t primary = image.Read<uint32_t>(array);
                if (!image.Data(primary,24)) continue;
                for (uint32_t hierarchyReference : image.References(hierarchy)) {
                    if (hierarchyReference < 16 || !image.Data(hierarchyReference - 16,20)) continue;
                    const uint32_t locator = hierarchyReference - 16;
                    if (image.Read<uint32_t>(locator) || image.Read<uint32_t>(locator+4) || image.Read<uint32_t>(locator+8) ||
                        image.Read<uint32_t>(locator+12) != image.Read<uint32_t>(primary)) continue;
                    for (uint32_t reference : image.References(locator))
                        if (image.Data(reference+4,8) && image.Exec(image.Read<uint32_t>(reference+4)) &&
                            image.Exec(image.Read<uint32_t>(reference+8))) tables.insert(reference+4);
                }
            }
        }
    }
    Require(!tables.empty(), std::string(baseName) + " derived primary vtables missing");
    return {tables.begin(),tables.end()};
}

uint32_t NetRtti(Image& image, const char* name) {
    std::vector<uint32_t> objects;
    for (uint32_t text : image.Strings(name)) for (uint32_t reference : image.CodeReferences(text)) {
        if (reference < 1 || !image.Exec(reference - 1, 10) || image.Read<uint8_t>(reference - 1) != 0x68 ||
            image.Read<uint8_t>(reference + 4) != 0xB9) continue;
        const uint32_t rtti = image.Read<uint32_t>(reference + 5);
        if (image.Data(rtti, 8)) objects.push_back(rtti);
    }
    return Unique(objects, std::string(name) + " NetImmerse RTTI object");
}

std::vector<uint32_t> RttiGetters(Image& image, uint32_t rtti) {
    std::vector<uint32_t> getters;
    for (uint32_t reference : image.CodeReferences(rtti)) {
        if (reference < 1 || !image.Exec(reference - 1, 6)) continue;
        const auto mov = image.Decode(reference - 1);
        if (mov.Op() == 0xB8 && mov.decoded.imm.imm32 == rtti && image.Decode(mov.End()).Op() == 0xC3)
            getters.push_back(reference - 1);
    }
    return getters;
}

uint32_t RttiSlot(Image& image) {
    const uint32_t table = ClassVtable(image, "NiCamera");
    const auto methods = Methods(image, table);
    std::vector<uint32_t> slots;
    for (uint32_t getter : RttiGetters(image, NetRtti(image, "NiCamera")))
        for (uint32_t slot = 0; slot < methods.size(); ++slot)
            if (methods[slot] == getter) slots.push_back(slot);
    return Unique(slots, "NiObject GetRTTI slot");
}

uint32_t NetVtable(Image& image, const char* name) {
    const uint32_t slot = RttiSlot(image);
    std::vector<uint32_t> tables;
    for (uint32_t getter : RttiGetters(image, NetRtti(image, name)))
        for (uint32_t reference : image.References(getter))
            if (reference >= 4 * slot && image.Data(reference - 4 * slot, 4 * (slot + 1))) tables.push_back(reference - 4 * slot);
    return Unique(tables, std::string(name) + " NetImmerse RTTI vtable");
}

}  // namespace uht::gamebryo::discovery
