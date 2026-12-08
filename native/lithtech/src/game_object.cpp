// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "game_object.h"

#include <stdexcept>
#include <string_view>
#include <utility>

namespace uht::lithtech {

namespace {

constexpr const char* kAgreed[] = {"on", "p0", "p1", "p2", "lights", "count", "iface", "slot", "stride"};

std::string Count(std::size_t n) { return n == 0 ? "no" : std::to_string(n); }

// A ClientFX sequence's Loop state: the one code that pushes the record name
// "LoopFX", with `linkShape` reading its link within `before` bytes ahead of
// the push and `showShape` calling the instance's Show within `after` bytes
// behind it.
struct Loop {
    std::uintptr_t at;
    std::uint32_t link;
    std::uintptr_t show;
};
std::vector<Loop> FindLoops(const Module& m, std::string_view linkShape, std::uintptr_t before, std::string_view showShape,
                            std::uintptr_t after) {
    std::vector<Loop> loops;
    for (const std::uintptr_t text : FindBytes(m, std::string("LoopFX", 7))) {
        const auto ahead = Read<std::uint8_t>(text - 1);
        if (!m.InReadOnly(text) || !ahead || *ahead != 0) continue;
        std::string push = "\x68";
        const auto address = static_cast<std::uint32_t>(text);
        push.append(reinterpret_cast<const char*>(&address), 4);
        for (const std::uintptr_t at : FindBytes(m, push)) {
            if (!m.InReadOnly(at)) continue;
            const std::vector<ShapeMatch> link = FindShape(m, linkShape, at - before, at);
            const std::vector<ShapeMatch> show = FindShape(m, showShape, at, at + after);
            if (link.size() == 1 && show.size() == 1)
                loops.push_back({link.front().at, link.front()["link"], show.front().at + ShapeSize(showShape) + show.front()["show"]});
        }
    }
    return loops;
}

}  // namespace

std::string Rtti(const std::string& className) { return ".?AV" + className + "@@"; }

Fear2LightFound FindFear2Light(const std::vector<Module>& modules) {
    std::vector<std::pair<const Module*, ShapeMatch>> ons, offs;
    for (const Module& m : modules) {
        for (ShapeMatch& s : FindShape(m, fear2_light::kTurnOn)) ons.emplace_back(&m, std::move(s));
        for (ShapeMatch& s : FindShape(m, fear2_light::kTurnOff)) offs.emplace_back(&m, std::move(s));
    }
    if (ons.size() != 1 || offs.size() != 1)
        return {std::nullopt, Count(ons.size()) + " function(s) turn a carried light on and " + Count(offs.size()) +
                                  " turn one off the way F.E.A.R. 2's Flashlight does, not one each"};
    const Module& m = *ons.front().first;
    const ShapeMatch& on = ons.front().second;
    const ShapeMatch& off = offs.front().second;
    if (offs.front().first != &m) return {std::nullopt, "the carried light's TurnOn and TurnOff are in different modules"};
    for (const char* key : kAgreed)
        if (on[key] != off[key])
            return {std::nullopt, std::string("the carried light's TurnOn and TurnOff read ") + key + " differently"};
    const std::vector<ShapeMatch> end = FindShape(m, fear2_light::kSequenceEnd, off.at, off.at + fear2_light::kTurnOffReach);
    if (end.size() != 1)
        return {std::nullopt, Count(end.size()) + " ClientFX sequence(s) sent to their End state in the carried light's TurnOff, not one"};

    const std::vector<Loop> loops = FindLoops(m, fear2_light::kLoopLink, fear2_light::kLinkBefore, fear2_light::kLoopShow,
                                              fear2_light::kShowAfter);
    if (loops.size() != 1)
        return {std::nullopt, Count(loops.size()) + " ClientFX sequence Loop state(s) create \"LoopFX\" into a link and show it, not one"};
    const Loop& loop = loops.front();
    const std::vector<ShapeMatch> show = FindShape(m, fear2_light::kShow, loop.show, loop.show + 1);
    if (show.size() != 1 || show.front()["next"] != show.front()["list"] + 4)
        return {std::nullopt, "the function the sequence's Loop state shows its effect with does not walk an effect list"};

    // Each one-byte value is a disp8 or imm8, which the processor sign-extends.
    for (const char* key : {"on", "p0", "lights", "stride", "max"})
        if (on[key] > 0x7F) return {std::nullopt, std::string("the carried light's TurnOn reads ") + key + " as a negative byte"};
    if (loop.link > 0x7F || show.front()["list"] > 0x7F)
        return {std::nullopt, "the ClientFX sequence's link or the instance's effect list is read at a negative byte"};
    if (on["max"] == 0 || on["stride"] < 4 || on["count"] < 0x80)
        return {std::nullopt, "the carried light's TurnOn walks no lights, or lights under 4 bytes apart, or counts them at +" +
                                  std::to_string(on["count"]) + ", below the 128 its four-byte offset implies"};

    Fear2Light l;
    l.module = m.name;
    l.player = {on["p0"], on["p1"], on["p2"]};
    l.on = on["on"];
    l.lights = on["lights"];
    l.stride = on["stride"];
    l.count = on["count"];
    l.max = on["max"];
    l.sequence = end.front()["sequence"];
    l.link = loop.link;
    l.effectList = show.front()["list"];
    l.turnOn = on.at;
    l.turnOff = off.at;
    l.loop = loop.at;
    return {l, {}};
}

FearLightFound FindFearLight(const std::vector<Module>& modules) {
    std::vector<std::pair<const Module*, ShapeMatch>> ons, offs;
    for (const Module& m : modules) {
        for (ShapeMatch& s : FindShape(m, fear_light::kTurnOn)) ons.emplace_back(&m, std::move(s));
        for (ShapeMatch& s : FindShape(m, fear_light::kTurnOff)) offs.emplace_back(&m, std::move(s));
    }
    if (ons.size() != 1 || offs.size() != 1)
        return {std::nullopt, Count(ons.size()) + " function(s) turn a carried light on and " + Count(offs.size()) +
                                  " turn one off the way F.E.A.R.'s Flashlight does, not one each"};
    const Module& m = *ons.front().first;
    const ShapeMatch& on = ons.front().second;
    const ShapeMatch& off = offs.front().second;
    if (offs.front().first != &m) return {std::nullopt, "the carried light's TurnOn and TurnOff are in different modules"};
    for (const char* key : {"on", "lights", "count", "iface", "slot", "stride"})
        if (on[key] != off[key])
            return {std::nullopt, std::string("the carried light's TurnOn and TurnOff read ") + key + " differently"};
    const std::vector<ShapeMatch> end = FindShape(m, fear_light::kSequenceEnd, off.at, off.at + fear_light::kTurnOffReach);
    if (end.size() != 1)
        return {std::nullopt, Count(end.size()) + " ClientFX sequence(s) sent to their End state in the carried light's TurnOff, not one"};

    const std::vector<ShapeMatch> now = FindShape(m, fear_light::kUpdateNow, on.at, on.at + fear_light::kTurnOnReach);
    if (now.size() != 1) return {std::nullopt, Count(now.size()) + " update(s) of the carried light in its TurnOn, not one"};
    const std::uintptr_t update = now.front().at + ShapeSize(fear_light::kUpdateNow) + now.front()["update"];
    const std::vector<ShapeMatch> first = FindShape(m, fear_light::kUpdate, update, update + 1);
    if (first.size() != 1) return {std::nullopt, "the carried light's update does not start by asking for its transform"};
    const std::uintptr_t transform = first.front().at + ShapeSize(fear_light::kUpdate) + first.front()["transform"];
    const std::vector<ShapeMatch> follows = FindShape(m, fear_light::kGetTransform, transform, transform + 1);
    if (follows.size() != 1)
        return {std::nullopt, "the carried light's transform is not read off the object it follows, as F.E.A.R.'s Flashlight reads it"};

    const std::vector<Loop> loops = FindLoops(m, fear_light::kLoopLink, fear_light::kLinkBefore, fear_light::kLoopShow,
                                              fear_light::kShowAfter);
    if (loops.size() != 1)
        return {std::nullopt, Count(loops.size()) + " ClientFX sequence Loop state(s) create \"LoopFX\" into a link and show it, not one"};
    const Loop& loop = loops.front();
    if (FindShape(m, fear_light::kShow, loop.show, loop.show + 1).size() != 1)
        return {std::nullopt, "the function the sequence's Loop state shows its effect with does not set a byte on the instance"};
    const std::uintptr_t vtable = FindVtable(m, Rtti("CClientFXInstance"));
    if (!vtable) return {std::nullopt, "no one vtable of the ClientFX instance (CClientFXInstance) in " + m.name};
    std::vector<ShapeMatch> lists;
    for (std::size_t i = 0; i < fear_light::kInstanceSlots; ++i) {
        const auto fn = Read<std::uint32_t>(vtable + i * 4);
        if (!fn || !m.InCode(*fn)) break;
        for (ShapeMatch& s : FindShape(m, fear_light::kUnlinked, *fn, *fn + 1)) lists.push_back(std::move(s));
    }
    if (lists.size() != 1 || lists.front()["next"] != lists.front()["list"] + 4)
        return {std::nullopt, Count(lists.size()) + " function(s) of the ClientFX instance walk its effect list as F.E.A.R.'s "
                                                     "OnLinkBroken does, not one"};

    // Each one-byte value is a disp8 or imm8, which the processor sign-extends.
    for (const char* key : {"on", "lights", "stride", "max"})
        if (on[key] > 0x7F) return {std::nullopt, std::string("the carried light's TurnOn reads ") + key + " as a negative byte"};
    if (follows.front()["follows"] > 0x7F || loop.link > 0x7F || lists.front()["next"] > 0x7F)
        return {std::nullopt, "the followed object, the ClientFX sequence's link or the instance's effect list is read at a negative byte"};
    if (on["max"] == 0 || on["stride"] < 4 || on["count"] < 0x80)
        return {std::nullopt, "the carried light's TurnOn walks no lights, or lights under 4 bytes apart, or counts them at +" +
                                  std::to_string(on["count"]) + ", below the 128 its four-byte offset implies"};

    FearLight l;
    l.module = m.name;
    l.follows = follows.front()["follows"];
    l.on = on["on"];
    l.lights = on["lights"];
    l.stride = on["stride"];
    l.count = on["count"];
    l.max = on["max"];
    l.sequence = end.front()["sequence"];
    l.link = loop.link;
    l.effectList = lists.front()["list"];
    l.turnOn = on.at;
    l.turnOff = off.at;
    l.loop = loop.at;
    return {l, {}};
}

EffectLayoutFound FindEffectLayout(const std::vector<Module>& modules) {
    struct Remove {
        const Module* m;
        const fx_light::Code* code;
        ShapeMatch at;
    };
    std::vector<Remove> removes;
    for (const Module& m : modules)
        for (const fx_light::Code& code : fx_light::kCode)
            for (ShapeMatch& s : FindShape(m, code.remove)) removes.push_back({&m, &code, std::move(s)});
    if (removes.size() != 1)
        return {std::nullopt, Count(removes.size()) + " function(s) delete a ClientFX effect by its type the way F.E.A.R.'s or "
                                                       "F.E.A.R. 2's effect module's fxDelete does, not one"};
    const Module& m = *removes.front().m;
    const fx_light::Code& code = *removes.front().code;
    const ShapeMatch& remove = removes.front().at;
    if (remove["type"] > 0x7F || remove["last"] > 0x7F)
        return {std::nullopt, "fxDelete reads the effect's type, or compares it with its last case, as a negative byte"};
    // The switch takes the type less one, so the case at index i is type i + 1.
    std::vector<std::uint32_t> banks;
    for (std::uint32_t i = 0; i <= remove["last"]; ++i) {
        const auto at = Read<std::uint32_t>(remove["table"] + i * 4);
        const std::vector<ShapeMatch> c = at ? FindShape(m, code.removeCase, *at, *at + 1) : std::vector<ShapeMatch>{};
        banks.push_back(c.size() == 1 ? c.front()["bank"] : 0);
    }

    std::vector<std::uintptr_t> creates;
    for (const std::uintptr_t text : FindBytes(m, std::string("DynaLight", 10))) {
        const auto ahead = Read<std::uint8_t>(text - 1);
        if (!m.InReadOnly(text) || !ahead || *ahead != 0) continue;
        for (const std::uintptr_t entry : FindWords(m, static_cast<std::uint32_t>(text), true)) {
            const auto create = Read<std::uint32_t>(entry + 4);
            if (create && m.InReadOnly(*create)) creates.push_back(*create);
        }
    }
    if (creates.size() != 1)
        return {std::nullopt, Count(creates.size()) + " entries of the effect table name \"DynaLight\" and its create function, not one"};
    std::vector<std::uint32_t> types;
    for (std::uintptr_t at = creates.front(); at < creates.front() + fx_light::kCreateReach; ++at) {
        const auto word = Read<std::uint32_t>(at);
        if (!word || !m.InWritable(*word)) continue;
        for (std::size_t i = 0; i < banks.size(); ++i)
            if (banks[i] == *word) types.push_back(static_cast<std::uint32_t>(i + 1));
    }
    if (types.size() != 1)
        return {std::nullopt, Count(types.size()) + " effect type(s) whose bank the \"DynaLight\" create function names, not one"};
    const std::uint32_t type = types.front();

    std::vector<ShapeMatch> constructors;
    for (ShapeMatch& s : FindShape(m, code.constructor))
        if (s["type"] == type) constructors.push_back(std::move(s));
    if (constructors.size() != 1)
        return {std::nullopt, Count(constructors.size()) + " constructor(s) of an effect of type " + std::to_string(type) +
                                  " that clear one member after setting the vtable, not one"};
    const ShapeMatch& constructor = constructors.front();
    std::size_t enumerates = 0;
    for (std::size_t i = 0; i < fx_light::kSlots; ++i) {
        const auto fn = Read<std::uint32_t>(constructor["vtable"] + i * 4);
        if (!fn || !m.InCode(*fn)) break;
        for (const ShapeMatch& s : FindShape(m, code.enumerate, *fn, *fn + 1))
            if (s["light"] == constructor["light"]) ++enumerates;
    }
    if (enumerates != 1)
        return {std::nullopt, Count(enumerates) + " function(s) of the light effect's vtable hand the member its constructor "
                                                   "clears to an object callback, not one"};
    if (constructor["light"] > (code.lightDword ? 0x7FFFFFFFu : 0x7Fu))
        return {std::nullopt, "the light effect's constructor clears its light at a negative offset"};

    EffectLayout e;
    e.module = m.name;
    e.typeOffset = remove["type"];
    e.type = type;
    e.light = constructor["light"];
    e.remove = remove.at;
    e.constructor = constructor.at;
    return {e, {}};
}

LightUpdate FindLightUpdate(const Module& m, std::uintptr_t clientVar, std::uint32_t setOffset, std::uint32_t stride,
                               std::uint32_t count) {
    if (setOffset > 0x7F || stride > 0x7F)
        throw std::runtime_error("a carried light's update is matched with its slot and stride as bytes, and " +
                                 std::to_string(setOffset > 0x7F ? setOffset : stride) + " is above 127");
    if (count < 0x80)
        throw std::runtime_error("a carried light's update is matched with its count's offset as four bytes, and " +
                                 std::to_string(count) + " is below 128, which the game would encode in one");
    std::string head = "\x8B\x0D";
    const auto var = static_cast<std::uint32_t>(clientVar);
    head.append(reinterpret_cast<const char*>(&var), 4);
    head += "\x8B\x11\x8B\x52";
    head += static_cast<char>(setOffset);
    std::string tail = "\xFF\xD2\x83\xC7\x01\x83\xC3";
    tail += static_cast<char>(stride);
    tail += "\x3B\xBE";
    tail.append(reinterpret_cast<const char*>(&count), 4);
    constexpr std::size_t kTailWithin = 16;  // the stack argument and the handle pushed between them
    constexpr std::uintptr_t kBodyReach = 0x1000;
    std::uintptr_t found = 0;
    for (const std::uintptr_t at : FindBytes(m, head)) {
        if (!m.InReadOnly(at)) continue;
        char after[kTailWithin + 16]{};
        if (!Read(at + head.size(), after, sizeof after)) continue;
        if (std::string_view(after, sizeof after).find(tail) > kTailWithin) continue;
        std::uintptr_t start = 0;
        for (std::uintptr_t p = at; p > at - kBodyReach && p > m.base; --p) {
            const auto b = Read<std::uint8_t>(p - 1);
            if (!b) break;
            if (*b == 0xCC) {
                start = p;
                break;
            }
        }
        const auto prologue = start ? Read<std::uint16_t>(start) : std::nullopt;
        if (!start || start % 16 != 0 || !prologue || *prologue != 0xEC83) continue;
        if (found && found != start) return {0, true};
        found = start;
    }
    return {found, false};
}

bool LeadsBack(std::uintptr_t object, const std::vector<std::uint32_t>& path) {
    if (path.size() != 3) throw std::logic_error("a path back to a light is three offsets");
    const auto first = Read<std::uint32_t>(object + path[0]);
    const auto second = first && *first ? Read<std::uint32_t>(*first + path[1]) : std::nullopt;
    return second && *second && *second + path[2] == object;
}

EffectList Effects(std::uintptr_t instance, std::uint32_t list, std::size_t maxEffects) {
    EffectList out;
    const std::uintptr_t head = instance + list;
    for (auto node = Read<std::uint32_t>(head + 4);; node = Read<std::uint32_t>(*node + 4)) {
        if (!node) {
            out.error = "list has a link that cannot be read";
            return out;
        }
        if (*node == head) return out;
        if (out.effects.size() == maxEffects) {
            out.error = "list runs past " + std::to_string(maxEffects) + " effects without coming back to its head";
            return out;
        }
        const auto effect = Read<std::uint32_t>(*node + 8);
        if (!effect) {
            out.error = "list has a link that cannot be read";
            return out;
        }
        const auto vtable = *effect ? Read<std::uint32_t>(*effect) : std::nullopt;
        if (!vtable || !*vtable) {
            out.error = "list holds a link to no effect, or to one with no vtable";
            return out;
        }
        out.effects.push_back(*effect);
    }
}

std::uintptr_t Located::Live() const {
    std::uintptr_t live = object;
    if (slot) {
        const auto read = Read<std::uint32_t>(slot);
        if (!read || !*read) return 0;
        live = *read;
    }
    const auto head = Read<std::uint32_t>(live);
    return head && *head == vtable ? live : 0;
}

std::optional<Located> Locate(const std::vector<Module>& modules, const std::string& className) {
    const std::string rtti = Rtti(className);
    for (const Module& m : modules) {
        const std::uintptr_t vtable = FindVtable(m, rtti);
        if (!vtable) continue;
        const Reach reach = FindObject(m, vtable);
        if (!reach.object) continue;
        return Located{m.name, vtable, reach.slot, reach.slot ? 0 : reach.object};
    }
    return std::nullopt;
}

std::uintptr_t FindMember(std::uintptr_t owner, std::uintptr_t vtable, std::uintptr_t scanBytes) {
    std::uintptr_t found = 0, reached = 0;
    for (std::uintptr_t offset = 4; offset + 4 <= scanBytes; offset += 4) {
        const auto candidate = Read<std::uint32_t>(owner + offset);
        if (!candidate) break;
        if (*candidate < 0x10000 || (*candidate & 3) != 0) continue;
        const auto head = Read<std::uint32_t>(*candidate);
        if (!head || *head != vtable) continue;
        if (reached && *candidate != reached) return 0;
        if (!found) found = offset;
        reached = *candidate;
    }
    return found;
}

}  // namespace uht::lithtech
