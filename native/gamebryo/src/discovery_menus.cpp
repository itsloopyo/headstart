// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "discovery_steps.h"

namespace uht::gamebryo::discovery {

uint32_t MenuId(Image& image, const char* name, uint32_t lower, uint32_t upper) {
    std::vector<uint32_t> ids;
    for (uint32_t method : Methods(image, ClassVtable(image, name))) {
        const auto& code = image.Function(method);
        if (code.size() > 12) continue;
        for (const auto& i : code)
            if (i.Op() == 0xB8 && i.decoded.imm.imm32 >= lower && i.decoded.imm.imm32 <= upper)
                ids.push_back(i.decoded.imm.imm32);
    }
    return Unique(ids, std::string(name) + " menu type");
}

std::vector<std::pair<uint32_t,uint32_t>> MenuPredicates(const Code& code) {
    std::vector<std::pair<uint32_t,uint32_t>> found;
    if (code.size() >= 20) return found;
    int32_t receiver = 0;
    for (size_t n = 0; n + 2 < code.size(); ++n) {
        const auto& i = code[n];
        if (i.Call()) return {};
        if (i.Op() == 0x89 && i.Base() == 5 && i.Disp() < 0 && i.decoded.modrm_reg == 1)
            receiver = i.Disp();
        if (n < 2 || !receiver || !code[n-2].Load(0,5,receiver) ||
            code[n-1].Op() != 0x33 || code[n-1].decoded.modrm != 0xC9) continue;
        if (i.Op() == 0x83 && !i.decoded.p_66 && i.decoded.modrm_reg == 7 && i.Base() == 0 &&
            i.Index() == -1 && i.Disp() > 0 && i.Disp() % 4 == 0 &&
            code[n+1].Op() == 0x0F && code[n+1].decoded.opcode2 == 0x95 &&
            code[n+1].decoded.modrm == 0xC1 && code[n+2].Op() == 0x8A && code[n+2].decoded.modrm == 0xC1)
            found.emplace_back(static_cast<uint32_t>(i.Disp()), static_cast<uint32_t>(static_cast<int8_t>(i.decoded.imm.imm8)));
    }
    return found;
}

void DiscoverMenus(Image& image, Bindings& bindings, const Request& request) {
    auto& p = bindings.addr;
    const uint32_t menu = Command(image, "MenuMode", true);
    std::vector<uint32_t> roots;
    for (uint32_t function : image.Calls(menu)) {
        for (uint32_t called : image.Calls(function)) {
            const auto& getter = image.Function(called);
            if (getter.size() == 5 && getter[0].Op() == 0x55 && getter[2].Op() == 0xA1 &&
                getter[3].Op() == 0x5D && getter[4].Op() == 0xC3 && image.Data(getter[2].Absolute()))
                roots.push_back(called);
        }
    }
    // New Vegas: the eval calls a function that calls the interface getter
    // and a separate gameplay-mode predicate. Fallout 3 inlined both into one
    // call-free callee: mov eax,[G] ... cmp dword [eax+mode],imm8; setne al.
    std::vector<std::pair<uint32_t,uint32_t>> modeFields;
    std::vector<uint32_t> interfaces;
    std::sort(roots.begin(), roots.end());
    roots.erase(std::unique(roots.begin(), roots.end()), roots.end());
    Require(roots.size() <= 1, "MenuMode interface getter: more than one");
    if (roots.size() == 1) {
        interfaces.push_back(GlobalLoad(image, roots.front(), 0));
        for (uint32_t function : image.Calls(menu)) for (uint32_t called : image.Calls(function)) {
            const auto predicates = MenuPredicates(image.Function(called));
            modeFields.insert(modeFields.end(),predicates.begin(),predicates.end());
        }
    }
    for (uint32_t called : image.Calls(menu)) {
        const auto& code = image.Function(called);
        if (code.size() >= 20 || !image.Calls(called).empty() || code.empty() || code[0].Op() != 0xA1 ||
            !image.Data(code[0].Absolute())) continue;
        for (size_t n = 0; n + 1 < code.size(); ++n)
            if (code[n].Op() == 0x83 && code[n].decoded.modrm_reg == 7 && code[n].Base() == 0 && code[n].Index() == -1 &&
                code[n].Disp() > 0 && code[n+1].Op() == 0x0F && code[n+1].decoded.opcode2 == 0x95 &&
                code[n+1].decoded.modrm == 0xC0) {
                interfaces.push_back(code[0].Absolute());
                modeFields.emplace_back(static_cast<uint32_t>(code[n].Disp()),
                                        static_cast<uint32_t>(static_cast<int8_t>(code[n].decoded.imm.imm8)));
            }
    }
    p.interfaceManager = Unique(interfaces, "MenuMode interface singleton");
    const auto mode = Unique(modeFields, "interface gameplay mode dword and predicate");
    bindings.layout.uiMode = mode.first;
    bindings.layout.uiGameplayMode = mode.second;

    // The per-menu visibility bytes: mov al,[id + table] in a callee of the
    // eval or of its callees. The id's bounds come from the check before it:
    // New Vegas compares the argument against both ends (cmp [ebp+8],lower /
    // cmp [ebp+8],upper), Fallout 3 rebases and range-checks it
    // (lea r,[id-lower]; cmp r,count; ja).
    std::set<uint32_t> helpers;
    for (uint32_t function : image.Calls(menu)) {
        helpers.insert(function);
        for (uint32_t called : image.Calls(function)) helpers.insert(called);
    }
    std::vector<std::pair<uint32_t, uint32_t>> tables;  // table, helper
    for (uint32_t helper : helpers) for (const auto& i : image.Function(helper))
        if (i.Op() == 0x8A && i.decoded.modrm_reg == 0 && i.Base() >= 0 && i.Index() == -1 &&
            (i.decoded.flags & F_DISP32) && image.Data(static_cast<uint32_t>(i.Disp())))
            tables.emplace_back(static_cast<uint32_t>(i.Disp()), helper);
    const auto table = Unique(tables, "menu visibility indexed query");
    p.menuVisibility = table.first;
    const auto& visible = image.Function(table.second);
    std::vector<uint32_t> bounds;
    for (const auto& i : visible)
        if (i.Op() == 0x81 && i.decoded.modrm_reg == 7 && i.Base() == 5 && i.Disp() == 8) bounds.push_back(i.decoded.imm.imm32);
    std::vector<std::pair<uint32_t, uint32_t>> ranges;
    for (size_t n = 3; n < visible.size(); ++n) {
        const auto& read = visible[n];
        if (read.Op() != 0x8A || read.Disp() != static_cast<int32_t>(p.menuVisibility)) continue;
        const auto& rebase = visible[n-3];
        const auto& compare = visible[n-2];
        const auto& above = visible[n-1];
        const bool ja = above.Op() == 0x77 || (above.Op() == 0x0F && above.decoded.opcode2 == 0x87);
        // The read indexes the table with the id itself, not the rebased one,
        // so the table address is the one bounds[0] is relative to.
        if (rebase.Op() == 0x8D && rebase.Index() == -1 && rebase.Disp() < 0 && rebase.Base() >= 0 &&
            read.Base() == rebase.Base() && read.Index() == -1 &&
            (compare.Op() == 0x83 || compare.Op() == 0x81) && compare.decoded.modrm_mod == 3 &&
            compare.decoded.modrm_reg == 7 && compare.decoded.modrm_rm == rebase.decoded.modrm_reg && ja) {
            const uint32_t lower = static_cast<uint32_t>(-rebase.Disp());
            const uint32_t count = compare.Op() == 0x83 ? static_cast<uint32_t>(static_cast<int8_t>(compare.decoded.imm.imm8))
                                                        : compare.decoded.imm.imm32;
            ranges.emplace_back(lower, lower + count);
        }
    }
    Require(bounds.empty() != ranges.empty(), "menu visibility bounds in exactly one shape");
    if (!ranges.empty()) {
        const auto range = Unique(ranges, "menu visibility range check");
        bounds = {range.first, range.second};
    }
    Require(bounds.size() == 2 && bounds[0] < bounds[1] && bounds[1] - bounds[0] <= 4096 &&
            image.Data(static_cast<uint32_t>(p.menuVisibility) + bounds[0], bounds[1] - bounds[0] + 1), "menu visibility bounds");
    for (const std::string& name : request.menus) bindings.menus[name] = MenuId(image, name.c_str(), bounds[0], bounds[1]);
    bindings.hudVtable = ClassVtable(image, "HUDMainMenu");
    const uint32_t destructor = image.Read<uint32_t>(bindings.hudVtable);
    // The destructor's owner function stamps the HUD's vtable, reads the
    // singleton (the first global it loads after that store) and clears it.
    // Only that first read counts: Fallout 3 inlines smart-pointer releases
    // into the same body, which also read and clear globals.
    std::vector<uint32_t> globals;
    for (uint32_t function : image.Calls(destructor)) {
        const auto& code = image.Function(function);
        std::set<uint32_t> cleared;
        for (const auto& i : code)
            if (i.Op() == 0xC7 && i.decoded.imm.imm32 == 0 && image.Data(i.Absolute())) cleared.insert(i.Absolute());
        bool stamped = false;
        for (const auto& i : code) {
            if (i.Op() == 0xC7 && i.Base() >= 0 && i.Disp() == 0 && i.decoded.imm.imm32 == bindings.hudVtable) {
                stamped = true;
                continue;
            }
            if (stamped && (i.Op() == 0xA1 || i.Op() == 0x8B) && !i.decoded.p_66 && image.Data(i.Absolute())) {
                if (cleared.count(i.Absolute())) globals.push_back(i.Absolute());
                break;
            }
        }
    }
    p.hudMainMenu = Unique(globals, "HUDMainMenu singleton cleared by its destructor");
}

void DiscoverConsole(Image& image, Bindings& bindings) {
    // GetPlayerName opens the console. New Vegas's opener calls the interface
    // getter twice and then the console's own calls; the visibility query is
    // a short function making the opener's first six calls. Fallout 3 inlined
    // the getter: the opener and the query both start mov eax,[interface],
    // the opener calls the console accessor M three times first, the query
    // calls it exactly twice.
    const uint32_t ui = static_cast<uint32_t>(bindings.addr.interfaceManager);
    const auto loadsInterface = [&image, ui](uint32_t function, uint32_t* single) {
        std::vector<uint32_t> loads;
        for (const auto& i : image.Function(function))
            if ((i.Op() == 0xA1 || i.Op() == 0x8B) && !i.decoded.p_66 && image.Data(i.Absolute())) loads.push_back(i.Absolute());
        std::sort(loads.begin(), loads.end());
        loads.erase(std::unique(loads.begin(), loads.end()), loads.end());
        if (single) *single = loads.size() == 1 ? loads.front() : 0;
        return std::find(loads.begin(), loads.end(), ui) != loads.end();
    };
    const auto startsWithInterface = [&image, ui](uint32_t function) {
        const auto& code = image.Function(function);
        return !code.empty() && code[0].Op() == 0xA1 && code[0].Absolute() == ui;
    };
    const auto commandCalls = image.Calls(Command(image, "GetPlayerName"));
    std::vector<uint32_t> queries;
    for (uint32_t target : commandCalls) {
        const auto calls = image.Calls(target);
        uint32_t getterGlobal = 0;
        if (calls.size() >= 7 && calls[0] == calls[1] && calls[3] == calls[4] && calls[3] == calls[6] &&
            loadsInterface(calls[0], &getterGlobal) && getterGlobal == ui) {
            for (uint32_t site : image.CallSites(calls[5])) for (uint32_t entry : image.Enclosing(site, 0x100)) {
                const auto made = image.Calls(entry);
                if (made.size() == 6 && std::equal(made.begin(), made.end(), calls.begin()) && image.Function(entry).size() <= 32)
                    queries.push_back(entry);
            }
        }
        if (calls.size() >= 3 && calls[0] == calls[1] && calls[0] == calls[2] && startsWithInterface(target)) {
            for (uint32_t site : image.CallSites(calls[0])) for (uint32_t entry : image.Enclosing(site, 0x100)) {
                const auto made = image.Calls(entry);
                if (made.size() == 2 && made[0] == calls[0] && made[1] == calls[0] && image.Function(entry).size() <= 32 &&
                    startsWithInterface(entry))
                    queries.push_back(entry);
            }
        }
    }
    const uint32_t query = Unique(queries, "console visibility query");
    std::vector<uint32_t> caches;
    for (uint32_t site : image.CallSites(query)) for (uint32_t entry : image.Enclosing(site, 0x5000)) {
        const auto& code = image.Function(entry);
        for (size_t n = 0; n + 1 < code.size(); ++n)
            if (code[n].address == site && code[n+1].Op() == 0xA2 && image.Data(code[n+1].Absolute(), 1))
                caches.push_back(code[n+1].Absolute());
    }
    bindings.addr.consoleOpen = Unique(caches, "console visibility byte cache");
}

}  // namespace uht::gamebryo::discovery
