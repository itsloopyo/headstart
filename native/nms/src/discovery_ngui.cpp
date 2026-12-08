// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// Where the NGui toolkit keeps an element's parent, data, children, name,
// hidden byte and layout (NGuiLayout), read from the game's own code: its
// MXML readers name each field of an element's data as they read it, its
// child lookup walks the children and their names, and its debug view tells
// the root element by its parent.

#include <algorithm>
#include <map>
#include <optional>
#include <set>
#include <tuple>

#include "discovery_match.h"
#include "discovery_parts.h"

namespace uht::nms::discover {
namespace {

// Past this an offset is not one into an NGui element or its data.
constexpr std::int64_t kMaxField = 0x1000;
// How many instructions FindLookup follows from the name's load to the lookup's call.
constexpr int kLookupWithin = 80;
// How far before the "Root Element" lea the root test may sit.
constexpr std::size_t kRootTestWithin = 6;

// The instructions among `refs` that name one of `targets`.
std::vector<Insn> Named(const Refs& refs, const std::vector<std::uint32_t>& targets) {
    std::vector<Insn> out;
    for (const std::uint32_t t : targets)
        if (const auto i = refs.by.find(t); i != refs.by.end()) out.insert(out.end(), i->second.begin(), i->second.end());
    return out;
}

// An MXML reader: its function and, for each name it was asked for, the place
// that name is read into and the reader called for it.
struct ReaderAt {
    std::uint32_t function;
    std::vector<Field> fields;
};

// The one function that reads every one of `names` as a field, each into one
// place by one reader; nothing with `why` set otherwise.
std::optional<ReaderAt> Reader(const Image& img, const std::vector<Chunk>& chunks, const Refs& refs, const std::vector<const char*>& names,
                               std::string& why) {
    std::vector<std::vector<std::uint32_t>> at;
    for (const char* n : names) {
        at.push_back(Strings(img, n));
        if (at.back().empty()) {
            why = Format("\"%s\" is not in the image", n);
            return std::nullopt;
        }
    }
    std::set<std::uint32_t> functions;
    for (const Insn& r : Named(refs, at[0]))
        if (const std::uint32_t f = PrimaryAt(chunks, r.rva)) functions.insert(f);
    std::vector<ReaderAt> found;
    for (const std::uint32_t f : functions) {
        const auto fields = ReaderFields(FunctionCode(img, chunks, f));
        ReaderAt reader{f, {}};
        for (const auto& copies : at) {
            std::set<Field> into;
            for (const std::uint32_t c : copies)
                if (const auto i = fields.find(c); i != fields.end()) into.insert(i->second.begin(), i->second.end());
            if (into.size() != 1) break;
            reader.fields.push_back(*into.begin());
        }
        if (reader.fields.size() == names.size()) found.push_back(reader);
    }
    if (found.size() != 1) {
        why = Format("%zu MXML readers read \"%s\" and the fields beside it each into one place, not one", found.size(), names[0]);
        return std::nullopt;
    }
    return found[0];
}

// The toolkit's child lookup by name, as the HUD calls it on the crosshair gui
// for its RETICLE layer (LookupCall).
std::optional<std::uint32_t> FindLookup(const Image& img, const Refs& refs, std::uint32_t gui, std::string& why) {
    std::set<std::uint32_t> lookups;
    for (const Insn& r : Named(refs, Strings(img, "RETICLE")))
        if (const std::optional<std::uint32_t> l = LookupCall(Decode(img, r.rva, kLookupWithin), r.RipTarget(), gui)) lookups.insert(*l);
    if (lookups.size() != 1) {
        why = Format("the HUD looks its RETICLE layer up in the crosshair gui by %zu functions, not one", lookups.size());
        return std::nullopt;
    }
    return *lookups.begin();
}

// The toolkit's debug view names an element "Root Element" when it has no
// parent: cmp qword [this + parent], 0 just before it picks that name.
std::optional<std::uint32_t> FindParent(const Image& img, const std::vector<Chunk>& chunks, const Refs& refs, std::string& why) {
    std::set<std::int64_t> parents;
    for (const Insn& r : Named(refs, Strings(img, "Root Element"))) {
        const std::uint32_t f = PrimaryAt(chunks, r.rva);
        if (!f) continue;
        const std::vector<Insn> code = FunctionCode(img, chunks, f);
        std::set<int> self{kRcx};
        for (std::size_t i = 0; i < code.size() && code[i].rva < r.rva; ++i) {
            const Insn& in = code[i];
            int dst = -1, src = -1;
            const bool copiesSelf = IsMovRegToReg64(in, dst, src) && self.count(src);
            const bool test = in.opcode == 0x83 && (in.reg & 7) == 7 && in.rex_w && in.has_imm && in.imm == 0 && in.HasMemory() &&
                              in.index == Insn::kNone && self.count(in.base) && in.disp > 0;
            if (test) {
                std::size_t lea = i + 1;
                while (lea < code.size() && code[lea].rva != r.rva) ++lea;
                bool jumps = false;
                for (std::size_t j = i + 1; j < lea; ++j) jumps = jumps || (code[j].relative && !insn::IsCall(code[j]) && code[j].opcode != 0xE9);
                if (lea < code.size() && lea - i <= kRootTestWithin && jumps) parents.insert(in.disp);
            }
            std::erase_if(self, [&](int reg) { return insn::Clobbers(in, reg); });
            if (copiesSelf) self.insert(dst);
        }
    }
    if (parents.size() != 1) {
        why = Format("the debug view tests %zu places in an element for a parent before naming it \"Root Element\", not one", parents.size());
        return std::nullopt;
    }
    return static_cast<std::uint32_t>(*parents.begin());
}

}  // namespace

std::optional<NGuiLayout> FindNGuiLayout(const Image& img, const std::vector<Chunk>& chunks, std::uint32_t gui, std::string& why) {
    // Every string the steps below start from is looked for in one pass over the code.
    std::vector<std::uint32_t> starts;
    for (const char* s : {"WidthPercentage", "IsHidden", "RETICLE", "Root Element"})
        for (const std::uint32_t at : Strings(img, s)) starts.push_back(at);
    const Refs refs = RefsTo(img, chunks, starts);
    if (refs.unread) {
        why = Format("%zu references to the NGui names sit in code the decoder cannot read", refs.unread);
        return std::nullopt;
    }
    // The layout data's reader, and the element data's, which reads the
    // layout in its own block at `Layout`'s place.
    const auto layout = Reader(img, chunks, refs, {"WidthPercentage", "HeightPercentage", "AnchorPercent", "PositionX", "PositionY", "Width", "Height"}, why);
    if (!layout) return std::nullopt;
    const auto data = Reader(img, chunks, refs, {"IsHidden", "ID", "Layout"}, why);
    if (!data) return std::nullopt;
    // The element data's reader must hand its Layout to the layout reader
    // found above, directly or through a function that passes it on as it
    // was given: anything else could read the layout at another place.
    const std::uint32_t handedTo = data->fields[2].second;
    if (handedTo != layout->function && !PassesOn(FunctionCode(img, chunks, handedTo), layout->function)) {
        why = Format("the element data's reader hands its Layout to RVA 0x%X, which does not pass it on to the layout reader at RVA 0x%X", handedTo,
                     layout->function);
        return std::nullopt;
    }
    const std::optional<std::uint32_t> lookup = FindLookup(img, refs, gui, why);
    if (!lookup) return std::nullopt;
    const std::int64_t name = data->fields[1].first;
    const std::optional<Children> children = ChildrenOf(FunctionCode(img, chunks, *lookup), name, why);
    if (!children) return std::nullopt;
    const std::optional<std::uint32_t> parent = FindParent(img, chunks, refs, why);
    if (!parent) return std::nullopt;
    const std::int64_t at = data->fields[2].first;
    const auto in = [&](std::size_t i) { return at + layout->fields[i].first; };
    // Each field at its place and size: the element's, then its data's.
    const std::vector<std::pair<std::int64_t, std::int64_t>> element{{*parent, 8}, {children->data, 8}, {children->count, 4}, {children->array, 8}};
    const std::vector<std::pair<std::int64_t, std::int64_t>> block{{name, 16}, {data->fields[0].first, 1}, {in(0), 1}, {in(1), 1}, {in(2), 1},
                                                                   {in(3), 4}, {in(4), 4}, {in(5), 4}, {in(6), 4}};
    for (const auto* fields : {&element, &block})
        for (std::size_t i = 0; i < fields->size(); ++i) {
            const auto [p, n] = (*fields)[i];
            bool clear = p >= 0 && p + n <= kMaxField;
            for (std::size_t j = 0; j < i; ++j) clear = clear && (p + n <= (*fields)[j].first || (*fields)[j].first + (*fields)[j].second <= p);
            if (!clear) {
                why = Format("the NGui fields found overlap or fall outside an element (%s field %zu at %lld)", fields == &element ? "element" : "data", i,
                             static_cast<long long>(p));
                return std::nullopt;
            }
        }
    const auto u = [](std::int64_t v) { return static_cast<std::uint32_t>(v); };
    NGuiLayout l;
    l.parent = *parent;
    l.data = children->data;
    l.childCount = children->count;
    l.children = children->array;
    l.name = u(name);
    l.hidden = u(data->fields[0].first);
    l.widthRelative = u(in(0));
    l.heightRelative = u(in(1));
    l.positionRelative = u(in(2));
    l.x = u(in(3));
    l.y = u(in(4));
    l.width = u(in(5));
    l.height = u(in(6));
    return l;
}

}  // namespace uht::nms::discover
