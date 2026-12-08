// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "discovery.h"

#include <algorithm>
#include <cstdio>
#include <utility>

namespace uht::exported {
namespace {

template <class T>
void AddOnce(std::vector<T>& to, const T& value) {
    if (std::find(to.begin(), to.end(), value) == to.end()) to.push_back(value);
}

std::string Offsets(const std::vector<std::int64_t>& offsets) {
    std::string out;
    for (const std::int64_t d : offsets) out += (out.empty() ? "" : ", ") + note::Hex(static_cast<std::uint64_t>(d));
    return out;
}

// " (a, b)" after a count, or nothing when there is none to list.
std::string Listed(const std::string& list) { return list.empty() ? "" : " (" + list + ")"; }

}  // namespace

namespace note {

std::string Hex(std::uint64_t v) {
    char buf[24];
    std::snprintf(buf, sizeof(buf), "0x%llX", static_cast<unsigned long long>(v));
    return buf;
}

std::string Where(const Game& game, std::uintptr_t at) {
    const Exports::ModuleInfo* m = game.Names().ModuleOf(at);
    return m ? m->name + "+" + Hex(at - m->base) : Hex(at);
}

std::string Places(const Game& game, const std::vector<std::uintptr_t>& at) {
    std::string out;
    for (const std::uintptr_t a : at) out += (out.empty() ? "" : ", ") + Where(game, a);
    return out;
}

}  // namespace note

Symbol Discovery::Named(const std::string& name) {
    for (const profile::Recipe& r : p_.symbols)
        if (r.name == name) return Resolve<Symbol>(symbols_, "[[symbol]] " + name, [&] { return Locate(r); });
    return game_.Names().Find(name);
}

Symbol Discovery::Function(const std::string& name) {
    Symbol s = Named(name);
    if (s.sig.data) throw std::runtime_error(name + " is a variable, not a function");
    if (s.sig.type.kind == Kind::Other && s.decorated == s.undecorated)
        throw std::runtime_error(name + " is a C export, which says nothing of its arguments");
    return s;
}

std::int64_t Discovery::Member(const std::string& name) {
    for (const profile::Member& m : p_.members)
        if (m.name == name) return Resolve<std::int64_t>(members_, "[[member]] " + name, [&] { return Locate(m); });
    throw std::runtime_error("no [[member]] is named " + name);
}

Binder Discovery::MakeBinder(std::vector<Type> hookParams, const Symbol* copier) {
    Binder b;
    b.exports = &game_.Names();
    b.mem = &mem_;
    b.hookParams = std::move(hookParams);
    b.find = [this](const std::string& name) { return Named(name); };
    b.member = [this](const std::string& name) { return Member(name); };
    if (copier)
        b.copied = [this, fn = *copier](std::int64_t member) {
            const code::ModuleCode& code = game_.CodeOf(fn.address);
            const std::string what = fn.undecorated + ", copying this+" + note::Hex(static_cast<std::uint64_t>(member));
            const std::vector<std::uintptr_t> to = Analyse(what, [&] { return code::CopyTargets(mem_, code, fn.address, member); });
            if (to.size() != 1)
                throw Undiscovered(what + ": it copies those three floats to " + std::to_string(to.size()) + " places" +
                                   Listed(note::Places(game_, to)) + "; this needs one");
            return to.front();
        };
    b.constructors = [this](const std::string& klass) {
        std::vector<Symbol> out;
        for (Symbol& s : game_.Names().FindAll(klass + "::" + klass))
            if (!s.sig.data) out.push_back(std::move(s));
        return out;
    };
    b.instances = [this](const std::vector<Symbol>& ctors) {
        std::vector<std::uintptr_t> out;
        for (const Symbol& c : ctors) {
            const code::ModuleCode& code = game_.CodeOf(c.address);
            for (const std::uintptr_t a : code::ConstructedGlobals(mem_, code.Map(), code, c.address)) AddOnce(out, a);
        }
        return out;
    };
    return b;
}

// `locate` once per name: its answer, or the Undiscovered it threw, kept.
template <class T, class F>
T Discovery::Resolve(std::map<std::string, Found<T>>& cache, const std::string& key, F&& locate) {
    if (const auto it = cache.find(key); it != cache.end()) {
        if (it->second.value) return *it->second.value;
        throw Undiscovered(it->second.failure);
    }
    if (!resolving_.insert(key).second) throw std::runtime_error(key + " is found from itself");
    try {
        const T value = locate();
        resolving_.erase(key);
        cache[key].value = value;
        return value;
    } catch (const Undiscovered& e) {
        resolving_.erase(key);
        cache[key].failure = e.what();
        throw;
    } catch (...) {
        resolving_.erase(key);
        throw;
    }
}

// A module a row names; one this build does not load is Undiscovered.
const code::ModuleCode& Discovery::ModuleFor(const std::string& what, const std::string& name) {
    return Analyse(what, [&]() -> const code::ModuleCode& { return game_.Module(name); });
}

std::vector<std::uintptr_t> Discovery::StringsIn(const std::string& what, const code::ModuleCode& code, const std::string& text) {
    const std::vector<std::uintptr_t> at = Analyse(what, [&] { return code::Strings(mem_, code.Map(), text); });
    if (at.empty()) throw Undiscovered(what + ": no string \"" + text + "\" is in " + game_.Names().ModuleOf(code.Map().base)->name);
    return at;
}

Symbol Discovery::Locate(const profile::Recipe& r) {
    const std::string what = "[[symbol]] " + r.name;
    const Located found = !r.usesString.empty()     ? LoadingString(r, what)
                          : !r.memberCallIn.empty() ? CalledOnMember(r, what)
                          : !r.calledIn.empty()     ? CalledDirectly(r, what)
                          : !r.importThunk.empty()  ? ImportThunk(r, what)
                                                    : VtableSlot(r, what);
    Symbol s;
    s.module = game_.Names().ModuleOf(found.at)->name;
    s.decorated = s.undecorated = r.name;
    s.address = found.at;
    s.sig = r.sig;
    notes_.push_back(what + " = " + note::Where(game_, found.at) + ", " + found.how);
    return s;
}

Discovery::Located Discovery::LoadingString(const profile::Recipe& r, const std::string& what) {
    const code::ModuleCode& code = ModuleFor(what, r.module);
    std::vector<std::uintptr_t> functions, leaves;
    for (const std::uintptr_t text : StringsIn(what, code, r.usesString))
        for (const code::CodeUse& u : Analyse(what, [&] { return code::Uses(mem_, code.Map(), code, text); })) {
            if (u.function) AddOnce(functions, u.function);
            else AddOnce(leaves, u.at);
        }
    if (functions.size() != 1 || !leaves.empty())
        throw Undiscovered(what + ": " + std::to_string(functions.size()) +
                           (functions.size() == 1 ? " function loads" : " functions load") + " \"" + r.usesString + "\"" +
                           Listed(note::Places(game_, functions)) +
                           (leaves.empty() ? "" : ", and code no unwind entry covers at " + note::Places(game_, leaves)) +
                           "; this needs one");
    return {functions.front(), "the one function that loads \"" + r.usesString + "\""};
}

Discovery::Located Discovery::CalledOnMember(const profile::Recipe& r, const std::string& what) {
    const Symbol in = Function(r.memberCallIn);
    const code::ModuleCode& code = game_.CodeOf(in.address);
    std::vector<std::uintptr_t> targets;
    for (const code::MemberCall& c : Analyse(what, [&] { return code::MemberCalls(mem_, code, in.address); })) AddOnce(targets, c.target);
    if (targets.size() != 1)
        throw Undiscovered(what + ": " + r.memberCallIn + " calls " + std::to_string(targets.size()) +
                           " functions on member objects of its own" + Listed(note::Places(game_, targets)) + "; this needs one");
    return {targets.front(), "the one function " + r.memberCallIn + " calls on a member object of its own"};
}

Discovery::Located Discovery::CalledDirectly(const profile::Recipe& r, const std::string& what) {
    const Symbol in = Function(r.calledIn);
    const code::ModuleCode& code = game_.CodeOf(in.address);
    const std::vector<std::uintptr_t> targets = Analyse(what, [&] { return code::DirectCalls(mem_, code, in.address); });
    if (targets.size() < static_cast<std::size_t>(r.call))
        throw Undiscovered(what + ": " + r.calledIn + " calls " + std::to_string(targets.size()) + " functions directly" +
                           Listed(note::Places(game_, targets)) + ", so no call " + std::to_string(r.call));
    return {targets[static_cast<std::size_t>(r.call - 1)],
            "function " + std::to_string(r.call) + " of the " + std::to_string(targets.size()) + " " + r.calledIn + " calls directly"};
}

Discovery::Located Discovery::ImportThunk(const profile::Recipe& r, const std::string& what) {
    const code::ModuleCode& code = ModuleFor(what, r.module);
    const std::vector<std::uintptr_t> thunks = Analyse(what, [&] { return code::ImportThunks(mem_, code.Map(), r.importThunk); });
    if (thunks.size() != 1)
        throw Undiscovered(what + ": " + std::to_string(thunks.size()) + " jumps go through the import of " + r.importThunk +
                           Listed(note::Places(game_, thunks)) + "; this needs one");
    return {thunks.front(), "the one jump through the import of " + r.importThunk};
}

Discovery::Located Discovery::VtableSlot(const profile::Recipe& r, const std::string& what) {
    const code::ModuleCode& code = ModuleFor(what, r.module);
    // Where klass holds the class whose vtable the slot is counted in: only
    // `overrides` reads a vtable other than klass's own at 0.
    std::int64_t held = 0;
    std::size_t slot = 0;
    std::string how;
    if (!r.after.empty() || !r.overrides.empty()) {
        // Its slot is read from the vtable of the class `after` or
        // `overrides` names. A class that inherits the function may hold the
        // same address in other slots too, where the linker folded functions
        // with the same code (an empty one) into one.
        const std::string& named = r.after.empty() ? r.overrides : r.after;
        const std::uintptr_t after = Function(named).address;
        const std::string owner = named.substr(0, named.rfind("::"));
        // Slots count alike in owner's vtable and the one klass holds owner's
        // in. For `after` that must be klass's own, at offset 0; an override of
        // a base held further on is reached through that base's vtable in
        // klass, by an adjustor thunk.
        if (owner != r.klass) {
            held = Analyse(what, [&] { return code::BaseOffset(mem_, code.Map(), r.klass, owner); });
            if (held != 0 && r.overrides.empty())
                throw Undiscovered(what + ": " + r.klass + " holds " + owner + " at +" + note::Hex(static_cast<std::uint64_t>(held)) +
                                   ", so its vtable is not the one " + owner + "'s slots count in");
        }
        const code::ModuleCode& ownerCode = game_.CodeOf(after);
        const std::vector<std::uintptr_t> declared = Analyse(what, [&] {
            return code::VtableEntries(mem_, ownerCode.Map(), code::ClassVtable(mem_, ownerCode.Map(), owner));
        });
        std::vector<std::size_t> slots;
        for (std::size_t i = 0; i < declared.size(); ++i)
            if (declared[i] == after) slots.push_back(i);
        if (slots.size() != 1)
            throw Undiscovered(what + ": " + named + " is in " + std::to_string(slots.size()) + " slots of the vtable of " + owner +
                               "; this needs one");
        slot = slots.front() + (r.after.empty() ? 0 : 1);
        how = (r.after.empty() ? "the slot " : "the slot after the one ") + named + " has in the vtable of " + owner;
    } else {
        // The call may be made through any base of klass: only a class with
        // one vtable puts every slot in the vtable read here.
        const std::size_t vtables = Analyse(what, [&] { return code::VtableCount(mem_, code.Map(), r.klass); });
        if (vtables != 1)
            throw Undiscovered(what + ": " + r.klass + " objects hold " + std::to_string(vtables) + " vtables, so which one " +
                               r.slotCalledBy + " calls through is not known");
        const Symbol caller = Function(r.slotCalledBy);
        const code::ModuleCode& callerCode = game_.CodeOf(caller.address);
        const std::vector<std::int64_t> slots = Analyse(what, [&] { return code::IndirectSlots(mem_, callerCode, caller.address); });
        if (slots.size() != 1)
            throw Undiscovered(what + ": " + r.slotCalledBy + " calls through " + std::to_string(slots.size()) + " vtable slots" +
                               (slots.empty() ? "" : " (+" + Offsets(slots) + ")") + "; this needs one");
        if (slots.front() < 0 || slots.front() % static_cast<std::int64_t>(kPointerSize))
            throw Undiscovered(what + ": " + r.slotCalledBy + " calls through +" + Offsets(slots) + ", which is not a vtable slot");
        slot = static_cast<std::size_t>(slots.front() / static_cast<std::int64_t>(kPointerSize));
        how = "the one slot " + r.slotCalledBy + " calls through";
    }
    const std::string vtableOf = r.klass + (held ? " at +" + note::Hex(static_cast<std::uint64_t>(held)) : "");
    const std::vector<std::uintptr_t> entries =
        Analyse(what, [&] { return code::VtableEntries(mem_, code.Map(), code::ClassVtable(mem_, code.Map(), r.klass, held)); });
    if (slot >= entries.size())
        throw Undiscovered(what + ": the vtable of " + vtableOf + " has " + std::to_string(entries.size()) + " functions, so no slot " +
                           std::to_string(slot));
    std::uintptr_t at = entries[slot];
    if (!r.overrides.empty() && at == Function(r.overrides).address)
        throw Undiscovered(what + ": " + r.klass + " does not override " + r.overrides + ", it inherits it");
    how = "slot " + std::to_string(slot) + " of the vtable of " + vtableOf + ", " + how;
    // The symbol is called with a klass as `this`. Where a base klass holds at
    // 0 declares the function too, its override takes one, and the base's
    // vtable reaches it through a thunk that moves `this` back; an entry with
    // no thunk takes the base instead.
    if (held) {
        const std::optional<std::uintptr_t> to = code::AdjustorTarget(mem_, at, held);
        if (!to)
            throw Undiscovered(what + ": slot " + std::to_string(slot) + " of the vtable of " + vtableOf + " (" +
                               note::Where(game_, at) + ") is no thunk that moves this back by +" +
                               note::Hex(static_cast<std::uint64_t>(held)) + ", so it does not take a " + r.klass + " as this");
        at = *to;
        how += ", through the thunk that moves this back to the " + r.klass;
    }
    return {at, how};
}

std::int64_t Discovery::Locate(const profile::Member& m) {
    const std::string what = "[[member]] " + m.name;
    std::vector<std::int64_t> offsets;
    std::string how;
    if (!m.base.empty()) {
        const code::ModuleCode& code = ModuleFor(what, m.module);
        offsets.push_back(Analyse(what, [&] { return code::BaseOffset(mem_, code.Map(), m.in, m.base); }));
        how = "where RTTI places " + m.base + " in " + m.in;
    } else if (!m.variable.empty()) {
        const code::ModuleCode& code = ModuleFor(what, m.module);
        const std::vector<std::uintptr_t> strings = StringsIn(what, code, m.variable);
        const std::vector<std::uint64_t> numbers =
            Analyse(what, [&] { return code::ImmediatesBeforeCall(mem_, code.Map(), code, strings); });
        if (numbers.size() != 1)
            throw Undiscovered(what + ": \"" + m.variable + "\" is registered with " + std::to_string(numbers.size()) + " numbers" +
                               Listed(Offsets(std::vector<std::int64_t>(numbers.begin(), numbers.end()))) + "; this needs one");
        const std::int64_t held = Analyse(what, [&] { return code::BaseOffset(mem_, code.Map(), m.in, m.getterOf); });
        const std::vector<std::uintptr_t> slots =
            Analyse(what, [&] { return code::VtableEntries(mem_, code.Map(), code::ClassVtable(mem_, code.Map(), m.in, held)); });
        std::vector<std::uintptr_t> getters;
        std::string refused;
        for (const std::uintptr_t slot : slots) {
            try {
                const std::int64_t at =
                    code::SwitchCaseFloat(mem_, slot, numbers.front(), [&](std::uintptr_t word) -> std::optional<std::uintptr_t> {
                        const std::uintptr_t headerBase = code::HeaderBase(mem_, code.Map().base);
                        if (word < headerBase) return std::nullopt;
                        const std::uintptr_t entry = word - headerBase + code.Map().base;
                        if (!code.Map().InCode(entry)) return std::nullopt;
                        return entry;
                    });
                if (std::find(getters.begin(), getters.end(), slot) == getters.end()) {
                    getters.push_back(slot);
                    offsets.push_back(at);
                }
            } catch (const std::runtime_error& e) {
                refused = e.what();
            }
        }
        if (getters.size() != 1)
            throw Undiscovered(what + ": " + std::to_string(getters.size()) + " functions in the vtable of " + m.in + " at " + m.getterOf +
                               " switch on a number and read a float of their object in case " + note::Hex(numbers.front()) +
                               Listed(note::Places(game_, getters)) + (refused.empty() ? "" : " (the last one refused: " + refused + ")") +
                               "; this needs one");
        how = "what the getter at " + note::Where(game_, getters.front()) + " in the vtable of " + m.in + " at " + m.getterOf +
              " reads in case " + note::Hex(numbers.front()) + ", the number \"" + m.variable + "\" is registered with";
    } else if (!m.bit.empty()) {
        const Symbol global = Named(m.in);
        if (!global.sig.data) throw std::runtime_error(what + ": " + m.in + " is a function, not a global");
        const code::ModuleCode& code = game_.CodeOf(global.address);
        for (const std::uint64_t bit : Analyse(what, [&] { return code::SavedThenClearedBits(mem_, code.Map(), code, global.address); }))
            offsets.push_back(static_cast<std::int64_t>(bit));
        how = "the bit of " + m.in + " the code saves and then clears";
    } else {
        const Symbol in = Function(m.in);
        const code::ModuleCode& code = game_.CodeOf(in.address);
        if (!m.object.empty()) {
            offsets = Analyse(what, [&] { return code::VirtualCallMembers(mem_, code, in.address); });
            how = "the member object " + m.in + " calls virtual functions on";
        } else if (!m.passedTo.empty()) {
            const std::uintptr_t target = Function(m.passedTo).address;
            for (const code::MemberCall& c : Analyse(what, [&] { return code::MemberCalls(mem_, code, in.address); }))
                if (c.target == target) AddOnce(offsets, c.offset);
            how = "the member object " + m.in + " calls " + m.passedTo + " on";
        } else if (!m.copyOf.empty()) {
            const std::uintptr_t getter = Function(m.copyOf).address;
            const std::vector<std::int64_t> chain = Analyse(what, [&] { return code::MemberChain(mem_, getter); });
            if (chain.size() != 1) throw Undiscovered(what + ": " + m.copyOf + " reads through a pointer, not a member of its own object");
            for (const std::int64_t at : Analyse(what, [&] { return code::MemberCopies(mem_, code, in.address, chain.front()); }))
                offsets.push_back(at - chain.front());
            how = "how far on from the member " + m.copyOf + " reads " + m.in + " copies it";
        } else {
            const std::vector<std::uintptr_t> strings = StringsIn(what, code, m.printed);
            offsets = Analyse(what, [&] { return code::ReadsAfter(mem_, code, code::PointerWords(mem_, code.Map()), in.address, strings); });
            how = "what " + m.in + " reads through this to print with \"" + m.printed + "\"";
        }
    }
    if (offsets.size() != 1)
        throw Undiscovered(what + ": " + std::to_string(offsets.size()) + " offsets are found" + Listed(Offsets(offsets)) +
                           "; this needs one");
    notes_.push_back(what + " = " + note::Hex(static_cast<std::uint64_t>(offsets.front())) + ", " + how);
    return offsets.front();
}

}  // namespace uht::exported
